// Headless single-recording entry point using the wcap capture/encoder pipeline.
#include "wcap/wcap.h"
#include "wcap/wcap_config.h"
#include "wcap/wcap_audio_capture.h"
#include "wcap/wcap_screen_capture.h"
#include "wcap/wcap_encoder.h"
#include <dxgi1_6.h>

#pragma comment(lib, "ntdll")
#pragma comment(lib, "user32")
#pragma comment(lib, "dxgi")
#pragma comment(lib, "d3dcompiler")
#pragma comment(lib, "d3d11")
#pragma comment(lib, "dwmapi")
#pragma comment(lib, "mfplat")
#pragma comment(lib, "mfuuid")
#pragma comment(lib, "mfreadwrite")
#pragma comment(lib, "evr")
#pragma comment(lib, "strmiids")
#pragma comment(lib, "ksuser")
#pragma comment(lib, "mmdevapi")
#pragma comment(lib, "ole32")
#pragma comment(lib, "oleaut32")
#pragma comment(lib, "wmcodecdspuuid")
#pragma comment(lib, "avrt")
#pragma comment(lib, "OneCore")
#pragma comment(lib, "CoreMessaging")

__declspec(dllexport) DWORD NvOptimusEnablement = 1;

static HWND root, canvas;
static DWORD canvasPid, rootPid;
static Config config;
static AudioCapture audio;
static ScreenCapture capture;
static Encoder encoder;
static UINT64 frequency, lastFrame, nextFrame;
static unsigned frames, dropped, received, skipped, emptyPolls, phaseShifts;
static LONG width, height;
static unsigned exitReason;
static HANDLE stopEvent;
static DWORD captureThread;
static bool paced, fellBack;

static bool AcceptTimestamp(UINT64 time)
{
    ++received;
    UINT64 interval = MF_UNITS_PER_SECOND / config.VideoMaxFramerate;
    if (time <= lastFrame || (!paced && time + interval / 12 < nextFrame)) {
        ++skipped;
        return false;
    }
    return WaitForSingleObject(stopEvent, 0) != WAIT_OBJECT_0;
}

static bool SchedulePoll(HANDLE clock, LONGLONG *deadline, LONGLONG period)
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    *deadline += period;
    if (*deadline <= now.QuadPart) *deadline = now.QuadPart + period;
    LARGE_INTEGER due = {
        .QuadPart = -max(1LL, MFllMulDiv(*deadline - now.QuadPart, MF_UNITS_PER_SECOND, frequency, 0))
    };
    return SetWaitableTimer(clock, &due, 0, NULL, NULL, FALSE) != FALSE;
}

static ID3D11Device *CreateDevice(void)
{
    IDXGIFactory6 *factory = NULL;
    IDXGIAdapter *adapter = NULL;
    if (SUCCEEDED(CreateDXGIFactory(&IID_IDXGIFactory6, (void **)&factory))) {
        IDXGIFactory6_EnumAdapterByGpuPreference(factory, 0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
            &IID_IDXGIAdapter, (void **)&adapter);
        IDXGIFactory6_Release(factory);
    }
    ID3D11Device *device = NULL;
    D3D11CreateDevice(adapter, adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
        NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, (D3D_FEATURE_LEVEL[]){ D3D_FEATURE_LEVEL_11_0 },
        1, D3D11_SDK_VERSION, &device, NULL, NULL);
    if (adapter) {
        DXGI_ADAPTER_DESC desc;
        if (SUCCEEDED(IDXGIAdapter_GetDesc(adapter, &desc))) {
            printf("ADAPTER %04x %08lx:%08lx\n", desc.VendorId,
                (unsigned long)desc.AdapterLuid.HighPart, (unsigned long)desc.AdapterLuid.LowPart);
        }
        IDXGIAdapter_Release(adapter);
    }
    return device;
}

static bool GameRect(RECT *rect)
{
    DWORD currentPid = 0;
    DWORD currentRootPid = 0;
    GetWindowThreadProcessId(canvas, &currentPid);
    GetWindowThreadProcessId(root, &currentRootPid);
    if (currentPid != canvasPid || currentRootPid != rootPid ||
        GetAncestor(canvas, GA_ROOT) != root || !IsWindowVisible(canvas) || IsIconic(root)) return false;
    RECT client, bounds;
    if (!GetClientRect(canvas, &client) || IsRectEmpty(&client) ||
        FAILED(DwmGetWindowAttribute(root, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds)))) return false;
    POINT origin = { 0 };
    if (!ClientToScreen(canvas, &origin)) return false;
    OffsetRect(&client, origin.x - bounds.left, origin.y - bounds.top);
    if (client.left < 0 || client.top < 0 ||
        client.right > bounds.right - bounds.left || client.bottom > bounds.bottom - bounds.top) return false;
    *rect = client;
    return true;
}

static bool OnFrame(ScreenCapture *source, ScreenCaptureFrame *frame)
{
    (void)source;
    if (!frame) {
        PostThreadMessageW(captureThread, WM_QUIT, 0, 0);
        return true;
    }
    // WGC timestamps are 100 ns and preserve synchronization with loopback audio.
    UINT64 time = frame->Time;
    UINT64 interval = MF_UNITS_PER_SECOND / config.VideoMaxFramerate;

    RECT rect;
    if (!GameRect(&rect) || rect.right - rect.left != width || rect.bottom - rect.top != height) {
        exitReason = 10;
        PostQuitMessage(0);
        return true;
    }
    D3D11_TEXTURE2D_DESC texture;
    ID3D11Texture2D_GetDesc(frame->Texture, &texture);
    if (rect.right > (LONG)min(texture.Width, frame->Width) ||
        rect.bottom > (LONG)min(texture.Height, frame->Height)) return true;

    lastFrame = time;
    if (!paced) {
        if (!nextFrame || time >= nextFrame + interval) nextFrame = time;
        nextFrame += interval;
    }
    if (Encoder_NewFrame(&encoder, frame->Texture, rect, time, MF_UNITS_PER_SECOND)) {
        if (!frames++) {
            puts("RECORDING");
            fflush(stdout);
        }
    } else {
        ++dropped;
        if (FAILED(encoder.WriteError)) {
            exitReason = 11;
            PostQuitMessage(0);
        }
    }
    return true;
}

static bool CreateWindowCapture(ID3D11Device *device, bool manual)
{
    ZeroMemory(&capture, sizeof(capture));
    if (!ScreenCapture_Create(&capture, OnFrame, manual)) return false;
    capture.AcceptTimestamp = AcceptTimestamp;
    if (ScreenCapture_CreateForWindow(&capture, device, root, false, false)) return true;
    ScreenCapture_Release(&capture);
    return false;
}

static bool CanPaceCapture(DWORD fps)
{
    if (fps > 60) return false;
    MONITORINFOEXW monitor = { .cbSize = sizeof(monitor) };
    HMONITOR display = MonitorFromWindow(root, MONITOR_DEFAULTTONEAREST);
    if (!GetMonitorInfoW(display, (MONITORINFO*)&monitor)) return false;
    DEVMODEW mode = { .dmSize = sizeof(mode) };
    return EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode) &&
        mode.dmDisplayFrequency >= 2 * fps;
}

static void DrainAudio(void)
{
    if (!encoder.StartTime) return;
    AudioCaptureData packet;
    UINT64 start = MFllMulDiv(encoder.StartTime, frequency, MF_UNITS_PER_SECOND, 0);
    while (AudioCapture_GetData(&audio, &packet, start)) {
        UINT64 timestamp = MFllMulDiv(packet.Time, MF_UNITS_PER_SECOND, frequency, 0);
        DWORD count = (DWORD)packet.Count;
        const BYTE *samples = packet.Samples;
        if (timestamp < encoder.StartTime) {
            UINT64 skip = DIV_ROUND_UP((encoder.StartTime - timestamp) * audio.Format->nSamplesPerSec,
                MF_UNITS_PER_SECOND);
            if (skip >= count) count = 0;
            else {
                count -= (DWORD)skip;
                if (samples) samples += skip * audio.Format->nBlockAlign;
                timestamp = encoder.StartTime;
            }
        }
        if (count) Encoder_NewSamples(&encoder, samples, count, timestamp, MF_UNITS_PER_SECOND);
        AudioCapture_ReleaseData(&audio, &packet);
    }
}

int64_t apology_capture_authorize_until(void);

int wmain(int argc, wchar_t **argv)
{
    if (argc != 10) return 2;
    const int64_t licenseDeadline = apology_capture_authorize_until();
    if (!licenseDeadline) return 13;
    root = (HWND)(UINT_PTR)_wcstoui64(argv[1], NULL, 16);
    canvas = (HWND)(UINT_PTR)_wcstoui64(argv[2], NULL, 16);
    DWORD parent = wcstoul(argv[3], NULL, 10);
    DWORD fps = wcstoul(argv[5], NULL, 10);
    DWORD resolution = wcstoul(argv[6], NULL, 10);
    DWORD bitrate = wcstoul(argv[7], NULL, 10);
    BOOL withAudio = wcscmp(argv[8], L"1") == 0;
    if ((fps != 30 && fps != 60 && fps != 120) ||
        (resolution != 0 && resolution != 720 && resolution != 1080) ||
        bitrate < 1 || bitrate > 100) return 2;

    GetWindowThreadProcessId(canvas, &canvasPid);
    GetWindowThreadProcessId(root, &rootPid);
    RECT rect;
    if (!canvasPid || !rootPid || !GameRect(&rect)) return 3;
    width = rect.right - rect.left;
    height = rect.bottom - rect.top;
    if (!ScreenCapture_IsSupported()) return 4;

    HANDLE owner = OpenProcess(SYNCHRONIZE, FALSE, parent);
    stopEvent = OpenEventW(SYNCHRONIZE, FALSE, argv[4]);
    if (!owner || !stopEvent) return 2;
    HANDLE waitFor[] = { stopEvent, owner, NULL };
    if (WaitForMultipleObjects(2, waitFor, FALSE, 0) != WAIT_TIMEOUT) return 9;

    WCHAR temporary[32767];
    if (_snwprintf_s(temporary, _countof(temporary), _TRUNCATE, L"%ls.partial.mp4", argv[9]) < 0) return 5;
    HANDLE reservation = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (reservation == INVALID_HANDLE_VALUE) return 5;
    CloseHandle(reservation);

    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) {
        DeleteFileW(temporary);
        return 4;
    }
    LARGE_INTEGER qpcFrequency;
    QueryPerformanceFrequency(&qpcFrequency);
    frequency = qpcFrequency.QuadPart;
    MSG queued;
    PeekMessageW(&queued, NULL, 0, 0, PM_NOREMOVE);
    captureThread = GetCurrentThreadId();

    // Limit how often a slot is returned to WGC. A full one-frame pool
    // backpressures the capture copy without changing the game's swap chain.
    HANDLE clock = CanPaceCapture(fps) ?
        CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
            TIMER_MODIFY_STATE | SYNCHRONIZE) : NULL;
    LARGE_INTEGER first = { .QuadPart = -1 };
    paced = clock && SetWaitableTimer(clock, &first, 0, NULL, NULL, FALSE);
    waitFor[2] = clock;
    DWORD waitCount = paced ? 3 : 2;

    bool captureCreated = false, captureReady = false, audioReady = false, mfReady = false;
    ID3D11Device *device = CreateDevice();
    unsigned result = 6;
    if (!device) goto done;
    result = 4;
    if (!CreateWindowCapture(device, paced)) {
        if (!paced) goto done;
        paced = false;
        waitCount = 2;
        if (!CreateWindowCapture(device, false)) goto done;
    }
    captureCreated = captureReady = true;

    config.HardwareEncoder = TRUE;
    config.VideoCodec = CONFIG_VIDEO_H264;
    config.VideoProfile = CONFIG_VIDEO_HIGH;
    config.VideoMaxFramerate = fps;
    config.VideoMaxWidth = resolution * 16 / 9;
    config.VideoMaxHeight = resolution;
    config.VideoBitrate = bitrate * 1000;
    config.VideoMaxWidth &= ~1u;
    config.GammaCorrectResize = TRUE;
    config.ImprovedColorConversion = TRUE;
    config.AudioCodec = CONFIG_AUDIO_AAC;
    config.AudioSamplerate = 48000;
    config.AudioChannels = 2;
    config.AudioBitrate = 192;

    EncoderConfig options = { .Width = width, .Height = height, .FramerateNum = fps,
        .FramerateDen = 1, .Config = &config };
    if (withAudio) {
        result = 7;
        if (!AudioCapture_CanCaptureApplicationLocal() || !AudioCapture_Start(&audio, canvas)) goto done;
        audioReady = true;
        options.AudioFormat = audio.Format;
    }
    result = 6;
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) goto done;
    mfReady = true;
    if (!Encoder_Start(&encoder, device, temporary, &options)) goto done;

    const bool licenseValid = (int64_t)GetTickCount64() < licenseDeadline;
    result = licenseValid ? 4 : 13;
    if (licenseValid && ScreenCapture_Start(&capture, false, true, false)) {
        UINT_PTR timer = SetTimer(NULL, 0, 100, NULL);
        if (timer) {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            LONGLONG deadline = now.QuadPart;
            LONGLONG period = (frequency + fps / 2) / fps;
            UINT64 videoInterval = MF_UNITS_PER_SECOND / fps;
            unsigned pollWindow = 0, misses = 0, irregular = 0;
            bool active = true;
            while (active) {
                DWORD wait = MsgWaitForMultipleObjects(waitCount, waitFor, FALSE, INFINITE, QS_ALLINPUT);
                if (paced && wait == WAIT_OBJECT_0 + 2) {
                    ScreenCaptureFrame frame;
                    if (ScreenCapture_GetFrame(&capture, &frame)) {
                        if (lastFrame) {
                            UINT64 delta = frame.Time - lastFrame;
                            if (delta < videoInterval * 4 / 5 || delta > videoInterval * 6 / 5) ++irregular;
                        }
                        OnFrame(&capture, &frame);
                        ScreenCapture_ReleaseFrame(&capture, &frame);
                    } else {
                        ++emptyPolls;
                        ++misses;
                    }
                    if (exitReason) break;
                    if (++pollWindow == 2 * fps) {
                        // A poll close to a compositor update can alternate between
                        // early and late frames. Move the phase once, then fall back
                        // to event delivery if the source still has an uneven cadence.
                        bool unstable = misses > fps / 8;
                        if (!unstable && irregular > fps / 8) {
                            if (phaseShifts) unstable = true;
                            else {
                                deadline += period / 6;
                                ++phaseShifts;
                            }
                        }
                        if (frames && unstable &&
                            WaitForMultipleObjects(2, waitFor, FALSE, 0) == WAIT_TIMEOUT) {
                            ScreenCapture_Stop(&capture);
                            ScreenCapture_Release(&capture);
                            paced = false;
                            fellBack = true;
                            waitCount = 2;
                            nextFrame = lastFrame + MF_UNITS_PER_SECOND / fps;
                            captureCreated = captureReady = CreateWindowCapture(device, false);
                            if (!captureReady || !ScreenCapture_Start(&capture, false, true, false)) {
                                exitReason = 4;
                                break;
                            }
                            continue;
                        }
                        pollWindow = misses = irregular = 0;
                    }
                    if (!SchedulePoll(clock, &deadline, period)) {
                        exitReason = 4;
                        break;
                    }
                    continue;
                }
                if (wait != WAIT_OBJECT_0 + waitCount) break;
                MSG msg;
                while (WaitForMultipleObjects(2, waitFor, FALSE, 0) == WAIT_TIMEOUT &&
                       PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
                    if (msg.message == WM_QUIT) {
                        active = false;
                        break;
                    }
                    if (msg.message == WM_TIMER && msg.hwnd == NULL && msg.wParam == timer) {
                        if ((int64_t)GetTickCount64() >= licenseDeadline) {
                            exitReason = 13;
                            active = false;
                            break;
                        }
                        RECT current;
                        if (!GameRect(&current) || current.right - current.left != width ||
                            current.bottom - current.top != height) {
                            exitReason = 10;
                            active = false;
                            break;
                        }
                        if (audioReady) DrainAudio();
                    } else DispatchMessageW(&msg);
                }
            }
            KillTimer(NULL, timer);
            result = exitReason ? exitReason : frames ? 0 : 9;
        }
    }

    if (captureReady) {
        ScreenCapture_Stop(&capture);
        captureReady = false;
    }
    if (audioReady) {
        AudioCapture_Flush(&audio);
        DrainAudio();
        AudioCapture_Stop(&audio);
        audioReady = false;
    }
    HRESULT finalized = Encoder_Stop(&encoder);
    printf("WGC %s RECEIVED %u SKIPPED %u EMPTY_POLLS %u PHASE_SHIFTS %u\n",
        paced ? "PACED" : fellBack ? "CALLBACK_FALLBACK" : "CALLBACK", received, skipped, emptyPolls, phaseShifts);
    if (encoder.VideoAttempts) {
        double tickUs = 1000000.0 / frequency;
        double averageUs = tickUs / encoder.VideoAttempts;
        printf("CPU_US LOCK %.1f SUBMIT %.1f MAX_SUBMIT %.1f WRITE %.1f MAX_WRITE %.1f\n",
            encoder.GpuLockTicks * averageUs, encoder.GpuSubmitTicks * averageUs,
            encoder.MaxSubmitTicks * tickUs, encoder.SinkWriteTicks * averageUs, encoder.MaxWriteTicks * tickUs);
    }
    printf("FRAMES %u DROPPED %u FINALIZE %08lx\n", frames, dropped, (unsigned long)finalized);
    if (frames && SUCCEEDED(finalized)) {
        if (!MoveFileW(temporary, argv[9])) result = 12;
    } else if (frames) {
        result = 12;
    }

done:
    if (audioReady) AudioCapture_Stop(&audio);
    if (captureReady) ScreenCapture_Stop(&capture);
    if (captureCreated) ScreenCapture_Release(&capture);
    if (device) ID3D11Device_Release(device);
    if (mfReady) MFShutdown();
    CoUninitialize();
    if (!frames) DeleteFileW(temporary);
    if (clock) CloseHandle(clock);
    CloseHandle(owner);
    CloseHandle(stopEvent);
    return result;
}

