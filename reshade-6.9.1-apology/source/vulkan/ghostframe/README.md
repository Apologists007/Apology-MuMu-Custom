# Ghostframe in Apology

This Windows x64 backend uses the MIT-licensed code from [Ghostframe](https://github.com/Lyamon4/ghostframe/tree/2d04c0fddf1af00a2cd9810dc62c7ccdbbb150a9). ReShade runs its effects once on original frames, then supplies the Vulkan command buffer and handles acquisition and presentation. Apology keeps Ghostframe's luminance and motion shaders. The final composition blends a small, feathered reticle mask from the current original. The external Qt reticle stays outside the Vulkan input.

Build with a stable MSVC Rust toolchain and the normal ReShade build environment.

    .\reshade-6.9.1-apology\build-apology.ps1 -FrameGeneration

Open F6 → Performance → Генерация кадров. Both DLLs must use IPC v5.

- Off starts each renderer session. No FG pipeline is started in this mode.
- Auto budgets frames against the source cadence and display refresh. It adds no wait between synthetic and original presents.
- Smooth uses the display cadence to target half refresh for the source and deliberately spaces the pair in IMMEDIATE mode.
- Low Latency uses a stricter GPU deadline and omits that wait.
- Unlimited ×2 attempts one intermediate per source regardless of refresh. It skips generation on a busy submission or when the GPU estimate no longer fits the source interval. It adds no deliberate wait between presents.

An optional source cap applies only while FG is enabled. It paces Vulkan submissions without changing the emulator limit. Off or removal of the cap restores the existing engine behaviour. Smooth also keeps its half-refresh target when a higher preset is selected.

Optional HUD rows distinguish successful Vulkan submissions, separate skip reasons, GPU timestamp duration for the FG submission, and CPU present intervals. Use PresentMon separately to inspect display events. Tearing or composition can produce display events that do not represent complete scanouts. Standoff 2 input and simulation still run at the original rate.
