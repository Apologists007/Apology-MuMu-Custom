//! The ghostframe engine on raw Vulkan, running on the game's own device
//! and queue, adapted for recording into a ReShade-owned command buffer. Same
//! shaders and pass structure as upstream Ghostframe.

use crate::DeviceData;
use ash::vk;
use std::sync::Arc;

const BLOCK: u32 = 8;
const MIN_LEVEL: u32 = 48;
const COARSE_RANGE: i32 = 6;
const LAMBDA: f32 = 0.002;

fn spirv(bytes: &[u8]) -> Vec<u32> {
    bytes.chunks_exact(4).map(|c| u32::from_le_bytes([c[0], c[1], c[2], c[3]])).collect()
}

const PYRAMID: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/pyramid.spv"));
const MOTION: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/motion.spv"));
const MOTION_HW: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/motion_hw.spv"));
const COMPOSE: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/compose.spv"));
const COMPOSE_HW: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/compose_hw.spv"));

#[repr(C)]
#[derive(Clone, Copy)]
struct MeParams {
    lsize: [i32; 2],
    grid: [i32; 2],
    cgrid: [i32; 2],
    mode: u32,
    fine: u32,
    lambda: f32,
    range: i32,
    sparse: u32,
    _pad: u32,
}

#[repr(C)]
#[derive(Clone, Copy)]
struct ComposeParams {
    size: [i32; 2],
    grid: [i32; 2],
    t: f32,
    block: f32,
    vscale: f32,
    swap_rb: f32,
}

fn bytes_of<T: Copy>(v: &T) -> &[u8] {
    unsafe { std::slice::from_raw_parts(v as *const T as *const u8, std::mem::size_of::<T>()) }
}

#[derive(Clone, Copy)]
struct Level {
    w: u32,
    h: u32,
    gw: u32,
    gh: u32,
}

fn levels_for(w: u32, h: u32) -> Vec<Level> {
    let mut out = Vec::new();
    let (mut lw, mut lh) = (w, h);
    loop {
        out.push(Level { w: lw, h: lh, gw: lw.div_ceil(BLOCK), gh: lh.div_ceil(BLOCK) });
        if lw.min(lh) / 2 < MIN_LEVEL || out.len() == 6 {
            break;
        }
        lw = lw.div_ceil(2);
        lh = lh.div_ceil(2);
    }
    out
}

struct Img {
    device: Arc<DeviceData>,
    image: vk::Image,
    mem: vk::DeviceMemory,
    view: vk::ImageView,
}

impl Img {
    fn empty(device: Arc<DeviceData>) -> Self {
        Self { device, image: vk::Image::null(), mem: vk::DeviceMemory::null(), view: vk::ImageView::null() }
    }
}

impl Drop for Img {
    fn drop(&mut self) {
        let DeviceData { device, fp, .. } = &*self.device;
        unsafe {
            (fp.destroy_image_view)(*device, self.view, std::ptr::null());
            (fp.destroy_image)(*device, self.image, std::ptr::null());
            (fp.free_memory)(*device, self.mem, std::ptr::null());
        }
    }
}

struct Buf {
    device: Arc<DeviceData>,
    buf: vk::Buffer,
    mem: vk::DeviceMemory,
}

impl Drop for Buf {
    fn drop(&mut self) {
        let DeviceData { device, fp, .. } = &*self.device;
        unsafe {
            (fp.destroy_buffer)(*device, self.buf, std::ptr::null());
            (fp.free_memory)(*device, self.mem, std::ptr::null());
        }
    }
}

struct Slot {
    color: Img,
    luma: Vec<Img>,
}

struct Pass {
    pipeline: usize,
    sets: [vk::DescriptorSet; 2],
    gw: u32,
    gh: u32,
}

pub struct FrameGen {
    d: Arc<DeviceData>,
    w: u32,
    h: u32,
    levels: Vec<Level>,
    slots: Vec<Slot>,
    fields: Vec<[Img; 2]>,
    dummy: Img,
    out: Img,
    samplers: Vec<vk::Sampler>,
    set_layouts: Vec<vk::DescriptorSetLayout>,
    pipe_layouts: Vec<vk::PipelineLayout>,
    pipelines: Vec<vk::Pipeline>, // luma, down, search, median, compose
    modules: Vec<vk::ShaderModule>,
    pool: vk::DescriptorPool,
    pyr_sets: [Vec<vk::DescriptorSet>; 2],
    passes: Vec<Pass>,
    compose_sets: [vk::DescriptorSet; 2],
    ubufs: Vec<Buf>,
    newest: usize,
    layouts_initialized: bool,
}

fn check(r: vk::Result, what: &str) -> Result<(), String> {
    if r == vk::Result::SUCCESS {
        Ok(())
    } else {
        Err(format!("{what}: {r:?}"))
    }
}

impl FrameGen {
    fn mem_type(&self, bits: u32, flags: vk::MemoryPropertyFlags) -> Option<u32> {
        let m = &self.d.mem;
        (0..m.memory_type_count).find(|&i| bits & (1 << i) != 0 && m.memory_types[i as usize].property_flags.contains(flags))
    }

    unsafe fn image(&self, w: u32, h: u32, format: vk::Format, usage: vk::ImageUsageFlags) -> Result<Img, String> {
        let fp = &self.d.fp;
        let dev = self.d.device;
        let ci = vk::ImageCreateInfo::default()
            .image_type(vk::ImageType::TYPE_2D)
            .format(format)
            .extent(vk::Extent3D { width: w, height: h, depth: 1 })
            .mip_levels(1)
            .array_layers(1)
            .samples(vk::SampleCountFlags::TYPE_1)
            .tiling(vk::ImageTiling::OPTIMAL)
            .usage(usage)
            .initial_layout(vk::ImageLayout::UNDEFINED);
        let mut result = Img::empty(self.d.clone());
        check((fp.create_image)(dev, &ci, std::ptr::null(), &mut result.image), "vkCreateImage")?;
        let mut req = vk::MemoryRequirements::default();
        (fp.get_image_memory_requirements)(dev, result.image, &mut req);
        let ty = self.mem_type(req.memory_type_bits, vk::MemoryPropertyFlags::DEVICE_LOCAL).ok_or("no device-local memory type")?;
        let ai = vk::MemoryAllocateInfo::default().allocation_size(req.size).memory_type_index(ty);
        check((fp.allocate_memory)(dev, &ai, std::ptr::null(), &mut result.mem), "vkAllocateMemory")?;
        check((fp.bind_image_memory)(dev, result.image, result.mem, 0), "vkBindImageMemory")?;
        let vi = vk::ImageViewCreateInfo::default()
            .image(result.image)
            .view_type(vk::ImageViewType::TYPE_2D)
            .format(format)
            .subresource_range(color_range());
        check((fp.create_image_view)(dev, &vi, std::ptr::null(), &mut result.view), "vkCreateImageView")?;
        Ok(result)
    }

    unsafe fn host_buffer(&self, size: u64, usage: vk::BufferUsageFlags, data: Option<&[u8]>) -> Result<Buf, String> {
        let fp = &self.d.fp;
        let dev = self.d.device;
        let ci = vk::BufferCreateInfo::default().size(size).usage(usage).sharing_mode(vk::SharingMode::EXCLUSIVE);
        let mut result = Buf { device: self.d.clone(), buf: vk::Buffer::null(), mem: vk::DeviceMemory::null() };
        check((fp.create_buffer)(dev, &ci, std::ptr::null(), &mut result.buf), "vkCreateBuffer")?;
        let mut req = vk::MemoryRequirements::default();
        (fp.get_buffer_memory_requirements)(dev, result.buf, &mut req);
        let ty = self
            .mem_type(req.memory_type_bits, vk::MemoryPropertyFlags::HOST_VISIBLE | vk::MemoryPropertyFlags::HOST_COHERENT)
            .ok_or("no host-visible memory type")?;
        let ai = vk::MemoryAllocateInfo::default().allocation_size(req.size).memory_type_index(ty);
        check((fp.allocate_memory)(dev, &ai, std::ptr::null(), &mut result.mem), "vkAllocateMemory")?;
        check((fp.bind_buffer_memory)(dev, result.buf, result.mem, 0), "vkBindBufferMemory")?;
        if let Some(bytes) = data {
            let mut ptr = std::ptr::null_mut();
            check((fp.map_memory)(dev, result.mem, 0, size, vk::MemoryMapFlags::empty(), &mut ptr), "vkMapMemory")?;
            std::ptr::copy_nonoverlapping(bytes.as_ptr(), ptr as *mut u8, bytes.len());
            (fp.unmap_memory)(dev, result.mem);
        }
        Ok(result)
    }

    unsafe fn set_layout(&mut self, types: &[vk::DescriptorType]) -> Result<vk::DescriptorSetLayout, String> {
        let bindings: Vec<vk::DescriptorSetLayoutBinding> = types
            .iter()
            .enumerate()
            .map(|(i, &t)| {
                vk::DescriptorSetLayoutBinding::default()
                    .binding(i as u32)
                    .descriptor_type(t)
                    .descriptor_count(1)
                    .stage_flags(vk::ShaderStageFlags::COMPUTE)
            })
            .collect();
        let ci = vk::DescriptorSetLayoutCreateInfo::default().bindings(&bindings);
        let mut l = vk::DescriptorSetLayout::null();
        check((self.d.fp.create_descriptor_set_layout)(self.d.device, &ci, std::ptr::null(), &mut l), "vkCreateDescriptorSetLayout")?;
        self.set_layouts.push(l);
        Ok(l)
    }

    unsafe fn pipeline(&mut self, code: &[u8], entry: &std::ffi::CStr, layout: vk::DescriptorSetLayout) -> Result<(), String> {
        let fp = &self.d.fp;
        let dev = self.d.device;
        let words = spirv(code);
        let mci = vk::ShaderModuleCreateInfo::default().code(&words);
        let mut module = vk::ShaderModule::null();
        check((fp.create_shader_module)(dev, &mci, std::ptr::null(), &mut module), "vkCreateShaderModule")?;
        self.modules.push(module);
        let layouts = [layout];
        let pli = vk::PipelineLayoutCreateInfo::default().set_layouts(&layouts);
        let mut pl = vk::PipelineLayout::null();
        check((fp.create_pipeline_layout)(dev, &pli, std::ptr::null(), &mut pl), "vkCreatePipelineLayout")?;
        self.pipe_layouts.push(pl);
        let stage = vk::PipelineShaderStageCreateInfo::default().stage(vk::ShaderStageFlags::COMPUTE).module(module).name(entry);
        let ci = vk::ComputePipelineCreateInfo::default().stage(stage).layout(pl);
        let mut p = vk::Pipeline::null();
        let result = (fp.create_compute_pipelines)(dev, vk::PipelineCache::null(), 1, &ci, std::ptr::null(), &mut p);
        if p != vk::Pipeline::null() {
            self.pipelines.push(p);
        }
        check(result, "vkCreateComputePipelines")
    }

    unsafe fn alloc_set(&self, layout: vk::DescriptorSetLayout) -> Result<vk::DescriptorSet, String> {
        let layouts = [layout];
        let ai = vk::DescriptorSetAllocateInfo::default().descriptor_pool(self.pool).set_layouts(&layouts);
        let mut s = vk::DescriptorSet::null();
        check((self.d.fp.allocate_descriptor_sets)(self.d.device, &ai, &mut s), "vkAllocateDescriptorSets")?;
        Ok(s)
    }

    /// Write bindings 0..n of `set`. Each entry is an image view (sampled or
    /// storage), a sampler, or a uniform buffer.
    unsafe fn write_set(&self, set: vk::DescriptorSet, entries: &[Bind]) {
        let infos: Vec<(Option<vk::DescriptorImageInfo>, Option<vk::DescriptorBufferInfo>)> = entries
            .iter()
            .map(|e| match *e {
                Bind::Sampled(v) | Bind::Storage(v) => (
                    Some(vk::DescriptorImageInfo { sampler: vk::Sampler::null(), image_view: v, image_layout: vk::ImageLayout::GENERAL }),
                    None,
                ),
                Bind::Sampler(s) => (
                    Some(vk::DescriptorImageInfo { sampler: s, image_view: vk::ImageView::null(), image_layout: vk::ImageLayout::UNDEFINED }),
                    None,
                ),
                Bind::Uniform(b) => (None, Some(vk::DescriptorBufferInfo { buffer: b, offset: 0, range: vk::WHOLE_SIZE })),
            })
            .collect();
        let writes: Vec<vk::WriteDescriptorSet> = entries
            .iter()
            .zip(&infos)
            .enumerate()
            .map(|(i, (e, (img, buf)))| {
                let w = vk::WriteDescriptorSet::default().dst_set(set).dst_binding(i as u32).descriptor_count(1);
                let ty = match e {
                    Bind::Sampled(_) => vk::DescriptorType::SAMPLED_IMAGE,
                    Bind::Storage(_) => vk::DescriptorType::STORAGE_IMAGE,
                    Bind::Sampler(_) => vk::DescriptorType::SAMPLER,
                    Bind::Uniform(_) => vk::DescriptorType::UNIFORM_BUFFER,
                };
                let mut w = w.descriptor_type(ty);
                if let Some(ii) = img {
                    w.p_image_info = ii as *const _;
                }
                if let Some(bi) = buf {
                    w.p_buffer_info = bi as *const _;
                }
                w
            })
            .collect();
        (self.d.fp.update_descriptor_sets)(self.d.device, writes.len() as u32, writes.as_ptr(), 0, std::ptr::null());
    }

    pub unsafe fn new(
        d: Arc<DeviceData>,
        format: vk::Format,
        extent: vk::Extent2D,
    ) -> Result<Self, String> {
        let (w, h) = (extent.width, extent.height);
        if w < 64 || h < 64 {
            return Err(format!("{w}x{h} is too small"));
        }
        let dev = d.device;

        let levels = levels_for(w, h);
        // Same rule as the app (engine::search_level): the smallest level whose
        // short side is at least max(180, short side / 6).
        let need = 180.max(w.min(h) / 6);
        let finest = levels.iter().rposition(|l| l.w.min(l.h) >= need).unwrap_or(0).min(levels.len() - 2);
        let (slot_format, swap_rb) = match format {
            vk::Format::B8G8R8A8_UNORM | vk::Format::B8G8R8A8_SRGB => (vk::Format::B8G8R8A8_UNORM, true),
            _ => (vk::Format::R8G8B8A8_UNORM, false),
        };
        let mut g = FrameGen {
            d: d.clone(),
            w,
            h,
            levels: levels.clone(),
            slots: Vec::new(),
            fields: Vec::new(),
            dummy: Img::empty(d.clone()),
            out: Img::empty(d.clone()),
            samplers: Vec::new(),
            set_layouts: Vec::new(),
            pipe_layouts: Vec::new(),
            pipelines: Vec::new(),
            modules: Vec::new(),
            pool: vk::DescriptorPool::null(),
            pyr_sets: [Vec::new(), Vec::new()],
            passes: Vec::new(),
            compose_sets: [vk::DescriptorSet::null(); 2],
            ubufs: Vec::new(),
            newest: 1,
            layouts_initialized: false,
        };

        use vk::DescriptorType as T;
        use vk::ImageUsageFlags as U;
        // Images.
        for _ in 0..2 {
            let color = g.image(w, h, slot_format, U::SAMPLED | U::TRANSFER_DST)?;
            let mut luma = Vec::new();
            for lv in &levels {
                luma.push(g.image(lv.w, lv.h, vk::Format::R32_SFLOAT, U::SAMPLED | U::STORAGE)?);
            }
            g.slots.push(Slot { color, luma });
        }
        for lv in &levels {
            let a = g.image(lv.gw, lv.gh, vk::Format::R32G32B32A32_SFLOAT, U::SAMPLED | U::STORAGE)?;
            let b = g.image(lv.gw, lv.gh, vk::Format::R32G32B32A32_SFLOAT, U::SAMPLED | U::STORAGE)?;
            g.fields.push([a, b]);
        }
        g.dummy = g.image(1, 1, vk::Format::R32G32B32A32_SFLOAT, U::SAMPLED | U::STORAGE)?;
        g.out = g.image(w, h, vk::Format::R8G8B8A8_UNORM, U::STORAGE | U::TRANSFER_SRC)?;

        let sci = vk::SamplerCreateInfo::default()
            .mag_filter(vk::Filter::LINEAR)
            .min_filter(vk::Filter::LINEAR)
            .mipmap_mode(vk::SamplerMipmapMode::NEAREST)
            .address_mode_u(vk::SamplerAddressMode::CLAMP_TO_EDGE)
            .address_mode_v(vk::SamplerAddressMode::CLAMP_TO_EDGE)
            .address_mode_w(vk::SamplerAddressMode::CLAMP_TO_EDGE)
            .max_lod(0.0);
        let mut smp = vk::Sampler::null();
        check((d.fp.create_sampler)(dev, &sci, std::ptr::null(), &mut smp), "vkCreateSampler")?;
        g.samplers.push(smp);

        // Pipelines.
        let pyr_l = g.set_layout(&[T::SAMPLED_IMAGE, T::STORAGE_IMAGE])?;
        let me_l = g.set_layout(&[T::SAMPLED_IMAGE, T::SAMPLED_IMAGE, T::SAMPLED_IMAGE, T::SAMPLED_IMAGE, T::STORAGE_IMAGE, T::UNIFORM_BUFFER, T::SAMPLER])?;
        let co_l = g.set_layout(&[
            T::SAMPLED_IMAGE,
            T::SAMPLED_IMAGE,
            T::SAMPLED_IMAGE,
            T::SAMPLED_IMAGE,
            T::SAMPLED_IMAGE,
            T::SAMPLER,
            T::STORAGE_IMAGE,
            T::UNIFORM_BUFFER,
            T::SAMPLER,
        ])?;
        let hw = d.float_filter;
        g.pipeline(PYRAMID, c"luma", pyr_l)?;
        g.pipeline(PYRAMID, c"down", pyr_l)?;
        g.pipeline(if hw { MOTION_HW } else { MOTION }, c"search", me_l)?;
        g.pipeline(if hw { MOTION_HW } else { MOTION }, c"median", me_l)?;
        g.pipeline(if hw { COMPOSE_HW } else { COMPOSE }, c"compose", co_l)?;

        let sizes = [
            vk::DescriptorPoolSize { ty: T::SAMPLED_IMAGE, descriptor_count: 1024 },
            vk::DescriptorPoolSize { ty: T::STORAGE_IMAGE, descriptor_count: 256 },
            vk::DescriptorPoolSize { ty: T::UNIFORM_BUFFER, descriptor_count: 256 },
            vk::DescriptorPoolSize { ty: T::SAMPLER, descriptor_count: 256 },
        ];
        let pci = vk::DescriptorPoolCreateInfo::default().max_sets(256).pool_sizes(&sizes);
        check((d.fp.create_descriptor_pool)(dev, &pci, std::ptr::null(), &mut g.pool), "vkCreateDescriptorPool")?;

        // Pyramid sets.
        for s in 0..2 {
            let mut sets = Vec::new();
            for l in 0..levels.len() {
                let set = g.alloc_set(pyr_l)?;
                let src = if l == 0 { g.slots[s].color.view } else { g.slots[s].luma[l - 1].view };
                g.write_set(set, &[Bind::Sampled(src), Bind::Storage(g.slots[s].luma[l].view)]);
                sets.push(set);
            }
            g.pyr_sets[s] = sets;
        }

        // Motion passes, coarsest to finest (final field: [l][0], finest [finest][1]).
        let nl = levels.len();
        for l in (finest..nl).rev() {
            let lv = levels[l];
            let cg = if l + 1 < nl { (levels[l + 1].gw, levels[l + 1].gh) } else { (1, 1) };
            let coarse = if l + 1 < nl { g.fields[l + 1][0].view } else { g.dummy.view };
            let mut steps: Vec<(u32, vk::ImageView, vk::ImageView, usize)> = vec![
                (if l + 1 == nl { 0 } else { 1 }, g.dummy.view, g.fields[l][0].view, 2),
                (2, g.fields[l][0].view, g.fields[l][1].view, 2),
                (2, g.fields[l][1].view, g.fields[l][0].view, 2),
            ];
            if l == finest {
                steps.push((2, g.fields[l][0].view, g.fields[l][1].view, 3));
            }
            for (mode, prev, dst, pipe) in steps {
                let p = MeParams {
                    lsize: [lv.w as i32, lv.h as i32],
                    grid: [lv.gw as i32, lv.gh as i32],
                    cgrid: [cg.0 as i32, cg.1 as i32],
                    mode,
                    fine: (l == finest) as u32,
                    lambda: LAMBDA,
                    range: COARSE_RANGE,
                    sparse: (l <= finest + 1) as u32,
                    _pad: 0,
                };
                let ub = g.host_buffer(std::mem::size_of::<MeParams>() as u64, vk::BufferUsageFlags::UNIFORM_BUFFER, Some(bytes_of(&p)))?;
                let mut sets = [vk::DescriptorSet::null(); 2];
                for b in 0..2 {
                    let (sa, sb) = (1 - b, b);
                    let set = g.alloc_set(me_l)?;
                    g.write_set(
                        set,
                        &[
                            Bind::Sampled(g.slots[sa].luma[l].view),
                            Bind::Sampled(g.slots[sb].luma[l].view),
                            Bind::Sampled(prev),
                            Bind::Sampled(coarse),
                            Bind::Storage(dst),
                            Bind::Uniform(ub.buf),
                            Bind::Sampler(smp),
                        ],
                    );
                    sets[b] = set;
                }
                g.ubufs.push(ub);
                g.passes.push(Pass { pipeline: pipe, sets, gw: lv.gw, gh: lv.gh });
            }
        }

        let flv = levels[finest];
        let scale = (1u32 << finest) as f32;
        let cp = ComposeParams {
            size: [w as i32, h as i32],
            grid: [flv.gw as i32, flv.gh as i32],
            t: 0.5,
            block: BLOCK as f32 * scale,
            vscale: scale,
            swap_rb: if swap_rb { 1.0 } else { 0.0 },
        };
        let cub = g.host_buffer(std::mem::size_of::<ComposeParams>() as u64, vk::BufferUsageFlags::UNIFORM_BUFFER, Some(bytes_of(&cp)))?;
        for b in 0..2 {
            let (sa, sb) = (1 - b, b);
            let set = g.alloc_set(co_l)?;
            g.write_set(
                set,
                &[
                    Bind::Sampled(g.slots[sa].color.view),
                    Bind::Sampled(g.slots[sb].color.view),
                    Bind::Sampled(g.slots[sa].luma[0].view),
                    Bind::Sampled(g.slots[sb].luma[0].view),
                    Bind::Sampled(g.fields[finest][1].view),
                    Bind::Sampler(smp),
                    Bind::Storage(g.out.view),
                    Bind::Uniform(cub.buf),
                    Bind::Sampler(smp),
                ],
            );
            g.compose_sets[b] = set;
        }
        g.ubufs.push(cub);

        Ok(g)
    }

    unsafe fn initialize_layouts(&self, cmd: vk::CommandBuffer) {
        let mut images = vec![self.dummy.image, self.out.image];
        for slot in &self.slots {
            images.push(slot.color.image);
            images.extend(slot.luma.iter().map(|image| image.image));
        }
        for field in &self.fields {
            images.extend(field.iter().map(|image| image.image));
        }
        for image in images {
            self.image_barrier(cmd, image, vk::ImageLayout::UNDEFINED, vk::ImageLayout::GENERAL,
                vk::PipelineStageFlags::TOP_OF_PIPE,
                vk::PipelineStageFlags::COMPUTE_SHADER | vk::PipelineStageFlags::TRANSFER,
                vk::AccessFlags::empty(),
                vk::AccessFlags::SHADER_READ | vk::AccessFlags::SHADER_WRITE | vk::AccessFlags::TRANSFER_WRITE);
        }
    }

    #[allow(clippy::too_many_arguments)]
    unsafe fn image_barrier(
        &self,
        cmd: vk::CommandBuffer,
        image: vk::Image,
        old: vk::ImageLayout,
        new: vk::ImageLayout,
        src_stage: vk::PipelineStageFlags,
        dst_stage: vk::PipelineStageFlags,
        src: vk::AccessFlags,
        dst: vk::AccessFlags,
    ) {
        let b = vk::ImageMemoryBarrier::default()
            .old_layout(old)
            .new_layout(new)
            .src_access_mask(src)
            .dst_access_mask(dst)
            .src_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
            .dst_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
            .image(image)
            .subresource_range(color_range());
        (self.d.fp.cmd_pipeline_barrier)(cmd, src_stage, dst_stage, vk::DependencyFlags::empty(), 0, std::ptr::null(), 0, std::ptr::null(), 1, &b);
    }

    unsafe fn memory_barrier(&self, cmd: vk::CommandBuffer, src_stage: vk::PipelineStageFlags, dst_stage: vk::PipelineStageFlags, src: vk::AccessFlags, dst: vk::AccessFlags) {
        let b = vk::MemoryBarrier::default().src_access_mask(src).dst_access_mask(dst);
        (self.d.fp.cmd_pipeline_barrier)(cmd, src_stage, dst_stage, vk::DependencyFlags::empty(), 1, &b, 0, std::ptr::null(), 0, std::ptr::null());
    }

    unsafe fn compute_barrier(&self, cmd: vk::CommandBuffer) {
        self.memory_barrier(
            cmd,
            vk::PipelineStageFlags::COMPUTE_SHADER,
            vk::PipelineStageFlags::COMPUTE_SHADER,
            vk::AccessFlags::SHADER_WRITE,
            vk::AccessFlags::SHADER_READ | vk::AccessFlags::SHADER_WRITE,
        );
    }

    unsafe fn dispatch(&self, cmd: vk::CommandBuffer, pipe: usize, set: vk::DescriptorSet, x: u32, y: u32) {
        let fp = &self.d.fp;
        (fp.cmd_bind_pipeline)(cmd, vk::PipelineBindPoint::COMPUTE, self.pipelines[pipe]);
        (fp.cmd_bind_descriptor_sets)(cmd, vk::PipelineBindPoint::COMPUTE, self.pipe_layouts[pipe], 0, 1, &set, 0, std::ptr::null());
        (fp.cmd_dispatch)(cmd, x, y, 1);
        self.compute_barrier(cmd);
    }

    unsafe fn copy_full(&self, cmd: vk::CommandBuffer, src: vk::Image, src_layout: vk::ImageLayout, dst: vk::Image, dst_layout: vk::ImageLayout) {
        let layers = vk::ImageSubresourceLayers { aspect_mask: vk::ImageAspectFlags::COLOR, mip_level: 0, base_array_layer: 0, layer_count: 1 };
        let region = vk::ImageCopy {
            src_subresource: layers,
            src_offset: vk::Offset3D::default(),
            dst_subresource: layers,
            dst_offset: vk::Offset3D::default(),
            extent: vk::Extent3D { width: self.w, height: self.h, depth: 1 },
        };
        (self.d.fp.cmd_copy_image)(cmd, src, src_layout, dst, dst_layout, 1, &region);
    }

    // Carry the centre HUD through as pixels from the current source. The
    // surrounding scene still uses the upstream Ghostframe compute output.
    unsafe fn copy_crosshair(&self, cmd: vk::CommandBuffer, source: vk::Image, target: vk::Image, radius: u32) {
        let radius = radius.clamp(24, 128).min(self.w.min(self.h) / 2);
        let offset = vk::Offset3D {
            x: (self.w / 2 - radius) as i32,
            y: (self.h / 2 - radius) as i32,
            z: 0,
        };
        let layers = vk::ImageSubresourceLayers::default().aspect_mask(vk::ImageAspectFlags::COLOR).layer_count(1);
        let region = vk::ImageCopy::default().src_subresource(layers).dst_subresource(layers)
            .src_offset(offset).dst_offset(offset)
            .extent(vk::Extent3D { width: radius * 2, height: radius * 2, depth: 1 });
        (self.d.fp.cmd_copy_image)(cmd, source, vk::ImageLayout::TRANSFER_SRC_OPTIMAL,
            target, vk::ImageLayout::TRANSFER_DST_OPTIMAL, 1, &region);
    }

    /// Record the current source and, if requested, its midpoint with the previous source.
    pub unsafe fn record(&self, cmd: vk::CommandBuffer, real: vk::Image, target: vk::Image, crosshair_radius: u32) {
        if !self.layouts_initialized {
            self.initialize_layouts(cmd);
        }
        let nb = 1 - self.newest;
        use vk::AccessFlags as A;
        use vk::ImageLayout as L;
        use vk::PipelineStageFlags as S;

        // 1. Copy the game's frame into our slot.
        self.image_barrier(cmd, real, L::PRESENT_SRC_KHR, L::TRANSFER_SRC_OPTIMAL, S::ALL_COMMANDS, S::TRANSFER, A::MEMORY_WRITE, A::TRANSFER_READ);
        self.memory_barrier(cmd, S::COMPUTE_SHADER, S::TRANSFER, A::SHADER_READ, A::TRANSFER_WRITE);
        self.memory_barrier(cmd, S::COMPUTE_SHADER, S::COMPUTE_SHADER, A::SHADER_READ | A::SHADER_WRITE, A::SHADER_READ | A::SHADER_WRITE);
        self.copy_full(cmd, real, L::TRANSFER_SRC_OPTIMAL, self.slots[nb].color.image, L::GENERAL);
        self.memory_barrier(cmd, S::TRANSFER, S::COMPUTE_SHADER, A::TRANSFER_WRITE, A::SHADER_READ);

        // 2. Its luma pyramid.
        for (l, lv) in self.levels.iter().enumerate() {
            self.dispatch(cmd, if l == 0 { 0 } else { 1 }, self.pyr_sets[nb][l], lv.w.div_ceil(16), lv.h.div_ceil(16));
        }

        // 3. Motion search and the in-between frame, into a swapchain image.
        if target != vk::Image::null() {
            for p in &self.passes {
                // search (2): one workgroup per block; median (3): 8x8 blocks per group
                if p.pipeline == 2 {
                    self.dispatch(cmd, p.pipeline, p.sets[nb], p.gw, p.gh);
                } else {
                    self.dispatch(cmd, p.pipeline, p.sets[nb], p.gw.div_ceil(8), p.gh.div_ceil(8));
                }
            }
            self.dispatch(cmd, 4, self.compose_sets[nb], self.w.div_ceil(16), self.h.div_ceil(16));
            self.memory_barrier(cmd, S::COMPUTE_SHADER, S::TRANSFER, A::SHADER_WRITE, A::TRANSFER_READ);
            self.image_barrier(cmd, target, L::UNDEFINED, L::TRANSFER_DST_OPTIMAL, S::TRANSFER, S::TRANSFER, A::empty(), A::TRANSFER_WRITE);
            self.copy_full(cmd, self.out.image, L::GENERAL, target, L::TRANSFER_DST_OPTIMAL);
            // The centre writes overlap the full synthetic-image copy.
            self.memory_barrier(cmd, S::TRANSFER, S::TRANSFER, A::TRANSFER_WRITE, A::TRANSFER_WRITE);
            self.copy_crosshair(cmd, real, target, crosshair_radius);
            self.image_barrier(cmd, target, L::TRANSFER_DST_OPTIMAL, L::PRESENT_SRC_KHR, S::TRANSFER, S::BOTTOM_OF_PIPE, A::TRANSFER_WRITE, A::empty());
            self.memory_barrier(cmd, S::TRANSFER, S::COMPUTE_SHADER, A::TRANSFER_READ, A::SHADER_WRITE);
        }
        self.image_barrier(cmd, real, L::TRANSFER_SRC_OPTIMAL, L::PRESENT_SRC_KHR, S::TRANSFER, S::BOTTOM_OF_PIPE, A::TRANSFER_READ, A::empty());
    }

    /// Advance the history only after the host submitted the commands successfully.
    pub fn commit(&mut self) {
        self.newest = 1 - self.newest;
        self.layouts_initialized = true;
    }
}

impl Drop for FrameGen {
    fn drop(&mut self) {
        // The caller retires outstanding submissions before dropping the core.
        unsafe {
            let DeviceData { device, fp, .. } = &*self.d;
            (fp.destroy_descriptor_pool)(*device, self.pool, std::ptr::null());
            for &pipeline in &self.pipelines {
                (fp.destroy_pipeline)(*device, pipeline, std::ptr::null());
            }
            for &layout in &self.pipe_layouts {
                (fp.destroy_pipeline_layout)(*device, layout, std::ptr::null());
            }
            for &module in &self.modules {
                (fp.destroy_shader_module)(*device, module, std::ptr::null());
            }
            for &layout in &self.set_layouts {
                (fp.destroy_descriptor_set_layout)(*device, layout, std::ptr::null());
            }
            for &sampler in &self.samplers {
                (fp.destroy_sampler)(*device, sampler, std::ptr::null());
            }
        }
    }
}

enum Bind {
    Sampled(vk::ImageView),
    Storage(vk::ImageView),
    Sampler(vk::Sampler),
    Uniform(vk::Buffer),
}

fn color_range() -> vk::ImageSubresourceRange {
    vk::ImageSubresourceRange { aspect_mask: vk::ImageAspectFlags::COLOR, base_mip_level: 0, level_count: 1, base_array_layer: 0, layer_count: 1 }
}
