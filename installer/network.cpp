#include "setup.hpp"
#include "internal.hpp"
#include "apology_production_license.hpp"
#include "setup_config.hpp"
#include <winhttp.h>
#include <sodium.h>
#include <charconv>
#include <cwchar>

namespace setup {
namespace sdk = apology::licensing;
namespace protocol = sdk::detail;
using protocol::Json;

namespace {
struct NetworkError {};
struct Internet {
    HINTERNET handle;
    explicit Internet(HINTERNET value) : handle(value) { if (!handle) throw NetworkError{}; }
    ~Internet() { WinHttpCloseHandle(handle); }
    Internet(const Internet&) = delete;
    operator HINTERNET() const { return handle; }
};

struct Endpoint { const wchar_t* host; INTERNET_PORT port; DWORD flags; };

Endpoint endpoint()
{
#ifdef APOLOGY_SETUP_TESTS
    wchar_t port[8]{};
    const auto size = GetEnvironmentVariableW(L"APOLOGY_SETUP_TEST_PORT", port, static_cast<DWORD>(std::size(port)));
    if (size && size < std::size(port)) {
        const auto value = std::wcstoul(port, nullptr, 10);
        if (value && value < 65536) return {L"127.0.0.1", static_cast<INTERNET_PORT>(value), 0};
    }
#endif
    return {delivery_host, INTERNET_DEFAULT_HTTPS_PORT, WINHTTP_FLAG_SECURE};
}

struct Request {
    Endpoint target = endpoint();
    Internet internet{WinHttpOpen(L"ApologySetup/102", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0)};
    Internet connection{WinHttpConnect(internet, target.host, target.port, 0)};
    Internet request;
    DWORD status = 0;

    Request(const wchar_t* method, const std::wstring& path, const std::wstring& headers, std::string data = {},
            Endpoint destination = endpoint())
        : target(destination), request(WinHttpOpenRequest(connection, method, path.c_str(), nullptr, WINHTTP_NO_REFERER,
              WINHTTP_DEFAULT_ACCEPT_TYPES, target.flags))
    {
        DWORD disable = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
        const DWORD size = static_cast<DWORD>(data.size());
        if (!WinHttpSetTimeouts(request, 5000, 5000, 7000, 5000) ||
            !WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable)) ||
            !WinHttpSendRequest(request, headers.c_str(), static_cast<DWORD>(headers.size()),
                data.empty() ? nullptr : data.data(), size, size, 0) || !WinHttpReceiveResponse(request, nullptr))
            throw NetworkError{};
        DWORD status_size = sizeof(status);
        if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX)) throw NetworkError{};
    }

    std::wstring header(DWORD field) const
    {
        wchar_t buffer[256]{};
        DWORD size = sizeof(buffer);
        if (!WinHttpQueryHeaders(request, field, nullptr, buffer, &size, nullptr)) return {};
        return buffer;
    }

    DWORD read(void* buffer, DWORD size) const
    {
        DWORD got = 0;
        if (!WinHttpReadData(request, buffer, size, &got)) throw NetworkError{};
        return got;
    }

    std::string body() const
    {
        std::string result;
        char buffer[2048];
        while (const auto got = read(buffer, sizeof(buffer))) {
            require(result.size() + got <= 16384, L"Ответ сервера загрузки слишком велик.");
            result.append(buffer, got);
        }
        return result;
    }

    unsigned retry_after(std::int64_t now) const
    {
        constexpr unsigned max_retry_after = 300;
        const auto value = utf8(header(WINHTTP_QUERY_RETRY_AFTER));
        unsigned seconds = 0;
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), seconds);
        if (parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size()) {
            require(seconds <= max_retry_after, L"Сервер попросил повторить загрузку позже. Откройте мастер через несколько минут.");
            return (std::max)(1u, seconds);
        }
        SYSTEMTIME date{};
        FILETIME file{};
        if (WinHttpTimeToSystemTime(wide(value).c_str(), &date) && SystemTimeToFileTime(&date, &file)) {
            const ULARGE_INTEGER ticks{{file.dwLowDateTime, file.dwHighDateTime}};
            const auto when = static_cast<std::int64_t>(ticks.QuadPart / 10000000) - 11644473600LL;
            require(when - now <= max_retry_after, L"Сервер попросил повторить загрузку позже. Откройте мастер через несколько минут.");
            return static_cast<unsigned>((std::max)(std::int64_t{1}, when - now));
        }
        return 60;
    }
};

std::string failure(const Request& request)
{
    try { return protocol::str(protocol::parse(request.body(), 16384).at("error").at("code")); }
    catch (const std::exception&) { return {}; }
}

std::wstring license_error(const sdk::Result& result)
{
    const auto& code = result.code;
    if (code == "DEVICE_LIMIT" || code == "DEVICE_RETIRED" || code == "ACTIVATION_MISMATCH" ||
        result.status == sdk::Status::device_unavailable)
        return L"Лицензия привязана к другому устройству или ключ устройства недоступен. Обратитесь в поддержку.";
    if (code == "LICENSE_EXPIRED" || result.status == sdk::Status::expired) return L"Срок действия лицензии истёк.";
    if (result.status == sdk::Status::not_activated) return L"Введите лицензионный ключ Apology.";
    if (result.status == sdk::Status::invalid_input) return L"Проверьте формат ключа Apology (AP1-…).";
    if (result.status == sdk::Status::update_required) return L"Эта версия установщика устарела. Скачайте актуальный ApologySetup.exe.";
    if (result.status == sdk::Status::backoff || result.retry_after)
        return L"Сервер просит повторить активацию через " + std::to_wstring(result.retry_after) + L" с.";
    if (result.status == sdk::Status::denied || result.status == sdk::Status::feature_missing ||
        result.status == sdk::Status::allowed || code == "ACTIVATION_DENIED" || code == "ACTIVATION_RETIRED")
        return L"Лицензия недействительна или не даёт доступа к Apology для Windows.";
    if (result.status == sdk::Status::storage_error || result.status == sdk::Status::rollback)
        return L"Не удалось открыть профиль лицензии текущего пользователя Windows.";
    if (result.status == sdk::Status::invalid_response || result.status == sdk::Status::invalid_signature)
        return L"Не удалось проверить подлинность ответа сервера лицензий.";
    return L"Сервер лицензий недоступен. Проверьте интернет и повторите попытку.";
}

Release verify_manifest(const Json& session)
{
    const auto envelope = protocol::envelope(protocol::str(session.at("manifest")), "apology-release-v1", 16384);
    const auto pin = protocol::unb64(delivery_public_key, crypto_sign_PUBLICKEYBYTES);
    require(envelope.kid == delivery_kid && crypto_sign_verify_detached(envelope.signature.data(),
        reinterpret_cast<const unsigned char*>(envelope.signing_input.data()), envelope.signing_input.size(), pin.data()) == 0,
        L"Подпись манифеста загрузки недействительна.");
    const auto payload = protocol::parse({reinterpret_cast<const char*>(envelope.payload.data()), envelope.payload.size()}, 4096);
    protocol::fields(payload, {"v", "aud", "product", "version", "bytes", "sha256", "created_at", "test"});
    const auto version = protocol::str(payload.at("version"));
    version_numbers(version);
    protocol::integer(payload.at("created_at"), 1, protocol::max_time);
    const auto digest = protocol::str(payload.at("sha256"));
    protocol::unb64(digest, 32);
    require(protocol::integer(payload.at("v"), 1, 1) == 1 && payload.at("aud") == delivery_audience &&
        payload.at("product") == protocol::product && payload.at("version") == session.at("version") &&
        payload.at("test").is_boolean() && payload.at("test") == delivery_test,
        L"Манифест предназначен для другой версии или среды Apology.");
    return {version, digest, static_cast<Count>(protocol::integer(payload.at("bytes"), 1, 4000000000LL))};
}
}

Release package_manifest(const std::string& token)
{
    const auto envelope = protocol::envelope(token, "apology-release-v1", 16384);
    const auto claims = protocol::parse({reinterpret_cast<const char*>(envelope.payload.data()), envelope.payload.size()}, 4096);
    return verify_manifest(Json{{"manifest", token}, {"version", claims.at("version")}});
}

Client license_client()
{
    sdk::Config config;
    config.build = APOLOGY_WINDOWS_BUILD;
    config.root_kid = production_root_kid;
    config.root_public_key = production_root_public_key;
    config.embedded_keyset = production_keyset;
    config.transport = sdk::make_https_transport(production_origin);
    return Client(std::move(config));
}

std::string diagnostic_request(const std::string& action, const std::string& request, const std::string& report)
{
    auto client = license_client();
    const auto grant = client.authorize_download().get();
    if (!grant.online_verified || !grant.download) throw Error{license_error(grant)};
    const auto proof = grant.download->diagnostics_proof(action, request, report);
    const Json payload{{"challenge_id", grant.download->challenge_id()},
        {"request_id", request == "-" ? Json(nullptr) : Json(request)}, {"proof", proof},
        {"report", report.empty() ? Json(nullptr) : Json::parse(report)}};
    const std::wstring origin = production_origin;
    URL_COMPONENTS url{};
    url.dwStructSize = sizeof(url);
    url.dwHostNameLength = static_cast<DWORD>(-1);
    require(WinHttpCrackUrl(origin.c_str(), 0, 0, &url) && url.nScheme == INTERNET_SCHEME_HTTPS,
        L"Адрес службы диагностики недоступен.");
    const std::wstring host(url.lpszHostName, url.dwHostNameLength);
    const Request answer(L"POST", L"/v1/diagnostics/" + wide(action), L"Content-Type: application/json\r\n",
        payload.dump(), {host.c_str(), url.nPort, WINHTTP_FLAG_SECURE});
    if (answer.status == 404 && action == "pending") return R"({"request":null})";
    require(answer.status == 200, L"Служба диагностики отклонила запрос или временно недоступна.");
    return answer.body();
}

void confirm_license(Client& license, Control& control)
{
    control.checkpoint();
    control.report({L"Подтверждаем установку", L"Проверяем, что лицензия по-прежнему действует."});
    const auto result = license.refresh_for_launch().get();
    if (result.status != sdk::Status::allowed || !result.online_verified || !(result.features & sdk::feature_bit(sdk::Feature::core)))
        throw Error{license_error(result)};
    control.checkpoint();
}

void activate_local_package(Client& license, std::optional<std::string> key, Control& control)
{
    control.checkpoint();
    const auto result = license.authorize_download(std::move(key)).get();
    if (result.status != sdk::Status::allowed || !result.online_verified || !result.download)
        throw Error{license_error(result)};
}

Session authorize(Client& license, std::optional<std::string> key, Control& control, const std::optional<std::string>& version)
{
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        control.checkpoint();
        control.report({L"Проверяем лицензию", L"Подтверждаем ключ и привязку устройства через интернет."});
        auto result = license.authorize_download(std::move(key)).get();
        key.reset();
        if (result.status != sdk::Status::allowed || !result.online_verified || !result.download)
            throw Error{license_error(result)};
        control.checkpoint();
        const auto& grant = result.download;
        const auto body = Json{{"challenge_id", grant->challenge_id()}, {"version", version ? Json(*version) : Json()},
            {"proof", grant->session_proof(version)}}.dump();
        try {
            Request http(L"POST", L"/v1/download-sessions", L"Content-Type: application/json\r\nAccept: application/json\r\n", body);
            if (http.status == 429 || (http.status == 503 && failure(http) != "DOWNLOADS_DISABLED")) {
                if (attempt < 3) {
                    control.wait(http.retry_after(grant->server_time()), L"Сервер загрузки просит подождать");
                    continue;
                }
                throw Error{L"Сервер загрузки временно недоступен. Повторите попытку позже."};
            }
            const bool ota_lookup = version && version->size() > 4 && version->compare(version->size()-4, 4, "-ota") == 0;
            if (http.status == 404 && ota_lookup) throw NoUpdate{};
            if (http.status == 503 || http.status == 404) throw Error{L"Выпуск Apology сейчас недоступен для загрузки."};
            if (http.status == 409) continue;
            require(http.status == 201, L"Сервер отклонил доступ к скачиванию. Проверьте лицензию и время Windows.");
            require(http.header(WINHTTP_QUERY_CONTENT_TYPE).find(L"application/json") == 0,
                L"Сервер вернул неподдерживаемый ответ.");
            const auto session = protocol::parse(http.body(), 16384);
            protocol::fields(session, {"session_id", "expires_at", "version", "manifest", "max_range_bytes"});
            require(protocol::id(session.at("session_id")) == grant->challenge_id() &&
                (!version || ota_lookup || *version == "0.0.0-full2" || session.at("version") == *version),
                L"Получен ответ для другой сессии загрузки.");
            const auto expires = protocol::integer(session.at("expires_at"), grant->server_time() + 1, grant->server_time() + 930);
            const auto block = static_cast<Count>(protocol::integer(session.at("max_range_bytes"), 1, 32 * 1024 * 1024));
            return {verify_manifest(session), block, expires, grant};
        } catch (const NetworkError&) {
            if (attempt == 3) break;
            control.wait(2u << attempt, L"Не удалось связаться с сервером загрузки");
        } catch (const std::exception&) {
            throw Error{L"Не удалось проверить подписанный манифест загрузки."};
        }
    }
    throw Error{L"Нет ответа от сервера загрузки. Проверьте подключение и попробуйте ещё раз."};
}

void download(Client& license, Session session, HANDLE part, Control& control)
{
    const auto expected = session.release;
    Count offset = length(part);
    if (offset > expected.size) {
        seek(part, 0);
        require(SetEndOfFile(part), L"Не удалось очистить повреждённую частичную загрузку.");
        offset = 0;
    }
    unsigned failures = 0;
    unsigned server_retries = 0;
    bool reopen = false;
    std::vector<unsigned char> buffer(65536);
    while (offset < expected.size) {
        control.checkpoint();
        if (reopen || session.authorization->server_time() + 5 >= session.expires) {
            session = authorize(license, std::nullopt, control, expected.version);
            require(session.release.digest == expected.digest && session.release.size == expected.size,
                L"Подписанный выпуск изменился. Начните загрузку заново.");
            reopen = false;
        }
        const Count end = (std::min)(expected.size, offset + session.block) - 1;
        const std::string range = "bytes=" + std::to_string(offset) + '-' + std::to_string(end);
        const auto proof = session.authorization->archive_proof(range);
        const auto started = GetTickCount64();
        const Count initial = offset;
        try {
            Request http(L"GET", L"/v1/downloads/" + wide(session.authorization->challenge_id()) + L"/archive",
                wide("Range: " + range + "\r\nX-Apology-Request: " + proof.request_id + "\r\nX-Apology-Time: " +
                    proof.timestamp + "\r\nX-Apology-Proof: " + proof.proof +
                    "\r\nX-Apology-Max-Retry-After: 300\r\nAccept-Encoding: identity\r\n"));
            if (http.status == 429 || (http.status == 503 && failure(http) != "DOWNLOADS_DISABLED")) {
                require(++server_retries <= 6, L"Сервер скачивания временно недоступен. Загрузка сохранена. Попробуйте позже.");
                control.wait(http.retry_after(session.authorization->server_time()), L"Сервер загрузки просит подождать");
                continue;
            }
            if (http.status == 409) {
                require(++failures <= 6, L"Не удалось возобновить загрузку.");
                continue;
            }
            if (http.status == 403 && !failures) {
                ++failures;
                reopen = true;
                continue;
            }
            const auto content_range = L"bytes " + std::to_wstring(offset) + L"-" + std::to_wstring(end) +
                L"/" + std::to_wstring(expected.size);
            require(http.status == 206 && http.header(WINHTTP_QUERY_CONTENT_RANGE) == content_range &&
                http.header(WINHTTP_QUERY_CONTENT_LENGTH) == std::to_wstring(end - offset + 1) &&
                http.header(WINHTTP_QUERY_CONTENT_ENCODING).empty(), L"Сервер вернул неверный диапазон архива или закрыл доступ.");
            seek(part, offset);
            while (offset <= end) {
                control.report({L"Загружаем Apology", L"Версия " + wide(expected.version), offset, expected.size,
                    static_cast<double>(offset - initial) * 1000 / (std::max)(GetTickCount64() - started, 1ULL), true});
                control.checkpoint(true);
                const auto got = http.read(buffer.data(), static_cast<DWORD>((std::min)(Count(buffer.size()), end - offset + 1)));
                if (!got) throw NetworkError{};
                write(part, buffer.data(), got);
                offset += got;
            }
            failures = 0;
            server_retries = 0;
            require(FlushFileBuffers(part), L"Не удалось сохранить загруженный диапазон на диск.");
        } catch (const Paused&) {
            control.checkpoint();
        } catch (const NetworkError&) {
            if (offset > initial) failures = 0;
            require(++failures <= 6, L"Связь не восстановилась. Проверьте интернет и повторите загрузку.");
            control.wait(1u << failures, L"Связь прервалась. Продолжим с сохранённого байта");
        }
    }
    control.report({L"Проверяем архив", L"Сверяем размер и SHA-256 с подписанным манифестом.", expected.size, expected.size});
    if (length(part) != expected.size || hash(part, false, &control) != expected.digest) {
        seek(part, 0);
        require(SetEndOfFile(part) && FlushFileBuffers(part), L"Не удалось очистить повреждённый архив.");
        throw Error{L"Архив повреждён. SHA-256 не совпадает с подписанным манифестом. Повторите загрузку."};
    }
}

#ifdef APOLOGY_SETUP_TESTS
void offline_transfer(HANDLE part, Count size, const std::string& digest, const std::wstring& mode)
{
    struct Grant final : sdk::DownloadAuthorization {
        std::string id = "11111111-1111-4111-8111-111111111111";
        const std::string& challenge_id() const override { return id; }
        std::string session_proof(const std::optional<std::string>&) const override { return {}; }
        sdk::DownloadHeaders archive_proof(const std::string&) const override { return {protocol::new_challenge_id(), "1", "test"}; }
        std::string diagnostics_proof(const std::string&, const std::string&, const std::string&) const override { return {}; }
        std::int64_t server_time() const override { return 1; }
    };
    Control control;
    auto license = license_client();
    bool interrupted = false;
    std::future<void> resumed;
    control.report = [&](const Status& current) {
        if (mode == L"quota-wait" && current.detail.find(L"Повтор через 300 с.") != std::wstring::npos) {
            interrupted = true;
            control.cancelled = true;
        }
        if (!interrupted && current.received && current.received < current.total) {
            interrupted = true;
            if (mode == L"cancel") control.cancelled = true;
            if (mode == L"pause") {
                control.paused = true;
                resumed = std::async(std::launch::async, [&] { Sleep(200); control.paused = false; control.wake(); });
            }
        }
    };
    try { download(license, {{"0.0.1-test", digest, size}, 32 * 1024 * 1024, 900, std::make_shared<Grant>()}, part, control); }
    catch (const Cancelled&) { require((mode == L"cancel" || mode == L"quota-wait") && interrupted, L"Cancellation was unexpected"); return; }
    if (resumed.valid()) resumed.get();
    require(mode != L"cancel" && mode != L"quota-wait" && (interrupted || mode == L"cached"),
        L"The WinHTTP transfer did not exercise the requested interruption");
}
#endif
}
