#include "setup.hpp"
#include "../release/network-compat.hpp"
#include <tlhelp32.h>
#include <msxml6.h>
#include <setupapi.h>
#include <wrl/client.h>

namespace setup {
namespace {
constexpr char approved_inventory[] = "61a4eecca89202d8824cca1b9821a2ec6375a356fec2b267417706dcb59a0569";
constexpr wchar_t owner_key[] = L"SOFTWARE\\Apology\\BundledEngine";
constexpr wchar_t product_key[] = L"SOFTWARE\\XANTARES";
constexpr wchar_t uninstall_key[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{BD58B6DD-ED4C-49B7-B45B-3DBA68AF7531}_is1";
constexpr wchar_t driver_name[] = L"MuMuNxSup";
constexpr wchar_t classes[] = L"SOFTWARE\\Classes\\";
constexpr wchar_t type_id[] = L"{48865075-C55F-4916-AAD1-31342BFC4465}";
constexpr wchar_t app_id[] = L"{CF10E74E-C374-49F7-BB1A-E9E75859F4FA}";
constexpr wchar_t server_id[] = L"{50859a2f-a5dd-4fcd-b107-ff2a37b33e4a}";
constexpr wchar_t proxy_id[] = L"{E321AAB8-AADC-495D-B4CC-17F85471263E}";
constexpr wchar_t registry_error[] = L"Не удалось обработать регистрацию компонентов Android.";

using Key = std::unique_ptr<std::remove_pointer_t<HKEY>, decltype(&RegCloseKey)>;
using Service = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>;

bool equal(const std::wstring& a, const std::wstring& b)
{
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

fs::path program() { return known(FOLDERID_ProgramFiles) / L"XANTARES"; }
fs::path data() { return known(FOLDERID_ProgramData) / L"XANTARES"; }

Key open_key(HKEY hive, const std::wstring& path, REGSAM access = KEY_READ)
{
    HKEY key = nullptr;
    const auto code = RegOpenKeyExW(hive, path.c_str(), 0, access | KEY_WOW64_64KEY, &key);
    require(code == ERROR_SUCCESS || code == ERROR_FILE_NOT_FOUND, registry_error);
    return Key(key, RegCloseKey);
}

std::wstring value(HKEY hive, const std::wstring& path, const wchar_t* name = nullptr)
{
    const auto key = open_key(hive, path);
    if (!key) return {};
    wchar_t buffer[1024]{};
    DWORD bytes = sizeof(buffer);
    const auto code = RegGetValueW(key.get(), nullptr, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, buffer, &bytes);
    require(code == ERROR_SUCCESS || code == ERROR_FILE_NOT_FOUND, registry_error);
    return code == ERROR_SUCCESS ? buffer : L"";
}

void erase(HKEY hive, const std::wstring& path)
{
    const auto split = path.find_last_of(L'\\');
    const auto parent = open_key(hive, path.substr(0, split), KEY_READ | KEY_WRITE | DELETE);
    if (!parent) return;
    const auto name = path.substr(split + 1);
    const auto code = RegDeleteTreeW(parent.get(), name.c_str());
    require(code == ERROR_SUCCESS || code == ERROR_FILE_NOT_FOUND, registry_error);
}

std::wstring com(const wchar_t* category, const wchar_t* id)
{
    return std::wstring(classes) + category + L"\\" + id;
}

std::wstring unquote(const std::wstring& path)
{
    if (path.size() >= 2 && path.front() == L'"' && path.back() == L'"')
        return path.substr(1, path.size() - 2);
    return path;
}

bool matches_path(std::wstring value, const fs::path& path)
{
    value = unquote(value);
    if (value.rfind(L"\\??\\", 0) == 0) value.erase(0, 4);
    while (value.size() > 3 && value.back() == L'\\') value.pop_back();
    return equal(value, path.native());
}

bool belongs_to(const fs::path& image, const fs::path& root)
{
    for (auto parent = image.parent_path(); !parent.empty() && parent != parent.root_path(); parent = parent.parent_path())
        if (equal(parent.native(), root.native())) return true;
    return false;
}

fs::path local_folder(const std::wstring& text)
{
    if (text.empty()) return {};
    auto path = fs::path(text).make_preferred();
    if (path.has_relative_path() && path.filename().empty()) path = path.parent_path();
    require(path.is_absolute() && path.root_name().native().size() == 2 && path.root_name().native().back() == L':' &&
        path != path.root_path() && path.native().size() < 240 && path.native().find(L':', 2) == std::wstring::npos &&
        path.native().find_first_of(L"\r\n\t\"<>|?*") == std::wstring::npos &&
        GetDriveTypeW(path.root_path().c_str()) == DRIVE_FIXED, L"Не удалось подтвердить локальный путь компонентов Android.");
    for (const auto& part : path.relative_path()) {
        const auto& name = part.native();
        require(!name.empty() && name.back() != L'.' && name.back() != L' ', L"Недопустимый путь компонентов Android.");
    }
    return path;
}

EnginePaths registered_paths()
{
    const auto install = value(HKEY_LOCAL_MACHINE, product_key, L"InstallDir");
    const auto storage = value(HKEY_LOCAL_MACHINE, product_key, L"UserDefinedDir");
    const auto volume_dir = value(HKEY_LOCAL_MACHINE, product_key, L"DataDir");
    const auto client_root = storage.empty() ? data() : local_folder(storage);
    return {install.empty() ? program() : local_folder(install), client_root,
        volume_dir.empty() ? client_root / L"Engine" : local_folder(volume_dir)};
}

bool same_paths(const EnginePaths& left, const EnginePaths& right)
{
    return equal(left.program.native(), right.program.native()) && equal(left.data.native(), right.data.native()) &&
        equal(left.volumes.native(), right.volumes.native());
}

bool recorded_paths()
{
    return !value(HKEY_LOCAL_MACHINE, owner_key, L"ProgramDir").empty() &&
        !value(HKEY_LOCAL_MACHINE, owner_key, L"DataRoot").empty() &&
        !value(HKEY_LOCAL_MACHINE, owner_key, L"VolumeDir").empty();
}

bool path_exists(const fs::path& path)
{
    const auto attrs = GetFileAttributesW(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) return true;
    const auto error = GetLastError();
    require(error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND, L"Не удалось проверить каталоги Android.");
    return false;
}

constexpr const char* bundled_inf_hashes[] = {
    "748ba0559cd06fa541e67674d5e070a7680b3e678acbe3a96cc3a4a2c5a79ea6",
    "0b979c75bdf7bbc4dec812fabf86d9580a5f5170b0b10f9f9f4b5000a74fa72d",
    "cb4f47455638d16a27c9ac027717389ed3825cb77ab8021ce1f134a8ab9020c9",
    "0fb01e1cbfc7aa38f417041e2aae7581a8aeab0209a4deadee38ac3aad51109b",
};

bool oem_inf(const std::wstring& name)
{
    if (name.size() < 8 || name.compare(0, 3, L"oem") != 0 ||
        name.compare(name.size() - 4, 4, L".inf") != 0) return false;
    return name.find_first_not_of(L"0123456789", 3) == name.size() - 4;
}

std::wstring inf_inventory()
{
    std::wstring list = L"|";
    for (const auto& entry : fs::directory_iterator(known(FOLDERID_Windows) / L"INF")) {
        const auto name = entry.path().filename().native();
        if (oem_inf(name)) list += name + L"|";
    }
    return list;
}

std::vector<std::pair<std::wstring, std::string>> matching_packages()
{
    std::vector<std::pair<std::wstring, std::string>> packages;
    for (const auto& entry : fs::directory_iterator(known(FOLDERID_Windows) / L"INF")) {
        const auto name = entry.path().filename().native();
        if (!oem_inf(name) || !plain(entry.path(), false)) continue;
        const auto file = open_read(entry.path());
        if (length(file) > 64 * 1024) continue;
        const auto digest = hash(file, true);
        for (const auto expected : bundled_inf_hashes)
            if (digest == expected) packages.emplace_back(name, digest);
    }
    return packages;
}

void record_text(HKEY key, const wchar_t* name, const std::wstring& text)
{
    require(RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(text.c_str()),
        static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS &&
        RegFlushKey(key) == ERROR_SUCCESS, registry_error);
}

void remove_packages()
{
    for (const auto& [name, digest] : matching_packages()) {
        if (value(HKEY_LOCAL_MACHINE, owner_key, name.c_str()) != wide(digest)) continue;
        require(SetupUninstallOEMInfW(name.c_str(), 0, nullptr),
            L"Пакет драйвера Android ещё используется. Закройте Apology и повторите удаление.");
    }
}

void erase_tree(const fs::path& path)
{
    // Hold each directory open without sharing deletion while addressing its children.
    Handle file(CreateFileW(path.c_str(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file.valid()) {
        const auto error = GetLastError();
        require(error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND, L"Компоненты Android заняты. Закройте Apology и повторите удаление.");
        return;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    require(GetFileInformationByHandle(file, &info), L"Не удалось проверить файл Android.");
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        for (const auto& item : fs::directory_iterator(path)) erase_tree(item.path());
    // A junction or symbolic link is deleted by handle, without traversing the target.
    FILE_DISPOSITION_INFO_EX remove{FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS |
        FILE_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE};
    require(SetFileInformationByHandle(file, FileDispositionInfoEx, &remove, sizeof(remove)),
        L"Не удалось удалить компонент Android. Закройте Apology и повторите удаление.");
}

bool owned_com(const fs::path& install, const std::wstring& key, const wchar_t* child, const wchar_t* binary)
{
    return matches_path(value(HKEY_LOCAL_MACHINE, key + child), install / L"XANTARESVM" / L"Hypervisor" / binary);
}

void remove_com(const fs::path& install)
{
    const auto type = com(L"TypeLib", type_id);
    const bool owns_type = owned_com(install, type, L"\\1.3\\0\\win64", L"VBoxProxyStub.dll");
    const auto cls = com(L"CLSID", server_id);
    const auto proxy = com(L"CLSID", proxy_id);
    const bool owns_server = owned_com(install, cls, L"\\LocalServer32", L"MuMuNxSVC.exe");
    if (owns_type && owned_com(install, proxy, L"\\InprocServer32", L"VBoxProxyStub.dll")) {
        const auto root = std::wstring(classes) + L"Interface";
        const auto interfaces = open_key(HKEY_LOCAL_MACHINE, root);
        std::vector<std::wstring> owned;
        for (DWORD index = 0; interfaces; ++index) {
            wchar_t id[256]{};
            DWORD size = ARRAYSIZE(id);
            const auto code = RegEnumKeyExW(interfaces.get(), index, id, &size, nullptr, nullptr, nullptr, nullptr);
            if (code == ERROR_NO_MORE_ITEMS) break;
            require(code == ERROR_SUCCESS, registry_error);
            const auto key = root + L"\\" + id;
            if (equal(value(HKEY_LOCAL_MACHINE, key + L"\\TypeLib"), type_id) &&
                equal(value(HKEY_LOCAL_MACHINE, key + L"\\ProxyStubClsid32"), proxy_id))
                owned.push_back(key);
        }
        for (const auto& key : owned) erase(HKEY_LOCAL_MACHINE, key);
    }
    if (owns_server) {
        const auto exe = com(L"AppID", L"MuMuNxSVC.exe");
        if (equal(value(HKEY_LOCAL_MACHINE, exe, L"AppID"), app_id)) erase(HKEY_LOCAL_MACHINE, exe);
        if (equal(value(HKEY_LOCAL_MACHINE, cls, L"AppID"), app_id)) erase(HKEY_LOCAL_MACHINE, com(L"AppID", app_id));
        for (const auto name : {L"VirtualBox.VirtualBox.1", L"VirtualBox.VirtualBox"}) {
            const auto key = std::wstring(classes) + name;
            if (equal(value(HKEY_LOCAL_MACHINE, key + L"\\CLSID"), server_id)) erase(HKEY_LOCAL_MACHINE, key);
        }
        erase(HKEY_LOCAL_MACHINE, cls);
    }
    struct Class { const wchar_t* id; const wchar_t* prog_id; };
    for (const auto& entry : {Class{L"{02d4088e-8828-4ec7-b8ee-e850b130d8f5}", L"VirtualBox.Session"},
                              Class{L"{8f5c4f6e-083c-472d-84b4-ab5186bde409}", L"VirtualBox.VirtualBoxClient"}}) {
        const auto key = com(L"CLSID", entry.id);
        if (!owned_com(install, key, L"\\InprocServer32", L"VBoxC.dll")) continue;
        const auto prog = std::wstring(classes) + entry.prog_id;
        for (const auto& alias : {prog, prog + L".1"})
            if (equal(value(HKEY_LOCAL_MACHINE, alias + L"\\CLSID"), entry.id)) erase(HKEY_LOCAL_MACHINE, alias);
        erase(HKEY_LOCAL_MACHINE, key);
    }
    if (owns_type) erase(HKEY_LOCAL_MACHINE, type);
    if (owned_com(install, proxy, L"\\InprocServer32", L"VBoxProxyStub.dll")) erase(HKEY_LOCAL_MACHINE, proxy);
}

void ensure_engine_closed(const EnginePaths& paths)
{
    const Handle processes(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    require(processes.valid(), L"Не удалось проверить процессы Android.");
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(processes, &entry); more; more = Process32NextW(processes, &entry)) {
        const Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID));
        wchar_t image[32768];
        DWORD length = ARRAYSIZE(image);
        if (!process.valid() || !QueryFullProcessImageNameW(process, 0, image, &length)) continue;
        const fs::path path(std::wstring(image, length));
        require(!belongs_to(path, paths.program / L"XANTARESVM") && !belongs_to(path, paths.program / L"XANTARESRuntime") &&
            !belongs_to(path, paths.data / L"Client"),
            L"Закройте Apology и Android, затем повторите удаление.");
    }
}

int remove_driver(const fs::path& install)
{
    const Service scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), CloseServiceHandle);
    require(!!scm, L"Не удалось открыть диспетчер служб Windows.");
    Service driver(OpenServiceW(scm.get(), driver_name,
        SERVICE_QUERY_CONFIG | SERVICE_CHANGE_CONFIG | SERVICE_QUERY_STATUS | SERVICE_STOP | DELETE), CloseServiceHandle);
    if (!driver) {
        const auto code = GetLastError();
        require(code == ERROR_SERVICE_DOES_NOT_EXIST || code == ERROR_SERVICE_MARKED_FOR_DELETE,
            L"Не удалось открыть службу Android.");
        return code == ERROR_SERVICE_MARKED_FOR_DELETE ? 3010 : 0;
    }
    DWORD bytes = 0;
    QueryServiceConfigW(driver.get(), nullptr, 0, &bytes);
    require(GetLastError() == ERROR_INSUFFICIENT_BUFFER && bytes > 0, L"Не удалось проверить службу Android.");
    std::vector<BYTE> buffer(bytes);
    const auto config = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buffer.data());
    require(QueryServiceConfigW(driver.get(), config, bytes, &bytes), L"Не удалось проверить службу Android.");
    if (config->dwServiceType != SERVICE_KERNEL_DRIVER ||
        !matches_path(config->lpBinaryPathName, install / L"XANTARESVM" / L"LoadedDrivers" / L"MuMuNxSup.sys"))
        return 0;
    SERVICE_STATUS status{};
    require(QueryServiceStatus(driver.get(), &status), L"Не удалось проверить состояние драйвера Android.");
    if (status.dwCurrentState != SERVICE_STOPPED) {
        if (status.dwCurrentState != SERVICE_STOP_PENDING) ControlService(driver.get(), SERVICE_CONTROL_STOP, &status);
        for (unsigned attempt = 0; attempt < 25 && status.dwCurrentState == SERVICE_STOP_PENDING; ++attempt) {
            Sleep(200);
            require(QueryServiceStatus(driver.get(), &status), L"Не удалось проверить остановку драйвера Android.");
        }
        if (status.dwCurrentState != SERVICE_STOPPED) {
            require(ChangeServiceConfigW(driver.get(), SERVICE_NO_CHANGE, SERVICE_DISABLED, SERVICE_NO_CHANGE,
                nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr), L"Не удалось остановить драйвер Android.");
            return 3010;
        }
    }
    require(DeleteService(driver.get()) || GetLastError() == ERROR_SERVICE_MARKED_FOR_DELETE,
        L"Не удалось снять регистрацию драйвера Android.");
    driver.reset();
    const Service remaining(OpenServiceW(scm.get(), driver_name, SERVICE_QUERY_STATUS), CloseServiceHandle);
    if (remaining) return 3010;
    const auto code = GetLastError();
    require(code == ERROR_SERVICE_DOES_NOT_EXIST || code == ERROR_SERVICE_MARKED_FOR_DELETE,
        L"Не удалось проверить снятие регистрации драйвера Android.");
    return code == ERROR_SERVICE_MARKED_FOR_DELETE ? 3010 : 0;
}

void pin_parent(const fs::path& folder, std::vector<Handle>& handles)
{
    if (folder == folder.root_path()) return;
    pin_parent(folder.parent_path(), handles);
    Handle handle(CreateFileW(folder.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    require(handle.valid() && GetFileInformationByHandle(handle, &info) &&
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT),
        L"Не удалось закрепить каталог компонентов Android.");
    handles.push_back(std::move(handle));
}

void remove_engine_files(const EnginePaths& paths, const std::wstring& uninstaller)
{
    // Custom roots can be shared directories. Delete only the engine's own entries there.
    for (const auto& root : {paths.volumes, paths.program, paths.data}) {
        if (!path_exists(root)) continue;
        if (equal(root.native(), program().native()) || equal(root.native(), data().native())) {
            std::vector<Handle> parents;
            pin_parent(root.parent_path(), parents);
            erase_tree(root);
            continue;
        }
        std::vector<Handle> pins;
        pin_parent(root, pins);
        if (equal(root.native(), paths.program.native())) {
            for (const auto name : {L"XANTARESVM", L"XANTARESRuntime", L"XANTARESSetupSupport.exe",
                L"SHA256SUMS.txt"})
                erase_tree(root / name);
            for (const auto suffix : {L".exe", L".dat", L".msg"}) erase_tree(root / (uninstaller + suffix));
            const auto notices = root / L"ThirdParty";
            if (plain(notices, true)) {
                auto child_pins = std::vector<Handle>{};
                pin_parent(notices, child_pins);
                erase_tree(notices / L"GameInput");
                child_pins.clear();
                RemoveDirectoryW(notices.c_str());
            }
        }
        if (equal(root.native(), paths.data.native()))
            for (const auto name : {L"Client", L"Logs"}) erase_tree(root / name);
        if (equal(root.native(), paths.volumes.native()))
            for (const auto name : {L"XANTARES15", L"UserData"}) erase_tree(root / name);
        pins.clear();
        if (equal(root.filename().native(), L"XANTARES") || equal(root.native(), (paths.data / L"Engine").native()))
            RemoveDirectoryW(root.c_str());
    }
}

std::wstring uninstaller_stem(const fs::path& install)
{
    const auto location = unquote(value(HKEY_LOCAL_MACHINE, uninstall_key, L"UninstallString"));
    if (location.empty()) return L"unins000";
    const fs::path executable(location);
    const auto name = executable.stem().native();
    require(equal(executable.parent_path().native(), install.native()) && equal(executable.extension().native(), L".exe") &&
        name.size() == 8 && equal(name.substr(0, 5), L"unins") && name.find_first_not_of(L"0123456789", 5) == std::wstring::npos,
        L"Не удалось подтвердить исходную запись удаления Android.");
    return name;
}

using Microsoft::WRL::ComPtr;

struct XmlString {
    explicit XmlString(const wchar_t* value = nullptr) : text(value ? SysAllocString(value) : nullptr) {}
    ~XmlString() { SysFreeString(text); }
    BSTR text;
};

void remove_vm_entries(const fs::path& file, const fs::path& install_root, const fs::path& data_root)
{
    if (!plain(file, false)) return;
    constexpr wchar_t error[] = L"Не удалось обновить список виртуальных машин Android.";
    ComPtr<IXMLDOMDocument2> document;
    require(SUCCEEDED(CoCreateInstance(__uuidof(DOMDocument60), nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(document.GetAddressOf()))), error);
    const XmlString prohibit_dtd(L"ProhibitDTD"), filename(file.c_str());
    VARIANT yes{}, source{};
    yes.vt = VT_BOOL; yes.boolVal = VARIANT_TRUE;
    source.vt = VT_BSTR; source.bstrVal = filename.text;
    VARIANT_BOOL loaded = VARIANT_FALSE;
    require(SUCCEEDED(document->put_async(VARIANT_FALSE)) &&
        SUCCEEDED(document->put_resolveExternals(VARIANT_FALSE)) &&
        SUCCEEDED(document->setProperty(prohibit_dtd.text, yes)) &&
        SUCCEEDED(document->load(source, &loaded)) && loaded == VARIANT_TRUE, error);
    const XmlString selector(L"//*[local-name()='MachineEntry' and @src] | //*[local-name()='HardDisk' and @location]");
    const XmlString path_attribute(L"@src | @location");
    ComPtr<IXMLDOMNodeList> entries;
    require(SUCCEEDED(document->selectNodes(selector.text, entries.GetAddressOf())) && entries, error);
    long count = 0;
    require(SUCCEEDED(entries->get_length(&count)), error);
    std::vector<ComPtr<IXMLDOMNode>> owned;
    for (long i = 0; i < count; ++i) {
        ComPtr<IXMLDOMNode> attribute, entry;
        XmlString text;
        require(SUCCEEDED(entries->get_item(i, entry.GetAddressOf())) && entry &&
            SUCCEEDED(entry->selectSingleNode(path_attribute.text, attribute.GetAddressOf())) && attribute &&
            SUCCEEDED(attribute->get_text(&text.text)) && text.text, error);
        auto path = fs::path(text.text);
        path.make_preferred();
        if (!path.is_absolute()) continue;
        path = path.lexically_normal();
        if (!belongs_to(path, install_root) && !belongs_to(path, data_root)) continue;
        owned.push_back(std::move(entry));
    }
    if (owned.empty()) return;
    for (auto it = owned.rbegin(); it != owned.rend(); ++it) {
        ComPtr<IXMLDOMNode> parent, previous;
        require(SUCCEEDED((*it)->get_parentNode(parent.GetAddressOf())) && parent &&
            SUCCEEDED(parent->removeChild(it->Get(), previous.GetAddressOf())), error);
    }
    const auto temporary = file.native() + L".apology-cleanup";
    if (plain(temporary, false)) require(DeleteFileW(temporary.c_str()), error);
    const XmlString destination(temporary.c_str());
    source.bstrVal = destination.text;
    require(SUCCEEDED(document->save(source)) &&
        MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH), error);
}

} // namespace

fs::path engine_owner() { return value(HKEY_LOCAL_MACHINE, owner_key, L"Client"); }

EnginePaths engine_paths()
{
    const auto registered = registered_paths();
    if (!recorded_paths()) return registered;
    const EnginePaths saved{local_folder(value(HKEY_LOCAL_MACHINE, owner_key, L"ProgramDir")),
        local_folder(value(HKEY_LOCAL_MACHINE, owner_key, L"DataRoot")),
        local_folder(value(HKEY_LOCAL_MACHINE, owner_key, L"VolumeDir"))};
    if (!same_paths(saved, registered) && discover_bundled_engine(registered)) return registered;
    return saved;
}

bool discover_bundled_engine(const EnginePaths& paths)
{
    const auto install = value(HKEY_LOCAL_MACHINE, product_key, L"InstallDir");
    const auto data_root = value(HKEY_LOCAL_MACHINE, product_key, L"UserDefinedDir");
    const auto entry = value(HKEY_LOCAL_MACHINE, uninstall_key, L"InstallLocation");
    const auto storage = value(HKEY_LOCAL_MACHINE, product_key, L"DataDir");
    if ((!install.empty() && !matches_path(install, paths.program)) ||
        (!entry.empty() && !matches_path(entry, paths.program)) ||
        (!data_root.empty() && !matches_path(data_root, paths.data)) ||
        (!storage.empty() && !matches_path(storage, paths.volumes))) return false;
    const auto inventory = paths.program / L"SHA256SUMS.txt";
    const auto client = paths.data / L"Client" / L"Bluestacks.exe";
    directories(inventory.parent_path(), false);
    directories(client.parent_path(), false);
    const bool has_inventory = plain(inventory, false), has_client = plain(client, false);
    if (has_inventory && hash(open_read(inventory), true) != approved_inventory) return false;
    if (has_client) {
        const auto digest = hash(open_read(client), true);
        if (digest != legacy_engine_hash("Bluestacks.exe") && digest != factory_engine_hash("Bluestacks.exe")) return false;
    }
    const auto driver = paths.program / L"XANTARESVM" / L"LoadedDrivers" / L"MuMuNxSup.sys";
    directories(driver.parent_path(), false);
    const bool has_driver = plain(driver, false);
    const auto service = value(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\MuMuNxSup", L"ImagePath");
    const bool owned_driver = matches_path(service, driver) && (!has_driver || hash(open_read(driver), true) ==
        "9743517b7a634eb7de3deb97dba207ee141152bda997c57ba3fbe8838209d0eb");
    const bool registered = !entry.empty() || (!install.empty() && !data_root.empty());
    // Clean an incomplete installation when a remaining file identifies the exact bundled build
    // and the machine registration corroborates its location.
    return (has_inventory && has_client) || (registered && (has_inventory || has_client || owned_driver)) ||
        (owned_driver && same_paths(paths, {program(), data(), data() / L"Engine"}));

}

void claim_engine(const fs::path& target)
{
    const auto previous = engine_owner();
    if (!previous.empty()) {
        require(equal(previous.native(), target.native()), L"Системные компоненты уже закреплены за другой установкой Apology.");
        return;
    }
    const auto empty_or_missing = [](const fs::path& root) {
        return !plain(root, true) || fs::is_empty(root);
    };
    require(empty_or_missing(program()) && empty_or_missing(data()) && !open_key(HKEY_LOCAL_MACHINE, product_key) &&
        !open_key(HKEY_LOCAL_MACHINE, uninstall_key) && !open_key(HKEY_LOCAL_MACHINE, com(L"CLSID", server_id)) &&
        !open_key(HKEY_LOCAL_MACHINE, com(L"CLSID", proxy_id)) && !open_key(HKEY_LOCAL_MACHINE, com(L"TypeLib", type_id)) &&
        !open_key(HKEY_LOCAL_MACHINE, std::wstring(L"SYSTEM\\CurrentControlSet\\Services\\") + driver_name),
        L"Обнаружены системные компоненты другой установки Android.");
    HKEY raw = nullptr;
    require(RegCreateKeyExW(HKEY_LOCAL_MACHINE, owner_key, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY,
        nullptr, &raw, nullptr) == ERROR_SUCCESS, registry_error);
    const Key key(raw, RegCloseKey);
    record_text(key.get(), L"Client", target.native());
}

std::wstring engine_package_baseline() { return inf_inventory(); }

void record_engine_packages(const std::wstring& baseline)
{
    const auto key = open_key(HKEY_LOCAL_MACHINE, owner_key, KEY_SET_VALUE);
    require(!!key, registry_error);
    const auto registered = registered_paths();
    if (discover_bundled_engine(registered)) {
        record_text(key.get(), L"ProgramDir", registered.program.native());
        record_text(key.get(), L"DataRoot", registered.data.native());
        record_text(key.get(), L"VolumeDir", registered.volumes.native());
    }
    for (const auto& [name, digest] : matching_packages())
        if (baseline.find(L"|" + name + L"|") == std::wstring::npos)
            record_text(key.get(), name.c_str(), wide(digest));
}


int remove_engine(const fs::path& target, bool discover)
{
    if (target.empty()) return 1;
    const auto owner = engine_owner();
    if (!equal(owner.native(), target.native()) && (!owner.empty() || !discover)) return 1;
    if (owner.empty()) local_folder(target.native());
    const auto registered = registered_paths();
    const auto paths = engine_paths();
    const bool verified = discover_bundled_engine(registered);
    EnginePaths cleanup = paths;
    if (owner.empty() || (!recorded_paths() && !same_paths(registered, {program(), data(), data() / L"Engine"}))) {
        if (!verified) return 1;
        cleanup = registered;
    }
    if (recorded_paths() && !same_paths(paths, registered) &&
        (!value(HKEY_LOCAL_MACHINE, product_key, L"InstallDir").empty() || !value(HKEY_LOCAL_MACHINE, product_key, L"UserDefinedDir").empty()))
        return 1;

    auto uninstaller = value(HKEY_LOCAL_MACHINE, owner_key, L"UninstallerStem");
    if (uninstaller.empty()) uninstaller = uninstaller_stem(cleanup.program);
    require(uninstaller.size() == 8 && equal(uninstaller.substr(0, 5), L"unins") &&
        uninstaller.find_first_not_of(L"0123456789", 5) == std::wstring::npos, registry_error);
    HKEY raw = nullptr;
    require(RegCreateKeyExW(HKEY_LOCAL_MACHINE, owner_key, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY,
        nullptr, &raw, nullptr) == ERROR_SUCCESS, registry_error);
    {
        const Key key(raw, RegCloseKey);
        record_text(key.get(), L"ProgramDir", cleanup.program.native());
        record_text(key.get(), L"DataRoot", cleanup.data.native());
        record_text(key.get(), L"VolumeDir", cleanup.volumes.native());
        record_text(key.get(), L"UninstallerStem", uninstaller);
        record_text(key.get(), L"Client", target.native());
    }
    ensure_engine_closed(cleanup);
    if (const auto code = remove_driver(cleanup.program)) return code;
    remove_packages();
    remove_com(cleanup.program);
    require(remove_factory_shortcuts(cleanup.data / L"Client" / L"Bluestacks.exe"), L"Не удалось удалить ярлыки компонентов Android.");
    remove_engine_files(cleanup, uninstaller);
    erase(HKEY_LOCAL_MACHINE, uninstall_key);
    erase(HKEY_LOCAL_MACHINE, product_key);
    erase(HKEY_LOCAL_MACHINE, owner_key);
    return 0;
}

void remove_engine_user_data(const EnginePaths& paths)
{
    const auto profile = known(FOLDERID_Profile) / L".MUMUNX";
    directories(profile, false);
    for (const auto name : {L"VirtualBox.xml", L"VirtualBox.xml-prev"})
        remove_vm_entries(profile / name, paths.program / L"XANTARESVM", paths.volumes / L"XANTARES15");
    erase_tree(known(FOLDERID_LocalAppData) / L"XANTARES");
    erase(HKEY_CURRENT_USER, product_key);
}

#ifdef APOLOGY_SETUP_TESTS
void test_engine_cleanup(const fs::path& scratch)
{
    const auto fixture = scratch / L"engine-files";
    const auto adjacent = scratch / L"other-engine";
    directories(fixture, true);
    directories(adjacent, true);
    const auto retained = adjacent / L"shared.bin";
    const auto alias = fixture / L"shared.bin";
    {
        const Handle create(CreateFileW(retained.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        require(create.valid(), L"Engine file fixture failed");
    }
    require(CreateHardLinkW(alias.c_str(), retained.c_str(), nullptr), L"Engine hard link fixture failed");
    erase_tree(fixture);
    erase_tree(fixture);
    require(!plain(fixture, true) && plain(retained, false), L"Engine cleanup removed a file outside its tree");

    const auto config = scratch / L"VirtualBox.xml";
    const auto owned_path = (fixture / L"owned.nemu").generic_wstring();
    const auto other_path = (adjacent / L"foreign.nemu").generic_wstring();
    const XmlString contents((L"<VirtualBox xmlns='urn:test'><MachineRegistry><MachineEntry src='" + owned_path +
        L"'/><MachineEntry src='" + other_path + L"'/></MachineRegistry></VirtualBox>").c_str());
    ComPtr<IXMLDOMDocument2> document;
    require(SUCCEEDED(CoCreateInstance(__uuidof(DOMDocument60), nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(document.GetAddressOf()))), L"Engine XML fixture failed");
    VARIANT_BOOL loaded = VARIANT_FALSE;
    require(SUCCEEDED(document->loadXML(contents.text, &loaded)) && loaded == VARIANT_TRUE, L"Engine XML fixture failed");
    const XmlString filename(config.c_str());
    VARIANT file{};
    file.vt = VT_BSTR; file.bstrVal = filename.text;
    require(SUCCEEDED(document->save(file)), L"Engine XML fixture failed");
    remove_vm_entries(config, fixture, fixture);
    remove_vm_entries(config, fixture, fixture);
    XmlString result;
    require(SUCCEEDED(document->put_async(VARIANT_FALSE)) &&
        SUCCEEDED(document->load(file, &loaded)) && loaded == VARIANT_TRUE &&
        SUCCEEDED(document->get_xml(&result.text)) && result.text, L"Engine XML result could not be read");
    const std::wstring xml(result.text);
    require(xml.find(L"owned.nemu") == std::wstring::npos && xml.find(L"foreign.nemu") != std::wstring::npos,
        L"Engine cleanup changed the wrong virtual machine entries");
    const EnginePaths relocated{scratch / L"Custom program root", scratch / L"Custom data root", scratch / L"Custom disk root"};
    directories(relocated.program / L"XANTARESRuntime", true);
    directories(relocated.volumes / L"XANTARES15", true);
    directories(relocated.data / L"Other emulator", true);
    const auto original = relocated.program / L"unins019.dat";
    const auto unrelated = relocated.program / L"unins000.dat";
    for (const auto& path : {original, unrelated}) {
        const Handle fixture_file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        require(fixture_file.valid(), L"Custom installation fixture failed");
    }
    remove_engine_files(relocated, L"unins019");
    remove_engine_files(relocated, L"unins019");
    require(!plain(relocated.program / L"XANTARESRuntime", true) && !plain(relocated.volumes / L"XANTARES15", true) &&
        !plain(original, false) && plain(unrelated, false) && plain(relocated.data / L"Other emulator", true),
        L"Cleanup of nonstandard locations changed unrelated files");
    require(local_folder(relocated.program.native() + L"\\") == relocated.program, L"Custom path was not normalized");
    bool rejected = false;
    try { local_folder(relocated.program.root_path().native()); }
    catch (const Error&) { rejected = true; }
    require(rejected, L"Drive root accepted as an engine path");
    require(remove_engine(scratch) == 1, L"Engine cleanup without discovery accepted a client without an installation receipt");
}
#endif

} // namespace setup
