#pragma once
#include <string_view>

inline constexpr std::string_view legacy_engine_hash(std::string_view path)
{
    // The 101.1-local installation used the same rebranded executable for both entry points.
    return path == "Bluestacks.exe" || path == "HD-Player.exe" ?
        "85e020594419168ce9e9e453c834b7301e4c8b8df9e9eaaa2a713ccf64dd3b80" : "";
}

inline constexpr std::string_view factory_engine_hash(std::string_view path)
{
    // Both Bluestacks.exe entries in the pinned Inno payload contain this binary.
    // It also supplies the HD-Player.exe alias when the factory copy omits it.
    return path == "Bluestacks.exe" || path == "HD-Player.exe" ?
        "af4035e9d0c6f398a868dde6d3a24e768a1395991943204b59aad7dfe54842c1" : "";
}
