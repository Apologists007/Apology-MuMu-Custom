#pragma once
#include "apology_motion_control.hpp"

namespace reshade
{
	struct motion_blur
	{
		explicit motion_blur(api::device *dev) : device(dev) {}
		~motion_blur()
		{
			release_images();
			device->destroy_pipeline(pipeline);
			device->destroy_pipeline_layout(layout);
			device->destroy_sampler(sampler);
		}

		// Called only after the runtime's existing suspend/reset wait.
		void release_images()
		{
			for (auto &slot : slots)
			{
				if (slot.table != 0) device->free_descriptor_table(slot.table);
				device->destroy_resource_view(slot.view);
				device->destroy_resource(slot.image);
				slot = {};
			}
			previous = {};
			session.set_failed(false);
		}

		bool initialize(api::format format, uint32_t width, uint32_t height)
		{
			constexpr auto type = api::descriptor_type::sampler_with_resource_view;
			if (pipeline == 0)
			{
				api::sampler_desc desc = {};
				desc.filter = api::filter_mode::min_mag_mip_linear;
				desc.address_u = desc.address_v = desc.address_w = api::texture_address_mode::clamp;
				if (sampler == 0 && !device->create_sampler(desc, &sampler)) return false;
				const api::descriptor_range range = { 0, 0, 0, 2, api::shader_stage::pixel, 2, type };
				const api::pipeline_layout_param params[] = {
					{ 1, &range }, api::constant_range { 0, 0, 0, 1, api::shader_stage::pixel }
				};
				if (layout == 0 && !device->create_pipeline_layout(2, params, &layout)) return false;

				const auto vs = resources::load_data_resource(IDR_MOTION_VS);
				const auto ps = resources::load_data_resource(IDR_MOTION_PS);
				if (!vs.data || !ps.data) return false;
				api::shader_desc vertex = { vs.data, vs.data_size }, fragment = { ps.data, ps.data_size };
				api::rasterizer_desc rasterizer = {};
				rasterizer.cull_mode = api::cull_mode::none;
				rasterizer.scissor_enable = true;
				api::depth_stencil_desc depth = {};
				depth.depth_enable = depth.stencil_enable = false;
				api::primitive_topology topology = api::primitive_topology::triangle_list;
				const api::pipeline_subobject objects[] = {
					{ api::pipeline_subobject_type::vertex_shader, 1, &vertex },
					{ api::pipeline_subobject_type::pixel_shader, 1, &fragment },
					{ api::pipeline_subobject_type::primitive_topology, 1, &topology },
					{ api::pipeline_subobject_type::rasterizer_state, 1, &rasterizer },
					{ api::pipeline_subobject_type::depth_stencil_state, 1, &depth },
					{ api::pipeline_subobject_type::render_target_formats, 1, &format }
				};
				if (!device->create_pipeline(layout, static_cast<uint32_t>(std::size(objects)), objects, &pipeline))
					return false;
			}

			const api::resource_desc desc(width, height, 1, 1, format, 1, api::memory_heap::default_,
				api::resource_usage::copy_dest | api::resource_usage::shader_resource);
			for (auto &slot : slots)
				if (!device->create_resource(desc, nullptr, api::resource_usage::undefined, &slot.image) ||
					!device->create_resource_view(slot.image, api::resource_usage::shader_resource, api::resource_view_desc(format), &slot.view) ||
					!device->allocate_descriptor_table(layout, 0, &slot.table))
					return false;
			for (int i = 0; i < 2; ++i)
			{
				const api::sampler_with_resource_view bindings[] = { { sampler, slots[i].view }, { sampler, slots[1-i].view } };
				const api::descriptor_table_update update = { slots[i].table, 0, 0, 2, type, bindings };
				device->update_descriptor_tables(1, &update);
			}
			return true;
		}

		void render(api::command_list *cmd, api::resource buffer, api::resource_view target,
			api::format format, uint32_t width, uint32_t height, int level, bool paused)
		{
			using usage = api::resource_usage;
			if (!level || paused || session.failed())
			{
				previous = {};
				return;
			}
			if (slots[0].image == 0 && !initialize(format, width, height))
			{
				release_images();
				session.set_failed(true);
				log::message(log::level::warning, "Motion blur unavailable for this Vulkan target.");
				return;
			}

			// Record into the existing present command list. Sample raw originals only,
			// never the previous result. No CPU readback, extra submit or present.
			auto &slot = slots[next];
			next ^= 1;
			cmd->barrier(buffer, usage::present, usage::copy_source);
			cmd->barrier(slot.image, slot.state, usage::copy_dest);
			cmd->copy_texture_region(buffer, 0, nullptr, slot.image, 0, nullptr);
			cmd->barrier(slot.image, usage::copy_dest, usage::shader_resource);
			slot.state = usage::shader_resource;
			const auto now = std::chrono::steady_clock::now();
			const auto last = std::exchange(previous, now);
			if (last == std::chrono::steady_clock::time_point{} || now - last > std::chrono::milliseconds(80))
			{
				cmd->barrier(buffer, usage::copy_source, usage::present);
				return;
			}

			cmd->barrier(buffer, usage::copy_source, usage::render_target);
			api::render_pass_render_target_desc output = {};
			output.view = target;
			output.load_op = api::render_pass_load_op::discard;
			cmd->begin_render_pass(1, &output, nullptr);
			cmd->bind_pipeline(api::pipeline_stage::all_graphics, pipeline);
			const api::viewport viewport = { 0, 0, float(width), float(height), 0, 1 };
			const api::rect scissor = { 0, 0, int32_t(width), int32_t(height) };
			cmd->bind_viewports(0, 1, &viewport);
			cmd->bind_scissor_rects(0, 1, &scissor);
			cmd->bind_descriptor_table(api::shader_stage::all_graphics, layout, 0, slot.table);
			const float strength = level / 3.0f;
			cmd->push_constants(api::shader_stage::pixel, layout, 1, 0, 1, &strength);
			cmd->draw(3, 1, 0, 0);
			cmd->end_render_pass();
			cmd->barrier(buffer, usage::render_target, usage::present);
		}

		api::device *device;
		apology_motion::control session { GetCurrentProcessId(), true };
		api::sampler sampler = {};
		api::pipeline_layout layout = {};
		api::pipeline pipeline = {};
		struct frame
		{
			api::resource image = {};
			api::resource_view view = {};
			api::descriptor_table table = {};
			api::resource_usage state = api::resource_usage::undefined;
		} slots[2];
		int next = 0;
		std::chrono::steady_clock::time_point previous = {};
	};
}
