#include "../src/internal.hpp"
#include <apology/rights.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <ncrypt.h>
#include <sodium.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>

using namespace apology::licensing;
using namespace apology::licensing::detail;

namespace {
constexpr char aud[] = "apology.license.test";
constexpr char root_kid[] = "root-test-v1";
constexpr char license_id[] = "4b3b2f8c-b7d0-4022-9e9d-1051c18d2d90";
constexpr char activation_id[] = "86d0c2ef-8ec7-47ac-ac49-2038f69ac713";
constexpr char request_id[] = "d17d37ff-7c11-4e02-ad32-6f464d8a2011";
constexpr char sale_key[] = "AP1-AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
constexpr Time fixture_time = 1810000000;
constexpr std::uint32_t build = 100;

void test(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

void expect(Result actual, Status expected, const char* message)
{
    if (actual.status != expected) {
        std::cerr << message << " (actual " << static_cast<int>(actual.status) << ", expected "
                  << static_cast<int>(expected) << ", code " << actual.code << ")\n";
        throw std::runtime_error(message);
    }
}

void pass(const char* message) { std::cout << "PASS " << message << '\n'; }

std::string base64(std::string_view text)
{
    return b64(reinterpret_cast<const unsigned char*>(text.data()), text.size());
}

struct Signer {
    std::array<unsigned char, crypto_sign_PUBLICKEYBYTES> pub{};
    std::array<unsigned char, crypto_sign_SECRETKEYBYTES> secret{};

    explicit Signer(unsigned char value)
    {
        std::array<unsigned char, crypto_sign_SEEDBYTES> seed{};
        seed.fill(value);
        test(crypto_sign_seed_keypair(pub.data(), secret.data(), seed.data()) == 0, "fixture signer");
    }

    std::string sign(const char* type, const char* kid_value, const Json& payload) const
    {
        const Json header{{"typ", type}, {"alg", "Ed25519"}, {"kid", kid_value}};
        const auto input = base64(header.dump(1)) + "." + base64(payload.dump(1));
        std::array<unsigned char, crypto_sign_BYTES> signature{};
        test(crypto_sign_detached(signature.data(), nullptr, reinterpret_cast<const unsigned char*>(input.data()),
                                  input.size(), secret.data()) == 0, "fixture signature");
        return input + "." + b64(signature.data(), signature.size());
    }
};

bool verifies_p1363(const std::string& device_key, std::string_view message, const std::string& signature)
{
    auto sec1 = unb64(device_key, 65);
    auto proof = unb64(signature, 64);
    if (sec1[0] != 4) return false;
    const BCRYPT_ECCKEY_BLOB header{BCRYPT_ECDSA_PUBLIC_P256_MAGIC, 32};
    Bytes blob(sizeof(header) + 64);
    std::memcpy(blob.data(), &header, sizeof(header));
    std::copy(sec1.begin() + 1, sec1.end(), blob.begin() + sizeof(header));
    auto hash = sha256(message);

    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    const bool verified = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) == 0 &&
        BCryptImportKeyPair(algorithm, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key, blob.data(),
                            static_cast<ULONG>(blob.size()), 0) == 0 &&
        BCryptVerifySignature(key, nullptr, hash.data(), static_cast<ULONG>(hash.size()), proof.data(),
                              static_cast<ULONG>(proof.size()), 0) == 0;
    if (key) BCryptDestroyKey(key);
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    return verified;
}

std::string independent_transcript(const Json& c)
{
    std::ostringstream output;
    output << "APOLOGY-DEVICE-PROOF-V1\n" << c.at("aud").get<std::string>() << '\n'
           << c.at("op").get<std::string>() << "\napology.windows\n"
           << c.at("build").get<unsigned>() << '\n' << c.at("challenge_id").get<std::string>() << '\n'
           << c.at("nonce").get<std::string>() << '\n' << c.at("device_thumbprint").get<std::string>() << '\n';
    if (c.at("activation_id").is_null()) output << '-';
    else output << c.at("activation_id").get<std::string>();
    output << '\n' << c.at("expires_at").get<Time>();
    return output.str();
}

std::string to_hex(std::string_view data)
{
    std::string hex(data.size() * 2 + 1, '\0');
    sodium_bin2hex(hex.data(), hex.size(), reinterpret_cast<const unsigned char*>(data.data()), data.size());
    hex.pop_back();
    return hex;
}

class Clock final : public TestClock {
public:
    ClockSample sample() const override { return {wall.load(), ticks.load()}; }
    void advance(Time seconds) { wall += seconds * 1000; ticks += seconds * 1000; }
    std::atomic<Time> wall{fixture_time * 1000};
    std::atomic<Time> ticks{session_tick()};
};

class Profile {
public:
    explicit Profile(Environment environment = Environment::test) : aud_(audience(environment))
    {
        std::array<unsigned char, 12> random{};
        randombytes_buf(random.data(), random.size());
        label = "lab-" + to_hex({reinterpret_cast<const char*>(random.data()), random.size()});
        path = profile_path(environment, label);
    }

    ~Profile()
    {
        if (label.rfind("lab-", 0) != 0) return;
        const auto name = key_name(aud_, label);
        for (const auto* provider : {MS_KEY_STORAGE_PROVIDER, MS_PLATFORM_CRYPTO_PROVIDER}) {
            NCRYPT_PROV_HANDLE handle = 0;
            if (NCryptOpenStorageProvider(&handle, provider, 0) != ERROR_SUCCESS) continue;
            NCRYPT_KEY_HANDLE key = 0;
            if (NCryptOpenKey(handle, &key, name.c_str(), 0, NCRYPT_SILENT_FLAG) == ERROR_SUCCESS &&
                NCryptDeleteKey(key, NCRYPT_SILENT_FLAG) != ERROR_SUCCESS) NCryptFreeObject(key);
            NCryptFreeObject(handle);
        }
        std::error_code ignored;
        for (const auto* leaf : {L"state.dpapi", L"pending.dpapi", L"state.tmp"})
            std::filesystem::remove(path / leaf, ignored);
        for (const auto* leaf : {L"checkpoint.dpapi", L"state.tmp", L"exchange.lock", L"state.lock"})
            std::filesystem::remove(checkpoint() / leaf, ignored);
        std::filesystem::remove(path, ignored);
        std::filesystem::remove(checkpoint(), ignored);
    }

    std::filesystem::path checkpoint() const { return Store(path, "").checkpoint_path(); }

    std::string label;
    std::filesystem::path path;

private:
    std::string aud_;
};

enum class Corruption { none, signature, foreign_device, wrong_challenge, wrong_aud, duplicate };

class Issuer final : public Transport {
public:
    Config config(const Profile& profile, std::shared_ptr<TestClock> clock,
                  std::shared_ptr<Transport> transport, bool software = true) const
    {
        return {Environment::test, profile.label, build, root_kid, b64(root.pub.data(), root.pub.size()),
                keyset(), std::move(transport), std::move(clock), software};
    }

    std::string keyset() const
    {
        const auto key = [&](const char* kid, const Signer& signer) {
            return Json{{"kid", kid}, {"public_key", b64(signer.pub.data(), signer.pub.size())},
                        {"not_before", fixture_time - 600}, {"not_after", key_end}};
        };
        Json keys = Json::array(), revoked = Json::array();
        if (generation < 3) keys.push_back(key("lease-test-1", first));
        else revoked.push_back("lease-test-1");
        if (generation > 1) keys.push_back(key("lease-test-2", second));
        return root.sign("apology-keyset-v1", root_kid,
                         {{"v", 1}, {"aud", aud}, {"generation", generation}, {"iat", fixture_time - 600},
                          {"exp", keyset_end}, {"keys", keys}, {"revoked_kids", revoked}});
    }

    Response send(Route route, const std::string& body, std::size_t) override
    {
        ++calls;
        if (timeout) {
            Response response;
            response.timed_out = true;
            return response;
        }
        if (offline) return {};
        if (service_unavailable) return error(503, "SERVICE_UNAVAILABLE", 30);
        if (retry) {
            const auto result = error(429, "RATE_LIMITED", retry);
            retry = 0;
            return result;
        }
        if (route == Route::keyset) {
            ++key_fetches;
            return success(200, {{"keyset", keyset()}});
        }
        const auto wire = Json::parse(body);
        if (route == Route::challenges) return on_challenge(wire);
        return on_exchange(wire, body);
    }

    Response on_challenge(const Json& wire)
    {
        if (gate) {
            std::unique_lock<std::mutex> lock(mutex);
            entered = true;
            changed.notify_all();
            changed.wait(lock, [&] { return released; });
        }
        ++challenges;
        if (replay_challenge) return success(201, challenge_payload);
        const bool first_call = wire.at("op") == "activate";
        test(wire.at("product") == "apology.windows" && wire.at("build") == build, "request context");
        if (first_call) {
            fields(wire, {"op", "product", "build", "license_key", "device_key", "provider", "client_challenge_id"});
            test(wire.at("license_key") == sale_key, "sale key in activation request");
            const auto supplied = wire.at("device_key").get<std::string>();
            if (!device_key.empty() && supplied != device_key) return error(403, "ACTIVATION_DENIED");
            device_key = supplied;
            provider = wire.at("provider").get<std::string>();
        } else {
            fields(wire, {"op", "product", "build", "activation_id", "client_challenge_id"});
            test(wire.at("op") == "refresh", "refresh operation");
            if (wire.at("activation_id") != activation_id || device_key.empty()) return error(403, "INVALID_PROOF");
        }
        const auto sec1 = unb64(device_key, 65);
        const auto thumb = fingerprint({reinterpret_cast<const char*>(sec1.data()), sec1.size()});
        challenge_payload = {{"aud", wrong_echo ? "apology.license.staging" : aud}, {"op", wire.at("op")},
            {"product", "apology.windows"}, {"build", build}, {"device_thumbprint", thumb},
            {"activation_id", first_call ? Json(nullptr) : Json(activation_id)},
            {"challenge_id", id(wire.at("client_challenge_id"))},
            {"nonce", base64(std::string(32, 'N'))}, {"expires_at", time + 120}};
        recorded_exchange.clear();
        return success(201, challenge_payload);
    }

    Response on_exchange(const Json& wire, const std::string& body)
    {
        ++exchanges;
        fields(wire, {"challenge_id", "proof"});
        test(wire.at("challenge_id") == challenge_payload.at("challenge_id"), "request challenge id");
        if (stale) {
            --stale;
            return error(stale_status, stale_status == 410 ? "CHALLENGE_EXPIRED" : "CHALLENGE_STALE");
        }
        if (!recorded_exchange.empty()) {
            test(recorded_exchange == body, "lost response replay has identical proof bytes");
            ++replayed;
            return saved_exchange;
        }
        const auto message = independent_transcript(challenge_payload);
        auto proof = wire.at("proof").get<std::string>();
        test(verifies_p1363(device_key, message, proof), "P-256 proof verifies with independent transcript");
        if (previous_exchange) return *previous_exchange;

        const auto seq = override_seq.value_or(sequence + 1);
        sequence = std::max(sequence, seq);
        if (!allocated) ++allocations;
        allocated = true;
        ++issues;
        const auto issued = override_issued.value_or(time);
        const auto offline_until = reason.empty() ?
            std::min({issued + 604800, key_end, keyset_end, grant_end.value_or(max_time)}) : issued;
        const auto refresh_after = reason.empty() ? std::min(issued + 172800, offline_until) : issued;
        Json payload{{"v", 1}, {"aud", corruption == Corruption::wrong_aud ? "apology.license.staging" : aud},
            {"decision", reason.empty() ? "allow" : "deny"}, {"product", "apology.windows"},
            {"challenge_id", corruption == Corruption::wrong_challenge ? activation_id : str(wire.at("challenge_id"))},
            {"license_id", license_id}, {"activation_id", activation_id}, {"provider", provider},
            {"device_thumbprint", corruption == Corruption::foreign_device ? base64(std::string(32, 'A')) :
                                                                           str(challenge_payload.at("device_thumbprint"))},
            {"reason", reason.empty() ? Json(nullptr) : Json(reason)}, {"seq", seq},
            {"epoch", epoch}, {"keyset_generation", generation}, {"issued_at", issued}, {"refresh_after", refresh_after},
            {"offline_until", offline_until}, {"min_build", min_build},
            {"license_expires_at", grant_end ? Json(*grant_end) : Json(nullptr)},
            {"features", reason.empty() ? Json::array({"win.core", "win.future"}) : Json::array()}};
        const auto& signer = generation == 1 || sign_with_revoked ? first : second;
        const char* signing_kid = generation == 1 || sign_with_revoked ? "lease-test-1" : "lease-test-2";
        auto jws = signer.sign("apology-license-v1", signing_kid, payload);
        if (corruption == Corruption::signature) jws[jws.rfind('.') + 1] = jws[jws.rfind('.') + 1] == 'A' ? 'B' : 'A';
        saved_exchange = success(200, {{"decision", jws}, {"keyset_generation", generation}});
        if (corruption == Corruption::duplicate) saved_exchange.body.insert(1, "\"keyset_generation\":1,");
        vector = {{"root_kid", root_kid}, {"root_public_key", b64(root.pub.data(), root.pub.size())},
                  {"keyset", keyset()}, {"decision", jws}, {"keyset_generation", generation}, {"device_key", device_key},
                  {"challenge", challenge_payload}, {"proof", proof}, {"transcript_hex", to_hex(message)}};
        recorded_exchange = body;
        if (lose_response) {
            lose_response = false;
            return {};
        }
        return saved_exchange;
    }

    static Response success(unsigned status, const Json& value)
    {
        return {status, value.dump(), "application/json", request_id, {}};
    }

    static Response error(unsigned status, const char* code, unsigned retry_after = 0)
    {
        return {status, Json{{"error", {{"code", code}, {"message", "Synthetic response."},
            {"request_id", request_id}, {"retry_after", retry_after ? Json(retry_after) : Json(nullptr)}}}}.dump(),
            "application/json; charset=utf-8", request_id, retry_after ? std::to_string(retry_after) : ""};
    }

    Signer root{0x11}, first{0x22}, second{0x33};
    Json challenge_payload, vector;
    Time time = fixture_time;
    Time keyset_end = fixture_time + 30 * 86400;
    Time key_end = fixture_time + 30 * 86400;
    Time sequence = 0, epoch = 1, generation = 1;
    Time min_build = build;
    std::optional<Time> grant_end, override_seq, override_issued;
    std::string reason, device_key, provider, recorded_exchange;
    Response saved_exchange;
    std::optional<Response> previous_exchange;
    Corruption corruption = Corruption::none;
    unsigned retry = 0, stale_status = 409;
    int stale = 0, calls = 0, challenges = 0, exchanges = 0, replayed = 0, issues = 0, key_fetches = 0;
    int allocations = 0;
    bool allocated = false, offline = false, lose_response = false, wrong_echo = false, sign_with_revoked = false;
    bool timeout = false, service_unavailable = false, replay_challenge = false;
    bool gate = false, entered = false, released = false;
    std::mutex mutex;
    std::condition_variable changed;
};

std::string file_text(const std::filesystem::path& path, std::size_t limit)
{
    std::ifstream input(path, std::ios::binary);
    test(static_cast<bool>(input), "fixture file can be read");
    std::string text(limit + 1, '\0');
    input.read(text.data(), static_cast<std::streamsize>(text.size()));
    test(!input.bad() && input.gcount() <= static_cast<std::streamsize>(limit), "fixture file within limit");
    text.resize(static_cast<std::size_t>(input.gcount()));
    return text;
}

void put_file(const std::filesystem::path& path, const std::string& bytes)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    test(static_cast<bool>(out), "fixture file written");
}

Decision import_vector(const Json& vector)
{
    fields(vector, {"root_kid", "root_public_key", "keyset", "decision", "keyset_generation",
                    "device_key", "challenge", "proof", "transcript_hex"});
    const Trust trust{aud, kid(vector.at("root_kid")), unb64(str(vector.at("root_public_key")), 32)};
    const auto keys = verify_keyset(trust, str(vector.at("keyset")));
    const auto token = envelope(str(vector.at("decision")), "apology-license-v1", lease_limit);
    const auto decision = verify_decision(trust, keys, token);
    const auto sec1 = unb64(str(vector.at("device_key")), 65);
    const auto thumb = fingerprint({reinterpret_cast<const char*>(sec1.data()), sec1.size()});
    const auto& payload = vector.at("challenge");
    const auto act = payload.at("activation_id").is_null() ? std::nullopt :
                     std::optional<std::string>(id(payload.at("activation_id")));
    const auto request_build = integer(payload.at("build"), 1, max_counter);
    const auto c = challenge(payload, trust, request_build, thumb, act);
    const auto message = transcript(trust, c, request_build);
    test(to_hex(message) == vector.at("transcript_hex"), "external hex transcript");
    test(verifies_p1363(str(vector.at("device_key")), message, str(vector.at("proof"))), "external P1363 signature");
    test(decision.thumbprint == thumb && decision.challenge == c.id &&
         (!act || decision.activation == *act) && valid_at(keys, decision.issued) &&
         decision.generation == integer(vector.at("keyset_generation"), 1, max_counter) &&
         c.expires - challenge_ttl <= decision.issued && decision.issued < c.expires, "external signed context");
    return decision;
}

void import_vectors(const Json& document)
{
    if (!document.contains("devices")) {
        (void)import_vector(document);
        pass("imported v1 vector");
        return;
    }

    const auto& device = document.at("devices").at("windows");
    for (const std::string kind : {"allow", "deny"}) {
        const auto& response = device.at(kind + "_response");
        const auto decision = import_vector({
            {"root_kid", document.at("root_kid")}, {"root_public_key", document.at("root_public_key")},
            {"keyset", document.at("keyset_response").at("keyset")}, {"decision", response.at("decision")},
            {"keyset_generation", response.at("keyset_generation")}, {"device_key", device.at("device_key")},
            {"challenge", device.at("challenge")}, {"proof", device.at("proof_p1363")},
            {"transcript_hex", device.at("proof_transcript_hex")},
        });
        test(decision.reason.empty() == (kind == "allow"), "backend vector decision kind");
        std::cout << "PASS original fixtures/v1 Windows " << kind << ": keyset, decision, transcript and P1363\n";
    }
}

void lifecycle(const std::optional<std::filesystem::path>& export_path)
{
    Profile profile;
    auto clock = std::make_shared<Clock>();
    auto issuer = std::make_shared<Issuer>();
    const auto config = issuer->config(profile, clock, issuer);
    Client client(config);
    expect(client.check(Feature::core), Status::not_activated, "no offline first activation");
    issuer->lose_response = true;
    const auto activated = client.activate(sale_key).get();
    expect(activated, Status::allowed, "activation with lost response");
    Rights active_session;
    active_session.publish(activated);
    test(active_session.allows(Feature::core) && activated.checked_at == issuer->time &&
         !activated.license_expires_at, "verified activation grants the current session and exposes signed dates");
    auto expired_result = activated;
    expired_result.valid_until_tick = session_tick();
    Rights expired_session;
    expired_session.publish(expired_result);
    test(!expired_session.allows(Feature::core), "an elapsed session deadline blocks use");
    test(issuer->replayed == 1 && issuer->exchanges == 2 && issuer->issues == 1 && issuer->allocations == 1,
         "single issue and exact proof replay");
    test(issuer->provider == "windows_software", "software KSP path");
    import_vector(issuer->vector);
    if (export_path) put_file(*export_path, issuer->vector.dump(2));
    pass("CNG P-256 activation, exact PoP, lost response replay, vector schema");

    Client restarted(config);
    const int requests = issuer->calls;
    issuer->offline = true;
    expect(restarted.check(Feature::core), Status::allowed, "offline from DPAPI cache");
    expect(restarted.check(Feature::capture), Status::feature_missing, "missing feature");
    const auto snapshot = restarted.check_features();
    expect(snapshot, Status::allowed, "batch snapshot");
    test(snapshot.features == feature_bit(Feature::core) && snapshot.valid_until_tick > clock->sample().monotonic_ms,
         "snapshot contains only signed features and a future deadline");
    Profile copied_profile;
    std::filesystem::create_directories(copied_profile.path);
    std::filesystem::create_directories(copied_profile.checkpoint());
    std::filesystem::copy_file(profile.path / L"state.dpapi", copied_profile.path / L"state.dpapi");
    std::filesystem::copy_file(profile.checkpoint() / L"checkpoint.dpapi",
                               copied_profile.checkpoint() / L"checkpoint.dpapi");
    const Client copied(issuer->config(copied_profile, clock, issuer));
    test(copied.check(Feature::core).status != Status::allowed, "copied activation files do not grant a different profile");
    Rights copied_session;
    copied_session.publish(copied.refresh_for_launch().get());
    test(!copied_session.allows(Feature::core), "a new profile cannot start from copied activation files");
    expect(restarted.refresh_if_due().get(), Status::not_due, "early automatic refresh");
    test(requests == issuer->calls, "offline check and early menu did not use transport");
    Rights new_session;
    new_session.publish(snapshot);
    test(!new_session.allows(Feature::core), "a cached allow never opens a new session");
    const auto offline_launch = restarted.refresh_for_launch().get();
    expect(offline_launch, Status::unavailable, "offline launch before refresh_after");
    new_session.publish(offline_launch);
    active_session.publish(offline_launch);
    test(issuer->calls > requests && !new_session.allows(Feature::core) &&
         active_session.allows(Feature::core), "offline restart is blocked and current session is preserved");
    issuer->offline = false;
    issuer->timeout = true;
    const auto timed_out = restarted.refresh_for_launch().get();
    new_session.publish(timed_out);
    test(timed_out.code == "NETWORK_TIMEOUT" && !new_session.allows(Feature::core),
         "a timeout cannot authorize launch");
    issuer->timeout = false;
    issuer->service_unavailable = true;
    const auto unavailable = restarted.refresh_for_launch().get();
    expect(unavailable, Status::unavailable, "service unavailable on startup");
    new_session.publish(unavailable);
    active_session.publish(unavailable);
    test(unavailable.code == "SERVICE_UNAVAILABLE" && unavailable.retry_after == 30 &&
         !new_session.allows(Feature::core) && active_session.allows(Feature::core),
         "HTTP 503 honors Retry-After and opens no session");
    issuer->service_unavailable = false;
    clock->advance(31);
    issuer->time += 31;
    new_session.publish(restarted.refresh_for_launch().get());
    test(new_session.allows(Feature::core), "retry opens a new session despite refresh_after");
    const int exchanges_before_replay = issuer->exchanges;
    issuer->replay_challenge = true;
    expect(restarted.refresh_for_launch().get(), Status::invalid_response, "previous challenge rejected");
    test(issuer->exchanges == exchanges_before_replay, "no proof for a previous launch challenge");
    issuer->replay_challenge = false;
    issuer->previous_exchange = issuer->saved_exchange;
    Rights replayed_session;
    const auto prior = restarted.refresh_for_launch().get();
    expect(prior, Status::invalid_response, "signed answer from the previous challenge rejected");
    replayed_session.publish(prior);
    test(!replayed_session.allows(Feature::core), "replaying a signed answer does not open a session");
    issuer->previous_exchange.reset();
    issuer->offline = true;
    pass("DPAPI cache reopening, offline feature checks, early refresh schedule");

    clock->advance(172800 + 21600);
    issuer->time += 172800 + 21600;
    expect(client.refresh_if_due().get(), Status::unavailable, "due refresh with lost network");
    expect(client.refresh_if_due().get(), Status::backoff, "automatic retry waits");
    expect(restarted.check(Feature::core), Status::allowed, "network error preserves lease");
    issuer->offline = false;
    issuer->retry = 37;
    const auto throttled = client.refresh().get();
    expect(throttled, Status::unavailable, "throttled manual refresh");
    test(throttled.retry_after == 37, "Retry-After parsed");
    expect(restarted.refresh().get(), Status::backoff, "Retry-After survives another client");
    clock->advance(37);
    issuer->time += 37;
    expect(client.refresh().get(), Status::allowed, "manual refresh works after Retry-After");
    const auto state_path = profile.path / L"state.dpapi";
    const auto before_deny = file_text(state_path, 1024 * 1024);
    pass("automatic refresh, offline outage, backoff and Retry-After");

    issuer->reason = "LICENSE_REVOKED";
    ++issuer->epoch;
    const auto deny = client.refresh().get();
    expect(deny, Status::denied, "signed deny");
    test(deny.code == issuer->reason, "deny reason returned");
    active_session.publish(deny);
    test(!active_session.allows(Feature::core), "a verified revocation locks the current session");
    expect(restarted.check(Feature::core), Status::denied, "deny survives restart");
    const auto denied_snapshot = restarted.check_features();
    expect(denied_snapshot, Status::denied, "deny invalidates the snapshot");
    test(denied_snapshot.features == 0 && denied_snapshot.valid_until_tick == 0, "deny clears every feature");
    const auto checkpoint_path = profile.checkpoint() / L"checkpoint.dpapi";
    put_file(state_path, before_deny);
    put_file(checkpoint_path, before_deny);
    issuer->offline = true;
    Rights rolled_back_session;
    rolled_back_session.publish(restarted.check_features());
    rolled_back_session.publish(restarted.refresh_for_launch().get());
    test(!rolled_back_session.allows(Feature::core), "restoring both files cannot authorize an offline launch");
    issuer->offline = false;
    expect(restarted.refresh_for_launch().get(), Status::denied, "fresh deny after full state restore");
    const auto refreshed_deny = file_text(state_path, 1024 * 1024);
    put_file(checkpoint_path, before_deny);
    expect(restarted.check(Feature::core), Status::rollback, "checkpoint rollback fails closed");
    issuer->override_seq = issuer->sequence - 1;
    issuer->reason.clear();
    expect(restarted.refresh().get(), Status::rollback, "lower seq cannot replace deny after checkpoint rollback");
    put_file(checkpoint_path, refreshed_deny);
    put_file(state_path, before_deny);
    expect(restarted.check(Feature::core), Status::rollback, "state rollback fails closed");
    issuer->override_seq = issuer->sequence;
    expect(restarted.refresh().get(), Status::rollback, "same seq with changed JWS cannot replace deny");
    issuer->override_seq.reset();
    --issuer->epoch;
    expect(restarted.refresh().get(), Status::rollback, "new seq with old epoch cannot replace deny");
    ++issuer->epoch;
    expect(restarted.refresh().get(), Status::allowed, "online recovery after newer signed allow");
    expect(restarted.check(Feature::core), Status::allowed, "new allow restored right");
    pass("signed deny, file rollback, seq and epoch high-water, restoration");

    std::filesystem::remove(state_path);
    expect(restarted.check(Feature::core), Status::rollback, "missing lease file requires online");
    expect(restarted.refresh(activation_id).get(), Status::allowed, "refresh with existing device");
    std::filesystem::remove(state_path);
    std::filesystem::remove(profile.checkpoint() / L"checkpoint.dpapi");
    expect(restarted.check(Feature::core), Status::not_activated, "no locally cached lease");
    expect(restarted.refresh(activation_id).get(), Status::allowed, "refresh with ID after losing cache");
    const auto repeat = restarted.activate(sale_key).get();
    expect(repeat, Status::allowed, "repeat activation recovers cache");
    test(repeat.activation_id == activation_id && issuer->allocations == 1, "existing device, existing slot");
    std::filesystem::rename(state_path, profile.path / L"pending.dpapi");
    expect(restarted.check(Feature::core), Status::allowed, "crash after checkpoint before promotion");
    pass("recovery with retained key, repeat activation on same slot, interrupted atomic commit");

    clock->advance(604799);
    expect(restarted.check(Feature::core), Status::allowed, "one second before deadline");
    clock->advance(1);
    expect(restarted.check(Feature::core), Status::expired, "expiry at exact deadline");
    clock->wall -= 301000;
    expect(restarted.check(Feature::core), Status::clock_untrusted, "wall-clock rollback");
    issuer->time += 604800;
    expect(restarted.refresh().get(), Status::allowed, "fresh decision reanchors wrong wall time");
    expect(restarted.check(Feature::core), Status::allowed, "local right after clock repair");
    pass("exact offline expiry, clock rollback and signed online time recovery");
}

void rejected_inputs()
{
    Profile profile;
    auto clock = std::make_shared<Clock>();
    auto issuer = std::make_shared<Issuer>();
    auto config = issuer->config(profile, clock, issuer);
    Client client(config);
    issuer->wrong_echo = true;
    expect(client.activate(sale_key).get(), Status::invalid_response, "mismatched challenge audience");
    test(issuer->exchanges == 0, "invalid echo rejected before exchange");
    issuer->wrong_echo = false;
    issuer->stale = 1;
    expect(client.activate(sale_key).get(), Status::allowed, "new challenge after 409");
    issuer->stale = 1;
    issuer->stale_status = 410;
    expect(client.refresh().get(), Status::allowed, "new challenge after 410");
    pass("challenge echo validation and bounded re-challenge on 409/410");

    for (const auto corruption : {Corruption::signature, Corruption::foreign_device, Corruption::wrong_challenge,
                                  Corruption::wrong_aud, Corruption::duplicate}) {
        issuer->corruption = corruption;
        const auto expected = corruption == Corruption::signature ? Status::invalid_signature :
            (corruption == Corruption::foreign_device ? Status::device_unavailable : Status::invalid_response);
        expect(client.refresh().get(), expected, "invalid exchange rejected");
        expect(client.check(Feature::core), Status::allowed, "invalid exchange does not erase good lease");
    }
    issuer->corruption = Corruption::none;
    issuer->override_issued = fixture_time + 120;
    expect(client.refresh().get(), Status::invalid_response, "signed issue time at challenge expiry");
    issuer->override_issued.reset();
    --issuer->time;
    expect(client.refresh().get(), Status::rollback, "issued_at older than previous accepted decision");
    ++issuer->time;
    Profile second;
    const Client foreign(issuer->config(second, clock, issuer));
    expect(foreign.refresh(activation_id).get(), Status::device_unavailable, "no key for foreign activation id");
    expect(foreign.activate(sale_key).get(), Status::server_error, "different key cannot occupy existing slot");
    expect(foreign.refresh(activation_id).get(), Status::invalid_response, "foreign thumbprint cannot be signed");
    pass("tampered JWS, duplicate JSON, wrong audience, binding, device and issued_at");
}

void rotation()
{
    Profile profile;
    auto clock = std::make_shared<Clock>();
    auto issuer = std::make_shared<Issuer>();
    const auto config = issuer->config(profile, clock, issuer);
    Client client(config);
    expect(client.activate(sale_key).get(), Status::allowed, "activate before rotation");
    issuer->generation = 2;
    auto newer = config;
    newer.embedded_keyset = issuer->keyset();
    expect(Client(newer).check(Feature::core), Status::allowed, "published rotation keeps first key");
    expect(client.refresh().get(), Status::allowed, "new key using cached rotation");
    issuer->generation = 3;
    issuer->sign_with_revoked = true;
    expect(client.refresh().get(), Status::invalid_signature, "revoked signing key");
    expect(client.check(Feature::core), Status::allowed, "previous token from unaffected signing key still works");

    Profile victim;
    auto second_issuer = std::make_shared<Issuer>();
    const auto config_victim = second_issuer->config(victim, clock, second_issuer);
    Client old_client(config_victim);
    expect(old_client.activate(sale_key).get(), Status::allowed, "activate with subsequently revoked key");
    second_issuer->generation = 3;
    second_issuer->sign_with_revoked = true;
    expect(old_client.refresh().get(), Status::invalid_signature, "rotation discovered over keyset GET");
    test(second_issuer->key_fetches == 1, "new generation fetches keyset");
    expect(old_client.check(Feature::core), Status::invalid_signature, "cached allow from revoked key blocked");
    second_issuer->sign_with_revoked = false;
    expect(old_client.refresh().get(), Status::allowed, "restored with new key");
    second_issuer->keyset_end -= 1;
    auto equivocation = config_victim;
    equivocation.embedded_keyset = second_issuer->keyset();
    expect(Client(equivocation).check(Feature::core), Status::rollback, "same generation with differing JWS");
    expect(old_client.check(Feature::core), Status::allowed, "equivocating publication not persisted");
    pass("keyset rotation, generation fetch, revocation, generation equivocation");
}


void deadlines_and_threads()
{
    Profile profile;
    auto clock = std::make_shared<Clock>();
    auto issuer = std::make_shared<Issuer>();
    issuer->grant_end = fixture_time + 500;
    issuer->key_end = fixture_time + 600;
    issuer->keyset_end = fixture_time + 700;
    Client client(issuer->config(profile, clock, issuer));
    expect(client.activate(sale_key).get(), Status::allowed, "short grant activation");
    expect(client.check(Feature::core), Status::allowed, "short grant valid");
    clock->advance(500);
    expect(client.check(Feature::core), Status::expired, "temporary grant clamps offline_until");

    issuer->grant_end.reset();
    issuer->time += 500;
    issuer->gate = true;
    auto pending = client.refresh();
    {
        std::unique_lock<std::mutex> lock(issuer->mutex);
        const auto waiting = issuer->changed.wait_for(lock, std::chrono::seconds(5), [&] { return issuer->entered; });
        if (!waiting) {
            issuer->released = true;
            issuer->changed.notify_all();
        }
        test(waiting, "worker entered transport without waiting on caller");
    }
    try {
        expect(client.refresh().get(), Status::busy, "second in-flight exchange excluded");
        expect(client.check(Feature::core), Status::expired, "local check during blocked transport");
    } catch (...) {
        {
            std::lock_guard<std::mutex> lock(issuer->mutex);
            issuer->released = true;
        }
        issuer->changed.notify_all();
        pending.wait();
        throw;
    }
    {
        std::lock_guard<std::mutex> lock(issuer->mutex);
        issuer->released = true;
    }
    issuer->changed.notify_all();
    expect(pending.get(), Status::allowed, "worker completed");
    clock->advance(100);
    expect(client.check(Feature::core), Status::expired, "signing key expiry clamps offline_until");

    Profile keyset_bound;
    issuer = std::make_shared<Issuer>();
    clock = std::make_shared<Clock>();
    issuer->keyset_end = fixture_time + 700;
    Client short_keyset(issuer->config(keyset_bound, clock, issuer));
    expect(short_keyset.activate(sale_key).get(), Status::allowed, "short keyset");
    clock->advance(700);
    expect(short_keyset.check(Feature::core), Status::expired, "keyset expiry clamps offline_until");
    Profile renewal;
    issuer = std::make_shared<Issuer>();
    clock = std::make_shared<Clock>();
    issuer->keyset_end = fixture_time + 6 * 86400;
    Client renew(issuer->config(renewal, clock, issuer));
    expect(renew.activate(sale_key).get(), Status::allowed, "initial lease before proactive renewal");
    issuer->generation = 2;
    issuer->keyset_end = fixture_time + 30 * 86400;
    expect(renew.refresh_if_due().get(), Status::not_due, "only keyset renewal is due");
    test(issuer->key_fetches == 1 && issuer->exchanges == 1, "proactive keyset GET without proof exchange");
    expect(renew.check(Feature::core), Status::allowed, "older lease still valid after proactive renewal");

    issuer->reason = "UPDATE_REQUIRED";
    issuer->min_build = build + 1;
    expect(renew.refresh().get(), Status::denied, "signed update required");
    expect(renew.check(Feature::core), Status::denied, "signed deny blocks before issuer key expiration");
    pass("grant/key/keyset expiry, proactive renewal, build deny and concurrency");
}

void platform_selection_and_urls()
{
    Profile profile;
    auto clock = std::make_shared<Clock>();
    auto issuer = std::make_shared<Issuer>();
    Client client(issuer->config(profile, clock, issuer, false));
    expect(client.activate(sale_key).get(), Status::allowed, "TPM preference or software fallback");
    expect(client.check(Feature::core), Status::allowed, "selected provider remains usable");
    std::cout << "PASS default provider selection (" << issuer->provider << ")\n";
    for (const auto* origin : {L"http://example.com", L"https://user@example.com", L"https://example.com:65536",
                               L"https://example.com/v1", L"https://example.com?other"}) {
        bool rejected = false;
        try { (void)make_https_transport(origin); }
        catch (const std::invalid_argument&) { rejected = true; }
        test(rejected, "invalid HTTPS origin rejected");
    }
    (void)make_https_transport(L"https://example.com:443");
    pass("HTTPS origin validation");
}

Json read_command()
{
    std::string line;
    if (!std::getline(std::cin, line)) throw std::runtime_error("backend test input closed");
    return parse(line, keyset_limit + lease_limit + 4096);
}

void send_message(const Json& message)
{
    std::cout << message.dump() << std::endl;
}

// The runner relays only local test requests. Staging calls WinHTTP directly.
class BackendRelay final : public Transport {
public:
    Response send(Route route, const std::string& body, std::size_t limit) override
    {
        const char* path = route == Route::keyset ? "/v1/keyset" :
            (route == Route::exchanges ? "/v1/exchanges" : "/v1/challenges");
        send_message({{"route", path}, {"body", body}, {"limit", limit}});
        const auto reply = read_command();
        return {reply.at("status").get<unsigned>(), reply.at("body").get<std::string>(),
                reply.at("content_type").get<std::string>(), reply.at("request_id").get<std::string>(),
                reply.at("retry_after").get<std::string>(), reply.at("rejected").get<bool>()};
    }
};

class BackendClock final : public TestClock {
public:
    ClockSample sample() const override
    {
        const auto sample = windows_clock();
        return {sample.unix_ms + offset, sample.monotonic_ms + offset};
    }

    Time offset = 0;
};

void backend_session()
{
    const auto settings = read_command();
    Config config;
    const auto configured_aud = settings.at("aud").get<std::string>();
    const bool local = configured_aud == audience(Environment::test);
    config.environment = local ? Environment::test : Environment::staging;
    if (configured_aud == audience(Environment::production)) {
        config = windows_release_config();
        test(config.environment == Environment::production, "build the stand with the production config");
    }
    test(configured_aud == audience(config.environment), "unexpected backend audience");
    if (config.environment != Environment::production) {
        config.build = settings.at("build").get<std::uint32_t>();
        config.root_kid = settings.at("root_kid").get<std::string>();
        config.root_public_key = settings.at("root_public_key").get<std::string>();
        config.embedded_keyset = settings.at("keyset").get<std::string>();
    }
    const auto clock = std::make_shared<BackendClock>();
    if (local) {
        config.test_clock = clock;
        config.test_software_key = settings.value("software_key", false);
        config.transport = std::make_shared<BackendRelay>();
    } else if (config.environment == Environment::staging) {
        const auto origin = settings.at("license_origin").get<std::string>();
        config.transport = make_https_transport(std::wstring(origin.begin(), origin.end()));
    }

    Profile initial(config.environment), replacement(config.environment);
    const auto delivery = local ? std::make_unique<Profile>(config.environment) : nullptr;
    send_message({{"ready", true}});
    for (;;) {
        const auto command = read_command();
        const auto action = command.at("action").get<std::string>();
        if (action == "exit") return;
        config.profile = local && action == "download" ? delivery->label :
            command.value("replacement", false) ? replacement.label : initial.label;
        auto client_config = config;
        if (action == "check") client_config.transport.reset();
        Client client(std::move(client_config));

        Result result(Status::invalid_input);
        if (action == "activate") result = client.activate(command.at("license_key").get<std::string>()).get();
        else if (local && action == "download") result = client.authorize_download(command.contains("license_key") ?
            std::optional<std::string>(command.at("license_key").get<std::string>()) : std::nullopt).get();
        else if (action == "refresh") result = client.refresh().get();
        else if (action == "launch") result = client.refresh_for_launch().get();
        else if (action == "check") {
            if (local && command.value("expire", false)) clock->offset = 7 * 24 * 60 * 60 * 1000LL;
            result = client.check(command.value("capture", false) ? Feature::capture : Feature::core);
        }
        Json reply{{"status", static_cast<int>(result.status)}, {"code", result.code}, {"activation_id", result.activation_id}};
        if (result.download) {
            const auto version = command.at("version").get<std::string>();
            const auto range = command.at("range").get<std::string>();
            const auto headers = result.download->archive_proof(range);
            reply["session"] = {{"challenge_id", result.download->challenge_id()}, {"version", version},
                {"proof", result.download->session_proof(version)}};
            reply["headers"] = {{"X-Apology-Request", headers.request_id}, {"X-Apology-Time", headers.timestamp},
                {"X-Apology-Proof", headers.proof}, {"Range", range}};
        }
        send_message(reply);
    }
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    try {
        sodium_ready();
        const std::wstring mode = argc > 1 ? argv[1] : L"--self-test";
        if (mode == L"--vector" && argc == 3) {
            import_vectors(parse(file_text(argv[2], keyset_limit + lease_limit + 4096), keyset_limit + lease_limit + 4096));
        } else if (mode == L"--self-test" && argc <= 3) {
            const auto export_path = argc == 3 ? std::optional<std::filesystem::path>(argv[2]) : std::nullopt;
            lifecycle(export_path);
            rejected_inputs();
            rotation();
            deadlines_and_threads();
            platform_selection_and_urls();
        } else if (mode == L"--backend-session" && argc == 2) {
            backend_session();
        } else if (mode == L"--https-get" && argc == 3) {
            auto transport = make_https_transport(argv[2]);
            const auto response = transport->send(Route::keyset, "", keyset_limit);
            test(response.status != 0 && !response.rejected, "HTTPS probe returned an HTTP status with platform TLS");
            std::cout << "HTTPS GET /v1/keyset status " << response.status << '\n';
        } else {
            std::cerr << "Usage: apology-license-stand [--self-test [export.json] | --vector manifest.json | "
                         "--backend-session | --https-get ORIGIN]\n";
            return 2;
        }
        return 0;
    } catch (const Fault& failure) {
        std::cerr << "FAIL protocol/platform validation status " << static_cast<int>(failure.status) << '\n';
    } catch (const std::exception& failure) {
        std::cerr << "FAIL " << failure.what() << '\n';
    }
    return 1;
}
