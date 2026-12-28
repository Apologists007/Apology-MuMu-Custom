#include "setup.hpp"
#include "setup_config.hpp"
#include "internal.hpp"
#include "../release/network-compat.hpp"
#include <sodium.h>
#include <tlhelp32.h>
#include <algorithm>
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
    explicit Scratch(const fs::path& parent) {
        directories(parent, true);
        path = parent / wide(protocol::new_challenge_id());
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

void recover(const fs::path& root)
{
    const auto pending = state(root) / L"pending";
    if (!plain(pending, true)) return;
    const auto ready = pending / L"ready";
    if (plain(ready, false)) {
        try {
            const auto flags = small_file(ready, 64);
            auto list = managed();
            list.push_back(".apology-setup/installed");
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
    save(destination / L"ready", flags);
}

void transaction(const fs::path& root, const fs::path& source, const std::string& version, bool remove)
{
    const auto pending = state(root) / L"pending";
    const auto baseline = state(root) / L"baseline";
    const auto lock = root / L"Apology.update.lock";
    if (GetFileAttributesW(lock.c_str()) != INVALID_FILE_ATTRIBUTES) plain(lock, false);
    Handle gate(CreateFileW(lock.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    require(gate.valid(), L"Apology используется или папка защищена. Закройте приложение и проверьте права записи.");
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
                std::optional<fs::path>(source / path);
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
                   std::vector<Handle>* held = nullptr)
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
        require(payload.at("schema") == "Apology.Windows.Release/1" && payload.at("version") == version &&
            files.is_array() && files.size() == std::size(release_files), L"Состав манифеста запуска не соответствует выпуску.");
        for (size_t i = 0; i < std::size(release_files); ++i) {
            const auto& policy = release_files[i];
            const auto& item = files.at(i);
            protocol::fields(item, {"root", "path", "bytes", "sha256"});
            require(item.at("root") == policy.root && item.at("path") == policy.path,
                L"Манифест запуска содержит неожиданный путь.");
            const auto& list = managed();
            const bool owned = std::find(list.begin(), list.end(), policy.path) != list.end();
            if (app != owned) continue;
            const auto path = (owned ? stage : root) / policy.wide_path;
            if (held) pin_directories(path.parent_path(), *held);
            auto file = open_read(path);
            const auto bytes = protocol::integer(item.at("bytes"), owned ? 1 : 0, 4000000000LL);
            const auto digest = hash(file, true, &control);
            require((!owned && digest == legacy_engine_hash(policy.path)) ||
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
        if (remove) { DeleteFileW(path.c_str()); return; }
    }
    if (remove) return;
    const auto launcher = target / L"ApologyLauncher.exe";
    link->SetPath(launcher.c_str());
    link->SetWorkingDirectory(target.c_str());
    link->SetIconLocation(launcher.c_str(), 0);
    link->SetDescription(L"Запустить Apology");
    require(SUCCEEDED(file->Save(path.c_str(), TRUE)), L"Не удалось записать ярлык Apology.");
}

void closed()
{
    Handle processes(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    require(processes.valid(), L"Не удалось проверить запущенные процессы Windows.");
    PROCESSENTRY32W item{};
    item.dwSize = sizeof(item);
    if (Process32FirstW(processes, &item)) do {
        const std::wstring name = item.szExeFile;
        require(_wcsicmp(name.c_str(), L"Bluestacks.exe") && _wcsicmp(name.c_str(), L"HD-Player.exe") &&
            _wcsicmp(name.c_str(), L"ApologyCapture.exe") && _wcsicmp(name.c_str(), L"ApologyLauncher.exe"),
            L"Закройте Apology, Android и запись перед изменением установки.");
    } while (Process32NextW(processes, &item));
}

using FactoryFile = std::pair<fs::path, std::string>;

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

void copy_factory_client(const fs::path& target, const fs::path& source, const fs::path& inventory, Control& control)
{
    Scratch staging(target.parent_path());
    const auto pending = staging.path / L"Client";
    for (const auto& [relative, digest] : factory_files(inventory, control)) {
        copy_checked(source / relative, pending / relative);
        const auto copied = open_read(pending / relative);
        require(hash(copied, true, &control) == digest, L"Файлы движка отличаются от чистого дистрибутива.");
    }
    require(engine_present(pending), L"Поставщик не установил необходимые компоненты движка.");
    // Native preferences and machine-specific metadata are created by the vendor installation.
    for (const auto optional : {L"Xantares.Native.json", L"installation.id", L"stock-android.flag"}) {
        if (plain(source / optional, false) && !plain(pending / optional, false)) copy_checked(source / optional, pending / optional);
    }
    directories(state(pending), true);
    save(state(pending) / L"factory-client", stock_inventory);
    require(MoveFileExW(pending.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH), L"Не удалось разместить движок в выбранной папке.");
}

void remove_factory_client(const fs::path& root, bool keep, Control& control)
{
    const auto receipt = state(root) / L"factory-client";
    if (!plain(receipt, false) || small_file(receipt, 64) != stock_inventory) return;
    const auto inventory = known(FOLDERID_ProgramFiles) / L"XANTARES" / L"SHA256SUMS.txt";
    if (!plain(inventory, false)) return;
    const auto files = factory_files(inventory, control);
    for (const auto& [relative, digest] : files) {
        const auto path = root / relative;
        directories(path.parent_path(), false);
        if (!plain(path, false)) continue;
        bool matches;
        { const auto file = open_read(path); matches = hash(file, true, &control) == digest; }
        if (matches) require(DeleteFileW(path.c_str()), L"Не удалось удалить файл движка из выбранной папки.");
    }
    if (!keep) for (const auto* name : {L"Xantares.Native.json", L"installation.id", L"stock-android.flag", L"ReShade.ini", L"ReShadePreset.ini"}) {
        const auto file = root / name;
        if (plain(file, false)) require(DeleteFileW(file.c_str()), L"Не удалось удалить настройки клиента.");
    }
    DeleteFileW(receipt.c_str());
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
        require(!installed_version(target).empty(), L"В этой папке нет установки, которой управляет ApologySetup.");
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
        if (!delivery_test && !engine_present(target)) {
            require(IsProcessorFeaturePresent(PF_VIRT_FIRMWARE_ENABLED),
                L"Включите аппаратную виртуализацию в UEFI, чтобы установить Android-движок.");
            require(!plain(target, true) || fs::is_empty(target), L"Для новой установки выберите пустую папку.");
        }
        space(target, delivery_test ? 32 * 1024 * 1024 : (engine_present(target) ? 1ULL : 10ULL) * 1024 * 1024 * 1024);
    }
    if (!delivery_test) closed();
}

void provision_engine(const fs::path& target, const fs::path& stage, Control& control, HWND owner)
{
    if (engine_present(target)) return;
    const auto stock = known(FOLDERID_ProgramData) / L"XANTARES" / L"Client";
    const auto program = known(FOLDERID_ProgramFiles) / L"XANTARES";
    const auto executable = stage / L"EngineSetup.exe";
    if (!plain(stock, true)) {
        std::vector<Handle> held;
        pin_directories(stage, held);
        const auto verified = open_read(executable);
        require(hash(verified, true, &control) == engine_hash, L"Подпись выпуска не соответствует утверждённому установщику движка.");
        control.checkpoint();
        control.report({L"Устанавливаем движок", L"Windows может запросить права для драйвера и системных компонентов.", 0, 0, 0, false, false});
        const auto log = stage / L"engine.log";
        const auto args = L"/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- /LANG=russian /RESTARTEXITCODE=3010 /NOICONS /NOCLOSEAPPLICATIONS /LOG=" + quoted(log);
        SHELLEXECUTEINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
        info.hwnd = owner; info.lpVerb = L"runas"; info.lpFile = executable.c_str();
        const auto system = known(FOLDERID_System);
        info.lpParameters = args.c_str(); info.lpDirectory = system.c_str(); info.nShow = SW_SHOWNORMAL;
        require(ShellExecuteExW(&info) && info.hProcess, L"Установка движка отменена или Windows отказала в повышении прав.");
        const Handle process(info.hProcess);
        require(WaitForSingleObject(process, INFINITE) == WAIT_OBJECT_0, L"Потеряна связь с установщиком движка.");
        DWORD code = 1;
        GetExitCodeProcess(process, &code);
        if (code == 3010) throw Error{L"Движок установлен. Перезагрузите Windows и снова откройте ApologySetup."};
        if (code) throw Error{L"Не удалось установить движок XANTARES. Код Windows " + std::to_wstring(code) + L"."};
    }
    if (same(target, stock)) return;
    if (plain(target, true)) require(RemoveDirectoryW(target.c_str()), L"Для установки движка нужна пустая папка.");
    control.report({L"Подготавливаем файлы движка", L"Проверяем штатные компоненты для выбранной папки."});
    copy_factory_client(target, stock, program / L"SHA256SUMS.txt", control);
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
    closed();
    control.report({L"Устанавливаем Apology", L"Сохраняем предыдущий выпуск и заменяем проверенные файлы.", 0, 0, 0, false, false});
    transaction(target, stage, release.version, false);
}

void uninstall(const fs::path& target, bool keep, Control& control)
{
    control.report({L"Удаляем Apology", L"Возвращаем прежние файлы и удаляем ярлыки.", 0, 0, 0, false, false});
    transaction(target, {}, {}, true);
    unregister_installation(target);
    remove_factory_client(target, keep, control);
    if (!keep) {
        const auto user = known(FOLDERID_LocalAppData) / L"Apology";
        for (const auto* folder : {L"backgrounds", L"Apology-Presets"}) remove_tree(user / folder);
        for (const auto* file : {L"profiles.ini", L"settings.ini", L"runtime.ini"}) {
            if (plain(user / file, false)) require(DeleteFileW((user / file).c_str()), L"Не удалось удалить пользовательские настройки.");
        }
    }
}

void register_installation(const fs::path& target, const std::string& version)
{
    const auto maint = state(target) / L"ApologySetup.exe";
    if (!plain(maint, false)) copy_checked(self(), maint);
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
    if (same(from_reg(L"InstallLocation"), target)) RegDeleteTreeW(HKEY_CURRENT_USER, app_key);
    if (!plain(target / L"ApologyLauncher.exe", false)) {
        one_link(known(FOLDERID_Programs) / L"Apology.lnk", target, true);
        one_link(known(FOLDERID_Desktop) / L"Apology.lnk", target, true);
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

void work(const fs::path& target, Mode mode, std::optional<Session> session, bool keep, Control& control, HWND owner)
{
    preflight(target, mode);
    control.checkpoint();
    if (mode == Mode::remove) { uninstall(target, keep, control); return; }
    auto license = license_client();
    const auto installed = installed_version(target);
    if (mode == Mode::repair && !installed.empty() && (!session || session->release.version != installed))
        session = authorize(license, std::nullopt, control, installed);
    if (!session) session = authorize(license, std::nullopt, control);
    if (!installed.empty()) require(version_numbers(session->release.version) >= version_numbers(installed), L"Сервер предлагает более ранний выпуск.");
    Scratch workdir(known(FOLDERID_LocalAppData) / L"Apology" / L"SetupCache");
    space(workdir.path, session->release.size + 32 * 1024 * 1024);
    const auto archive = workdir.path / L"download.part";
    Handle file(CreateFileW(archive.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr));
    require(file.valid(), L"Не удалось создать временный файл загрузки.");
    download(license, *session, file, control);
    control.checkpoint();
    control.report({L"Распаковываем выпуск", L"Создаём файлы в изолированной временной папке."});
    const auto stage = workdir.path / L"stage";
    extract(file, stage, control);
    if (delivery_test) return;
    verify_client(target, stage, session->release.version, true, control);
    confirm_license(license, control);
    provision_engine(target, stage, control, owner);
    install(target, stage, session->release, mode, control);
    register_installation(target, session->release.version);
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
    }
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
    transaction(root, v1, "102.0.0", false);
    require(installed_version(root) == "102.0.0", L"Fresh install failed");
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
    transaction(root, {}, {}, true);
    require(installed_version(root).empty() && !plain(root / L"ApologyLauncher.exe", false), L"Removal failed");
    require(small_file(root / L"presets.ini", 100) == "custom sensitivity" &&
        small_file(root / L"userdata.vdi", 100) == "Android data", L"User data changed");
}
#endif
}
