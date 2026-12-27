#pragma once

#include <glad/vulkan.h>
#include <memory>
#include <vector>

namespace reshade::api { struct swapchain; }

namespace reshade::vulkan
{
    class device_impl;
    class command_queue_impl;

    class apology_frame_generation
    {
    public:
        static std::shared_ptr<apology_frame_generation> prepare(device_impl *device,
            const VkSwapchainCreateInfoKHR &info, HWND window, const std::vector<VkImage> &images);
        ~apology_frame_generation();
        static void report_original(VkResult result);

        // Returns true when this function already submitted the application's present.
        bool present(command_queue_impl *queue, const VkPresentInfoKHR &info,
            api::swapchain *swapchain, VkResult &result);

    private:
        struct resources;
        apology_frame_generation(device_impl *device, const VkSwapchainCreateInfoKHR &info,
            HWND window, const std::vector<VkImage> &images);
        bool initialize(command_queue_impl *queue);

        device_impl *_device;
        VkFormat _format;
        VkExtent2D _extent;
        VkPresentModeKHR _mode;
        HWND _window;
        const std::vector<VkImage> &_images;
        std::unique_ptr<resources> _resources;
        int64_t _last_present = 0;
        bool _has_history = false;
        bool _failed = false;
        bool _reported_pair = false;
        bool _reported_unsupported = false;
    };
}
