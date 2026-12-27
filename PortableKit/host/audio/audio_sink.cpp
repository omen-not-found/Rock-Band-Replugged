#include "../profile.hpp"
#include "audio/audio_sink.hpp"

#include "settings/settings.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>

#if defined(PORTABLEKIT_HAS_SDL_AUDIO)
#include <SDL3/SDL.h>
#endif

namespace portablekit::audio {
namespace {

// ~186 ms. Long enough that a slow guest frame does not underrun, short enough
// that the guest's audio never lags visibly behind what is on screen.
constexpr std::size_t kRingFrames = 8192u;
// The device is kept two guest buffers ahead of the write cursor.
constexpr std::size_t kDefaultPrebufferFrames = 2048u;
// <prefix>_AUDIO_BUFFER_FRAMES (512 to 6144): how far ahead of the device a
// producer is put when it starts or falls behind. More rides out a game that
// falls briefly behind real time and catches up again, at that much more
// delay between the game and the speakers.
std::size_t prebuffer_frames() {
    static const std::size_t frames = [] {
        const char *text = portablekit::env("AUDIO_BUFFER_FRAMES");
        if (text == nullptr) return kDefaultPrebufferFrames;
        return std::clamp<std::size_t>(std::strtoull(text, nullptr, 10), 512u, 6144u);
    }();
    return frames;
}

[[nodiscard]] std::int16_t saturate(std::int32_t value) noexcept {
    return static_cast<std::int16_t>(std::clamp(value, -32768, 32767));
}

// Minimal 16-bit PCM WAV writer. The sizes are patched on close, so a run that
// is killed still leaves a file that most players will accept.
class WavWriter {
public:
    bool open(const std::string &path) {
        stream_.open(path, std::ios::binary | std::ios::trunc);
        if (!stream_) return false;
        static const char header[44] = {};
        stream_.write(header, sizeof(header));
        return true;
    }
    [[nodiscard]] bool active() const { return stream_.is_open(); }
    void write(const std::int16_t *samples, std::size_t count) {
        stream_.write(reinterpret_cast<const char *>(samples), static_cast<std::streamsize>(count * 2u));
        written_ += count;
    }
    void close() {
        if (!stream_.is_open()) return;
        flush();
        stream_.close();
    }
    // Rewrites the sizes in place so a run that is killed still leaves a file
    // that plays up to the last complete second.
    void flush() {
        if (!stream_.is_open()) return;
        const auto data_bytes = static_cast<std::uint32_t>(written_ * 2u);
        const std::uint32_t byte_rate = kSampleRate * kChannels * 2u;
        stream_.seekp(0);
        put("RIFF", 4);
        put32(36u + data_bytes);
        put("WAVEfmt ", 8);
        put32(16u);
        put16(1u);
        put16(static_cast<std::uint16_t>(kChannels));
        put32(kSampleRate);
        put32(byte_rate);
        put16(static_cast<std::uint16_t>(kChannels * 2u));
        put16(16u);
        put("data", 4);
        put32(data_bytes);
        stream_.seekp(0, std::ios::end);
        stream_.flush();
    }

private:
    void put(const char *text, std::size_t size) { stream_.write(text, static_cast<std::streamsize>(size)); }
    void put16(std::uint16_t value) {
        const std::uint8_t bytes[2] = {static_cast<std::uint8_t>(value), static_cast<std::uint8_t>(value >> 8u)};
        stream_.write(reinterpret_cast<const char *>(bytes), 2);
    }
    void put32(std::uint32_t value) {
        const std::uint8_t bytes[4] = {static_cast<std::uint8_t>(value), static_cast<std::uint8_t>(value >> 8u),
                                       static_cast<std::uint8_t>(value >> 16u), static_cast<std::uint8_t>(value >> 24u)};
        stream_.write(reinterpret_cast<const char *>(bytes), 4);
    }
    std::ofstream stream_;
    std::size_t written_{};
};

} // namespace

struct AudioSink::Impl {
    std::mutex lock;
    std::vector<std::int16_t> ring = std::vector<std::int16_t>(kRingFrames * kChannels, 0);
    std::uint64_t read_position{};   // frames handed to the device
    std::uint64_t write_end{};       // frames any producer has written up to
    bool started{};
    bool closed{};
    bool enabled{true};
    bool trace{};

    WavWriter dump;
    std::vector<std::int16_t> scratch;

    // Statistics over the current one-second reporting window.
    std::uint64_t window_frames{};
    std::uint64_t window_silent{};
    std::uint64_t window_dropped{};
    // Producers that fell behind the device and were moved ahead of it, and
    // how far: each one leaves a gap of that many frames in its stream.
    std::uint64_t window_restarts{};
    std::uint64_t window_skipped{};
    std::int32_t window_peak{};
    // Rate control: how far ahead of the device the producers are, smoothed,
    // and the playback rate it sets. The extremes reached in the window are
    // reported with TRACE_AUDIO.
    bool rate_control{true};
    // Each producer's own smoothed lead, keyed by its cursor, and the device
    // position it last wrote at: the rate follows the producer furthest
    // behind among those that wrote in the last quarter second, since a
    // second channel running ahead would otherwise hide the one about to run
    // into the device.
    struct Producer {
        const std::uint64_t *cursor{};
        double lead{static_cast<double>(prebuffer_frames())};
        std::uint64_t seen_at{};
    };
    std::vector<Producer> producers;
    double smoothed_fill{static_cast<double>(prebuffer_frames())};
    float ratio{1.0f};
    float window_ratio_min{1.0f};
    float window_ratio_max{1.0f};
    double window_energy{};
    std::uint64_t total_frames{};
    std::uint64_t total_silent{};
    std::uint64_t total_dropped{};
    std::uint64_t seconds{};

    float gain{1.0f};
#if defined(PORTABLEKIT_HAS_SDL_AUDIO)
    SDL_AudioStream *stream{};
#endif

    // Takes `count` frames off the front of the ring into `out` (which may be
    // null when nobody is listening), zeroing them so the next lap starts
    // clean. Frames past `write_end` were never written and come out silent.
    void retire(std::size_t count, std::int16_t *out, bool played) {
        const std::uint64_t available = write_end > read_position ? write_end - read_position : 0u;
        const std::uint64_t silent = count > available ? count - available : 0u;
        for (std::size_t frame = 0; frame < count; ++frame) {
            const std::size_t slot = static_cast<std::size_t>((read_position + frame) % kRingFrames) * kChannels;
            const std::int16_t left = ring[slot];
            const std::int16_t right = ring[slot + 1u];
            ring[slot] = 0;
            ring[slot + 1u] = 0;
            if (out != nullptr) {
                out[frame * kChannels] = left;
                out[frame * kChannels + 1u] = right;
            }
            const std::int32_t magnitude = std::max(std::abs(static_cast<std::int32_t>(left)),
                                                    std::abs(static_cast<std::int32_t>(right)));
            window_peak = std::max(window_peak, magnitude);
            window_energy += static_cast<double>(left) * left + static_cast<double>(right) * right;
        }
        read_position += count;
        window_frames += count;
        window_silent += silent;
        total_frames += count;
        total_silent += silent;
        if (!played) {
            window_dropped += count;
            total_dropped += count;
        }
        if (dump.active() && out != nullptr) dump.write(out, count * kChannels);
        if (window_frames >= kSampleRate) report();
    }

    void report() {
        const double rms = std::sqrt(window_energy / static_cast<double>(window_frames * kChannels));
        ++seconds;
        if (dump.active()) dump.flush();
        if (trace) {
            std::printf("[audio] %llus frames=%llu peak=%d rms=%.1f silent=%llu dropped=%llu restarts=%llu "
                        "skipped=%llu rate=%.3f..%.3f fill=%.0f\n",
                        static_cast<unsigned long long>(seconds),
                        static_cast<unsigned long long>(window_frames), window_peak, rms,
                        static_cast<unsigned long long>(window_silent),
                        static_cast<unsigned long long>(window_dropped),
                        static_cast<unsigned long long>(window_restarts),
                        static_cast<unsigned long long>(window_skipped), window_ratio_min, window_ratio_max,
                        smoothed_fill);
            std::fflush(stdout);
        }
        window_frames = 0u;
        window_silent = 0u;
        window_dropped = 0u;
        window_restarts = 0u;
        window_skipped = 0u;
        window_ratio_min = ratio;
        window_ratio_max = ratio;
        window_peak = 0;
        window_energy = 0.0;
    }
};

namespace {

#if defined(PORTABLEKIT_HAS_SDL_AUDIO)
void SDLCALL feed_device(void *user, SDL_AudioStream *stream, int additional, int) {
    if (additional <= 0) return;
    auto *impl = static_cast<AudioSink::Impl *>(user);
    const std::size_t frames = static_cast<std::size_t>(additional) / (kChannels * 2u);
    if (frames == 0u) return;
    std::lock_guard<std::mutex> guard(impl->lock);
    impl->scratch.resize(frames * kChannels);
    impl->retire(frames, impl->scratch.data(), true);
    SDL_PutAudioStreamData(stream, impl->scratch.data(), static_cast<int>(frames * kChannels * 2u));
}
#endif

} // namespace

AudioSink::AudioSink() : impl_(std::make_unique<Impl>()) {}
AudioSink::~AudioSink() { shutdown(); }

AudioSink &AudioSink::instance() {
    static AudioSink sink;
    return sink;
}

void AudioSink::initialize() {
    Impl &impl = *impl_;
    if (impl.started) return;
    impl.started = true;
    impl.trace = portablekit::env("TRACE_AUDIO") != nullptr;
    impl.enabled = portablekit::env("NO_AUDIO") == nullptr;
    impl.rate_control = portablekit::env("AUDIO_RATE_CONTROL") != nullptr;
    const settings::Settings &player = settings::current();
    impl.gain = player.mute ? 0.0f : static_cast<float>(player.volume) / 100.0f;

    if (const char *path = portablekit::env("AUDIO_DUMP")) {
        if (impl.dump.open(path))
            std::cout << "Audio: writing the mix to " << path << "\n";
        else
            std::cerr << "Audio: cannot write " << path << "\n";
    }

    if (!impl.enabled) {
        std::cout << "Audio: disabled by " << portablekit::env_name("NO_AUDIO") << "\n";
        return;
    }
#if defined(PORTABLEKIT_HAS_SDL_AUDIO)
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        std::cerr << "Audio: SDL_InitSubSystem failed (" << SDL_GetError() << "); running silent\n";
        return;
    }
    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_S16LE;
    spec.channels = static_cast<int>(kChannels);
    spec.freq = static_cast<int>(kSampleRate);
    impl.stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &feed_device, &impl);
    if (impl.stream == nullptr) {
        std::cerr << "Audio: SDL_OpenAudioDeviceStream failed (" << SDL_GetError() << "); running silent\n";
        return;
    }
    SDL_SetAudioStreamGain(impl.stream, impl.gain);
    SDL_ResumeAudioStreamDevice(impl.stream);
    std::cout << "Audio: 44100 Hz stereo playback open\n";
#else
    std::cout << "Audio: built without SDL; running silent\n";
#endif
}

void AudioSink::shutdown() {
    Impl &impl = *impl_;
    if (impl.closed) return;
    impl.closed = true;
#if defined(PORTABLEKIT_HAS_SDL_AUDIO)
    if (impl.stream != nullptr) {
        SDL_DestroyAudioStream(impl.stream);
        impl.stream = nullptr;
    }
#endif
    std::lock_guard<std::mutex> guard(impl.lock);
    if (impl.dump.active()) impl.dump.close();
    if (impl.trace) {
        std::printf("[audio] total frames=%llu silent=%llu dropped=%llu\n",
                    static_cast<unsigned long long>(impl.total_frames),
                    static_cast<unsigned long long>(impl.total_silent),
                    static_cast<unsigned long long>(impl.total_dropped));
        std::fflush(stdout);
    }
}

void AudioSink::set_volume(float gain) {
    Impl &impl = *impl_;
    impl.gain = std::clamp(gain, 0.0f, 1.0f);
#if defined(PORTABLEKIT_HAS_SDL_AUDIO)
    if (impl.stream != nullptr) {
        SDL_SetAudioStreamGain(impl.stream, impl.gain);
        std::cout << "Audio: output gain " << SDL_GetAudioStreamGain(impl.stream) << "\n";
    }
#endif
}

bool AudioSink::has_device() const {
#if defined(PORTABLEKIT_HAS_SDL_AUDIO)
    return impl_->stream != nullptr;
#else
    return false;
#endif
}

void AudioSink::set_paused(bool paused) {
#if defined(PORTABLEKIT_HAS_SDL_AUDIO)
    Impl &impl = *impl_;
    if (impl.stream == nullptr) return;
    if (paused) SDL_PauseAudioStreamDevice(impl.stream);
    else SDL_ResumeAudioStreamDevice(impl.stream);
#else
    (void)paused;
#endif
}

void AudioSink::mix(std::uint64_t &cursor, const std::int16_t *frames, std::size_t count,
                    std::uint32_t left_volume, std::uint32_t right_volume) {
    if (count == 0u) return;
    Impl &impl = *impl_;
    std::unique_lock<std::mutex> guard(impl.lock);

    // A buffer larger than the whole ring would overwrite its own start; only
    // its tail can survive, so drop the head rather than corrupt the lap.
    if (count > kRingFrames) {
        const std::size_t skipped = count - kRingFrames;
        frames += skipped * kChannels;
        cursor += skipped;
        count = kRingFrames;
    }

    // A cursor behind the device belongs to a producer that stalled; restart it
    // at the write target rather than writing frames that already played.
    // How far ahead of the device this producer is before it writes: what
    // the rate control below steers by.
    const double lead = cursor > impl.read_position ? static_cast<double>(cursor - impl.read_position) : 0.0;
    if (cursor < impl.read_position + prebuffer_frames() / 4u) {
        const std::uint64_t target = impl.read_position + prebuffer_frames();
        ++impl.window_restarts;
        impl.window_skipped += target - cursor;
        cursor = target;
    }

    // The ring cannot hold what a runaway producer wants to write. Retire the
    // oldest frames unplayed to make room: the device misses them, but the
    // stream stays continuous and the dump stays complete.
    const std::uint64_t end = cursor + count;
    if (end > impl.read_position + kRingFrames) {
        const auto excess = static_cast<std::size_t>(end - (impl.read_position + kRingFrames));
        impl.scratch.resize(excess * kChannels);
        impl.retire(excess, impl.scratch.data(), false);
    }

    const std::int32_t left_gain = static_cast<std::int32_t>(std::min<std::uint32_t>(left_volume, 0x8000u));
    const std::int32_t right_gain = static_cast<std::int32_t>(std::min<std::uint32_t>(right_volume, 0x8000u));
    for (std::size_t frame = 0; frame < count; ++frame) {
        const std::size_t slot = static_cast<std::size_t>((cursor + frame) % kRingFrames) * kChannels;
        const std::int32_t left = (static_cast<std::int32_t>(frames[frame * kChannels]) * left_gain) >> 15;
        const std::int32_t right = (static_cast<std::int32_t>(frames[frame * kChannels + 1u]) * right_gain) >> 15;
        impl.ring[slot] = saturate(impl.ring[slot] + left);
        impl.ring[slot + 1u] = saturate(impl.ring[slot + 1u] + right);
    }
    cursor += count;
    impl.write_end = std::max(impl.write_end, cursor);

    // Without a device nothing drains the ring, so keep it moving here.
#if defined(PORTABLEKIT_HAS_SDL_AUDIO)
    const bool draining = impl.stream != nullptr;
#else
    const bool draining = false;
#endif
    if (!draining && impl.write_end > impl.read_position + prebuffer_frames()) {
        const auto ready = static_cast<std::size_t>(impl.write_end - impl.read_position - prebuffer_frames());
        impl.scratch.resize(ready * kChannels);
        impl.retire(ready, impl.scratch.data(), true);
    }

#if defined(PORTABLEKIT_HAS_SDL_AUDIO)
    // Rate control. The guest's audio is paced by the emulated clock, which
    // falls behind real time whenever a frame takes longer than a vblank; it
    // then writes fewer frames than the device plays and the producer runs
    // into the device. Rather than letting that become a gap, the device
    // plays slower while a producer is short of the prebuffer target and a
    // little faster while it is over it: a proportional controller on how far
    // ahead of the device each producer is when it writes (not after: that
    // counts the buffer just written), smoothed over a few buffers. A game
    // running 9% slow settles at a rate near 0.91 with about half the target
    // still buffered, well clear of the restart above. Opt-in with
    // <prefix>_AUDIO_RATE_CONTROL: a game more than about 10% slow still
    // skips, and the rate changes are audible.
    if (draining && impl.rate_control) {
        const double kTarget = static_cast<double>(prebuffer_frames());
        constexpr double kGain = 0.3;
        constexpr float kSlowest = 0.90f;
        constexpr float kFastest = 1.05f;
        // The lead moves in steps of the device's reads and the guest's
        // buffers even at a steady rate. Within the dead band the rate stays
        // 1, so steady play has no pitch wobble; past it, the rate follows
        // how far past the band the lead is.
        constexpr double kDeadBand = 0.15;
        constexpr std::uint64_t kActiveFrames = kSampleRate / 4u;
        auto mine = std::find_if(impl.producers.begin(), impl.producers.end(),
                                 [&cursor](const Impl::Producer &p) { return p.cursor == &cursor; });
        if (mine == impl.producers.end()) {
            impl.producers.push_back({&cursor, lead, impl.read_position});
            mine = impl.producers.end() - 1;
        }
        mine->lead += (lead - mine->lead) * 0.08;
        mine->seen_at = impl.read_position;
        double laggiest = mine->lead;
        for (const Impl::Producer &p : impl.producers)
            if (p.seen_at + kActiveFrames >= impl.read_position) laggiest = std::min(laggiest, p.lead);
        impl.smoothed_fill = laggiest;
        double error = (impl.smoothed_fill - kTarget) / kTarget;
        error = error > kDeadBand ? error - kDeadBand : error < -kDeadBand ? error + kDeadBand : 0.0;
        const auto wanted = static_cast<float>(
            std::clamp(1.0 + kGain * error, static_cast<double>(kSlowest), static_cast<double>(kFastest)));
        impl.window_ratio_min = std::min(impl.window_ratio_min, wanted);
        impl.window_ratio_max = std::max(impl.window_ratio_max, wanted);
        if (std::abs(wanted - impl.ratio) >= 0.002f) {
            impl.ratio = wanted;
            SDL_AudioStream *stream = impl.stream;
            // SDL calls feed_device with the stream's lock held, and
            // feed_device takes ours: never hold ours while taking SDL's.
            guard.unlock();
            SDL_SetAudioStreamFrequencyRatio(stream, wanted);
        }
    }
#endif
}

} // namespace portablekit::audio
