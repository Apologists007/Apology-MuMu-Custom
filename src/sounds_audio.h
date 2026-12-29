#pragma once

#include "sounds_packs.h"
#include <windows.h>
#include <objbase.h>
#include <xaudio2.h>
#include <array>
#include <atomic>
#include <memory>
#include <functional>
#include <thread>

namespace apology_sounds {

// All native audio operations happen on one worker, never inside a hook.
// XAudio2 is loaded from System32 only when a valid enabled pack or preview
// requests playback. No additional import library or redistributable.
class AudioWorker final {
public:
    enum class Status { Starting, Ready, Failed, Finished };
    AudioWorker(std::unique_ptr<Pack> keyboard,std::unique_ptr<Pack> mouse,unsigned preview=0,
                Category category=Category::Normal,std::function<void(Status)> changed={})
        : packs{std::move(keyboard),std::move(mouse)}, previewVolume(preview),previewCategory(category),
          changed(std::move(changed)) {
        wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if (!wake) {status=Status::Failed; return;}
        try {thread=std::thread([this] {run();});}
        catch (...) {status=Status::Failed;}
    }
    ~AudioWorker() {
        stopping.store(true,std::memory_order_release);
        if (wake) SetEvent(wake);
        if (thread.joinable()) thread.join();
        if (wake) CloseHandle(wake);
    }
    AudioWorker(const AudioWorker &)=delete;
    AudioWorker &operator=(const AudioWorker &)=delete;
    Status state() const {return status.load(std::memory_order_acquire);}
    bool has(Device d) const {return bool(packs[unsigned(d)]);}
    bool play(Category category,Edge edge,unsigned volume) {
        const auto current=state();
        if (!volume || !wake || current!=Status::Ready) return false;
        if (!queue.push({category,edge,(std::min)(volume,100u),epoch.load(std::memory_order_relaxed),GetTickCount64()})) return false;
        SetEvent(wake);
        return true;
    }
    void cancel() {
        epoch.fetch_add(1,std::memory_order_release);
        if (wake) SetEvent(wake);
    }
private:
    struct Native final : IXAudio2EngineCallback {
        explicit Native(HANDLE wake) : wake(wake) {}
        void STDMETHODCALLTYPE OnProcessingPassStart() override {}
        void STDMETHODCALLTYPE OnProcessingPassEnd() override {}
        void STDMETHODCALLTYPE OnCriticalError(HRESULT) override {
            failed.store(true,std::memory_order_release);
            SetEvent(wake);
        }
        const HANDLE wake;
        std::atomic<bool> failed{false};
        bool registered=false;
        HMODULE module=nullptr;
        IXAudio2 *engine=nullptr;
        IXAudio2MasteringVoice *master=nullptr;
        std::array<IXAudio2SourceVoice *,voiceCount> voices{};
        bool com=false;
        ~Native() {
            if (registered) engine->UnregisterForCallbacks(this);
            for (auto *voice:voices) if (voice) voice->DestroyVoice();
            if (master) master->DestroyVoice();
            if (engine) {engine->StopEngine(); engine->Release();}
            if (module) FreeLibrary(module);
            if (com) CoUninitialize();
        }
        bool init() {
            const auto hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
            if (FAILED(hr)) return false;
            com=true;
            module=LoadLibraryExW(L"xaudio2_9.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!module) return false;
            using Create=HRESULT (WINAPI *)(IXAudio2 **,UINT32,XAUDIO2_PROCESSOR);
            const auto create=reinterpret_cast<Create>(GetProcAddress(module,"XAudio2Create"));
            if (!create || FAILED(create(&engine,0,XAUDIO2_DEFAULT_PROCESSOR)) || !engine) return false;
            if (FAILED(engine->RegisterForCallbacks(this))) return false;
            registered=true;
            if (FAILED(engine->CreateMasteringVoice(&master))) return false;
            for (auto &voice:voices) if (!createVoice(voice)) return false;
            return !failed.load(std::memory_order_acquire);
        }
        bool createVoice(IXAudio2SourceVoice *&voice) {
            WAVEFORMATEX format{};
            format.wFormatTag=WAVE_FORMAT_PCM;
            format.nChannels=1;
            format.nSamplesPerSec=sampleRate;
            format.wBitsPerSample=16;
            format.nBlockAlign=2;
            format.nAvgBytesPerSec=sampleRate*2;
            return SUCCEEDED(engine->CreateSourceVoice(&voice,&format,XAUDIO2_VOICE_NOPITCH,1.f)) &&
                   SUCCEEDED(voice->Start());
        }
        bool cancel() {
            for (auto &voice:voices) {
                XAUDIO2_VOICE_STATE state{};
                voice->GetState(&state,XAUDIO2_VOICE_NOSAMPLESPLAYED);
                if (!state.BuffersQueued) continue;
                // Destroying a busy voice discards its current buffer.
                // Asynchronous Stop/Flush/Start can leave that buffer playing.
                voice->DestroyVoice();
                voice=nullptr;
                if (!createVoice(voice)) return false;
            }
            return true;
        }
        bool play(const Sample &sample,unsigned volume) {
            for (auto *voice:voices) {
                XAUDIO2_VOICE_STATE state{};
                voice->GetState(&state,XAUDIO2_VOICE_NOSAMPLESPLAYED);
                if (state.BuffersQueued) continue;
                XAUDIO2_BUFFER buffer{};
                buffer.Flags=XAUDIO2_END_OF_STREAM;
                buffer.AudioBytes=UINT32(sample.size()*sizeof(std::int16_t));
                buffer.pAudioData=reinterpret_cast<const BYTE *>(sample.data());
                if (FAILED(voice->SetVolume(maxVoiceGain*float(volume)/100.f))) return false;
                return SUCCEEDED(voice->SubmitSourceBuffer(&buffer));
            }
            return true; // saturated: drop this cue without disturbing any voice
        }
    };
    void report(Status value) {
        status.store(value,std::memory_order_release);
        if (changed) changed(value);
    }
    void run() {
        Native native(wake);
        if (!native.init()) {report(Status::Failed); return;}
        report(Status::Ready);
        if (previewVolume) {
            const unsigned index=unsigned(previewCategory);
            const auto &pack=packs[index<5 ? 0 : 1];
            bool ok=pack && !native.failed.load(std::memory_order_acquire);
            if (ok && !stopping.load(std::memory_order_acquire)) {
                ok=native.play(pack->samples[index][0].front(),previewVolume);
                if (ok && WaitForSingleObject(wake,120)==WAIT_TIMEOUT && !stopping.load(std::memory_order_acquire)) {
                    ok=native.play(pack->samples[index][1].front(),previewVolume);
                    if (ok) WaitForSingleObject(wake,360);
                }
            }
            report(ok && !native.failed.load(std::memory_order_acquire) ? Status::Finished : Status::Failed);
            return;
        }
        unsigned activeEpoch=epoch.load(std::memory_order_acquire);
        // Per category/edge cycling: predictable variation, no consecutive
        // repeats, no RNG/allocations on the input path.
        std::array<std::array<unsigned,2>,categoryCount> next{};
        while (!stopping.load(std::memory_order_acquire)) {
            if (WaitForSingleObject(wake,INFINITE)!=WAIT_OBJECT_0) break;
            auto synchronize=[&] {
                if (stopping.load(std::memory_order_acquire) || native.failed.load(std::memory_order_acquire))
                    return false;
                const unsigned requested=epoch.load(std::memory_order_acquire);
                if (requested==activeEpoch) return true;
                activeEpoch=requested;
                return native.cancel();
            };
            if (!synchronize()) break;
            Cue cue;
            while (queue.pop(cue)) {
                if (!synchronize()) {report(Status::Failed); return;}
                // A stalled worker must not replay an audible backlog.
                if (cue.epoch!=activeEpoch || GetTickCount64()-cue.queuedAt>50 ||
                    unsigned(cue.category)>=categoryCount) continue;
                const auto index=unsigned(cue.category);
                const auto edge=unsigned(cue.edge);
                const auto &pack=packs[index<5 ? 0 : 1];
                if (!pack || edge>1) continue;
                const auto &variants=pack->samples[index][edge];
                if (variants.empty()) continue;
                auto &variant=next[index][edge];
                if (!native.play(variants[variant++%variants.size()],cue.volume)) {
                    report(Status::Failed);
                    return;
                }
            }
        }
        report(Status::Failed);
    }
    const std::array<std::unique_ptr<Pack>,2> packs;
    const unsigned previewVolume;
    const Category previewCategory;
    const std::function<void(Status)> changed;
    CueQueue<65> queue; // 64 pending edges maximum
    std::atomic<unsigned> epoch{0};
    std::atomic<bool> stopping{false};
    std::atomic<Status> status{Status::Starting};
    HANDLE wake=nullptr;
    std::thread thread;
};

} // namespace apology_sounds
