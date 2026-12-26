/*
 * SPDX-License-Identifier: BSD-3-Clause
 */
#pragma once

#include "ini_file.hpp"
#include <algorithm>
#include <fstream>
#include <set>
#include <sstream>

namespace reshade::apology
{
	namespace fs = std::filesystem;

	inline std::string lower(std::string value)
	{
		for (char &c : value)
			if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
		return value;
	}

	inline bool contains(std::string text, std::string filter)
	{
		return lower(std::move(text)).find(lower(std::move(filter))) != std::string::npos;
	}

	inline void qt_color(std::string_view value, float (&rgb)[3])
	{
		if (!value.empty() && value.front() == '"') value.remove_prefix(1);
		if (value.substr(0, 9) != "@Variant(") return;
		value.remove_prefix(9);
		std::vector<unsigned char> bytes;
		const auto digit = [](char c) {
			if (c >= '0' && c <= '9') return c - '0';
			if (c >= 'a' && c <= 'f') return c - 'a' + 10;
			if (c >= 'A' && c <= 'F') return c - 'A' + 10;
			return -1;
		};
		for (size_t i = 0; i < value.size() && bytes.size() < 15; ++i)
		{
			unsigned char c = value[i];
			if (c == '\\' && i + 1 < value.size())
			{
				c = value[++i];
				if (c == '0') c = 0;
				else if (c == 'x')
				{
					c = 0;
					int count = 0;
					while (count < 2 && i + 1 < value.size() && digit(value[i + 1]) >= 0)
					{
						c = static_cast<unsigned char>(c * 16 + digit(value[++i]));
						++count;
					}
				}
				else if (c == 'n') c = '\n';
				else if (c == 'r') c = '\r';
				else if (c == 't') c = '\t';
			}
			bytes.push_back(c);
		}
		if (bytes.size() == 15 && bytes[0] == 0 && bytes[1] == 0 &&
			bytes[2] == 0 && bytes[3] == 67 && bytes[4] == 1)
			for (int i = 0; i < 3; ++i)
				rgb[i] = (bytes[7 + i * 2] * 256 + bytes[8 + i * 2]) / 65535.f;
	}

	inline bool extension(const fs::path &path, const char *value)
	{
		return lower(path.extension().u8string()) == value;
	}

	inline fs::path gallery_path() { return g_reshade_base_path / L"Apology-Presets"; }
	inline fs::path thumbnail(fs::path preset) { return preset += L".apology.png"; }

	inline bool is_preset(const fs::path &path)
	{
		std::error_code ec;
		return extension(path, ".ini") && fs::is_regular_file(path, ec) && ini_file(path).has({}, "Techniques");
	}

	inline bool valid_name(std::string_view name)
	{
		if (name.empty() || name.size() > 120 || trim(name) != name || name.back() == '.')
			return false;
		for (const unsigned char c : name)
			if (c < 32 || c == 127 || std::string_view("<>:\"/\\|?*,").find(c) != std::string_view::npos)
				return false;
		const std::string stem = lower(std::string(name.substr(0, name.find('.'))));
		return stem != "con" && stem != "prn" && stem != "aux" && stem != "nul" &&
			!((stem.rfind("com", 0) == 0 || stem.rfind("lpt", 0) == 0) && stem.size() == 4);
	}

	inline void add_path(std::vector<fs::path> &paths, const fs::path &path)
	{
		if (path.empty())
			return;
		std::error_code ec;
		const fs::path absolute = fs::weakly_canonical(g_reshade_base_path / path, ec);
		if (ec)
			return;
		if (std::find(paths.begin(), paths.end(), absolute) == paths.end())
			paths.push_back(absolute);
	}

	template <typename Iterator, typename Fn>
	bool walk(const fs::path &root, Fn &&collect)
	{
		std::error_code ec;
		Iterator it(root, ec), end;
		for (; !ec && it != end; it.increment(ec))
			collect(*it);
		return !ec;
	}

	inline bool read_file(const fs::path &path, std::string &text)
	{
		std::error_code ec;
		const auto size = fs::file_size(path, ec);
		if (ec || size > 16 * 1024 * 1024)
			return false;
		std::ifstream file(path, std::ios::binary);
		text.resize(static_cast<size_t>(size));
		return !!file.read(text.data(), text.size());
	}

	inline bool has_word(std::string_view source, std::string_view word)
	{
		const auto identifier = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
			(c >= '0' && c <= '9') || c == '_'; };
		for (size_t offset = source.find(word); offset != source.npos; offset = source.find(word, offset + word.size()))
			if ((offset == 0 || !identifier(source[offset - 1])) &&
				(offset + word.size() == source.size() || !identifier(source[offset + word.size()])))
				return true;
		return false;
	}

	inline bool shader_used_by_preset(const ini_file &preset, const std::string &name, std::string_view source)
	{
		if (preset.has_section(name))
			return true;
		for (const char *key : { "Techniques", "TechniqueSorting" })
		{
			std::vector<std::string> entries;
			preset.get({}, key, entries);
			for (const std::string &entry : entries)
			{
				const auto separator = entry.find('@');
				if (separator != entry.npos ? lower(entry.substr(separator + 1)) == lower(name)
				    : (!entry.empty() && has_word(source, entry)))
					return true;
			}
		}
		return false;
	}

	inline bool may_include(std::string_view source, const std::string &filename)
	{
		// Also examine disabled branches. A computed include cannot be resolved for every preset.
		for (size_t offset = 0; offset < source.size();)
		{
			const size_t next = source.find('\n', offset);
			auto line = trim(source.substr(offset, next == source.npos ? next : next - offset), " \t\r");
			offset = next == source.npos ? source.size() : next + 1;
			if (line.empty() || line.front() != '#')
				continue;
			line = trim(line.substr(1));
			if (line.substr(0, 7) != "include")
				continue;
			line = trim(line.substr(7));
			if (line.empty() || (line.front() != '"' && line.front() != '<'))
				return true;
			const auto end = line.find(line.front() == '<' ? '>' : '"', 1);
			if (end == line.npos || lower(fs::u8path(line.substr(1, end - 1)).filename().u8string()) == lower(filename))
				return true;
		}
		return false;
	}
}
