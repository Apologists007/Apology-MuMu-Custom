#include "apology_rights.hpp"
#include <apology/rights.hpp>
#include <apology/staging.hpp>
#include <filesystem>
#include <process.h>
#include <string_view>

extern std::filesystem::path g_target_executable_path;

namespace reshade::apology_rights {
namespace {
::apology::licensing::Rights rights;
std::atomic<bool> started{false};

unsigned __stdcall check_local_rights(void *module)
{
    using namespace ::apology::licensing;
    try {
        const Client client(staging_config(false));
        for (;;) {
            rights.publish(client.check_features());
            Sleep(10000);
        }
    } catch (...) {
        rights.publish(Result(Status::storage_error));
    }
    FreeLibraryAndExitThread(static_cast<HMODULE>(module), 0);
}
}

void start() noexcept
{
    // ReShade is a shared layer. Only the XANTARES renderer needs a license worker.
    const auto &path = g_target_executable_path.native();
    constexpr std::wstring_view renderer = LR"(\XANTARES\Client\HD-Player.exe)";
    if (path.size() < renderer.size() ||
        _wcsicmp(path.c_str() + path.size() - renderer.size(), renderer.data()) != 0 ||
        started.exchange(true))
        return;

    // Keep the module resident for this renderer process while the worker is alive.
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
            reinterpret_cast<LPCWSTR>(&check_local_rights), &module)) {
        started.store(false);
        return;
    }
    const auto thread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, check_local_rights, module, 0, nullptr));
    if (thread) {
        CloseHandle(thread);
    } else {
        FreeLibrary(module);
        started.store(false);
    }
}

bool allows(::apology::licensing::Feature feature) noexcept
{
    return rights.allows(feature);
}

} // namespace reshade::apology_rights
