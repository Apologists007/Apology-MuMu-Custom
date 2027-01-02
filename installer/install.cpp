#include "setup.hpp"
#include "setup_config.hpp"
#include "internal.hpp"
#include "../release/network-compat.hpp"
#include "../release/standoff-defaults.hpp"
#include "../release/components.hpp"
#include <sodium.h>
#include <tlhelp32.h>
#include <algorithm>
#ifdef APOLOGY_SETUP_TESTS
#include <limits>
#endif
#include <sstream>
#include <set>
#include <regex>

namespace setup {
namespace protocol = apology::licensing::detail;
namespace components = apology::components;
namespace {
struct ReleaseFile { const char* root; const char* path; const wchar_t* wide_path; };
#include "release_configuration.h"

constexpr wchar_t app_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Apology.Network";
constexpr char engine_hash[] = "9176374325a06cc1a9d08827a5a64e395d9632636adec447bec0eed3cbb8c876";
constexpr char pawnio_hash[] = "1f519a22e47187f70a1379a48ca604981c4fcf694f4e65b734aaa74a9fba3032";
constexpr char stock_inventory[] = "61a4eecca89202d8824cca1b9821a2ec6375a356fec2b267417706dcb59a0569";

fs::path state(const fs::path& root) { return root / L".apology-setup"; }
fs::path removal_request(const fs::path& root) { return state(root) / L"remove-request"; }
fs::path factory_retained(const fs::path& root) { return state(root) / L"factory-retained"; }

bool same(const fs::path& one, const fs::path& two) {
    return CompareStringOrdinal(one.c_str(), -1, two.c_str(), -1, TRUE) == CSTR_EQUAL;
}

std::wstring quoted(const fs::path& value) { return L"\"" + value.wstring() + L"\""; }

void remove_tree(const fs::path& path)
{
    if (!plain(path, true)) return;
    for (const auto& item : fs::directory_iterator(fs::path(win_path(path)))) {
        const auto attrs = GetFileAttributesW(win_path(item.path()).c_str());
        require(attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_REPARSE_POINT), L"Удаление остановлено из-за ссылки в папке данных.");
        if (attrs & FILE_ATTRIBUTE_DIRECTORY) remove_tree(item.path());
        else require(DeleteFileW(win_path(item.path()).c_str()), L"Не удалось удалить файл. Закройте Apology.");
    }
    require(RemoveDirectoryW(win_path(path).c_str()), L"Не удалось удалить папку установки.");
}

struct Scratch {
    fs::path path;
    explicit Scratch(const fs::path& parent, const wchar_t* recovery_name = nullptr) {
        directories(parent, true);
        path = parent / (recovery_name ? std::wstring(recovery_name) : wide(protocol::new_challenge_id()));
        if (recovery_name) remove_tree(path);
        require(CreateDirectoryW(path.c_str(), nullptr), L"Не удалось создать временную папку установщика.");
    }
    ~Scratch() { try { remove_tree(path); } catch (...) {} }
};

std::string small_file(const fs::path& path, Count limit)
{
    const auto file = open_read(path);
    const auto size = length(file);
    require(size <= limit, L"Служебный файл установки слишком велик.");
    std::string value(static_cast<size_t>(size), '\0');
    if (size) read(file, value.data(), static_cast<DWORD>(size));
    return value;
}

void save(const fs::path& path, const std::string& contents)
{
    require(!plain(path, false), L"Служебный файл установки уже существует.");
    Handle file(CreateFileW(win_path(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    require(file.valid(), L"Не удалось сохранить состояние обновления.");
    write(file, contents.data(), static_cast<DWORD>(contents.size()));
    require(FlushFileBuffers(file), L"Не удалось записать состояние обновления на диск.");
}

void save_journal(const fs::path& path, const std::string& contents)
{
    auto staged = path;
    staged += L".new";
    if (plain(staged, false)) require(DeleteFileW(staged.c_str()), L"Не удалось восстановить журнал установки.");
    save(staged, contents);
    require(MoveFileExW(staged.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH), L"Не удалось зафиксировать журнал установки.");
}

Handle exclusive_file(const fs::path& path, const wchar_t* error)
{
    plain(path, false);
    Handle file(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    require(file.valid() && GetFileInformationByHandle(file, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) && info.nNumberOfLinks == 1, error);
    return file;
}

Handle lock_client(const fs::path& root)
{
    return exclusive_file(root / L"Apology.update.lock",
        L"Apology используется или папка защищена. Закройте приложение и проверьте права записи.");
}

void copy_checked(const fs::path& from, const fs::path& to)
{
    const auto handle = open_read(from);
    directories(to.parent_path(), true);
    require(!plain(to, false) && CopyFileW(win_path(from).c_str(), win_path(to).c_str(), TRUE), L"Не удалось сохранить копию файла выпуска.");
    Handle output(CreateFileW(to.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    require(output.valid() && FlushFileBuffers(output), L"Не удалось записать копию файла выпуска на диск.");
}

void pin_directories(const fs::path& path, std::vector<Handle>& held)
{
    if (path == path.root_path()) return;
    pin_directories(path.parent_path(), held);
    Handle directory(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION attributes{};
    require(directory.valid() && GetFileInformationByHandle(directory, &attributes) &&
        (attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(attributes.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT),
        L"Не удалось закрепить доверенный путь к файлам установки.");
    held.push_back(std::move(directory));
}

void change_file(const fs::path& target, const std::optional<fs::path>& source, const fs::path& temporary)
{
    directories(target.parent_path(), source.has_value());
    const bool existing = plain(target, false);
    if (!source) {
        if (existing) require(DeleteFileW(win_path(target).c_str()), L"Файл занят. Закройте Apology и повторите операцию.");
        return;
    }
    if (plain(temporary, false)) require(DeleteFileW(temporary.c_str()), L"Не удалось подготовить замену файла.");
    copy_checked(*source, temporary);
    require(MoveFileExW(win_path(temporary).c_str(), win_path(target).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH),
        L"Windows отказала в замене файла. Закройте Apology и проверьте права на папку.");
}

constexpr char installed_marker[] = ".apology-setup/installed";
constexpr char launch_manifest[] = "Apology.release";

bool transaction_path(const std::string& path)
{
    return components::path_allowed(path) || path == installed_marker ||
        path == launch_manifest || path == components::filename;
}

void recover(const fs::path& root, bool ota = false)
{
    const auto pending = state(root) / (ota ? L"ota-pending" : L"pending");
    if (!plain(pending, true)) return;
    const auto ready = pending / L"ready";
    if (plain(ready, false)) {
        try {
            const auto journal = pending / L"paths";
            auto list = managed();
            list.push_back(installed_marker);
            const bool catalog = ota && plain(journal, false);
            if (catalog) {
                list = protocol::Json::parse(small_file(journal, components::manifest_limit)).get<std::vector<std::string>>();
                std::set<std::string> unique;
                require(!list.empty() && list.size() <= 2 * components::file_limit + 3, L"Повреждён журнал OTA.");
                for (const auto& path : list)
                    require(transaction_path(path) && unique.insert(components::folded(path)).second, L"Недопустимый путь в журнале OTA.");
            }
            const auto flags = small_file(ready, catalog ? 2 * components::file_limit + 3 : 64);
            if (!catalog && flags.size() + 1 == list.size()) list.erase(list.end() - 2); // Pre-OTA journal.
            require(flags.size() == list.size() && flags.find_first_not_of("01") == std::string::npos,
                L"Журнал незавершённого обновления повреждён.");
            for (size_t i = 0; i < list.size(); ++i) {
                const auto path = wide(list[i]);
                const auto destination = root / path;
                const auto snapshot = pending / L"previous" / path;
                // A still-locked original file need not be replaced on rollback.
                if (flags[i] == '1' && plain(destination, false)) {
                    const auto current = open_read(destination), original = open_read(snapshot);
                    if (length(current) == length(original) && hash(current, true) == hash(original, true)) continue;
                }
                change_file(destination, flags[i] == '1' ? std::optional<fs::path>(snapshot) : std::nullopt, pending / L"swap");
            }
            require(DeleteFileW(ready.c_str()), L"Не удалось завершить откат обновления.");
        } catch (...) { throw Error{L"Отложенный откат. Закройте Apology и снова запустите установщик. Резервная копия сохранена."}; }
    }
    remove_tree(pending);
}

void snapshot(const fs::path& root, const fs::path& destination, const std::vector<std::string>& list)
{
    directories(destination, true);
    std::string flags;
    for (const auto& item : list) {
        const auto path = wide(item);
        directories((root / path).parent_path(), false);
        const bool present = plain(root / path, false);
        flags.push_back(present ? '1' : '0');
        if (present) copy_checked(root / path, destination / L"previous" / path);
    }
    save_journal(destination / L"ready", flags);
}

void transaction(const fs::path& root, const fs::path& source, const std::string& version, bool remove)
{
    const auto pending = state(root) / L"pending";
    const auto baseline = state(root) / L"baseline";
    const auto gate = lock_client(root);
    recover(root, true);
    recover(root);
    auto list = managed();
    list.push_back(".apology-setup/installed");
    if (!remove && !plain(baseline / L"ready", false)) {
        remove_tree(baseline);
        snapshot(root, baseline, managed());
    }
    snapshot(root, pending, list);
    try {
        for (const auto& item : managed()) {
            const auto path = wide(item);
            const auto previous = baseline / L"previous" / path;
            const auto next = remove ? (plain(previous, false) ? std::optional<fs::path>(previous) : std::nullopt) :
                (item == "ApologyUpdater.exe" && !plain(source / path, false) ? std::nullopt :
                    std::optional<fs::path>(source / path));
            change_file(root / path, next, pending / L"swap");
        }
        if (!remove) save(pending / L"version", version);
        change_file(state(root) / L"installed", remove ? std::nullopt : std::optional<fs::path>(pending / L"version"), pending / L"swap");
        require(DeleteFileW((pending / L"ready").c_str()), L"Не удалось зафиксировать выпуск.");
    } catch (...) {
        recover(root);
        throw;
    }
    remove_tree(pending);
    if (remove) remove_tree(baseline);
}

void verify_client(const fs::path& root, const fs::path& stage, const std::string& version, bool app, Control& control,
                   std::vector<Handle>* held = nullptr, bool overlay = false)
{
    if (held) {
        pin_directories(stage, *held);
        held->push_back(open_read(stage / L"Apology.release"));
    }
    const auto data = small_file(stage / L"Apology.release", 65536);
    constexpr size_t sig = crypto_sign_BYTES;
    require(data.size() > sig && crypto_sign_verify_detached(reinterpret_cast<const unsigned char*>(data.data()),
        reinterpret_cast<const unsigned char*>(data.data() + sig), data.size() - sig, release_key) == 0,
        L"Подпись манифеста запуска Apology недействительна.");
    try {
        const auto payload = protocol::parse(std::string_view(data).substr(sig), 65536);
        protocol::fields(payload, {"schema", "version", "files"});
        const auto& files = payload.at("files");
        const auto count = std::size(release_files);
        require(payload.at("schema") == "Apology.Windows.Release/1" && payload.at("version") == version &&
            files.is_array() && (files.size() == count || (!overlay && files.size() + 1 == count)),
            L"Состав манифеста запуска не соответствует выпуску.");
        if (files.size() != count)
            require(!plain(stage / L"ApologyUpdater.exe", false), L"Средство обновления отсутствует в подписи выпуска.");
        for (size_t i = 0; i < files.size(); ++i) {
            const auto& policy = release_files[i];
            const auto& item = files.at(i);
            protocol::fields(item, {"root", "path", "bytes", "sha256"});
            require(item.at("root") == policy.root && item.at("path") == policy.path,
                L"Манифест запуска содержит неожиданный путь.");
            const auto& list = managed();
            const bool owned = std::find(list.begin(), list.end(), policy.path) != list.end();
            if (app != owned) continue;
            const auto staged = stage / policy.wide_path;
            const auto path = owned && (!overlay || plain(staged, false)) ? staged : root / policy.wide_path;
            if (held) pin_directories(path.parent_path(), *held);
            auto file = open_read(path);
            const auto bytes = protocol::integer(item.at("bytes"), owned ? 1 : 0, 4000000000LL);
            const auto digest = hash(file, true, &control);
            require((!owned && (digest == legacy_engine_hash(policy.path) || digest == factory_engine_hash(policy.path))) ||
                ((!bytes || length(file) == static_cast<Count>(bytes)) && digest == item.at("sha256")),
                owned ? L"Файл Apology повреждён." : L"Обнаружена несовместимая версия базового движка.");
            if (held) held->push_back(std::move(file));
        }
    } catch (const std::exception&) { throw Error{L"Манифест запуска Apology повреждён."}; }
}

void closed(const fs::path& root, bool system_install = false);

components::Manifest read_catalog(const fs::path& root, const std::string& version)
{
    try {
        auto catalog = components::parse(small_file(root / components::wide_filename, components::manifest_limit), release_key);
        require(version.empty() || catalog.version == version, L"Инвентарь компонентов относится к другой версии.");
        return catalog;
    } catch (const std::exception&) { throw Error{L"Подписанный инвентарь компонентов повреждён."}; }
}

bool uses_components(const std::string& version)
{
    return version_numbers(version) >= version_numbers("102.0.6");
}

bool component_matches(const fs::path& path, const components::File& expected, Control& control)
{
    directories(path.parent_path(), false);
    if (!plain(path, false)) return false;
    const auto file = open_read(path);
    return length(file) == expected.bytes && hash(file, true, &control) == expected.sha256;
}

void prune_component_parents(const fs::path& target, const fs::path& path)
{
    auto parent = path.parent_path();
    while (parent != target && parent != target / L"ApologyDefaults" && parent != target / L"ApologyModules") {
        if (!RemoveDirectoryW(win_path(parent).c_str())) break;
        parent = parent.parent_path();
    }
}

void verify_components(const fs::path& root, const components::Manifest& manifest, Control& control)
{
    for (const auto& [name, file] : manifest.files)
        require(component_matches(root / wide(name), file, control), L"Компонент Apology отсутствует или повреждён.");
}

void commit_paths(const fs::path& target, const fs::path& stage, const std::vector<std::string>& changes,
                  const std::set<std::string>& deletions, Control& control, const std::function<void()>& check)
{
    const auto pending = state(target) / L"ota-pending";
    directories(pending, true);
    save(pending / L"paths", protocol::Json(changes).dump());
    snapshot(target, pending, changes);
    try {
        Count done = 0;
        for (const auto& name : changes) {
            const auto path = wide(name);
            control.report({L"Устанавливаем проверенные компоненты", path, done++, changes.size(), 0, false, false});
            const auto source = stage / path;
            change_file(target / path, deletions.count(name) ? std::nullopt : std::optional<fs::path>(source), pending / L"swap");
        }
        check();
        require(DeleteFileW(win_path(pending / L"ready").c_str()), L"Не удалось зафиксировать обновление.");
    } catch (...) { recover(target, true); throw; }
    remove_tree(pending);
    for (const auto& name : deletions) prune_component_parents(target, target / wide(name));
}

void initialize_catalog(const fs::path& target, const fs::path& stage, const std::string& version, Control& control)
{
    if (!uses_components(version)) return;
    const auto gate = lock_client(target);
    recover(target, true);
    closed(target);
    const auto catalog = read_catalog(stage, version);
    Scratch scratch(target);
    auto payload = scratch.path;
    std::vector<std::string> modules;
    for (const auto& [name, file] : catalog.files) {
        if (name.rfind("ApologyModules/", 0) == 0) { modules.push_back(name); continue; }
        const auto base = name == components::bootstrap ? stage : target;
        require(component_matches(base / wide(name), file, control), L"Полный выпуск содержит повреждённый компонент.");
    }
    if (!modules.empty()) extract_factory(open_read(stage / L"ApologyModules.zip"), payload, control, modules);
    for (const auto& name : modules)
        require(component_matches(payload / wide(name), catalog.files.at(name), control), L"Дополнительный модуль повреждён.");
    auto changes = modules;
    changes.push_back(components::bootstrap);
    changes.push_back(components::filename);
    copy_checked(stage / wide(components::bootstrap), payload / wide(components::bootstrap));
    copy_checked(stage / components::wide_filename, payload / components::wide_filename);
    control.checkpoint();
    commit_paths(target, payload, changes, {}, control, [&] { verify_components(target, catalog, control); });
}

void apply_catalog(const fs::path& target, const fs::path& stage, const std::string& base, const std::string& next,
                   bool repair, Control& control)
{
    const auto gate = lock_client(target);
    closed(target);
    recover(target, true);
    require(installed_version(target) == base && !plain(removal_request(target), false) &&
        !plain(state(target) / L"pending" / L"ready", false), L"Версия Apology изменилась. Проверьте обновления снова.");
    const auto after = read_catalog(stage, next);
    components::Inventory before;
    if (repair) {
        try { before = read_catalog(target, base).files; } catch (const Error&) {}
    } else {
        before = read_catalog(target, base).files;
        verify_components(target, {base, before}, control);
    }
    const auto& bootstrap = after.files.at(components::bootstrap);
    require(component_matches(target / wide(components::bootstrap), bootstrap, control) &&
        !plain(stage / wide(components::bootstrap), false), L"Для восстановления загрузчика нужен полный установщик.");

    std::map<std::string, std::string> old_names;
    for (const auto& [name, file] : before) old_names.emplace(components::folded(name), name);
    std::vector<std::string> changes;
    std::set<std::string> deletions;
    for (const auto& [name, file] : after.files) {
        const auto old = old_names.find(components::folded(name));
        require(old == old_names.end() || old->second == name, L"Регистр пути изменился между выпусками.");
        const auto relative = wide(name);
        const auto source = stage / relative;
        directories(source.parent_path(), false);
        const bool staged = plain(source, false);
        if (staged) require(component_matches(source, file, control), L"Данные компонента отличаются от подписанного выпуска.");
        if (component_matches(target / relative, file, control)) continue;
        require(staged, L"Для изменившегося компонента нет данных.");
        require(repair || old != old_names.end() || !plain(target / relative, false),
            L"Новый компонент конфликтует с существующим файлом.");
        changes.push_back(name);
    }
    for (const auto& item : fs::recursive_directory_iterator(stage)) {
        if (item.is_directory()) continue;
        const auto name = utf8(item.path().lexically_relative(stage).generic_wstring());
        require(after.files.count(name) || name == components::filename || name == launch_manifest,
            L"Архив содержит компонент вне подписанного инвентаря.");
    }
    if (!repair) {
        for (const auto& [name, file] : before) {
            if (!after.files.count(name)) { changes.push_back(name); deletions.insert(name); }
        }
    }
    verify_client(target, stage, next, true, control, nullptr, true);
    verify_client(target, stage, next, false, control, nullptr, true);
    changes.insert(changes.end(), {components::filename, launch_manifest, installed_marker});
    directories(stage / L".apology-setup", true);
    save(stage / wide(installed_marker), next);
    control.checkpoint();
    commit_paths(target, stage, changes, deletions, control, [&] {
        verify_client(target, target, next, true, control, nullptr, true);
        verify_components(target, after, control);
    });
}
bool engine_present(const fs::path& path)
{
    return plain(path / L"Bluestacks.exe", false) && plain(path / L"HD-Player.exe", false);
}

std::wstring from_reg(const wchar_t* field)
{
    wchar_t buffer[1024]{};
    DWORD size = sizeof(buffer);
    if (RegGetValueW(HKEY_CURRENT_USER, app_key, field, RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS) return {};
    return buffer;
}

void one_link(const fs::path& path, const fs::path& target, bool remove)
{
    IShellLinkW* raw = nullptr;
    require(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&raw))),
        L"Windows не удалось открыть службу ярлыков.");
    const auto release_link = [](IShellLinkW* value) { value->Release(); };
    const std::unique_ptr<IShellLinkW, decltype(release_link)> link(raw, release_link);
    IPersistFile* object = nullptr;
    require(SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&object))), L"Windows не удалось сохранить ярлык.");
    const auto release_object = [](IPersistFile* value) { value->Release(); };
    const std::unique_ptr<IPersistFile, decltype(release_object)> file(object, release_object);
    if (plain(path, false)) {
        wchar_t current[MAX_PATH]{};
        if (FAILED(file->Load(path.c_str(), STGM_READ)) || FAILED(link->GetPath(current, MAX_PATH, nullptr, SLGP_RAWPATH)) ||
            (!same(current, target / L"ApologyLauncher.exe") && !same(current, target / wide(components::bootstrap)))) return;
        if (remove) {
            require(DeleteFileW(path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND, L"Не удалось удалить ярлык Apology.");
            return;
        }
    }
    if (remove) return;
    const auto launcher = target / L"ApologyLauncher.exe";
    const auto bootstrap = target / wide(components::bootstrap);
    link->SetPath(plain(bootstrap, false) ? bootstrap.c_str() : launcher.c_str());
    link->SetArguments(L"");
    link->SetWorkingDirectory(target.c_str());
    link->SetIconLocation(launcher.c_str(), 0);
    link->SetDescription(L"Запустить Apology");
    require(SUCCEEDED(file->Save(path.c_str(), TRUE)), L"Не удалось записать ярлык Apology.");
}

void closed(const fs::path& root, bool system_install)
{
    Handle processes(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    require(processes.valid(), L"Не удалось проверить запущенные процессы Windows.");
    PROCESSENTRY32W item{};
    item.dwSize = sizeof(item);
    if (Process32FirstW(processes, &item)) do {
        const std::wstring name = item.szExeFile;
        const bool client = !_wcsicmp(name.c_str(), L"Bluestacks.exe") || !_wcsicmp(name.c_str(), L"HD-Player.exe") ||
            !_wcsicmp(name.c_str(), L"ApologyCapture.exe") || !_wcsicmp(name.c_str(), L"ApologyLauncher.exe");
        if (system_install) {
            require(!client && _wcsicmp(name.c_str(), L"MuMuPlayer.exe") && _wcsicmp(name.c_str(), L"MuMuNxDevice.exe"),
                L"Закройте клиент Android перед установкой системных компонентов.");
        } else if (client) {
            const Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, item.th32ProcessID));
            std::wstring path(32768, L'\0');
            DWORD size = static_cast<DWORD>(path.size());
            if (!process.valid() || !QueryFullProcessImageNameW(process, 0, path.data(), &size)) continue;
            path.resize(size);
            const auto parent = fs::path(path).parent_path();
            require(!same(parent, root) && !same(parent, root / L"generic"),
                L"Закройте Apology, Android и запись перед изменением установки.");
        }
    } while (Process32NextW(processes, &item));
}

using FactoryFile = std::pair<fs::path, std::string>;

bool factory_file_matches(const fs::path& relative, std::string_view actual, std::string_view expected)
{
    return actual == expected || actual == factory_engine_hash(utf8(relative.generic_wstring()));
}

std::vector<FactoryFile> factory_files(const fs::path& inventory, Control& control)
{
    const auto verified = open_read(inventory);
    require(hash(verified, true, &control) == stock_inventory, L"Поставщик установил неизвестную сборку движка.");
    const auto manifest = small_file(inventory, 512 * 1024);
    std::istringstream stream(manifest);
    std::string record;
    std::vector<FactoryFile> files;
    while (std::getline(stream, record)) {
        control.checkpoint();
        if (!record.empty() && record.back() == '\r') record.pop_back();
        if (record.size() < 74 || record.compare(64, 9, "  client\\") != 0) continue;
        const auto relative = fs::path(wide(record.substr(73)));
        require(!relative.is_absolute() && !relative.has_root_name() && std::none_of(relative.begin(), relative.end(),
            [](const fs::path& part) { return part == L".." || part == L"." || part.wstring().find(L':') != std::wstring::npos; }),
            L"Поставщик указал недопустимый путь файла.");
        files.emplace_back(relative, record.substr(0, 64));
    }
    return files;
}

void prepare_factory_client(const fs::path& target, const fs::path& stage, const std::string& version, Control& control)
{
    const auto files = factory_files(stage / L"FactorySHA256SUMS.txt", control);
    std::vector<std::string> paths;
    for (const auto& [relative, digest] : files) paths.push_back(utf8(relative.generic_wstring()));
    const auto archive = open_read(stage / L"FactoryClient.zip");
    control.report({L"Подготавливаем файлы движка", L"Проверяем комплект движка до системной установки."});
    extract_factory(archive, target, control, paths);
    for (const auto& [relative, digest] : files) {
        const auto copied = open_read(target / relative);
        const auto actual = hash(copied, true, &control);
        if (!factory_file_matches(relative, actual, digest))
            throw Error{L"Файл движка отличается от чистого дистрибутива.\n" + relative.wstring()};
    }
    require(engine_present(target), L"В комплекте отсутствуют необходимые компоненты движка.");
    verify_client(target, stage, version, false, control);
    directories(state(target), true);
    save(state(target) / L"factory-client", stock_inventory);
    copy_checked(stage / L"FactorySHA256SUMS.txt", state(target) / L"factory-inventory");
}

void restore_factory_client(const fs::path& target, const fs::path& stage, const std::string& version, Control& control)
{
    require(small_file(factory_retained(target), 64) == stock_inventory, L"Повреждена запись предыдущей установки движка.");
    Scratch restored(target.parent_path());
    const auto client = restored.path / L"Client";
    prepare_factory_client(client, stage, version, control);
    const auto gate = lock_client(target);
    const auto inventory = state(client) / L"factory-inventory";
    for (const auto& file : factory_files(inventory, control)) {
        const auto& relative = file.first;
        const auto destination = target / relative;
        directories(destination.parent_path(), false);
        if (!plain(destination, false)) change_file(destination, client / relative, restored.path / L"swap");
    }
    for (const auto name : {L"factory-inventory", L"factory-client"}) {
        if (!plain(state(target) / name, false))
            change_file(state(target) / name, state(client) / name, restored.path / L"swap");
    }
}

fs::path stock_client() { return known(FOLDERID_ProgramData) / L"XANTARES" / L"Client"; }

bool managed_factory(const fs::path& target)
{
    const auto receipt = state(target) / L"factory-client";
    return plain(receipt, false) && small_file(receipt, 64) == stock_inventory;
}

bool kernel_driver_registered(const wchar_t* name)
{
    const std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>
        manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), CloseServiceHandle);
    require(manager != nullptr, L"Не удалось открыть список системных драйверов.");
    const std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>
        driver(OpenServiceW(manager.get(), name, SERVICE_QUERY_STATUS), CloseServiceHandle);
    if (!driver && GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST) return false;
    SERVICE_STATUS status{};
    require(driver && QueryServiceStatus(driver.get(), &status), L"Не удалось проверить системный драйвер.");
    return (status.dwServiceType & SERVICE_KERNEL_DRIVER) != 0;
}

namespace {
protocol::Json installation_readiness(const fs::path& target)
{
    protocol::Json checks = {{"native_config", false}, {"runtime", false}, {"hypervisor", false},
        {"engine_data", false}, {"mapper_writable", false}, {"mumu_registered", false},
        {"mumu_running", false}, {"game_input_running", false}};
    const auto native = target / L"Xantares.Native.json";
    if (plain(native, false)) {
        const auto config = protocol::Json::parse(small_file(native, 65536), nullptr, false);
        checks["native_config"] = config.is_object();
        if (config.is_object()) {
            const auto path = [&config](const char* name) {
                if (!config.contains(name) || !config[name].is_string()) return fs::path{};
                const auto candidate = fs::path(wide(config[name].get<std::string>()));
                return candidate.is_absolute() && plain(candidate, true) ? candidate : fs::path{};
            };
            const auto runtime = path("RuntimeRoot");
            const auto hypervisor = path("HypervisorRoot");
            checks["runtime"] = !runtime.empty() && plain(runtime / L"nx_main/adb.exe", false) &&
                plain(runtime / L"nx_device/15.0/device/VaddressDevice.dll", false);
            checks["hypervisor"] = !hypervisor.empty() && plain(hypervisor / L"MuMuNxHeadless.exe", false);
            checks["engine_data"] = !path("EngineData").empty();
            const auto mapper = path("CfgRoot");
            if (!mapper.empty()) {
                const Handle access(CreateFileW(win_path(mapper).c_str(), FILE_ADD_FILE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                checks["mapper_writable"] = access.valid();
            }
        }
    }
    const auto manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (manager) {
        const auto service = [manager](const wchar_t* name) {
            SERVICE_STATUS status{};
            if (const auto handle = OpenServiceW(manager, name, SERVICE_QUERY_STATUS)) {
                QueryServiceStatus(handle, &status);
                CloseServiceHandle(handle);
            }
            return status;
        };
        const auto mumu = service(L"MuMuNxSup");
        checks["mumu_registered"] = (mumu.dwServiceType & SERVICE_KERNEL_DRIVER) != 0;
        checks["mumu_running"] = mumu.dwCurrentState == SERVICE_RUNNING;
        checks["game_input_running"] = service(L"GameInputRedistService").dwCurrentState == SERVICE_RUNNING ||
            service(L"GameInputSvc").dwCurrentState == SERVICE_RUNNING;
        CloseServiceHandle(manager);
    }
    const bool ready = std::all_of(checks.begin(), checks.end(), [](const auto& value) { return value == true; });
    return {{"schema", "apology-installation/1"}, {"status", ready ? "ready" : "warning"}, {"checks", checks}};
}

void finish_readiness(const fs::path& target, Control& control)
{
    auto result = installation_readiness(target);
    if (result["status"] == "warning")
        control.report({L"Установка завершена с замечаниями", L"Сохранена проверка готовности Android и устройств ввода."});
    Scratch stage(state(target));
    const auto report = stage.path / L"readiness.json";
    save(report, result.dump());
    const auto destination = state(target) / L"readiness.json";
    plain(destination, false);
    require(MoveFileExW(win_path(report).c_str(), win_path(destination).c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH), L"Не удалось записать проверку готовности.");
}
}

void repair_factory_client(const fs::path& target, const fs::path& stage, const std::string& version, Control& control)
{
    if (!managed_factory(target)) return;
    require(plain(stage / L"FactoryClient.zip", false) && plain(stage / L"FactorySHA256SUMS.txt", false),
        L"В этом выпуске нет комплекта для ремонта движка. Выберите «Обновить».");
    Scratch scratch(target.parent_path());
    const auto verified = scratch.path / L"Client";
    prepare_factory_client(verified, stage, version, control);
    const auto gate = lock_client(target);
    recover(target);
    const auto& owned = managed();
    for (const auto& item : release_files) {
        if (std::find(owned.begin(), owned.end(), item.path) != owned.end()) continue;
        const auto path = target / item.wide_path;
        directories(path.parent_path(), false);
        bool matches = false;
        if (plain(path, false)) {
            const auto current = open_read(path);
            const auto original = open_read(verified / item.wide_path);
            matches = hash(current, true, &control) == hash(original, true, &control);
        }
        if (!matches) change_file(path, verified / item.wide_path, scratch.path / L"swap");
    }
}

bool remove_stock_link(const fs::path& path, const fs::path& engine)
{
    if (!plain(path, false)) return true;
    IShellLinkW* raw = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&raw)))) return false;
    const auto release_link = [](IShellLinkW* value) { value->Release(); };
    const std::unique_ptr<IShellLinkW, decltype(release_link)> link(raw, release_link);
    IPersistFile* object = nullptr;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(&object)))) return false;
    const auto release_file = [](IPersistFile* value) { value->Release(); };
    const std::unique_ptr<IPersistFile, decltype(release_file)> file(object, release_file);
    wchar_t target[MAX_PATH]{}, args[2]{};
    if (FAILED(file->Load(path.c_str(), STGM_READ)) ||
        FAILED(link->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH)) ||
        FAILED(link->GetArguments(args, 2)) || *args || !same(target, engine)) return true;
    if (!DeleteFileW(path.c_str())) return GetLastError() == ERROR_FILE_NOT_FOUND;
    SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, path.c_str(), nullptr);
    return true;
}

DWORD run_elevated(const std::wstring& args, HWND owner)
{
    const auto executable = self();
    std::vector<Handle> held;
    pin_directories(executable.parent_path(), held);
    const auto verified = open_read(executable);
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    info.hwnd = owner; info.lpVerb = L"runas"; info.lpFile = executable.c_str();
    const auto system = known(FOLDERID_System);
    info.lpParameters = args.c_str(); info.lpDirectory = system.c_str(); info.nShow = SW_HIDE;
    require(ShellExecuteExW(&info) && info.hProcess, L"Действие отменено или Windows отказала в повышении прав.");
    const Handle process(info.hProcess);
    require(WaitForSingleObject(process, INFINITE) == WAIT_OBJECT_0, L"Потеряна связь с системной установкой.");
    DWORD code = 1;
    GetExitCodeProcess(process, &code);
    return code;
}

void remove_factory_client(const fs::path& root, bool keep, Control& control)
{
    if (!managed_factory(root)) return;
    const auto receipt = state(root) / L"factory-client";
    if (!plain(factory_retained(root), false)) save_journal(factory_retained(root), stock_inventory);
    const auto local = state(root) / L"factory-inventory";
    const auto inventory = plain(local, false) ? local : known(FOLDERID_ProgramFiles) / L"XANTARES" / L"SHA256SUMS.txt";
    require(plain(inventory, false), L"Не найден перечень для безопасного удаления файлов движка.");
    const auto files = factory_files(inventory, control);
    for (const auto& [relative, digest] : files) {
        const auto path = root / relative;
        directories(path.parent_path(), false);
        if (!plain(path, false)) continue;
        bool matches;
        { const auto file = open_read(path); matches = factory_file_matches(relative, hash(file, true, &control), digest); }
        if (matches) require(DeleteFileW(path.c_str()), L"Не удалось удалить файл движка из выбранной папки.");
    }
    if (!keep) for (const auto* name : {L"Xantares.Native.json", L"installation.id", L"stock-android.flag", L"ReShade.ini", L"ReShadePreset.ini"}) {
        const auto file = root / name;
        if (plain(file, false)) require(DeleteFileW(file.c_str()), L"Не удалось удалить настройки клиента.");
    }
    require(DeleteFileW(receipt.c_str()), L"Не удалось завершить удаление файлов движка.");
    if (plain(local, false)) DeleteFileW(local.c_str());
}
}

std::string installed_version(const fs::path& target)
{
    const auto path = state(target) / L"installed";
    if (!plain(path, false)) return {};
    return small_file(path, 48);
}

Handle verify_diagnostic_script(const fs::path& target, const fs::path& relative)
{
    const auto version = installed_version(target);
    require(!version.empty(), L"Не найдена установка Apology.");
    const auto catalog = read_catalog(target, version);
    const auto entry = catalog.files.find(relative.generic_u8string());
    require(entry != catalog.files.end(), L"Модуль диагностики отсутствует в подписанном выпуске.");
    const auto script = target / relative;
    directories(script.parent_path(), false);
    auto held = open_read(script);
    require(length(held) == entry->second.bytes && hash(held, true) == entry->second.sha256, L"Файл диагностики повреждён.");
    return held;
}

fs::path registered_client() { return from_reg(L"InstallLocation"); }

void preflight(const fs::path& target, Mode mode)
{
    require(target.is_absolute() && target.root_name().native().size() == 2 && target.root_name().native().back() == L':' &&
        target != target.root_path() && target.native().size() <= 180 && target.native().find(L':', 2) == std::wstring::npos &&
        target.native().find_first_of(L"\"<>|;?*") == std::wstring::npos && GetDriveTypeW(target.root_path().c_str()) == DRIVE_FIXED,
        L"Выберите папку на локальном диске Windows.");
    for (const auto& part : target.relative_path()) {
        const auto name = part.native();
        require(!name.empty() && name != L".." && name != L"." && name.back() != L'.' && name.back() != L' ',
            L"Путь содержит недопустимое имя папки.");
    }
    directories(target, false);
    if (mode == Mode::remove) {
        require(!installed_version(target).empty() || plain(removal_request(target), false),
            L"В этой папке нет установки, которой управляет ApologySetup.");
    } else {
        OSVERSIONINFOW os{};
        os.dwOSVersionInfoSize = sizeof(os);
        using GetVersion = LONG (WINAPI*)(OSVERSIONINFOW*);
        const auto version = reinterpret_cast<GetVersion>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
        SYSTEM_INFO machine{};
        GetNativeSystemInfo(&machine);
        require(version && version(&os) == 0 && os.dwMajorVersion >= 10 && os.dwBuildNumber >= 19045 &&
            machine.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64, L"Требуется Windows 10 22H2 или Windows 11 x64.");
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof(memory);
        require(GlobalMemoryStatusEx(&memory) && memory.ullTotalPhys >= 3900ULL * 1024 * 1024 &&
            machine.dwNumberOfProcessors >= 2, L"Требуется двухъядерный процессор и не менее 4 ГБ оперативной памяти.");
        require(!plain(removal_request(target), false), L"Сначала завершите удаление Apology.");
        if (!delivery_test && !engine_present(target) &&
            !((mode == Mode::repair || mode == Mode::update) && managed_factory(target))) {
            require(IsProcessorFeaturePresent(PF_VIRT_FIRMWARE_ENABLED),
                L"Включите аппаратную виртуализацию в UEFI, чтобы установить Android-движок.");
            require(!plain(target, true) || fs::is_empty(target) || plain(factory_retained(target), false),
                L"Для новой установки выберите пустую папку.");
        }
        space(target, delivery_test ? 32 * 1024 * 1024 : (engine_present(target) ? 1ULL : 10ULL) * 1024 * 1024 * 1024);
    }
    if (!delivery_test) {
        closed(target);
        auto parent = plain(target, true) ? target : target.parent_path();
        while (!plain(parent, true)) parent = parent.parent_path();
        const auto probe = parent / wide(protocol::new_challenge_id());
        const Handle writable(CreateFileW(probe.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr));
        require(writable.valid(), L"Нет прав записи в выбранную папку. Выберите доступную папку Apology.");
    }
}

bool remove_factory_desktop_shortcut()
{
    const auto engine = stock_client() / L"Bluestacks.exe";
    const auto desktop = remove_stock_link(known(FOLDERID_PublicDesktop) / L"XANTARES.lnk", engine);
    const auto start = remove_stock_link(known(FOLDERID_CommonPrograms) / L"XANTARES" / L"XANTARES.lnk", engine);
    return desktop && start;
}

namespace {
int run_verified_installer(const fs::path& executable, const char* digest, const wchar_t* arguments)
{
    std::vector<Handle> held;
    pin_directories(executable.parent_path(), held);
    const auto verified = open_read(executable);
    require(hash(verified, true) == digest, L"Системный установщик отличается от утверждённого файла.");
    auto args = quoted(executable) + arguments;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const auto system = known(FOLDERID_System);
    require(CreateProcessW(executable.c_str(), args.data(), nullptr, nullptr, FALSE, 0, nullptr, system.c_str(), &si, &pi),
        L"Не удалось запустить установщик движка.");
    const Handle process(pi.hProcess), thread(pi.hThread);
    require(WaitForSingleObject(process, INFINITE) == WAIT_OBJECT_0, L"Потеряна связь с установщиком движка.");
    DWORD code = 1;
    GetExitCodeProcess(process, &code);
    return static_cast<int>(code);
}
}

int install_factory_engine(const fs::path& executable)
{
    return run_verified_installer(executable, engine_hash,
        L" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- /LANG=russian"
        L" /RESTARTEXITCODE=3010 /NOICONS /NOCLOSEAPPLICATIONS");
}

int install_pawnio(const fs::path& executable)
{
    if (kernel_driver_registered(L"PawnIO")) return 0;
    return run_verified_installer(executable, pawnio_hash, L" -install -silent");
}

void provision_engine(const fs::path& target, const fs::path& stage, Control& control, HWND owner)
{
    const auto stock = stock_client();
    const auto program = known(FOLDERID_ProgramFiles) / L"XANTARES";
    const bool own_engine = managed_factory(target);
    if (!own_engine) return;
    const auto marker = state(target) / L"system-setup-started";
    const auto engine = stock / L"Bluestacks.exe";
    const auto inventory = program / L"SHA256SUMS.txt";
    const bool has_engine = plain(engine, false), has_inventory = plain(inventory, false);
    require(!has_inventory || hash(open_read(inventory), true, &control) == stock_inventory,
        L"Обнаружена другая версия системного движка XANTARES.");
    if (has_engine) {
        const auto digest = hash(open_read(engine), true, &control);
        require(digest == legacy_engine_hash("Bluestacks.exe") || digest == factory_engine_hash("Bluestacks.exe"),
            L"Обнаружена другая версия системного клиента XANTARES.");
    }
    if (!has_engine || !has_inventory || !kernel_driver_registered(L"MuMuNxSup")) {
        closed(target, true);
        if (!plain(marker, false)) save_journal(marker, "1");
        control.report({L"Устанавливаем системные компоненты", L"Windows может запросить права для драйвера.", 0, 0, 0, false, false});
        const auto code = run_elevated(L"--install-factory-engine " + quoted(stage / L"EngineSetup.exe"), owner);
        if (code == 3010) throw Error{L"Перезагрузите Windows и снова откройте ApologySetup, чтобы завершить установку."};
        if (code) throw Error{L"Не удалось установить движок XANTARES. Код Windows " + std::to_wstring(code) + L"."};
        require(kernel_driver_registered(L"MuMuNxSup"), L"Установщик движка не зарегистрировал драйвер Android.");
    }
    if (plain(marker, false)) {
        if (!remove_factory_desktop_shortcut())
            require(run_elevated(L"--remove-stock-shortcuts", owner) == 0, L"Не удалось убрать штатный ярлык XANTARES.");
        require(DeleteFileW(marker.c_str()), L"Не удалось завершить запись системной установки.");
    }
    const auto native = target / L"Xantares.Native.json";
    if (!plain(native, false) && plain(stock / L"Xantares.Native.json", false)) {
        const auto config = protocol::Json::parse(small_file(stock / L"Xantares.Native.json", 65536), nullptr, false);
        require(config.is_object(), L"Нативная конфигурация Android повреждена.");
        auto resolved = config;
        for (const auto* field : {"RuntimeRoot", "HypervisorRoot", "EngineData"}) {
            const auto value = resolved.value(field, std::string{});
            require(!value.empty() && fs::path(wide(value)).is_absolute() && plain(fs::path(wide(value)), true),
                L"Нативная конфигурация указывает на недоступный каталог Android.");
        }
        const auto cfg = fs::path(wide(resolved.value("CfgRoot", std::string{})));
        if (cfg.empty() || !cfg.is_absolute() || !plain(cfg, true)) {
            const auto engine_data = fs::path(wide(resolved.at("EngineData").get<std::string>()));
            auto mapper = engine_data.parent_path() / L"UserData" / L"InputMapper";
            try { directories(mapper, true); }
            catch (const Error&) {
                mapper = known(FOLDERID_LocalAppData) / L"Apology" / L"Android" / L"InputMapper";
                directories(mapper, true);
            }
            resolved["CfgRoot"] = utf8(mapper.wstring());
        }
        save(native, resolved.dump());
    }
    if (!plain(target / L"installation.id", false) && plain(stock / L"installation.id", false))
        copy_checked(stock / L"installation.id", target / L"installation.id");
}

namespace {
void unpack_defaults(const fs::path& stage, const fs::path& output, Control& control)
{
    const auto archive = stage / L"ApologyDefaults.zip";
    const auto inventory = stage / L"ApologyDefaults.inventory.json";
    const bool present = plain(archive, false);
    require(present == plain(inventory, false), L"Комплект ресурсов Apology неполный.");
    if (!present) return;

    const auto raw = small_file(inventory, 1024 * 1024);
    const auto files = protocol::Json::parse(raw, nullptr, false);
    require(files.is_object() && !files.empty() && files.size() <= 2048, L"Некорректный список ресурсов Apology.");
    const std::regex filename(R"([A-Za-z0-9_./ ()+!@,\[\]&-]{1,180})");
    const std::regex digest("[a-f0-9]{64}");
    const std::regex device(R"((CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\..*)?)",
                            std::regex::icase);
    std::set<std::wstring> unique;
    std::vector<std::string> names;
    for (auto item = files.begin(); item != files.end(); ++item) {
        const auto& name = item.key();
        require(std::regex_match(name, filename) && name.front() != '/' && name.back() != '/' &&
            name.find("//") == std::string::npos && item.value().is_string() &&
            std::regex_match(item.value().get_ref<const std::string&>(), digest), L"Некорректный путь ресурса Apology.");
        const auto path = fs::path(wide(name));
        for (const auto& part : path) {
            const auto segment = utf8(part.wstring());
            require(!segment.empty() && segment.back() != '.' && segment.back() != ' ' &&
                !std::regex_match(segment, device), L"Небезопасный путь ресурса Apology.");
        }
        auto folded = path.generic_wstring();
        CharLowerBuffW(folded.data(), static_cast<DWORD>(folded.size()));
        require(unique.insert(folded).second && folded != L"inventory.json", L"Повторяющийся ресурс Apology.");
        names.push_back(name);
    }
    const auto package = open_read(archive);
    extract_factory(package, output, control, names);
    for (const auto& name : names) {
        const auto file = open_read(output / wide(name));
        require(hash(file, true, &control) == files.at(name), L"Хеш ресурса Apology не совпадает с манифестом.");
    }
    save(output / L"inventory.json", raw);
}

void install_defaults(const fs::path& target, const fs::path& stage, Control& control, bool seed_user = true)
{
    if (!plain(stage / L"ApologyDefaults.zip", false)) return;
    const auto gate = lock_client(target);
    control.report({L"Устанавливаем ресурсы Apology", L"Проверяем фоны, ReShade и дополнительные компоненты."});
    Scratch workdir(target);
    const auto next = workdir.path / L"defaults";
    unpack_defaults(stage, next, control);
    const auto current = target / L"ApologyDefaults";
    const auto previous = state(target) / L"defaults-previous";
    if (!plain(current, true) && plain(previous, true))
        require(MoveFileExW(previous.c_str(), current.c_str(), MOVEFILE_WRITE_THROUGH), L"Не удалось восстановить ресурсы Apology.");
    remove_tree(previous);
    if (plain(current, true))
        require(MoveFileExW(current.c_str(), previous.c_str(), MOVEFILE_WRITE_THROUGH), L"Не удалось заменить ресурсы Apology.");
    if (!MoveFileExW(next.c_str(), current.c_str(), MOVEFILE_WRITE_THROUGH)) {
        if (plain(previous, true)) MoveFileExW(previous.c_str(), current.c_str(), MOVEFILE_WRITE_THROUGH);
        throw Error{L"Не удалось разместить ресурсы Apology."};
    }
    remove_tree(previous);
    const auto seed_file = [&](const wchar_t* name, const fs::path& destination) {
        const auto source = current / name;
        if (!plain(source, false)) return;
        directories(destination.parent_path(), true);
        if (!CopyFileW(source.c_str(), destination.c_str(), TRUE)) {
            const DWORD error = GetLastError();
            require(error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS,
                L"Не удалось создать стартовые настройки Apology.");
        }
    };
    seed_file(L"ReShade.ini", target / L"ReShade.ini");
    seed_file(L"ReShadePreset.ini", target / L"ReShadePreset.ini");
    seed_file(L"ReShadePreset.ini", target / L"Apology-Presets" / L"Sandstone-Storm-Grade.ini");
    seed_file(L"ReShade-Alternate.ini", target / L"Apology-Presets" / L"Apology-Alternate.ini");
    if (seed_user) {
        const auto layout = current / L"standoff-controls.json";
        if (plain(layout, false)) seed_standoff_controls(small_file(layout, 1024 * 1024));
        const auto spammer = current / L"Spammer";
        const auto user_spammer = known(FOLDERID_LocalAppData) / L"Apology" / L"Spammer";
        if (plain(spammer, true)) {
            for (const auto& item : fs::directory_iterator(spammer)) {
                const auto name = item.path().filename();
                const auto relative = fs::path(L"Spammer") / name;
                seed_file(relative.c_str(), user_spammer / name);
            }
        }
    }
}
}

void install(const fs::path& target, const fs::path& stage, const Release& release, Mode mode, Control& control)
{
    const auto previous = installed_version(target);
    if (!previous.empty()) {
        const auto old_version = version_numbers(previous), new_version = version_numbers(release.version);
        require(new_version > old_version || release.version == previous,
            L"Установка предыдущей версии заблокирована.");
        if (mode == Mode::repair) require(release.version == previous, L"Выберите обновление, чтобы установить другую версию.");
    }
    control.report({L"Проверяем файлы выпуска", L"Сверяем компоненты Apology и версию движка."});
    std::vector<Handle> held;
    verify_client(target, stage, release.version, true, control, &held);
    verify_client(target, stage, release.version, false, control, &held);
    control.checkpoint();
    closed(target);
    control.report({L"Устанавливаем Apology", L"Сохраняем предыдущий выпуск и заменяем проверенные файлы.", 0, 0, 0, false, false});
    transaction(target, stage, release.version, false);
}

void uninstall(const fs::path& target, bool keep, Control& control)
{
    control.report({L"Удаляем Apology", L"Возвращаем прежние файлы и удаляем ярлыки.", 0, 0, 0, false, false});
    const auto request = removal_request(target);
    if (plain(request, false)) {
        const auto decision = small_file(request, 1);
        require(decision == "0" || decision == "1", L"Повреждён журнал удаления Apology.");
        keep = decision == "1";
    } else save_journal(request, keep ? "1" : "0");
    if (!installed_version(target).empty() || plain(state(target) / L"pending" / L"ready", false))
        transaction(target, {}, {}, true);
    remove_factory_client(target, keep, control);
    if (plain(target / components::wide_filename, false)) {
        const auto gate = lock_client(target);
        const auto catalog = read_catalog(target, {});
        for (const auto& [name, file] : catalog.files) {
            if (name != components::bootstrap && name.rfind("ApologyModules/", 0) != 0) continue;
            const auto installed = target / wide(name);
            change_file(installed, std::nullopt, {});
            prune_component_parents(target, installed);
        }
        RemoveDirectoryW(win_path(target / L"ApologyModules").c_str());
        change_file(target / components::wide_filename, std::nullopt, {});
    }
    remove_tree(target / L"ApologyDefaults");
    remove_tree(state(target) / L"defaults-previous");
    if (!keep) {
        const auto user = known(FOLDERID_LocalAppData) / L"Apology";
        for (const auto* folder : {L"backgrounds", L"Apology-Presets", L"SpammerState", L"Spammer"}) remove_tree(user / folder);
        for (const auto* file : {L"profiles.ini", L"settings.ini", L"runtime.ini"}) {
            if (plain(user / file, false)) require(DeleteFileW((user / file).c_str()), L"Не удалось удалить пользовательские настройки.");
        }
    }
    unregister_installation(target);
    require(DeleteFileW(request.c_str()), L"Не удалось завершить удаление Apology.");
}

void register_installation(const fs::path& target, const std::string& version)
{
    const auto maint = state(target) / L"ApologySetup.exe";
    if (!plain(maint, false)) copy_checked(self(), maint);
    else if (!same(self(), maint)) {
        bool current;
        { const auto installed = open_read(maint), running = open_read(self()); current = hash(installed, true) == hash(running, true); }
        if (!current) {
            Scratch temporary(state(target));
            change_file(maint, self(), temporary.path / L"swap");
        }
    }
    one_link(known(FOLDERID_Programs) / L"Apology.lnk", target, false);
    one_link(known(FOLDERID_Desktop) / L"Apology.lnk", target, false);
    HKEY raw = nullptr;
    require(RegCreateKeyExW(HKEY_CURRENT_USER, app_key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &raw, nullptr) == ERROR_SUCCESS,
        L"Не удалось зарегистрировать Apology в параметрах Windows.");
    const std::unique_ptr<std::remove_pointer_t<HKEY>, decltype(&RegCloseKey)> key(raw, RegCloseKey);
    const auto value = [&](const wchar_t* name, const std::wstring& text) {
        require(RegSetValueExW(raw, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(text.c_str()),
            static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS, L"Не удалось зарегистрировать Apology в параметрах Windows.");
    };
    value(L"DisplayName", L"Apology"); value(L"Publisher", L"Apology"); value(L"DisplayVersion", wide(version));
    value(L"InstallLocation", target.wstring()); value(L"DisplayIcon", (target / L"ApologyLauncher.exe").wstring());
    value(L"UninstallString", quoted(maint) + L" --remove " + quoted(target));
}

void unregister_installation(const fs::path& target)
{
    if (!plain(target / L"ApologyLauncher.exe", false)) {
        one_link(known(FOLDERID_Programs) / L"Apology.lnk", target, true);
        one_link(known(FOLDERID_Desktop) / L"Apology.lnk", target, true);
    }
    if (same(from_reg(L"InstallLocation"), target)) {
        const auto status = RegDeleteTreeW(HKEY_CURRENT_USER, app_key);
        require(status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND, L"Не удалось удалить регистрацию Apology.");
    }
}

void launch(const fs::path& target)
{
    require(!installed_version(target).empty() && plain(target / L"ApologyLauncher.exe", false), L"Установленный лаунчер Apology не найден.");
    const auto launcher = target / L"ApologyLauncher.exe";
    std::vector<Handle> held;
    Control control;
    verify_client(target, target, installed_version(target), true, control, &held);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    require(CreateProcessW(launcher.c_str(), nullptr, nullptr, nullptr, FALSE, 0, nullptr, target.c_str(), &si, &pi),
        L"Windows не удалось запустить Apology.");
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
}

bool boot_client(bool updates)
{
    const auto executable = self();
    require(same(executable.filename(), wide(components::bootstrap)), L"Команда доступна из загрузчика Apology.");
    const auto target = executable.parent_path();
    const auto version = recover_update(target, true);
    Control control;
    control.report = [](Status) {};
    const auto child = [&](const fs::path& path, const std::wstring& args) {
        auto command = quoted(path) + args;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        require(CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
            target.c_str(), &startup, &process), L"Windows не удалось открыть проверенный компонент Apology.");
        CloseHandle(process.hThread);
        return Handle(process.hProcess);
    };
    try {
        const auto manifest = read_catalog(target, version);
        if (!updates) {
            verify_client(target, target, version, true, control, nullptr, true);
            const auto launcher = target / L"ApologyLauncher.exe";
            const auto held = open_read(launcher);
            const auto expected = manifest.files.at("ApologyLauncher.exe");
            require(length(held) == expected.bytes && hash(held, true) == expected.sha256, L"Лаунчер повреждён.");
            child(launcher, L"");
            return true;
        }
        const auto cache = known(FOLDERID_LocalAppData) / L"Apology" / L"SetupCache";
        Scratch run(cache);
        const auto copied = run.path / L"ApologyUpdater.exe";
        copy_checked(target / L"ApologyUpdater.exe", copied);
        const auto expected = manifest.files.at("ApologyUpdater.exe");
        const auto held = open_read(copied);
        require(length(held) == expected.bytes && hash(held, true) == expected.sha256, L"Апдейтер повреждён.");
        const auto worker = child(copied, L" --ota " + quoted(target));
        WaitForSingleObject(worker, INFINITE);
        return true;
    } catch (const Error&) { return false; }
}

std::string recover_update(const fs::path& target, bool repair)
{
    require(!delivery_test && plain(target, true) && !plain(removal_request(target), false),
        L"Установка Apology недоступна для обновления.");
    {
        const auto gate = lock_client(target);
        require(!plain(state(target) / L"pending" / L"ready", false),
            L"Завершите незаконченные действия в мастере установки Apology.");
        if (plain(state(target) / L"ota-pending", true)) {
            closed(target);
            recover(target, true);
        }
    }
    const auto version = installed_version(target);
    require(!version.empty(), L"Установленный выпуск Apology не найден.");
    version_numbers(version);
    Control control;
    if (!repair) verify_client(target, target, version, true, control, nullptr, true);
    return version;
}

bool check_components(const fs::path& target, const std::string& version, Control& control)
{
    control.report({L"Проверяем целостность Apology", L"Сверяем подписанные файлы установленной версии."});
    try {
        verify_client(target, target, version, true, control, nullptr, true);
        if (uses_components(version)) verify_components(target, read_catalog(target, version), control);
        return true;
    } catch (const Error&) { return false; }
}

// The launcher has already verified this executable against the signed inventory.
std::string update_status(const fs::path& target)
{
    const auto installed = read_catalog(target, {}).version;
    require(installed_version(target) == installed && !plain(state(target) / L"ota-pending", true),
        L"Обновление Apology уже выполняется.");
    Control control;
    control.report = [](Status) {};
    auto client = license_client();
    try {
        const auto session = authorize(client, std::nullopt, control, installed + "-ota");
        return installed + '\n' + update_version(session.release, installed) + '\n';
    } catch (const NoUpdate&) {
        return installed + '\n';
    }
}

std::string update_version(const Release& release, const std::string& base)
{
    const std::string suffix = "-ota." + base;
    require(release.version.size() > suffix.size() &&
        release.version.compare(release.version.size() - suffix.size(), suffix.size(), suffix) == 0,
        L"Обновление предназначено для другой версии Apology.");
    const auto next = release.version.substr(0, release.version.size() - suffix.size());
    require(next.find('-') == std::string::npos && version_numbers(next) > version_numbers(base),
        L"Предыдущая версия Apology заблокирована.");
    return next;
}

static void apply_release(const fs::path& target, const Session& session, const std::string& base, bool repair, Control& control)
{
    require(!repair || (uses_components(base) && session.release.version == base + "-repair"),
        L"Пакет восстановления предназначен для другой версии.");
    const auto next = repair ? base : update_version(session.release, base);
    const bool modern = uses_components(base);
    require(session.release.size <= (modern ? components::archive_limit : 128ULL * 1024 * 1024),
        L"Пакет обновления слишком велик.");
    const auto cache = known(FOLDERID_LocalAppData) / L"Apology" / L"SetupCache";
    directories(cache, true);
    const auto wizard = exclusive_file(cache / L"operation.lock", L"Другая операция Apology уже выполняется.");
    const auto archive = cache / (L"ota-" + wide(session.release.digest) + L".part");
    Scratch scratch(cache);
    const auto stage = scratch.path / L"stage";
    auto license = license_client();
    {
        const auto part = exclusive_file(archive, L"Не удалось открыть файл обновления.");
        space(cache, 2 * session.release.size + 64ULL * 1024 * 1024);
        download(license, session, part, control);
        control.report({L"Проверяем обновление", L"Распаковываем подписанный пакет."});
        extract_update(part, stage, control, modern);
    }
    confirm_license(license, control);
    if (modern) apply_catalog(target, stage, base, next, repair, control);
    else commit_update(target, stage, base, next, control);
    DeleteFileW(archive.c_str());
}

void apply_update(const fs::path& target, const Session& session, const std::string& base, Control& control)
{
    apply_release(target, session, base, false, control);
}

void apply_repair(const fs::path& target, const Session& session, const std::string& version, Control& control)
{
    apply_release(target, session, version, true, control);
}

void commit_update(const fs::path& target, const fs::path& stage, const std::string& base, const std::string& next, Control& control)
{
    {
        const auto gate = lock_client(target);
        closed(target);
        recover(target, true);
        require(installed_version(target) == base && !plain(removal_request(target), false) &&
                !plain(state(target) / L"pending" / L"ready", false),
            L"Версия Apology изменилась. Проверьте обновления снова.");
        verify_client(target, target, base, true, control, nullptr, true);
        const auto pending = state(target) / L"ota-pending";
        auto list = managed();
        list.push_back(".apology-setup/installed");
        std::vector<std::string> changes;
        for (const auto& name : managed())
            if (plain(stage / wide(name), false)) changes.push_back(name);
        // Commit the manifest after its components.
        const auto manifest = std::find(changes.begin(), changes.end(), "Apology.release");
        require(manifest != changes.end(), L"В обновлении отсутствует манифест запуска.");
        std::rotate(manifest, manifest + 1, changes.end());
        control.checkpoint();
        {
            std::vector<Handle> verified;
            verify_client(target, stage, next, true, control, &verified, true);
            verify_client(target, stage, next, false, control, &verified, true);
        }
        control.checkpoint();
        snapshot(target, pending, list);
        try {
            const auto total = static_cast<Count>(changes.size() + 1);
            Count done = 0;
            for (const auto& name : changes) {
                control.report({L"Устанавливаем обновление", wide(name), done++, total, 0, false, false});
                change_file(target / wide(name), stage / wide(name), pending / L"swap");
            }
            save(pending / L"version", next);
            change_file(state(target) / L"installed", pending / L"version", pending / L"swap");
            verify_client(target, target, next, true, control, nullptr, true);
            verify_client(target, target, next, false, control, nullptr, true);
            control.report({L"Устанавливаем обновление", L"Проверка завершена.", total, total, 0, false, false});
            require(DeleteFileW((pending / L"ready").c_str()), L"Не удалось зафиксировать обновление.");
        } catch (...) {
            recover(target, true);
            throw;
        }
        remove_tree(pending);
    }
}

void work(const fs::path& target, Mode mode, std::optional<Session> session, bool keep, Control& control, HWND owner, const std::optional<LocalPackage>& local)
{
    const auto cache = known(FOLDERID_LocalAppData) / L"Apology" / L"SetupCache";
    directories(cache, true);
    const auto wizard = exclusive_file(cache / L"operation.lock", L"Другой мастер Apology уже выполняет операцию.");
    preflight(target, mode);
    control.checkpoint();
    if (plain(state(target) / L"pending", true) || plain(state(target) / L"ota-pending", true)) {
        const auto gate = lock_client(target);
        recover(target, true);
        recover(target);
    }
    if (mode == Mode::remove) { uninstall(target, keep, control); return; }
    auto license = license_client();
    const auto installed = installed_version(target);
    Release release;
    if (local) {
        auto manifest = small_file(local->manifest, 16384);
        manifest.erase(manifest.find_last_not_of("\r\n \t") + 1);
        release = package_manifest(manifest);
    } else {
        if (mode == Mode::repair && !installed.empty() && (!session || session->release.version != installed))
            session = authorize(license, std::nullopt, control, installed);
        if (!session) session = authorize(license, std::nullopt, control);
        release = session->release;
    }
    require(release.version.find("-ota.") == std::string::npos, L"Для мастера нужен полный пакет Apology.");
    if (!installed.empty())
        require(version_numbers(release.version) >= version_numbers(installed), L"Предлагается более ранний выпуск.");
    const auto archive = local ? local->archive : cache / (L"release-" + wide(release.digest) + L".part");
    if (!local) for (const auto& item : fs::directory_iterator(cache)) {
        const auto name = item.path().filename().wstring();
        if (name.size() == 56 && name.compare(0, 8, L"release-") == 0 && item.path().extension() == L".part" &&
            !same(item.path(), archive) && plain(item.path(), false))
            require(DeleteFileW(item.path().c_str()), L"Не удалось удалить частичную загрузку предыдущего выпуска.");
    }
    Scratch workdir(cache, L"release-work");
    const auto stage = workdir.path / L"stage";
    if (local) {
        control.report({L"Проверяем локальный пакет", L"Сверяем размер, подпись и SHA-256 архива."});
        const auto file = open_read(archive);
        require(length(file) == release.size && hash(file, false, &control) == release.digest,
            L"Локальный архив отличается от подписанного выпуска.");
        extract(file, stage, control);
    } else {
        const auto file = exclusive_file(archive, L"Не удалось открыть файл загрузки.");
        const auto written = length(file);
        const auto missing = written <= session->release.size ? session->release.size - written : session->release.size;
        space(cache, missing + session->release.size + 64 * 1024 * 1024);
        download(license, *session, file, control);
        control.checkpoint();
        control.report({L"Распаковываем выпуск", L"Создаём файлы в изолированной временной папке."});
        extract(file, stage, control);
    }
    if (delivery_test) {
        if (!local) DeleteFileW(archive.c_str());
        return;
    }
    if (version_numbers(release.version) >= version_numbers("102.0.5"))
        require(plain(stage / L"ApologyDefaults.zip", false) && plain(stage / L"ApologyDefaults.inventory.json", false),
            L"В полном выпуске отсутствует обязательный комплект ресурсов Apology.");
    verify_client(target, stage, release.version, true, control);
    confirm_license(license, control);
    if (mode == Mode::repair) repair_factory_client(target, stage, release.version, control);
    else if (mode == Mode::update && managed_factory(target)) {
        try { verify_client(target, stage, release.version, false, control); }
        catch (const Error&) { repair_factory_client(target, stage, release.version, control); }
    }
    const auto previous_factory = factory_retained(target);
    if (plain(previous_factory, false)) {
        restore_factory_client(target, stage, release.version, control);
        install(target, stage, release, mode, control);
    } else if (engine_present(target)) install(target, stage, release, mode, control);
    else {
        Scratch pending(target.parent_path());
        const auto client = pending.path / L"Client";
        prepare_factory_client(client, stage, release.version, control);
        install(client, stage, release, mode, control);
        if (plain(target, true)) require(RemoveDirectoryW(target.c_str()), L"Для установки движка нужна пустая папка.");
        require(MoveFileExW(client.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH), L"Не удалось разместить Apology в выбранной папке.");
    }
    const auto pending_install = state(target) / L"system-readiness-pending";
    if (!plain(pending_install, false)) save_journal(pending_install, "1");
    provision_engine(target, stage, control, owner);
    install_defaults(target, stage, control);
    initialize_catalog(target, stage, release.version, control);
    const auto pawnio = target / L"ApologyDefaults" / L"hardware-monitor" / L"PawnIO_setup.exe";
    if (plain(stage / L"ApologyDefaults.zip", false) && plain(pawnio, false) && !kernel_driver_registered(L"PawnIO")) {
        control.report({L"Устанавливаем драйвер датчиков", L"Windows может запросить права для PawnIO."});
        const auto result = run_elevated(L"--install-pawnio " + quoted(pawnio), owner);
        if (result == 3010) throw Error{L"Перезагрузите Windows и снова откройте ApologySetup, чтобы завершить установку PawnIO."};
        require(result == 0 && kernel_driver_registered(L"PawnIO"), L"Не удалось установить драйвер датчиков PawnIO.");
    }
    finish_readiness(target, control);
    register_installation(target, release.version);
    require(DeleteFileW(win_path(pending_install).c_str()), L"Не удалось завершить проверку установки.");
    if (plain(previous_factory, false))
        require(DeleteFileW(previous_factory.c_str()), L"Не удалось завершить запись повторной установки.");
    if (!local) DeleteFileW(archive.c_str());
}

#ifdef APOLOGY_SETUP_TESTS
void audit_zip(const fs::path& sandbox, const fs::path& manifest, const fs::path& archive)
{
    Control control;
    control.report = [](Status) {};
    auto signed_manifest = small_file(manifest, 16384);
    signed_manifest.erase(signed_manifest.find_last_not_of("\r\n \t") + 1);
    const auto release = package_manifest(signed_manifest);
    const auto file = open_read(archive);
    require(length(file) == release.size && hash(file, false, &control) == release.digest,
        L"Audit: archive digest mismatch");
    Scratch scratch(sandbox);
    extract(file, scratch.path, control);
    if (!delivery_test) {
        verify_client({}, scratch.path, release.version, true, control);
        const auto engine = open_read(scratch.path / L"EngineSetup.exe");
        require(hash(engine, true, &control) == engine_hash, L"Audit: unexpected factory engine");
        if (plain(scratch.path / L"FactoryClient.zip", false)) {
            const auto client = scratch.path / L"VerifiedClient";
            prepare_factory_client(client, scratch.path, release.version, control);
            require(DeleteFileW((client / L"HD-Player.exe").c_str()), L"Engine repair fixture failed");
            repair_factory_client(client, scratch.path, release.version, control);
            verify_client(client, scratch.path, release.version, false, control);
            transaction(client, scratch.path, release.version, false);
            if (plain(scratch.path / L"ApologyDefaults.zip", false)) {
                save(client / L"ReShade.ini", "[GENERAL]\nPresetPath=existing.ini\n");
                install_defaults(client, scratch.path, control, false);
                require(small_file(client / L"ReShade.ini", 128) == "[GENERAL]\nPresetPath=existing.ini\n" &&
                    plain(client / L"ReShadePreset.ini", false) &&
                    plain(client / L"ApologyDefaults" / L"android" / L"ApologyTraining.apk", false),
                    L"Audit: factory defaults did not preserve configuration or install required files");
            }
            initialize_catalog(client, scratch.path, release.version, control);
            {
                const auto held = open_read(client / L"Bluestacks.exe");
                bool blocked = false;
                try { uninstall(client, true, control); }
                catch (const Error&) { blocked = true; }
                require(blocked && installed_version(client).empty() && plain(removal_request(client), false),
                    L"Uninstall did not retain its retry marker");
            }
            uninstall(client, true, control);
            require(!plain(removal_request(client), false) && !plain(client / L"Bluestacks.exe", false) &&
                !plain(client / wide(components::bootstrap), false) && !plain(client / components::wide_filename, false),
                L"Uninstall did not complete on retry");
            save(client / L"installation.id", "retained local identifier");
            restore_factory_client(client, scratch.path, release.version, control);
            verify_client(client, scratch.path, release.version, false, control);
            transaction(client, scratch.path, release.version, false);
            require(installed_version(client) == release.version &&
                small_file(client / L"installation.id", 64) == "retained local identifier",
                L"Reinstallation after removal did not preserve local data");
        }
    }
}

void offline_update(const fs::path& sandbox, const fs::path& old_stage, const std::string& base,
                    const fs::path& manifest, const fs::path& archive)
{
    Control control;
    control.report = [](Status) {};
    Scratch test(sandbox);
    const auto root = test.path / L"client";
    prepare_factory_client(root, old_stage, base, control);
    transaction(root, old_stage, base, false);
    save(root / L"profiles.ini", "custom resolution");
    save(root / L"userdata.vdi", "Android data fixture");
    save(root / L"installation.id", "existing binding");
    directories(root / L"ApologyDefaults", true);
    save(root / L"ApologyDefaults" / L"inventory.json", "factory resources");
    save(root / L"ReShade.ini", "custom ReShade setup");
    auto token = small_file(manifest, 16384);
    token.erase(token.find_last_not_of("\r\n \t") + 1);
    const auto release = package_manifest(token);
    const auto next = update_version(release, base);
    const auto zip = open_read(archive);
    require(length(zip) == release.size && hash(zip, false, &control) == release.digest, L"OTA archive integrity failed");
    const auto stage = test.path / L"stage";
    extract_update(zip, stage, control);
    {
        const auto held = open_read(root / L"Apology.release");
        bool blocked = false;
        try { commit_update(root, stage, base, next, control); }
        catch (const Error&) { blocked = true; }
        require(blocked && installed_version(root) == base && !plain(state(root) / L"ota-pending", true),
            L"OTA failed to roll back after a locked manifest");
        verify_client(root, root, base, true, control);
    }
    {
        const auto pending = state(root) / L"ota-pending";
        auto list = managed();
        list.push_back(".apology-setup/installed");
        snapshot(root, pending, list);
        change_file(root / L"Apology.release", stage / L"Apology.release", pending / L"swap");
    }
    require(recover_update(root) == base, L"Interrupted OTA was not recovered");
    commit_update(root, stage, base, next, control);
    require(recover_update(root) == next, L"OTA version did not survive reopen");
    require(small_file(root / L"profiles.ini", 128) == "custom resolution" &&
            small_file(root / L"userdata.vdi", 128) == "Android data fixture" &&
            small_file(root / L"installation.id", 128) == "existing binding" &&
            small_file(root / L"ApologyDefaults" / L"inventory.json", 128) == "factory resources" &&
            small_file(root / L"ReShade.ini", 128) == "custom ReShade setup", L"OTA changed user or factory files");
}

void offline_components(const fs::path& sandbox, const fs::path& base_stage, const fs::path& update_manifest,
                        const fs::path& update_zip, const fs::path& repair_manifest, const fs::path& repair_zip)
{
    Control control;
    control.report = [](Status) {};
    const auto package = [](const fs::path& path) {
        auto token = small_file(path, 16384);
        token.erase(token.find_last_not_of("\r\n \t") + 1);
        return package_manifest(token);
    };
    const auto update = package(update_manifest);
    const auto separator = update.version.find("-ota.");
    require(separator != std::string::npos, L"Audit: invalid OTA version");
    const auto base = update.version.substr(separator + 5);
    const auto next = update_version(update, base);
    const auto repair = package(repair_manifest);
    require(repair.version == next + "-repair", L"Audit: invalid repair version");
    Scratch test(sandbox);
    const auto root = test.path / L"client";
    prepare_factory_client(root, base_stage, base, control);
    transaction(root, base_stage, base, false);
    save(root / L"ReShade.ini", "user preset");
    save(root / L"userdata.vdi", "test Android data");
    install_defaults(root, base_stage, control, false);
    initialize_catalog(root, base_stage, base, control);
    const auto baseline = read_catalog(root, base);
    const auto extract_signed = [&](const Release& release, const fs::path& archive, const fs::path& stage) {
        const auto file = open_read(archive);
        require(length(file) == release.size && hash(file, false) == release.digest, L"Audit: invalid package digest");
        extract_update(file, stage, control, true);
    };
    {
        const auto stage = test.path / L"failure";
        extract_signed(update, update_zip, stage);
        const auto held = open_read(root / L"Apology.release");
        bool blocked = false;
        try { apply_catalog(root, stage, base, next, false, control); }
        catch (const Error&) { blocked = true; }
        require(blocked && installed_version(root) == base && !plain(state(root) / L"ota-pending", true),
            L"Audit: locked release was not rolled back");
        verify_components(root, baseline, control);
    }
    {
        const auto stage = test.path / L"update";
        extract_signed(update, update_zip, stage);
        apply_catalog(root, stage, base, next, false, control);
    }
    require(recover_update(root) == next && check_components(root, next, control), L"Audit: OTA did not persist");
    const auto updated = read_catalog(root, next);
    const std::string diagnostic_module = "ApologyModules/Diagnostics/Apology-Input-Diagnostics.cmd";
    if (updated.files.count(diagnostic_module)) {
        const auto path = wide(diagnostic_module);
        { const auto verified = verify_diagnostic_script(root, path); }
        require(installation_readiness(root)["status"] == "warning", L"Audit: missing engine config was not reported");
        require(DeleteFileW(win_path(root / path).c_str()), L"Audit: cannot replace test diagnostics");
        save(root / path, "tampered diagnostic");
        bool blocked = false;
        try { const auto verified = verify_diagnostic_script(root, path); }
        catch (const Error&) { blocked = true; }
        require(blocked, L"Audit: unverified diagnostics could start");
    }
    for (const auto& [name, file] : baseline.files) {
        if (!updated.files.count(name))
            require(!plain(root / wide(name), false), L"Audit: obsolete file still exists");
    }
    require(DeleteFileW((root / L"ApologyLauncher.exe").c_str()), L"Audit: cannot remove test launcher");
    save(root / L"ApologyLauncher.exe", "corrupt launcher");
    require(DeleteFileW((root / L"generic" / L"ApologyCapture.exe").c_str()), L"Audit: cannot remove test helper");
    require(!check_components(root, next, control), L"Audit: failed to notice damage");
    const auto station = test.path / L"repair";
    extract_signed(repair, repair_zip, station);
    apply_catalog(root, station, next, next, true, control);
    if (updated.files.count(diagnostic_module)) {
        const auto verified = verify_diagnostic_script(root, wide(diagnostic_module));
    }
    require(check_components(root, next, control) && small_file(root / L"ReShade.ini", 128) == "user preset" &&
        small_file(root / L"userdata.vdi", 128) == "test Android data", L"Audit: repair or user data check failed");
}

void offline_tests(const fs::path& sandbox, const fs::path& good, const fs::path& bad, const fs::path& path_attack)
{
    Scratch test(sandbox);
    Control control;
    control.report = [](Status) {};
    auto rejected = [&](const fs::path& archive, const wchar_t* label) {
        const auto file = open_read(archive);
        try { extract(file, test.path / L"rejected", control); }
        catch (const Error&) { return; }
        throw Error{label};
    };
    rejected(bad, L"Corrupted ZIP accepted");
    rejected(path_attack, L"Path traversal accepted");
    {
        const auto file = open_read(good);
        extract(file, test.path / L"archive", control);
        require(plain(test.path / L"archive" / L"payload.bin", false), L"Fixture failed to extract");
    }
    const auto root = test.path / L"client";
    const auto v1 = test.path / L"incoming-1", v2 = test.path / L"incoming-2";
    for (const auto& item : managed()) {
        const auto path = wide(item);
        directories((v1 / path).parent_path(), true);
        directories((v2 / path).parent_path(), true);
        save(v1 / path, "first"); save(v2 / path, "second");
    }
    directories(root, true);
    save(root / L"presets.ini", "custom sensitivity");
    save(root / L"userdata.vdi", "Android data");
    bool insufficient_space = false;
    try { space(root, (std::numeric_limits<Count>::max)()); }
    catch (const Error&) { insufficient_space = true; }
    require(insufficient_space, L"Disk space preflight accepted an allocation larger than the volume");
    transaction(root, v1, "102.0.0", false);
    require(installed_version(root) == "102.0.0", L"Fresh install failed");
    {
        const auto gate = lock_client(root);
        bool concurrent = false;
        try { lock_client(root); }
        catch (const Error&) { concurrent = true; }
        require(concurrent, L"Concurrent transaction acquired the client lock");
        auto list = managed();
        list.push_back(".apology-setup/installed");
        const auto pending = state(root) / L"pending";
        snapshot(root, pending, list);
        change_file(root / L"ApologyLauncher.exe", v2 / L"ApologyLauncher.exe", pending / L"swap");
        recover(root);
        require(small_file(root / L"ApologyLauncher.exe", 100) == "first" && !plain(pending, true),
            L"Recovery after interruption before commit failed");
        directories(pending, true);
        save(pending / L"ready.new", "interrupted write");
        recover(root);
        require(installed_version(root) == "102.0.0" && !plain(pending, true),
            L"Incomplete journal was treated as committed");
    }
    {
        const auto busy = open_read(root / L"ApologyLauncher.exe");
        bool failed = false;
        try { transaction(root, v2, "102.0.1", false); }
        catch (const Error&) { failed = true; }
        require(failed && installed_version(root) == "102.0.0" &&
            small_file(root / L"generic" / L"ApologyPlugin.dll", 100) == "first", L"Locked-file rollback failed");
    }
    transaction(root, v2, "102.0.1", false);
    require(installed_version(root) == "102.0.1", L"Update failed");
    require(DeleteFileW((root / L"generic" / L"ApologyPlugin.dll").c_str()) != 0, L"Repair fixture failed");
    transaction(root, v2, "102.0.1", false);
    require(small_file(root / L"generic" / L"ApologyPlugin.dll", 100) == "second", L"Repair failed");
    const auto shortcut = test.path / L"XANTARES.lnk";
    one_link(shortcut, root, false);
    require(remove_stock_link(shortcut, root / L"Bluestacks.exe") && plain(shortcut, false),
        L"Shortcut pointing to another executable was removed");
    require(remove_stock_link(shortcut, root / L"ApologyLauncher.exe") && !plain(shortcut, false),
        L"Recognized shortcut was not removed");
    transaction(root, {}, {}, true);
    require(installed_version(root).empty() && !plain(root / L"ApologyLauncher.exe", false), L"Removal failed");
    require(small_file(root / L"presets.ini", 100) == "custom sensitivity" &&
        small_file(root / L"userdata.vdi", 100) == "Android data", L"User data changed");
}
#endif
}
