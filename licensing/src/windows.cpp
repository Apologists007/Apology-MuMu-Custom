#include "internal.hpp"
#include "apology/rights.hpp"

#ifdef APOLOGY_PRODUCTION_LICENSE
#include "apology_production_license.hpp"
#else
#include "apology/staging.hpp"
#endif

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <dpapi.h>
#include <ncrypt.h>
#include <sddl.h>
#include <shlobj.h>
#include <winhttp.h>

#include <algorithm>
#include <cstring>
#include <utility>

namespace apology::licensing {
std::int64_t session_tick() noexcept { return static_cast<std::int64_t>(GetTickCount64()); }
}

namespace apology::licensing::detail {
namespace {

template<class T> struct Local {
    T* value = nullptr;
    ~Local() { LocalFree(value); }
};

struct Handle {
    HANDLE value;
    ~Handle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};

struct CryptHandle {
    NCRYPT_HANDLE value = 0;
    ~CryptHandle() { if (value) NCryptFreeObject(value); }
    NCRYPT_HANDLE release() { return std::exchange(value, 0); }
};

constexpr std::size_t protected_limit = 1024 * 1024;
constexpr std::size_t plaintext_limit = protected_limit - 4096;

std::wstring widen(std::string_view input)
{
    return {input.begin(), input.end()}; // Restricted ASCII identifiers.
}

Bytes read_blob(const std::filesystem::path& path)
{
    Handle file{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    if (file.value == INVALID_HANDLE_VALUE) {
        require(GetLastError() == ERROR_FILE_NOT_FOUND, Status::storage_error);
        return {};
    }
    LARGE_INTEGER length{};
    require(GetFileSizeEx(file.value, &length) && length.QuadPart >= 0, Status::storage_error);
    if (length.QuadPart > protected_limit || length.QuadPart == 0) return {0};
    Bytes bytes(static_cast<std::size_t>(length.QuadPart));
    DWORD count = 0;
    require(ReadFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) &&
            count == bytes.size(), Status::storage_error);
    return bytes;
}

DATA_BLOB as_blob(std::string_view input)
{
    return {static_cast<DWORD>(input.size()), reinterpret_cast<BYTE*>(const_cast<char*>(input.data()))};
}

Json unprotect(const Bytes& bytes, std::string_view scope)
{
    if (bytes.empty()) return {};
    auto entropy = as_blob(scope);
    DATA_BLOB input{static_cast<DWORD>(bytes.size()), const_cast<BYTE*>(bytes.data())}, output{};
    if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output))
        return {};
    Local<BYTE> cleanup{output.pbData};
    try {
        return parse({reinterpret_cast<char*>(output.pbData), output.cbData}, plaintext_limit);
    } catch (const Fault&) {
        return {};
    }
}

void replace(const std::filesystem::path& from, const std::filesystem::path& to)
{
    require(MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH),
            Status::storage_error);
}

void write_blob(const std::filesystem::path& temp, const std::filesystem::path& dest, const Bytes& bytes)
{
    {
        Handle file{CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
        DWORD count = 0;
        require(file.value != INVALID_HANDLE_VALUE &&
                WriteFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) &&
                count == bytes.size() && FlushFileBuffers(file.value), Status::storage_error);
    }
    replace(temp, dest);
}

std::wstring current_user_sid()
{
    Handle token{INVALID_HANDLE_VALUE};
    HANDLE raw_token = nullptr;
    require(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw_token), Status::storage_error);
    token.value = raw_token;
    DWORD size = 0;
    GetTokenInformation(token.value, TokenUser, nullptr, 0, &size);
    Bytes buffer(size);
    require(size && GetTokenInformation(token.value, TokenUser, buffer.data(), size, &size), Status::storage_error);
    const auto* user = reinterpret_cast<const TOKEN_USER*>(buffer.data());
    Local<wchar_t> sid;
    require(ConvertSidToStringSidW(user->User.Sid, &sid.value), Status::storage_error);
    return sid.value;
}

Bytes public_blob(NCRYPT_KEY_HANDLE key)
{
    Bytes bytes(sizeof(BCRYPT_ECCKEY_BLOB) + 64);
    DWORD written = 0;
    require(NCryptExportKey(key, 0, BCRYPT_ECCPUBLIC_BLOB, nullptr, bytes.data(),
            static_cast<DWORD>(bytes.size()), &written, NCRYPT_SILENT_FLAG) == ERROR_SUCCESS &&
            written == bytes.size(), Status::device_unavailable);
    BCRYPT_ECCKEY_BLOB header;
    std::memcpy(&header, bytes.data(), sizeof(header));
    require(header.dwMagic == BCRYPT_ECDSA_PUBLIC_P256_MAGIC && header.cbKey == 32, Status::device_unavailable);
    return bytes;
}

Bytes sign(NCRYPT_KEY_HANDLE key, Digest hash)
{
    Bytes signature(64);
    DWORD written = 0;
    require(NCryptSignHash(key, nullptr, hash.data(), static_cast<DWORD>(hash.size()), signature.data(),
            static_cast<DWORD>(signature.size()), &written, NCRYPT_SILENT_FLAG) == ERROR_SUCCESS &&
            written == signature.size(), Status::device_unavailable);
    return signature;
}

bool probe_absent(SECURITY_STATUS status)
{
    return status == NTE_BAD_KEYSET || status == NTE_NO_KEY || status == NTE_NOT_FOUND;
}

} // namespace

std::string new_challenge_id()
{
    std::array<unsigned char, 16> bytes{};
    require(BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()),
                            BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0, Status::device_unavailable);
    bytes[6] = (bytes[6] & 0x0f) | 0x40;
    bytes[8] = (bytes[8] & 0x3f) | 0x80;
    constexpr char hex[] = "0123456789abcdef";
    std::string value;
    value.reserve(36);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) value += '-';
        value += hex[bytes[i] >> 4];
        value += hex[bytes[i] & 0x0f];
    }
    return value;
}

Device::Device(std::uintptr_t key, std::string type) : provider(std::move(type)), key_(key) {}
Device::~Device() { if (key_) NCryptFreeObject(key_); }
Device::Device(Device&& other) noexcept : provider(std::move(other.provider)), key_(std::exchange(other.key_, 0)) {}

Device Device::open(const std::wstring& name, const std::string& bound, bool create, bool software_only)
{
    CryptHandle tpm;
    CryptHandle software;
    const auto tpm_status = software_only || bound == "windows_software" ? NTE_NOT_SUPPORTED :
        NCryptOpenStorageProvider(&tpm.value, MS_PLATFORM_CRYPTO_PROVIDER, 0);
    const auto software_status = bound == "windows_tpm" ? NTE_NOT_SUPPORTED :
        NCryptOpenStorageProvider(&software.value, MS_KEY_STORAGE_PROVIDER, 0);
    const auto reopen = [&](CryptHandle& provider, CryptHandle& key) {
        if (!provider.value) return false;
        const auto status = NCryptOpenKey(provider.value, &key.value, name.c_str(), 0, NCRYPT_SILENT_FLAG);
        require(status == ERROR_SUCCESS || probe_absent(status), Status::device_unavailable);
        return status == ERROR_SUCCESS;
    };
    CryptHandle key;
    if (tpm_status == ERROR_SUCCESS && reopen(tpm, key)) return Device(key.release(), "windows_tpm");
    if (software_status == ERROR_SUCCESS && reopen(software, key)) return Device(key.release(), "windows_software");
    require(create && bound.empty(), Status::device_unavailable);

    const auto make = [&](CryptHandle& provider, const char* type) -> std::optional<Device> {
        CryptHandle generated;
        auto status = NCryptCreatePersistedKey(provider.value, &generated.value, NCRYPT_ECDSA_P256_ALGORITHM,
                                               name.c_str(), 0, 0);
        if (status != ERROR_SUCCESS) return std::nullopt;
        DWORD no_export = 0;
        status = NCryptSetProperty(generated.value, NCRYPT_EXPORT_POLICY_PROPERTY,
                                   reinterpret_cast<BYTE*>(&no_export), sizeof(no_export), 0);
        // Platform KSPs can enforce non-exportability without implementing this property.
        if (status != ERROR_SUCCESS && (type == std::string_view("windows_software") ||
                                        (status != NTE_NOT_SUPPORTED && status != NTE_NOT_FOUND)))
            return std::nullopt;
        if (NCryptFinalizeKey(generated.value, NCRYPT_SILENT_FLAG) != ERROR_SUCCESS) return std::nullopt;
        Device result(generated.release(), type);
        try {
            result.prove_locally();
        } catch (const Fault&) {
            if (NCryptDeleteKey(result.key_, NCRYPT_SILENT_FLAG) == ERROR_SUCCESS) result.key_ = 0;
            else throw;
            return std::nullopt;
        }
        return result;
    };
    if (tpm_status == ERROR_SUCCESS) {
        if (auto result = make(tpm, "windows_tpm")) return std::move(*result);
    }
    if (software_status == ERROR_SUCCESS) {
        if (auto result = make(software, "windows_software")) return std::move(*result);
    }
    throw Fault(Status::device_unavailable);
}

std::string Device::public_key() const
{
    const auto blob = public_blob(key_);
    std::array<unsigned char, 65> sec1{};
    sec1[0] = 4;
    std::copy(blob.begin() + sizeof(BCRYPT_ECCKEY_BLOB), blob.end(), sec1.begin() + 1);
    return b64(sec1.data(), sec1.size());
}

std::string Device::thumbprint() const
{
    const auto sec1 = unb64(public_key(), 65);
    return fingerprint({reinterpret_cast<const char*>(sec1.data()), sec1.size()});
}

std::string Device::proof(std::string_view message) const
{
    const auto signature = sign(key_, sha256(message));
    return b64(signature.data(), signature.size());
}

void Device::prove_locally() const
{
    Digest hash;
    require(BCryptGenRandom(nullptr, hash.data(), static_cast<ULONG>(hash.size()),
                            BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0, Status::device_unavailable);
    auto signature = sign(key_, hash);
    auto blob = public_blob(key_);
    struct Algorithm {
        BCRYPT_ALG_HANDLE value = nullptr;
        ~Algorithm() { if (value) BCryptCloseAlgorithmProvider(value, 0); }
    } algorithm;
    struct KeyHandle {
        BCRYPT_KEY_HANDLE value = nullptr;
        ~KeyHandle() { if (value) BCryptDestroyKey(value); }
    } key;
    require(BCryptOpenAlgorithmProvider(&algorithm.value, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) == 0 &&
            BCryptImportKeyPair(algorithm.value, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key.value, blob.data(),
                                static_cast<ULONG>(blob.size()), 0) == 0 &&
            BCryptVerifySignature(key.value, nullptr, hash.data(), static_cast<ULONG>(hash.size()),
                                  signature.data(), static_cast<ULONG>(signature.size()), 0) == 0,
            Status::device_unavailable);
}

ClockSample windows_clock()
{
    FILETIME file{};
    GetSystemTimePreciseAsFileTime(&file);
    const auto wall = (static_cast<std::int64_t>(file.dwHighDateTime) << 32) | file.dwLowDateTime;
    return {(wall - 116444736000000000LL) / 10000, static_cast<std::int64_t>(GetTickCount64())};
}

std::filesystem::path profile_path(Environment env, std::string_view profile)
{
    PWSTR local = nullptr;
    const auto status = SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local);
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> cleanup(local, CoTaskMemFree);
    require(SUCCEEDED(status), Status::storage_error);
    const std::filesystem::path home(local);
    if (env == Environment::test) return home / L"Apology" / L"LicensingTests" / widen(profile);
    return home / L"Apology" / L"Licensing" / widen(audience(env)) / widen(profile);
}

std::wstring key_name(std::string_view aud, std::string_view profile)
{
    return L"Apology.License.v1." + widen(aud) + L"." + widen(profile);
}

static void ensure_profile(const std::filesystem::path& path)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    require(!ec, Status::storage_error);
    const auto sddl = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;" + current_user_sid() + L")";
    Local<void> descriptor;
    require(ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1,
            &descriptor.value, nullptr), Status::storage_error);
    SECURITY_ATTRIBUTES security{sizeof(security), descriptor.value, FALSE};
    require(CreateDirectoryW(path.c_str(), &security) || GetLastError() == ERROR_ALREADY_EXISTS,
            Status::storage_error);
    const auto flags = GetFileAttributesW(path.c_str());
    require(flags != INVALID_FILE_ATTRIBUTES && (flags & FILE_ATTRIBUTE_DIRECTORY) &&
            !(flags & FILE_ATTRIBUTE_REPARSE_POINT), Status::storage_error);
}

FileLock::FileLock(const std::filesystem::path& path, bool try_only) : handle_(INVALID_HANDLE_VALUE)
{
    Handle file{CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            nullptr, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    require(file.value != INVALID_HANDLE_VALUE, Status::storage_error);
    OVERLAPPED lock{};
    if (!LockFileEx(file.value, LOCKFILE_EXCLUSIVE_LOCK | (try_only ? LOCKFILE_FAIL_IMMEDIATELY : 0),
                    0, 1, 0, &lock))
        throw Fault(GetLastError() == ERROR_LOCK_VIOLATION && try_only ? Status::busy : Status::storage_error);
    handle_ = std::exchange(file.value, INVALID_HANDLE_VALUE);
}

FileLock::~FileLock()
{
    OVERLAPPED lock{};
    UnlockFileEx(handle_, 0, 1, 0, &lock);
    CloseHandle(handle_);
}

Store::Store(std::filesystem::path directory, std::string scope)
    : path(std::move(directory)), scope_(std::move(scope)) {}

std::filesystem::path Store::checkpoint_path() const
{
    return path.parent_path() / (path.filename().wstring() + L".checkpoint");
}

void Store::prepare() const
{
    ensure_profile(path);
    ensure_profile(checkpoint_path());
}

Record Store::read() const
{
    const auto current = path / L"state.dpapi";
    const auto staged = path / L"pending.dpapi";
    const auto blob = read_blob(current);
    const auto checkpoint = read_blob(checkpoint_path() / L"checkpoint.dpapi");
    auto previous = unprotect(checkpoint, scope_);
    if (previous.is_object()) {
        if (checkpoint == blob) return {std::move(previous), true};
        if (checkpoint == read_blob(staged)) {
            replace(staged, current);
            return {std::move(previous), true};
        }
    }
    auto candidate = unprotect(blob, scope_);
    // After a mismatch, keep the most recent surviving committed high-water marks
    // for online recovery. A prepared file alone never supplies rights or floors.
    if (previous.is_object() && (!candidate.is_object() ||
        previous.value("serial", Time{0}) >= candidate.value("serial", Time{0})))
        return {std::move(previous), false};
    return {std::move(candidate), blob.empty() && checkpoint.empty()};
}

void Store::write(const Json& state) const
{
    auto versioned = state;
    const auto serial = state.value("serial", Time{0});
    require(serial >= 0 && serial < INT64_MAX, Status::storage_error);
    versioned["serial"] = serial + 1;
    const auto plain = versioned.dump();
    require(plain.size() <= plaintext_limit, Status::storage_error);
    auto input = as_blob(plain);
    auto entropy = as_blob(scope_);
    DATA_BLOB output{};
    require(CryptProtectData(&input, L"Apology License v1", &entropy, nullptr, nullptr,
                             CRYPTPROTECT_UI_FORBIDDEN, &output), Status::storage_error);
    Local<BYTE> cleanup{output.pbData};
    const Bytes blob(output.pbData, output.pbData + output.cbData);
    require(blob.size() <= protected_limit, Status::storage_error);

    // Checkpoint replacement is the commit point. A reader can finish an interrupted promotion.
    const auto pending = path / L"pending.dpapi";
    const auto temporary = path / L"state.tmp";
    write_blob(temporary, pending, blob);
    const auto checkpoint = checkpoint_path();
    write_blob(checkpoint / L"state.tmp", checkpoint / L"checkpoint.dpapi", blob);
    replace(pending, path / L"state.dpapi");
}

} // namespace apology::licensing::detail

namespace apology::licensing {
namespace {

struct Internet {
    HINTERNET value;
    ~Internet() { if (value) WinHttpCloseHandle(value); }
};

std::string header(HINTERNET request, DWORD query, const wchar_t* name = WINHTTP_HEADER_NAME_BY_INDEX)
{
    wchar_t value[256]{};
    DWORD bytes = sizeof(value);
    if (!WinHttpQueryHeaders(request, query, name, value, &bytes, WINHTTP_NO_HEADER_INDEX)) return {};
    std::string ascii;
    for (std::size_t i = 0; i < bytes / sizeof(wchar_t); ++i) {
        if (value[i] < 0x20 || value[i] > 0x7e) return {};
        ascii.push_back(static_cast<char>(value[i]));
    }
    return ascii;
}

class WinHttp final : public Transport {
public:
    explicit WinHttp(std::wstring origin)
    {
        constexpr std::wstring_view scheme = L"https://";
        constexpr std::wstring_view letters = L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-";
        if (origin.compare(0, scheme.size(), scheme) != 0) throw std::invalid_argument("HTTPS origin required");
        auto authority = origin.substr(scheme.size());
        if (!authority.empty() && authority.back() == L'/') authority.pop_back();
        const auto colon = authority.find(L':');
        host_ = authority.substr(0, colon);
        if (host_.empty() || host_.size() > 253 || host_.find_first_not_of(letters) != std::wstring::npos)
            throw std::invalid_argument("Invalid HTTPS host");
        if (colon == std::wstring::npos) return;
        const auto port = authority.substr(colon + 1);
        if (port.empty() || port.size() > 5 || port.find_first_not_of(L"0123456789") != std::wstring::npos)
            throw std::invalid_argument("Invalid HTTPS port");
        const auto number = std::stoul(port);
        if (number == 0 || number > 65535) throw std::invalid_argument("Invalid HTTPS port");
        port_ = static_cast<INTERNET_PORT>(number);
    }

    Response send(Route route, const std::string& body, std::size_t limit) override
    {
        using detail::request_limit;
        if (body.size() > request_limit) return {};
        const bool get = route == Route::keyset;
        const wchar_t* path = get ? L"/v1/keyset" :
            (route == Route::exchanges ? L"/v1/exchanges" : L"/v1/challenges");
        Internet session{WinHttpOpen(L"Apology Licensing/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
        if (!session.value || !WinHttpSetTimeouts(session.value, 5000, 5000, 5000, 5000)) return {};
        DWORD tls = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
        if (!WinHttpSetOption(session.value, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls, sizeof(tls))) {
            tls = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
            if (!WinHttpSetOption(session.value, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls, sizeof(tls))) return {};
        }
        Internet connection{WinHttpConnect(session.value, host_.c_str(), port_, 0)};
        if (!connection.value) return {};
        Internet request{WinHttpOpenRequest(connection.value, get ? L"GET" : L"POST", path, nullptr,
                                           WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
        DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
        if (!request.value || !WinHttpSetOption(request.value, WINHTTP_OPTION_DISABLE_FEATURE, &disabled,
                                               sizeof(disabled))) return {};
        const wchar_t* headers = get ? L"Accept: application/json\r\n" :
                                      L"Accept: application/json\r\nContent-Type: application/json\r\n";
        const auto length = static_cast<DWORD>(body.size());
        const auto start = GetTickCount64();
        const auto transport_failure = [](DWORD error) {
            Response response;
            response.timed_out = error == ERROR_WINHTTP_TIMEOUT;
            return response;
        };
        if (!WinHttpSendRequest(request.value, headers, static_cast<DWORD>(-1),
                                length ? const_cast<char*>(body.data()) : WINHTTP_NO_REQUEST_DATA,
                                length, length, 0) || !WinHttpReceiveResponse(request.value, nullptr))
            return transport_failure(GetLastError());

        DWORD status = 0, size = sizeof(status);
        if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) return {};
        Response response{status, {}, header(request.value, WINHTTP_QUERY_CONTENT_TYPE),
                          header(request.value, WINHTTP_QUERY_CUSTOM, L"X-Request-Id"),
                          header(request.value, WINHTTP_QUERY_CUSTOM, L"Retry-After")};
        char block[4096];
        while (GetTickCount64() - start < 25000) {
            DWORD count = 0;
            if (!WinHttpReadData(request.value, block, sizeof(block), &count)) {
                // The POST may have committed even if its body was lost.
                if (status == 429 || status == 503) break;
                return transport_failure(GetLastError());
            }
            if (count == 0) return response;
            if (response.body.size() + count > limit) {
                response.body.clear();
                response.rejected = true;
                return response;
            }
            response.body.append(block, count);
        }
        response.body.clear();
        return (status == 429 || status == 503) ? response : transport_failure(ERROR_WINHTTP_TIMEOUT);
    }

private:
    std::wstring host_;
    INTERNET_PORT port_ = INTERNET_DEFAULT_HTTPS_PORT;
};

} // namespace

Config windows_release_config()
{
#ifdef APOLOGY_PRODUCTION_LICENSE
    Config config;
    config.environment = Environment::production;
    config.build = APOLOGY_WINDOWS_BUILD;
    config.root_kid = production_root_kid;
    config.root_public_key = production_root_public_key;
    config.embedded_keyset = production_keyset;
    config.transport = make_https_transport(production_origin);
    return config;
#else
    return staging_config(true);
#endif
}

std::shared_ptr<Transport> make_https_transport(const std::wstring& origin)
{
    return std::make_shared<WinHttp>(origin);
}

} // namespace apology::licensing
