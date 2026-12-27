#include "audio/audio_file.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>

#if defined(PORTABLEKIT_HAS_AVFORMAT)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
}
#endif

namespace portablekit::audio {

namespace {

constexpr unsigned kRate = 44100u;

void set_error(std::string *error, const std::string &message) {
    if (error != nullptr) *error = message;
}

std::uint32_t le32(const std::vector<char> &bytes, std::size_t at) {
    if (at + 4u > bytes.size()) return 0u;
    return static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[at])) |
           static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[at + 1u])) << 8u |
           static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[at + 2u])) << 16u |
           static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[at + 3u])) << 24u;
}

std::int16_t clamp16(double value) {
    return static_cast<std::int16_t>(std::clamp(std::lround(value), -32768L, 32767L));
}

// One sample of a PCM or float WAV, scaled to 16 bits.
std::int16_t wav_sample(const char *at, unsigned bits, bool is_float) {
    const auto *b = reinterpret_cast<const std::uint8_t *>(at);
    if (is_float) {
        float value = 0.0f;
        std::memcpy(&value, b, sizeof value);
        return clamp16(static_cast<double>(value) * 32768.0);
    }
    switch (bits) {
    case 16: return static_cast<std::int16_t>(b[0] | b[1] << 8u);
    case 24: return static_cast<std::int16_t>(b[1] | b[2] << 8u);  // the top 16 of 24 bits
    default: return static_cast<std::int16_t>(b[2] | b[3] << 8u);  // 32: the top 16
    }
}

enum class WavResult { Decoded, NotWav, NeedsConversion, Failed };

// A RIFF WAVE file of 16-, 24- or 32-bit PCM or 32-bit float at 44.1 kHz.
WavResult read_wav(const std::filesystem::path &file, DecodedAudio &out, std::string *error) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        set_error(error, "cannot open the file");
        return WavResult::Failed;
    }
    const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.size() < 12u || std::memcmp(bytes.data(), "RIFF", 4) != 0 || std::memcmp(bytes.data() + 8, "WAVE", 4) != 0)
        return WavResult::NotWav;
    unsigned format = 0u, channels = 0u, rate = 0u, bits = 0u, block = 0u;
    for (std::size_t at = 12u; at + 8u <= bytes.size();) {
        const std::uint32_t size = le32(bytes, at + 4u);
        const std::size_t body = at + 8u;
        if (std::memcmp(bytes.data() + at, "fmt ", 4) == 0 && size >= 16u) {
            format = le32(bytes, body) & 0xFFFFu;
            channels = le32(bytes, body) >> 16u;
            rate = le32(bytes, body + 4u);
            block = le32(bytes, body + 12u) & 0xFFFFu;
            bits = le32(bytes, body + 12u) >> 16u;
            // WAVE_FORMAT_EXTENSIBLE: the real format is the subformat GUID's first word.
            if (format == 0xFFFEu && size >= 40u) format = le32(bytes, body + 24u) & 0xFFFFu;
        } else if (std::memcmp(bytes.data() + at, "data", 4) == 0) {
            const bool is_float = format == 3u && bits == 32u;
            const bool is_pcm = format == 1u && (bits == 16u || bits == 24u || bits == 32u);
            if ((!is_float && !is_pcm) || channels == 0u || block != channels * (bits / 8u) || rate != kRate)
                return WavResult::NeedsConversion;
            const std::size_t length = std::min<std::size_t>(size, bytes.size() - body);
            const std::size_t frames = length / block;
            const unsigned kept = std::min(channels, 2u);
            out.channels = kept;
            out.samples.resize(frames * kept);
            for (std::size_t i = 0; i < frames; ++i)
                for (unsigned c = 0; c < kept; ++c)
                    out.samples[i * kept + c] = wav_sample(bytes.data() + body + i * block + c * (bits / 8u), bits, is_float);
            return WavResult::Decoded;
        }
        at = body + size + (size & 1u);
    }
    set_error(error, "no audio data in the WAV file");
    return WavResult::Failed;
}

#if defined(PORTABLEKIT_HAS_AVFORMAT)
std::string av_message(int code) {
    char text[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, text, sizeof text);
    return text;
}

// Any format FFmpeg reads: the first audio stream, converted to 16-bit
// 44.1 kHz with its channels (more than two mixed down to stereo).
bool read_with_ffmpeg(const std::filesystem::path &file, DecodedAudio &out, std::string *error) {
    // FFmpeg prints warnings such as "Could not update timestamps for skipped
    // samples" for ordinary MP3 and Opus files; only real errors are worth a line.
    static const bool quiet = [] { av_log_set_level(AV_LOG_ERROR); return true; }();
    (void)quiet;
    const std::u8string utf8 = file.u8string();
    const std::string name(utf8.begin(), utf8.end());
    AVFormatContext *format = nullptr;
    if (const int code = avformat_open_input(&format, name.c_str(), nullptr, nullptr); code < 0) {
        set_error(error, av_message(code));
        return false;
    }
    struct Resources {
        AVFormatContext *&format;
        AVCodecContext *codec = nullptr;
        SwrContext *resampler = nullptr;
        AVPacket *packet = nullptr;
        AVFrame *frame = nullptr;
        ~Resources() {
            av_frame_free(&frame);
            av_packet_free(&packet);
            swr_free(&resampler);
            avcodec_free_context(&codec);
            avformat_close_input(&format);
        }
    } r{format};
    if (const int code = avformat_find_stream_info(format, nullptr); code < 0) {
        set_error(error, av_message(code));
        return false;
    }
    const AVCodec *decoder = nullptr;
    const int stream = av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, -1, &decoder, 0);
    if (stream < 0 || decoder == nullptr) {
        set_error(error, "no audio stream FFmpeg can decode");
        return false;
    }
    r.codec = avcodec_alloc_context3(decoder);
    if (r.codec == nullptr || avcodec_parameters_to_context(r.codec, format->streams[stream]->codecpar) < 0 ||
        avcodec_open2(r.codec, decoder, nullptr) < 0) {
        set_error(error, "the decoder would not open");
        return false;
    }
    if (r.codec->ch_layout.nb_channels <= 0) av_channel_layout_default(&r.codec->ch_layout, 2);
    out.channels = r.codec->ch_layout.nb_channels == 1 ? 1u : 2u;
    AVChannelLayout layout{};
    av_channel_layout_default(&layout, static_cast<int>(out.channels));
    if (swr_alloc_set_opts2(&r.resampler, &layout, AV_SAMPLE_FMT_S16, static_cast<int>(kRate), &r.codec->ch_layout,
                            r.codec->sample_fmt, r.codec->sample_rate, 0, nullptr) < 0 ||
        swr_init(r.resampler) < 0) {
        av_channel_layout_uninit(&layout);
        set_error(error, "the resampler would not open");
        return false;
    }
    av_channel_layout_uninit(&layout);
    r.packet = av_packet_alloc();
    r.frame = av_frame_alloc();
    if (r.packet == nullptr || r.frame == nullptr) {
        set_error(error, "out of memory");
        return false;
    }
    const auto convert = [&](const AVFrame *frame) {
        const int in_samples = frame != nullptr ? frame->nb_samples : 0;
        const int room = swr_get_out_samples(r.resampler, in_samples);
        if (room <= 0) return;
        const std::size_t start = out.samples.size();
        out.samples.resize(start + static_cast<std::size_t>(room) * out.channels);
        auto *target = reinterpret_cast<std::uint8_t *>(out.samples.data() + start);
        const int made = swr_convert(r.resampler, &target, room,
                                     frame != nullptr ? const_cast<const std::uint8_t **>(frame->extended_data) : nullptr,
                                     in_samples);
        out.samples.resize(start + static_cast<std::size_t>(std::max(made, 0)) * out.channels);
    };
    const auto drain = [&]() {
        while (avcodec_receive_frame(r.codec, r.frame) == 0) {
            convert(r.frame);
            av_frame_unref(r.frame);
        }
    };
    while (av_read_frame(format, r.packet) >= 0) {
        if (r.packet->stream_index == stream && avcodec_send_packet(r.codec, r.packet) >= 0) drain();
        av_packet_unref(r.packet);
    }
    avcodec_send_packet(r.codec, nullptr);
    drain();
    convert(nullptr);  // what the resampler still holds
    if (out.samples.empty()) {
        set_error(error, "no audio decoded");
        return false;
    }
    return true;
}
#endif

} // namespace

std::int16_t DecodedAudio::mono(std::size_t frame) const noexcept {
    if (frame >= frames()) return 0;
    if (channels == 1u) return samples[frame];
    return static_cast<std::int16_t>((samples[frame * 2u] + samples[frame * 2u + 1u]) / 2);
}

std::int16_t DecodedAudio::channel(std::size_t frame, unsigned which) const noexcept {
    if (frame >= frames()) return 0;
    return channels == 1u ? samples[frame] : samples[frame * 2u + std::min(which, 1u)];
}

bool audio_files_beyond_wav() noexcept {
#if defined(PORTABLEKIT_HAS_AVFORMAT)
    return true;
#else
    return false;
#endif
}

std::shared_ptr<const DecodedAudio> decode_audio_file(const std::filesystem::path &file, std::string *error) {
    auto audio = std::make_shared<DecodedAudio>();
    switch (read_wav(file, *audio, error)) {
    case WavResult::Decoded: return audio;
    case WavResult::Failed: return nullptr;
    case WavResult::NotWav:
    case WavResult::NeedsConversion: break;
    }
#if defined(PORTABLEKIT_HAS_AVFORMAT)
    audio = std::make_shared<DecodedAudio>();
    if (read_with_ffmpeg(file, *audio, error)) return audio;
    return nullptr;
#else
    set_error(error, "this build reads only 16-, 24- or 32-bit WAV files at 44.1 kHz");
    return nullptr;
#endif
}

} // namespace portablekit::audio
