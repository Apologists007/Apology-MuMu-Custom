mod fg;

use ash::vk;
use std::{ffi::c_char, sync::Arc};

struct DeviceData {
    device: vk::Device,
    fp: ash::DeviceFnV1_0,
    mem: vk::PhysicalDeviceMemoryProperties,
    float_filter: bool,
}

#[no_mangle]
unsafe extern "C" fn apology_ghostframe_create(
    device: vk::Device,
    get_device_proc_addr: vk::PFN_vkGetDeviceProcAddr,
    mem: &vk::PhysicalDeviceMemoryProperties,
    float_filter: u32,
    format: vk::Format,
    width: u32,
    height: u32,
    error: *mut c_char,
    error_capacity: usize,
) -> *mut fg::FrameGen {
    let data = DeviceData {
        device,
        fp: ash::DeviceFnV1_0::load(|name| {
            get_device_proc_addr(device, name.as_ptr()).map_or(std::ptr::null(), |f| f as *const _)
        }),
        mem: *mem,
        float_filter: float_filter != 0,
    };
    match fg::FrameGen::new(Arc::new(data), format, vk::Extent2D { width, height }) {
        Ok(core) => Box::into_raw(Box::new(core)),
        Err(message) => {
            if error_capacity > 0 {
                let length = message.len().min(error_capacity - 1);
                std::ptr::copy_nonoverlapping(message.as_ptr(), error.cast(), length);
                *error.add(length) = 0;
            }
            std::ptr::null_mut()
        }
    }
}

#[no_mangle]
unsafe extern "C" fn apology_ghostframe_record(
    core: &fg::FrameGen,
    command: vk::CommandBuffer,
    source: vk::Image,
    generated: vk::Image,
    reticle: &[f32; 6],
) {
    core.record(command, source, generated, reticle);
}

#[no_mangle]
unsafe extern "C" fn apology_ghostframe_commit(core: &mut fg::FrameGen, generated: u32) {
    core.commit(generated != 0);
}

#[no_mangle]
unsafe extern "C" fn apology_ghostframe_destroy(core: *mut fg::FrameGen) {
    if !core.is_null() {
        drop(Box::from_raw(core));
    }
}
