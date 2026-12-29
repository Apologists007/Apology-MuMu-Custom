#include "setup.hpp"
#include "setup_config.hpp"
#include "internal.hpp"
#include "../release/network-compat.hpp"
#include <sodium.h>
#include <tlhelp32.h>
#include <algorithm>
#ifdef APOLOGY_SETUP_TESTS
#include <limits>
#endif
#include <sstream>
#include <set>

namespace setup {
namespace protocol = apology::licensing::detail;
namespace {
struct ReleaseFile { const char* root; const char* path; const wchar_t* wide_path; };
#include "release_configuration.h"

constexpr wchar_t app_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Apology.Network";
constexpr char engine_hash[] = "9176374325a06cc1a9d08827a5a64e395d9632636adec447bec0eed3cbb8c876";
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
    for (const auto& item : fs::directory_iterator(path)) {
        const auto attrs = GetFileAttributesW(item.path().c_str());
        require(attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_REPARSE_POINT), L"Удаление остановлено из-за ссылки в папке данных.");
        if (attrs & FILE_ATTRIBUTE_DIRECTORY) remove_tree(item.path());
        else require(DeleteFileW(item.path().c_str()), L"Не удалось удалить файл. Закройте Apology.");
    }
    require(RemoveDirectoryW(path.c_str()), L"Не удалось удалить папку установки.");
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
    Handle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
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
    require(!plain(to, false) && CopyFileW(from.c_str(), to.c_str(), TRUE), L"Не удалось сохранить копию файла выпуска.");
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
        if (existing) require(DeleteFileW(target.c_str()), L"Файл занят. Закройте Apology и повторите операцию.");
        return;
    }
    if (plain(temporary, false)) require(DeleteFileW(temporary.c_str()), L"Не удалось подготовить замену файла.");
    copy_checked(*source, temporary);
    require(MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH),
        L"Windows отказала в замене файла. Закройте Apology и проверьте права на папку.");
}

void recover(const fs::path& root, bool ota = false)
{
    const auto pending = state(root) / (ota ? L"ota-pending" : L"pending");
    if (!plain(pending, true)) return;
    const auto ready = pending / L"ready";
    if (plain(ready, false)) {
        try {
            const auto flags = small_file(ready, 64);
            auto list = managed();
            list.push_back(".apology-setup/installed");
            if (flags.size() + 1 == list.size()) list.erase(list.end() - 2); // Pre-OTA journal.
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
            !same(current, target / L"ApologyLauncher.exe")) return;
        if (remove) {
            require(DeleteFileW(path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND, L"Не удалось удалить ярлык Apology.");
            return;
        }
    }
    if (remove) return;
    const auto launcher = target / L"ApologyLauncher.exe";
    link->SetPath(launcher.c_str());
    link->SetWorkingDirectory(target.c_str());
    link->SetIconLocation(launcher.c_str(), 0);
    link->SetDescription(L"Запустить Apology");
    require(SUCCEEDED(file->Save(path.c_str(), TRUE)), L"Не удалось записать ярлык Apology.");
}

void closed(const fs::path& root, bool system_install = false)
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

bool engine_driver_registered()
{
    const std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>
        manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), CloseServiceHandle);
    require(manager != nullptr, L"Не удалось проверить драйвер Android.");
    const std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>
        driver(OpenServiceW(manager.get(), L"MuMuNxSup", SERVICE_QUERY_STATUS), CloseServiceHandle);
    if (!driver && GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST) return false;
    SERVICE_STATUS status{};
    require(driver && QueryServiceStatus(driver.get(), &status), L"Не удалось проверить драйвер Android.");
    return (status.dwServiceType & SERVICE_KERNEL_DRIVER) != 0;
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

int install_factory_engine(const fs::path& executable)
{
    std::vector<Handle> held;
    pin_directories(executable.parent_path(), held);
    const auto verified = open_read(executable);
    require(hash(verified, true) == engine_hash, L"Установщик движка отличается от утверждённого файла.");
    auto args = quoted(executable) + L" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- /LANG=russian"
        L" /RESTARTEXITCODE=3010 /NOICONS /NOCLOSEAPPLICATIONS";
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
    if (!has_engine || !has_inventory || !engine_driver_registered()) {
        closed(target, true);
        if (!plain(marker, false)) save_journal(marker, "1");
        control.report({L"Устанавливаем системные компоненты", L"Windows может запросить права для драйвера.", 0, 0, 0, false, false});
        const auto code = run_elevated(L"--install-factory-engine " + quoted(stage / L"EngineSetup.exe"), owner);
        if (code == 3010) throw Error{L"Перезагрузите Windows и снова откройте ApologySetup, чтобы завершить установку."};
        if (code) throw Error{L"Не удалось установить движок XANTARES. Код Windows " + std::to_wstring(code) + L"."};
        require(engine_driver_registered(), L"Установщик движка не зарегистрировал драйвер Android.");
    }
    if (plain(marker, false)) {
        if (!remove_factory_desktop_shortcut())
            require(run_elevated(L"--remove-stock-shortcuts", owner) == 0, L"Не удалось убрать штатный ярлык XANTARES.");
        require(DeleteFileW(marker.c_str()), L"Не удалось завершить запись системной установки.");
    }
    for (const auto name : {L"Xantares.Native.json", L"installation.id"}) {
        if (!plain(target / name, false) && plain(stock / name, false))
            copy_checked(stock / name, target / name);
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
    if (!keep) {
        const auto user = known(FOLDERID_LocalAppData) / L"Apology";
        for (const auto* folder : {L"backgrounds", L"Apology-Presets"}) remove_tree(user / folder);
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

std::string recover_update(const fs::path& target)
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
    verify_client(target, target, version, true, control, nullptr, true);
    return version;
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

void apply_update(const fs::path& target, const Session& session, const std::string& base, Control& control)
{
    const auto next = update_version(session.release, base);
    require(session.release.size <= 128ULL * 1024 * 1024, L"Пакет обновления слишком велик.");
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
        extract_update(part, stage, control);
    }
    confirm_license(license, control);
    commit_update(target, stage, base, next, control);
    DeleteFileW(archive.c_str());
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

void work(const fs::path& target, Mode mode, std::optional<Session> session, bool keep, Control& control, HWND owner)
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
    if (mode == Mode::repair && !installed.empty() && (!session || session->release.version != installed))
        session = authorize(license, std::nullopt, control, installed);
    if (!session) session = authorize(license, std::nullopt, control);
    if (!installed.empty()) require(version_numbers(session->release.version) >= version_numbers(installed), L"Сервер предлагает более ранний выпуск.");
    const auto archive = cache / (L"release-" + wide(session->release.digest) + L".part");
    for (const auto& item : fs::directory_iterator(cache)) {
        const auto name = item.path().filename().wstring();
        if (name.size() == 56 && name.compare(0, 8, L"release-") == 0 && item.path().extension() == L".part" &&
            !same(item.path(), archive) && plain(item.path(), false))
            require(DeleteFileW(item.path().c_str()), L"Не удалось удалить частичную загрузку предыдущего выпуска.");
    }
    Scratch workdir(cache, L"release-work");
    const auto stage = workdir.path / L"stage";
    {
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
        DeleteFileW(archive.c_str());
        return;
    }
    verify_client(target, stage, session->release.version, true, control);
    confirm_license(license, control);
    if (mode == Mode::repair) repair_factory_client(target, stage, session->release.version, control);
    else if (mode == Mode::update && managed_factory(target)) {
        try { verify_client(target, stage, session->release.version, false, control); }
        catch (const Error&) { repair_factory_client(target, stage, session->release.version, control); }
    }
    const auto previous_factory = factory_retained(target);
    if (plain(previous_factory, false)) {
        restore_factory_client(target, stage, session->release.version, control);
        install(target, stage, session->release, mode, control);
    } else if (engine_present(target)) install(target, stage, session->release, mode, control);
    else {
        Scratch pending(target.parent_path());
        const auto client = pending.path / L"Client";
        prepare_factory_client(client, stage, session->release.version, control);
        install(client, stage, session->release, mode, control);
        if (plain(target, true)) require(RemoveDirectoryW(target.c_str()), L"Для установки движка нужна пустая папка.");
        require(MoveFileExW(client.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH), L"Не удалось разместить Apology в выбранной папке.");
    }
    provision_engine(target, stage, control, owner);
    register_installation(target, session->release.version);
    if (plain(previous_factory, false))
        require(DeleteFileW(previous_factory.c_str()), L"Не удалось завершить запись повторной установки.");
    DeleteFileW(archive.c_str());
}

#ifdef APOLOGY_SETUP_TESTS
Release audit_manifest(const std::string& token);

void audit_zip(const fs::path& sandbox, const fs::path& manifest, const fs::path& archive)
{
    Control control;
    control.report = [](Status) {};
    auto signed_manifest = small_file(manifest, 16384);
    signed_manifest.erase(signed_manifest.find_last_not_of("\r\n \t") + 1);
    const auto release = audit_manifest(signed_manifest);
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
            {
                const auto held = open_read(client / L"Bluestacks.exe");
                bool blocked = false;
                try { uninstall(client, true, control); }
                catch (const Error&) { blocked = true; }
                require(blocked && installed_version(client).empty() && plain(removal_request(client), false),
                    L"Uninstall did not retain its retry marker");
            }
            uninstall(client, true, control);
            require(!plain(removal_request(client), false) && !plain(client / L"Bluestacks.exe", false),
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
    auto token = small_file(manifest, 16384);
    token.erase(token.find_last_not_of("\r\n \t") + 1);
    const auto release = audit_manifest(token);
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
            small_file(root / L"installation.id", 128) == "existing binding", L"OTA changed a user file");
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
