#include "internal.hpp"
#include <apology/obfuscation.hpp>

#include <sodium.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <mutex>
#include <thread>

namespace apology::licensing {
namespace {
using namespace detail;

constexpr Time ms = 1000;
constexpr Time time_ceiling = max_time * ms;
constexpr Time renewal_window = ttl;
constexpr Time keyset_poll_interval = 300;
using ExchangeClock = std::chrono::steady_clock;
constexpr auto exchange_timeout = std::chrono::seconds(25);

Result timeout_result()
{
    return Result(Status::unavailable, "NETWORK_TIMEOUT");
}

struct KeysetNeeded : Fault {
    using Fault::Fault;
};

const char* feature_code(Feature feature)
{
    switch (feature) {
    case Feature::core: return "win.core";
    case Feature::capture: return "win.capture";
    case Feature::performance: return "win.performance";
    case Feature::sounds: return "win.sounds";
    case Feature::reshade_extras: return "win.reshade_extras";
    case Feature::frame_generation: return "win.frame_generation";
    case Feature::training_desktop: return "win.training_desktop";
    }
    throw Fault(Status::invalid_input);
}

Json empty_state()
{
    return {{"v", 1}, {"keyset", ""}, {"decision", ""}, {"provider", ""}, {"thumbprint", ""},
            {"activation", ""}, {"marks", Json::object()}, {"epochs", Json::object()},
            {"key_ids", Json::object()}, {"revoked", Json::array()}, {"server_time", 0},
            {"clock", nullptr}, {"clock_bad", false}, {"retry", nullptr}};
}

void initialize(Record& record)
{
    if (record.state.is_null()) record.state = empty_state();
    require(record.state.value("v", 0) == 1, Status::storage_error);
}

struct Effective {
    Time time;
    Time wall;
};

std::optional<Effective> advance_clock(const Json& state, ClockSample now)
{
    const auto& clock = state.at("clock");
    if (state.at("clock_bad") == true || clock.is_null())
        return std::nullopt;
    const auto wall = clock.at("wall").get<Time>();
    const auto ticks = clock.at("ticks").get<Time>();
    const auto effective = clock.at("effective").get<Time>();
    // If uptime decreased, a reboot crossed the checkpoint. The persisted wall-clock
    // high-water prevents gaining time by repeatedly moving the wall-clock backward.
    const Time tick_delta = std::max<Time>(0, now.monotonic_ms - ticks);
    const Time predicted = wall + tick_delta;
    if (now.unix_ms < predicted - rollback_tolerance * ms) return std::nullopt;
    const auto elapsed = std::max(tick_delta, now.unix_ms - wall);
    if (elapsed > time_ceiling - effective) return std::nullopt;
    return Effective{effective + elapsed, std::max(now.unix_ms, predicted)};
}

void set_clock(Json& state, ClockSample now, Effective value)
{
    state["clock"] = {{"wall", value.wall}, {"ticks", now.monotonic_ms}, {"effective", value.time}};
    state["clock_bad"] = false;
}

bool adopt(Json& state, const Keyset& next, const std::optional<Keyset>& saved)
{
    if (saved) {
        require(next.generation >= saved->generation, Status::rollback);
        if (next.generation == saved->generation) {
            require(next.jws == saved->jws, Status::rollback);
            return false;
        }
    }
    for (const auto& name : state["revoked"])
        require(next.revoked.count(str(name)) != 0, Status::rollback);
    for (const auto& row : next.keys) {
        const auto encoded = b64(row.second.public_key.data(), row.second.public_key.size());
        auto& known = state["key_ids"];
        require(!known.contains(row.first) || known[row.first] == encoded, Status::rollback);
        known[row.first] = encoded;
    }
    state["revoked"] = next.revoked;
    state["keyset"] = next.jws;
    return true;
}

void require_device_binding(const Decision& d, const Json& state, const Device& device)
{
    require(d.thumbprint == device.thumbprint() && d.provider == device.provider &&
            d.thumbprint == state.at("thumbprint") && d.provider == state.at("provider"),
            Status::device_unavailable);
}

void check_marks(const Json& state, const Decision& d, const std::string& jws)
{
    const auto& marks = state.at("marks");
    if (marks.contains(d.activation)) {
        const auto& m = marks[d.activation];
        const auto seq = m.at("seq").get<Time>();
        require(m.at("license") == d.license && d.issued >= m.at("issued").get<Time>() &&
                (d.seq > seq || (d.seq == seq && m.at("hash") == fingerprint(jws))), Status::rollback);
    }
    const auto& epochs = state.at("epochs");
    if (epochs.contains(d.license)) require(d.epoch >= epochs[d.license].get<Time>(), Status::rollback);
}

void remember(Json& state, const Decision& d, const std::string& jws)
{
    check_marks(state, d, jws);
    state["marks"][d.activation] = {{"seq", d.seq}, {"issued", d.issued}, {"license", d.license},
                                   {"hash", fingerprint(jws)}};
    state["epochs"][d.license] = d.epoch;
    state["server_time"] = std::max(d.issued, state.at("server_time").get<Time>());
    state["activation"] = d.activation;
    state["decision"] = jws;
}

APOLOGY_OBFUSCATE Result decision_result(const Decision& d, Time build)
{
    Result result(d.reason.empty() ? Status::allowed : Status::denied, d.reason);
    result.activation_id = d.activation;
    result.min_build = static_cast<std::uint32_t>(d.min_build);
    result.checked_at = d.issued;
    result.license_expires_at = d.license_end;
    if (d.reason.empty() && build < d.min_build) result.status = Status::update_required;
    if (result.status == Status::allowed) {
        for (const auto item : {Feature::core, Feature::capture, Feature::performance, Feature::sounds,
                               Feature::reshade_extras, Feature::frame_generation, Feature::training_desktop}) {
            if (std::binary_search(d.features.begin(), d.features.end(), feature_code(item)))
                result.features |= feature_bit(item);
        }
    }
    return result;
}

bool json_content(std::string name)
{
    for (auto& c : name) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    while (!name.empty() && name.back() == ' ') name.pop_back();
    return name == "application/json" || name == "application/json; charset=utf-8" ||
           name == "application/json;charset=utf-8";
}

Json response_json(const Response& response, std::size_t limit)
{
    require(!response.rejected && json_content(response.content_type));
    id(response.request_id);
    return parse(response.body, limit);
}

std::optional<std::uint32_t> retry_header(const std::string& header)
{
    std::uint32_t seconds = 0;
    const auto end = header.data() + header.size();
    const auto r = std::from_chars(header.data(), end, seconds);
    if (r.ec != std::errc{} || r.ptr != end || seconds > max_counter) return std::nullopt;
    return seconds;
}

Result http_failure(const Response& response, std::size_t limit)
{
    if (response.timed_out) return timeout_result();
    Result result(Status::unavailable);
    const bool throttled = response.status == 429 || response.status == 503;
    const auto header_delay = throttled ? retry_header(response.retry_after) : std::nullopt;
    result.retry_after = header_delay.value_or(0);
    try {
        const auto value = response_json(response, limit);
        fields(value, {"error"});
        const auto& error = value["error"];
        auto code = str(error.at("code"));
        if (code == "UPDATE_REQUIRED" && response.status == 409) {
            fields(error, {"code", "message", "request_id", "retry_after", "min_build"});
        } else {
            fields(error, {"code", "message", "request_id", "retry_after"});
        }
        static const std::map<unsigned, std::set<std::string>> known{
            {400, {"INVALID_REQUEST"}}, {403, {"ACTIVATION_DENIED", "INVALID_PROOF", "ACTIVATION_RETIRED"}},
            {404, {"NOT_FOUND"}}, {405, {"METHOD_NOT_ALLOWED"}},
            {409, {"DEVICE_LIMIT", "CHALLENGE_STALE", "UPDATE_REQUIRED", "CONFLICT"}},
            {410, {"CHALLENGE_EXPIRED"}}, {413, {"BODY_TOO_LARGE"}}, {415, {"UNSUPPORTED_MEDIA_TYPE"}},
            {429, {"RATE_LIMITED"}}, {503, {"SERVICE_UNAVAILABLE"}}};
        const auto codes = known.find(response.status);
        require(codes != known.end() && codes->second.count(code) && id(error["request_id"]) == response.request_id &&
                str(error["message"]).size() <= 160);
        if (throttled) {
            const auto seconds = integer(error["retry_after"], 0, max_counter);
            result.retry_after = std::max(result.retry_after, static_cast<std::uint32_t>(seconds));
            require(header_delay && *header_delay == seconds);
        } else {
            require(error["retry_after"].is_null());
        }
        if (code == "UPDATE_REQUIRED") {
            result.min_build = static_cast<std::uint32_t>(integer(error["min_build"], 1, max_counter));
            result.status = Status::update_required;
        } else {
            result.status = throttled ? Status::unavailable : Status::server_error;
        }
        result.request_id = response.request_id;
        result.code = std::move(code);
    } catch (const Fault&) {
        // The edge can fail outside the API schema. Retry-After is still honored.
    } catch (const Json::exception&) {
    }
    return result;
}

Time jitter(std::string_view seed, Time range)
{
    const auto hash = sha256(seed);
    const auto number = (std::uint32_t(hash[0]) << 24) | (std::uint32_t(hash[1]) << 16) |
                        (std::uint32_t(hash[2]) << 8) | hash[3];
    return number % (range + 1);
}

Time due_at(const Decision& d)
{
    const Time safe = d.offline - 43200;
    if (d.refresh > safe) return std::max(d.issued, safe); // First menu in the safety window.
    return std::min(safe, d.refresh + jitter(d.thumbprint, 21600));
}

Time remaining(const Json& retry, ClockSample now, const char* which)
{
    if (retry.is_null()) return 0;
    const auto deadline = retry.at(which).get<Time>();
    const auto wall = retry.at("wall").get<Time>();
    const auto ticks = retry.at("ticks").get<Time>();
    // During this uptime prefer monotonic elapsed, even if the wall clock jumps.
    const auto elapsed = now.monotonic_ms >= ticks ? now.monotonic_ms - ticks : std::max<Time>(0, now.unix_ms - wall);
    return std::max<Time>(0, (deadline * ms - elapsed + ms - 1) / ms);
}

bool transient(Status status)
{
    return status == Status::unavailable || status == Status::invalid_response || status == Status::invalid_signature;
}

} // namespace

namespace {
class DownloadGrant final : public DownloadAuthorization {
public:
    DownloadGrant(Device key, std::string aud, std::string challenge, Time issued, Time tick)
        : key_(std::move(key)), aud_(std::move(aud)), challenge_(std::move(challenge)), issued_(issued), tick_(tick) {}

    const std::string& challenge_id() const override { return challenge_; }

    std::string session_proof(const std::optional<std::string>& version) const override
    {
        require(!version || slug(*version, 48) || (version->size() <= 48 && !version->empty() &&
            version->find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyz.-") == std::string::npos), Status::invalid_input);
        return key_.proof("APOLOGY-DOWNLOAD-SESSION-V1\n" + aud_ + "\n" + challenge_ + "\n" + version.value_or("-"));
    }

    DownloadHeaders archive_proof(const std::string& range) const override
    {
        require(range.size() <= 32 && range.compare(0, 6, "bytes=") == 0 &&
            range.find_first_not_of("0123456789-", 6) == std::string::npos, Status::invalid_input);
        DownloadHeaders headers{new_challenge_id(), std::to_string(server_time()), {}};
        headers.proof = key_.proof("APOLOGY-DOWNLOAD-GET-V1\n" + aud_ + "\n" + challenge_ + "\n" +
            headers.request_id + "\n" + headers.timestamp + "\n" + range);
        return headers;
    }

    Time server_time() const override { return issued_ + (windows_clock().monotonic_ms - tick_) / ms; }

    std::string diagnostics_proof(const std::string& action, const std::string& request,
                                  const std::string& report) const override
    {
        const bool pending = action == "pending";
        require((pending || action == "accept" || action == "decline" || action == "upload") &&
            (pending ? request == "-" : id(Json(request)) == request) &&
            (action == "upload" ? !report.empty() && report.size() <= 60000 : report.empty()), Status::invalid_input);
        const auto digest = sha256(report);
        return key_.proof("APOLOGY-DIAGNOSTICS-V1\n" + aud_ + "\n" + challenge_ + "\n" + action + "\n" +
            request + "\n" + (report.empty() ? "-" : b64(digest.data(), digest.size())));
    }

private:
    Device key_;
    std::string aud_, challenge_;
    Time issued_, tick_;
};
}

struct Client::Impl {
    explicit Impl(Config settings)
        : config(std::move(settings)), trust{audience(config.environment), config.root_kid, {}},
          store(make_store()), name(key_name(trust.aud, config.profile))
    {
        sodium_ready();
        require(config.build > 0 && config.build <= max_counter && slug(config.root_kid, 32) &&
                (config.environment == Environment::test ||
                    (!config.test_clock && !config.test_software_key && !config.embedded_keyset.empty())),
                Status::invalid_input);
#ifndef APOLOGY_LICENSE_TEST_BUILD
        require(config.environment != Environment::test, Status::invalid_input);
#endif
        trust.root_key = unb64(config.root_public_key, 32);
        if (!config.embedded_keyset.empty()) embedded = verify_keyset(trust, config.embedded_keyset);
    }

    Store make_store() const
    {
        require(slug(config.profile, 64), Status::invalid_input);
        return {profile_path(config.environment, config.profile), trust.aud + "/" + config.profile};
    }

    ClockSample now() const {
#ifdef APOLOGY_LICENSE_TEST_BUILD
        if (config.test_clock) return config.test_clock->sample();
#endif
        return windows_clock();
    }

    std::optional<Keyset> cached(const Json& state) const
    {
        const auto jws = str(state.at("keyset"));
        if (jws.empty()) return std::nullopt;
        return verify_keyset(trust, jws);
    }

    const Keyset* best(Time time, const std::optional<Keyset>& old, const Keyset* remote = nullptr) const
    {
        const Keyset* latest = old ? &*old : nullptr;
        for (const auto* candidate : {embedded ? &*embedded : nullptr, remote}) {
            if (!candidate || !valid_at(*candidate, time)) continue;
            if (latest && candidate->generation == latest->generation)
                require(candidate->jws == latest->jws, Status::rollback);
            if (!latest || candidate->generation > latest->generation) latest = candidate;
        }
        return latest && valid_at(*latest, time) ? latest : nullptr;
    }

    Result check(std::optional<Feature> feature)
    {
        store.prepare();
        FileLock lock(store.checkpoint_path() / L"state.lock");
        auto record = store.read();
        require(record.consistent, Status::rollback);
        initialize(record);
        auto& state = record.state;
        const auto jws = str(state.at("decision"));
        if (jws.empty()) return Result(Status::not_activated);
        const auto sample = now();
        const auto time = advance_clock(state, sample);
        if (!time) {
            if (state["clock_bad"] == false) {
                state["clock_bad"] = true;
                store.write(state);
            }
            return Result(Status::clock_untrusted);
        }
        const auto old = cached(state);
        const auto* keys = best(time->time / ms, old);
        if (keys) adopt(state, *keys, old);
        const auto previous = state.at("clock");
        set_clock(state, sample, *time);
        if (state["clock"] != previous || (keys && (!old || keys->generation != old->generation)))
            store.write(state);
        if (!keys) return Result(Status::expired);

        const auto token = envelope(jws, "apology-license-v1", lease_limit);
        const auto d = verify_decision(trust, *keys, token);
        check_marks(state, d, jws);
        require(state.at("activation") == d.activation, Status::rollback);
        const auto device = Device::open(name, str(state.at("provider")), false, config.test_software_key);
        require_device_binding(d, state, device);
        auto result = decision_result(d, config.build);
        if (result.status != Status::allowed) return result;
        if (time->time < d.issued * ms || time->time >= d.offline * ms) result.status = Status::expired;
        else if (feature && !(result.features & feature_bit(*feature))) result.status = Status::feature_missing;
        if (result.status != Status::allowed) {
            result.features = 0;
            return result;
        }

        device.prove_locally();
        result.valid_until_tick = sample.monotonic_ms + d.offline * ms - time->time;
        return result;
    }

    Response send(Route route, const std::string& body, std::size_t limit) const
    {
        if (!config.transport) return {};
        require(body.size() <= request_limit, Status::invalid_input);
        try {
            return config.transport->send(route, body, limit);
        } catch (const std::exception&) {
            return {};
        }
    }

    std::optional<Keyset> fetch_keyset(Result& failure)
    {
        last_key_fetch = now().monotonic_ms;
        const auto response = send(Route::keyset, "", keyset_limit);
        if (response.status != 200) {
            failure = http_failure(response, keyset_limit);
            return std::nullopt;
        }
        const auto object = response_json(response, keyset_limit);
        fields(object, {"keyset"});
        return verify_keyset(trust, str(object["keyset"]));
    }

    void publish_keyset(const Keyset& remote)
    {
        FileLock lock(store.checkpoint_path() / L"state.lock");
        auto record = store.read();
        if (!record.consistent || record.state.is_null()) return;
        const auto effective = advance_clock(record.state, now());
        if (!effective || !valid_at(remote, effective->time / ms)) return;
        const auto old = cached(record.state);
        if (old && old->generation > remote.generation) return;
        const auto* next = best(effective->time / ms, old, &remote);
        if (next && adopt(record.state, *next, old)) store.write(record.state);
    }

    Result commit(const Challenge& c, Time received, const Device& device, const std::string& jws,
                  Time generation, const Keyset* remote, ExchangeClock::time_point deadline)
    {
        FileLock lock(store.checkpoint_path() / L"state.lock");
        auto record = store.read();
        initialize(record);
        auto& state = record.state;
        const auto old = cached(state);
        const auto token = envelope(jws, "apology-license-v1", lease_limit);
        // Discover issued_at only from a signature. Re-verify with the newest keyset
        // valid at that time before associating the decision with the local profile.
        std::optional<Decision> verified;
        bool knows_key = false;
        Status failed = Status::invalid_signature;
        const std::array<const Keyset*, 3> candidates{remote, old ? &*old : nullptr, embedded ? &*embedded : nullptr};
        for (const auto* keys : candidates) {
            if (!keys || keys->generation < generation || (old && keys->generation < old->generation) ||
                keys->keys.count(token.kid) == 0) continue;
            knows_key = true;
            try {
                verified = verify_decision(trust, *keys, token);
                break;
            } catch (const Fault& error) {
                if (error.status != Status::invalid_signature) failed = error.status;
            }
        }
        if (!knows_key) throw KeysetNeeded(Status::invalid_signature);
        require(verified.has_value(), failed);
        const auto* keys = best(verified->issued, old, remote);
        if (!keys) throw KeysetNeeded(Status::invalid_response);
        const auto d = verify_decision(trust, *keys, token);
        require(d.generation == generation && d.challenge == c.id &&
                (c.activation.empty() || d.activation == c.activation) &&
                c.expires - challenge_ttl <= d.issued && d.issued < c.expires);
        const auto current = now();
        require(current.monotonic_ms >= received &&
                current.monotonic_ms - received < challenge_ttl * ms);
        if (state["provider"] == "") {
            state["provider"] = device.provider;
            state["thumbprint"] = device.thumbprint();
        }
        require_device_binding(d, state, device);
        adopt(state, *keys, old);
        remember(state, d, jws);
        // A verified fresh exchange corrects an inaccurate local wall clock. The
        // signed-time high-water and all signed deadlines remain in force.
        const auto effective = state["server_time"].get<Time>() * ms + current.monotonic_ms - received;
        set_clock(state, current, {effective, current.unix_ms});
        if (ExchangeClock::now() >= deadline) return timeout_result();
        state["retry"] = nullptr;
        store.write(state);
        recovery_retry = Json();
        if (ExchangeClock::now() >= deadline) return timeout_result();
        auto result = decision_result(d, config.build);
        result.online_verified = true;
        if (result.status == Status::allowed && effective >= d.offline * ms) {
            result.status = Status::expired;
            result.features = 0;
        }
        if (result.status == Status::allowed)
            result.valid_until_tick = current.monotonic_ms + d.offline * ms - effective;
        return result;
    }

    Result exchange(const Device& device, const std::optional<std::string>& activation,
                    const std::optional<std::string>& sale_key, std::optional<Keyset> remote,
                    ExchangeClock::time_point deadline, std::string& verified_challenge)
    {
        const auto thumbprint = device.thumbprint();
        Json request{{"op", activation ? "refresh" : "activate"}, {"product", product}, {"build", config.build}};
        if (activation) request["activation_id"] = *activation;
        else {
            request["device_key"] = device.public_key();
            request["provider"] = device.provider;
            request["license_key"] = *sale_key;
        }
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (ExchangeClock::now() >= deadline) return timeout_result();
            const auto expected_challenge = new_challenge_id();
            request["client_challenge_id"] = expected_challenge;
            const auto r = send(Route::challenges, request.dump(), lease_limit);
            if (r.status != 201) return http_failure(r, lease_limit);
            const auto received = now().monotonic_ms;
            const auto c = challenge(response_json(r, lease_limit), trust, config.build, thumbprint, activation);
            require(c.id == expected_challenge);
            const auto body = Json{{"challenge_id", c.id}, {"proof", device.proof(transcript(trust, c, config.build))}}.dump();
            const auto fresh = [&] {
                const auto ticks = now().monotonic_ms;
                return ticks >= received && ticks - received < challenge_ttl * ms;
            };
            if (ExchangeClock::now() >= deadline) return timeout_result();
            if (!fresh()) continue;
            auto response = send(Route::exchanges, body, lease_limit);
            if (response.status == 0 && !response.timed_out && fresh() && ExchangeClock::now() < deadline)
                response = send(Route::exchanges, body, lease_limit);
            if (ExchangeClock::now() >= deadline) return timeout_result();
            if (response.status != 200) {
                auto failure = http_failure(response, lease_limit);
                if (attempt == 0 && (failure.code == "CHALLENGE_STALE" || failure.code == "CHALLENGE_EXPIRED")) continue;
                return failure;
            }
            if (!fresh()) continue;
            const auto value = response_json(response, lease_limit);
            fields(value, {"decision", "keyset_generation"});
            const auto jws = str(value["decision"]);
            const auto generation = integer(value["keyset_generation"], 1, max_counter);
            try {
                auto result = commit(c, received, device, jws, generation, remote ? &*remote : nullptr, deadline);
                result.request_id = response.request_id;
                verified_challenge = c.id;
                return result;
            } catch (const KeysetNeeded&) {
                if (remote) throw;
            }
            if (ExchangeClock::now() >= deadline) return timeout_result();
            Result failure(Status::unavailable);
            remote = fetch_keyset(failure);
            if (!remote) return failure;
            publish_keyset(*remote);
            auto result = commit(c, received, device, jws, generation, &*remote, deadline);
            result.request_id = response.request_id;
            verified_challenge = c.id;
            return result;
        }
        return Result(Status::unavailable);
    }

    void record_retry(const Result& result, bool automatic)
    {
        if (!transient(result.status) && result.retry_after == 0 &&
            (!automatic || result.status != Status::server_error)) return;
        FileLock lock(store.checkpoint_path() / L"state.lock");
        auto record = store.read();
        initialize(record);
        auto& previous = record.consistent ? record.state["retry"] : recovery_retry;
        const int attempt = previous.is_null() ? 0 : std::min(previous.at("attempt").get<int>() + 1, 5);
        constexpr Time delays[] = {300, 900, 3600, 7200, 14400, 21600};
        const auto sample = now();
        const auto seed = str(record.state["thumbprint"]) + std::to_string(attempt);
        const auto base = delays[attempt];
        const auto manual = std::max<Time>(result.retry_after, remaining(previous, sample, "manual"));
        const auto delay = std::min<Time>(21600, base - base / 5 + jitter(seed, base * 2 / 5));
        previous = {{"attempt", attempt}, {"wall", sample.unix_ms}, {"ticks", sample.monotonic_ms},
                    {"manual", manual}, {"auto", std::max(delay, manual)}};
        if (record.consistent) store.write(record.state);
    }

    Result run(const std::optional<std::string>& sale_key, std::optional<std::string> activation, bool automatic,
               ExchangeClock::time_point deadline, bool download)
    {
        if (sale_key) {
            require(sale_key->size() == 36 && sale_key->compare(0, 4, "AP1-") == 0, Status::invalid_input);
            try { unb64(std::string_view(*sale_key).substr(4), 24); }
            catch (const Fault&) { throw Fault(Status::invalid_input); }
        }
        if (activation) {
            try { id(*activation); }
            catch (const Fault&) { throw Fault(Status::invalid_input); }
        }
        store.prepare();
        FileLock single_exchange(store.checkpoint_path() / L"exchange.lock", true);
        std::optional<Device> device;
        bool renewal_due = false;
        bool lease_due = true;
        {
            FileLock lock(store.checkpoint_path() / L"state.lock");
            auto record = store.read();
            initialize(record);
            auto& state = record.state;
            if (!sale_key && !activation && state["activation"] != "") activation = str(state["activation"]);
            if (!sale_key && !activation) return Result(Status::not_activated);
            const auto sample = now();
            const auto retry_wait = remaining(record.consistent ? state["retry"] : recovery_retry,
                                              sample, automatic ? "auto" : "manual");
            if (retry_wait > 0) {
                Result result(Status::backoff);
                result.retry_after = static_cast<std::uint32_t>(retry_wait);
                return result;
            }
            const auto clock = record.consistent ? advance_clock(state, sample) : std::nullopt;
            const auto old = cached(state);
            const auto* keys = clock ? best(clock->time / ms, old) : nullptr;
            if (automatic && keys && state["decision"] != "") {
                try {
                    const auto token = envelope(str(state["decision"]), "apology-license-v1", lease_limit);
                    const auto d = verify_decision(trust, *keys, token);
                    lease_due = !d.reason.empty() || clock->time / ms >= due_at(d);
                } catch (const Fault&) {
                    // Revoked key or unusable cached decision calls for a fresh exchange.
                }
            }
            if (keys && clock) {
                renewal_due = keys->exp - clock->time / ms < renewal_window &&
                    (!last_key_fetch || sample.monotonic_ms - *last_key_fetch >= keyset_poll_interval * ms);
            }
            if (!lease_due && !renewal_due) return Result(Status::not_due);
            if (lease_due) {
                device.emplace(Device::open(name, str(state["provider"]), sale_key.has_value(), config.test_software_key));
                const auto thumb = device->thumbprint();
                if (state["provider"] != "") require(state["thumbprint"] == thumb, Status::device_unavailable);
                else if (record.consistent) {
                    state["provider"] = device->provider;
                    state["thumbprint"] = thumb;
                    store.write(state);
                }
            }
        }
        Result result(Status::not_due);
        try {
            std::optional<Keyset> remote;
            if (renewal_due) {
                try {
                    remote = fetch_keyset(result);
                    if (remote) publish_keyset(*remote);
                } catch (const Fault& fault) {
                    remote.reset();
                    result = Result(fault.status);
                }
                if (result.retry_after > 0) {
                    record_retry(result, automatic);
                    return result;
                }
                if (!lease_due && remote) {
                    // A rotation may remove the key that signed the current lease.
                    FileLock lock(store.checkpoint_path() / L"state.lock");
                    auto record = store.read();
                    const auto old = cached(record.state);
                    if (old && record.state["decision"] != "") {
                        const auto token = envelope(str(record.state["decision"]), "apology-license-v1", lease_limit);
                        if (old->keys.count(token.kid) == 0) {
                            device.emplace(Device::open(name, str(record.state["provider"]), false,
                                                        config.test_software_key));
                        }
                    }
                }
            }
            if (device) {
                std::string verified_challenge;
                result = exchange(*device, activation, sale_key, std::move(remote), deadline, verified_challenge);
                if (download && result.status == Status::allowed && result.online_verified && result.checked_at &&
                    (result.features & feature_bit(Feature::core)) != 0) {
                    result.download = std::make_shared<DownloadGrant>(std::move(*device), trust.aud,
                        std::move(verified_challenge), *result.checked_at, windows_clock().monotonic_ms);
                }
            }
        } catch (const Fault& failure) {
            result = Result(failure.status);
        }
        record_retry(result, automatic);
        return result;
    }

    static std::future<Result> start(std::shared_ptr<Impl> self, std::optional<std::string> key,
                                     std::optional<std::string> activation, bool automatic, bool wait_for_profile = false,
                                     bool download = false)
    {
        return std::async(std::launch::async,
            [self = std::move(self), key = std::move(key), activation = std::move(activation), automatic, wait_for_profile, download]() mutable {
                const auto deadline = ExchangeClock::now() + exchange_timeout;
                Result result(Status::storage_error);
                for (;;) {
                    try {
                        result = self->run(key, activation, automatic, deadline, download);
                    } catch (const Fault& failure) {
                        result = Result(failure.status);
                    } catch (const std::exception&) {
                        result = Result(Status::storage_error);
                    }
                    if (!wait_for_profile || result.status != Status::busy) break;
                    if (ExchangeClock::now() >= deadline) {
                        result = timeout_result();
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
                if (key) sodium_memzero(key->data(), key->size());
                return result;
            });
    }

    Config config;
    Trust trust;
    Store store;
    std::wstring name;
    std::optional<Keyset> embedded;
    std::optional<Time> last_key_fetch; // Accessed only under the cross-process exchange lock.
    Json recovery_retry;
};

Client::Client(Config config)
{
    try {
        impl_ = std::make_shared<Impl>(std::move(config));
    } catch (const Fault&) {
        throw std::invalid_argument("Invalid Apology licensing release configuration");
    }
}

Result Client::check(Feature feature) const
{
    try {
        return impl_->check(feature);
    } catch (const Fault& failure) {
        return Result(failure.status);
    } catch (const std::exception&) {
        return Result(Status::storage_error);
    }
}

Result Client::check_features() const
{
    try {
        return impl_->check(std::nullopt);
    } catch (const Fault& failure) {
        return Result(failure.status);
    } catch (const std::exception&) {
        return Result(Status::storage_error);
    }
}

std::future<Result> Client::activate(std::string license_key) const
{
    return Impl::start(impl_, std::move(license_key), std::nullopt, false);
}

std::future<Result> Client::refresh(std::optional<std::string> activation_id) const
{
    return Impl::start(impl_, std::nullopt, std::move(activation_id), false);
}

std::future<Result> Client::refresh_for_launch() const
{
    return Impl::start(impl_, std::nullopt, std::nullopt, false, true);
}

std::future<Result> Client::authorize_download(std::optional<std::string> license_key) const
{
    return Impl::start(impl_, std::move(license_key), std::nullopt, false, true, true);
}

std::future<Result> Client::refresh_if_due() const
{
    return Impl::start(impl_, std::nullopt, std::nullopt, true);
}

} // namespace apology::licensing
