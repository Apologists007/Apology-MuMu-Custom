#include <windows.h>
#include <sddl.h>
#include <glad/vulkan.h>
#include <algorithm>
#include <cstdio>
#include <vector>

static bool use_medium_integrity()
{
	HANDLE token = nullptr;
	PSID medium = nullptr;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_DEFAULT | TOKEN_QUERY, &token))
		return false;
	const bool ready = ConvertStringSidToSidW(L"S-1-16-8192", &medium);
	TOKEN_MANDATORY_LABEL label{{ medium, SE_GROUP_INTEGRITY }};
	const bool changed = ready && SetTokenInformation(token, TokenIntegrityLevel, &label,
		sizeof(label) + GetLengthSid(medium));
	if (medium != nullptr)
		LocalFree(medium);
	CloseHandle(token);
	return changed;
}

int wmain(int argc, wchar_t **argv)
{
	if (argc != 2 || !use_medium_integrity())
		return 1;
	const HMODULE loader = LoadLibraryW(argv[1]);
	if (loader == nullptr)
		return 2;
	const auto gpa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(loader, "vkGetInstanceProcAddr"));
	const auto create = reinterpret_cast<PFN_vkCreateInstance>(gpa(nullptr, "vkCreateInstance"));
	const char *layer = "VK_LAYER_apology_gpu_test";
	const VkApplicationInfo app { VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "Apology GPU test", 1, nullptr, 0, VK_API_VERSION_1_1 };
	const char *instance_extensions[] { VK_KHR_SURFACE_EXTENSION_NAME, "VK_KHR_win32_surface" };
	const VkInstanceCreateInfo config { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app, 1, &layer, 2, instance_extensions };
	VkInstance instance = VK_NULL_HANDLE;
	if (const VkResult result = create(&config, nullptr, &instance); result != VK_SUCCESS)
	{
		std::fprintf(stderr, "CreateInstance: %d\n", result);
		return 3;
	}
	const auto destroy = reinterpret_cast<PFN_vkDestroyInstance>(gpa(instance, "vkDestroyInstance"));
	const auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(gpa(instance, "vkEnumeratePhysicalDevices"));
	const auto groups = reinterpret_cast<PFN_vkEnumeratePhysicalDeviceGroups>(gpa(instance, "vkEnumeratePhysicalDeviceGroups"));
	const auto props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(gpa(instance, "vkGetPhysicalDeviceProperties"));
	const int status = [&] {
		uint32_t count = 0;
		if (enumerate(instance, &count, nullptr) != VK_SUCCESS || count == 0)
			return 4;
		if (count > 1)
		{
			uint32_t one = 1;
			VkPhysicalDevice first = VK_NULL_HANDLE;
			if (enumerate(instance, &one, &first) != VK_INCOMPLETE || one != 1 || first == VK_NULL_HANDLE)
				return 5;
		}
		std::vector<VkPhysicalDevice> devices(count);
		if (enumerate(instance, &count, devices.data()) != VK_SUCCESS)
			return 6;
		for (const auto device : devices)
		{
			VkPhysicalDeviceProperties info{};
			props(device, &info);
			std::printf("device %04x %s\n", info.vendorID, info.deviceName);
		}
		uint32_t group_count = 0;
		if (groups == nullptr || groups(instance, &group_count, nullptr) != VK_SUCCESS || group_count == 0)
			return 7;
		std::vector<VkPhysicalDeviceGroupProperties> list(group_count, { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GROUP_PROPERTIES });
		if (groups(instance, &group_count, list.data()) != VK_SUCCESS)
			return 8;
		for (const auto &group : list)
			for (uint32_t i = 0; i < group.physicalDeviceCount; ++i)
			{
				VkPhysicalDeviceProperties info{};
				props(group.physicalDevices[i], &info);
				std::printf("group %04x %s\n", info.vendorID, info.deviceName);
			}
		// The Intel fallback test exercises enumeration. Some Intel drivers do
		// not expose all features used by the ReShade device hook in this test.
		VkPhysicalDeviceProperties selected{};
		props(devices.front(), &selected);
		if (selected.vendorID != 0x10de)
			return 0;
		const auto queue_properties = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
			gpa(instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
		uint32_t family_count = 0;
		queue_properties(devices.front(), &family_count, nullptr);
		std::vector<VkQueueFamilyProperties> families(family_count);
		queue_properties(devices.front(), &family_count, families.data());
		const auto graphics = std::find_if(families.begin(), families.end(), [](const VkQueueFamilyProperties &family) {
			return family.queueCount > 0 && (family.queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0;
		});
		if (graphics == families.end())
			return 9;
		const float priority = 1.0f;
		const VkDeviceQueueCreateInfo queue { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0,
			static_cast<uint32_t>(graphics - families.begin()), 1, &priority };
		const char *swapchain = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
		const VkDeviceCreateInfo device_config { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &queue, 0, nullptr, 1, &swapchain };
		VkDevice device = VK_NULL_HANDLE;
		const auto create_device = reinterpret_cast<PFN_vkCreateDevice>(gpa(instance, "vkCreateDevice"));
		if (const VkResult result = create_device(devices.front(), &device_config, nullptr, &device); result != VK_SUCCESS)
		{
			std::fprintf(stderr, "CreateDevice: %d\n", result);
			return 10;
		}
		const auto device_gpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gpa(instance, "vkGetDeviceProcAddr"));
		const auto destroy_device = reinterpret_cast<PFN_vkDestroyDevice>(device_gpa(device, "vkDestroyDevice"));
		destroy_device(device, nullptr);
		std::puts("NVIDIA logical device created");
		return 0;
	}();
	destroy(instance, nullptr);
	return status;
}
