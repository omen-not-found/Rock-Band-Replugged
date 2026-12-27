#include "menu_pointer.hpp"

#include "ui/ui.hpp"
#include "hidden_marks.hpp"

#include <atomic>

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <deque>
#include <mutex>
#include <vector>

namespace unplugged {
namespace {

// Hides the game's picture for a few frames; a build with no renderer (the
// Switch's headless bring-up) has no picture to hide.
void cover_game(std::uint32_t frames) {
#if defined(PORTABLEKIT_HAS_RENDERER)
    portablekit::ui::cover_game(frames);
#else
    (void)frames;
#endif
}

using portablekit::PointerReading;
using portablekit::ScreenDraw;

// SceCtrlButtons.
constexpr std::uint32_t kUp = 0x0010u;
constexpr std::uint32_t kRight = 0x0020u;
constexpr std::uint32_t kDown = 0x0040u;
constexpr std::uint32_t kLeft = 0x0080u;
constexpr std::uint32_t kCross = 0x4000u;

// How long a press is held, and the least time between two, in game frames
// (the game runs at 60). The game reads a press on its first frame but shows
// it about 12 frames later, so presses go out without waiting to be seen.
constexpr std::uint64_t kHoldFrames = 2u;
constexpr std::uint64_t kStepFrames = 4u;
// In a list the pointer only clicks (kClickOnlyLines lines or more), the way
// to the clicked line is taken at a press every kQuickStepFrames.
constexpr std::size_t kClickOnlyLines = 7u;
constexpr std::uint64_t kQuickStepFrames = 3u;
// A dragged slider's knob: a press every kSliderFrames until it is within
// kSliderSlack of the pointer (half a step of the game's sliders).
constexpr std::uint64_t kSliderFrames = 6u;
constexpr float kSliderSlack = 7.0f;
// A press not seen after this long was not taken (the menu does not move
// that way, or it is not a menu).
constexpr std::uint64_t kStuckFrames = 40u;
// A menu not seen for this many frames is gone.
constexpr std::uint64_t kStaleFrames = 8u;

struct Rect {
    float x0, y0, x1, y1;
};

struct Line {
    Rect box;
    bool chosen;
    std::uint32_t texture;
    unsigned letters;
};

// A menu as one frame drew it: its lines in order (top to bottom, or left to
// right for a row) and which one is chosen.
// A slider (Audio Settings): two end caps and the knob between them.
struct Slider {
    Rect area;          // caps to caps, as tall as the knob
    float knob = 0.0f;  // the knob's middle
};

struct Menu {
    std::vector<Rect> items;  // where the pointer picks each line
    std::vector<Slider> sliders;  // top to bottom, one per line when there are any
    int chosen = -1;
    bool row = false;
    bool list = false;  // its chosen line has a bar behind it
    std::uint64_t frame = 0u;
    // The lines' own widths, which change when a list scrolls under a
    // highlight that stays put.
    long long words = 0;
};

// The bar some lists (the song list) draw behind the chosen line instead of
// colouring it: wide, a line tall, a see-through olive.
bool bar_piece(const ScreenDraw &d) {
    const std::uint32_t r = d.color & 0xFFu, g = (d.color >> 8u) & 0xFFu, b = (d.color >> 16u) & 0xFFu;
    const float h = d.y1 - d.y0;
    return h >= 8.0f && h <= 32.0f && (d.color >> 24u) > 0x30u && r > 0x50u && g > 0x50u &&
           b * 2u < r && b * 2u < g;
}

bool bar(const ScreenDraw &d) { return d.x1 - d.x0 > 100.0f && bar_piece(d); }

// The bar can come as two ends with a middle of more pieces than are looked at
// here: the two ends become the bar.
void join_bar(std::vector<ScreenDraw> &draws) {
    const ScreenDraw *left = nullptr, *right = nullptr;
    for (const ScreenDraw &d : draws) {
        if (bar(d)) return;
        if (!bar_piece(d) || (d.color >> 24u) >= 0xC0u) continue;  // (yellow text is opaque)
        if (left == nullptr) left = &d;
        else if (d.color == left->color && d.texture_address == left->texture_address && std::fabs(d.y0 - left->y0) < 1.0f &&
                 std::fabs(d.y1 - left->y1) < 1.0f)
            right = &d;
    }
    if (left == nullptr || right == nullptr) return;
    ScreenDraw whole = *left;
    whole.x0 = std::min(left->x0, right->x0);
    whole.x1 = std::max(left->x1, right->x1);
    if (bar(whole)) draws.push_back(whole);
}

bool yellow(std::uint32_t abgr) {
    const std::uint32_t r = abgr & 0xFFu, g = (abgr >> 8u) & 0xFFu, b = (abgr >> 16u) & 0xFFu;
    return (abgr >> 24u) > 0x80u && r > 0xC0u && g > 0xB0u && b < 0x60u;
}

struct State {
    // The draws of the frame being drawn. Draws and the flip may come from
    // different threads (the GE thread draws, the game's thread flips).
    std::mutex building_lock;
    std::vector<ScreenDraw> building;
    std::vector<ScreenDraw> finished;  // the flip's own
    // The menu the last frame drew, for the input thread.
    std::mutex lock;
    std::uint64_t frames_drawn = 0u;
    Menu latest;
    std::deque<ScreenBox> boxes;  // the menu's lines in the last frames
    std::vector<std::vector<ScreenBox>> prompts;

    // The input thread's. A move onto another line becomes a count of
    // steps taken then ("three down"), not a line to chase: a list that
    // scrolls with its highlight puts another line under a still pointer.
    int steps = 0;                // up/down (or left/right) presses still to send
    int hovered_by_move = -1;     // the line the pointer last moved onto
    bool scrolled = false;        // the list moved under the pointer since then
    bool corrected = false;       // the one catch-up after a dropped press
    // Presses sent but not yet seen on screen: +1 down/right, -1 up/left,
    // with the frame each went out. One change of the menu's look is one
    // press seen.
    std::vector<std::pair<int, std::uint64_t>> in_flight;
    long long seen_look = 0;
    std::size_t seen_shape = 0u;
    bool confirm_when_there = false;
    bool hiding_click = false;
    std::uint32_t pressing = 0u;
    std::uint64_t press_until = 0u;
    std::uint64_t last_press = 0u;
    int latest_chosen = -1;
    // A slider held with the mouse (its index), and where its knob was at
    // the last press (a knob that does not move is at its end).
    int dragging = -1;
    float knob_at_press = -1.0f;
    std::uint32_t drag_pressing = 0u;

    // The start of the game (see Startup below).
    int startup = 0;
    std::uint64_t question_gone = 0u;  // the frame the autosave question was last up
    int logged_startup = -1;
    std::uint64_t logo_frames = 0u;    // frames of the logos stage without the loading banner           // the startup stage last written to the log

    // The autosave question at start-up (see answer_autosave()).
    bool autosave_answered = false;   // or the first menu was another one
    std::uint64_t autosave_frame = 0u; // the frame it was last seen
    // The loading banner (see on_frame_drawn()).
    std::uint64_t banner_frame = 0u;  // the frame it was last drawn
    std::uint32_t banner_run = 0u;    // how many it has been drawn on
};

// The first menu after launch is the autosave question ("This game saves
// automatically... Do you wish to save your progress?", YES and NO in a
// column): a PSP warning about removing the Memory Stick, with nothing to
// decide on a computer. The port answers YES for the player and draws black
// over it, so it never shows. <prefix>_ASK_AUTOSAVE=1 shows it again.
bool answer_autosave() {
    static const bool ask = portablekit::env_set("ASK_AUTOSAVE");
    return !ask;
}

// The start of the game, as the player sees it with the port:
//   Boot: the game's loading banner, then the autosave question. All black
//     (the question is answered for the player, see answer_autosave()).
//   Logos: the company logos, run ahead of real time (the framework's
//     GameProfile::fast_forward); a button held shows them at their pace.
//   Banner: the loading banner before the title. Black.
//   Done: the title, and the game as it is from then on.
// <prefix>_STARTUP_AS_IS=1 shows all of it at the PSP's pace.
enum Startup { kBoot, kLogos, kBanner, kDone };
std::atomic<int> g_startup{kBoot};

bool startup_as_is() {
    static const bool as_is = portablekit::env_set("STARTUP_AS_IS");
    return as_is;
}

// The game's "LOADING / Please wait" banner: big light grey letters low in the
// middle of the screen.
bool loading_banner(const std::vector<ScreenDraw> &draws) {
    int letters = 0;
    for (const ScreenDraw &d : draws)
        if (d.color == 0xffd6d6d6u && d.y1 - d.y0 >= 18.0f && d.x0 >= 160.0f && d.x1 <= 320.0f && d.y0 >= 150.0f) ++letters;
    return letters >= 6;
}

// A column of two lines across the middle of the screen: YES and NO.
bool autosave_question(const Menu &menu) {
    if (menu.row || menu.items.size() != 2u) return false;
    for (const Rect &r : menu.items)
        if (r.x0 > 240.0f || r.x1 < 240.0f || r.y0 < 150.0f) return false;
    return true;
}

State &state() {
    static State s;
    return s;
}

bool traced() {
    static const bool on = portablekit::env_set("TRACE_MENU_POINTER");
    return on;
}

void on_draw(const ScreenDraw &draw) {
    // Letters: small, on screen, drawn opaque enough to read.
    const float w = draw.x1 - draw.x0, h = draw.y1 - draw.y0;
    if (draw.vertices != 6u && draw.vertices != 4u && draw.vertices != 2u) return;
    if (w <= 0.5f || h < 6.0f || h > 48.0f || (w > 48.0f && !bar(draw))) return;
    if (draw.x1 < 0.0f || draw.y1 < 0.0f || draw.x0 > 480.0f || draw.y0 > 272.0f) return;
    if ((draw.color >> 24u) < 0x40u) return;
    State &s = state();
    std::lock_guard guard(s.building_lock);
    if (s.building.size() < 4096u) s.building.push_back(draw);
}

// Letters and the button sheet.
bool written(const ScreenDraw &d) {
    return ((d.texture_width == 512u && d.texture_height == 256u) || (d.texture_width == 256u && d.texture_height == 128u) ||
            (d.texture_width == 128u && d.texture_height == 64u)) && d.x1 - d.x0 <= 48.0f;
}

ScreenBox lines_box(const Menu &menu, const std::vector<ScreenDraw> &draws) {
    ScreenBox box{1e9f, 1e9f, -1e9f, -1e9f};
    const auto add = [&](float x0, float y0, float x1, float y1) {
        box = {std::min(box.x0, x0), std::min(box.y0, y0), std::max(box.x1, x1), std::max(box.y1, y1)};
    };
    for (const Rect &r : menu.items) add(r.x0, r.y0, r.x1, r.y1);
    for (const Slider &s : menu.sliders) add(s.area.x0 - 4.0f, s.area.y0, s.area.x1 + 4.0f, s.area.y1);
    const ScreenBox lines = box;
    for (const ScreenDraw &d : draws) {  // values at the right of the lines, and their bar
        const float y = (d.y0 + d.y1) * 0.5f;
        if (menu.list && bar(d) && y > lines.y0 && y < lines.y1) add(d.x0, d.y0, d.x1, d.y1);
        if ((written(d) || bar(d)) && y > lines.y0 && y < lines.y1 && d.x0 > lines.x0 - 4.0f && d.x1 < 476.0f)
            box.x1 = std::max(box.x1, d.x1 + 4.0f);
    }
    return {std::max(box.x0, 0.0f), std::max(box.y0, 0.0f), std::min(box.x1, 480.0f), std::min(box.y1, 272.0f)};
}

std::vector<std::vector<ScreenBox>> find_prompts(const std::vector<ScreenDraw> &draws) {
    std::vector<const ScreenDraw *> marks;
    bool button = false;
    for (const ScreenDraw &d : draws) {
        if (!written(d) || d.y0 < 222.0f || d.y1 - d.y0 > 24.0f) continue;
        marks.push_back(&d);
        button = button || d.texture_width == 128u;
    }
    if (!button) return {};
    const auto middle = [](const ScreenDraw *d) { return (d->y0 + d->y1) * 0.5f; };
    std::sort(marks.begin(), marks.end(), [&](const ScreenDraw *a, const ScreenDraw *b) { return middle(a) < middle(b); });
    std::vector<std::vector<const ScreenDraw *>> rows;
    for (const ScreenDraw *d : marks) {
        if (rows.empty() || middle(d) - middle(rows.back().front()) > 9.0f) rows.emplace_back();
        rows.back().push_back(d);
    }
    std::vector<std::vector<ScreenBox>> out;
    for (auto &row : rows) {
        std::sort(row.begin(), row.end(), [](const ScreenDraw *a, const ScreenDraw *b) { return a->x0 < b->x0; });
        float y = 0.0f;
        int buttons = 0;
        for (const ScreenDraw *d : row)
            if (d->texture_width == 128u) y += middle(d), ++buttons;
        if (buttons == 0) continue;
        y /= static_cast<float>(buttons);
        std::vector<ScreenBox> prompts;
        for (const ScreenDraw *d : row) {
            if (!prompts.empty() && d->x0 - prompts.back().x1 < 10.0f) prompts.back().x1 = std::max(prompts.back().x1, d->x1);
            else prompts.push_back({d->x0, y - 8.5f, d->x1, std::min(y + 8.5f, 272.0f)});
        }
        for (ScreenBox &b : prompts) b.x0 = std::max(b.x0 - 2.0f, 0.0f), b.x1 = std::min(b.x1 + 2.0f, 480.0f);
        out.push_back(std::move(prompts));
    }
    return out;
}

Menu find_menu(const std::vector<ScreenDraw> &draws) {
    Menu menu;
    // The font: the texture the yellow letters come from, and their height;
    // or, under a highlight bar, the letters inside it.
    std::uint32_t font = 0u;
    float height = 0.0f;
    const ScreenDraw *highlight = nullptr;
    // The yellow letters: the tallest size at least three yellow draws share,
    // so neither a chosen line's yellow tick box nor its smaller yellow
    // subtitle (Modify Game) is taken for its text; else the commonest.
    {
        std::vector<std::pair<std::pair<std::uint32_t, int>, int>> sizes;
        for (const ScreenDraw &d : draws) {
            if (bar(d) || !yellow(d.color)) continue;
            const std::pair<std::uint32_t, int> key{d.texture_address, static_cast<int>(std::lround((d.y1 - d.y0) * 2.0f))};
            auto it = std::find_if(sizes.begin(), sizes.end(), [&](const auto &s) { return s.first == key; });
            if (it == sizes.end()) sizes.push_back({key, 1});
            else ++it->second;
        }
        int most = 0, tallest = -1;
        for (const auto &[key, count] : sizes) {
            if (count >= 3 && key.second > tallest) {
                tallest = key.second;
                font = key.first;
                height = static_cast<float>(key.second) * 0.5f;
            }
            if (tallest < 0 && count > most) {
                most = count;
                font = key.first;
                height = static_cast<float>(key.second) * 0.5f;
            }
        }
    }
    if (font == 0u) {
        for (const ScreenDraw &d : draws)
            if (bar(d)) highlight = &d;
        if (highlight == nullptr) return menu;
        const float mid_y = (highlight->y0 + highlight->y1) * 0.5f;
        for (const ScreenDraw &d : draws) {
            if (bar(d) || d.x1 - d.x0 > 48.0f) continue;
            const float cy = (d.y0 + d.y1) * 0.5f;
            if (std::fabs(cy - mid_y) < (highlight->y1 - highlight->y0) * 0.4f && d.x0 >= highlight->x0 - 4.0f &&
                d.x1 <= highlight->x1 + 4.0f && d.y1 - d.y0 <= highlight->y1 - highlight->y0 + 4.0f) {
                font = d.texture_address;
                height = d.y1 - d.y0;
                break;
            }
        }
        if (font == 0u) return menu;
    }
    menu.list = highlight != nullptr;
    // Under a bar the letters are mixed case: measure lines by the bar.
    if (highlight != nullptr) height = highlight->y1 - highlight->y0;
    const auto size_matches = [&](const ScreenDraw &d) {
        const float h = d.y1 - d.y0;
        if (highlight != nullptr) {
            // List text is light grey or white, or the yellow of a chosen line.
            const std::uint32_t r = d.color & 0xFFu, g = (d.color >> 8u) & 0xFFu, bl = (d.color >> 16u) & 0xFFu;
            const bool light = r >= 0xA0u && g >= 0xA0u && bl >= 0xA0u && (d.color >> 24u) >= 0xC0u;
            // and comes from a font atlas: the ornaments are 64x64 tiles.
            return (light || yellow(d.color)) && d.texture_width >= 256u && h >= height * 0.3f && h <= height + 6.0f && d.x1 - d.x0 <= height * 1.5f;
        }
        return std::fabs(h - height) < 3.0f;
    };
    const auto chosen_letter = [&](const ScreenDraw &d) {
        if (highlight == nullptr) return yellow(d.color);
        const float cy = (d.y0 + d.y1) * 0.5f;
        return cy > highlight->y0 && cy < highlight->y1 && d.x0 >= highlight->x0 - 4.0f && d.x1 <= highlight->x1 + 4.0f;
    };

    // Its letters of that size, into lines: left to right, a gap of less
    // than a letter's height between neighbours.
    std::vector<const ScreenDraw *> letters;
    for (const ScreenDraw &d : draws)
        // (a list is as wide as its bar: not the panel beside it, nor the
        // buttons named below)
        if (!bar(d) && (highlight != nullptr || d.texture_address == font) && size_matches(d) &&
            (highlight == nullptr || (d.x0 >= highlight->x0 - 4.0f && d.x1 <= highlight->x1 + 4.0f && d.y0 < 220.0f)))
            letters.push_back(&d);
    // Lines by the letters' middles: mixed-case text has letters of several
    // heights on one line.
    const auto middle = [](const ScreenDraw *d) { return (d->y0 + d->y1) * 0.5f; };
    const float same_line = highlight != nullptr ? height * 0.3f : 3.0f;
    std::sort(letters.begin(), letters.end(), [&](const ScreenDraw *a, const ScreenDraw *b) {
        if (std::fabs(middle(a) - middle(b)) >= same_line) return middle(a) < middle(b);
        return a->x0 < b->x0;
    });
    std::vector<Line> lines;
    for (const ScreenDraw *d : letters) {
        Line *joined = nullptr;
        for (Line &line : lines) {
            if (line.texture == d->texture_address && std::fabs((line.box.y0 + line.box.y1) * 0.5f - middle(d)) < same_line && d->x0 <= line.box.x1 + height * 0.9f && d->x1 >= line.box.x0 - height * 0.9f) {
                joined = &line;
                break;
            }
        }
        if (joined == nullptr) {
            lines.push_back({{d->x0, d->y0, d->x1, d->y1}, chosen_letter(*d), d->texture_address, 1u});
            continue;
        }
        joined->box.x0 = std::min(joined->box.x0, d->x0);
        joined->box.x1 = std::max(joined->box.x1, d->x1);
        joined->box.y0 = std::min(joined->box.y0, d->y0);
        joined->box.y1 = std::max(joined->box.y1, d->y1);
        joined->chosen = joined->chosen || chosen_letter(*d);
        ++joined->letters;
    }
    // Under a bar, words only: the screen's ornaments are light quads too.
    if (highlight != nullptr)
        std::erase_if(lines, [](const Line &line) { return line.letters < 3u; });
    const Line *chosen = nullptr;
    for (const Line &line : lines) {
        if (!line.chosen) continue;
        if (chosen != nullptr && highlight == nullptr) return menu;  // two yellow lines: not a list we know
        // Under a bar, its first piece of text (a list line can have a
        // second one at the right, like "(5 SONGS)").
        if (chosen == nullptr || line.box.x0 < chosen->box.x0) chosen = &line;
    }
    if (chosen == nullptr) return menu;

    // The menu: lines aligned with the chosen one (left edges, centres or
    // right edges) in a column, or level with it in a row.
    const Rect c = chosen->box;
    const auto pick = [&](auto same) {
        std::vector<const Line *> out;
        for (const Line &line : lines)
            if (same(line.box)) out.push_back(&line);
        return out;
    };
    const float tolerance = height * 0.8f;
    std::vector<const Line *> column = pick([&](const Rect &r) { return std::fabs(r.x0 - c.x0) < tolerance; });
    for (auto candidate : {pick([&](const Rect &r) { return std::fabs((r.x0 + r.x1) - (c.x0 + c.x1)) * 0.5f < tolerance; }),
                           pick([&](const Rect &r) { return std::fabs(r.x1 - c.x1) < tolerance; })})
        if (candidate.size() > column.size()) column = candidate;
    std::vector<const Line *> row = pick([&](const Rect &r) { return std::fabs(r.y1 - c.y1) < 3.0f; });
    // A lone line of the same size just below a column, out of its alignment
    // (the CONTINUE under Modify Game's choices), is its last item.
    const auto lone_below = [&](const std::vector<const Line *> &col) -> const Line * {
        const Line *last = nullptr;
        for (const Line *line : col)
            if (last == nullptr || line->box.y1 > last->box.y1) last = line;
        const Line *best = nullptr;
        for (const Line &line : lines) {
            if (std::find(col.begin(), col.end(), &line) != col.end() || line.box.y0 < last->box.y1 - 1.0f ||
                line.box.y0 - last->box.y1 > height * 4.0f ||
                std::fabs((line.box.y1 - line.box.y0) - (last->box.y1 - last->box.y0)) > 4.0f)
                continue;
            if (best == nullptr || line.box.y0 < best->box.y0) best = &line;
        }
        return best;
    };
    // The chosen line is that lone line: the column above it.
    if (column.size() < 2u && row.size() < 2u) {
        for (const Line &line : lines) {
            if (&line == chosen || line.box.y1 > c.y0) continue;
            std::vector<const Line *> above = pick([&](const Rect &r) { return std::fabs(r.x0 - line.box.x0) < tolerance; });
            if (above.size() >= 2u && lone_below(above) == chosen) {
                above.push_back(chosen);
                column = above;
                break;
            }
        }
    }
    menu.row = column.size() < 2u && row.size() >= 2u;
    std::vector<const Line *> items = menu.row ? row : column;
    if (items.size() < 2u) return menu;
    if (!menu.row && std::find(items.begin(), items.end(), chosen) != items.end() && items.size() == column.size()) {
        if (const Line *extra = lone_below(items); extra != nullptr) items.push_back(extra);
    }
    std::sort(items.begin(), items.end(), [&](const Line *a, const Line *b) {
        return menu.row ? a->box.x0 < b->box.x0 : a->box.y0 < b->box.y0;
    });
    // A column keeps to lines one step apart: a far line of the same
    // alignment (a title, a prompt) is not one of its items.
    if (!menu.row) {
        std::size_t at = 0u;
        while (items[at] != chosen) ++at;
        // (a list's own headings, in another size, may sit between lines)
        const float step = height * 3.2f;
        std::size_t first = at, last = at;
        while (first > 0u && items[first]->box.y0 - items[first - 1u]->box.y1 < step) --first;
        while (last + 1u < items.size() && items[last + 1u]->box.y0 - items[last]->box.y1 < step) ++last;
        items = std::vector<const Line *>(items.begin() + static_cast<std::ptrdiff_t>(first),
                                          items.begin() + static_cast<std::ptrdiff_t>(last) + 1);
        if (items.size() < 2u) return menu;
    }
    // Where the pointer picks each: as wide as the widest line, halfway to
    // its neighbours (a row: as tall as its tallest line).
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (const Line *line : items) {
        x0 = std::min(x0, line->box.x0), x1 = std::max(x1, line->box.x1);
        y0 = std::min(y0, line->box.y0), y1 = std::max(y1, line->box.y1);
    }
    const float pad = height * 0.5f;
    for (std::size_t i = 0; i < items.size(); ++i) {
        Rect r = items[i]->box;
        if (menu.row) {
            r.y0 = y0 - pad, r.y1 = y1 + pad;
            r.x0 = i == 0u ? r.x0 - pad : (items[i - 1u]->box.x1 + r.x0) * 0.5f;
            r.x1 = i + 1u == items.size() ? r.x1 + pad : (r.x1 + items[i + 1u]->box.x0) * 0.5f;
        } else {
            r.x0 = x0 - pad, r.x1 = x1 + pad * 4.0f;
            r.y0 = i == 0u ? r.y0 - pad : (items[i - 1u]->box.y1 + r.y0) * 0.5f;
            r.y1 = i + 1u == items.size() ? r.y1 + pad : (r.y1 + items[i + 1u]->box.y0) * 0.5f;
        }
        if (items[i] == chosen) menu.chosen = static_cast<int>(i);
        menu.items.push_back(r);
        menu.words = menu.words * 31 + static_cast<long long>((items[i]->box.x1 - items[i]->box.x0) * 2.0f);
    }
    return menu;
}

// The mouse drags the sliders (<prefix>_NO_SLIDER_DRAG=1: it does not).
bool slider_drag() {
    static const bool off = portablekit::env_set("NO_SLIDER_DRAG");
    return !off;
}

// Sliders: a pair of small square caps of one texture on one level, far
// apart, with a bigger square knob between them.
std::vector<Slider> find_sliders(const std::vector<ScreenDraw> &draws) {
    std::vector<Slider> out;
    const auto square = [](const ScreenDraw &d, float lo, float hi) {
        const float w = d.x1 - d.x0, h = d.y1 - d.y0;
        return d.vertices == 4u && w >= lo && w <= hi && h >= lo && h <= hi;
    };
    for (const ScreenDraw &left : draws) {
        if (!square(left, 12.0f, 20.0f)) continue;
        for (const ScreenDraw &right : draws) {
            if (&right == &left || right.texture_address != left.texture_address || !square(right, 12.0f, 20.0f) ||
                std::fabs((right.y0 + right.y1) - (left.y0 + left.y1)) > 3.0f || right.x0 - left.x1 < 80.0f || right.x0 - left.x1 > 260.0f)
                continue;
            const float mid_y = (left.y0 + left.y1 + right.y0 + right.y1) * 0.25f;
            for (const ScreenDraw &knob : draws) {
                if (!square(knob, 20.0f, 32.0f) || knob.texture_address == left.texture_address) continue;
                const float kx = (knob.x0 + knob.x1) * 0.5f, ky = (knob.y0 + knob.y1) * 0.5f;
                if (std::fabs(ky - mid_y) > 4.0f || kx < left.x0 || kx > right.x1) continue;
                const bool known = std::any_of(out.begin(), out.end(), [&](const Slider &s) { return std::fabs(s.area.y0 - knob.y0) < 2.0f; });
                if (!known) out.push_back({{left.x0, knob.y0, right.x1, knob.y1}, kx});
                break;
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const Slider &a, const Slider &b) { return a.area.y0 < b.area.y0; });
    return out;
}

void on_frame_drawn() {
    State &s = state();
    {
        std::lock_guard guard(s.building_lock);
        s.finished.swap(s.building);
        s.building.clear();
    }
    menu_frame_end();
    join_bar(s.finished);
    Menu menu = find_menu(s.finished);
    const bool banner_drawn = take_loading_banner() || loading_banner(s.finished);
    // While the banner is up the picture stays black. As it starts it shows
    // for a frame, is gone for a few, and comes back; in between, the last
    // menu's button bar, which it would cover, blinks. So its first frames
    // keep the cover on longer; the later ones let go of it at once, for the
    // next screen. <prefix>_BANNER_FLASHES=1 leaves all that in.
    if (loading_frame_end()) {
        if (s.frames_drawn - s.banner_frame > 12u) s.banner_run = 0u;
        s.banner_frame = s.frames_drawn;
        cover_game(++s.banner_run <= 4u ? 8u : 1u);
    }
    static const char *dump_at = portablekit::env("TRACE_MENU_POINTER_DRAWS");
    if (dump_at != nullptr && s.frames_drawn + 1u >= std::strtoull(dump_at, nullptr, 10) && s.frames_drawn <= std::strtoull(dump_at, nullptr, 10)) {
        for (const ScreenDraw &d : s.finished)
            std::cout << "[menu-pointer] draw tex=0x" << std::hex << d.texture_address << " c=0x" << d.color << std::dec
                      << " v=" << d.vertices << " " << d.x0 << ".." << d.x1 << "," << d.y0 << ".." << d.y1
                      << (bar(d) ? " BAR" : "") << "\n";
        std::cout << std::flush;
    }
    std::lock_guard guard(s.lock);
    ++s.frames_drawn;
    if (const int now = g_startup.load(); now != s.logged_startup) {
        static const char *names[] = {"boot", "logos", "banner", "done"};
        std::cout << "[startup] " << names[now] << " at frame " << s.frames_drawn << std::endl;
        s.logged_startup = now;
    }
    if (!startup_as_is() && g_startup.load() != kDone) {
        const bool question = !menu.items.empty() && autosave_question(menu);
        const bool other_menu = !menu.items.empty() && !question;
        if (question) s.question_gone = s.frames_drawn;
        switch (g_startup.load()) {
        case kBoot:
            // Over once the question was answered a moment ago; or never asked.
            if (other_menu || (s.question_gone != 0u && s.frames_drawn - s.question_gone > 20u) || s.frames_drawn > 600u)
                g_startup = kLogos;
            else
                cover_game(3u);
            break;
        case kLogos:
            // The boot's loading banner can still be up as this starts: the
            // banner only ends the logos once frames without it were drawn.
            if (!banner_drawn) ++s.logo_frames;
            if (other_menu || s.frames_drawn > 4000u) g_startup = kDone;
            else if (banner_drawn && s.logo_frames < 30u) cover_game(3u);
            else if (banner_drawn) {
                g_startup = kBanner;
                cover_game(3u);
            }
            break;
        case kBanner:
            if (banner_drawn) cover_game(3u);
            else g_startup = kDone;
            break;
        default: break;
        }
    }
    if (answer_autosave() && !s.autosave_answered) {
        if (!menu.items.empty() && autosave_question(menu)) s.autosave_frame = s.frames_drawn;
        else if (!menu.items.empty()) s.autosave_answered = true;  // another menu: it was asked, or never will be
        // Black while it is up, and a moment after (it fades out).
        if (s.autosave_frame != 0u && s.frames_drawn - s.autosave_frame < 30u) cover_game(2u);
    }
    s.prompts = find_prompts(s.finished);
    if (menu.items.empty()) {  // the last menu stays until it goes stale
        if (s.frames_drawn - s.latest.frame > kStaleFrames) s.boxes.clear();
        return;
    }
    menu.frame = s.frames_drawn;
    if (slider_drag() && !menu.row) {
        menu.sliders = find_sliders(s.finished);
        if (menu.sliders.size() != menu.items.size()) menu.sliders.clear();
    }
    if (traced() && (menu.items.size() != s.latest.items.size() || menu.chosen != s.latest.chosen)) {
        std::cout << "[menu-pointer] f" << s.frames_drawn << " " << (menu.row ? "row" : "column") << " of " << menu.items.size()
                  << ", chosen " << menu.chosen << ":";
        for (const Rect &r : menu.items) std::cout << " " << r.x0 << "," << r.y0 << ".." << r.x1 << "," << r.y1;
        std::cout << std::endl;
    }
    // (another menu starts over: its lines elsewhere)
    const ScreenBox box = lines_box(menu, s.finished);
    if (!s.boxes.empty() && std::fabs(box.x0 - s.boxes.back().x0) > 40.0f) s.boxes.clear();
    s.boxes.push_back(box);
    if (s.boxes.size() > 40u) s.boxes.pop_front();
    s.latest = std::move(menu);
}

int item_at(const Menu &menu, float x, float y) {
    for (std::size_t i = 0; i < menu.items.size(); ++i) {
        const Rect &r = menu.items[i];
        if (x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1) return static_cast<int>(i);
    }
    return -1;
}

// What changes when a step lands: the chosen line, or the lines moving.
long long look(const Menu &menu) {
    const float top = menu.items.empty() ? 0.0f : menu.items.front().y0;
    return (static_cast<long long>(menu.chosen) * 100000 + static_cast<long long>(top * 10.0f)) * 1000003 + menu.words;
}

std::uint32_t on_pointer(const PointerReading &in, std::uint32_t &hide) {
    State &s = state();
    Menu menu;
    std::uint64_t drawn = 0u;
    {
        std::lock_guard guard(s.lock);
        menu = s.latest;
        drawn = s.frames_drawn;
    }
    const bool live = !menu.items.empty() && menu.chosen >= 0 && drawn - menu.frame <= kStaleFrames;
    if (!live) {
        s.steps = 0;
        s.confirm_when_there = false;
        s.hovered_by_move = -1;
        s.in_flight.clear();
        s.seen_look = 0;
    }

    // Presses the screen has caught up with, and presses it never will.
    if (live) {
        const long long now = look(menu);
        // (a frame that drew another menu, as between two screens, is not a step)
        const std::size_t shape = menu.items.size() * 2u + (menu.row ? 1u : 0u);
        if (s.seen_look != 0 && now != s.seen_look && shape == s.seen_shape) {
            const bool same_line = menu.chosen == s.latest_chosen;
            if (!s.in_flight.empty()) s.in_flight.erase(s.in_flight.begin());
            if (same_line) s.scrolled = true;
        }
        s.seen_look = now;
        s.seen_shape = shape;
        s.latest_chosen = menu.chosen;
        while (!s.in_flight.empty() && in.frame - s.in_flight.front().second > kStuckFrames)
            s.in_flight.erase(s.in_flight.begin());
    }
    int pending = 0;
    for (const auto &p : s.in_flight) pending += p.first;
    // Where the highlight will be once the presses already sent are seen.
    const int heading = menu.chosen + pending;

    // The click the port is turning into a move stays away from the game
    // until the button is let go.
    if (s.hiding_click) {
        if (in.left_held) hide |= kCross;
        else s.hiding_click = false;
    }

    // A slider: pressed, its line is chosen; held, its knob follows the
    // pointer one press at a time.
    if (!live || !in.left_held) s.dragging = -1;
    if (live && in.left_pressed && in.over_picture) {
        for (std::size_t i = 0; i < menu.sliders.size(); ++i) {
            const Rect &r = menu.sliders[i].area;
            if (in.x < r.x0 - 6.0f || in.x > r.x1 + 6.0f || in.y < r.y0 - 4.0f || in.y > r.y1 + 4.0f) continue;
            s.dragging = static_cast<int>(i);
            s.knob_at_press = -1.0f;
            s.drag_pressing = 0u;
            s.steps = static_cast<int>(i) - heading;
            s.hovered_by_move = static_cast<int>(i);
            s.confirm_when_there = false;
            s.hiding_click = true;
            hide |= kCross;
        }
    }
    if (s.dragging >= 0 && static_cast<std::size_t>(s.dragging) < menu.sliders.size()) {
        if (in.left_held) hide |= kCross;
        std::uint32_t press = in.frame < s.press_until ? s.pressing : 0u;
        if (press == 0u && in.frame - s.last_press >= kStepFrames) {
            if (s.steps != 0) {
                const bool forward = s.steps > 0;
                s.steps += forward ? -1 : 1;
                s.pressing = forward ? kDown : kUp;
                s.press_until = in.frame + kHoldFrames;
                s.last_press = in.frame;
                s.in_flight.emplace_back(forward ? 1 : -1, in.frame);
                press = s.pressing;
            } else if (s.in_flight.empty() && menu.chosen == s.dragging) {
                const Slider &slider = menu.sliders[static_cast<std::size_t>(s.dragging)];
                const float target = std::clamp(in.x, slider.area.x0, slider.area.x1);
                const std::uint32_t want = target > slider.knob + kSliderSlack ? kRight : target < slider.knob - kSliderSlack ? kLeft : 0u;
                // The same way again with the knob where it was: it is at its end.
                const bool stuck = want == s.drag_pressing && std::fabs(slider.knob - s.knob_at_press) < 0.5f;
                if (want != 0u && !stuck && in.frame - s.last_press >= kSliderFrames) {
                    s.pressing = want;
                    s.drag_pressing = want;
                    s.knob_at_press = slider.knob;
                    s.press_until = in.frame + kHoldFrames;
                    s.last_press = in.frame;
                    press = want;
                }
            }
        }
        if (traced() && press != 0u && in.frame == s.last_press)
            std::cout << "[menu-pointer] slider " << s.dragging << " press 0x" << std::hex << press << std::dec << " knob="
                      << menu.sliders[static_cast<std::size_t>(s.dragging)].knob << " pointer=" << in.x << std::endl;
        return press;
    }

    const int hovered = live && in.over_picture ? item_at(menu, in.x, in.y) : -1;
    if (traced() && in.moved && in.over_picture)
        std::cout << "[menu-pointer] pointer " << in.x << "," << in.y << " live=" << live << " hovered=" << hovered
                  << " chosen=" << menu.chosen << " heading=" << heading << " age=" << (drawn - menu.frame) << std::endl;
    // A long list (the song list) does not follow the pointer: the lines scroll
    // under it, and moving across the list would play every song's preview.
    // A click there goes to its line, quicker, then picks it.
    const bool click_only = live && !menu.row && (menu.list || menu.items.size() >= kClickOnlyLines);
    if (hovered >= 0 && in.moved && hovered != s.hovered_by_move && !click_only) {
        s.hovered_by_move = hovered;
        s.scrolled = false;
        s.corrected = false;
        s.steps = hovered - heading;
    }
    if (hovered >= 0 && in.left_pressed) {
        // A click on the line a move is still heading for keeps that move.
        if (hovered != s.hovered_by_move) {
            s.hovered_by_move = hovered;
            s.scrolled = false;
            s.steps = hovered - heading;
        }
        s.confirm_when_there = true;
        s.hiding_click = true;
        hide |= kCross;
    }
    // A menu that stays put and was not moved far enough (a press it did not
    // take): finish the way to the line under the pointer.
    if (live && s.steps == 0 && s.in_flight.empty() && !s.scrolled && !s.corrected && s.hovered_by_move >= 0 &&
        s.hovered_by_move == hovered && hovered != menu.chosen && in.frame - s.last_press > kStuckFrames / 2u) {
        s.corrected = true;
        s.steps = hovered - menu.chosen;
    }

    // The autosave question: YES (the first line), then confirm.
    if (live && answer_autosave() && !s.autosave_answered && autosave_question(menu)) {
        std::uint32_t press = 0u;
        if (in.frame >= s.press_until && in.frame - s.last_press >= kStepFrames) {
            press = menu.chosen == 0 ? kCross : kUp;
            s.pressing = press;
            s.press_until = in.frame + kHoldFrames;
            s.last_press = in.frame;
            if (traced()) std::cout << "[menu-pointer] autosave: press 0x" << std::hex << press << std::dec << std::endl;
        } else if (in.frame < s.press_until) {
            press = s.pressing;
        }
        hide = ~0u;  // the player's own input waits
        return press;
    }
    std::uint32_t press = in.frame < s.press_until ? s.pressing : 0u;
    if (live && press == 0u && in.frame - s.last_press >= (click_only ? kQuickStepFrames : kStepFrames)) {
        if (s.steps != 0) {
            const bool forward = s.steps > 0;
            s.steps += forward ? -1 : 1;
            s.pressing = menu.row ? (forward ? kRight : kLeft) : (forward ? kDown : kUp);
            s.press_until = in.frame + kHoldFrames;
            s.last_press = in.frame;
            s.in_flight.emplace_back(forward ? 1 : -1, in.frame);
            press = s.pressing;
        } else if (s.confirm_when_there && s.in_flight.empty() && (s.scrolled || s.hovered_by_move < 0 || menu.chosen == s.hovered_by_move ||
                                                                   in.frame - s.last_press >= kStuckFrames)) {
            s.confirm_when_there = false;
            s.pressing = kCross;
            s.press_until = in.frame + kHoldFrames;
            s.last_press = in.frame;
            press = kCross;
        }
    }
    if (traced() && press != 0u && in.frame == s.last_press)
        std::cout << "[menu-pointer] f" << drawn << " in" << in.frame << " press 0x" << std::hex << press << std::dec
                  << " chosen=" << menu.chosen << " steps_left=" << s.steps << std::endl;
    return press;
}

} // namespace

bool menu_item_at(float x, float y) {
    State &s = state();
    std::lock_guard guard(s.lock);
    if (s.latest.items.empty() || s.frames_drawn - s.latest.frame > kStaleFrames) return false;
    for (const Slider &slider : s.latest.sliders)
        if (x >= slider.area.x0 - 6.0f && x <= slider.area.x1 + 6.0f && y >= slider.area.y0 - 4.0f && y <= slider.area.y1 + 4.0f)
            return true;
    return item_at(s.latest, x, y) >= 0;
}

bool menu_box(ScreenBox &box) {
    State &s = state();
    std::lock_guard guard(s.lock);
    if (s.boxes.empty() || s.frames_drawn - s.latest.frame > kStaleFrames) return false;
    box = s.boxes.front();
    for (const ScreenBox &b : s.boxes)
        box = {std::min(box.x0, b.x0), std::min(box.y0, b.y0), std::max(box.x1, b.x1), std::max(box.y1, b.y1)};
    return box.x1 - box.x0 > 8.0f && box.y1 - box.y0 > 8.0f;
}

std::vector<std::vector<ScreenBox>> bar_prompts() {
    State &s = state();
    std::lock_guard guard(s.lock);
    return s.prompts;
}

// About 12 s of logos in 3 s: still seen, no longer waited for.
double startup_fast_forward() { return !startup_as_is() && g_startup.load() == kLogos ? 4.0 : 0.0; }

bool startup_muted() {
    if (startup_as_is() || !answer_autosave()) return false;
    const int now = g_startup.load();
    return now == kBoot || now == kLogos;
}

const portablekit::PointerMenus &menu_pointer() {
    static const portablekit::PointerMenus menus{
        .max_vertices = 6u,
        .draw = &on_draw,
        .frame_drawn = &on_frame_drawn,
        .pointer = &on_pointer,
    };
    return menus;
}

} // namespace unplugged
