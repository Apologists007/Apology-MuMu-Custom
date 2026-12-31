#include "setup.hpp"
#include "internal.hpp"
#include "setup_config.hpp"
#include <sodium.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <regex>

namespace setup {
namespace protocol = apology::licensing::detail;

void require(bool condition, const wchar_t* message) { if (!condition) throw Error{message}; }

void Control::checkpoint(bool interrupt)
{
    if (cancelled) throw Cancelled{};
    if (!paused) return;
    if (interrupt) throw Paused{};
    report({L"Загрузка на паузе", L"Загруженные данные сохранены.", 0, 0, 0, true});
    std::unique_lock lock(mutex);
    changed.wait(lock, [&] { return !paused || cancelled; });
    if (cancelled) throw Cancelled{};
}

void Control::wait(unsigned seconds, const std::wstring& reason)
{
    const auto deadline = GetTickCount64() + 1000ULL * seconds;
    while (GetTickCount64() < deadline) {
        checkpoint();
        const auto now = GetTickCount64();
        if (now >= deadline) break;
        report({L"Ожидаем повторного подключения", reason + L". Повтор через " +
            std::to_wstring((deadline - now + 999) / 1000) + L" с.", 0, 0, 0, true});
        std::unique_lock lock(mutex);
        changed.wait_for(lock, std::chrono::seconds(1), [&] { return cancelled || paused; });
    }
}

void Control::wake() { std::lock_guard lock(mutex); changed.notify_all(); }

std::wstring wide(const std::string& value)
{
    if (value.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
    require(size > 0, L"Недопустимая кодировка текста.");
    std::wstring result(size, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(), size);
    return result;
}

std::string utf8(const std::wstring& value)
{
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    require(size > 0, L"Недопустимая кодировка текста.");
    std::string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(), size, nullptr, nullptr);
    return result;
}

fs::path known(REFKNOWNFOLDERID id)
{
    PWSTR value = nullptr;
    require(SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &value)), L"Windows не вернула путь папки пользователя.");
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> memory(value, CoTaskMemFree);
    return fs::path(value);
}

fs::path self()
{
    std::wstring value(32768, L'\0');
    const auto count = GetModuleFileNameW(nullptr, value.data(), static_cast<DWORD>(value.size()));
    require(count && count < value.size(), L"Не удалось определить путь установщика.");
    value.resize(count);
    return value;
}

std::wstring win_path(const fs::path& path)
{
    auto native = fs::path(path).make_preferred().wstring();
    if (native.size() < 248 || !path.is_absolute() || native.rfind(LR"(\\?\)", 0) == 0) return native;
    if (native.rfind(LR"(\\)", 0) == 0) return LR"(\\?\UNC\)" + native.substr(2);
    return LR"(\\?\)" + native;
}

bool plain(const fs::path& path, bool directory)
{
    const auto attributes = GetFileAttributesW(win_path(path).c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const auto code = GetLastError();
        require(code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND, L"Windows отказала в доступе к файлам установки.");
        return false;
    }
    require(!(attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) &&
        ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) == directory, L"Обнаружена ссылка или неожиданный тип файла в папке установки.");
    return true;
}

void directories(const fs::path& path, bool create)
{
    if (path.empty() || path == path.root_path()) return;
    directories(path.parent_path(), create);
    if (plain(path, true)) return;
    if (create) require(CreateDirectoryW(win_path(path).c_str(), nullptr) || (GetLastError() == ERROR_ALREADY_EXISTS && plain(path, true)),
        L"Не удалось создать папку. Выберите каталог, доступный для записи.");
}

Handle open_read(const fs::path& path)
{
    directories(path.parent_path(), false);
    require(plain(path, false), L"В папке установки отсутствует необходимый файл.");
    Handle file(CreateFileW(win_path(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    require(file.valid() && GetFileInformationByHandle(file, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)), L"Не удалось открыть файл для проверки.");
    return Handle(std::exchange(file.value, INVALID_HANDLE_VALUE));
}

Count length(HANDLE file)
{
    LARGE_INTEGER size{};
    require(GetFileSizeEx(file, &size) && size.QuadPart >= 0, L"Не удалось определить размер файла.");
    return static_cast<Count>(size.QuadPart);
}

void seek(HANDLE file, Count offset)
{
    LARGE_INTEGER position{};
    position.QuadPart = static_cast<LONGLONG>(offset);
    require(SetFilePointerEx(file, position, nullptr, FILE_BEGIN), L"Не удалось изменить позицию в архиве.");
}

void read(HANDLE file, void* data, DWORD size)
{
    DWORD got = 0;
    require(ReadFile(file, data, size, &got, nullptr) && got == size, L"Не удалось полностью прочитать файл.");
}

void write(HANDLE file, const void* data, DWORD size)
{
    DWORD wrote = 0;
    require(WriteFile(file, data, size, &wrote, nullptr) && wrote == size, L"Не удалось записать файл. Проверьте свободное место.");
}

std::string hash(HANDLE file, bool hex, Control* control)
{
    crypto_hash_sha256_state sha;
    crypto_hash_sha256_init(&sha);
    seek(file, 0);
    std::vector<unsigned char> buffer(256 * 1024);
    for (auto remaining = length(file); remaining;) {
        if (control) control->checkpoint();
        const auto count = static_cast<DWORD>((std::min)(remaining, Count(buffer.size())));
        read(file, buffer.data(), count);
        crypto_hash_sha256_update(&sha, buffer.data(), count);
        remaining -= count;
    }
    unsigned char digest[32];
    crypto_hash_sha256_final(&sha, digest);
    if (!hex) return protocol::b64(digest, sizeof(digest));
    char value[65];
    sodium_bin2hex(value, sizeof(value), digest, sizeof(digest));
    return value;
}

void space(const fs::path& directory, Count bytes)
{
    fs::path existing = directory;
    while (existing != existing.root_path() && !plain(existing, true)) existing = existing.parent_path();
    ULARGE_INTEGER available{};
    require(GetDiskFreeSpaceExW(existing.c_str(), &available, nullptr, nullptr) && available.QuadPart >= bytes,
        L"На диске недостаточно свободного места для загрузки и установки.");
}

std::vector<unsigned> version_numbers(const std::string& value)
{
    static const std::regex grammar(R"((0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})(-[a-z0-9]+(\.[a-z0-9]+)*)?)");
    std::smatch match;
    require(value.size() <= 48 && std::regex_match(value, match, grammar), L"Неподдерживаемый номер выпуска Apology.");
    return {static_cast<unsigned>(std::stoul(match[1])), static_cast<unsigned>(std::stoul(match[2])),
        static_cast<unsigned>(std::stoul(match[3])), match[4].matched ? 0u : 1u};
}

const std::vector<std::string>& managed()
{
    static const std::vector<std::string> paths = {"generic/ApologyPlugin.dll", "generic/ApologyCapture.exe",
        "ApologyVulkan/ReShade64.dll", "ApologyVulkan/ReShade64.json", "ApologyLauncher.exe", "Apology.release", "ApologyUpdater.exe"};
    return paths;
}
}
