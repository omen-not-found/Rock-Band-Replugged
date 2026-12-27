// SDL 3's audio device stream on libnx's audout, for the Nintendo Switch: one
// 16-bit stereo stream whose owner fills it from a callback, which is all
// host/audio uses. See sdl3_switch.cpp.
//
// audout plays 48000 Hz only, so a thread asks the callback for samples at the
// stream's own rate (times the ratio the rate control sets) and resamples them
// with a four-point cubic, 1024 frames (21 ms) at a time, four queued.

#include <SDL3/SDL.h>
#include <switch.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <malloc.h>
#include <mutex>
#include <vector>

struct SDL_AudioStream {
    SDL_AudioStreamCallback callback = nullptr;
    void *user = nullptr;
    int rate = 48000;
    std::atomic<float> gain{1.0f};
    std::atomic<float> ratio{1.0f};
    std::atomic<bool> paused{true};
    std::atomic<bool> stop{false};
    // Samples the owner has put and the device has not used, and how far
    // between the first two it is.
    std::mutex lock;
    std::vector<Sint16> samples;
    std::size_t at = 0;
    double fraction = 0.0;
    Thread thread{};
};

namespace {

constexpr u32 kDeviceRate = 48000u;
constexpr std::size_t kFrames = 1024u;  // 4 KiB: audout wants whole pages
constexpr int kBuffers = 4;

Sint16 cubic(float a, float b, float c, float d, float t, float gain) {
    const float value = b + 0.5f * t * (c - a + t * (2.0f * a - 5.0f * b + 4.0f * c - d + t * (3.0f * (b - c) + d - a)));
    return static_cast<Sint16>(std::clamp(std::lround(value * gain), -32768l, 32767l));
}

void fill(SDL_AudioStream &stream, Sint16 *out) {
    if (stream.paused.load()) {
        std::fill_n(out, kFrames * 2u, Sint16{0});
        return;
    }
    const double step = static_cast<double>(stream.rate) / kDeviceRate * stream.ratio.load();
    const std::size_t needed = static_cast<std::size_t>(stream.fraction + step * kFrames) + 4u;
    std::size_t have;
    {
        std::lock_guard guard(stream.lock);
        have = (stream.samples.size() - stream.at) / 2u;
    }
    if (have < needed && stream.callback != nullptr) {
        const int bytes = static_cast<int>((needed - have) * 4u);
        stream.callback(stream.user, &stream, bytes, bytes);
    }
    std::lock_guard guard(stream.lock);
    if ((stream.samples.size() - stream.at) / 2u < needed) stream.samples.resize(stream.at + needed * 2u, 0);
    const Sint16 *in = stream.samples.data() + stream.at;
    const float gain = stream.gain.load();
    double position = stream.fraction;
    for (std::size_t i = 0; i < kFrames; ++i, position += step) {
        const std::size_t whole = static_cast<std::size_t>(position);
        const float t = static_cast<float>(position - static_cast<double>(whole));
        const Sint16 *p = in + whole * 2u;
        out[i * 2u] = cubic(p[0], p[2], p[4], p[6], t, gain);
        out[i * 2u + 1u] = cubic(p[1], p[3], p[5], p[7], t, gain);
    }
    const std::size_t used = static_cast<std::size_t>(position);
    stream.fraction = position - static_cast<double>(used);
    stream.at += used * 2u;
    if (stream.at > 16384u) {
        stream.samples.erase(stream.samples.begin(), stream.samples.begin() + static_cast<std::ptrdiff_t>(stream.at));
        stream.at = 0;
    }
}

void play(void *argument) {
    auto &stream = *static_cast<SDL_AudioStream *>(argument);
    AudioOutBuffer buffers[kBuffers]{};
    for (AudioOutBuffer &buffer : buffers) {
        buffer.buffer = memalign(0x1000, kFrames * 4u);
        buffer.buffer_size = buffer.data_size = kFrames * 4u;
        std::fill_n(static_cast<Sint16 *>(buffer.buffer), kFrames * 2u, Sint16{0});
        armDCacheFlush(buffer.buffer, buffer.buffer_size);
        audoutAppendAudioOutBuffer(&buffer);
    }
    while (!stream.stop.load()) {
        AudioOutBuffer *released = nullptr;
        u32 count = 0;
        if (R_FAILED(audoutWaitPlayFinish(&released, &count, 100000000ull))) continue;
        while (count != 0u && released != nullptr) {
            fill(stream, static_cast<Sint16 *>(released->buffer));
            armDCacheFlush(released->buffer, released->buffer_size);
            audoutAppendAudioOutBuffer(released);
            released = nullptr;
            if (R_FAILED(audoutGetReleasedAudioOutBuffer(&released, &count))) break;
        }
    }
    audoutStopAudioOut();
    for (AudioOutBuffer &buffer : buffers) std::free(buffer.buffer);
}

}  // namespace

extern "C" {

SDL_DECLSPEC SDL_AudioStream *SDLCALL SDL_OpenAudioDeviceStream(SDL_AudioDeviceID, const SDL_AudioSpec *spec,
                                                               SDL_AudioStreamCallback callback, void *userdata) {
    if (spec == nullptr || spec->format != SDL_AUDIO_S16LE || spec->channels != 2) {
        std::printf("[audio] only 16-bit stereo plays here\n");
        return nullptr;
    }
    if (std::getenv("SWITCH_NO_SOUND") != nullptr) return nullptr;
    Result result = audoutInitialize();
    if (R_SUCCEEDED(result)) {
        result = audoutStartAudioOut();
        if (R_FAILED(result)) audoutExit();
    }
    if (R_FAILED(result)) {
        std::printf("[audio] audout did not open (0x%x)\n", static_cast<unsigned>(result));
        return nullptr;
    }
    auto *stream = new SDL_AudioStream;
    stream->callback = callback;
    stream->user = userdata;
    stream->rate = spec->freq;
    // Above the game's thread (0x2C): it runs for well under a millisecond in
    // every 21, and a late buffer is a click.
    if (R_FAILED(threadCreate(&stream->thread, play, stream, nullptr, 0x10000, 0x2B, -2)) ||
        R_FAILED(threadStart(&stream->thread))) {
        std::printf("[audio] no thread to play from\n");
        audoutExit();
        delete stream;
        return nullptr;
    }
    return stream;
}

SDL_DECLSPEC void SDLCALL SDL_DestroyAudioStream(SDL_AudioStream *stream) {
    if (stream == nullptr) return;
    stream->stop = true;
    threadWaitForExit(&stream->thread);
    threadClose(&stream->thread);
    audoutExit();
    delete stream;
}

SDL_DECLSPEC bool SDLCALL SDL_PutAudioStreamData(SDL_AudioStream *stream, const void *buf, int len) {
    if (stream == nullptr || buf == nullptr || len < 0) return false;
    const auto *samples = static_cast<const Sint16 *>(buf);
    std::lock_guard guard(stream->lock);
    stream->samples.insert(stream->samples.end(), samples, samples + len / 2);
    return true;
}
SDL_DECLSPEC int SDLCALL SDL_GetAudioStreamQueued(SDL_AudioStream *stream) {
    if (stream == nullptr) return -1;
    std::lock_guard guard(stream->lock);
    return static_cast<int>((stream->samples.size() - stream->at) * 2u);
}
SDL_DECLSPEC bool SDLCALL SDL_FlushAudioStream(SDL_AudioStream *stream) { return stream != nullptr; }
SDL_DECLSPEC bool SDLCALL SDL_PauseAudioStreamDevice(SDL_AudioStream *stream) {
    if (stream != nullptr) stream->paused = true;
    return stream != nullptr;
}
SDL_DECLSPEC bool SDLCALL SDL_ResumeAudioStreamDevice(SDL_AudioStream *stream) {
    if (stream != nullptr) stream->paused = false;
    return stream != nullptr;
}
SDL_DECLSPEC float SDLCALL SDL_GetAudioStreamGain(SDL_AudioStream *stream) { return stream != nullptr ? stream->gain.load() : -1.0f; }
SDL_DECLSPEC bool SDLCALL SDL_SetAudioStreamGain(SDL_AudioStream *stream, float gain) {
    if (stream != nullptr) stream->gain = gain;
    return stream != nullptr;
}
SDL_DECLSPEC bool SDLCALL SDL_SetAudioStreamFrequencyRatio(SDL_AudioStream *stream, float ratio) {
    if (stream != nullptr) stream->ratio = std::clamp(ratio, 0.01f, 100.0f);
    return stream != nullptr;
}

}  // extern "C"
