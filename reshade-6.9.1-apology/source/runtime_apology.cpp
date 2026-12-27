/*
 * SPDX-License-Identifier: BSD-3-Clause
 */
#if RESHADE_GUI

#include "runtime.hpp"
#include "runtime_effect.hpp"
#include "apology_library.hpp"
#include "apology_skin.hpp"
#include "dll_resources.hpp"
#include "imgui_widgets.hpp"
#include "addon_manager.hpp"
#include <stb_image.h>
#include <stb_image_write.h>
#include <stb_image_resize2.h>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace fs = std::filesystem;
using reshade::ini_file;
namespace library = reshade::apology;

extern bool resolve_path(fs::path &, std::error_code &, const fs::path &);
extern std::vector<fs::path> find_files(const std::vector<fs::path> &, std::initializer_list<fs::path>);

thread_local bool g_apology_widget_skin = false;

namespace
{
struct skin_state
{
	ImTextureID texture = ImTextureID_Invalid;
	ImVec4 accent = {};
	bool animated = false;
};
thread_local skin_state current_skin;

bool paint_sprite(ImDrawList *draw, blood_gothic::Sprite sprite, blood_gothic::Rect target,
	ImVec4 accent, float opacity, bool tint = true)
{
	if (current_skin.texture == ImTextureID_Invalid || target.w <= 0 || target.h <= 0)
		return false;
	const auto &part = blood_gothic::slice(sprite);
	const auto uv = [](float x, float y) { return ImVec2(x / blood_gothic::atlasWidth, y / blood_gothic::atlasHeight); };
	const ImU32 base = ImGui::GetColorU32(ImVec4(1, 1, 1, opacity));
	accent.w *= opacity;
	const ImU32 highlight = ImGui::GetColorU32(accent);
	blood_gothic::quads(sprite, target, [&](blood_gothic::Rect dst, blood_gothic::Rect src) {
		const ImVec2 min(dst.x, dst.y), max(dst.x + dst.w, dst.y + dst.h);
		draw->AddImage(current_skin.texture, min, max, uv(part.x + src.x, part.y + src.y),
			uv(part.x + src.x + src.w, part.y + src.y + src.h), base);
		if (tint && part.maskX >= 0)
			draw->AddImage(current_skin.texture, min, max, uv(part.maskX + src.x, part.maskY + src.y),
				uv(part.maskX + src.x + src.w, part.maskY + src.y + src.h), highlight);
	});
	return true;
}
}

bool apology_skin::paint(ImDrawList *draw, Sprite sprite, const ImVec2 &min, const ImVec2 &max, bool hovered, bool tint)
{
	if (!g_apology_widget_skin || !paint_sprite(draw, sprite, {min.x, min.y, max.x - min.x, max.y - min.y},
		current_skin.accent, 1.0f, tint))
		return false;
	if (hovered)
	{
		ImVec4 color = current_skin.accent;
		color.w = .6f;
		draw->AddLine(ImVec2(min.x + 7, min.y + 3), ImVec2(max.x - 7, min.y + 3), ImGui::GetColorU32(color));
		const float phase = GImGui->HoveredIdTimer / .145f;
		if (current_skin.animated && phase > 0 && phase < 1)
		{
			color.w = .16f * std::sin(3.14159265f * phase);
			const ImU32 glow = ImGui::GetColorU32(color), clear = glow & ~IM_COL32_A_MASK;
			const float x = ImLerp(min.x, max.x, phase);
			draw->PushClipRect(min + ImVec2(5, 4), max - ImVec2(5, 4), true);
			draw->AddRectFilledMultiColor(ImVec2(x - 22, min.y + 4), ImVec2(x, max.y - 4), clear, glow, glow, clear);
			draw->AddRectFilledMultiColor(ImVec2(x, min.y + 4), ImVec2(x + 22, max.y - 4), glow, clear, clear, glow);
			draw->PopClipRect();
		}
	}
	return true;
}

static const char *const themes[] = { "Как в Apology", "Obsidian", "Dragon Blood", "Royal Gold", "Amethyst", "Custom" };
static const char *const rgb_modes[] = { "Как в Apology", "Выключен", "Включён" };
static const ImVec4 accents[] = {
	ImColor(201, 199, 209), ImColor(205, 120, 130), ImColor(198, 169, 121), ImColor(182, 155, 214)
};

static fs::path apology_profile()
{
#ifdef _WIN32
	if (const wchar_t *const app_data = _wgetenv(L"LOCALAPPDATA"))
		return fs::path(app_data) / L"XantaresSettingsLab/profiles.ini";
#endif
	return {};
}

namespace
{
struct apology_style_scope
{
	ImGuiStyle &style = ImGui::GetStyle();
	const ImGuiStyle previous_style = style;
	const bool previous_skin = g_apology_widget_skin;
	const skin_state previous_art = current_skin;

	explicit apology_style_scope(ImVec4 accent, ImTextureID texture, bool animated)
	{
		g_apology_widget_skin = true;
		current_skin = { texture, accent, animated };
		const auto tint = [accent](int r, int g, int b, float amount) {
			return ImVec4(r / 255.f + accent.x * amount, g / 255.f + accent.y * amount, b / 255.f + accent.z * amount, 1.f);
		};
		style.WindowPadding = ImVec2(20, 15);
		style.FramePadding = ImVec2(13, 7);
		style.CellPadding = ImVec2(9, 6);
		style.ItemSpacing = ImVec2(8, 8);
		style.ItemInnerSpacing = ImVec2(8, 5);
		style.WindowRounding = style.ChildRounding = style.PopupRounding = 0;
		style.FrameRounding = style.GrabRounding = style.TabRounding = style.ScrollbarRounding = 0;
		style.WindowBorderSize = style.ChildBorderSize = style.PopupBorderSize = style.FrameBorderSize = 1;
		style.TabBorderSize = 0;
		style.TabBarBorderSize = 1;
		style.TabBarOverlineSize = 2;
		style.ScrollbarSize = 10;
		style.GrabMinSize = 12;
		style.SeparatorTextPadding = ImVec2(0, 10);

		auto *c = style.Colors;
		c[ImGuiCol_Text] = ImColor(232, 229, 240);
		c[ImGuiCol_TextDisabled] = ImColor(168, 159, 181);
		c[ImGuiCol_WindowBg] = ImColor(15, 13, 20);
		c[ImGuiCol_ChildBg] = ImColor(20, 17, 27);
		c[ImGuiCol_PopupBg] = ImColor(24, 20, 32);
		c[ImGuiCol_ModalWindowDimBg] = ImColor(8, 6, 12, 180);
		c[ImGuiCol_Border] = ImColor(78, 68, 92);
		c[ImGuiCol_BorderShadow] = ImColor(0, 0, 0, 0);
		c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = ImColor(24, 19, 34);
		c[ImGuiCol_FrameBg] = ImColor(25, 21, 34);
		c[ImGuiCol_Button] = tint(31, 25, 42, .08f);
		c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_ButtonHovered] = tint(43, 31, 59, .19f);
		c[ImGuiCol_FrameBgActive] = c[ImGuiCol_ButtonActive] = tint(50, 34, 69, .27f);
		c[ImGuiCol_Header] = tint(33, 24, 47, .12f);
		c[ImGuiCol_HeaderHovered] = c[ImGuiCol_FrameBgHovered];
		c[ImGuiCol_HeaderActive] = c[ImGuiCol_FrameBgActive];
		c[ImGuiCol_CheckboxSelectedBg] = c[ImGuiCol_Header];
		c[ImGuiCol_Tab] = c[ImGuiCol_TabDimmed] = ImColor(24, 20, 32);
		c[ImGuiCol_TabSelected] = c[ImGuiCol_TabDimmedSelected] = tint(39, 27, 57, .17f);
		c[ImGuiCol_TabHovered] = c[ImGuiCol_FrameBgHovered];
		c[ImGuiCol_TabSelectedOverline] = c[ImGuiCol_TabDimmedSelectedOverline] = accent;
		c[ImGuiCol_Separator] = ImColor(68, 55, 83);
		c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_SeparatorActive] = accent;
		c[ImGuiCol_ScrollbarBg] = ImColor(16, 13, 22);
		c[ImGuiCol_ScrollbarGrab] = ImColor(79, 65, 99);
		c[ImGuiCol_ScrollbarGrabHovered] = c[ImGuiCol_ScrollbarGrabActive] = accent;
		c[ImGuiCol_ResizeGrip] = ImColor(73, 57, 92);
		c[ImGuiCol_ResizeGripHovered] = c[ImGuiCol_ResizeGripActive] = accent;
		c[ImGuiCol_TextSelectedBg] = ImVec4(accent.x, accent.y, accent.z, .32f);
		c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrab] = c[ImGuiCol_NavCursor] = accent;
		c[ImGuiCol_SliderGrabActive] = ImColor(227, 208, 253);
	}

	~apology_style_scope()
	{
		style = previous_style;
		g_apology_widget_skin = previous_skin;
		current_skin = previous_art;
	}
};

void diamond(ImDrawList *draw, ImVec2 center, float radius, ImU32 color)
{
	const ImVec2 points[] = {
		{ center.x, center.y - radius }, { center.x + radius, center.y },
		{ center.x, center.y + radius }, { center.x - radius, center.y }
	};
	draw->AddConvexPolyFilled(points, IM_ARRAYSIZE(points), color);
}

void same_line_for_button(const char *label)
{
	const ImGuiStyle &style = ImGui::GetStyle();
	const float width = ImGui::CalcTextSize(label).x + style.FramePadding.x * 2;
	if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= ImGui::GetCurrentWindowRead()->WorkRect.Max.x)
		ImGui::SameLine();
}

void draw_apology_header(ImFont *heading, ImFont *body, const std::string &shortcut, ImVec4 accent_color, float reveal)
{
	const ImGuiWindow *window = ImGui::GetCurrentWindowRead();
	const ImRect title = window->TitleBarRect();
	const ImVec2 top = window->Pos, bottom = window->Pos + window->Size;
	auto *draw = window->DrawList;
	const ImU32 steel = IM_COL32(163, 152, 182, 255);
	const ImU32 edge = IM_COL32(99, 82, 120, 255);
	const ImU32 shadow = IM_COL32(21, 15, 30, 255);
	const ImU32 accent = ImGui::GetColorU32(accent_color);
	const float cy = title.GetCenter().y;
	const ImVec2 crest(top.x + 39, cy);

	draw->PushClipRect(window->OuterRectClipped.Min, window->OuterRectClipped.Max);
	draw->AddRectFilledMultiColor(title.Min + ImVec2(1, 1), title.Max - ImVec2(1, 0),
		IM_COL32(39, 29, 53, 255), shadow, IM_COL32(28, 20, 39, 255), IM_COL32(23, 17, 32, 255));
	if (current_skin.texture != ImTextureID_Invalid)
	{
		blood_gothic::windowFrame({ top.x, top.y, window->Size.x, window->Size.y }, 52.f,
			[&](blood_gothic::Sprite sprite, blood_gothic::Rect part) {
				paint_sprite(draw, sprite, part, current_skin.accent, reveal);
			});
		const float width = ImClamp(window->Size.x - 540.f, 0.f, 240.f);
		if (width > 96.f)
			paint_sprite(draw, blood_gothic::Sprite::header_reshade,
				{ title.GetCenter().x - width / 2, cy - width * .09375f, width, width * .1875f }, accent_color, reveal);
	}
	else
	{
		draw->AddRect(top + ImVec2(5, 5), bottom - ImVec2(5, 5), IM_COL32(55, 45, 67, 255));
		for (const float x : { top.x + 5, bottom.x - 5 })
		for (const float y : { top.y + 5, bottom.y - 5 })
		{
			const float dx = x < title.GetCenter().x ? 1.f : -1.f;
			const float dy = y < (top.y + bottom.y) * .5f ? 1.f : -1.f;
			draw->AddLine(ImVec2(x, y + 13 * dy), ImVec2(x + 13 * dx, y), steel);
			diamond(draw, ImVec2(x + 7 * dx, y + 7 * dy), 2.5f, steel);
		}
	}

	// The winged A echoes the existing Apology icon in a small, single-color crest.
	for (const float side : { -1.f, 1.f })
	{
		const ImVec2 wing[] = {
			{ crest.x + side * 4, cy - 3 }, { crest.x + side * 18, cy - 10 },
			{ crest.x + side * 14, cy + 2 }, { crest.x + side * 8, cy + 8 }
		};
		draw->AddPolyline(wing, IM_ARRAYSIZE(wing), steel, 1.f);
		draw->AddLine(ImVec2(crest.x + side * 7, cy + 2), ImVec2(crest.x + side * 15, cy - 4), edge);
		draw->AddLine(ImVec2(crest.x, cy - 10), ImVec2(crest.x + side * 8, cy + 10), steel, 2.f);
	}
	draw->AddLine(ImVec2(crest.x - 5, cy + 3), ImVec2(crest.x + 5, cy + 3), steel);
	diamond(draw, ImVec2(crest.x, cy - 11), 2.5f, accent);

	const float title_font_size = ImGui::GetFontSize();
	draw->AddText(heading, title_font_size, ImVec2(top.x + 68, cy - title_font_size * .5f),
		IM_COL32(233, 227, 241, 255), "APOLOGY");
	ImGui::PushFont(body, 15);
	const ImVec2 label = ImGui::CalcTextSize("ReShade");
	const ImVec2 key_size = ImGui::CalcTextSize(shortcut.c_str());
	const float key_x = title.Max.x - key_size.x - 34;
	if (key_x - label.x - 26 > top.x + 235)
		draw->AddText(ImVec2(key_x - label.x - 26, cy - label.y * .5f), steel, "ReShade");
	draw->AddRect(ImVec2(key_x - 8, cy - 12), ImVec2(key_x + key_size.x + 8, cy + 12), edge);
	draw->AddText(ImVec2(key_x, cy - key_size.y * .5f), IM_COL32(232, 224, 244, 255), shortcut.c_str());
	ImGui::PopFont();

	const float rule_y = title.Max.y;
	draw->AddLine(ImVec2(top.x + 13, rule_y), ImVec2(bottom.x - 13, rule_y), edge);
	diamond(draw, ImVec2(top.x + 15, rule_y), 3, accent);
	diamond(draw, ImVec2(bottom.x - 15, rule_y), 3, accent);
	draw->PopClipRect();
}
} // namespace

void reshade::runtime::draw_apology()
{
	report_apology_preset_result();
	if (!_apology_open)
	{
		_apology_open = true;
		refresh_apology_library();
	}

	int app_theme = 0, speed = 32;
	bool app_rgb = false, animated = true;
	float inherited_color[3] = { _apology_custom[0], _apology_custom[1], _apology_custom[2] };
	if (const fs::path config = apology_profile(); !config.empty())
	{
		const ini_file &profile = ini_file::load_cache(config);
		profile.get("appearance", "theme", app_theme);
		profile.get("appearance", "speed", speed);
		profile.get("appearance", "rgb", app_rgb);
		profile.get("appearance", "animated", animated);
		if (std::string custom_color; profile.get("appearance", "primary", custom_color))
			library::qt_color(custom_color, inherited_color);
	}

	const int theme = std::clamp(_apology_theme < 0 ? app_theme : _apology_theme, 0, 4);
	ImVec4 accent = theme < 4 ? accents[theme] :
		ImVec4(_apology_theme < 0 ? inherited_color[0] : _apology_custom[0],
			   _apology_theme < 0 ? inherited_color[1] : _apology_custom[1],
			   _apology_theme < 0 ? inherited_color[2] : _apology_custom[2], 1.f);
	// Keep the frame steady. The existing RGB preference colors the crest on hover.
	ImVec4 crest_accent = accent;
	const ImVec2 pointer = ImGui::GetMousePos();
	if (const ImGuiWindow *window = ImGui::FindWindowByName("APOLOGY  /  ReShade###ApologyReShade");
		window != nullptr && (_apology_rgb < 0 ? app_rgb : _apology_rgb != 0) &&
		ImRect(window->Pos + ImVec2(19, 0), window->Pos + ImVec2(60, window->TitleBarHeight)).Contains(pointer))
		ImGui::ColorConvertHSVtoRGB(std::fmod(ImGui::GetTime() * (.05 + .001 * std::clamp(speed, 1, 100)), 1.),
			.43f, .93f, crest_accent.x, crest_accent.y, crest_accent.z);

	const apology_style_scope gothic(accent, load_apology_skin().handle, animated);
	ImFont *heading = ImGui::GetFont();
	ImFont *body = heading;
	for (ImFont *font : ImGui::GetIO().Fonts->Fonts)
	{
		if (std::strcmp(font->GetDebugName(), "Apology heading") == 0)
			heading = font;
		if (std::strcmp(font->GetDebugName(), "Apology text") == 0)
			body = font;
	}

	const ImGuiViewport *viewport = ImGui::GetMainViewport();
	const ImVec2 available(std::max(1.f, viewport->WorkSize.x - 24.f), std::max(1.f, viewport->WorkSize.y - 24.f));
	const ImVec2 size(std::min(available.x, 880.f), std::min(available.y, 720.f));
	ImGui::SetNextWindowSize(size, ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(.5f, .5f));
	ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(size.x, 540.f), std::min(size.y, 380.f)), available);
	ImGui::PushFont(heading, 24);
	ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(0, 0, 0, 0));
	const bool visible = ImGui::Begin("APOLOGY  /  ReShade###ApologyReShade", nullptr, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse);
	ImGui::PopStyleColor();
	if (visible)
	{
		if (ImGui::IsWindowAppearing()) _apology_skin_opened = ImGui::GetTime();
		const float reveal = animated ? ImLerp(.25f, 1.f, ImSaturate(static_cast<float>(ImGui::GetTime() - _apology_skin_opened) / .155f)) : 1.f;
		draw_apology_header(heading, body, imgui::key_name(_overlay_key_data), crest_accent, reveal);
		ImGui::PushFont(body, std::max(15.f, _font_size));
		if (!_apology_status.empty())
			ImGui::TextWrapped("%s", _apology_status.c_str());
		if (ImGui::BeginTabBar("ApologyNavigation"))
		{
			if (ImGui::BeginTabItem("Шейдеры"))
			{
				draw_apology_shaders();
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Пресеты"))
			{
				draw_apology_presets();
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Настройки"))
			{
				draw_apology_settings();
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
		ImGui::PopFont();
	}
	ImGui::End();
	ImGui::PopFont();
}

reshade::api::resource_view reshade::runtime::load_apology_skin()
{
	if (_apology_skin_attempted) return _apology_skin_view;
	_apology_skin_attempted = true;
	const auto resource = resources::load_data_resource(IDB_APOLOGY_BLOOD_GOTHIC);
	int width = 0, height = 0;
	const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
		resource.data ? stbi_load_from_memory(static_cast<const stbi_uc *>(resource.data), static_cast<int>(resource.data_size),
			&width, &height, nullptr, STBI_rgb_alpha) : nullptr, stbi_image_free);
	if (!pixels || width != blood_gothic::atlasWidth || height != blood_gothic::atlasHeight)
		return {};
	constexpr auto format = api::format::r8g8b8a8_unorm;
	const api::subresource_data data = { pixels.get(), static_cast<uint32_t>(width * 4), static_cast<uint32_t>(width * height * 4) };
	if (_device->create_resource(api::resource_desc(width, height, 1, 1, format, 1, api::memory_heap::default_,
			api::resource_usage::shader_resource | api::resource_usage::copy_dest), &data,
			api::resource_usage::shader_resource, &_apology_skin_texture) &&
		!_device->create_resource_view(_apology_skin_texture, api::resource_usage::shader_resource,
			api::resource_view_desc(format), &_apology_skin_view))
	{
		_device->destroy_resource(_apology_skin_texture);
		_apology_skin_texture = {};
	}
	return _apology_skin_view;
}

void reshade::runtime::release_apology_skin()
{
	if (_apology_skin_view != 0)
	{
		_graphics_queue->wait_idle();
		_device->destroy_resource_view(_apology_skin_view);
		_apology_skin_view = {};
	}
	if (_apology_skin_texture != 0)
	{
		_device->destroy_resource(_apology_skin_texture);
		_apology_skin_texture = {};
	}
	_apology_skin_attempted = false;
}

void reshade::runtime::refresh_apology_library()
{
	_apology_shaders.clear();
	_apology_presets.clear();
	for (fs::path root : _effect_search_paths)
	{
		const bool recursive = root.filename() == L"**";
		if (recursive)
			root = root.parent_path();
		const auto add = [this](const fs::directory_entry &entry) {
			std::error_code ec;
			if (library::extension(entry.path(), ".fx") && entry.symlink_status(ec).type() == fs::file_type::regular)
				library::add_path(_apology_shaders, entry.path());
		};
		if (recursive)
			library::walk<fs::recursive_directory_iterator>(g_reshade_base_path / root, add);
		else
			library::walk<fs::directory_iterator>(g_reshade_base_path / root, add);
	}
	const auto add_preset = [this](const fs::directory_entry &entry) {
		if (library::is_preset(entry.path()))
			library::add_path(_apology_presets, entry.path());
	};
	library::walk<fs::recursive_directory_iterator>(g_reshade_base_path, add_preset);
	if (_current_preset_path.parent_path() != g_reshade_base_path)
		library::walk<fs::directory_iterator>(_current_preset_path.parent_path(), add_preset);
	for (const auto &shortcut : _preset_shortcuts)
		if (library::is_preset(shortcut.preset_path))
			library::add_path(_apology_presets, shortcut.preset_path);
	if (library::is_preset(_startup_preset_path))
		library::add_path(_apology_presets, _startup_preset_path);
	library::add_path(_apology_presets, _current_preset_path);
	std::sort(_apology_shaders.begin(), _apology_shaders.end());
	std::sort(_apology_presets.begin(), _apology_presets.end());
}

void reshade::runtime::review_apology_deletion(bool unused)
{
	refresh_apology_library();
	_apology_delete.clear();
	_apology_blocks.clear();

	std::set<std::string> active;
	for (const technique &tech : _techniques)
		if (tech.enabled || tech.toggle_key_data[0] != 0)
			active.insert(library::lower(_effects[tech.effect_index].source_file.filename().u8string()));

	std::vector<fs::path> source_files;
	bool complete = true;
	for (fs::path root : _effect_search_paths)
	{
		const bool recursive = root.filename() == L"**";
		if (recursive)
			root = root.parent_path();
		const auto add = [&](const fs::directory_entry &entry) {
			if (library::extension(entry.path(), ".fx") || library::extension(entry.path(), ".fxh") ||
				library::extension(entry.path(), ".h") || library::extension(entry.path(), ".inc") ||
				library::extension(entry.path(), ".addonfx"))
				library::add_path(source_files, entry.path());
		};
		const fs::path source_root = g_reshade_base_path / root;
		complete &= recursive ? library::walk<fs::recursive_directory_iterator>(source_root, add) :
			library::walk<fs::directory_iterator>(source_root, add);
	}
	if (!complete)
	{
		_apology_blocks.emplace_back("Некоторые папки шейдеров недоступны. Проверка зависимостей прервана.");
		return;
	}
	std::vector<std::pair<fs::path, std::string>> sources;
	for (const fs::path &path : source_files)
	{
		std::string source;
		if (!library::read_file(path, source))
		{
			_apology_blocks.push_back("Не удалось прочитать " + path.u8string());
			return;
		}
		sources.emplace_back(path, std::move(source));
	}
	std::vector<ini_file> presets;
	for (const auto &path : _apology_presets)
	{
		if (const ini_file *cached = ini_file::find_cache(path))
			presets.push_back(*cached);
		else
			presets.emplace_back(path);
	}

	for (const auto &path : _apology_shaders)
	{
		if (!unused && !_apology_selected.count(path))
			continue;
		const std::string filename = path.filename().u8string();
		const auto file = std::find_if(sources.begin(), sources.end(), [&](const auto &source) { return source.first == path; });
		std::error_code ec;
		std::string reason;
		if (file == sources.end() || fs::symlink_status(path, ec).type() != fs::file_type::regular)
			reason = "файл недоступен";
		else if (active.count(library::lower(filename)))
			reason = "эффект активен или имеет назначенную клавишу";
		else
		{
			for (const auto &preset : presets)
				if (library::shader_used_by_preset(preset, filename, file->second))
				{
					reason = "используется в " + preset.path().filename().u8string();
					break;
				}
			if (reason.empty())
				for (const auto &[other, text] : sources)
					if (other != path && library::may_include(text, filename))
					{
						reason = "зависимость " + other.filename().u8string();
						break;
					}
			if (reason.empty())
				for (const auto &effect : _effects)
					if (std::find(effect.included_files.begin(), effect.included_files.end(), path) != effect.included_files.end())
					{
						reason = "зависимость " + effect.source_file.filename().u8string();
						break;
					}
		}
		if (reason.empty())
			_apology_delete.push_back(path);
		else
			_apology_blocks.push_back(filename + " — " + reason);
	}
}

void reshade::runtime::import_apology_asset(const fs::path &path)
{
	const fs::path name = path.filename();
	const bool shader = library::extension(path, ".fx") || library::extension(path, ".fxh") || library::extension(path, ".h");
	const bool texture = library::extension(path, ".png") || library::extension(path, ".dds") ||
		library::extension(path, ".jpg") || library::extension(path, ".bmp") || library::extension(path, ".tga");
	if ((!shader && !texture) || !library::valid_name(name.u8string()))
	{
		_apology_status = "Выбери файл шейдера, заголовок или текстуру.";
		return;
	}
	const fs::path local = shader ? L"Apology-Shaders" : L"Apology-Textures";
	std::error_code ec;
	if (shader && library::extension(path, ".fx") &&
		std::any_of(_apology_shaders.begin(), _apology_shaders.end(), [&](const auto &entry) {
			return library::lower(entry.filename().u8string()) == library::lower(name.u8string());
		}))
	{
		_apology_status = "Шейдер с таким именем уже есть в библиотеке.";
		return;
	}
	fs::create_directories(g_reshade_base_path / local, ec);
	if (ec || !fs::copy_file(path, g_reshade_base_path / local / name, fs::copy_options::none, ec))
	{
		_apology_status = "Импорт не выполнен. Проверь права и имя файла.";
		return;
	}
	auto &search = shader ? _effect_search_paths : _texture_search_paths;
	if (std::find(search.begin(), search.end(), local) == search.end())
		search.push_back(local);
	save_config();
	refresh_apology_library();
	reload_effects();
	_apology_status = "Импортирован " + name.u8string();
}

void reshade::runtime::draw_apology_shaders()
{
	if (is_loading())
	{
		ImGui::TextUnformatted("Компиляция шейдеров…");
		return;
	}
	if (ImGui::Button("Импорт"))
	{
		_apology_file = g_reshade_base_path / L"";
		ImGui::OpenPopup("##importfx");
	}
	same_line_for_button("Библиотека");
	if (ImGui::Button("Библиотека"))
	{
		refresh_apology_library();
		ImGui::OpenPopup("Библиотека шейдеров");
	}
	same_line_for_button("Журнал компиляции");
	if (ImGui::Button("Журнал компиляции"))
		_apology_diagnostics = !_apology_diagnostics;
	same_line_for_button("Обновить");
	if (ImGui::Button("Обновить"))
	{
		refresh_apology_library();
		reload_effects();
		return;
	}
	if (imgui::file_dialog("##importfx", _apology_file, 540.f, { L".fx", L".fxh", L".h", L".png", L".dds", L".jpg", L".bmp", L".tga" }))
	{
		import_apology_asset(_apology_file);
		if (is_loading())
			return;
	}

	ImGui::SetNextWindowSize(ImVec2(620, 440), ImGuiCond_Appearing);
	if (ImGui::BeginPopupModal("Библиотека шейдеров", nullptr, ImGuiWindowFlags_NoSavedSettings))
	{
		ImGui::TextDisabled("%zu .fx · %zu выбрано", _apology_shaders.size(), _apology_selected.size());
		if (ImGui::Button("Проверить выбранные"))
		{
			_apology_unused = false;
			review_apology_deletion(false);
			ImGui::OpenPopup("Подтверждение удаления");
		}
		ImGui::SameLine();
		if (ImGui::Button("Найти неиспользуемые"))
		{
			_apology_unused = true;
			review_apology_deletion(true);
			ImGui::OpenPopup("Подтверждение удаления");
		}
		ImGui::SameLine();
		if (ImGui::Button("Закрыть"))
			ImGui::CloseCurrentPopup();

		bool single_delete = false;
		if (ImGui::BeginChild("##shader_files"))
		{
			for (const fs::path &path : _apology_shaders)
			{
				const std::string key = path.u8string();
				const std::string name = path.filename().u8string();
				if (!library::contains(name, _effect_filter))
					continue;
				ImGui::PushID(key.c_str());
				bool selected = _apology_selected.count(path) != 0;
				if (ImGui::Checkbox("##select", &selected))
				{
					if (selected)
						_apology_selected.insert(path);
					else
						_apology_selected.erase(path);
				}
				ImGui::SameLine();
				auto favourite = std::find(_apology_favourites.begin(), _apology_favourites.end(), key);
				if (ImGui::SmallButton(favourite == _apology_favourites.end() ? "☆" : "★"))
				{
					if (favourite == _apology_favourites.end())
						_apology_favourites.push_back(key);
					else
						_apology_favourites.erase(favourite);
					save_config();
				}
				ImGui::SameLine();
				ImGui::TextUnformatted(name.c_str());
				ImGui::SetItemTooltip("%s", key.c_str());
				ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowWidth() - 84.f));
				if (ImGui::SmallButton("Удалить"))
				{
					_apology_selected = { path };
					_apology_unused = false;
					// Defer the scan until the file list is no longer being iterated.
					ImGui::PopID();
					single_delete = true;
					break;
				}
				ImGui::PopID();
			}
		}
		ImGui::EndChild();

		if (single_delete)
		{
			review_apology_deletion(false);
			ImGui::OpenPopup("Подтверждение удаления");
		}
		if (ImGui::BeginPopupModal("Подтверждение удаления", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::Text("Файлы .fx будут удалены с диска (%zu)", _apology_delete.size());
			if (ImGui::BeginChild("##deletion", ImVec2(460.f, 180.f), ImGuiChildFlags_Borders))
			{
				for (const auto &path : _apology_delete)
					ImGui::TextUnformatted(path.filename().u8string().c_str());
				for (const auto &reason : _apology_blocks)
					ImGui::TextDisabled("%s", reason.c_str());
			}
			ImGui::EndChild();
			ImGui::BeginDisabled(_apology_delete.empty());
			if (ImGui::Button("Удалить файлы"))
			{
				const auto confirmed = _apology_delete;
				review_apology_deletion(_apology_unused);
				size_t removed = 0;
				for (const auto &path : confirmed)
					if (std::find(_apology_delete.begin(), _apology_delete.end(), path) != _apology_delete.end())
					{
						std::error_code ec;
						if (fs::remove(path, ec) && !ec)
							++removed;
					}
				_apology_selected.clear();
				_apology_status = "Удалено " + std::to_string(removed) + " из " + std::to_string(confirmed.size());
				refresh_apology_library();
				if (removed != 0)
					reload_effects();
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
			if (ImGui::Button("Отмена"))
				ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
		}
		ImGui::EndPopup();
		if (is_loading())
			return;
	}

	if (_apology_diagnostics)
	{
		if (ImGui::BeginChild("##compile_log", ImVec2(0, std::min(180.f, ImGui::GetContentRegionAvail().y * .4f)), ImGuiChildFlags_Borders))
			draw_gui_log();
		ImGui::EndChild();
	}

	ImGui::SetNextItemWidth(-1.f);
	ImGui::InputTextWithHint("##shader_search", "Поиск шейдера или техники", _effect_filter, sizeof(_effect_filter));
	ImGui::Checkbox("Только активные", &_apology_only_active);
	ImGui::SameLine();
	ImGui::Checkbox("Избранное", &_apology_only_favourites);
	if (_effect_load_skipping)
	{
		same_line_for_button("Показать все техники");
		if (ImGui::Button("Показать все техники"))
		{
			reload_effects(true);
			return;
		}
		ImGui::SetItemTooltip("Однократно скомпилировать и загрузить отключённые эффекты.");
	}

	ImGui::SeparatorText("Техники");
	if (_performance_mode)
		ImGui::SetItemTooltip("Для редактирования параметров отключи Performance Mode в настройках.");
	const float list_height = _performance_mode ? 0.f : std::max(72.f, ImGui::GetContentRegionAvail().y * .50f);
	if (ImGui::BeginChild("##techniques", ImVec2(0, list_height), ImGuiChildFlags_Borders))
		draw_technique_editor();
	ImGui::EndChild();
	if (!_performance_mode && !is_loading())
	{
		ImGui::SeparatorText("Параметры");
		if (ImGui::BeginChild("##parameters", ImVec2(0, 0), ImGuiChildFlags_Borders))
			draw_variable_editor();
		ImGui::EndChild();
	}
}


void reshade::runtime::queue_apology_thumbnail(const fs::path &path)
{
	_apology_capture = path;
	_apology_capture_after = std::chrono::steady_clock::now() + std::chrono::milliseconds(240);
}

void reshade::runtime::save_apology_preset()
{
	if (is_loading() || _is_in_preset_transition)
		return;
	save_current_preset();
	queue_apology_thumbnail(_current_preset_path);
}

void reshade::runtime::capture_apology_thumbnail()
{
	if (is_loading() || _is_in_preset_transition || !_width || !_height ||
		std::chrono::steady_clock::now() < _apology_capture_after)
		return;

	const fs::path preset = std::move(_apology_capture);
	_apology_capture.clear();
	if (preset != _current_preset_path)
		return;
	if (!ini_file::flush_cache(preset) && !library::is_preset(preset))
		return;
	const int width = std::max(1, static_cast<int>(std::lround(_width * std::min(320. / _width, 220. / _height))));
	const int height = std::max(1, static_cast<int>(std::lround(_height * std::min(320. / _width, 220. / _height))));
	std::vector<uint8_t> capture(static_cast<size_t>(_width) * _height * 4);
	std::vector<uint8_t> preview(static_cast<size_t>(width) * height * 4);
	const bool resolved = _back_buffer_resolved != 0;
	if (!get_texture_data(resolved ? _back_buffer_resolved : _swapchain->get_current_back_buffer(),
		resolved ? api::resource_usage::render_target : api::resource_usage::present,
		capture.data(), api::format::r8g8b8a8_unorm) ||
		!stbir_resize_uint8_linear(capture.data(), _width, _height, 0, preview.data(), width, height, 0, STBIR_4CHANNEL))
	{
		_apology_status = "Не удалось получить игровой кадр.";
		return;
	}
	for (size_t i = 3; i < preview.size(); i += 4)
		preview[i] = 255;

	const fs::path dest = library::thumbnail(preset);
	fs::path temp = dest;
	temp += L".tmp";
	std::ofstream file(temp, std::ios::binary | std::ios::trunc);
	const int saved = file && stbi_write_png_to_func([](void *user, void *data, int bytes) {
		static_cast<std::ofstream *>(user)->write(static_cast<const char *>(data), bytes);
	}, &file, width, height, 4, preview.data(), width * 4);
	file.close();
	std::error_code ec;
	if (saved && file)
		fs::rename(temp, dest, ec);
	if (!saved || !file || ec)
	{
		fs::remove(temp, ec);
		_apology_status = "Не удалось записать миниатюру.";
		return;
	}
	release_apology_thumbnails();
	_apology_status = "Миниатюра обновлена.";
}

void reshade::runtime::release_apology_thumbnails()
{
	if (std::any_of(_apology_thumbnails.begin(), _apology_thumbnails.end(), [](const auto &entry) {
		return entry.second.view != 0;
	}))
		_graphics_queue->wait_idle();
	for (const auto &[path, image] : _apology_thumbnails)
	{
		if (image.view != 0) _device->destroy_resource_view(image.view);
		if (image.texture != 0) _device->destroy_resource(image.texture);
	}
	_apology_thumbnails.clear();
}

reshade::api::resource_view reshade::runtime::load_apology_thumbnail(const fs::path &path)
{
	auto [it, added] = _apology_thumbnails.try_emplace(path);
	auto &image = it->second;
	if (!added)
		return image.view;

	std::string png;
	int channels = 0;
	if (!library::read_file(path, png) ||
		!stbi_info_from_memory(reinterpret_cast<const stbi_uc *>(png.data()), static_cast<int>(png.size()),
			&image.width, &image.height, &channels) || image.width > 320 || image.height > 220)
		return {};
	const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
		stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(png.data()), static_cast<int>(png.size()),
			&image.width, &image.height, &channels, STBI_rgb_alpha), stbi_image_free);
	if (!pixels)
		return {};
	const api::format format = api::format::r8g8b8a8_unorm;
	const api::subresource_data data = { pixels.get(), static_cast<uint32_t>(image.width * 4),
		static_cast<uint32_t>(image.width * image.height * 4) };
	if (_device->create_resource(api::resource_desc(image.width, image.height, 1, 1, format, 1,
			api::memory_heap::default_, api::resource_usage::shader_resource | api::resource_usage::copy_dest),
			&data, api::resource_usage::shader_resource, &image.texture) &&
		!_device->create_resource_view(image.texture, api::resource_usage::shader_resource, api::resource_view_desc(format), &image.view))
	{
		_device->destroy_resource(image.texture);
		image.texture = {};
	}
	return image.view;
}

static bool same_file(const fs::path &a, const fs::path &b)
{
	std::error_code ec;
	return !a.empty() && !b.empty() && (a == b || fs::equivalent(a, b, ec));
}

static std::string format_apology_dependencies(const std::set<std::string> &entries)
{
	std::string text;
	size_t displayed = 0;
	for (const auto &entry : entries)
	{
		if (displayed == 4)
		{
			text += " и ещё " + std::to_string(entries.size() - displayed);
			break;
		}
		if (displayed++ != 0)
			text += ", ";
		text += entry;
	}
	return text;
}

std::string reshade::runtime::missing_apology_effects(const fs::path &path) const
{
	std::vector<std::string> techniques;
	ini_file::load_cache(path).get({}, "Techniques", techniques);
	std::set<std::string> missing;
	for (const auto &technique : techniques)
		if (const size_t at = technique.find('@'); at != technique.npos)
			missing.insert(technique.substr(at + 1));
	if (!missing.empty())
		for (const auto &file : find_files(_effect_search_paths, { L".fx", L".addonfx" }))
			missing.erase(file.filename().u8string());
	return format_apology_dependencies(missing);
}

void reshade::runtime::report_apology_preset_result()
{
	if (_apology_check_preset.empty())
		return;
	if (_apology_check_preset != _current_preset_path)
	{
		_apology_check_preset.clear();
		return;
	}
	if (is_loading() || _is_in_preset_transition)
		return;

	_apology_check_preset.clear();
	std::vector<std::string> techniques;
	ini_file::load_cache(_current_preset_path).get({}, "Techniques", techniques);
	std::set<std::string> unavailable;
	for (const auto &technique : techniques)
	{
		if (technique.empty())
			continue;
		const size_t at = technique.find('@');
		const auto name = technique.substr(0, at);
		const char *const effect = at == technique.npos ? nullptr : technique.c_str() + at + 1;
		const auto handle = find_technique(effect, name.c_str());
		if (handle == 0 || !get_technique_state(handle))
			unavailable.insert(technique);
	}

	if (!unavailable.empty())
		_apology_status = "Не запустились техники: " + format_apology_dependencies(unavailable) +
			". Подробности в журнале компиляции или ReShade.log.";
	else if (!_last_reload_successful)
		_apology_status = "ReShade сообщил об ошибке загрузки эффектов или текстур. Подробности в ReShade.log.";
	else
		_apology_status = "Пресет применён.";
}

void reshade::runtime::draw_apology_presets()
{
	if (is_loading() || _is_in_preset_transition)
	{
		ImGui::TextUnformatted("Применение пресета…");
		return;
	}
	enum { create = 1, rename, duplicate, export_ini, remove };
	const auto open_action = [&](int action, std::string name) {
		_apology_preset_action = action;
		name.resize(std::min(name.size(), sizeof(_apology_name) - 1));
		std::fill(std::begin(_apology_name), std::end(_apology_name), '\0');
		std::copy(name.begin(), name.end(), _apology_name);
		ImGui::OpenPopup("Пресет##action");
	};

	const auto apply_preset = [&](const fs::path &path) {
		// Keep the original engine's load, transition and add-on notification path.
		if (!library::is_preset(path) || same_file(path, _current_preset_path))
			return;
		if (const std::string missing = missing_apology_effects(path); !missing.empty())
		{
			_apology_status = "Пресет не применён. Добавьте шейдеры: " + missing;
			return;
		}
		_current_preset_path = path;
		_apology_check_preset = path;
		_apology_status = "Применение пресета…";
		_apology_capture.clear();
		save_config();
		load_current_preset();
		_preset_is_modified = false;
		_last_preset_switching_time = _last_present_time;
		_is_in_preset_transition = true;
#if RESHADE_ADDON
		if (!is_loading())
			invoke_addon_event<addon_event::reshade_set_current_preset_path>(this, _current_preset_path.u8string().c_str());
#endif
	};

	if (ImGui::Button("Создать из текущего"))
		open_action(create, "");
	same_line_for_button("Сохранить");
	if (ImGui::Button("Сохранить"))
	{
		save_apology_preset();
		_apology_status = "Сохранение пресета и миниатюры…";
	}
	same_line_for_button("Обновить миниатюру");
	if (ImGui::Button("Обновить миниатюру"))
		queue_apology_thumbnail(_current_preset_path);
	ImGui::SetItemTooltip("Снять кадр текущего пресета после обработки, без меню ReShade.");
	same_line_for_button("Импорт INI");
	if (ImGui::Button("Импорт INI"))
	{
		_apology_file = g_reshade_base_path / L"";
		ImGui::OpenPopup("##importini");
	}
	if (imgui::file_dialog("##importini", _apology_file, 540.f, { L".ini" }))
	{
		std::error_code ec;
		const fs::path name = _apology_file.filename();
		const fs::path destination = library::gallery_path() / name;
		if (!library::valid_name(name.u8string()) || !library::is_preset(_apology_file))
			_apology_status = "Нужен файл .ini с допустимым именем и ключом Techniques.";
		else
		{
			fs::create_directories(destination.parent_path(), ec);
			if (!ec && fs::copy_file(_apology_file, destination, fs::copy_options::none, ec))
			{
				_apology_selected_preset = destination;
				refresh_apology_library();
				const std::string missing = missing_apology_effects(destination);
				_apology_status = missing.empty() ? "Пресет импортирован. Выберите его для применения." :
					"Пресет импортирован. Добавьте шейдеры: " + missing;
			}
			else if (ec == std::errc::file_exists)
				_apology_status = "Пресет с таким именем уже есть.";
			else
				_apology_status = "Не удалось скопировать пресет. Проверьте доступ к файлу и папке Apology-Presets.";
		}
	}

	if (_apology_selected_preset.empty())
		_apology_selected_preset = _current_preset_path;
	ImGui::TextDisabled("Выбран  %s", _apology_selected_preset.stem().u8string().c_str());
	const bool protected_preset = same_file(_apology_selected_preset, _current_preset_path) ||
		same_file(_apology_selected_preset, _startup_preset_path) ||
		std::any_of(_preset_shortcuts.begin(), _preset_shortcuts.end(), [&](const auto &shortcut) {
			return same_file(shortcut.preset_path, _apology_selected_preset);
		});
	ImGui::BeginDisabled(!library::is_preset(_apology_selected_preset));
	if (ImGui::Button("Переименовать"))
		open_action(rename, _apology_selected_preset.stem().u8string());
	same_line_for_button("Дублировать");
	if (ImGui::Button("Дублировать"))
		open_action(duplicate, _apology_selected_preset.stem().u8string() + " — копия");
	same_line_for_button("Экспорт INI");
	if (ImGui::Button("Экспорт INI"))
		open_action(export_ini, (g_reshade_base_path / L"Apology-Exports" / _apology_selected_preset.filename()).u8string());
	ImGui::SameLine();
	ImGui::BeginDisabled(protected_preset);
	if (ImGui::Button("Удалить"))
		open_action(remove, "");
	ImGui::EndDisabled();
	ImGui::SetItemTooltip("Активный, стартовый или назначенный на клавишу пресет защищён.");
	ImGui::EndDisabled();

	if (ImGui::BeginPopupModal("Пресет##action", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
	{
		const int action = _apology_preset_action;
		if (action == remove)
			ImGui::Text("Удалить %s с диска?", _apology_selected_preset.filename().u8string().c_str());
		else
		{
			ImGui::SetNextItemWidth(450.f);
			ImGui::InputTextWithHint("##preset_name", action == export_ini ? "Путь к INI" : "Название пресета",
				_apology_name, sizeof(_apology_name));
		}
		if (ImGui::Button(action == remove ? "Удалить файл" : "Готово"))
		{
			std::error_code ec;
			bool success = false;
			const fs::path from = _apology_selected_preset;
			fs::path to;
			if (action == remove && !protected_preset && library::is_preset(from))
			{
				ini_file::clear_cache(from);
				success = fs::remove(from, ec) && !ec;
				if (success)
				{
					fs::remove(library::thumbnail(from), ec);
					_apology_selected_preset = _current_preset_path;
				}
			}
			else if (action == export_ini)
			{
				to = g_reshade_base_path / fs::u8path(_apology_name);
				if (library::extension(to, ".ini") && library::valid_name(to.filename().u8string()))
				{
					fs::create_directories(to.parent_path(), ec);
					success = !ec && fs::copy_file(from, to, fs::copy_options::none, ec);
				}
			}
			else if ((action == create || action == rename || action == duplicate) && library::valid_name(_apology_name))
			{
				to = (action == rename ? from.parent_path() : library::gallery_path()) /
					(fs::u8path(_apology_name) += L".ini");
				fs::create_directories(to.parent_path(), ec);
				if (!ec && !fs::exists(to, ec) && !ec)
				{
					if (action == create)
					{
						// Preserve settings for disabled techniques by starting from the saved INI.
						if (!fs::exists(_current_preset_path, ec) ||
							fs::copy_file(_current_preset_path, to, fs::copy_options::none, ec))
						{
							ini_file preset(to);
							save_current_preset(preset);
							success = preset.save();
							if (!success) fs::remove(to, ec);
						}
					}
					else if (action == duplicate)
					{
						success = fs::copy_file(from, to, fs::copy_options::none, ec);
						if (success) fs::copy_file(library::thumbnail(from), library::thumbnail(to), fs::copy_options::none, ec);
					}
					else if (action == rename && library::is_preset(from))
					{
						const bool current = same_file(_current_preset_path, from);
						const bool startup = same_file(_startup_preset_path, from);
						if (ini_file::find_cache(from))
							ini_file::flush_cache(from);
						fs::rename(from, to, ec);
						success = !ec;
						if (success)
						{
							ini_file::clear_cache(from);
							if (current) _current_preset_path = to;
							if (startup) _startup_preset_path = to;
							for (auto &shortcut : _preset_shortcuts)
								if (shortcut.preset_path == from) shortcut.preset_path = to;
							if (_apology_capture == from) _apology_capture = to;
							if (fs::exists(library::thumbnail(from), ec) && !fs::exists(library::thumbnail(to), ec) && !ec)
								fs::rename(library::thumbnail(from), library::thumbnail(to), ec);
							save_config();
						}
					}
				}
				if (success)
				{
					_apology_selected_preset = to;
					if (action == create)
					{
						apply_preset(to);
						queue_apology_thumbnail(to);
					}
				}
			}
			_apology_status = success ? "Готово." : "Операция не выполнена. Проверь имя, доступ и наличие файла.";
			if (success)
			{
				refresh_apology_library();
				release_apology_thumbnails();
				ImGui::CloseCurrentPopup();
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("Отмена"))
			ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}

	const int columns = std::clamp(static_cast<int>(ImGui::GetContentRegionAvail().x / 220.f), 1, 3);
	if (ImGui::BeginChild("##preset_gallery", ImVec2(0, 0)))
	{
		if (ImGui::BeginTable("##preset_cards", columns, ImGuiTableFlags_SizingStretchSame))
		{
			for (const auto &path : _apology_presets)
			{
				ImGui::TableNextColumn();
				ImGui::PushID(path.u8string().c_str());
				if (ImGui::IsRectVisible(ImVec2(ImGui::GetContentRegionAvail().x, 125.f)))
				{
					const auto image = library::thumbnail(path);
					const api::resource_view srv = load_apology_thumbnail(image);
					const ImVec2 position = ImGui::GetCursorScreenPos();
					const ImVec2 size(ImGui::GetContentRegionAvail().x, 96.f);
					ImDrawList *const draw = ImGui::GetWindowDrawList();
					draw->AddRectFilled(position, ImVec2(position.x + size.x, position.y + size.y),
						ImGui::GetColorU32(ImGuiCol_FrameBg), 6.f);
					if (srv != 0)
					{
						const auto &texture = _apology_thumbnails.at(image);
						const float zoom = std::min(size.x / texture.width, size.y / texture.height);
						const ImVec2 thumb(texture.width * zoom, texture.height * zoom);
						const ImVec2 pos(position.x + (size.x - thumb.x) * .5f, position.y + (size.y - thumb.y) * .5f);
						draw->AddImageRounded(srv.handle, pos, ImVec2(pos.x + thumb.x, pos.y + thumb.y),
							ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 6.f);
					}
					else
						draw->AddText(ImVec2(position.x + 12.f, position.y + 12.f), ImGui::GetColorU32(ImGuiCol_TextDisabled),
							"Без миниатюры");

					const bool current = path == _current_preset_path;
					const bool selected = path == _apology_selected_preset;
					const std::string name = path.stem().u8string();
					if (ImGui::InvisibleButton("##preview", size))
					{
						_apology_selected_preset = path;
						apply_preset(path);
					}
					const bool hovered = ImGui::IsItemHovered();
					if (hovered || current)
						draw->AddRect(position, ImVec2(position.x + size.x, position.y + size.y),
							ImGui::GetColorU32(ImGuiCol_CheckMark), 6.f, current ? 2.f : 1.f, 0);
					if (ImGui::Selectable((name + "###name").c_str(), selected))
					{
						_apology_selected_preset = path;
						apply_preset(path);
					}
					ImGui::SetItemTooltip("%s\nПКМ — выбрать для операций с файлом", path.u8string().c_str());
					if (ImGui::IsItemClicked(ImGuiMouseButton_Right) || (hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)))
						_apology_selected_preset = path;
				}
				else
					ImGui::Dummy(ImVec2(0.f, 123.f));
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
	}
	ImGui::EndChild();
}

void reshade::runtime::draw_apology_settings()
{
	ImGui::SeparatorText("Управление");
	unsigned int overlay_key[4];
	std::copy(std::begin(_overlay_key_data), std::end(_overlay_key_data), overlay_key);
	ImGui::SetNextItemWidth(190.f);
	const bool captured = imgui::key_input_box("Клавиша меню ReShade", overlay_key, *this);
	same_line_for_button("Сбросить (Delete)");
	const bool reset_key = ImGui::Button("Сбросить (Delete)");
	if (reset_key || (captured && overlay_key[0] != 0 &&
		!std::equal(std::begin(overlay_key), std::end(overlay_key), _overlay_key_data)))
	{
		if (reset_key)
		{
			std::fill(std::begin(overlay_key), std::end(overlay_key), 0u);
			overlay_key[0] = default_overlay_key;
		}
		std::copy(std::begin(overlay_key), std::end(overlay_key), _overlay_key_data);
		ImGui::ClearActiveID();
		save_config();
		if (!ini_file::flush_cache(_config_path))
			_apology_status = "Не удалось сохранить клавишу в ReShade.ini.";
	}

	ImGui::SeparatorText("Оформление");
	int theme = std::clamp(_apology_theme + 1, 0, 5);
	int rgb = std::clamp(_apology_rgb + 1, 0, 2);
	bool changed = ImGui::Combo("Тема", &theme, themes, IM_ARRAYSIZE(themes));
	changed |= ImGui::Combo("RGB", &rgb, rgb_modes, IM_ARRAYSIZE(rgb_modes));
	_apology_theme = theme - 1;
	_apology_rgb = rgb - 1;
	if (_apology_theme == 4)
		changed |= ImGui::ColorEdit3("Акцент", _apology_custom, ImGuiColorEditFlags_NoInputs);
	if (changed)
		save_config();

	ImGui::SeparatorText("Обработка");
	ImGui::BeginDisabled(is_loading() || _is_in_preset_transition);
	bool reload = ImGui::Checkbox("Режим производительности · Performance Mode", &_performance_mode);
	ImGui::SetItemTooltip("Оптимизирует шейдеры и отключает редактирование параметров на лету.");
	reload |= ImGui::Checkbox("Пропускать отключённые эффекты", &_effect_load_skipping);
	ImGui::SetItemTooltip("SkipLoadingDisabledEffects");
	if (reload)
	{
		save_config();
		reload_effects();
	}
	if (ImGui::Checkbox("Автосохранение пресета", &_auto_save_preset))
		save_config();
	ImGui::EndDisabled();

	if (ImGui::CollapsingHeader("Пути к эффектам и текстурам"))
	{
		ImGui::TextUnformatted("Шейдеры");
		for (const auto &path : _effect_search_paths)
			ImGui::BulletText("%s", path.u8string().c_str());
		ImGui::TextUnformatted("Текстуры");
		for (const auto &path : _texture_search_paths)
			ImGui::BulletText("%s", path.u8string().c_str());
	}
}

#endif
