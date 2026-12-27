#pragma once
// Rock Band Unplugged on a touch screen, touched itself (GameProfile::touch_play).
// In a song the four coloured tabs are the lanes, everything beside them
// changes instrument (L left, R right), the instrument's logo under them sets
// off Overdrive and the top middle pauses. In the menus a tap picks a line, or
// presses the button named at the bottom of the screen; a drag moves the choice.

#include "profile.hpp"
#include "psprecomp/guest_memory.hpp"

namespace unplugged {

[[nodiscard]] const portablekit::TouchPlay &touch_lanes();

// Where the game keeps which button plays which lane.
void touch_game_memory(const psprecomp::GuestMemory &memory);

} // namespace unplugged
