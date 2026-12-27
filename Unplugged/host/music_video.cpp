#include "music_video.hpp"

#include "gpu/underlay.hpp"
#include "install/user_data.hpp"
#include "hle/hle_common.hpp"
#include "profile.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>
#include <cctype>
#include <cstdlib>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#if defined(PORTABLEKIT_HAS_AVFORMAT)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
}
#define UNPLUGGED_PLAYS_VIDEO 1
#elif defined(PORTABLEKIT_HAS_FFMPEG)
extern "C" {
#include <libavcodec/avcodec.h>
}
#define UNPLUGGED_PLAYS_VIDEO 1
#endif

namespace unplugged::music_video {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr double kSampleRate = 44100.0;
// The game decodes audio ahead of what is heard; the picture waits this long.
constexpr double kDecodeLead = 0.10;
// No new audio for this long: the song is paused or over, and the video
// hides. The game decodes the song ahead in bursts, with gaps of up to 0.6 s
// (traced) while what it decoded plays.
constexpr auto kStale = std::chrono::milliseconds(1500);
// The picture is made at most this wide (the PSP screen's shape, 480x272).
constexpr int kWidth = 960, kHeight = 544;
// The copy of a video for a Switch or a phone (make_device_copy): H.264 as a
// plain stream, kDeviceRate pictures a second, each after an access unit
// delimiter. It needs no container reader, which those builds do not have,
// and is small enough to decode there without the graphics chip's help.
constexpr const char *kDeviceVideo = "video.h264";
constexpr int kDeviceRate = 30;
constexpr std::uint8_t kDelimiter[] = {0, 0, 0, 1, 0x09, 0xF0};

bool disabled() {
    static const bool off = portablekit::env("NO_MUSIC_VIDEO") != nullptr;
    return off;
}

struct Player {
    fs::path folder;
    fs::path video;
    double offset{};
    std::atomic<bool> stop{false};
    std::mutex mutex;
    double audio_seconds{-1.0};  // the newest audio position, in the song's seconds
    Clock::time_point audio_at{};
    std::thread thread;

    double base_seconds{-1.0};   // the clock: the song at base_at, then real time
    Clock::time_point base_at{};

    // A song position the audio reported: the clock runs on real time and
    // follows it (decoded in bursts, a position is never behind the music,
    // only ahead of it): pulled back at once when ahead of it, eased
    // forward when behind, restarted on a jump (a restart, a seek).
    void heard(double seconds, Clock::time_point at) {
        audio_seconds = seconds;
        audio_at = at;
        const double clock = base_seconds + std::chrono::duration<double>(at - base_at).count();
        if (base_seconds < 0.0 || std::abs(clock - seconds) > 1.0 || seconds < clock) {
            base_seconds = seconds;
            base_at = at;
        } else {
            base_seconds += (seconds - clock) * 0.05;
        }
    }

    // Whether the song's sound has only been decoded ahead of its start: the
    // lead-in and a little more (the first chunk the game decodes).
    bool before_start() {
        std::lock_guard lock(mutex);
        return audio_seconds < offset + 2.0;
    }

    // Whether the song's sound has been heard at all yet.
    bool heard() {
        std::lock_guard lock(mutex);
        return audio_seconds >= 0.0;
    }

    // Where the song is now, in the video's seconds; false while stale.
    bool now(double &seconds) {
        std::lock_guard lock(mutex);
        if (audio_seconds < 0.0 || base_seconds < 0.0) return false;
        const auto at = Clock::now();
        if (at - audio_at > kStale) return false;
        seconds = base_seconds + std::chrono::duration<double>(at - base_at).count() - offset - kDecodeLead;
        return true;
    }
};

std::mutex players_mutex;
std::shared_ptr<Player> current;
std::atomic<bool> showing{false};

// A path as UTF-8; path::string() throws on Windows for names outside the ANSI code page.
std::string utf8(const std::filesystem::path &p) {
    const std::u8string u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

std::string upper(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return text;
}

// The look's shading of a kWidth by kHeight picture, made once per look:
// per pixel, how much of the picture stays (of 256), and per channel how
// much of the way to white light takes it (of 256, a "screen" blend; none yet).
struct Shading {
    Look look{};
    std::vector<std::uint16_t> keep;
    std::vector<std::uint32_t> light;  // R, G, B screen amounts, as the picture's pixels
};

const Shading &shading(Look value) {
    static std::mutex mutex;
    static std::shared_ptr<Shading> made;
    std::lock_guard lock(mutex);
    if (made && made->look == value) return *made;
    auto next = std::make_shared<Shading>();
    next->look = value;
    next->keep.resize(static_cast<std::size_t>(kWidth) * kHeight, 256u);
    next->light.resize(next->keep.size(), 0u);
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * kWidth + x;
            // From the centre, 1 at the middle of each edge.
            const float dx = (x + 0.5f) / kWidth * 2.0f - 1.0f, dy = (y + 0.5f) / kHeight * 2.0f - 1.0f;
            const float r = std::sqrt(0.85f * dx * dx + dy * dy);
            const float t = std::clamp((r - 0.30f) / 0.95f, 0.0f, 1.0f);
            float keep = 1.0f - 0.78f * t * t * (3.0f - 2.0f * t);
            float glow = 0.0f;
            if (value == Look::Plain) keep = 1.0f, glow = 0.0f;
            next->keep[i] = static_cast<std::uint16_t>(std::lround(keep * 256.0f));
            const auto channel = [&](float c) {
                return static_cast<std::uint32_t>(std::clamp(glow * c / 255.0f * 256.0f, 0.0f, 255.0f));
            };
            next->light[i] = channel(40.0f) | channel(110.0f) << 8u | channel(255.0f) << 16u;
        }
    }
    made = std::move(next);
    return *made;
}

void shade(portablekit::gpu::UnderlayFrame &picture) {
    const Look value = look();
    if (value == Look::Plain || picture.width != static_cast<std::uint32_t>(kWidth) ||
        picture.height != static_cast<std::uint32_t>(kHeight))
        return;
    const Shading &s = shading(value);
    const auto mix = [](std::uint32_t c, std::uint32_t k, std::uint32_t l) {
        const std::uint32_t base = (c * k) >> 8u;
        return base + (((255u - base) * l) >> 8u);
    };
    for (std::size_t i = 0; i < picture.pixels.size(); ++i) {
        const std::uint32_t p = picture.pixels[i], k = s.keep[i], l = s.light[i];
        const std::uint32_t r = mix(p & 0xFFu, k, l & 0xFFu);
        const std::uint32_t g = mix((p >> 8u) & 0xFFu, k, (l >> 8u) & 0xFFu);
        const std::uint32_t b = mix((p >> 16u) & 0xFFu, k, (l >> 16u) & 0xFFu);
        picture.pixels[i] = (p & 0xFF000000u) | b << 16u | g << 8u | r;
    }
}

#if defined(UNPLUGGED_PLAYS_VIDEO)
// A YUV 4:2:0 picture, cropped to the screen's shape and scaled to kWidth by
// kHeight, as RGBA.
std::shared_ptr<portablekit::gpu::UnderlayFrame> to_rgba(const AVFrame &frame) {
    const int w = frame.width, h = frame.height;
    // The source rectangle with the screen's shape, centred: the video fills it.
    int cw = w, ch = h;
    if (w * kHeight > h * kWidth) cw = h * kWidth / kHeight;
    else ch = w * kHeight / kWidth;
    const int x0 = (w - cw) / 2, y0 = (h - ch) / 2;
    auto out = std::make_shared<portablekit::gpu::UnderlayFrame>();
    out->width = kWidth;
    out->height = kHeight;
    out->pixels.resize(static_cast<std::size_t>(kWidth) * kHeight);
    const bool full_range = frame.color_range == AVCOL_RANGE_JPEG || frame.format == AV_PIX_FMT_YUVJ420P;
    for (int y = 0; y < kHeight; ++y) {
        const int sy = y0 + y * ch / kHeight;
        const std::uint8_t *Y = frame.data[0] + static_cast<std::ptrdiff_t>(sy) * frame.linesize[0];
        const std::uint8_t *U = frame.data[1] + static_cast<std::ptrdiff_t>(sy / 2) * frame.linesize[1];
        const std::uint8_t *V = frame.data[2] + static_cast<std::ptrdiff_t>(sy / 2) * frame.linesize[2];
        std::uint32_t *row = out->pixels.data() + static_cast<std::size_t>(y) * kWidth;
        for (int x = 0; x < kWidth; ++x) {
            const int sx = x0 + x * cw / kWidth;
            float l = Y[sx], u = U[sx / 2] - 128.0f, v = V[sx / 2] - 128.0f;
            if (!full_range) l = (l - 16.0f) * 1.164f, u *= 1.138f, v *= 1.138f;
            const auto clamp = [](float c) { return static_cast<std::uint32_t>(std::clamp(c, 0.0f, 255.0f)); };
            // BT.709, which HD video uses.
            const std::uint32_t r = clamp(l + 1.5748f * v);
            const std::uint32_t g = clamp(l - 0.1873f * u - 0.4681f * v);
            const std::uint32_t b = clamp(l + 1.8556f * u);
            row[x] = r | g << 8u | b << 16u | 0xFF000000u;
        }
    }
    shade(*out);
    return out;
}

// The first picture during the lead-in: black, brightening to the picture
// over the lead-in's last kFadeIn seconds.
constexpr double kFadeIn = 1.5;

std::shared_ptr<portablekit::gpu::UnderlayFrame> faded(const portablekit::gpu::UnderlayFrame &picture, double light) {
    auto out = std::make_shared<portablekit::gpu::UnderlayFrame>();
    out->width = picture.width;
    out->height = picture.height;
    out->pixels.resize(picture.pixels.size());
    const auto scale = static_cast<std::uint32_t>(std::clamp(light, 0.0, 1.0) * 256.0);
    for (std::size_t i = 0; i < picture.pixels.size(); ++i) {
        const std::uint32_t p = picture.pixels[i];
        const std::uint32_t r = ((p & 0xFFu) * scale) >> 8u, g = (((p >> 8u) & 0xFFu) * scale) >> 8u,
                            b = (((p >> 16u) & 0xFFu) * scale) >> 8u;
        out->pixels[i] = (p & 0xFF000000u) | (b << 16u) | (g << 8u) | r;
    }
    return out;
}

// The pictures of a video, one after the other.
class Pictures {
public:
    Pictures() = default;
    Pictures(const Pictures &) = delete;
    Pictures &operator=(const Pictures &) = delete;
    ~Pictures() {
        av_packet_free(&packet_);
        avcodec_free_context(&context_);
#if defined(PORTABLEKIT_HAS_AVFORMAT)
        avformat_close_input(&format_);
#endif
    }

    bool open(const fs::path &file) {
        const std::string name = utf8(file);
        const AVCodec *codec = nullptr;
        packet_ = av_packet_alloc();
        if (file.extension() == ".h264") {
            stream_file_.open(file, std::ios::binary);
            codec = avcodec_find_decoder(AV_CODEC_ID_H264);
            if (!stream_file_ || codec == nullptr) {
                std::cerr << "[video] cannot open " << name << "\n";
                return false;
            }
            context_ = avcodec_alloc_context3(codec);
        } else {
#if defined(PORTABLEKIT_HAS_AVFORMAT)
            if (avformat_open_input(&format_, name.c_str(), nullptr, nullptr) != 0) {
                std::cerr << "[video] cannot open " << name << "\n";
                return false;
            }
            avformat_find_stream_info(format_, nullptr);
            stream_ = av_find_best_stream(format_, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
            context_ = stream_ >= 0 && codec != nullptr ? avcodec_alloc_context3(codec) : nullptr;
            if (context_ != nullptr && avcodec_parameters_to_context(context_, format_->streams[stream_]->codecpar) < 0)
                avcodec_free_context(&context_);
            if (context_ != nullptr) base_ = av_q2d(format_->streams[stream_]->time_base);
#endif
        }
        if (context_ != nullptr) context_->thread_count = 0;
        if (context_ == nullptr || avcodec_open2(context_, codec, nullptr) < 0) {
            std::cerr << "[video] no video stream to decode in " << name << "\n";
            return false;
        }
        std::cout << "[video] " << name << ": " << codec->name << "\n";
        return true;
    }

    // The next picture and its time in seconds; false at the end.
    bool next(AVFrame *frame, double &seconds) {
        int got = avcodec_receive_frame(context_, frame);
        while (got == AVERROR(EAGAIN) && !ended_) {
            if (!read()) {
                avcodec_send_packet(context_, nullptr);
                ended_ = true;
            } else {
                avcodec_send_packet(context_, packet_);
                av_packet_unref(packet_);
            }
            got = avcodec_receive_frame(context_, frame);
        }
        if (got < 0) return false;
        if (stream_file_.is_open()) seconds = static_cast<double>(shown_++) / kDeviceRate;
        else seconds = frame->best_effort_timestamp == AV_NOPTS_VALUE ? 0.0 : static_cast<double>(frame->best_effort_timestamp) * base_;
        return true;
    }

private:
    bool read() {
#if defined(PORTABLEKIT_HAS_AVFORMAT)
        if (format_ != nullptr) {
            while (av_read_frame(format_, packet_) >= 0) {
                if (packet_->stream_index == stream_) return true;
                av_packet_unref(packet_);
            }
            return false;
        }
#endif
        // Up to the next picture's delimiter, which begins the buffer.
        for (std::size_t from = sizeof(kDelimiter);;) {
            const auto begin = bytes_.begin() + static_cast<std::ptrdiff_t>(std::min(from, bytes_.size()));
            const auto end = std::search(begin, bytes_.end(), std::begin(kDelimiter), std::end(kDelimiter) - 1);
            if (end != bytes_.end() || !stream_file_) {
                const auto size = static_cast<std::size_t>(end - bytes_.begin());
                if (size == 0u || av_new_packet(packet_, static_cast<int>(size)) < 0) return false;
                std::memcpy(packet_->data, bytes_.data(), size);
                bytes_.erase(bytes_.begin(), end);
                return true;
            }
            from = bytes_.size() > 2u * sizeof(kDelimiter) ? bytes_.size() - sizeof(kDelimiter) : sizeof(kDelimiter);
            const std::size_t had = bytes_.size();
            bytes_.resize(had + (1u << 16u));
            stream_file_.read(reinterpret_cast<char *>(bytes_.data() + had), 1 << 16);
            bytes_.resize(had + static_cast<std::size_t>(stream_file_.gcount()));
        }
    }

    AVCodecContext *context_{};
    AVPacket *packet_{};
    std::ifstream stream_file_;
    std::vector<std::uint8_t> bytes_;
    std::int64_t shown_{};
    bool ended_{};
    double base_{};
#if defined(PORTABLEKIT_HAS_AVFORMAT)
    AVFormatContext *format_{};
    int stream_{-1};
#endif
};

void play(std::shared_ptr<Player> player) {
    // A moment first: the song list opens every song's chart in a burst, each
    // replacing the last one's player before it opens anything.
    for (int i = 0; i < 30 && !player->stop.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (player->stop.load()) return;
    Pictures pictures;
    if (!pictures.open(player->video)) return;
    AVFrame *frame = av_frame_alloc();
    bool warned = false;
    std::shared_ptr<portablekit::gpu::UnderlayFrame> shown, first;
    while (!player->stop.load()) {
        double pts = 0.0;
        if (!pictures.next(frame, pts)) break;  // the video's end: its last picture stays
        if (frame->format != AV_PIX_FMT_YUV420P && frame->format != AV_PIX_FMT_YUVJ420P) {
            if (!warned) std::cerr << "[video] pictures in an unsupported format (" << frame->format << ")\n";
            warned = true;
            av_frame_unref(frame);
            continue;
        }
        // Wait until the song reaches this picture; skip it if the song is past the next one.
        bool late = false;
        for (;;) {
            if (player->stop.load()) break;
            double now = 0.0;
            if (!player->now(now)) {
                // The song is loading and its sound has not started: black
                // in place of the venue (underlay_instead), not the band.
                // Also when the game decoded the song's first moments and
                // then waits (the band's intro, traced): not a pause.
                if (!player->heard() || player->before_start()) {
                    if (!first) first = to_rgba(*frame);
                    if (!showing.exchange(true)) portablekit::gpu::set_underlay(faded(*first, 0.0));
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    continue;
                }
                if (showing.exchange(false)) {
                    portablekit::gpu::set_underlay(nullptr);
                    static const bool trace = portablekit::env("TRACE_MUSIC_VIDEO") != nullptr;
                    if (trace) {
                        std::lock_guard lock(player->mutex);
                        std::cout << "[video] hidden: last position " << player->audio_seconds << " s, "
                                  << std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - player->audio_at).count()
                                  << " ms ago\n";
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            if (!showing.load() && shown) {
                portablekit::gpu::set_underlay(shown);
                showing = true;
            }
            if (pts <= now) {
                late = pts + 0.1 < now && shown != nullptr;
                break;
            }
            if (shown == nullptr) {
                // The lead-in: the first picture fades in from black.
                if (!first) first = to_rgba(*frame);
                portablekit::gpu::set_underlay(faded(*first, 1.0 - (pts - now) / kFadeIn));
                showing = true;
                std::this_thread::sleep_for(std::chrono::milliseconds(33));
                continue;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(std::clamp(static_cast<int>((pts - now) * 1000.0), 1, 10)));
        }
        if (!late && !player->stop.load()) {
            shown = to_rgba(*frame);
            double now = 0.0;
            if (player->now(now)) {
                portablekit::gpu::set_underlay(shown);
                showing = true;
            }
        }
        av_frame_unref(frame);
    }
    // At the video's end its last picture stays until the song stops.
    while (!player->stop.load()) {
        double now = 0.0;
        const bool live = player->now(now);
        if (!live && showing.exchange(false)) portablekit::gpu::set_underlay(nullptr);
        if (live && !showing.load() && shown) {
            portablekit::gpu::set_underlay(shown);
            showing = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    av_frame_free(&frame);
}
#endif

void stop_current() {
    std::shared_ptr<Player> old;
    {
        std::lock_guard lock(players_mutex);
        old = std::move(current);
    }
    if (old) {
        old->stop = true;
        if (old->thread.joinable()) old->thread.join();
    }
    showing = false;
    portablekit::gpu::set_underlay(nullptr);
}

} // namespace

namespace {
fs::path choice_file() { return portablekit::install::user_data_directory() / "music_videos.ini"; }
std::atomic<int> choice{-1};  // -1: not read yet
std::atomic<int> look_choice{static_cast<int>(Look::Vignette)};

Look look_from(const std::string &text, Look fallback) {
    if (text.find("plain") != std::string::npos) return Look::Plain;
    if (text.find("vignette") != std::string::npos) return Look::Vignette;
    return fallback;
}

void read_choices() {
    if (choice.load() >= 0) return;
    std::ifstream in(choice_file());
    int on = 1;
    Look value = Look::Vignette;
    for (std::string line; std::getline(in, line);) {
        if (line.rfind("music_videos", 0) == 0) on = line.find("off") != std::string::npos ? 0 : 1;
        else if (line.rfind("look", 0) == 0) value = look_from(line, value);
    }
    if (const char *forced = portablekit::env("MUSIC_VIDEO_LOOK")) value = look_from(forced, value);
    look_choice = static_cast<int>(value);
    choice = on;
}

void write_choices() {
    std::ofstream(choice_file()) << (choice.load() == 1 ? "music_videos = on\n" : "music_videos = off\n")
                                 << "look = " << look_name(static_cast<Look>(look_choice.load())) << "\n";
}
} // namespace

bool enabled() {
    read_choices();
    return choice.load() == 1;
}

void set_enabled(bool on) {
    read_choices();
    choice = on ? 1 : 0;
    write_choices();
    if (!on) stop_current();
}

Look look() {
    read_choices();
    return static_cast<Look>(look_choice.load());
}

void set_look(Look value) {
    read_choices();
    look_choice = static_cast<int>(value);
    write_choices();
}

const char *look_name(Look value) {
    switch (value) {
    case Look::Plain: return "plain";
    default: return "vignette";
    }
}

fs::path video_in(const fs::path &folder) {
    std::error_code ec;
#if !defined(PORTABLEKIT_HAS_AVFORMAT)
    // Only the copy made for a device plays here.
    const fs::path copy = folder / kDeviceVideo;
    return fs::is_regular_file(copy, ec) ? copy : fs::path{};
#endif
    // UNPLUGGED_DEVICE_VIDEO plays the device's copy on a PC, to compare.
    static const bool device = portablekit::env("DEVICE_VIDEO") != nullptr;
    if (device && fs::is_regular_file(folder / kDeviceVideo, ec)) return folder / kDeviceVideo;
    for (const char *extension : {".mp4", ".mkv", ".webm", ".mov", ".m4v"}) {
        const fs::path candidate = folder / (std::string("video") + extension);
        if (fs::is_regular_file(candidate, ec)) return candidate;
    }
    return {};
}

bool needs_device_copy(const fs::path &folder) {
#if defined(PORTABLEKIT_HAS_AVFORMAT)
    std::error_code ec;
    return !video_in(folder).empty() && !fs::is_regular_file(folder / kDeviceVideo, ec);
#else
    (void)folder;
    return false;
#endif
}

bool make_device_copy(const fs::path &folder) {
#if defined(PORTABLEKIT_HAS_AVFORMAT)
    Pictures pictures;
    const fs::path video = video_in(folder);
    if (video.empty() || !pictures.open(video)) return false;
    const AVCodec *codec = avcodec_find_encoder_by_name("libopenh264");
    AVCodecContext *context = codec != nullptr ? avcodec_alloc_context3(codec) : nullptr;
    if (context == nullptr) {
        std::cerr << "[video] this FFmpeg has no H.264 encoder (libopenh264)\n";
        return false;
    }
    context->width = kWidth;
    context->height = kHeight;
    context->pix_fmt = AV_PIX_FMT_YUV420P;
    context->time_base = {1, kDeviceRate};
    context->framerate = {kDeviceRate, 1};
    context->bit_rate = 2500000;
    context->gop_size = 2 * kDeviceRate;
    // Several slices, so the device's cores share a picture.
    context->slices = 4;
    context->thread_count = 4;
    AVFrame *in = av_frame_alloc(), *out = av_frame_alloc();
    AVPacket *packet = av_packet_alloc();
    out->width = kWidth;
    out->height = kHeight;
    out->format = AV_PIX_FMT_YUV420P;
    bool ok = avcodec_open2(context, codec, nullptr) >= 0 && av_frame_get_buffer(out, 0) >= 0;
    const fs::path target = folder / kDeviceVideo, partial = folder / "video.h264.part";
    std::ofstream file(partial, std::ios::binary);
    const auto drain = [&] {
        while (avcodec_receive_packet(context, packet) >= 0) {
            file.write(reinterpret_cast<const char *>(kDelimiter), sizeof(kDelimiter));
            file.write(reinterpret_cast<const char *>(packet->data), packet->size);
            av_packet_unref(packet);
        }
    };
    // One plane, cropped as the PC's picture is and scaled, four points a pixel.
    const auto plane = [&](int index, int divide) {
        const int w = in->width, h = in->height;
        int cw = w, ch = h;
        if (w * kHeight > h * kWidth) cw = h * kWidth / kHeight;
        else ch = w * kHeight / kWidth;
        const int ow = kWidth / divide, oh = kHeight / divide, iw = cw / divide, ih = ch / divide;
        const int x0 = (w - cw) / 2 / divide, y0 = (h - ch) / 2 / divide;
        const bool full = in->color_range == AVCOL_RANGE_JPEG || in->format == AV_PIX_FMT_YUVJ420P;
        for (int y = 0; y < oh; ++y) {
            const std::uint8_t *a = in->data[index] + static_cast<std::ptrdiff_t>(y0 + (4 * y + 1) * ih / (4 * oh)) * in->linesize[index];
            const std::uint8_t *b = in->data[index] + static_cast<std::ptrdiff_t>(y0 + (4 * y + 3) * ih / (4 * oh)) * in->linesize[index];
            std::uint8_t *row = out->data[index] + static_cast<std::ptrdiff_t>(y) * out->linesize[index];
            for (int x = 0; x < ow; ++x) {
                const int l = x0 + (4 * x + 1) * iw / (4 * ow), r = x0 + (4 * x + 3) * iw / (4 * ow);
                int value = (a[l] + a[r] + b[l] + b[r] + 2) / 4;
                if (full) value = index == 0 ? 16 + value * 219 / 255 : 128 + (value - 128) * 224 / 255;
                row[x] = static_cast<std::uint8_t>(value);
            }
        }
    };
    std::int64_t written = 0;
    double seconds = 0.0;
    while (ok && pictures.next(in, seconds)) {
        // Each picture stands for the moments up to its own time.
        if (in->format != AV_PIX_FMT_YUV420P && in->format != AV_PIX_FMT_YUVJ420P) {
            std::cerr << "[video] pictures in an unsupported format (" << in->format << ")\n";
            ok = false;
        } else if (seconds * kDeviceRate + 0.5 >= static_cast<double>(written)) {
            ok = av_frame_make_writable(out) >= 0;
            if (ok) plane(0, 1), plane(1, 2), plane(2, 2);
            while (ok && static_cast<double>(written) <= seconds * kDeviceRate + 0.5) {
                out->pts = written++;
                ok = avcodec_send_frame(context, out) >= 0;
                drain();
            }
        }
        av_frame_unref(in);
    }
    if (ok) avcodec_send_frame(context, nullptr), drain();
    av_packet_free(&packet);
    av_frame_free(&in);
    av_frame_free(&out);
    avcodec_free_context(&context);
    file.close();
    std::error_code ec;
    ok = ok && file.good() && written > 0;
    if (ok) fs::rename(partial, target, ec);
    if (!ok || ec) fs::remove(partial, ec);
    std::cout << "[video] copy for a Switch or phone: " << (ok ? "made, " : "failed, ") << written << " pictures, " << utf8(folder.filename()) << "\n";
    return ok;
#else
    (void)folder;
    return false;
#endif
}

void song_started(const fs::path &folder) {
    {
        // Already made ready when the song's chart was opened (song_loading).
        std::lock_guard lock(players_mutex);
        if (current && upper(utf8(current->folder)) == upper(utf8(folder))) return;
    }
    stop_current();
    if (disabled() || !enabled()) return;
    const fs::path video = video_in(folder);
    if (video.empty()) return;
#if defined(UNPLUGGED_PLAYS_VIDEO)
    auto player = std::make_shared<Player>();
    player->folder = folder;
    player->video = video;
    std::ifstream ini(folder / "video.ini");
    for (std::string line; std::getline(ini, line);) {
        const auto equals = line.find('=');
        if (equals != std::string::npos && line.substr(0, line.find_first_of(" =")) == "offset")
            player->offset = std::atof(line.c_str() + equals + 1);
    }
    player->thread = std::thread(play, player);
    std::lock_guard lock(players_mutex);
    current = std::move(player);
#endif
}

void song_loading(const fs::path &folder) {
    // The song list opens every song's chart at once: only a chart opened on
    // its own is a song about to be played (traced: at the start of the
    // band's intro, before the song's sound).
    song_started(folder);
}

void other_audio() {
    std::shared_ptr<Player> player;
    {
        std::lock_guard lock(players_mutex);
        player = current;
    }
    if (player && !player->heard()) stop_current();
}

void audio_progress(const fs::path &file, std::int64_t sample) {
    std::shared_ptr<Player> player;
    {
        std::lock_guard lock(players_mutex);
        player = current;
    }
    if (!player || upper(utf8(file.parent_path())) != upper(utf8(player->folder))) return;
    if (upper(utf8(file.stem())) == "PREVIEW") return;  // the song list's preview, not the song
    // UNPLUGGED_TRACE_MUSIC_VIDEO: each position the tracks report.
    static const bool trace = portablekit::env("TRACE_MUSIC_VIDEO") != nullptr;
    if (trace)
        std::cout << "[video] " << utf8(file.filename()) << " at " << static_cast<double>(sample) / kSampleRate
                  << " s, " << std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count() % 100000
                  << " ms\n";
    std::lock_guard lock(player->mutex);
    player->heard(static_cast<double>(sample) / kSampleRate, Clock::now());
}

bool underlay_instead(const portablekit::UnderlayPoint &point) {
    // Gameplay, each game frame (traced): the venue and the band are drawn
    // offscreen and blurred into the texture at 0x04154000, which a
    // full-screen sprite puts on the screen (0x04000000 and 0x04044000, one
    // game frame each); the highways and the HUD come after it. The video is
    // drawn in place of that sprite, so the venue never shows. (Going by the
    // frame's clears instead put it in the wrong place in some frames: the
    // game draws at 30 frames a second, so its frames and the renderer's do
    // not line up.)
    constexpr std::uint32_t kVenue = 0x04154000u;
    if (!point.through || point.clear_mode || point.texture != kVenue) return false;
    static const bool trace = portablekit::env("TRACE_MUSIC_VIDEO") != nullptr;
    if (trace) std::cout << "[video] venue on 0x" << std::hex << point.target << std::dec << ", showing " << showing.load() << "\n";
    if (point.target != 0x04000000u && point.target != 0x04044000u) return false;
    return showing.load(std::memory_order_relaxed);
}

} // namespace unplugged::music_video
