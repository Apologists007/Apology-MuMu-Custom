#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>

#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <json.hpp>
#include <sodium.h>
#include <apology/obfuscation.hpp>
#include "network-compat.hpp"
#include "components.hpp"

namespace {
namespace fs = std::filesystem;
using Json = nlohmann::json;
using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;

struct ReleaseFile
{
    const char *root;
    const char *path;
    const wchar_t *wide_path;
};

#include "release_configuration.h"

struct LaunchError { std::wstring message; };

[[noreturn]] void file_error(const fs::path &path, const wchar_t *reason)
{
    throw LaunchError{ std::wstring(reason) + L"\n" + path.wstring() };
}

Handle open_item(const fs::path &path, bool directory)
{
    const DWORD access = directory ? FILE_READ_ATTRIBUTES : GENERIC_READ;
    const DWORD sharing = directory ? FILE_SHARE_READ | FILE_SHARE_WRITE : FILE_SHARE_READ;
    const DWORD flags = FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : FILE_FLAG_SEQUENTIAL_SCAN);
    const HANDLE raw = CreateFileW(path.c_str(), access, sharing, nullptr, OPEN_EXISTING, flags, nullptr);
    if (raw == INVALID_HANDLE_VALUE)
        file_error(path, L"Не удалось открыть обязательный файл или каталог. Возможно, выполняется обновление.");
    Handle handle(raw, CloseHandle);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(raw, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != directory)
        file_error(path, L"Обнаружена ссылка или неожиданный тип файла.");
    return handle;
}

class VerifiedFiles
{
public:
    HANDLE open(const fs::path &path)
    {
        hold_directory(path.parent_path());
        files.push_back(open_item(path, false));
        return files.back().get();
    }

private:
    void hold_directory(const fs::path &path)
    {
        if (path == path.root_path())
            return;
        for (const auto &existing : directories)
            if (existing == path)
                return;
        hold_directory(path.parent_path());
        files.push_back(open_item(path, true));
        directories.push_back(path);
    }

    std::vector<fs::path> directories;
    std::vector<Handle> files;
};

unsigned long long file_size(HANDLE file, const fs::path &path)
{
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0)
        file_error(path, L"Не удалось определить размер файла.");
    return size.QuadPart;
}

std::vector<unsigned char> read_small(HANDLE file, const fs::path &path, size_t limit = 65536)
{
    const auto size = file_size(file, path);
    if (size > limit)
        file_error(path, L"Служебный файл слишком велик.");
    std::vector<unsigned char> bytes(static_cast<size_t>(size));
    DWORD received = 0;
    if (!ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &received, nullptr) || received != bytes.size())
        file_error(path, L"Не удалось прочитать служебный файл.");
    return bytes;
}

APOLOGY_OBFUSCATE void verify_file(HANDLE file, const fs::path &path, const Json &entry, std::string_view engine_path = {})
{
    const auto size = file_size(file, path);
    if (!entry.at("bytes").is_number_unsigned())
        file_error(path, L"Размер файла отличается от подписанного выпуска.");
    const auto expected_size = entry.at("bytes").get<unsigned long long>();
#ifndef APOLOGY_NETWORK_RELEASE
    if (!expected_size) file_error(path, L"Размер файла отличается от подписанного выпуска.");
#endif

    crypto_hash_sha256_state state;
    crypto_hash_sha256_init(&state);
    std::array<unsigned char, 65536> buffer;
    unsigned long long remaining = size;
    while (remaining != 0)
    {
        const auto requested = static_cast<DWORD>(remaining < buffer.size() ? remaining : buffer.size());
        DWORD received = 0;
        if (!ReadFile(file, buffer.data(), requested, &received, nullptr) || received == 0)
            file_error(path, L"Не удалось прочитать защищённый файл.");
        crypto_hash_sha256_update(&state, buffer.data(), received);
        remaining -= received;
    }
    unsigned char digest[crypto_hash_sha256_BYTES];
    char hex[2 * sizeof(digest) + 1];
    crypto_hash_sha256_final(&state, digest);
    sodium_bin2hex(hex, sizeof(hex), digest, sizeof(digest));
    const std::string_view hash(hex);
    if (hash != legacy_engine_hash(engine_path) && hash != factory_engine_hash(engine_path) &&
        (entry.at("sha256") != hex || (expected_size && expected_size != size)))
        file_error(path, L"SHA-256 файла отличается от подписанного выпуска.");
}

fs::path reshade_root()
{
    PWSTR program_data = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramData, KF_FLAG_DEFAULT, nullptr, &program_data)))
        throw LaunchError{ L"Windows не вернула путь ProgramData." };
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> data(program_data, CoTaskMemFree);
    return fs::path(data.get()) / L"ReShade";
}

#ifndef APOLOGY_NETWORK_RELEASE
void verify_vulkan_layer(const fs::path &layer_path, VerifiedFiles &held)
{
    DWORD enabled = 1;
    DWORD size = sizeof(enabled);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\Vulkan\\ImplicitLayers",
        layer_path.c_str(), RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, nullptr, &enabled, &size) != ERROR_SUCCESS ||
        enabled != 0)
        file_error(layer_path, L"Проверенный слой ReShade не включён в 64-битной регистрации Vulkan.");

    const auto data = read_small(held.open(layer_path), layer_path);
    const auto layer = Json::parse(data).at("layer");
    if (layer.at("name") != "VK_LAYER_reshade" || layer.at("library_path") != ".\\ReShade64.dll")
        file_error(layer_path, L"Регистрация слоя Vulkan указывает на другой компонент ReShade.");
}
#endif

APOLOGY_OBFUSCATE void verify_release(const fs::path &client, const fs::path &reshade, VerifiedFiles &held)
{
    // Keep the update gate and verified files open through CreateProcess.
    held.open(client / L"Apology.update.lock");
    const auto path = client / L"Apology.release";
    const auto envelope = read_small(held.open(path), path);
    constexpr size_t signature_size = crypto_sign_BYTES;
    if (envelope.size() <= signature_size ||
        crypto_sign_verify_detached(envelope.data(), envelope.data() + signature_size,
            envelope.size() - signature_size, release_key) != 0)
        file_error(path, L"Подпись выпуска Apology недействительна.");
    const auto manifest = Json::parse(envelope.begin() + signature_size, envelope.end());
    const auto &files = manifest.at("files");
    const auto version = manifest.at("version").get<std::string>();
    if (manifest.at("schema") != "Apology.Windows.Release/1" || version.empty() || version.size() > 48 ||
        !files.is_array() || files.size() != std::size(release_files))
        file_error(path, L"Формат или состав подписанного выпуска не поддерживается.");
    for (size_t index = 0; index < std::size(release_files); ++index)
    {
        const auto &expected = release_files[index];
        const auto &entry = files[index];
        if (entry.at("root") != expected.root || entry.at("path") != expected.path)
            file_error(path, L"Подписанный манифест содержит неожиданный список файлов.");
        const fs::path target = (std::string_view(expected.root) == "client" ? client : reshade) / expected.wide_path;
#ifdef APOLOGY_NETWORK_RELEASE
        verify_file(held.open(target), target, entry, expected.path);
#else
        verify_file(held.open(target), target, entry);
#endif
    }
#ifdef APOLOGY_NETWORK_RELEASE
    namespace components = apology::components;
    const auto catalog_path = client / components::wide_filename;
    const auto catalog_data = read_small(held.open(catalog_path), catalog_path, components::manifest_limit);
    const auto catalog = components::parse(
        {reinterpret_cast<const char*>(catalog_data.data()), catalog_data.size()}, release_key);
    if (catalog.version != version)
        file_error(catalog_path, L"Инвентарь компонентов предназначен для другой версии Apology.");
    for (const auto &[name, file] : catalog.files) {
        if (name.rfind("ApologyModules/", 0) != 0) continue;
        const auto path = client / fs::u8path(name);
        const auto handle = held.open(path);
        if (file_size(handle, path) != file.bytes) file_error(path, L"Размер модуля отличается от подписанного выпуска.");
        verify_file(handle, path, Json{{"bytes", file.bytes}, {"sha256", file.sha256}});
    }
    const auto layer_path = client / L"ApologyVulkan" / L"ReShade64.json";
    const auto data = read_small(held.open(layer_path), layer_path);
    const auto layer = Json::parse(data).at("layer");
    if (layer.at("name") != "VK_LAYER_reshade" || layer.at("library_path") != ".\\ReShade64.dll")
        file_error(layer_path, L"Регистрация слоя Vulkan указывает на другой компонент ReShade.");
#else
    verify_vulkan_layer(reshade / L"ReShade64.json", held);
#endif
}

#ifdef APOLOGY_NETWORK_RELEASE
enum class UpdaterMode { update, diagnostics, check };

int start_updater(const fs::path &client, UpdaterMode mode = UpdaterMode::update)
{
    namespace components = apology::components;
    const auto name = mode == UpdaterMode::update ? components::bootstrap : "ApologyUpdater.exe";
    const auto updater = client / fs::u8path(name);
    const auto inventory = client / components::wide_filename;
    VerifiedFiles held;
    const auto data = read_small(held.open(inventory), inventory, components::manifest_limit);
    const auto catalog = components::parse({reinterpret_cast<const char*>(data.data()), data.size()}, release_key);
    const auto& expected = catalog.files.at(name);
    verify_file(held.open(updater), updater, Json{{"bytes", expected.bytes}, {"sha256", expected.sha256}});
    const auto argument = mode == UpdaterMode::update ? L"--boot-ota" :
        mode == UpdaterMode::diagnostics ? L"--diagnostics" : L"--check-updates";
    auto command = L"\"" + updater.wstring() + L"\" " + argument;
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(STARTUPINFOW);
    const bool checking = mode == UpdaterMode::check;
    std::vector<unsigned char> attributes;
    Handle stdout_copy(nullptr, CloseHandle);
    std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>, decltype(&DeleteProcThreadAttributeList)> list(nullptr, DeleteProcThreadAttributeList);

    if (checking) {
        HANDLE output = nullptr;
        const auto current = GetCurrentProcess();
        if (!DuplicateHandle(current, GetStdHandle(STD_OUTPUT_HANDLE), current, &output,
            0, TRUE, DUPLICATE_SAME_ACCESS)) return 1;
        stdout_copy.reset(output);

        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        attributes.resize(size);
        auto *attribute_data = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
        if (!size || !InitializeProcThreadAttributeList(attribute_data, 1, 0, &size)) return 1;
        list.reset(attribute_data);
        if (!UpdateProcThreadAttribute(attribute_data, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            &output, sizeof(output), nullptr, nullptr)) return 1;

        startup.lpAttributeList = attribute_data;
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdOutput = output;
    }

    PROCESS_INFORMATION process{};
    if (!CreateProcessW(updater.c_str(), command.data(), nullptr, nullptr, checking,
        checking ? EXTENDED_STARTUPINFO_PRESENT : 0, nullptr, client.c_str(), &startup.StartupInfo, &process))
        throw LaunchError{ L"Windows не удалось открыть обновление Apology." };
    CloseHandle(process.hThread);
    const Handle child(process.hProcess, CloseHandle);
    if (mode == UpdaterMode::update) return 0;
    if (WaitForSingleObject(child.get(), INFINITE) != WAIT_OBJECT_0) return 1;
    DWORD result = 1;
    return (!checking || (GetExitCodeProcess(child.get(), &result) && result == 0)) ? 0 : 1;
}
#endif

void start_client(const fs::path &client)
{
#ifdef APOLOGY_NETWORK_RELEASE
    if (!SetEnvironmentVariableW(L"VK_ADD_IMPLICIT_LAYER_PATH", (client / L"ApologyVulkan").c_str()) ||
        !SetEnvironmentVariableW(L"VK_IMPLICIT_LAYER_PATH", (client / L"ApologyVulkan").c_str()))
        throw LaunchError{ L"Не удалось настроить слой Vulkan для Apology." };
#endif
    const auto engine = client / L"Bluestacks.exe";
    auto command = L"\"" + engine.wstring() + L"\" -plugin apology";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(engine.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
        client.c_str(), &startup, &process))
        throw LaunchError{ L"Windows не удалось запустить Apology. Код ошибки: " + std::to_wstring(GetLastError()) };
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int)
{
    const std::wstring_view args(arguments);
    const bool verify_only = args == L"--verify-only";
    const bool check = args == L"--check-updates";
#ifdef APOLOGY_NETWORK_RELEASE
    const bool updates = args == L"--updates";
    const bool diagnostics = args == L"--diagnostics";
#else
    const bool updates = false;
    const bool diagnostics = false;
#endif
    std::wstring error;
    try
    {
        if (!args.empty() && !verify_only && !updates && !diagnostics && !check)
            throw LaunchError{ L"Неподдерживаемые аргументы запуска Apology." };
        if (sodium_init() < 0)
            throw LaunchError{ L"Не удалось инициализировать проверку подписи." };
        std::wstring self(32768, L'\0');
        const auto length = GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size()));
        if (!length || length >= self.size())
            throw LaunchError{ L"Не удалось определить папку Apology." };
        self.resize(length);
        const auto client = fs::path(self).parent_path();
        VerifiedFiles held;
#ifdef APOLOGY_NETWORK_RELEASE
        const auto journal = client / L".apology-setup" / L"ota-pending" / L"ready";
        const bool pending = GetFileAttributesW(journal.c_str()) != INVALID_FILE_ATTRIBUTES;
        if (pending && verify_only)
            throw LaunchError{ L"Ожидается восстановление незавершённого обновления Apology." };
        if (check) return pending ? 1 : start_updater(client, UpdaterMode::check);
        if (diagnostics) {
            if (pending) throw LaunchError{ L"Сначала восстановите прерванное обновление Apology." };
            start_updater(client, UpdaterMode::diagnostics);
            return 0;
        }
        if (updates || pending) {
            start_updater(client);
            return 0;
        }
        if (GetFileAttributesW((client / L".apology-setup/system-readiness-pending").c_str()) != INVALID_FILE_ATTRIBUTES)
            throw LaunchError{ L"Завершите проверку системных компонентов в мастере установки Apology." };
#endif
        if (check) return 1;
        verify_release(client, reshade_root(), held);
        if (!verify_only)
            start_client(client);
        return 0;
    }
    catch (const LaunchError &failure)
    {
        error = failure.message;
    }
    catch (const std::exception &)
    {
        error = L"Не удалось разобрать подписанный выпуск Apology.";
    }
    if (check) return 1;
    error += L"\nВосстановите проверенный выпуск или обратитесь в поддержку Apology.";
    if (!verify_only)
        MessageBoxW(nullptr, error.c_str(), L"Apology — запуск заблокирован", MB_OK | MB_ICONERROR);
    else
    {
        error += L"\n";
        const auto capacity = WideCharToMultiByte(CP_UTF8, 0, error.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (capacity > 0)
        {
            std::string utf8(capacity, '\0');
            WideCharToMultiByte(CP_UTF8, 0, error.c_str(), -1, utf8.data(), capacity, nullptr, nullptr);
            DWORD written;
            WriteFile(GetStdHandle(STD_ERROR_HANDLE), utf8.data(), capacity - 1, &written, nullptr);
        }
    }
    return 1;
}
