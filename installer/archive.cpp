#include "setup.hpp"
#include "setup_config.hpp"
#include "../release/components.hpp"
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_STDIO
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "basisu_miniz.h"
#include <map>

namespace setup {
namespace {
using namespace buminiz;
constexpr Count max_expanded = 6ULL * 1024 * 1024 * 1024;
constexpr wchar_t malformed[] = L"ZIP повреждён или содержит неподдерживаемые записи.";

struct Entry {
    std::string name;
    Count header, data, compressed, size;
    unsigned method, flags, crc;
};

unsigned le(const Bytes& bytes, size_t offset, size_t count = 2)
{
    unsigned value = 0;
    for (size_t i = 0; i < count; ++i) value |= unsigned(bytes.at(offset + i)) << (8 * i);
    return value;
}

Bytes at(HANDLE file, Count offset, DWORD count)
{
    const auto size = length(file);
    require(offset <= size && count <= size - offset, malformed);
    Bytes bytes(count);
    seek(file, offset);
    if (count) read(file, bytes.data(), count);
    return bytes;
}

std::string name_at(HANDLE file, Count offset, unsigned count)
{
    require(count && count <= 180, malformed);
    const auto name = at(file, offset, count);
    return {name.begin(), name.end()};
}

std::map<Count, Entry> table(HANDLE archive, std::vector<std::string> required,
                             std::vector<std::string> allowed, bool component_paths = false)
{
    const auto size = length(archive);
    require(size >= 22, malformed);
    const auto tail = at(archive, size - 22, 22);
    const auto count = le(tail, 10);
    require(le(tail, 0, 4) == 0x06054b50 && !le(tail, 4, 4) && count == le(tail, 8) &&
        count >= 1 && count <= (component_paths ? apology::components::file_limit + 2 : allowed.size()) &&
        !le(tail, 20), malformed);
    const Count central = le(tail, 16, 4);
    require(central + le(tail, 12, 4) == size - 22, malformed);
    Count pos = central, expanded = 0;
    std::map<Count, Entry> entries;
    std::set<std::string> seen;
    for (unsigned i = 0; i < count; ++i) {
        const auto record = at(archive, pos, 46);
        require(le(record, 0, 4) == 0x02014b50 && !le(record, 34), malformed);
        const auto name_size = le(record, 28);
        const auto name = name_at(archive, pos + 46, name_size);
        const auto found = std::find(allowed.begin(), allowed.end(), name);
        require((found != allowed.end() || (component_paths && apology::components::path_allowed(name))) &&
            seen.insert(apology::components::folded(name)).second,
            L"Архив содержит неожиданный, повторяющийся или небезопасный путь.");
        if (found != allowed.end()) allowed.erase(found);
        required.erase(std::remove(required.begin(), required.end(), name), required.end());
        const auto attrs = le(record, 38, 4);
        const auto type = (attrs >> 16) & 0170000;
        require((!type || type == 0100000) && !(attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)), malformed);
        Entry info{name, le(record, 42, 4), 0, le(record, 20, 4), le(record, 24, 4), le(record, 10),
            le(record, 8), le(record, 16, 4)};
        require((info.compressed || !info.size) && info.header < central && info.size <= max_expanded &&
            (info.method == 0 || info.method == 8) && !(info.flags & ~0x080e) &&
            (info.method != 0 || info.compressed == info.size), malformed);
        expanded += info.size;
        require(expanded <= max_expanded, L"Распакованный дистрибутив превышает допустимый размер.");
        const auto local = at(archive, info.header, 30);
        require(le(local, 0, 4) == 0x04034b50 && le(local, 6) == info.flags && le(local, 8) == info.method &&
            le(local, 26) == name_size && name_at(archive, info.header + 30, name_size) == name, malformed);
        if (!(info.flags & 8)) require(le(local, 14, 4) == info.crc && le(local, 18, 4) == info.compressed &&
            le(local, 22, 4) == info.size, malformed);
        info.data = info.header + 30 + name_size + le(local, 28);
        require(info.data + info.compressed <= central && entries.emplace(info.header, info).second, malformed);
        pos += 46 + name_size + le(record, 30) + le(record, 32);
    }
    require(required.empty() && pos == size - 22, malformed);
    Count next = 0;
    for (const auto& [offset, item] : entries) {
        require(offset == next, malformed);
        next = item.data + item.compressed;
        if (item.flags & 8) {
            if (le(at(archive, next, 4), 0, 4) == 0x08074b50) next += 4;
            const auto descriptor = at(archive, next, 12);
            require(le(descriptor, 0, 4) == item.crc && le(descriptor, 4, 4) == item.compressed &&
                le(descriptor, 8, 4) == item.size, malformed);
            next += 12;
        }
    }
    require(next == central, malformed);
    return entries;
}

class Inflater {
public:
    explicit Inflater(bool compressed) : active(compressed) {
        if (active) require(mz_inflateInit2(&stream, -MZ_DEFAULT_WINDOW_BITS) == MZ_OK, malformed);
    }
    ~Inflater() { if (active) mz_inflateEnd(&stream); }
    mz_stream stream{};
    bool active;
};

void expand(HANDLE archive, const Entry& item, HANDLE target, Control& control)
{
    Inflater inflater(item.method == 8);
    auto& stream = inflater.stream;
    Bytes input(65536), output(65536);
    Count unread = item.compressed, produced = 0;
    auto crc = mz_crc32(0, nullptr, 0);
    seek(archive, item.data);
    auto emit = [&](const unsigned char* bytes, DWORD count) {
        produced += count;
        require(produced <= item.size, malformed);
        crc = mz_crc32(crc, bytes, count);
        write(target, bytes, count);
    };
    if (!inflater.active) {
        while (unread) {
            control.checkpoint();
            const auto count = static_cast<DWORD>((std::min)(unread, Count(input.size())));
            read(archive, input.data(), count);
            emit(input.data(), count);
            unread -= count;
        }
    } else {
        int result;
        do {
            control.checkpoint();
            if (!stream.avail_in && unread) {
                stream.avail_in = static_cast<unsigned>((std::min)(unread, Count(input.size())));
                stream.next_in = input.data();
                read(archive, input.data(), stream.avail_in);
                unread -= stream.avail_in;
            }
            stream.avail_out = static_cast<unsigned>(output.size());
            stream.next_out = output.data();
            result = mz_inflate(&stream, MZ_NO_FLUSH);
            require(result == MZ_OK || result == MZ_STREAM_END, malformed);
            emit(output.data(), static_cast<DWORD>(output.size() - stream.avail_out));
        } while (result != MZ_STREAM_END);
        require(!unread && !stream.avail_in, malformed);
    }
    require(produced == item.size && crc == item.crc && FlushFileBuffers(target), malformed);
}
void extract_entries(HANDLE archive, const fs::path& stage, Control& control,
                     const std::map<Count, Entry>& entries)
{
    Count required = 0;
    for (const auto& pair : entries) required += pair.second.size;
    space(stage, required + 64 * 1024 * 1024);
    for (const auto& pair : entries) {
        const auto& item = pair.second;
        const auto path = stage / wide(item.name);
        directories(path.parent_path(), true);
        Handle file(CreateFileW(win_path(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!file.valid()) {
            const auto error = GetLastError();
            throw Error{L"Не удалось создать файл распаковки. Код Windows " + std::to_wstring(error) +
                L".\n" + path.wstring()};
        }
        expand(archive, item, file, control);
    }
}
}

void extract(HANDLE archive, const fs::path& stage, Control& control)
{
    auto required = delivery_test ? std::vector<std::string>{"README.txt", "payload.bin"} : managed();
    auto allowed = required;
    if (!delivery_test) {
        required.pop_back(); // Updater is optional in older full packages.
        allowed.insert(allowed.end(), {"EngineSetup.exe", "FactoryClient.zip", "FactorySHA256SUMS.txt",
            "ApologyDefaults.zip", "ApologyDefaults.inventory.json", "ApologyBootstrap.exe",
            "Apology.components", "ApologyModules.zip"});
    }
    extract_entries(archive, stage, control, table(archive, required, allowed));
}

void extract_update(HANDLE archive, const fs::path& stage, Control& control, bool components)
{
    if (components) {
        const std::vector<std::string> metadata = {"Apology.release", apology::components::filename};
        const auto entries = table(archive, metadata, metadata, true);
        for (const auto& entry : entries)
            require(entry.second.size <= apology::components::archive_limit, L"Компонент OTA слишком велик.");
        extract_entries(archive, stage, control, entries);
        return;
    }
    const auto& files = managed();
    std::vector<std::string> allowed(files.begin(), files.begin() + 4);
    allowed.push_back("Apology.release");
    extract_entries(archive, stage, control, table(archive, {"Apology.release"}, allowed));
}

void extract_factory(HANDLE archive, const fs::path& stage, Control& control, const std::vector<std::string>& files)
{
    extract_entries(archive, stage, control, table(archive, files, files));
}
}
