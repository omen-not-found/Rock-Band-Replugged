#pragma once
// The game's own marks the port leaves out (GameProfile::hide_draw): the
// little "TM" beside the Rock Band logo on the title screen and the main
// menu. The game writes it with its text font, two glyphs, T and M, in dark
// grey (title) or black (menu); the Replugged logo has no such mark.

#include "profile.hpp"

#include <vector>

namespace unplugged {

bool hide_draw(const portablekit::ScreenDraw &draw);

// The loading banner, which hide_draw leaves out: called at the end of each
// frame (on the thread that draws), says whether that frame was a hidden banner's;
// and whether one was drawn since the last take (for the start of the game,
// menu_pointer.cpp).
bool loading_frame_end();
bool take_loading_banner();

// A accepts and B goes back in the game's menus on the Switch, while the note
// lanes keep their buttons (GameProfile::menu_shown and shift_draw). A menu is
// up from when its button bar shows, at the bottom of the screen, to when the
// note lanes are drawn without one. The bar's two icons, side by side on the
// game's button sheet, are drawn one for the other.
bool menu_shown();
float shift_draw(const portablekit::ScreenDraw &draw);
// The note lanes were drawn within the last half second.
bool lanes_shown();
// The buttons named at the bottom of the screen in the last frame, where each
// is drawn (its middle), for tapping them.
struct BarButton {
    float x, y;
    std::uint32_t button;  // SceCtrlButtons
};
[[nodiscard]] std::vector<BarButton> bar_buttons();
void menu_frame_end();  // at the end of each frame, on the thread that draws

} // namespace unplugged
