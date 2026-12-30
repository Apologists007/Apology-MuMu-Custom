#pragma once

#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace apology::licensing {

enum class Environment { production, staging, test };
enum class Feature { core, capture, performance, sounds, reshade_extras, frame_generation, training_desktop };

enum class Status {
    allowed, denied, feature_missing, expired, update_required, not_activated,
    device_unavailable, clock_untrusted, storage_error, rollback, invalid_response,
    invalid_signature, invalid_input, server_error, unavailable, backoff, busy, not_due
};

struct DownloadHeaders {
    std::string request_id, timestamp, proof;
};

class DownloadAuthorization {
public:
    virtual ~DownloadAuthorization() = default;
    virtual const std::string& challenge_id() const = 0;
    virtual std::string session_proof(const std::optional<std::string>& version) const = 0;
    virtual DownloadHeaders archive_proof(const std::string& range) const = 0;
    virtual std::string diagnostics_proof(const std::string& action, const std::string& request,
                                          const std::string& report) const = 0;
    virtual std::int64_t server_time() const = 0;
};

constexpr std::uint32_t feature_bit(Feature feature)
{
    return std::uint32_t{1} << static_cast<unsigned>(feature);
}

struct Result {
    Status status;
    // Validated service error code or signed deny reason. Never includes service messages or secrets.
    std::string code;
    std::string activation_id;
    std::uint32_t min_build = 0;
    std::uint32_t retry_after = 0;
    // Successful checks include a deadline on the Windows GetTickCount64 clock.
    std::uint32_t features = 0;
    std::int64_t valid_until_tick = 0;
    std::string request_id;
    bool online_verified = false;
    std::optional<std::int64_t> checked_at;
    std::optional<std::int64_t> license_expires_at;
    std::shared_ptr<const DownloadAuthorization> download;

    explicit Result(Status value, std::string reason = {}) : status(value), code(std::move(reason)) {}
};

enum class Route { challenges, exchanges, keyset };

struct Response {
    unsigned status = 0; // Zero means the answer was lost or the transport failed.
    std::string body;
    std::string content_type;
    std::string request_id;
    std::string retry_after;
    bool rejected = false; // The transport received an oversized or malformed response.
    bool timed_out = false;
};

class Transport {
public:
    virtual ~Transport() = default;
    // Runs on a worker. Body is empty for GET /v1/keyset.
    virtual Response send(Route route, const std::string& body, std::size_t response_limit) = 0;
};

std::shared_ptr<Transport> make_https_transport(const std::wstring& origin);

struct ClockSample {
    std::int64_t unix_ms;
    std::int64_t monotonic_ms;
};

class TestClock {
public:
    virtual ~TestClock() = default;
    virtual ClockSample sample() const = 0; // May be called by both a worker and its caller.
};

struct Config {
    Environment environment = Environment::production;
    std::string profile = "default"; // Lowercase letters, digits, '_' or '-', up to 64 characters.
    std::uint32_t build = 0;
    std::string root_kid;
    std::string root_public_key; // Canonical base64url of the 32-byte release trust anchor.
    std::string embedded_keyset; // Root-signed compact JWS supplied at release time.
    std::shared_ptr<Transport> transport;
    std::shared_ptr<const TestClock> test_clock; // Accepted only for Environment::test.
    bool test_software_key = false;              // Accepted only for Environment::test.
};

// Build-selected trust parameters for the Windows release components.
Config windows_release_config();

class Client {
public:
    explicit Client(Config config);

    // Do this at a protected operation boundary. It uses local storage and CNG, with no HTTP.
    Result check(Feature feature) const;
    Result check_features() const;

    // Wait for completion off the UI/render threads. Destruction can wait for the exchange.
    std::future<Result> activate(std::string license_key) const;
    std::future<Result> refresh(std::optional<std::string> activation_id = std::nullopt) const;
    // Mandatory online exchange. Waits briefly if another process is using the profile.
    std::future<Result> refresh_for_launch() const;
    // The key and profile are identical to the client. The proof is scoped to
    // the successful challenge and never exposes a general-purpose signer.
    std::future<Result> authorize_download(std::optional<std::string> license_key = std::nullopt) const;
    // Optional maintenance. Never use a cached result to authorize a launch.
    std::future<Result> refresh_if_due() const;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace apology::licensing
