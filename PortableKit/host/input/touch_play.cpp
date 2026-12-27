#include "touch_play.hpp"

#include <cmath>

namespace portablekit::input::touch {

DirectTouch::Finger *DirectTouch::find(std::uint64_t id) {
    for (Finger &finger : fingers_)
        if (finger.used && finger.id == id) return &finger;
    return nullptr;
}

void DirectTouch::finger_down(std::uint64_t id, Point at) {
    if (find(id) != nullptr) finger_up(id);
    for (Finger &finger : fingers_) {
        if (finger.used) continue;
        finger = {id, true, rules_.playing && rules_.playing(), false, 0u, at};
        if (!finger.playing) return;
        presses_.clear();
        const std::uint32_t buttons = rules_.held ? rules_.held(at.x, at.y) : 0u;
        for (const Finger &other : fingers_)
            if (other.used && other.playing) again_ |= other.buttons & buttons;
        finger.buttons = buttons;
        latched_ |= buttons;
        return;
    }
}

void DirectTouch::finger_move(std::uint64_t id, Point at) {
    Finger *finger = find(id);
    if (finger == nullptr || finger->playing) return;
    const float dx = at.x - finger->start.x, dy = at.y - finger->start.y;
    if (!finger->dragged && std::hypot(dx, dy) < kDragStart) return;
    finger->dragged = true;
    // A drag up moves on down a list, as it would scroll it; sideways the
    // step goes the way of the finger, as a slider does.
    const bool sideways = std::fabs(dx) > std::fabs(dy);
    float &from = sideways ? finger->start.x : finger->start.y;
    const float distance = sideways ? dx : dy;
    const float way = distance < 0.0f ? -1.0f : 1.0f;
    for (int steps = static_cast<int>(std::fabs(distance) / kDragStep); steps > 0; --steps) {
        const std::uint32_t button = sideways ? (way > 0.0f ? 0x20u : 0x80u) : (way > 0.0f ? 0x10u : 0x40u);
        if (presses_.size() < kMostSteps) presses_.push_back(button);
        from += way * kDragStep;
        // The other way starts again from here, so a slanted drag stays on one axis.
        (sideways ? finger->start.y : finger->start.x) = sideways ? at.y : at.x;
    }
}

void DirectTouch::finger_up(std::uint64_t id) {
    Finger *finger = find(id);
    if (finger == nullptr) return;
    const Finger lifted = *finger;
    *finger = Finger{};
    if (lifted.playing || lifted.dragged) return;
    std::uint32_t press = 0u;
    if (rules_.tapped && rules_.tapped(lifted.start.x, lifted.start.y, press)) {
        if (press != 0u && presses_.size() < kMostSteps) presses_.push_back(press);
    } else {
        click_ = lifted.start;
    }
}

void DirectTouch::release_all() {
    fingers_ = {};
    latched_ = again_ = 0u;
    presses_.clear();
    press_sample_ = 0;
    click_.reset();
}

std::uint32_t DirectTouch::sample() {
    std::uint32_t buttons = latched_;
    for (const Finger &finger : fingers_)
        if (finger.used && finger.playing) buttons |= finger.buttons;
    buttons &= ~again_;
    latched_ = again_;  // pressed anew at the next sample, even if lifted by then
    again_ = 0u;
    if (!presses_.empty()) {
        if (press_sample_ < kPressSamples) buttons |= presses_.front();
        if (++press_sample_ >= 2 * kPressSamples) {
            press_sample_ = 0;
            presses_.pop_front();
        }
    }
    return buttons;
}

std::optional<Point> DirectTouch::take_click() {
    std::optional<Point> click = click_;
    click_.reset();
    return click;
}

} // namespace portablekit::input::touch
