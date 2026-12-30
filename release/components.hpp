#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

#include <json.hpp>
#include <sodium.h>

namespace apology::components {
inline constexpr char filename[] = "Apology.components";
inline constexpr wchar_t wide_filename[] = L"Apology.components";
inline constexpr char bootstrap[] = "ApologyBootstrap.exe";
inline constexpr std::uint64_t archive_limit = 1024ULL * 1024 * 1024;
inline constexpr std::size_t manifest_limit = 2 * 1024 * 1024;
inline constexpr std::size_t file_limit = 8000;
inline constexpr std::array<std::string_view, 7> fixed = {
    "generic/ApologyPlugin.dll", "generic/ApologyCapture.exe",
    "ApologyVulkan/ReShade64.dll", "ApologyVulkan/ReShade64.json",
    "ApologyLauncher.exe", "ApologyUpdater.exe", bootstrap,
};

using Json = nlohmann::json;
struct File {
    std::uint64_t bytes;
    std::string sha256;
    bool operator==(const File& other) const { return bytes == other.bytes && sha256 == other.sha256; }
};
using Inventory = std::map<std::string, File>;
struct Manifest { std::string version; Inventory files; };

inline std::string folded(std::string_view value)
{
    std::string result;
    for (const unsigned char c : value) result.push_back(static_cast<char>(std::tolower(c)));
    return result;
}

inline bool path_allowed(std::string_view path)
{
    if (std::find(fixed.begin(), fixed.end(), path) != fixed.end()) return true;
    if (path.size() > 180 || (path.rfind("ApologyDefaults/", 0) != 0 && path.rfind("ApologyModules/", 0) != 0))
        return false;
    for (size_t start = 0;;) {
        const auto end = path.find('/', start);
        const auto part = path.substr(start, end == path.npos ? path.npos : end - start);
        if (part.empty() || part.front() == ' ' || part.back() == ' ' || part.back() == '.' ||
            part.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_. ()+!@,[]&-") != part.npos)
            return false;
        const auto device = folded(part.substr(0, part.find('.')));
        if (device == "con" || device == "prn" || device == "aux" || device == "nul" ||
            (device.size() == 4 && (device.rfind("com", 0) == 0 || device.rfind("lpt", 0) == 0) &&
                device.back() >= '0' && device.back() <= '9')) return false;
        if (end == path.npos) break;
        start = end + 1;
    }
    return true;
}

inline Manifest parse(std::string_view envelope, const unsigned char* key)
{
    if (envelope.size() <= crypto_sign_BYTES || envelope.size() > manifest_limit) throw std::runtime_error("catalog size");
    const auto* bytes = reinterpret_cast<const unsigned char*>(envelope.data());
    if (crypto_sign_verify_detached(bytes, bytes + crypto_sign_BYTES, envelope.size() - crypto_sign_BYTES, key) != 0)
        throw std::runtime_error("catalog signature");
    const auto data = Json::parse(envelope.begin() + crypto_sign_BYTES, envelope.end());
    if (!data.is_object() || data.size() != 3 || data.at("schema") != "Apology.Windows.Components/1" ||
        !data.at("files").is_array() || data.at("files").size() > file_limit) throw std::runtime_error("catalog format");
    Manifest catalog{data.at("version").get<std::string>(), {}};
    std::set<std::string> names, parents;
    std::map<std::string, std::string> casing;
    for (const auto& item : data.at("files")) {
        const auto path = item.at("path").get<std::string>();
        const auto digest = item.at("sha256").get<std::string>();
        const auto size = item.at("bytes").get<std::uint64_t>();
        if (item.size() != 3 || !item.at("bytes").is_number_unsigned() || size > archive_limit ||
            digest.size() != 64 || digest.find_first_not_of("0123456789abcdef") != digest.npos ||
            !path_allowed(path) || !names.insert(folded(path)).second) throw std::runtime_error("invalid component");
        for (auto end = path.find('/'); end != path.npos; end = path.find('/', end + 1)) {
            const auto parent = path.substr(0, end), lower = folded(parent);
            const auto [existing, inserted] = casing.emplace(lower, parent);
            if (!inserted && existing->second != parent) throw std::runtime_error("case alias");
            parents.insert(lower);
        }
        catalog.files.emplace(path, File{size, digest});
    }
    for (const auto& parent : parents)
        if (names.count(parent)) throw std::runtime_error("file and directory overlap");
    for (const auto name : fixed)
        if (!catalog.files.count(std::string(name))) throw std::runtime_error("missing core component");
    if (!catalog.files.count("ApologyDefaults/inventory.json")) throw std::runtime_error("missing defaults inventory");
    return catalog;
}
}
