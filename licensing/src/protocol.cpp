#include "internal.hpp"
#include <apology/obfuscation.hpp>

#include <sodium.h>
#include <algorithm>
#include <limits>

namespace apology::licensing::detail {

void require(bool value, Status error)
{
    if (!value) throw Fault(error);
}

void sodium_ready()
{
    static const bool ready = sodium_init() >= 0;
    require(ready, Status::device_unavailable);
}

std::string b64(const unsigned char* data, std::size_t count)
{
    constexpr int variant = sodium_base64_VARIANT_URLSAFE_NO_PADDING;
    std::string encoded(sodium_base64_encoded_len(count, variant), '\0');
    sodium_bin2base64(encoded.data(), encoded.size(), data, count, variant);
    encoded.pop_back();
    return encoded;
}

Bytes unb64(std::string_view input, std::size_t expected)
{
    constexpr int variant = sodium_base64_VARIANT_URLSAFE_NO_PADDING;
    require(!input.empty());
    Bytes bytes(input.size());
    std::size_t count = 0;
    require(sodium_base642bin(bytes.data(), bytes.size(), input.data(), input.size(),
                             nullptr, &count, nullptr, variant) == 0);
    require((expected == 0 || count == expected) && b64(bytes.data(), count) == input);
    bytes.resize(count);
    return bytes;
}

Digest sha256(std::string_view input)
{
    Digest digest;
    crypto_hash_sha256(digest.data(), reinterpret_cast<const unsigned char*>(input.data()), input.size());
    return digest;
}

std::string fingerprint(std::string_view input)
{
    const auto digest = sha256(input);
    return b64(digest.data(), digest.size());
}

Json parse(std::string_view text, std::size_t limit)
{
    require(text.size() <= limit && text.substr(0, 3) != "\xef\xbb\xbf");
    std::vector<std::set<std::string>> properties;
    const auto callback = [&](int depth, Json::parse_event_t event, Json& value) {
        require(depth <= 16);
        switch (event) {
        case Json::parse_event_t::object_start: properties.emplace_back(); break;
        case Json::parse_event_t::key: require(properties.back().insert(str(value)).second); break;
        case Json::parse_event_t::object_end: properties.pop_back(); break;
        default: break;
        }
        return true;
    };
    auto value = Json::parse(text.begin(), text.end(), callback, false);
    require(!value.is_discarded());
    return value;
}

void fields(const Json& value, std::initializer_list<const char*> names)
{
    require(value.is_object() && value.size() == names.size());
    for (const auto* name : names) require(value.contains(name));
}

std::string str(const Json& value)
{
    require(value.is_string());
    return value.get<std::string>();
}

Time integer(const Json& value, Time low, Time high)
{
    require(value.is_number_integer());
    if (value.is_number_unsigned()) require(value.get<std::uint64_t>() <= static_cast<std::uint64_t>(high));
    const auto number = value.get<Time>();
    require(low <= number && number <= high);
    return number;
}

std::string id(const Json& value)
{
    auto s = str(value);
    require(s.size() == 36 && s[14] == '4' && std::string_view("89ab").find(s[19]) != std::string::npos);
    for (std::size_t i = 0; i != s.size(); ++i) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        require(dash ? s[i] == '-' : std::string_view("0123456789abcdef").find(s[i]) != std::string::npos);
    }
    return s;
}

bool slug(std::string_view value, std::size_t max)
{
    return !value.empty() && value.size() <= max &&
           value.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") == std::string_view::npos;
}

std::string kid(const Json& value)
{
    auto name = str(value);
    require(slug(name, 32));
    return name;
}

std::string audience(Environment environment)
{
    switch (environment) {
    case Environment::production: return "apology.license.prod";
    case Environment::staging: return "apology.license.staging";
    case Environment::test: return "apology.license.test";
    }
    throw Fault(Status::invalid_input);
}

static std::string_view as_text(const Bytes& bytes)
{
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

Envelope envelope(std::string_view token, std::string_view type, std::size_t limit)
{
    require(token.size() <= limit);
    const auto first = token.find('.');
    require(first != std::string_view::npos);
    const auto second = token.find('.', first + 1);
    require(second != std::string_view::npos);
    const auto header_bytes = unb64(token.substr(0, first));
    const auto header = parse(as_text(header_bytes), limit);
    fields(header, {"alg", "typ", "kid"});
    require(header["alg"] == "Ed25519" && str(header["typ"]) == type);
    return {std::string(token.substr(0, second)), kid(header["kid"]),
            unb64(token.substr(first + 1, second - first - 1)), unb64(token.substr(second + 1), 64)};
}

static Json signed_payload(const Envelope& token, const Bytes& key, std::size_t limit)
{
    require(key.size() == crypto_sign_PUBLICKEYBYTES &&
            crypto_sign_verify_detached(token.signature.data(),
                reinterpret_cast<const unsigned char*>(token.signing_input.data()),
                token.signing_input.size(), key.data()) == 0, Status::invalid_signature);
    return parse(as_text(token.payload), limit);
}

Keyset verify_keyset(const Trust& trust, const std::string& jws)
{
    const auto token = envelope(jws, "apology-keyset-v1", keyset_limit);
    require(token.kid == trust.root_kid, Status::invalid_signature);
    const auto value = signed_payload(token, trust.root_key, keyset_limit);
    fields(value, {"v", "aud", "generation", "iat", "exp", "keys", "revoked_kids"});
    require(integer(value["v"], 1, 1) == 1 && value["aud"] == trust.aud);
    Keyset result{jws, integer(value["generation"], 1, max_counter),
                  integer(value["iat"], 0, max_time), integer(value["exp"], 0, max_time), {}, {}};
    require(result.iat < result.exp && result.exp <= result.iat + 7776000);
    require(value["keys"].is_array() && value["keys"].size() <= 16 &&
            value["revoked_kids"].is_array() && value["revoked_kids"].size() <= 256);
    for (const auto& row : value["keys"]) {
        fields(row, {"kid", "public_key", "not_before", "not_after"});
        Key key{unb64(str(row["public_key"]), 32), integer(row["not_before"], 0, max_time),
                integer(row["not_after"], 0, max_time)};
        require(key.not_before < key.not_after && result.keys.emplace(kid(row["kid"]), std::move(key)).second);
    }
    for (const auto& row : value["revoked_kids"]) {
        const auto name = kid(row);
        require(result.keys.count(name) == 0 && result.revoked.insert(name).second);
    }
    return result;
}

bool valid_at(const Keyset& keys, Time time)
{
    return keys.iat <= time && time < keys.exp;
}

APOLOGY_OBFUSCATE Decision verify_decision(const Trust& trust, const Keyset& keys, const Envelope& token)
{
    const auto key = keys.keys.find(token.kid);
    require(key != keys.keys.end() && keys.revoked.count(token.kid) == 0, Status::invalid_signature);
    const auto value = signed_payload(token, key->second.public_key, lease_limit);
    fields(value, {"v", "aud", "decision", "reason", "product", "challenge_id", "license_id",
                   "activation_id", "device_thumbprint", "provider", "seq", "epoch", "issued_at",
                   "refresh_after", "offline_until", "license_expires_at", "min_build", "features",
                   "keyset_generation"});
    require(integer(value["v"], 1, 1) == 1 && value["aud"] == trust.aud && value["product"] == product);
    Decision d{id(value["license_id"]), id(value["activation_id"]), id(value["challenge_id"]),
        str(value["device_thumbprint"]), str(value["provider"]), {}, integer(value["seq"], 1, max_counter),
        integer(value["epoch"], 1, max_counter), integer(value["keyset_generation"], 1, max_counter),
        integer(value["issued_at"], 0, max_time), integer(value["refresh_after"], 0, max_time),
        integer(value["offline_until"], 0, max_time), std::nullopt,
        integer(value["min_build"], 1, max_counter), {}};
    unb64(d.thumbprint, 32);
    require(d.provider == "windows_tpm" || d.provider == "windows_software");
    require(d.generation <= keys.generation && key->second.not_before <= d.issued && d.issued < key->second.not_after);
    const auto& expires = value["license_expires_at"];
    if (!expires.is_null()) d.license_end = integer(expires, 0, max_time);
    require(value["features"].is_array());
    if (value["decision"] == "deny") {
        d.reason = str(value["reason"]);
        static const std::set<std::string> reasons{"LICENSE_REVOKED", "LICENSE_EXPIRED", "CUSTOMER_DISABLED",
                                                   "ACTIVATION_RESET", "UPDATE_REQUIRED"};
        require(reasons.count(d.reason) != 0 && value["features"].empty() &&
                d.refresh == d.issued && d.offline == d.issued);
        return d;
    }
    require(value["decision"] == "allow" && value["reason"].is_null() && !value["features"].empty());
    const Time limit = std::min({d.issued + ttl, d.license_end.value_or(max_time), key->second.not_after, keys.exp});
    require(d.issued < d.offline && d.offline <= limit &&
            (d.generation != keys.generation || d.offline == limit) &&
            d.refresh == std::min(d.issued + refresh_period, d.offline));
    for (const auto& feature : value["features"]) {
        const auto name = str(feature);
        require(!name.empty() && name.size() <= 64 && name.front() >= 'a' && name.front() <= 'z' &&
                name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_.") == std::string::npos &&
                (d.features.empty() || d.features.back() < name));
        d.features.push_back(name);
    }
    return d;
}

Challenge challenge(const Json& value, const Trust& trust, Time build, std::string_view thumbprint,
                    const std::optional<std::string>& activation)
{
    fields(value, {"challenge_id", "nonce", "aud", "op", "product", "build", "device_thumbprint",
                   "activation_id", "expires_at"});
    require(value["aud"] == trust.aud && value["op"] == (activation ? "refresh" : "activate") &&
            value["product"] == product && integer(value["build"], 1, max_counter) == build &&
            str(value["device_thumbprint"]) == thumbprint);
    require(activation ? id(value["activation_id"]) == *activation : value["activation_id"].is_null());
    auto nonce = str(value["nonce"]);
    unb64(nonce, 32);
    return {id(value["challenge_id"]), std::move(nonce), std::string(thumbprint), activation.value_or(""),
            integer(value["expires_at"], challenge_ttl, max_time)};
}

std::string transcript(const Trust& trust, const Challenge& value, Time build)
{
    return "APOLOGY-DEVICE-PROOF-V1\n" + trust.aud + '\n' +
        (value.activation.empty() ? "activate" : "refresh") + '\n' + product + '\n' +
        std::to_string(build) + '\n' + value.id + '\n' + value.nonce + '\n' + value.thumbprint + '\n' +
        (value.activation.empty() ? "-" : value.activation) + '\n' + std::to_string(value.expires);
}

} // namespace apology::licensing::detail
