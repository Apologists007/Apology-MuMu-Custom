#pragma once

#include "apology/licensing.hpp"
#include <json.hpp>

#include <array>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace apology::licensing::detail {

using Json = nlohmann::json;
using Time = std::int64_t;
using Bytes = std::vector<unsigned char>;
using Digest = std::array<unsigned char, 32>;

inline constexpr Time max_time = 4102444800;
inline constexpr Time ttl = 604800;
inline constexpr Time refresh_period = 172800;
inline constexpr Time challenge_ttl = 120;
inline constexpr Time rollback_tolerance = 300;
inline constexpr std::int64_t max_counter = 2147483647;
inline constexpr std::size_t request_limit = 4096;
inline constexpr std::size_t lease_limit = 16384;
inline constexpr std::size_t keyset_limit = 65536;
inline constexpr char product[] = "apology.windows";
std::string new_challenge_id();

struct Fault : std::exception {
    Status status;
    explicit Fault(Status value) : status(value) {}
};

void require(bool value, Status error = Status::invalid_response);
void sodium_ready();
std::string b64(const unsigned char* data, std::size_t count);
Bytes unb64(std::string_view data, std::size_t expected = 0);
Digest sha256(std::string_view input);
std::string fingerprint(std::string_view input);
Json parse(std::string_view text, std::size_t limit);
void fields(const Json& value, std::initializer_list<const char*> names);
std::string str(const Json& value);
Time integer(const Json& value, Time low, Time high);
std::string id(const Json& value);
std::string kid(const Json& value);
bool slug(std::string_view value, std::size_t max);
std::string audience(Environment environment);

struct Trust {
    std::string aud;
    std::string root_kid;
    Bytes root_key;
};

struct Key {
    Bytes public_key;
    Time not_before;
    Time not_after;
};

struct Keyset {
    std::string jws;
    Time generation;
    Time iat;
    Time exp;
    std::map<std::string, Key> keys;
    std::set<std::string> revoked;
};

struct Envelope {
    std::string signing_input;
    std::string kid;
    Bytes payload;
    Bytes signature;
};

Envelope envelope(std::string_view token, std::string_view type, std::size_t limit);
Keyset verify_keyset(const Trust& trust, const std::string& jws);
bool valid_at(const Keyset& keys, Time time);

struct Decision {
    std::string license;
    std::string activation;
    std::string challenge;
    std::string thumbprint;
    std::string provider;
    std::string reason;
    Time seq;
    Time epoch;
    Time generation;
    Time issued;
    Time refresh;
    Time offline;
    std::optional<Time> license_end;
    Time min_build;
    std::vector<std::string> features;
};

Decision verify_decision(const Trust& trust, const Keyset& keys, const Envelope& token);

struct Challenge {
    std::string id;
    std::string nonce;
    std::string thumbprint;
    std::string activation;
    Time expires;
};

Challenge challenge(const Json& value, const Trust& trust, Time build,
                    std::string_view thumbprint, const std::optional<std::string>& activation);
std::string transcript(const Trust& trust, const Challenge& value, Time build);

class Device {
public:
    ~Device();
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    Device(Device&& other) noexcept;
    static Device open(const std::wstring& name, const std::string& provider, bool create, bool software_only);
    std::string public_key() const;
    std::string thumbprint() const;
    std::string proof(std::string_view message) const;
    void prove_locally() const;
    std::string provider;

private:
    Device(std::uintptr_t key, std::string provider);
    std::uintptr_t key_;
};

ClockSample windows_clock();
std::filesystem::path profile_path(Environment env, std::string_view profile);
std::wstring key_name(std::string_view aud, std::string_view profile);

class FileLock {
public:
    explicit FileLock(const std::filesystem::path& path, bool try_only = false);
    ~FileLock();
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
private:
    void* handle_;
};

struct Record {
    Json state;
    bool consistent;
};

class Store {
public:
    Store(std::filesystem::path path, std::string scope);
    void prepare() const;
    Record read() const; // Caller holds state.lock for both read and write.
    void write(const Json& state) const;
    std::filesystem::path path;
    std::filesystem::path checkpoint_path() const;
private:
    std::string scope_;
};

} // namespace apology::licensing::detail
