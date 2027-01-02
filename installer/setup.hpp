#pragma once
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#include "apology/licensing.hpp"
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace setup {
namespace fs = std::filesystem;
using Bytes = std::vector<unsigned char>;
using Count = std::uint64_t;
using apology::licensing::Client;

struct Error { std::wstring text; };
struct Cancelled {};
struct Paused {};
struct NoUpdate {};

struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE handle = INVALID_HANDLE_VALUE) : value(handle) {}
    ~Handle() { if (value != INVALID_HANDLE_VALUE && value != nullptr) CloseHandle(value); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : value(std::exchange(other.value, INVALID_HANDLE_VALUE)) {}
    operator HANDLE() const { return value; }
    bool valid() const { return value != INVALID_HANDLE_VALUE && value != nullptr; }
};

struct Status {
    std::wstring title, detail;
    Count received = 0, total = 0;
    double speed = 0;
    bool can_pause = false, can_cancel = true;
};

struct Control {
    std::function<void(Status)> report;
    std::atomic<bool> paused = false, cancelled = false;
    void checkpoint(bool interrupt = false);
    void wait(unsigned seconds, const std::wstring& reason);
    void wake();
private:
    std::mutex mutex;
    std::condition_variable changed;
};

enum class Mode { install, update, repair, remove };
struct Release { std::string version, digest; Count size; };
struct LocalPackage { fs::path manifest, archive; };
struct Session {
    Release release;
    Count block;
    std::int64_t expires;
    std::shared_ptr<const apology::licensing::DownloadAuthorization> authorization;
};

std::wstring wide(const std::string& text);
std::string utf8(const std::wstring& text);
fs::path known(REFKNOWNFOLDERID id);
fs::path self();
void require(bool condition, const wchar_t* message);
std::wstring win_path(const fs::path& path);
bool plain(const fs::path& path, bool directory);
void directories(const fs::path& path, bool create);
Handle open_read(const fs::path& path);
Count length(HANDLE file);
void seek(HANDLE file, Count offset);
void read(HANDLE file, void* data, DWORD size);
void write(HANDLE file, const void* data, DWORD size);
std::string hash(HANDLE file, bool hex, Control* control = nullptr);
void space(const fs::path& directory, Count bytes);
std::string installed_version(const fs::path& target);
fs::path registered_client();
std::vector<unsigned> version_numbers(const std::string& version);
const std::vector<std::string>& managed();

Client license_client();
void confirm_license(Client& license, Control& control);
void activate_local_package(Client& license, std::optional<std::string> key, Control& control);
Release package_manifest(const std::string& token);
Session authorize(Client& license, std::optional<std::string> key, Control& control,
                  const std::optional<std::string>& version = std::nullopt);
void download(Client& license, Session session, HANDLE part, Control& control);
void provision_engine(const fs::path& target, const fs::path& work, Control& control, HWND owner);
void extract_update(HANDLE archive, const fs::path& stage, Control& control, bool components = false);
void extract(HANDLE archive, const fs::path& stage, Control& control);
void extract_factory(HANDLE archive, const fs::path& stage, Control& control, const std::vector<std::string>& files);
int install_factory_engine(const fs::path& executable);
int install_pawnio(const fs::path& executable);
bool remove_factory_desktop_shortcut();
void install(const fs::path& target, const fs::path& stage, const Release& release, Mode mode, Control& control);
void uninstall(const fs::path& target, bool keep, Control& control);
void preflight(const fs::path& target, Mode mode);
void register_installation(const fs::path& target, const std::string& version);
void unregister_installation(const fs::path& target);
void launch(const fs::path& target);
std::string recover_update(const fs::path& target, bool repair = false);
bool boot_client(bool updates);
bool check_components(const fs::path& target, const std::string& version, Control& control);
void apply_repair(const fs::path& target, const Session& session, const std::string& version, Control& control);
std::string update_status(const fs::path& target);
std::string update_version(const Release& release, const std::string& base);
void commit_update(const fs::path& target, const fs::path& stage, const std::string& base, const std::string& next, Control& control);
void apply_update(const fs::path& target, const Session& session, const std::string& base, Control& control);
int diagnostics(const fs::path& target);
Handle verify_diagnostic_script(const fs::path& target, const fs::path& relative);
std::string diagnostic_request(const std::string& action, const std::string& request, const std::string& report);
void work(const fs::path& target, Mode mode, std::optional<Session> session, bool keep, Control& control, HWND owner,
          const std::optional<LocalPackage>& local = std::nullopt);
}
