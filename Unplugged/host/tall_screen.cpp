#include "tall_screen.hpp"

#include "hidden_marks.hpp"
#include "menu_pointer.hpp"

#include <algorithm>
#include <cmath>

namespace unplugged {
namespace {

using portablekit::PicturePiece;
using Symbol = PicturePiece::Symbol;

PicturePiece piece(const ScreenBox &from, float x, float y, float scale, bool touch) {
    return {from.x0, from.y0, from.x1, from.y1, x, y, x + (from.x1 - from.x0) * scale, y + (from.y1 - from.y0) * scale,
            touch, Symbol::None};
}

// A button of the port's own: a finger on it lands at (x, y) of the picture.
PicturePiece button(float x, float y, float left, float top, float right, float bottom, Symbol symbol) {
    return {x, y, x, y, left, top, right, bottom, true, symbol};
}

constexpr ScreenBox kWhole{0.0f, 0.0f, 480.0f, 272.0f};
float whole_top(float h) { return h * 0.045f; }

// The whole picture above, to see what comes on the other instruments. Below,
// the highway across the whole width, raised a little so that the tabs are
// where thumbs rest; changing instrument beside the logo under them; pause
// within reach.
void song(std::vector<PicturePiece> &out, float w, float h) {
    const float s = w / 200.0f, margin = h * 0.055f, gap = w * 0.02f;
    const float ceiling = whole_top(h) + 272.0f * w / 480.0f + gap;
    // On a shorter screen the highway's part starts lower in the picture.
    const float from = std::clamp(272.0f - (h - margin - ceiling) / s, 0.0f, 97.0f);
    out.push_back(piece(kWhole, 0.0f, whole_top(h), w / 480.0f, true));
    const float zero = h - margin - 272.0f * s;  // where the picture's own top would be
    out.push_back(piece({139.0f, from, 339.0f, 272.0f}, 0.0f, zero + from * s, s, true));
    const float row = zero + 240.0f * s;
    out.push_back(button(20.0f, 150.0f, 0.0f, row, 76.0f * s, h, Symbol::Left));
    out.push_back(button(460.0f, 150.0f, 124.0f * s, row, w, h, Symbol::Right));
    out.push_back(button(240.0f, 20.0f, gap, zero + 116.0f * s, gap + 26.0f * s, zero + 142.0f * s, Symbol::Pause));
}

// The whole picture above; below, large enough for fingers, the lines of the
// menu and the buttons its bar names (the usual back and confirm lowest).
void menu(std::vector<PicturePiece> &out, float w, float h) {
    const float gap = w * 0.02f, top = whole_top(h), whole = w / 480.0f;
    out.push_back(piece(kWhole, 0.0f, top, whole, true));
    float floor = h * 0.95f;
    const std::vector<std::vector<ScreenBox>> bar = bar_prompts();
    for (const std::vector<ScreenBox> &row : bar) {  // the bar's first row lowest
        float width = 0.0f, height = 0.0f;
        for (const ScreenBox &b : row) width += b.x1 - b.x0, height = std::max(height, b.y1 - b.y0);
        const float scale = std::min(5.0f * w / 1080.0f, (w - gap * static_cast<float>(row.size() + 1u)) / width);
        const float space = row.size() > 1u ? (w - 2.0f * gap - width * scale) / static_cast<float>(row.size() - 1u) : 0.0f;
        // (a lone prompt stays on its own side)
        float x = row.size() == 1u && row[0].x0 > 240.0f ? w - gap - width * scale : gap;
        floor -= height * scale;
        for (const ScreenBox &b : row) {
            out.push_back(piece(b, x, floor, scale, true));
            x += (b.x1 - b.x0) * scale + space;
        }
        floor -= gap * 2.0f;
    }
    ScreenBox box{};
    if (!menu_box(box)) return;
    const float ceiling = top + 272.0f * whole + gap;
    const float room = floor - ceiling;
    if (room < 60.0f) return;
    const float scale = std::min({(w - 2.0f * gap) / (box.x1 - box.x0), room / (box.y1 - box.y0), 5.5f * w / 1080.0f});
    if (scale < whole * 1.15f) return;
    out.push_back(piece(box, (w - (box.x1 - box.x0) * scale) * 0.5f, ceiling + (room - (box.y1 - box.y0) * scale) * 0.6f, scale, true));
}

} // namespace

std::vector<PicturePiece> tall_picture(float width, float height) {
    std::vector<PicturePiece> out;
    if (!menu_shown() && lanes_shown()) song(out, width, height);
    else menu(out, width, height);
    return out;
}

} // namespace unplugged
