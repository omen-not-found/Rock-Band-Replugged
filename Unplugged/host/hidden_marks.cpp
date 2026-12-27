#include "hidden_marks.hpp"

#include <cmath>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <set>
#include <tuple>

namespace unplugged {

namespace {

// UNPLUGGED_HIDE_TEXT_IN=x0,y0,x1,y1: leaves out the game's text (its two
// font sheets) inside that box of the PSP screen. For captures only, such
// as the Music Store's art made from the song list without its title.
struct TextBox { bool on = false; float x0{}, y0{}, x1{}, y1{}; };

const TextBox &text_box() {
    static const TextBox box = [] {
        TextBox b;
        if (const char *t = std::getenv("UNPLUGGED_HIDE_TEXT_IN"); t != nullptr)
            b.on = std::sscanf(t, "%f,%f,%f,%f", &b.x0, &b.y0, &b.x1, &b.y1) == 4;
        return b;
    }();
    return box;
}

// The game's "LOADING / Please wait" banner, which slides up from the bottom
// at every load. It is left out (the load shows black); UNPLUGGED_LOADING_BANNER=1
// shows it. Its pieces, in the order the game draws them: a dotted edge, a
// black band, the red pattern, a small mark, a shade, then its two lines of
// text. The edge starts it; the text after it, below the edge, is its own.
struct Banner {
    bool on = false;      // this frame drew one
    bool seen = false;    // since the last take_loading_banner()
    float top = 0.0f;     // its edge
    bool red_now = false;   // this frame drew its red pattern
    bool red_last = false;  // the last frame did
    bool edge_now = false;   // this frame drew a dotted edge
    bool other_edge = false; // the last frame drew one that was not a banner's
    bool saving = false;     // this frame drew the save message's text
    bool loading = false;    // or the loading text
    int saving_frames = 0;   // how many frames the save message has been up
    int since_saving = 0;    // and since it was last drawn
    bool show = false;       // it stays: something to read, so nothing is hidden
};
Banner &banner() { static Banner b; return b; }

bool hide_banner() {
    static const bool shown = [] { const char *t = std::getenv("UNPLUGGED_LOADING_BANNER"); return t != nullptr && *t == '1'; }();
    return !shown;
}

bool banner_edge(const portablekit::ScreenDraw &d) {
    return d.texture_width == 64u && d.texture_height == 16u && d.color == 0xff79b3bfu;
}

// The banner's red pattern, the one piece no other screen draws. The quit
// question has the same dotted edges, shade and grey text (its unselected
// answer), so those only count with the red pattern.
bool banner_red(const portablekit::ScreenDraw &d) {
    return d.texture_width == 64u && d.texture_height == 32u && d.color == 0xff000046u;
}

// "SAVING", and what it saves ("Do not remove the Memory Stick..."), on the
// same red pattern across the middle of the screen. The port has written the
// save by the time the game draws it, so it flashed by for five frames.
bool saving_text(const portablekit::ScreenDraw &d) {
    return (d.texture_width == 512u && d.texture_height == 256u && d.color == 0xffefefefu) ||
           (d.texture_width == 256u && d.texture_height == 256u && d.color == 0xffdfdfdfu);
}

// A save message still up after this many frames is no passing one (a save
// that failed, say): it is shown.
constexpr int kSavingFrames = 60;

bool banner_piece(const portablekit::ScreenDraw &d) {
    const float w = d.x1 - d.x0;
    const std::uint32_t tw = d.texture_width, th = d.texture_height;
    if (tw == 32u && th == 1u && d.color == 0xff000000u && w > 600.0f) return true;     // the black band
    if (tw == 32u && th == 4u && d.color == 0xbf000000u && w > 600.0f) return true;     // the shade
    return false;
}

} // namespace

bool flashes_as_they_were() {
    static const bool as_they_were = [] { const char *t = std::getenv("UNPLUGGED_BANNER_FLASHES"); return t != nullptr && *t == '1'; }();
    return as_they_were;
}

bool loading_frame_end() {
    Banner &b = banner();
    const bool frame = b.red_now;
    static const bool trace = [] { const char *t = std::getenv("UNPLUGGED_TRACE_BANNER"); return t != nullptr && *t == '1'; }();
    static std::uint64_t number = 0u;
    ++number;
    if (trace && (b.edge_now || frame))
        std::cout << "[banner] frame " << number << (frame ? " banner" : " edge only") << "\n";
    if (b.saving && !b.loading) {
        ++b.saving_frames;
        b.since_saving = 0;
    } else if (++b.since_saving > 12) {
        b.saving_frames = 0;
    }
    b.show = b.saving_frames > kSavingFrames;
    b.saving = b.loading = false;
    b.red_last = b.red_now;
    b.other_edge = b.edge_now && !b.red_now;
    b.on = b.red_now = b.edge_now = false;
    return frame && hide_banner() && !flashes_as_they_were() && !b.show;
}

bool take_loading_banner() {
    const bool seen = banner().seen;
    banner().seen = false;
    return seen;
}

namespace {
std::atomic<bool> g_menu_shown{true};
bool g_bar_drawn = false;        // this frame drew the button bar
unsigned g_lanes_drawn = 0u;     // which of the four lanes' buttons it drew
unsigned g_lane_frames = 0u;     // frames in a row with lanes and no bar
unsigned g_since_bar = 0u;       // frames since the bar was last drawn
bool g_title_drawn = false;      // this frame drew the title screen, which has no bar
bool g_title_seen = false;       // the start of the game is over
bool g_bar_seen = false;         // it was drawn since then

bool near_to(float a, float b) { return std::fabs(a - b) < 0.004f; }
} // namespace

namespace {
std::atomic<unsigned> g_since_lanes{1000u};
std::mutex g_bar_lock;
std::vector<BarButton> g_bar_building, g_bar_last;  // the first only on the thread that draws

// Which button a piece of the 128x64 button sheet is, 0 for none, by its middle.
std::uint32_t sheet_button(float u, float v) {
    if (v < 0.30f) return u < 0.34f ? 0x0008u : u < 0.455f ? 0x0010u : u < 0.572f ? 0x0040u : u < 0.711f ? 0x4000u : u < 0.852f ? 0x2000u : 0x8000u;
    if (v < 0.59f) return u < 0.147f ? 0x1000u : u < 0.297f ? 0x0080u : u < 0.446f ? 0x0020u : u < 0.71f ? 0x0200u : 0x0100u;
    return 0u;
}
} // namespace

bool lanes_shown() { return g_since_lanes.load(std::memory_order_relaxed) < 30u; }

std::vector<BarButton> bar_buttons() {
    std::lock_guard guard(g_bar_lock);
    return g_bar_last;
}

bool menu_shown() { return g_menu_shown.load(std::memory_order_relaxed); }

float shift_draw(const portablekit::ScreenDraw &draw) {
    if (draw.texture_width == 128u && draw.texture_height == 64u && draw.y0 >= 222.0f && draw.u1 - draw.u0 < 0.4f) {
        const std::uint32_t button = sheet_button((draw.u0 + draw.u1) * 0.5f, (draw.v0 + draw.v1) * 0.5f);
        if (button != 0u && g_bar_building.size() < 16u)
            g_bar_building.push_back({(draw.x0 + draw.x1) * 0.5f, (draw.y0 + draw.y1) * 0.5f, button});
    }
    // The button sheet, 128x64: cross and circle are the fourth and the fifth
    // of its first row, 9 texels in 64 apart.
    if (draw.texture_width == 128u && draw.texture_height == 64u && near_to(draw.v0, 0.016f) && near_to(draw.v1, 0.297f)) {
        constexpr float kApart = 0.140625f;
        const bool cross = near_to(draw.u0, 0.570f) && near_to(draw.u1, 0.711f);
        const bool circle = near_to(draw.u0, 0.711f) && near_to(draw.u1, 0.852f);
        if (cross || circle) {
            // The bar, in one row (y 251) or two (234), has them at its ends.
            if (draw.y0 >= 225.0f && (draw.x0 < 40.0f || draw.x1 > 440.0f)) g_bar_drawn = true;
            if (g_bar_drawn || menu_shown()) return cross ? kApart : -kApart;
        }
    }
    // The coloured buttons of the lanes, red to blue, on one 64x64 texture.
    if (draw.texture_width == 64u && draw.texture_height == 64u && near_to(draw.v0, 0.109f) && near_to(draw.v1, 0.188f)) {
        constexpr float kLanes[4][2] = {{0.023f, 0.227f}, {0.266f, 0.469f}, {0.508f, 0.719f}, {0.766f, 0.984f}};
        for (unsigned i = 0u; i < 4u; ++i)
            if (near_to(draw.u0, kLanes[i][0]) && near_to(draw.u1, kLanes[i][1])) g_lanes_drawn |= 1u << i;
    }
    return 0.0f;
}

void menu_frame_end() {
    const bool lanes = g_lanes_drawn == 0xFu;
    g_since_lanes = lanes ? 0u : std::min(g_since_lanes.load() + 1u, 1000u);
    {
        std::lock_guard guard(g_bar_lock);
        g_bar_last.swap(g_bar_building);
    }
    g_bar_building.clear();
    g_lane_frames = lanes && !g_bar_drawn ? g_lane_frames + 1u : 0u;
    const bool before = menu_shown();
    g_since_bar = g_bar_drawn || g_title_drawn ? 0u : g_since_bar + 1u;
    g_title_seen = g_title_seen || g_title_drawn;
    g_bar_seen = g_bar_seen || (g_bar_drawn && g_title_seen);
    // Eight seconds without a bar end the menu too: were the lanes ever missed,
    // the notes would still get their own buttons.
    const bool now = g_bar_drawn || g_title_drawn || (before && g_lane_frames < 2u && !(g_bar_seen && g_since_bar > 480u));
    if (now != before) {
        g_menu_shown = now;
        std::cout << "[buttons] " << (now ? "a menu's: east accepts" : "the note lanes'") << std::endl;
    }
    g_bar_drawn = false;
    g_title_drawn = false;
    g_lanes_drawn = 0u;
}

bool hide_draw(const portablekit::ScreenDraw &draw) {
    if (hide_banner()) {
        Banner &b = banner();
        if (b.red_now && draw.color == 0xffd6d6d6u) b.loading = true;
        if (b.red_now && saving_text(draw)) {
            b.saving = true;
            if (!b.show && !flashes_as_they_were()) return true;
        }
        // The edge comes first, before anything tells whose it is: it is the
        // banner's when the last frame had one. A new edge is left out for its
        // first frame, or each banner would start with its edge flashing by;
        // the quit question's shows a frame late.
        if (banner_edge(draw)) {
            b.edge_now = true;
            if (b.show) return false;
            if (!b.red_last && (b.other_edge || flashes_as_they_were())) return false;
            if (!b.red_last) return true;
            if (!b.on || draw.y0 < b.top) b.top = draw.y0;
            b.on = true;
            return true;
        }
        if (banner_red(draw)) {
            if (!b.on || draw.y0 < b.top) b.top = draw.y0;
            b.on = b.seen = b.red_now = true;
            return !b.show;
        }
        if (b.on && !b.show && banner_piece(draw)) return true;
        if (b.on && !b.show && draw.y0 >= b.top - 2.0f &&
            ((draw.texture_width == 32u && draw.texture_height == 1u && draw.color == 0xff8000ffu) ||  // the mark
             draw.color == 0xffd6d6d6u))                                                          // its text
            return true;
    }
    // UNPLUGGED_TRACE_LOW_DRAWS=1: each kind of small draw in the bottom part of
    // the screen, once (texture size, colour, where).
    static const bool trace_low = [] { const char *t = std::getenv("UNPLUGGED_TRACE_LOW_DRAWS"); return t != nullptr && *t == '1'; }();
    // (UNPLUGGED_TRACE_LOW_FROM=<y>: from another height)
    static const float trace_from = [] { const char *t = std::getenv("UNPLUGGED_TRACE_LOW_FROM"); return t != nullptr ? std::strtof(t, nullptr) : 150.0f; }();
    // (UNPLUGGED_TRACE_LOW_FONTS=1: the font sheets' glyphs only)
    static const bool fonts_only = [] { const char *t = std::getenv("UNPLUGGED_TRACE_LOW_FONTS"); return t != nullptr && *t == '1'; }();
    const bool font_sheet = (draw.texture_width == 512u && draw.texture_height == 256u) ||
                            (draw.texture_width == 256u && draw.texture_height == 128u);
    if (trace_low && draw.y1 > trace_from && (!fonts_only || font_sheet)) {
        static std::set<std::tuple<std::uint32_t, std::uint32_t, int, int>> seen;
        static std::mutex lock;
        std::lock_guard guard(lock);
        if (seen.emplace(draw.texture_width * 65536u + draw.texture_height, draw.color, static_cast<int>(draw.y0), static_cast<int>(draw.x1 - draw.x0)).second && seen.size() < 200000u)
            std::cout << "[low] tex " << draw.texture_width << "x" << draw.texture_height << " @0x" << std::hex << draw.texture_address
                      << " c=0x" << draw.color << std::dec << " v=" << draw.vertices << " x=" << draw.x0 << ".." << draw.x1
                      << " y=" << draw.y0 << ".." << draw.y1 << "\n";
    }
    if (const TextBox &box = text_box(); box.on) {
        const bool font = (draw.texture_width == 512u && draw.texture_height == 256u) ||
                          (draw.texture_width == 256u && draw.texture_height == 128u);
        if (font && draw.x0 >= box.x0 && draw.x1 <= box.x1 && draw.y0 >= box.y0 && draw.y1 <= box.y1) return true;
    }
    // UNPLUGGED_TRACE_MARKS=1: every font glyph in the TM's colours, where it lands.
    static const bool trace = [] { const char *t = std::getenv("UNPLUGGED_TRACE_MARKS"); return t != nullptr && *t == '1'; }();
    if (draw.texture_width != 256u || draw.texture_height != 128u) return false;
    const bool grey = draw.color == 0xff282828u, black = draw.color == 0xff000000u;
    if (!grey && !black) return false;
    if (trace)
        std::cout << "[marks] glyph " << std::hex << draw.color << std::dec << " x=" << draw.x0 << ".." << draw.x1
                  << " y=" << draw.y0 << ".." << draw.y1 << "\n";
    // Small glyphs only, in the TM's own spot: the title's (grey) and the
    // main menu's (black, the logo a little tilted on the wings).
    if (draw.x1 - draw.x0 > 12.0f || draw.y1 - draw.y0 > 12.0f) return false;
    const auto inside = [&](float x0, float x1, float y0, float y1) {
        return draw.x0 >= x0 && draw.x1 <= x1 && draw.y0 >= y0 && draw.y1 <= y1;
    };
    if (grey) {
        const bool title = inside(344.0f, 364.0f, 156.0f, 172.0f);
        g_title_drawn = g_title_drawn || title;
        return title;
    }
    return inside(356.0f, 378.0f, 78.0f, 96.0f);
}

} // namespace unplugged
