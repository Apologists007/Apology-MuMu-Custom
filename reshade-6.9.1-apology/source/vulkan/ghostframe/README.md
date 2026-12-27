# Ghostframe in Apology

This Windows x64 backend uses the MIT-licensed code from [Ghostframe](https://github.com/Lyamon4/ghostframe/tree/2d04c0fddf1af00a2cd9810dc62c7ccdbbb150a9). The WGSL sources are unmodified. ReShade supplies the command buffers and owns image acquisition, synchronization and presentation. The Vulkan backend copies a small centre region from the current source into the generated image to keep the reticle stable.

Build with a stable MSVC Rust toolchain and the normal ReShade build environment.

    .\reshade-6.9.1-apology\build-apology.ps1 -FrameGeneration

Open F6 → Performance → Генерация кадров. FG starts off and applies to the current renderer process. It allocates intermediate frames based on the measured source cadence and display refresh. A 180 Hz display can receive 90 source and 90 intermediate frames, or about 120 source and 60 intermediate frames when the application supplies 120 FPS. In IMMEDIATE mode a successful intermediate present gets a short display slot before the source frame. The FPS overlay counts accepted Vulkan presentations separately by type.

The centre patch protects embedded crosshairs inside the supported SDR Vulkan image. The Apology Rainbow and Multiple crosshairs are separate desktop overlays outside the Vulkan input.
