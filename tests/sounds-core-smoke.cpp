#include "../src/sounds_core.h"
#include <cassert>
#include <cstdio>
#include <thread>
#include <fstream>
#include <iterator>
#include <string>

using namespace apology_sounds;
static std::vector<std::uint8_t> wave() {
    std::vector<std::uint8_t> b;
    auto tag=[&](const char *s) {for (int i=0;i<4;++i) b.push_back(std::uint8_t(s[i]));};
    auto word=[&](unsigned n) {b.push_back(n&255); b.push_back((n>>8)&255);};
    auto dword=[&](unsigned n) {word(n&65535);word(n>>16);};
    constexpr unsigned n=480;
    tag("RIFF"); dword(36+n*2); tag("WAVE"); tag("fmt "); dword(16);
    word(1); word(1); dword(sampleRate); dword(sampleRate*2); word(2); word(16);
    tag("data"); dword(n*2);
    for (unsigned i=0;i<n;++i) word(i%2 ? 32767 : 32768);
    return b;
}
int main(int argc,char **argv) {
    HeldKeys keys;
    assert(keys.transition('W',true));
    assert(!keys.transition('W',true));
    assert(keys.transition('A',true));
    assert(keys.transition('W',false));
    assert(!keys.transition('W',false));
    assert(keys.transition('A',false));
    keys.transition('W',true);
    keys.clear(); keys.suppress('W');
    assert(!keys.transition('W',true));
    assert(!keys.transition('W',false));
    assert(keys.transition('W',true));
    assert(keys.transition('W',false));
    assert(!keys.transition(999,true));
    assert(belongs(Device::Keyboard,Category::Backspace));
    assert(!belongs(Device::Mouse,Category::Space));

    auto bytes=wave();
    Sample pcm;
    assert(decodeWave(bytes.data(),bytes.size(),pcm));
    assert(pcm.size()==480 && pcm[0]==-16383 && pcm[1]>0 && pcm.back()==0);
    auto broken=bytes; broken[22]=2; // stereo
    assert(!decodeWave(broken.data(),broken.size(),pcm));
    broken=bytes; broken[24]=0;
    assert(!decodeWave(broken.data(),broken.size(),pcm));
    broken=bytes; broken[40]=0xff; broken[41]=0xff; broken[42]=0xff; broken[43]=0xff;
    assert(!decodeWave(broken.data(),broken.size(),pcm));
    assert(!decodeWave(bytes.data(),bytes.size()-1,pcm));
    broken=bytes;
    std::fill(broken.begin()+44,broken.end(),0);
    assert(!decodeWave(broken.data(),broken.size(),pcm));
    assert(!decodeWave(nullptr,0,pcm));

    CueQueue<4> small;
    Cue cue;
    assert(small.push({Category::Normal,Edge::Down,77,1}));
    assert(small.push({Category::Space,Edge::Up,40,2}));
    assert(small.push({Category::Left,Edge::Down,40,3}));
    assert(!small.push({Category::Right,Edge::Up,80,4}));
    assert(small.pop(cue) && cue.epoch==1 && cue.volume==77);
    assert(small.push({Category::Right,Edge::Up,80,4}));
    for (unsigned i=2;i<=4;++i) assert(small.pop(cue) && cue.epoch==i);
    assert(!small.pop(cue));

    CueQueue<65> queue;
    constexpr unsigned count=100000;
    std::thread producer([&] {
        for (unsigned i=0;i<count;++i)
            while (!queue.push({Category::Normal,Edge::Down,50,i})) std::this_thread::yield();
    });
    for (unsigned i=0;i<count;++i) {
        while (!queue.pop(cue)) std::this_thread::yield();
        assert(cue.epoch==i);
    }
    producer.join();

    // Optional paths: validate every actual audio asset using the same parser.
    for (int i=1;i<argc;++i) {
        std::ifstream file(argv[i],std::ios::binary);
        std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(file)),{});
        if (!decodeWave(data.data(),data.size(),pcm)) {
            std::fprintf(stderr,"Invalid WAV: %s\n",argv[i]); return 1;
        }
        for (int sample:pcm) assert(sample>=-16383 && sample<=16383);
    }
    std::printf("OK: physical edges, refocus suppression, malformed RIFF, peak cap, bounded SPSC, %d WAV files.\n",argc-1);
}
