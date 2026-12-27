# Ghostframe in Apology

This Windows x64 backend uses the MIT-licensed code from [Ghostframe](https://github.com/Lyamon4/ghostframe/tree/2d04c0fddf1af00a2cd9810dc62c7ccdbbb150a9). The WGSL sources are unmodified. ReShade supplies the command buffers and owns image acquisition, synchronization and presentation. The Vulkan backend copies a small centre region from the current source into the generated image to keep the reticle stable.

Build with a stable MSVC Rust toolchain and the normal ReShade build environment.

    .\reshade-6.9.1-apology\build-apology.ps1 -FrameGeneration

Open F6 → Performance → Генерация кадров. The current renderer starts with FG off. Auto allocates intermediate frames based on the measured source cadence and display refresh. The 2× mode paces source presentations to half refresh and attempts one intermediate per source. On a 180 Hz display the 2× target is 90 source and 90 intermediate frames. In IMMEDIATE mode a successful intermediate present gets a short display slot before the source frame. The FPS overlay counts accepted Vulkan presentations separately by type.

The centre patch protects embedded crosshairs inside the supported SDR Vulkan image. The Apology Rainbow and Multiple crosshairs are separate desktop overlays outside the Vulkan input.
