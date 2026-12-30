#pragma once

#include <string_view>
#include <windows.h>

inline void seed_standoff_controls(std::string_view controls)
{
    HKEY key = nullptr;
    const auto access = KEY_QUERY_VALUE | KEY_SET_VALUE;
    if (!controls.empty() && RegCreateKeyExW(HKEY_CURRENT_USER,
            L"SOFTWARE\\XANTARES\\ControlProfiles\\com.axlebolt.standoff2",
            0, nullptr, 0, access, nullptr, &key, nullptr) == ERROR_SUCCESS) {
        if (RegQueryValueExW(key, L"JsonUtf8", nullptr, nullptr, nullptr, nullptr) == ERROR_FILE_NOT_FOUND)
            RegSetValueExW(key, L"JsonUtf8", 0, REG_BINARY, reinterpret_cast<const BYTE *>(controls.data()),
                          static_cast<DWORD>(controls.size()));
        RegCloseKey(key);
    }
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"SOFTWARE\\XANTARES\\PenResponse\\com.axlebolt.standoff2",
            0, nullptr, 0, access, nullptr, &key, nullptr) == ERROR_SUCCESS) {
        constexpr wchar_t value[] = L"1.000";
        for (const auto *name : {L"Sensitivity", L"RatioX", L"RatioY"})
            if (RegQueryValueExW(key, name, nullptr, nullptr, nullptr, nullptr) == ERROR_FILE_NOT_FOUND)
                RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(value), sizeof(value));
        RegCloseKey(key);
    }
}
