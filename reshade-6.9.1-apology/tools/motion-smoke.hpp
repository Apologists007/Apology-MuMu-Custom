// Exercise the same Vulkan pass against synthetic frames in the isolated stock
// application. Readback happens in this test only, after its DeviceWaitIdle.
#include <algorithm>
#include <chrono>
#include <memory>
#include <utility>
#include "../source/dll_resources.hpp"
#include "../source/vulkan/apology_motion_blur.hpp"

reshade::resources::data_resource reshade::resources::load_data_resource(unsigned short id)
{
	const auto info = FindResourceW(layer, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
	REQUIRE(info);
	return { SizeofResource(layer, info), LockResource(LoadResource(layer, info)) };
}

namespace motion_test
{
	using namespace reshade::api;
	static std::unique_ptr<reshade::motion_blur> pass;
	static resource readback = {};
	static resource_view target = {};
	static unsigned frame = 0, blurred = 0, checked = 0;
	static query_heap timestamps = {};
	static std::vector<double> gpu_ms;
	constexpr unsigned width = 1920, height = 1080, bytes = width * height * 4;

	static void record(effect_runtime *rt)
	{
		if (++frame < 65) return;
		auto *dev = rt->get_device();
		auto *cmd = rt->get_command_queue()->get_immediate_command_list();
		const auto image = rt->get_current_back_buffer();
		const auto desc = dev->get_resource_desc(image);
		REQUIRE(desc.texture.width == width && desc.texture.height == height);
		const auto format = format_to_default_typed(desc.texture.format, 0);
		if (!pass)
		{
			pass = std::make_unique<reshade::motion_blur>(dev);
			if (rt->get_command_queue()->get_timestamp_frequency())
				dev->create_query_heap(query_type::timestamp, 2, &timestamps);
			REQUIRE(dev->create_resource(resource_desc(bytes, memory_heap::readback, resource_usage::copy_dest),
				nullptr, resource_usage::copy_dest, &readback));
		}
		REQUIRE(dev->create_resource_view(image, resource_usage::render_target, resource_view_desc(format), &target));
		pass->session.set_level(frame < 85 ? 0 : 3);
		if (timestamps != 0) cmd->end_query(timestamps, query_type::timestamp, 0);
		pass->render(cmd, image, target, format, width, height, pass->session.level(), frame == 105);
		if (timestamps != 0) cmd->end_query(timestamps, query_type::timestamp, 1);
		REQUIRE(!pass->session.failed());
		cmd->barrier(image, resource_usage::present, resource_usage::copy_source);
		cmd->copy_texture_to_buffer(image, 0, nullptr, readback, 0);
		cmd->barrier(image, resource_usage::copy_source, resource_usage::present);
	}

	static void verify()
	{
		if (!pass) return;
		auto *dev = pass->device;
		void *data = nullptr;
		REQUIRE(dev->map_buffer_region(readback, 0, bytes, map_access::read_only, &data));
		const auto pixel = [data](int x, int y) {
			return static_cast<const unsigned char *>(data)[(y * width + x) * 4];
		};
		const auto sharp = [](int x) { return x <= 2 || x >= 253; };
		REQUIRE(sharp(pixel(width / 2, height / 2))); // Center guard
		REQUIRE(sharp(pixel(180,400))); // Stationary edge
		const bool softened = !sharp(pixel(width / 2, 400));
		if (frame <= 85 || frame == 105 || frame == 106 || frame == 126)
			REQUIRE(!softened);
		uint64_t ticks[2];
		if (softened && timestamps != 0 && dev->get_query_heap_results(timestamps, query_type::timestamp, 0, 2, ticks, sizeof(uint64_t)))
			gpu_ms.push_back(1000.0 * (ticks[1] - ticks[0]) / runtime->get_command_queue()->get_timestamp_frequency());
		blurred += softened;
		++checked;
		dev->unmap_buffer_region(readback);
		dev->destroy_resource_view(target);
		if (frame == 125) pass->release_images();
	}

	static void finish()
	{
		REQUIRE(checked >= 80 && blurred >= 50);
		std::printf("Vulkan blur: %u frames checked, %u moving edges softened, center and static edge sharp.\n", checked, blurred);
		if (!gpu_ms.empty())
		{
			std::sort(gpu_ms.begin(), gpu_ms.end());
			std::printf("%ux%u synthetic blur GPU time (n=%zu): median %.3f ms, p95 %.3f ms.\n",
				width, height, gpu_ms.size(), gpu_ms[gpu_ms.size()/2], gpu_ms[gpu_ms.size()*95/100]);
		}
		if (timestamps != 0) pass->device->destroy_query_heap(timestamps);
		pass->device->destroy_resource(readback);
		pass.reset();
	}
}
