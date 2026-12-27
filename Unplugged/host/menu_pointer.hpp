#pragma once

// The mouse in Rock Band Unplugged's own menus: the highlighted line follows
// the pointer, and a click on a line picks it.
//
// The game draws its menu text a letter at a time from a font texture, the
// chosen line in yellow and the others in grey. Each frame the letters are
// gathered into lines; the yellow line is the chosen one, and the lines
// aligned with it are the menu. When the pointer moves onto another of those
// lines, the port presses up or down (left or right for a row) until that
// line is the yellow one; a click on it then presses confirm.
// <prefix>_TRACE_MENU_POINTER prints the menu found in each change.

#include "profile.hpp"

#include <vector>

namespace unplugged {

[[nodiscard]] const portablekit::PointerMenus &menu_pointer();
// A line of the menu on screen, or one of its sliders, is there.
[[nodiscard]] bool menu_item_at(float x, float y);

// A part of the PSP's 480x272 screen.
struct ScreenBox {
    float x0, y0, x1, y1;
};
// What the lines of the menu on screen take up, with their values and sliders,
// steady while a list scrolls or a menu flies in.
[[nodiscard]] bool menu_box(ScreenBox &box);
// The buttons named at the bottom of the screen, each with its label, by row.
[[nodiscard]] std::vector<std::vector<ScreenBox>> bar_prompts();

// While the company logos are up at launch: how many times as fast as real
// time they run (GameProfile::fast_forward); 0 otherwise.
// <prefix>_STARTUP_AS_IS=1: never.
[[nodiscard]] double startup_fast_forward();
// The autosave question the port answers out of sight still made its sound,
// a guitar riff in the black before the logos (GameProfile::sound_muted).
[[nodiscard]] bool startup_muted();

} // namespace unplugged
