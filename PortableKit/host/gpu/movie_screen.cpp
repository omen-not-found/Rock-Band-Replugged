#include "movie_screen.hpp"

#include "../install/user_data.hpp"
#include "../profile.hpp"

// Its own copy of the PNG reader, private to this file (as texture_pack.cpp has).
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <thread>

namespace portablekit::gpu {
namespace {

constexpr std::uint32_t kWidth = 1280u;   // the composed picture, across

struct Screen {
    bool ready = false;
    bool tape = true;
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> frame;      // the frame at kWidth, RGBA
    std::vector<std::uint8_t> still;      // the frame over black: all but the screen
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0; // where the movie goes, in the composed picture
    std::uint32_t tick = 0;
};

// Bilinear resize of an RGBA picture.
std::vector<std::uint8_t> resize(const std::uint8_t *src, int sw, int sh, int dw, int dh) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(dw) * dh * 4u);
    for (int y = 0; y < dh; ++y) {
        const float fy = std::clamp((y + 0.5f) * sh / dh - 0.5f, 0.0f, static_cast<float>(sh - 1));
        const int y0 = static_cast<int>(fy), y1 = std::min(y0 + 1, sh - 1);
        const float wy = fy - y0;
        for (int x = 0; x < dw; ++x) {
            const float fx = std::clamp((x + 0.5f) * sw / dw - 0.5f, 0.0f, static_cast<float>(sw - 1));
            const int x0 = static_cast<int>(fx), x1 = std::min(x0 + 1, sw - 1);
            const float wx = fx - x0;
            for (int c = 0; c < 4; ++c) {
                const auto at = [&](int xx, int yy) { return static_cast<float>(src[(static_cast<std::size_t>(yy) * sw + xx) * 4 + c]); };
                const float v = (at(x0, y0) * (1 - wx) + at(x1, y0) * wx) * (1 - wy) + (at(x0, y1) * (1 - wx) + at(x1, y1) * wx) * wy;
                out[(static_cast<std::size_t>(y) * dw + x) * 4 + c] = static_cast<std::uint8_t>(std::lround(v));
            }
        }
    }
    return out;
}

Screen load() {
    Screen s;
    if (portablekit::env("NO_MOVIE_SCREEN") != nullptr) return s;
    s.tape = portablekit::env("NO_MOVIE_TAPE") == nullptr;
    const std::filesystem::path png = install::ui_file("movie_screen.png");
    std::error_code ec;
    if (!std::filesystem::exists(png, ec)) return s;
    std::ifstream file(png, std::ios::binary);
    const std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    int w = 0, h = 0, n = 0;
    stbi_uc *pixels = bytes.empty() ? nullptr
                                    : stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(bytes.data()),
                                                            static_cast<int>(bytes.size()), &w, &h, &n, 4);
    if (pixels == nullptr || w <= 0 || h <= 0) {
        std::cerr << "[movie] cannot read " << png.filename().string() << "\n";
        if (pixels != nullptr) stbi_image_free(pixels);
        return s;
    }
    float r[4] = {w * 0.2f, h * 0.2f, w * 0.8f, h * 0.8f};
    std::ifstream ini(png.parent_path() / "movie_screen.ini");
    for (std::string line; std::getline(ini, line);) {
        const auto eq = line.find('=');
        if (eq == std::string::npos || line.compare(0, 6, "screen") != 0) continue;
        float v[4];
        if (std::sscanf(line.c_str() + eq + 1, "%f , %f , %f , %f", &v[0], &v[1], &v[2], &v[3]) == 4)
            std::copy(v, v + 4, r);
    }
    s.width = kWidth;
    s.height = std::max(1u, static_cast<std::uint32_t>(std::lround(static_cast<double>(h) * kWidth / w)));
    s.frame = resize(pixels, w, h, static_cast<int>(s.width), static_cast<int>(s.height));
    stbi_image_free(pixels);
    const float k = static_cast<float>(kWidth) / w;
    s.x0 = r[0] * k, s.y0 = r[1] * k, s.x1 = r[2] * k, s.y1 = r[3] * k;
    // The frame over black, for every pixel the movie does not reach.
    s.still.resize(s.frame.size());
    for (std::size_t i = 0; i < s.frame.size(); i += 4) {
        const unsigned a = s.frame[i + 3];
        for (int c = 0; c < 3; ++c) s.still[i + c] = static_cast<std::uint8_t>(s.frame[i + c] * a / 255u);
        s.still[i + 3] = 255;
    }
    s.ready = true;
    std::cout << "[movie] movies shown on the screen in " << png.filename().string() << "\n";
    return s;
}

std::uint32_t hash(std::uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return x;
}

} // namespace

namespace {
// Whether a movie has shown a picture since launch: the frames the game
// writes itself before that (a blank one at boot) are not shown on the TV,
// and every one after is (movies, and screens drawn the same way, such as
// the credits).
std::atomic<bool> movie_seen{false};
} // namespace

void note_movie_picture() { movie_seen = true; }

bool compose_movie_screen(const std::uint8_t *pixels, std::uint32_t width, std::uint32_t height, std::uint32_t stride,
                          std::vector<std::uint8_t> &out, std::uint32_t &out_width, std::uint32_t &out_height) {
    static Screen screen = load();
    if (!screen.ready || pixels == nullptr || width == 0u || height == 0u) return false;
    if (!movie_seen.load()) return false;
    Screen &s = screen;
    const std::uint32_t t = ++s.tick;
    out_width = s.width, out_height = s.height;
    // Only the screen changes: the rest is set the first time (`out` is the caller's, kept between frames).
    if (out.size() != s.still.size()) out = s.still;
    const int rx0 = std::max(0, static_cast<int>(std::floor(s.x0)));
    const int ry0 = std::max(0, static_cast<int>(std::floor(s.y0)));
    const int rx1 = std::min(static_cast<int>(s.width), static_cast<int>(std::ceil(s.x1)));
    const int ry1 = std::min(static_cast<int>(s.height), static_cast<int>(std::ceil(s.y1)));
    const float sx = width / (s.x1 - s.x0), sy = height / (s.y1 - s.y0);
    // A worn tape: a slow wobble across, a tracking band rolling down now
    // and then, colour fringes, grain, raised blacks, scan lines.
    const float band = std::fmod(t * 1.6f, (s.y1 - s.y0) * 3.0f);   // the band, where it is (off screen two thirds of the time)
    const auto channel = [&](float fx, int y, int c) {
        const float x = std::clamp(fx, 0.0f, static_cast<float>(width - 1));
        const int x0 = static_cast<int>(x), x1 = std::min(x0 + 1, static_cast<int>(width) - 1);
        const float w = x - x0;
        const std::uint8_t *row = pixels + static_cast<std::size_t>(y) * stride * 4u;
        return row[x0 * 4 + c] * (1 - w) + row[x1 * 4 + c] * w;
    };
    // The screen's rows in a few strips at once (a movie frame is ~200k pixels).
    const auto rows = [&](int from, int to) {
    for (int y = from; y < to; ++y) {
        const float v = (y + 0.5f - s.y0) * sy;
        const int src_y = std::clamp(static_cast<int>(v), 0, static_cast<int>(height) - 1);
        float shift = 0.0f, grain = 6.0f, line = 1.0f;
        if (s.tape) {
            shift = 0.5f * std::sin(y * 0.045f + t * 0.11f);
            const float d = std::fabs(y - s.y0 - band);
            if (d < 10.0f) {
                shift += (static_cast<float>(hash(y * 131u + t) & 255u) / 255.0f - 0.5f) * 6.0f * (1 - d / 10.0f);
                grain = 30.0f;
            }
            line = (y % 3 == 2) ? 0.78f : 1.0f;
        }
        const float ny = (y + 0.5f - s.y0) / (s.y1 - s.y0) * 2 - 1;
        for (int x = rx0; x < rx1; ++x) {
            std::uint8_t *o = &out[(static_cast<std::size_t>(y) * s.width + x) * 4];
            const float u = (x + 0.5f - s.x0) * sx - 0.5f + shift;
            float r, g, b;
            if (s.tape) {
                r = channel(u + 1.5f, src_y, 0), g = channel(u, src_y, 1), b = channel(u - 1.0f, src_y, 2);
                const float luma = 0.3f * r + 0.59f * g + 0.11f * b;
                r = r * 0.8f + luma * 0.2f, g = g * 0.8f + luma * 0.2f, b = b * 0.8f + luma * 0.2f;
                const float n = (static_cast<float>(hash(static_cast<std::uint32_t>(x) * 7919u + y * 104729u + t * 31u) & 255u) / 255.0f - 0.5f) * grain;
                const float nx = (x + 0.5f - s.x0) / (s.x1 - s.x0) * 2 - 1;
                const float vignette = (1.0f - 0.28f * (nx * nx + ny * ny)) * line;
                r = (14 + r * 0.92f * 1.03f + n) * vignette, g = (14 + g * 0.92f + n) * vignette, b = (16 + b * 0.92f * 0.95f + n) * vignette;
            } else {
                r = channel(u, src_y, 0), g = channel(u, src_y, 1), b = channel(u, src_y, 2);
            }
            // The frame over the movie (its glass, the bezel's rounded corners).
            const float a = s.frame[(static_cast<std::size_t>(y) * s.width + x) * 4 + 3] / 255.0f;
            const std::uint8_t *f = &s.frame[(static_cast<std::size_t>(y) * s.width + x) * 4];
            o[0] = static_cast<std::uint8_t>(std::clamp(r * (1 - a) + f[0] * a, 0.0f, 255.0f));
            o[1] = static_cast<std::uint8_t>(std::clamp(g * (1 - a) + f[1] * a, 0.0f, 255.0f));
            o[2] = static_cast<std::uint8_t>(std::clamp(b * (1 - a) + f[2] * a, 0.0f, 255.0f));
            o[3] = 255;
        }
    }
    };
    constexpr int kStrips = 4;
    std::thread helpers[kStrips - 1];
    const int span = (ry1 - ry0 + kStrips - 1) / kStrips;
    for (int i = 1; i < kStrips; ++i)
        helpers[i - 1] = std::thread(rows, std::min(ry1, ry0 + i * span), std::min(ry1, ry0 + (i + 1) * span));
    rows(ry0, std::min(ry1, ry0 + span));
    for (std::thread &h : helpers) h.join();
    return true;
}

} // namespace portablekit::gpu
