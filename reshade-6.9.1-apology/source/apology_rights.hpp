#pragma once

#include "../../licensing/include/apology/licensing.hpp"

#ifdef _WIN32
#include <filesystem>
#include <string_view>
#endif

namespace reshade::apology_rights {

#ifdef _WIN32
inline bool is_client_renderer(const std::filesystem::path &path) noexcept
{
    const auto &executable = path.native();
    constexpr std::wstring_view current = LR"(\Apology\Client\HD-Player.exe)";
    constexpr std::wstring_view legacy = LR"(\XANTARES\Client\HD-Player.exe)";
    const auto ends_with = [&executable](std::wstring_view suffix) {
        return executable.size() >= suffix.size() &&
            _wcsicmp(executable.c_str() + executable.size() - suffix.size(), suffix.data()) == 0;
    };
    return ends_with(current) || ends_with(legacy);
}
#endif

#if defined(APOLOGY_WINDOWS_LICENSING)
void start() noexcept;
bool allows(::apology::licensing::Feature feature) noexcept;
#else
// Standalone upstream ReShade builds have no Apology entitlements.
inline void start() noexcept {}
inline bool allows(::apology::licensing::Feature) noexcept { return false; }
#endif

} // namespace reshade::apology_rights
