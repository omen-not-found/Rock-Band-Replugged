#pragma once

// A movie the game's CPU decodes into a framebuffer in main memory (a movie
// player's sceJpegCsc) shown inside a picture of a screen, such as an old
// TV, with a worn-tape look, rather than over the whole window.
//
// It is on when the release ships ui/movie_screen.png next to the program:
// the frame, its screen cut out (transparent), drawn over the movie. Its
// ui/movie_screen.ini says where the movie goes, in that picture's pixels:
//
//     screen = 330, 160, 1590, 870
//
// The picture is shown at a fixed 1280 pixels across (the window stretches
// it), so the work per movie frame stays small. <prefix>_NO_MOVIE_SCREEN
// shows movies over the whole window again; <prefix>_NO_MOVIE_TAPE keeps
// the screen but leaves the movie's picture as it is.

#include <cstdint>
#include <vector>

namespace portablekit::gpu {

// The movie picture `pixels` (RGBA, `stride` pixels a row) put on the
// screen: true with the composed picture in `out`, `out_width` by
// `out_height`; false when there is no screen to show it in. Keep `out`
// between calls: only the screen's part of it is drawn again.
// A movie player converted a decoded picture (sceJpegCsc). Only a picture
// shown within a second of one goes on the screen: a game also draws other
// pictures with its CPU (a boot screen, a fade), which are shown as they are.
void note_movie_picture();

bool compose_movie_screen(const std::uint8_t *pixels, std::uint32_t width, std::uint32_t height, std::uint32_t stride,
                          std::vector<std::uint8_t> &out, std::uint32_t &out_width, std::uint32_t &out_height);

} // namespace portablekit::gpu
