#pragma once

// Portable, allocation-free input edge tracking and bounded PCM validation.
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace apology_sounds {
enum class Device : unsigned { Keyboard, Mouse };
enum class Edge : unsigned { Down, Up };
enum class Category : unsigned { Normal, Space, Shift, Enter, Backspace, Left, Right, Middle, X1, X2 };
constexpr unsigned categoryCount=10;
constexpr unsigned variantLimit=4;
constexpr unsigned sampleRate=48000;
constexpr unsigned maxSamples=sampleRate*350/1000;
constexpr unsigned voiceCount=16;
// PCM is limited to half scale. Even 16 coincident peak samples remain <= 1.
constexpr float maxVoiceGain=2.f/voiceCount;
constexpr unsigned firstCategory(Device d) { return d==Device::Keyboard ? 0u : 5u; }
constexpr bool belongs(Device d, Category c) {
    return unsigned(c)>=firstCategory(d) && unsigned(c)<firstCategory(d)+5;
}
inline const char *categoryName(Category category) {
    constexpr const char *names[]{"normal","space","shift","enter","backspace","left","right","middle","x1","x2"};
    return unsigned(category)<categoryCount ? names[unsigned(category)] : "";
}

class HeldKeys {
public:
    void clear() { states.fill(State::Up); }
    void suppress(unsigned id) {
        if (id<states.size()) states[id]=State::Suppressed;
    }
    bool transition(unsigned id, bool down) {
        if (id>=states.size()) return false;
        auto &state=states[id];
        if (down) {
            if (state!=State::Up) return false;
            state=State::Down;
            return true;
        }
        const bool audible=state==State::Down;
        state=State::Up;
        return audible;
    }
private:
    enum class State : unsigned char { Up, Down, Suppressed };
    std::array<State,256> states{};
};

using Sample=std::vector<std::int16_t>;
inline std::uint16_t u16(const std::uint8_t *p) {
    return std::uint16_t(p[0]) | (std::uint16_t(p[1])<<8);
}
inline std::uint32_t u32(const std::uint8_t *p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1])<<8) |
           (std::uint32_t(p[2])<<16) | (std::uint32_t(p[3])<<24);
}
inline bool tag(const std::uint8_t *p,const char *s) {
    return p[0]==s[0] && p[1]==s[1] && p[2]==s[2] && p[3]==s[3];
}

// Strict RIFF PCM16, mono, 48 kHz. Reject oversized, truncated or ambiguous
// files before allocating. Limit peak to half scale; never boost quiet clicks.
inline bool decodeWave(const std::uint8_t *bytes,std::size_t size,Sample &out) {
    out.clear();
    if (!bytes || size<44 || size>maxSamples*2+4096 ||
        !tag(bytes,"RIFF") || !tag(bytes+8,"WAVE") || u32(bytes+4)!=size-8) return false;
    bool format=false;
    const std::uint8_t *data=nullptr;
    std::size_t length=0, pos=12;
    while (pos<size) {
        if (size-pos<8) return false;
        const auto *header=bytes+pos;
        const std::size_t n=u32(header+4);
        pos+=8;
        if (n>size-pos || (n&1)>size-pos-n) return false;
        const auto *p=bytes+pos;
        if (tag(header,"fmt ")) {
            if (format || n<16 || u16(p)!=1 || u16(p+2)!=1 || u32(p+4)!=sampleRate ||
                u32(p+8)!=sampleRate*2 || u16(p+12)!=2 || u16(p+14)!=16) return false;
            format=true;
        } else if (tag(header,"data")) {
            if (data) return false;
            data=p;
            length=n;
        }
        pos+=n+(n&1);
    }
    if (!format || !data || length%2 || length<sampleRate/200*2 || length>maxSamples*2) return false;
    int peak=0;
    out.resize(length/2);
    for (std::size_t i=0;i<out.size();++i) {
        const int v=u16(data+2*i);
        const int signedValue=v>=32768 ? v-65536 : v;
        out[i]=std::int16_t(signedValue);
        peak=(std::max)(peak,signedValue<0 ? -signedValue : signedValue);
    }
    if (!peak) {out.clear(); return false;}
    const int divisor=(std::max)(peak,16383);
    const auto fade=std::min<std::size_t>(48,out.size()/2);
    for (std::size_t i=0;i<out.size();++i) {
        int value=int(out[i])*16383/divisor;
        if (i>=out.size()-fade) value=value*int(out.size()-1-i)/int(fade);
        out[i]=std::int16_t(value);
    }
    return true;
}

struct Cue {
    Category category=Category::Normal;
    Edge edge=Edge::Down;
    unsigned volume=0;
    unsigned epoch=0;
    std::uint64_t queuedAt=0;
};

// Single GUI/hook producer, single audio worker consumer. Drop newest on
// overload; never allocate, wait or overwrite an unread event in a hook.
template<std::size_t Capacity> class CueQueue {
    static_assert(Capacity>=2,"Queue needs a spare slot");
public:
    bool push(Cue cue) {
        const auto w=write.load(std::memory_order_relaxed);
        const auto next=(w+1)%Capacity;
        if (next==read.load(std::memory_order_acquire)) return false;
        events[w]=cue;
        write.store(next,std::memory_order_release);
        return true;
    }
    bool pop(Cue &cue) {
        const auto r=read.load(std::memory_order_relaxed);
        if (r==write.load(std::memory_order_acquire)) return false;
        cue=events[r];
        read.store((r+1)%Capacity,std::memory_order_release);
        return true;
    }
private:
    std::array<Cue,Capacity> events{};
    std::atomic<std::size_t> read{0},write{0};
};
} // namespace apology_sounds
