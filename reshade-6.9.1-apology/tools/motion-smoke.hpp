// Exercise the same Vulkan pass against synthetic frames in the isolated stock
// application. Readback happens in this test only, after its DeviceWaitIdle.
#include <algorithm>
#include <chrono>
#include <cstring>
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
	constexpr unsigned span = 56, total = 64 + 8 * span;
	static unsigned frame = 0, group, step, softened[8] = {}, vertical[8] = {}, stable_count = 0;
	static const char *names[] = { "Off", "Clear", "Stable", "Blend 15%", "Blur 1", "Blur 2", "Blur 3", "Interactions" };
	static int previous_mix = 0, accumulated = 0, energy[8] = {};
	static bool reset = false;
	static query_heap timestamps = {};
	static std::vector<double> gpu_ms[8];
	constexpr unsigned width = 1920, height = 1080, bytes = width * height * 4;

	static unsigned resize_width = 0, resize_height = 0, resized = 0;
	static void begin_resize(unsigned w, unsigned h)
	{
		resize_width = w;
		resize_height = h;
		resized = 0;
		pass->session.set_blend(true);
		if (w == width)
		{
			auto *dev = pass->device;
			pass.reset();
			pass = std::make_unique<reshade::motion_blur>(dev);
			const auto s = pass->session.read();
			REQUIRE(s.blend && s.graphics == apology_motion::stable && s.blur == 3);
		}
		else pass->release_images();
	}
	static void end_resize()
	{
		REQUIRE(resized >= 2);
		std::printf("Swapchain %ux%u, %u frames, first output matches source.\n",resize_width,resize_height,resized);
	}

	static void record(effect_runtime *rt)
	{
		if (!resize_width && ++frame < 65) return;
		auto *dev = rt->get_device();
		auto *cmd = rt->get_command_queue()->get_immediate_command_list();
		const auto image = rt->get_current_back_buffer();
		const auto desc = dev->get_resource_desc(image);
		REQUIRE(desc.texture.width == (resize_width ? resize_width : width));
		REQUIRE(desc.texture.height == (resize_height ? resize_height : height));
		const auto format = format_to_default_typed(desc.texture.format, 0);
		if (!pass)
		{
			pass = std::make_unique<reshade::motion_blur>(dev);
			if (rt->get_command_queue()->get_timestamp_frequency())
				dev->create_query_heap(query_type::timestamp, 2, &timestamps);
			REQUIRE(dev->create_resource(resource_desc(2*bytes, memory_heap::readback, resource_usage::copy_dest),
				nullptr, resource_usage::copy_dest, &readback));
		}
		REQUIRE(dev->create_resource_view(image, resource_usage::render_target, resource_view_desc(format), &target));
		if (resize_width)
		{
			auto capture = [&](unsigned at) {
				cmd->barrier(image, resource_usage::present, resource_usage::copy_source);
				cmd->copy_texture_to_buffer(image, 0, nullptr, readback, at);
				cmd->barrier(image, resource_usage::copy_source, resource_usage::present);
			};
			if (++resized == 1) capture(0);
			pass->render(cmd, image, target, format, resize_width, resize_height, pass->session.read(), false);
			REQUIRE(!pass->session.failed());
			if (resized == 1) capture(bytes);
			return;
		}
		group = (frame - 65) / span;
		step = (frame - 65) % span;
		auto &menu = pass->session;
		const bool interactions = group == 7;
		menu.set_graphics(group == 1 ? 1 : group == 2 || interactions ? 2 : 0);
		menu.set_level(group >= 4 ? (interactions ? 3 : group - 3) : 0);
		menu.set_blend(group == 3 || (interactions && step < 38 && step != 8));
		if (interactions && step == 14) { menu.set_blend(false); menu.set_blend(true); }
		if (interactions && step == 28) Sleep(95); // synthetic frame gap
		const bool paused = interactions && step == 19;
		const auto settings = menu.read();
		reset = step == 0 || (interactions && (step == 8 || step == 9 || step == 14 || paused ||
			step == 20 || step == 24 || step == 28 || step == 38));
		if (timestamps != 0) cmd->end_query(timestamps, query_type::timestamp, 0);
		pass->render(cmd, image, target, format, width, height, settings, paused, group == 1 && step >= 50);
		if (timestamps != 0) cmd->end_query(timestamps, query_type::timestamp, 1);
		REQUIRE(!pass->session.failed());
		cmd->barrier(image, resource_usage::present, resource_usage::copy_source);
		cmd->copy_texture_to_buffer(image, 0, nullptr, readback, 0);
		cmd->barrier(image, resource_usage::copy_source, resource_usage::present);
	}

	static void verify()
	{
		if (!pass || target == 0) return;
		if (resize_width && resized > 1) {
			pass->device->destroy_resource_view(target);
			target = {};
			return;
		}
		auto *dev = pass->device;
		void *data = nullptr;
		REQUIRE(dev->map_buffer_region(readback, 0, 2*bytes, map_access::read_only, &data));
		if (resize_width)
		{
			REQUIRE(std::memcmp(data, static_cast<unsigned char *>(data)+bytes, 4*resize_width*resize_height) == 0);
			dev->unmap_buffer_region(readback);
			dev->destroy_resource_view(target);
			target = {};
			return;
		}
		const auto pixel = [data](int x, int y) {
			return static_cast<const unsigned char *>(data)[(y * width + x) * 4];
		};
		const auto sharp = [](int x) { return x <= 2 || x >= 253; };
		const int edge = pixel(962,400), cross = pixel(962,height/2);
		const int raw = ((frame-1)%2) ? 255 : 0;
		const auto check = [&](bool ok, const char *what) {
			if (!ok) {
				std::fprintf(stderr, "frame=%u group=%u step=%u raw=%d edge=%d center=%d detail=%d\n",
					frame,group,step,raw,edge,cross,pixel(300,400));
				fail(what,0);
			}
		};
		check(pixel(180,400)>=253 && pixel(179,400)<=2, "static edge");
		const bool mixture = pass->session.read().blend;
		if (mixture) {
			const int expected = reset ? raw : (85*raw + 15*previous_mix + 50)/100;
			check(std::abs(edge-expected)<=2, "recursive blend/reset/priority");
			if (!reset && std::abs(edge-raw)>10) ++accumulated;
			previous_mix = edge;
		} else {
			check(std::abs(cross-raw)<=2, "reticle guard");
			if (reset || group == 0) check(std::abs(edge-raw)<=2, "history reset");
		}
		if (group == 1) {
			int smooth = 0;
			for (int y=300;y<350;++y)
				for (int x=408;x<430;++x) smooth += !sharp(pixel(x,y));
			check(step>=50 ? smooth==0 : smooth>10, "SMAA stair steps or preset suppression");
		}
		if (group == 2) {
			const int detail = pixel(300,400);
			const int fresh = raw ? 135 : 125;
			check(detail>=124 && detail<=136, "temporal bounds");
			if (reset || frame==214 || frame==215 || frame==224 || frame==225)
				check(std::abs(detail-fresh)<=1, "flick or cut");
			else if (std::abs(detail-fresh)>1) ++stable_count;
		}
		if (!mixture && !sharp(edge)) {
			++softened[group];
			energy[group] += std::abs(edge-raw);
		}
		if (!mixture && !sharp(pixel(810,702))) ++vertical[group];
		uint64_t ticks[2];
		if (step>=6 && step<50 && timestamps != 0 &&
			dev->get_query_heap_results(timestamps, query_type::timestamp, 0, 2, ticks, sizeof(uint64_t)))
			gpu_ms[group].push_back(1000.0 * (ticks[1] - ticks[0]) / runtime->get_command_queue()->get_timestamp_frequency());
		dev->unmap_buffer_region(readback);
		dev->destroy_resource_view(target);
		target = {};
		if (group == 7 && step == 23) pass->release_images();
	}

	static void finish()
	{
		std::printf("%u frames; stable detail %u; accumulated %d\n",frame,stable_count,accumulated);
		for (unsigned i = 0; i < 8; ++i) {
			auto &ms = gpu_ms[i];
			std::sort(ms.begin(), ms.end());
			std::printf("%s: X/Y %u/%u. ",names[i],softened[i],vertical[i]);
			if (!ms.empty()) std::printf("%ux%u GPU n=%zu median %.4f ms, p95 %.4f ms\n",
				width,height,ms.size(),ms[ms.size()/2],ms[ms.size()*95/100]);
		}
		REQUIRE(frame == total && accumulated >= 75 && stable_count >= 30);
		for (int i=4;i<=6;++i) REQUIRE(softened[i]>=50 && vertical[i]>=50);
		REQUIRE(energy[4] < energy[5] && energy[5] < energy[6]);
		REQUIRE(softened[7] >= 14);
		if (timestamps != 0) pass->device->destroy_query_heap(timestamps);
		pass->device->destroy_resource(readback);
		pass.reset();
	}
}
