#pragma once

#include "input/touch_controls.hpp"
#include "profile.hpp"

#include <vector>

namespace portablekit::ui {

// Draws the on-screen touch controls over the game in the current ImGui frame,
// behind any window: outlines at `opacity`, filled while held.
void draw_touch_controls(const input::touch::Controls &controls, float opacity);

// The game touched directly: the port's menu button, and the buttons a
// picture laid out for a screen held upright adds (in window coordinates).
void draw_direct_touch(const input::touch::Circle &menu, const std::vector<PicturePiece> &buttons, float opacity);

} // namespace portablekit::ui
