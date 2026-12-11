// mixer output through an SDL audio stream (AAudio underneath): the 5.1 mix folded to the stereo pair Android plays
#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>
#include <utility>
#include <vector>

#include "audio/output.h"
#include "common/music.h"
#include "core/log.h"

namespace audio {

namespace {

constexpr float kCentreFold = 0.707f;
constexpr uint32_t kBlock = kRate / 100;  // frames the mixer renders a call: 10 ms
constexpr uint32_t kQueueBlocks = 8;      // keep 80 ms ready so the device callback never waits on the game

std::atomic<uint32_t> g_mode{kOutputAuto};
std::atomic<bool> g_paused{false};
SDL_AudioStream* g_stream = nullptr;

struct Pump {
    std::function<void(float*, uint32_t)> render;
    std::vector<float> mix = std::vector<float>(kBlock * kChannels);
    std::vector<float> block = std::vector<float>();
    std::vector<float> ring = std::vector<float>(size_t(kBlock) * 2 * kQueueBlocks);
    std::atomic<uint64_t> written{0}, read{0};
    std::atomic<uint64_t> underruns{0};

    Pump() { block.reserve(kBlock * 2); }
    explicit Pump(std::function<void(float*, uint32_t)> fn) : render(std::move(fn)) {
        block.reserve(kBlock * 2);
    }
};

Pump* g_pump = nullptr;

// past the knee a sample bends towards full scale rather than being cut at it (the stream clips at 1): the fold sums the
// speakers, and My Music over a race's engines went past full scale and cracked. Under the knee nothing changes
constexpr float kKnee = 0.9f, kOver = 1.0f - kKnee;
float Limit(float x) {
    float a = std::fabs(x);
    if (a <= kKnee) return x;
    return std::copysign(kKnee + kOver * std::tanh((a - kKnee) / kOver), x);
}

// L = FL + kCentreFold C + BL and R = FR + kCentreFold C + BR without the sub; mono hears the average of the two
void Fold(const float* in, uint32_t frames, bool mono, std::vector<float>& out) {
    out.clear();
    for (uint32_t i = 0; i < frames; i++) {
        const float* f = in + size_t(i) * kChannels;
        float c = f[Centre] * kCentreFold;
        float l = f[FrontLeft] + c + f[BackLeft];
        float r = f[FrontRight] + c + f[BackRight];
        if (mono) l = r = (l + r) * 0.5f;
        out.push_back(Limit(l));
        out.push_back(Limit(r));
    }
}

// The game thread owns the DirectSound state lock. Render may wait for it, so it must not run on SDL's real-time
// callback: a short game-side lock would otherwise make the device miss its next audio deadline.
void Produce(Pump* p) {
    constexpr size_t kSamples = size_t(kBlock) * 2;
    constexpr size_t kCapacity = size_t(kBlock) * 2 * kQueueBlocks;
    constexpr size_t kTargetSamples = size_t(kBlock) * 2 * 4;  // keep latency near 40 ms, with room for a delayed render
    for (;;) {
        if (g_paused.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }

        uint64_t written = p->written.load(std::memory_order_relaxed);
        uint64_t read = p->read.load(std::memory_order_acquire);
        if (written - read + kSamples > kTargetSamples) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }

        p->render(p->mix.data(), kBlock);
        music::Mix(p->mix.data(), kBlock);
        Fold(p->mix.data(), kBlock, g_mode.load(std::memory_order_relaxed) == kOutputMono, p->block);
        if (g_paused.load(std::memory_order_acquire)) continue;

        size_t at = size_t(written % kCapacity);
        size_t first = std::min(p->block.size(), kCapacity - at);
        std::memcpy(p->ring.data() + at, p->block.data(), first * sizeof(float));
        if (first < p->block.size())
            std::memcpy(p->ring.data(), p->block.data() + first, (p->block.size() - first) * sizeof(float));
        p->written.store(written + p->block.size(), std::memory_order_release);
    }
}

// SDL's callback only copies already-rendered samples. It never takes the game's DirectSound lock or decodes voices.
void SDLCALL Feed(void* user, SDL_AudioStream* stream, int additional, int) {
    auto& p = *static_cast<Pump*>(user);
    size_t want = size_t(std::max(additional, 0)) / sizeof(float);
    if (!want) return;

    constexpr size_t kCapacity = size_t(kBlock) * 2 * kQueueBlocks;
    uint64_t read = p.read.load(std::memory_order_relaxed);
    uint64_t written = p.written.load(std::memory_order_acquire);
    size_t available = size_t(std::min<uint64_t>(written - read, kCapacity));
    size_t count = std::min(want, available);
    size_t at = size_t(read % kCapacity);
    size_t first = std::min(count, kCapacity - at);
    if (first) SDL_PutAudioStreamData(stream, p.ring.data() + at, int(first * sizeof(float)));
    if (count > first) SDL_PutAudioStreamData(stream, p.ring.data(), int((count - first) * sizeof(float)));

    size_t missing = want - count;
    static constexpr float kSilence[size_t(kBlock) * 2] = {};
    while (missing) {
        size_t n = std::min(missing, sizeof(kSilence) / sizeof(kSilence[0]));
        SDL_PutAudioStreamData(stream, kSilence, int(n * sizeof(float)));
        missing -= n;
    }
    p.read.store(read + count, std::memory_order_release);
    if (want > count) {
        uint64_t n = p.underruns.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n == 1 || (n % 128) == 0) LOGW("audio: output queue underrun %llu", static_cast<unsigned long long>(n));
    }
}

}  // namespace

// a 5.1 mix only when the player asks for it: phones and tablets play stereo
bool IsSurround() { return g_mode == kOutputSurround; }

bool IsMono() { return g_mode == kOutputMono; }

void SetOutputMode(uint32_t mode) {
    if (g_mode.exchange(mode) != mode) LOGI("audio: output %u", mode);
}

void SetPaused(bool paused) {
    if (g_paused.exchange(paused) == paused || !g_stream) return;
    if (paused) {
        SDL_PauseAudioStreamDevice(g_stream);
    } else {
        // discard samples queued before the focus pause; do not play stale engine audio on resume
        if (g_pump) g_pump->read.store(g_pump->written.load(std::memory_order_acquire), std::memory_order_release);
        SDL_ResumeAudioStreamDevice(g_stream);
    }
}

void StartOutput(std::function<void(float*, uint32_t)> render) {
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        LOGE("audio: SDL audio unavailable, no sound: %s", SDL_GetError());
        return;
    }
    SDL_AudioSpec spec{SDL_AUDIO_F32, 2, int(kRate)};
    auto* pump = new Pump(std::move(render));
    g_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, Feed, pump);
    if (!g_stream) {
        LOGE("audio: no output device, no sound: %s", SDL_GetError());
        delete pump;
        return;
    }
    g_pump = pump;
    std::thread(Produce, pump).detach();
    LOGI("audio: %s output through %s", IsSurround() ? "5.1 folded to stereo" : "stereo", SDL_GetCurrentAudioDriver());
    if (!g_paused) SDL_ResumeAudioStreamDevice(g_stream);
}

}  // namespace audio
