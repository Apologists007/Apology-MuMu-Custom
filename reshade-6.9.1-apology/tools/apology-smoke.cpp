#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <GL/gl.h>
#define VK_USE_PLATFORM_WIN32_KHR
#include <glad/vulkan.h>
#define ImTextureID ImU64
#include <imgui.h>
#include <imgui_internal.h>
#include "reshade.hpp"
#include "../res/fonts/forkawesome.h"
#include <filesystem>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <string>

static reshade::api::effect_runtime *runtime = nullptr;
static unsigned int overlay_frames = 0, openings = 0;
static bool on_open(reshade::api::effect_runtime *, bool open, reshade::api::input_source)
{
	if (open) ++openings;
	return false;
}
static HMODULE layer = nullptr;
static void on_runtime(reshade::api::effect_runtime *value) { runtime = value; }
static bool save_pressed = false;
static bool stock_overlay = false;
static bool restart = false, bind_focused = false, bind_sent = false;
static unsigned int bind_frame = 0;
static unsigned int test_key = VK_DELETE;
static std::filesystem::path stage_path;
static unsigned int save_frame = 0, import_step = 0, enter_frame = 0, current_frame = 0;
static bool selected_file = false;
static unsigned int application_step = 0, application_frame = 0;

static void test_preset_import(ImGuiContext &state, ImGuiWindow *window, ImGuiID preset_tab)
{
	if (restart || overlay_frames < save_frame + 8)
		return;
	if (import_step == 2)
	{
		if (application_step == 2)
			return;
		if (application_frame != 0)
		{
			if (current_frame < application_frame + 8)
				return;
			char active_path[4096] = {};
			runtime->get_current_preset_path(active_path);
			const auto expected = application_step == 0 ? "Smoke.ini" : "Imported.ini";
			if (std::filesystem::u8path(active_path).filename() == expected)
				++application_step;
			application_frame = 0;
			return;
		}
		for (auto *gallery : state.Windows)
			if (gallery->Active && std::string_view(gallery->Name).find("/##preset_gallery_") != std::string_view::npos)
			{
				const auto name = application_step == 0 ? "NeedsPack.ini" : "Imported.ini";
				const auto path = (stage_path / "Apology-Presets" / name).u8string();
				ImGui::Begin(gallery->Name);
				const auto old = gallery->IDStack.back();
				gallery->IDStack.back() = ImGui::GetID("##preset_cards");
				ImGui::PushID(path.c_str());
				state.NavNextActivateId = ImGui::GetID("##preview");
				ImGui::PopID();
				gallery->IDStack.back() = old;
				ImGui::End();
				state.NavNextActivateFlags = ImGuiActivateFlags_None;
				state.NavWindow = gallery;
				application_frame = current_frame;
				return;
			}
		return;
	}
	const char *const filename = import_step == 0 ? "NeedsPack.ini" : "Imported.ini";
	const auto destination = stage_path / "Apology-Presets" / filename;
	if (std::filesystem::exists(destination))
	{
		++import_step;
		selected_file = false;
		return;
	}
	for (auto *picker : state.Windows)
		if (picker->Active && std::string_view(picker->Name).find("/##files_") != std::string_view::npos)
		{
			if (!selected_file)
			{
				const std::string label = std::string(ICON_FK_FILE " ") + filename;
				ImGui::Begin(picker->Name);
				state.NavNextActivateId = ImGui::GetID(label.c_str());
				ImGui::End();
				state.NavNextActivateFlags = ImGuiActivateFlags_None;
				state.NavWindow = picker;
				enter_frame = current_frame + 3;
				selected_file = true;
			}
			return;
		}

	ImGui::Begin(window->Name);
	const ImGuiID old = window->IDStack.back();
	window->IDStack.back() = preset_tab;
	state.NavNextActivateId = ImGui::GetID("Импорт INI");
	window->IDStack.back() = old;
	state.NavNextActivateFlags = ImGuiActivateFlags_None;
	state.NavWindow = window;
	ImGui::End();
}
static void on_overlay(reshade::api::effect_runtime *)
{
	++overlay_frames;
	auto &state = *ImGui::GetIO().Ctx;
	for (auto *window : state.Windows)
	{
		if (!window->Active || std::string_view(window->Name) != "APOLOGY  /  ReShade###ApologyReShade")
			continue;
		for (int i = 0; i < state.TabBars.GetMapSize(); ++i)
		{
			const auto tab_bar = state.TabBars.TryGetMapData(i);
			if (tab_bar == nullptr || tab_bar->Tabs.Size != 3 || tab_bar->CurrFrameVisible != state.FrameCount)
				continue;
			if (save_pressed)
			{
				test_preset_import(state, window, tab_bar->Tabs[1].ID);
				return;
			}
			const bool change_key = !restart && !bind_sent;
			const ImGuiID tab = tab_bar->Tabs[change_key ? 2 : 1].ID;
			if (tab_bar->SelectedTabId != tab)
			{
				tab_bar->NextSelectedTabId = tab;
				return;
			}
			if (!change_key && !restart && openings < 2)
				return;
			ImGui::Begin(window->Name);
			const ImGuiID old = window->IDStack.back();
			window->IDStack.back() = tab;
			const ImGuiID item = ImGui::GetID(change_key ? "Клавиша меню ReShade" : "Сохранить");
			if (change_key && state.ActiveId == item)
				bind_focused = true;
			else
			{
				state.NavNextActivateId = item;
				state.NavNextActivateFlags = change_key ? ImGuiActivateFlags_PreferInput : ImGuiActivateFlags_None;
				state.NavWindow = window;
				save_pressed = !change_key;
				if (save_pressed)
					save_frame = overlay_frames;
			}
			window->IDStack.back() = old;
			ImGui::End();
			return;
		}
	}
}

static void fail(const char *what, int code)
{
	std::fprintf(stderr, "%s failed (%d)\n", what, code);
	std::exit(1);
}
#define REQUIRE(x) do { if (!(x)) fail(#x, GetLastError()); } while (false)
#define VK_REQUIRE(x) do { const auto result = (x); if (result != VK_SUCCESS) fail(#x, result); } while (false)

#include "motion-smoke.hpp"
static bool test_motion = false, test_empty = false;

static void frame_input(HWND hwnd, unsigned int frame)
{
	current_frame = frame;
	if (enter_frame && frame == enter_frame)
		PostMessageW(hwnd, WM_KEYDOWN, VK_RETURN, 1);
	if (enter_frame && frame == enter_frame + 1)
		PostMessageW(hwnd, WM_KEYUP, VK_RETURN, 0xc0000001);
	if (frame == 28)
		PostMessageW(hwnd, WM_KEYDOWN, test_key, 1);
	if (frame == 29)
		PostMessageW(hwnd, WM_KEYUP, test_key, 0xc0000001);
	if (bind_focused && !bind_sent)
	{
		bind_sent = true;
		bind_frame = frame;
	}
	if (bind_sent)
	{
		const unsigned int elapsed = frame - bind_frame;
		if (elapsed == 0 || elapsed == 12 || elapsed == 24)
			PostMessageW(hwnd, WM_KEYDOWN, VK_F10, 1);
		if (elapsed == 1 || elapsed == 13 || elapsed == 25)
			PostMessageW(hwnd, WM_KEYUP, VK_F10, 0xc0000001);
	}
	MSG message;
	while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
	{
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	Sleep(8);
}

static void test_effect()
{
	const auto technique = runtime->find_technique("Smoke.fx", "ApologySmoke");
	if (test_empty)
	{
		REQUIRE(!technique.handle && openings == 1 && overlay_frames > 0);
		std::puts("Empty preset skipped Smoke.fx and the overlay opened.");
		return;
	}
	REQUIRE(technique.handle != 0);
    if (stock_overlay)
    {
        REQUIRE(openings == 1 && overlay_frames > 0);
        REQUIRE(runtime->get_technique_state(technique));
        REQUIRE(!save_pressed && import_step == 0);
        std::puts("Stock overlay and effect verified without ReShade Extras");
        return;
    }
	std::printf("Overlay opened %u times, rebind field=%d, rebind sent=%d, save action=%d\n",
		openings, bind_focused, bind_sent, save_pressed);
	REQUIRE(openings == (restart ? 1u : 2u));
	REQUIRE(restart || bind_sent);
	REQUIRE(save_pressed);
	std::printf("Presets imported: %u, dependency and apply checks passed: %u\n", import_step, application_step);
	REQUIRE(restart || (import_step == 2 && application_step == 2));
	REQUIRE(runtime->get_technique_state(technique));
	std::printf("Native effect compiled and enabled. Overlay callbacks: %u, open events: %u\n", overlay_frames, openings);
}

static void opengl(HWND hwnd)
{
	const HDC dc = GetDC(hwnd);
	PIXELFORMATDESCRIPTOR descriptor = {};
	descriptor.nSize = sizeof(descriptor);
	descriptor.nVersion = 1;
	descriptor.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
	descriptor.iPixelType = PFD_TYPE_RGBA;
	descriptor.cColorBits = 32;
	descriptor.cDepthBits = 24;
	const int format = ChoosePixelFormat(dc, &descriptor);
	REQUIRE(format != 0 && SetPixelFormat(dc, format, &descriptor));
	const auto create = reinterpret_cast<decltype(&wglCreateContext)>(GetProcAddress(layer, "wglCreateContext"));
	const auto make_current = reinterpret_cast<decltype(&wglMakeCurrent)>(GetProcAddress(layer, "wglMakeCurrent"));
	const auto remove = reinterpret_cast<decltype(&wglDeleteContext)>(GetProcAddress(layer, "wglDeleteContext"));
	const auto present = reinterpret_cast<decltype(&SwapBuffers)>(GetProcAddress(layer, "wglSwapBuffers"));
	REQUIRE(create && make_current && remove && present);
	const HGLRC context = create(dc);
	REQUIRE(context != nullptr && make_current(dc, context));
	std::printf("OpenGL renderer: %s\n", glGetString(GL_RENDERER));
	for (unsigned int i = 0; i < 150; ++i)
	{
		frame_input(hwnd, i);
		glViewport(0, 0, 768, 560);
		glClearColor(.12f, .20f, .29f, 1.f);
		glClear(GL_COLOR_BUFFER_BIT);
		REQUIRE(present(dc));
	}
	REQUIRE(runtime != nullptr);
	test_effect();
	make_current(nullptr, nullptr);
	remove(context);
	ReleaseDC(hwnd, dc);
}

static void vulkan(HWND hwnd)
{
	const HMODULE loader = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	REQUIRE(loader != nullptr);
	const auto get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(loader, "vkGetInstanceProcAddr"));
	REQUIRE(get != nullptr);
	VkInstance instance = VK_NULL_HANDLE;
#define GLOBAL(name) const auto name = reinterpret_cast<PFN_vk##name>(get(nullptr, "vk" #name)); REQUIRE(name)
#define INSTANCE(name) const auto name = reinterpret_cast<PFN_vk##name>(get(instance, "vk" #name)); REQUIRE(name)
#define DEVICE(name) const auto name = reinterpret_cast<PFN_vk##name>(GetDeviceProcAddr(device, "vk" #name)); REQUIRE(name)

	GLOBAL(CreateInstance);
	const char *const extensions[] = { "VK_KHR_surface", "VK_KHR_win32_surface" };
	const char *const layers[] = { "VK_LAYER_apology_smoke" };
	VkApplicationInfo app{ VK_STRUCTURE_TYPE_APPLICATION_INFO };
	app.apiVersion = VK_API_VERSION_1_3;
	VkInstanceCreateInfo instance_info{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
	instance_info.pApplicationInfo = &app;
	instance_info.enabledExtensionCount = 2;
	instance_info.ppEnabledExtensionNames = extensions;
	instance_info.enabledLayerCount = 1;
	instance_info.ppEnabledLayerNames = layers;
	VK_REQUIRE(CreateInstance(&instance_info, nullptr, &instance));
	INSTANCE(DestroyInstance);
	INSTANCE(CreateWin32SurfaceKHR);
	INSTANCE(DestroySurfaceKHR);
	INSTANCE(EnumeratePhysicalDevices);
	INSTANCE(GetPhysicalDeviceProperties);
	INSTANCE(GetPhysicalDeviceQueueFamilyProperties);
	INSTANCE(GetPhysicalDeviceSurfaceSupportKHR);
	INSTANCE(GetPhysicalDeviceSurfaceCapabilitiesKHR);
	INSTANCE(GetPhysicalDeviceSurfaceFormatsKHR);
	INSTANCE(CreateDevice);
	INSTANCE(GetDeviceProcAddr);

	VkWin32SurfaceCreateInfoKHR win32{ VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR };
	win32.hinstance = GetModuleHandleW(nullptr);
	win32.hwnd = hwnd;
	VkSurfaceKHR surface;
	VK_REQUIRE(CreateWin32SurfaceKHR(instance, &win32, nullptr, &surface));

	uint32_t count = 0;
	VK_REQUIRE(EnumeratePhysicalDevices(instance, &count, nullptr));
	std::vector<VkPhysicalDevice> physical_devices(count);
	VK_REQUIRE(EnumeratePhysicalDevices(instance, &count, physical_devices.data()));
	VkPhysicalDevice physical = VK_NULL_HANDLE;
	uint32_t family = 0;
	for (const auto candidate : physical_devices)
	{
		GetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
		std::vector<VkQueueFamilyProperties> props(count);
		GetPhysicalDeviceQueueFamilyProperties(candidate, &count, props.data());
		for (uint32_t i = 0; i < count; ++i)
		{
			VkBool32 supported = VK_FALSE;
			VK_REQUIRE(GetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &supported));
			if (supported && (props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT))
			{
				physical = candidate;
				family = i;
				break;
			}
		}
		if (physical != VK_NULL_HANDLE)
			break;
	}
	REQUIRE(physical != VK_NULL_HANDLE);
	VkPhysicalDeviceProperties properties{};
	GetPhysicalDeviceProperties(physical, &properties);
	std::printf("Vulkan renderer: %s\n", properties.deviceName);

	const float priority = 1.f;
	VkDeviceQueueCreateInfo queue_info{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
	queue_info.queueFamilyIndex = family;
	queue_info.queueCount = 1;
	queue_info.pQueuePriorities = &priority;
	const char *const swapchain_ext[] = { "VK_KHR_swapchain" };
	VkDeviceCreateInfo device_info{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
	device_info.queueCreateInfoCount = 1;
	device_info.pQueueCreateInfos = &queue_info;
	device_info.enabledExtensionCount = 1;
	device_info.ppEnabledExtensionNames = swapchain_ext;
	VkDevice device;
	VK_REQUIRE(CreateDevice(physical, &device_info, nullptr, &device));
	DEVICE(DestroyDevice);
	DEVICE(GetDeviceQueue);
	DEVICE(DeviceWaitIdle);
	DEVICE(CreateSwapchainKHR);
	DEVICE(DestroySwapchainKHR);
	DEVICE(GetSwapchainImagesKHR);
	DEVICE(AcquireNextImageKHR);
	DEVICE(QueueSubmit);
	DEVICE(QueuePresentKHR);
	DEVICE(CreateCommandPool);
	DEVICE(DestroyCommandPool);
	DEVICE(AllocateCommandBuffers);
	DEVICE(BeginCommandBuffer);
	DEVICE(EndCommandBuffer);
	DEVICE(CmdPipelineBarrier);
	DEVICE(CmdClearColorImage);
	DEVICE(CreateSemaphore);
	DEVICE(DestroySemaphore);
	VkQueue queue;
	GetDeviceQueue(device, family, 0, &queue);
	const auto run_swapchain = [&](unsigned frames) {
		VkSurfaceCapabilitiesKHR caps;
		VK_REQUIRE(GetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps));
		VK_REQUIRE(GetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr));
		std::vector<VkSurfaceFormatKHR> formats(count);
		VK_REQUIRE(GetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data()));
		REQUIRE(count != 0);
		VkSurfaceFormatKHR format = formats[0];
		for (const auto &value : formats)
			if (value.format == VK_FORMAT_B8G8R8A8_UNORM)
				format = value;
		VkSwapchainCreateInfoKHR swap_info{ VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
		swap_info.surface = surface;
		swap_info.minImageCount = caps.minImageCount;
		swap_info.imageFormat = format.format;
		swap_info.imageColorSpace = format.colorSpace;
		swap_info.imageExtent = caps.currentExtent;
		swap_info.imageArrayLayers = 1;
		swap_info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
		swap_info.preTransform = caps.currentTransform;
		swap_info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
		swap_info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
		swap_info.clipped = VK_TRUE;
		VkSwapchainKHR swapchain;
		VK_REQUIRE(CreateSwapchainKHR(device, &swap_info, nullptr, &swapchain));
		VK_REQUIRE(GetSwapchainImagesKHR(device, swapchain, &count, nullptr));
		std::vector<VkImage> images(count);
		VK_REQUIRE(GetSwapchainImagesKHR(device, swapchain, &count, images.data()));
		VkCommandPoolCreateInfo pool_info{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
		pool_info.queueFamilyIndex = family;
		VkCommandPool pool;
		VK_REQUIRE(CreateCommandPool(device, &pool_info, nullptr, &pool));
		VkCommandBufferAllocateInfo allocate{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
		allocate.commandPool = pool;
		allocate.commandBufferCount = count;
		std::vector<VkCommandBuffer> commands(count);
		VK_REQUIRE(AllocateCommandBuffers(device, &allocate, commands.data()));
		for (uint32_t i = 0; i < count; ++i)
		{
			const auto command = commands[i];
			VkCommandBufferBeginInfo begin{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
			VK_REQUIRE(BeginCommandBuffer(command, &begin));
			VkImageMemoryBarrier barrier{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
			barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.image = images[i];
			barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
			CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
				0, 0, nullptr, 0, nullptr, 1, &barrier);
			VkClearColorValue color = { .12f, .20f, .29f, 1.f };
			CmdClearColorImage(command, images[i], barrier.newLayout, &color, 1, &barrier.subresourceRange);
			barrier.oldLayout = barrier.newLayout;
			barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			barrier.dstAccessMask = 0;
			CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
				0, 0, nullptr, 0, nullptr, 1, &barrier);
			VK_REQUIRE(EndCommandBuffer(command));
		}
		VkSemaphoreCreateInfo sem_info{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
		VkSemaphore acquired, rendered;
		VK_REQUIRE(CreateSemaphore(device, &sem_info, nullptr, &acquired));
		VK_REQUIRE(CreateSemaphore(device, &sem_info, nullptr, &rendered));
		for (unsigned int frame = 0; frame < frames; ++frame)
		{
			if (!test_motion) frame_input(hwnd, frame);
			else Sleep(22); // Keep this isolated GPU test paced even on high-refresh displays.
			uint32_t image_index;
			VK_REQUIRE(AcquireNextImageKHR(device, swapchain, UINT64_MAX, acquired, VK_NULL_HANDLE, &image_index));
			const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			VkSubmitInfo submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
			submit.waitSemaphoreCount = 1;
			submit.pWaitSemaphores = &acquired;
			submit.pWaitDstStageMask = &stage;
			submit.commandBufferCount = 1;
			submit.pCommandBuffers = &commands[image_index];
			submit.signalSemaphoreCount = 1;
			submit.pSignalSemaphores = &rendered;
			VK_REQUIRE(QueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
			VkPresentInfoKHR present{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
			present.waitSemaphoreCount = 1;
			present.pWaitSemaphores = &rendered;
			present.swapchainCount = 1;
			present.pSwapchains = &swapchain;
			present.pImageIndices = &image_index;
			const auto result = QueuePresentKHR(queue, &present);
			if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) fail("QueuePresentKHR", result);
			VK_REQUIRE(DeviceWaitIdle(device));
			if (test_motion) motion_test::verify();
		}
		REQUIRE(runtime != nullptr);
		if (!test_motion) test_effect();
		DestroySemaphore(device, rendered, nullptr);
		DestroySemaphore(device, acquired, nullptr);
		DestroyCommandPool(device, pool, nullptr);
		DestroySwapchainKHR(device, swapchain, nullptr);
	};
	run_swapchain(test_motion ? motion_test::total : 150);
	if (test_motion)
	{
		// Resize only our non-activating, off-screen test window.
		for (const auto extent : { VkExtent2D{1280,720}, VkExtent2D{1920,1080} })
		{
			motion_test::begin_resize(extent.width,extent.height);
			REQUIRE(SetWindowPos(hwnd, nullptr, 0, 0, extent.width, extent.height,
				SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOZORDER));
			run_swapchain(64);
			motion_test::end_resize();
		}
		motion_test::finish();
	}
	DestroyDevice(device, nullptr);
	DestroySurfaceKHR(instance, surface, nullptr);
	DestroyInstance(instance, nullptr);
}

static LONG WINAPI report_crash(EXCEPTION_POINTERS *exception)
{
    auto context = *exception->ContextRecord;
    std::fprintf(stderr, "Unhandled 0x%08lx\n", exception->ExceptionRecord->ExceptionCode);
    for (int frame = 0; frame < 12 && context.Rip; ++frame) {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(reinterpret_cast<void *>(context.Rip), &region, sizeof(region))) break;
        wchar_t module[MAX_PATH]{};
        GetModuleFileNameW(static_cast<HMODULE>(region.AllocationBase), module, MAX_PATH);
        std::fprintf(stderr, "%ls+0x%llx\n", module, context.Rip - reinterpret_cast<DWORD64>(region.AllocationBase));
        DWORD64 base = 0, establisher = 0;
        void *data = nullptr;
        if (const auto function = RtlLookupFunctionEntry(context.Rip, &base, nullptr))
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, function, &context, &data, &establisher, nullptr);
        else {
            context.Rip = *reinterpret_cast<const DWORD64 *>(context.Rsp);
            context.Rsp += sizeof(DWORD64);
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

int wmain(int argc, wchar_t **argv)
{
	SetUnhandledExceptionFilter(report_crash);
	if (argc != 3 && argc != 4) return 2;
	stock_overlay = argc == 4 && wcscmp(argv[3], L"stock") == 0;
	test_motion = argc == 4 && wcscmp(argv[3], L"motion") == 0;
	test_empty = argc == 4 && wcscmp(argv[3], L"empty") == 0;
	stock_overlay |= test_empty;
	restart = argc == 4 && !stock_overlay && !test_motion;
	test_key = restart ? VK_F10 : VK_DELETE;
	stage_path = std::filesystem::path(argv[1]).parent_path();
	layer = LoadLibraryW(argv[1]);
	REQUIRE(layer != nullptr);
	const auto module = GetModuleHandleW(nullptr);
	REQUIRE(reshade::register_addon(module, layer));
	reshade::register_event<reshade::addon_event::init_effect_runtime>(on_runtime);
	if (test_motion) reshade::register_event<reshade::addon_event::reshade_present>(motion_test::record);
	reshade::register_event<reshade::addon_event::reshade_overlay>(on_overlay);
	reshade::register_event<reshade::addon_event::reshade_open_overlay>(on_open);
	WNDCLASSW wc{};
	wc.style = CS_OWNDC;
	wc.hInstance = module;
	wc.lpszClassName = L"ApologyGraphicsSmoke";
	wc.lpfnWndProc = DefWindowProcW;
	REQUIRE(RegisterClassW(&wc) != 0);
	const HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"Apology isolated test",
		WS_POPUP, -10000, -10000, test_motion ? motion_test::width : 768,
		test_motion ? motion_test::height : 560, nullptr, nullptr, module, nullptr);
	REQUIRE(hwnd != nullptr);
	ShowWindow(hwnd, SW_SHOWNOACTIVATE);
	if (wcscmp(argv[2], L"vulkan") == 0)
		vulkan(hwnd);
	else
		opengl(hwnd);
	reshade::unregister_addon(module, layer);
	DestroyWindow(hwnd);
	std::puts("Graphics smoke OK");
}
