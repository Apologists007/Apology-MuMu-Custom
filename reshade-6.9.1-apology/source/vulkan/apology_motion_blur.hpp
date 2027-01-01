#pragma once
#include "apology_motion_control.hpp"
#include <array>
#include <vector>

namespace reshade
{
	struct motion_blur
	{
		using usage = api::resource_usage;
		using clock = std::chrono::steady_clock;
		static constexpr auto type = api::descriptor_type::sampler_with_resource_view;
		struct constants { float blur, blend; int temporal, spatial; };
		struct surface
		{
			api::resource image = {};
			api::resource_view view = {}, target = {};
			usage state = usage::undefined;
		};
		struct inputs
		{
			std::array<api::resource_view, 5> views;
			api::descriptor_table table = {};
		};

		api::device *device;
		// Keep controls alive across a complete swapchain/runtime rebuild.
		// Images and validity are always local to the individual swapchain.
		static apology_motion::control &player_session()
		{
			static apology_motion::control channel(GetCurrentProcessId(), true);
			return channel;
		}
		apology_motion::control &session = player_session();
		api::sampler sampler = {};
		api::pipeline_layout layout = {};
		api::pipeline resolve = {}, detect = {}, weigh = {}, estimate = {}, classify = {};
		surface slots[2], edges, weights, flow, scene;
		std::vector<inputs> tables;
		int next = 0;
		unsigned revision = 0;
		clock::time_point previous = {};
		bool last_smaa = false;
		bool failed = false;

		explicit motion_blur(api::device *dev) : device(dev) {}
		~motion_blur()
		{
			release_images();
			for (auto pipeline : { resolve, detect, weigh, estimate, classify })
				device->destroy_pipeline(pipeline);
			device->destroy_pipeline_layout(layout);
			device->destroy_sampler(sampler);
		}

		// Called only at the runtime's existing suspend/reset synchronization.
		// A toggle never frees descriptors or images still referenced by the GPU.
		void release_images()
		{
			for (auto &entry : tables)
				device->free_descriptor_table(entry.table);
			tables.clear();
			for (auto *s : { &slots[0], &slots[1], &edges, &weights, &flow, &scene })
			{
				device->destroy_resource_view(s->target);
				device->destroy_resource_view(s->view);
				device->destroy_resource(s->image);
				*s = {};
			}
			previous = {};
			failed = false;
			session.set_failed(false);
		}

		bool initialize()
		{
			if (layout != 0) return true;
			api::sampler_desc desc = {};
			desc.filter = api::filter_mode::min_mag_mip_linear;
			desc.address_u = desc.address_v = desc.address_w = api::texture_address_mode::clamp;
			if (sampler == 0 && !device->create_sampler(desc, &sampler)) return false;
			const api::descriptor_range range = { 0, 0, 0, 5, api::shader_stage::pixel, 5, type };
			const api::pipeline_layout_param params[] = {
				{ 1, &range }, api::constant_range { 0, 0, 0, 4, api::shader_stage::pixel }
			};
			return device->create_pipeline_layout(2, params, &layout);
		}

		bool prepare(api::pipeline &pipeline, unsigned short shader, api::format format,
			surface &out, uint32_t width, uint32_t height, bool intermediate = true)
		{
			if (pipeline == 0)
			{
				const auto vs = resources::load_data_resource(IDR_MOTION_VS);
				const auto ps = resources::load_data_resource(shader);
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
			if (out.image != 0) return true;
			const api::resource_desc desc(width, height, 1, 1, format, 1, api::memory_heap::default_,
				usage::shader_resource | (intermediate ? usage::render_target : usage::copy_dest));
			return device->create_resource(desc, nullptr, usage::undefined, &out.image) &&
				device->create_resource_view(out.image, usage::shader_resource, api::resource_view_desc(format), &out.view) &&
				(!intermediate || device->create_resource_view(out.image, usage::render_target, api::resource_view_desc(format), &out.target));
		}

		// Immutable bindings for the small set of pass/slot combinations.
		api::descriptor_table bindings(surface &a, surface *b = nullptr, surface *c = nullptr,
			surface *d = nullptr, surface *e = nullptr)
		{
			const std::array<api::resource_view, 5> views = { a.view, b ? b->view : a.view,
				c ? c->view : a.view, d ? d->view : a.view, e ? e->view : a.view };
			for (const auto &entry : tables)
				if (entry.views == views) return entry.table;
			api::descriptor_table table = {};
			if (!device->allocate_descriptor_table(layout, 0, &table)) return {};
			api::sampler_with_resource_view descriptors[5];
			for (int i = 0; i < 5; ++i)
				descriptors[i] = { sampler, views[i] };
			const api::descriptor_table_update update = { table, 0, 0, 5, type, descriptors };
			device->update_descriptor_tables(1, &update);
			tables.push_back({ views, table });
			return table;
		}

		void draw(api::command_list *cmd, api::pipeline pipeline, api::resource_view target,
			api::descriptor_table table, uint32_t width, uint32_t height, const constants &params)
		{
			api::render_pass_render_target_desc output = {};
			output.view = target;
			output.load_op = api::render_pass_load_op::discard;
			cmd->begin_render_pass(1, &output, nullptr);
			cmd->bind_pipeline(api::pipeline_stage::all_graphics, pipeline);
			const api::viewport viewport = { 0, 0, float(width), float(height), 0, 1 };
			const api::rect scissor = { 0, 0, int32_t(width), int32_t(height) };
			cmd->bind_viewports(0, 1, &viewport);
			cmd->bind_scissor_rects(0, 1, &scissor);
			cmd->bind_descriptor_table(api::shader_stage::all_graphics, layout, 0, table);
			cmd->push_constants(api::shader_stage::pixel, layout, 1, 0, 4, &params);
			cmd->draw(3, 1, 0, 0);
			cmd->end_render_pass();
		}

		void render(api::command_list *cmd, api::resource buffer, api::resource_view target,
			api::format format, uint32_t width, uint32_t height, apology_motion::settings options,
			bool paused, bool preset_smaa = false)
		{
			if (!options.active() || paused || failed)
			{
				previous = {};
				return;
			}

			const auto now = clock::now();
			const bool history = previous != clock::time_point{} && revision == options.revision &&
				(options.graphics != apology_motion::clear_motion || last_smaa == preset_smaa) &&
				now - previous <= std::chrono::milliseconds(80);
			const bool stable = history && options.temporal();
			const bool motion = stable || (history && options.active_blur());
			const bool clear = options.graphics == apology_motion::clear_motion;
			const bool smaa = clear && !preset_smaa;
			const uint32_t w = (width + 3) / 4, h = (height + 3) / 4;
			auto &raw = slots[next];
			auto *last = history && (motion || options.blend) ? &slots[1-next] : nullptr;
			auto disable = [this] {
				failed = true;
				session.set_failed(true);
				log::message(log::level::warning, "Vulkan Performance effects unavailable for this target.");
			};

			// Allocate only the selected paths. Complete setup before recording barriers.
			if (!initialize() || !prepare(resolve, IDR_MOTION_PS, format, raw, width, height, false) ||
				(motion && !prepare(estimate, IDR_MOTION_FLOW, api::format::r16g16b16a16_float, flow, w, h)) ||
				(stable && !prepare(classify, IDR_MOTION_SCENE, api::format::r8_unorm, scene, 1, 1)) ||
				(smaa && (!prepare(detect, IDR_MOTION_EDGES, api::format::r8g8_unorm, edges, width, height) ||
					!prepare(weigh, IDR_MOTION_WEIGHTS, api::format::r8g8b8a8_unorm, weights, width, height))))
				return disable();

			const auto source = bindings(raw);
			const auto pair = motion ? bindings(raw, last) : source;
			const auto vote = stable ? bindings(raw, last, &flow) : source;
			const auto spans = smaa ? bindings(edges) : source;
			const auto final_set = bindings(raw, last, motion ? &flow : nullptr, stable ? &scene : nullptr, smaa ? &weights : nullptr);
			if (source == 0 || pair == 0 || vote == 0 || spans == 0 || final_set == 0)
				return disable();

			previous = now;
			revision = options.revision;
			last_smaa = preset_smaa;
			if (options.blend || options.temporal() || options.active_blur()) next ^= 1;
			const auto copy = [&] {
				cmd->barrier(raw.image, raw.state, usage::copy_dest);
				cmd->copy_texture_region(buffer, 0, nullptr, raw.image, 0, nullptr);
				cmd->barrier(raw.image, usage::copy_dest, usage::shader_resource);
				raw.state = usage::shader_resource;
			};
			cmd->barrier(buffer, usage::present, usage::copy_source);
			copy();
			if (!history && !clear)
			{
				cmd->barrier(buffer, usage::copy_source, usage::present);
				return;
			}

			const auto pass = [&](surface &out, api::pipeline pipeline, api::descriptor_table table, uint32_t x, uint32_t y) {
				cmd->barrier(out.image, out.state, usage::render_target);
				draw(cmd, pipeline, out.target, table, x, y, {});
				cmd->barrier(out.image, usage::render_target, usage::shader_resource);
				out.state = usage::shader_resource;
			};
			if (motion) pass(flow, estimate, pair, w, h);
			if (stable) pass(scene, classify, vote, 1, 1);
			if (smaa)
			{
				pass(edges, detect, source, width, height);
				pass(weights, weigh, spans, width, height);
			}
			cmd->barrier(buffer, usage::copy_source, usage::render_target);
			draw(cmd, resolve, target, final_set, width, height, {
				motion ? options.active_blur() / 3.0f : 0.0f,
				history && options.blend ? options.strength / 100.0f : 0.0f,
				stable ? 1 : 0, smaa ? 2 : clear ? 1 : 0 });
			// Only explicit blending recirculates the output. Flow and temporal
			// AA always see two consecutive originals, never a blurred frame.
			if (options.blend)
			{
				cmd->barrier(buffer, usage::render_target, usage::copy_source);
				copy();
				cmd->barrier(buffer, usage::copy_source, usage::present);
			}
			else cmd->barrier(buffer, usage::render_target, usage::present);
		}
	};
}
