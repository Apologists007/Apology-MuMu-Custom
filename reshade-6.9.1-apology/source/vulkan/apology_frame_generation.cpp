#include "apology_frame_generation.hpp"
#include "apology_rights.hpp"
#include "apology_frame_generation_control.hpp"
#include "vulkan_hooks.hpp"
#include "vulkan_impl_device.hpp"
#include "vulkan_impl_command_queue.hpp"
#include "dll_log.hpp"
#include "runtime_manager.hpp"
#include <algorithm>
#include <array>
#include <mutex>

struct ghostframe_core;
extern "C" {
    ghostframe_core *apology_ghostframe_create(VkDevice device, PFN_vkGetDeviceProcAddr get_device_proc_addr,
        const VkPhysicalDeviceMemoryProperties *memory, uint32_t float_filter, VkFormat format,
        uint32_t width, uint32_t height, char *error, size_t error_capacity);
    void apology_ghostframe_record(const ghostframe_core *core, VkCommandBuffer command, VkImage source, VkImage generated, const float *reticle);
    void apology_ghostframe_commit(ghostframe_core *core, uint32_t generated);
    void apology_ghostframe_destroy(ghostframe_core *core);
}

namespace
{
    apology_fg::control *session()
    {
        static const auto control = apology_fg::open_control(GetCurrentProcessId(), true);
        return control.get();
    }

    int64_t counter()
    {
        LARGE_INTEGER ticks;
        QueryPerformanceCounter(&ticks);
        return ticks.QuadPart;
    }

    int64_t frequency()
    {
        static const int64_t result = [] {
            LARGE_INTEGER ticks;
            QueryPerformanceFrequency(&ticks);
            return ticks.QuadPart;
        }();
        return result;
    }

    unsigned refresh_rate(HWND window)
    {
        MONITORINFOEXW monitor{};
        monitor.cbSize = sizeof(monitor);
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor) &&
            EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode) &&
            mode.dmDisplayFrequency >= 50 && mode.dmDisplayFrequency <= 400)
            return mode.dmDisplayFrequency;
        return 0;
    }

    DWORD ticks_to_us(int64_t ticks)
    {
        return static_cast<DWORD>((std::clamp)(ticks * 1000000 / frequency(), int64_t{0}, int64_t{1000000}));
    }

    std::array<float, 4> canvas_geometry(HWND window, VkExtent2D extent)
    {
        RECT client{};
        if (!GetClientRect(window, &client) || IsRectEmpty(&client))
            return {extent.width * .5f, extent.height * .5f, 1.f, 1.f};
        const float scale_x = float(extent.width) / (client.right - client.left);
        const float scale_y = float(extent.height) / (client.bottom - client.top);
        for (HWND canvas = window; canvas; canvas = GetAncestor(canvas, GA_PARENT)) {
            wchar_t name[32]{};
            if (!GetClassNameW(canvas, name, 32) || _wcsicmp(name, L"EtherealCanvas"))
                continue;
            RECT surface{};
            if (GetClientRect(canvas, &surface) && !IsRectEmpty(&surface)) {
                POINT centre{(surface.left + surface.right) / 2, (surface.top + surface.bottom) / 2};
                MapWindowPoints(canvas, window, &centre, 1);
                if (PtInRect(&client, centre))
                    return {centre.x * scale_x, centre.y * scale_y, scale_x, scale_y};
            }
            break;
        }
        return {extent.width * .5f, extent.height * .5f, scale_x, scale_y};
    }

    bool present_succeeded(VkResult result)
    {
        return result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR;
    }

    const VkBaseInStructure *unsupported_present(const VkPresentInfoKHR &info, bool &has_present_fence)
    {
        for (auto *entry = static_cast<const VkBaseInStructure *>(info.pNext); entry; entry = entry->pNext) {
            // The KHR and EXT forms have the same structure type and layout.
            if (entry->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR)
                has_present_fence = true;
            else if (entry->sType != VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR)
                return entry;
        }
        return nullptr;
    }

    bool present_was_enqueued(VkResult result)
    {
        return present_succeeded(result) || result == VK_ERROR_OUT_OF_DATE_KHR ||
            result == VK_ERROR_SURFACE_LOST_KHR || result == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT;
    }
}

namespace reshade::vulkan
{
    struct apology_frame_generation::resources
    {
        struct submission
        {
            VkCommandBuffer command = VK_NULL_HANDLE;
            VkFence fence = VK_NULL_HANDLE;
            VkSemaphore acquired = VK_NULL_HANDLE;
            bool in_flight = false;
            bool timed = false;
        };

        device_impl *device;
        command_queue_impl *queue;
        VkCommandPool pool = VK_NULL_HANDLE;
        VkFence synthetic_present_fence = VK_NULL_HANDLE;
        bool synthetic_present_pending = false;
        std::array<submission, 3> submissions{};
        std::vector<VkSemaphore> present_ready;
        static constexpr uint32_t max_input_waits = 32;
        std::array<VkSemaphore, max_input_waits + 1> waits{};
        std::array<VkPipelineStageFlags, max_input_waits + 1> stages{};
        ghostframe_core *core = nullptr;
        VkQueryPool timestamps = VK_NULL_HANDLE;
        uint64_t timestamp_frequency = 0;
        uint64_t timestamp_mask = 0;
        int pending_synthetic = -1;
        double gpu_estimate_us = 0;
        int64_t last_gpu_sample = 0;
        int64_t last_actual_present = 0;
        int64_t last_original_present = 0;
        uint32_t active_source_rate = 0;
        std::array<float, 4> canvas{};
        HANDLE timer = nullptr;
        unsigned refresh = 0;
        size_t next_submission = 0;
        double source_interval = 0;
        double spare_slots = 0;
        int64_t next_source = 0;
        apology_fg::mode mode = apology_fg::mode::off;
        bool submitted = false;

        resources(device_impl *device, command_queue_impl *queue, size_t image_count) :
            device(device), queue(queue), present_ready(image_count, VK_NULL_HANDLE)
        {
            stages.fill(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
        }

        ~resources()
        {
            if (submitted) {
                const std::lock_guard lock(queue->_mutex);
                queue->wait_idle();
                if (synthetic_present_pending)
                    device->_dispatch_table.WaitForFences(device->_orig, 1, &synthetic_present_fence, VK_TRUE, UINT64_MAX);
            }
            const auto &vk = device->_dispatch_table;
            if (synthetic_present_fence != VK_NULL_HANDLE)
                vk.DestroyFence(device->_orig, synthetic_present_fence, nullptr);
            for (const auto &submission : submissions) {
                vk.DestroyFence(device->_orig, submission.fence, nullptr);
                vk.DestroySemaphore(device->_orig, submission.acquired, nullptr);
            }
            for (const auto semaphore : present_ready)
                vk.DestroySemaphore(device->_orig, semaphore, nullptr);
            vk.DestroyQueryPool(device->_orig, timestamps, nullptr);
            vk.DestroyCommandPool(device->_orig, pool, nullptr);
            apology_ghostframe_destroy(core);
            if (timer)
                CloseHandle(timer);
        }

        void wait_until(int64_t target) const
        {
            const auto remaining = target - counter();
            if (remaining <= 0)
                return;
            LARGE_INTEGER due;
            due.QuadPart = -(std::max)(int64_t{1}, remaining * 10000000 / frequency());
            const auto timeout = static_cast<DWORD>((remaining * 1000 + frequency() - 1) / frequency() + 2);
            if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
                WaitForSingleObject(timer, timeout);
        }

        void reset_pacing()
        {
            source_interval = 0;
            spare_slots = 0;
            next_source = 0;
        }

        int64_t pace_source(int64_t now, int64_t period)
        {
            if (next_source > now)
                wait_until(next_source);
            const int64_t paced = counter();
            // Keep the phase through small timer overshoots and rebase only if
            // the application fell behind. Avoid drifting below half refresh.
            if (!next_source || paced - next_source > period / 2)
                next_source = paced;
            next_source += period;
            return paced;
        }

        void observe_source(int64_t elapsed)
        {
            source_interval = source_interval > 0 ? source_interval * 0.875 + elapsed * 0.125 : static_cast<double>(elapsed);
        }

        double available_slots(int64_t display_period) const
        {
            const double available = source_interval / display_period - 1.0;
            // Give a source near exactly half refresh a full slot despite small frame-time jitter.
            return available >= 0.96 ? 1.0 : (std::max)(0.0, available);
        }

        bool ready(size_t index, apology_fg::control *control)
        {
            auto &slot = submissions[index];
            const auto &vk = device->_dispatch_table;
            if (slot.in_flight && vk.GetFenceStatus(device->_orig, slot.fence) != VK_SUCCESS)
                return false;
            if (slot.timed) {
                uint64_t stamps[2]{};
                // The submit fence is complete. Never ask the driver to wait for a query.
                if (vk.GetQueryPoolResults(device->_orig, timestamps, uint32_t(index * 2), 2,
                    sizeof(stamps), stamps, sizeof(stamps[0]), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
                    const double us = double((stamps[1] - stamps[0]) & timestamp_mask) * 1000000.0 / timestamp_frequency;
                    gpu_estimate_us = gpu_estimate_us > 0 ? gpu_estimate_us * .75 + us * .25 : us;
                    last_gpu_sample = counter();
                    control->set_gpu_us(static_cast<DWORD>((std::clamp)(us, 1.0, 1000000.0)));
                }
                slot.timed = false;
            }
            slot.in_flight = false;
            if (pending_synthetic == static_cast<int>(index))
                pending_synthetic = -1;
            return true;
        }

        void record_present(apology_fg::control *control, bool original)
        {
            const auto now = counter();
            if (last_actual_present)
                control->set_present_interval_us(ticks_to_us(now - last_actual_present));
            last_actual_present = now;
            if (original) {
                if (last_original_present)
                    control->set_original_interval_us(ticks_to_us(now - last_original_present));
                last_original_present = now;
            }
        }

        bool use_slot(double available)
        {
            spare_slots += available;
            if (spare_slots < 1.0)
                return false;
            spare_slots -= 1.0;
            return true;
        }
    };

    apology_frame_generation::apology_frame_generation(device_impl *device,
        const VkSwapchainCreateInfoKHR &info, HWND window, const std::vector<VkImage> &images) :
        _device(device), _format(info.imageFormat), _extent(info.imageExtent), _mode(info.presentMode),
        _window(window), _images(images) {}

    apology_frame_generation::~apology_frame_generation() = default;

    std::shared_ptr<apology_frame_generation> apology_frame_generation::prepare(device_impl *device,
        const VkSwapchainCreateInfoKHR &info, HWND window, const std::vector<VkImage> &images)
    {
        constexpr auto usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (!apology_rights::allows(::apology::licensing::Feature::frame_generation) ||
            (info.imageUsage & usage) != usage || info.imageArrayLayers != 1 || images.size() < 3 ||
            (info.flags & VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR) != 0 ||
            info.imageColorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR ||
            (info.imageFormat != VK_FORMAT_B8G8R8A8_UNORM && info.imageFormat != VK_FORMAT_R8G8B8A8_UNORM) ||
            (info.presentMode != VK_PRESENT_MODE_FIFO_KHR && info.presentMode != VK_PRESENT_MODE_IMMEDIATE_KHR) ||
            info.imageExtent.width < 320 || info.imageExtent.height < 240 ||
            !session())
            return nullptr;

        return std::shared_ptr<apology_frame_generation>(new apology_frame_generation(device, info, window, images));
    }

    bool apology_frame_generation::initialize(command_queue_impl *queue)
    {
        auto state = std::make_unique<resources>(_device, queue, _images.size());
        state->refresh = refresh_rate(_window);
        state->canvas = canvas_geometry(_window, _extent);
        state->timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
            TIMER_MODIFY_STATE | SYNCHRONIZE);

        const auto &vk = _device->_dispatch_table;
        const VkDevice device = _device->_orig;
        VkCommandPoolCreateInfo pool { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
        pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool.queueFamilyIndex = queue->family_index();
        if (vk.CreateCommandPool(device, &pool, nullptr, &state->pool) != VK_SUCCESS)
            return false;

        std::array<VkCommandBuffer, 3> commands{};
        VkCommandBufferAllocateInfo allocation { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        allocation.commandPool = state->pool;
        allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocation.commandBufferCount = static_cast<uint32_t>(commands.size());
        if (vk.AllocateCommandBuffers(device, &allocation, commands.data()) != VK_SUCCESS)
            return false;

        const VkFenceCreateInfo fence { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        const VkSemaphoreCreateInfo semaphore { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        for (size_t i = 0; i < commands.size(); ++i) {
            auto &submission = state->submissions[i];
            submission.command = commands[i];
            // Same downstream allocation and loader dispatch setup as ReShade's immediate command lists.
            *reinterpret_cast<void **>(submission.command) = *reinterpret_cast<void **>(device);
            if (vk.CreateFence(device, &fence, nullptr, &submission.fence) != VK_SUCCESS ||
                vk.CreateSemaphore(device, &semaphore, nullptr, &submission.acquired) != VK_SUCCESS)
                return false;
        }
        for (auto &ready : state->present_ready)
            if (vk.CreateSemaphore(device, &semaphore, nullptr, &ready) != VK_SUCCESS)
                return false;

        const uint32_t bits = queue->timestamp_valid_bits();
        state->timestamp_frequency = queue->get_timestamp_frequency();
        if (bits && state->timestamp_frequency) {
            state->timestamp_mask = bits >= 64 ? UINT64_MAX : (uint64_t{1} << bits) - 1;
            VkQueryPoolCreateInfo queries { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
            queries.queryType = VK_QUERY_TYPE_TIMESTAMP;
            queries.queryCount = uint32_t(state->submissions.size()) * 2;
            if (vk.CreateQueryPool(device, &queries, nullptr, &state->timestamps) != VK_SUCCESS)
                state->timestamps = VK_NULL_HANDLE;
        }

        VkPhysicalDeviceMemoryProperties memory{};
        vk.GetPhysicalDeviceMemoryProperties(_device->_physical_device, &memory);
        VkFormatProperties luma_properties{};
        vk.GetPhysicalDeviceFormatProperties(_device->_physical_device, VK_FORMAT_R32_SFLOAT, &luma_properties);
        const bool linear_luma = (luma_properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
        char error[192]{};
        state->core = apology_ghostframe_create(device, vk.GetDeviceProcAddr, &memory, linear_luma,
            _format, _extent.width, _extent.height, error, sizeof(error));
        if (!state->core) {
            log::message(log::level::warning, "Apology Frame Generation: Ghostframe initialization failed (%s).", error);
            return false;
        }
        log::message(log::level::info, "Apology Frame Generation: 2x initialized at %ux%u, %u Hz (%s).",
            _extent.width, _extent.height, state->refresh, _mode == VK_PRESENT_MODE_FIFO_KHR ? "FIFO" : "IMMEDIATE");
        _resources = std::move(state);
        return true;
    }

    void apology_frame_generation::report_original(VkResult result)
    {
        if (!apology_rights::allows(::apology::licensing::Feature::frame_generation))
            return;
        auto *const control = session();
        if (control->enabled() && present_succeeded(result)) {
            control->add_original();
            if (_resources)
                _resources->record_present(control, true);
        }
    }

    bool apology_frame_generation::present(command_queue_impl *queue, const VkPresentInfoKHR &info,
        api::swapchain *swapchain, VkResult &result)
    {
        auto *const control = session();
        const auto pause = [&](apology_fg::status status) {
            _last_present = 0;
            _has_history = false;
            if (_resources) {
                _resources->reset_pacing();
                _resources->last_actual_present = 0;
                _resources->last_original_present = 0;
            }
            control->set_status(status);
            return false;
        };

        if (!apology_rights::allows(::apology::licensing::Feature::frame_generation))
            return pause(apology_fg::status::waiting);

        const auto selected = control->selected_mode();
        if (selected == apology_fg::mode::off)
            return pause(apology_fg::status::waiting);
        if (_failed)
            return pause(apology_fg::status::initialization_failed);
        if (effect_runtime_overlay_visible(swapchain))
            return pause(apology_fg::status::overlay);
        const HWND root = GetAncestor(_window, GA_ROOTOWNER);
        if (!root || IsIconic(root) || root != GetAncestor(GetForegroundWindow(), GA_ROOTOWNER))
            return pause(apology_fg::status::inactive_window);

        if ((queue->get_type() & api::command_queue_type::compute) == 0 ||
            (_resources && _resources->queue != queue)) {
            if (!_reported_unsupported) {
                _reported_unsupported = true;
                log::message(log::level::warning, "Apology Frame Generation: unsupported presentation queue (family %u, type %u, primary family %u).",
                    queue->family_index(), static_cast<unsigned>(queue->get_type()), _device->_primary_graphics_queue_family_index);
            }
            return pause(apology_fg::status::unsupported_queue);
        }
        if (info.waitSemaphoreCount > resources::max_input_waits)
            return pause(apology_fg::status::unsupported_present);
        bool has_present_fence = false;
        if (const auto *entry = unsupported_present(info, has_present_fence)) {
            if (!_reported_unsupported) {
                _reported_unsupported = true;
                log::message(log::level::warning, "Apology Frame Generation: unsupported presentation metadata (%d).", static_cast<int>(entry->sType));
            }
            return pause(apology_fg::status::unsupported_present);
        }

        if (!_resources) {
            if (!initialize(queue)) {
                _failed = true;
                log::message(log::level::warning, "Apology Frame Generation: initialization failed, using normal Vulkan presentation.");
                return pause(apology_fg::status::initialization_failed);
            }
            return false;
        }

        auto &state = *_resources;
        const bool smooth = selected == apology_fg::mode::smooth;
        const bool low_latency = selected == apology_fg::mode::low_latency;
        const bool unlimited = selected == apology_fg::mode::unlimited;
        const auto display_period = state.refresh ? frequency() / state.refresh : 0;
        const auto requested = (std::min)(control->source_limit(), DWORD{2000});
        // Only one optional pacing gate. The stock engine can still limit at a lower rate.
        const uint32_t source_rate = smooth && state.refresh ?
            (requested ? (std::min)(requested, DWORD(state.refresh / 2)) : state.refresh / 2) : requested;
        if (state.mode != selected || state.active_source_rate != source_rate) {
            state.mode = selected;
            state.active_source_rate = source_rate;
            pause(apology_fg::status::waiting);
        }
        if ((!unlimited && !display_period) || ((source_rate || smooth) && !state.timer))
            return pause(apology_fg::status::initialization_failed);

        const auto arrival = counter();
        const auto cap_period = smooth && state.refresh % 2 == 0 && source_rate == state.refresh / 2 ?
            2 * display_period : (source_rate ? frequency() / source_rate : 0);
        const auto now = cap_period ? state.pace_source(arrival, cap_period) : arrival;
        const auto elapsed = _last_present ? now - _last_present : 0;
        _last_present = now;
        if (elapsed <= 0 || elapsed > frequency() / 4) {
            if (elapsed != 0)
                state.reset_pacing();
            _has_history = false;
            control->set_status(apology_fg::status::waiting);
            return false;
        }
        // Auto does not sleep between the presents. Its arrival estimate is not
        // lengthened by an artificial hold used to pace Smooth.
        state.observe_source(elapsed);
        const double available = unlimited ? 1.0 : state.available_slots(display_period);
        if (available == 0) {
            state.spare_slots = 0;
            _has_history = false;
            control->add_policy();
            control->set_status(apology_fg::status::native_at_refresh);
            return false;
        }
        bool wants_extra = _has_history && state.use_slot(available);
        if (_has_history && !wants_extra)
            control->add_policy();

        if (state.pending_synthetic >= 0 && !state.ready(size_t(state.pending_synthetic), control) && wants_extra) {
            // Real frames never wait for a previous synthetic submission.
            control->add_busy();
            control->set_status(apology_fg::status::queue_busy);
            wants_extra = false;
        }
        if (wants_extra && !smooth && state.gpu_estimate_us > 0 &&
            now - state.last_gpu_sample < frequency() / 2) {
            const auto budget = low_latency ?
                (std::min)(state.source_interval * 0.55, display_period * 0.55) :
                state.source_interval * (unlimited ? 0.95 : 0.85);
            if (state.gpu_estimate_us + ticks_to_us(counter() - now) > ticks_to_us(int64_t(budget))) {
                control->add_deadline();
                control->set_status(apology_fg::status::deadline);
                wants_extra = false;
            }
        }

        const auto &vk = _device->_dispatch_table;
        const VkDevice device = _device->_orig;
        if (wants_extra && has_present_fence) {
            if (state.synthetic_present_fence == VK_NULL_HANDLE) {
                const VkFenceCreateInfo fence { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
                if (vk.CreateFence(device, &fence, nullptr, &state.synthetic_present_fence) != VK_SUCCESS) {
                    _failed = true;
                    return pause(apology_fg::status::initialization_failed);
                }
            }
            if (state.synthetic_present_pending) {
                if (vk.GetFenceStatus(device, state.synthetic_present_fence) != VK_SUCCESS) {
                    control->add_busy();
                    control->set_status(apology_fg::status::queue_busy);
                    wants_extra = false;
                } else if (vk.ResetFences(device, 1, &state.synthetic_present_fence) != VK_SUCCESS) {
                    _failed = true;
                    return pause(apology_fg::status::initialization_failed);
                } else {
                    state.synthetic_present_pending = false;
                }
            }
        }
        const auto queue_handle = reinterpret_cast<VkQueue>(queue->get_native());
        const size_t slot_index = state.next_submission;
        auto &submission = state.submissions[slot_index];
        if (!state.ready(slot_index, control)) {
            if (wants_extra) {
                control->add_busy();
                control->set_status(apology_fg::status::queue_busy);
            }
            _has_history = false;
            return false;
        }
        if (vk.ResetFences(device, 1, &submission.fence) != VK_SUCCESS) {
            _failed = true;
            return false;
        }
        VkCommandBufferBeginInfo begin { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vk.BeginCommandBuffer(submission.command, &begin) != VK_SUCCESS) {
            _failed = true;
            return false;
        }

        uint32_t generated_index = 0;
        const bool generated = wants_extra && present_succeeded(vk.AcquireNextImageKHR(
            device, *info.pSwapchains, 0, submission.acquired, VK_NULL_HANDLE, &generated_index));
        if (wants_extra && !generated) {
            control->add_no_image();
            control->set_status(apology_fg::status::waiting_image);
        }
        const uint32_t source_index = *info.pImageIndices;
        const bool timed = generated && state.timestamps != VK_NULL_HANDLE;
        const uint32_t query = uint32_t(slot_index * 2);
        if (timed) {
            vk.CmdResetQueryPool(submission.command, state.timestamps, query, 2);
            vk.CmdWriteTimestamp(submission.command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, state.timestamps, query);
        }
        const float radius = float((std::clamp)(control->crosshair_radius(), DWORD{12}, DWORD{128}));
        const float reticle[6] { state.canvas[0], state.canvas[1],
            (std::max)(radius * state.canvas[2], 2.f), (std::max)(radius * state.canvas[3], 2.f), .45f, 0.f };
        apology_ghostframe_record(state.core, submission.command, _images[source_index],
            generated ? _images[generated_index] : VK_NULL_HANDLE, reticle);
        if (timed)
            vk.CmdWriteTimestamp(submission.command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, state.timestamps, query + 1);

        auto submit_result = vk.EndCommandBuffer(submission.command);
        if (submit_result == VK_SUCCESS) {
            auto wait_count = info.waitSemaphoreCount;
            if (wait_count)
                std::copy_n(info.pWaitSemaphores, wait_count, state.waits.data());
            if (generated)
                state.waits[wait_count++] = submission.acquired;

            // Each signal belongs to its swapchain image. Its next acquisition
            // establishes that the presentation engine consumed the previous one.
            const VkSemaphore signals[] = { state.present_ready[source_index],
                generated ? state.present_ready[generated_index] : VK_NULL_HANDLE };
            VkSubmitInfo submit { VK_STRUCTURE_TYPE_SUBMIT_INFO };
            submit.waitSemaphoreCount = wait_count;
            submit.pWaitSemaphores = state.waits.data();
            submit.pWaitDstStageMask = state.stages.data();
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &submission.command;
            submit.signalSemaphoreCount = generated ? 2 : 1;
            submit.pSignalSemaphores = signals;
            submit_result = vk.QueueSubmit(queue_handle, 1, &submit, submission.fence);
        }
        if (submit_result != VK_SUCCESS) {
            _failed = true;
            if (generated) control->add_rejected();
            log::message(log::level::warning, "Apology Frame Generation: submit failed (%d).", static_cast<int>(submit_result));
            // An extra acquired image has to be retired with its swapchain after a submit error.
            if (generated) {
                result = submit_result == VK_ERROR_DEVICE_LOST ? submit_result : VK_ERROR_OUT_OF_DATE_KHR;
                if (info.pResults)
                    *info.pResults = result;
                return true;
            }
            return false;
        }
        state.submitted = true;
        submission.in_flight = true;
        submission.timed = timed;
        if (generated)
            state.pending_synthetic = static_cast<int>(slot_index);
        state.next_submission = (slot_index + 1) % state.submissions.size();
        apology_ghostframe_commit(state.core, generated);

        bool pair_accepted = false;
        if (generated) {
            const VkSwapchainPresentFenceInfoKHR synthetic_sync {
                VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR, nullptr, 1, &state.synthetic_present_fence
            };
            VkPresentInfoKHR extra { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
            if (has_present_fence)
                extra.pNext = &synthetic_sync;
            extra.waitSemaphoreCount = 1;
            extra.pWaitSemaphores = &state.present_ready[generated_index];
            extra.swapchainCount = 1;
            extra.pSwapchains = info.pSwapchains;
            extra.pImageIndices = &generated_index;
            const auto extra_started = counter();
            const auto extra_result = vk.QueuePresentKHR(queue_handle, &extra);
            if (has_present_fence)
                state.synthetic_present_pending = present_was_enqueued(extra_result);
            pair_accepted = present_succeeded(extra_result);
            if (pair_accepted) {
                state.record_present(control, false);
                if (smooth && _mode == VK_PRESENT_MODE_IMMEDIATE_KHR)
                    state.wait_until(extra_started + display_period);
            } else {
                control->add_rejected();
            }
        }

        // Keep the application's present fence on its original image only.
        VkPresentInfoKHR original = info;
        original.waitSemaphoreCount = 1;
        original.pWaitSemaphores = &state.present_ready[source_index];
        result = vk.QueuePresentKHR(queue_handle, &original);
        _has_history = present_succeeded(result);
        if (pair_accepted)
            control->add_generated();
        if (pair_accepted && _has_history) {
            control->set_status(apology_fg::status::active);
            if (!_reported_pair) {
                _reported_pair = true;
                log::message(log::level::info, "Apology Frame Generation: first synthetic/original present pair submitted.");
            }
        }
        return true;
    }
}
