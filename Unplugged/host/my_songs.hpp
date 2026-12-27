#pragma once

#include <filesystem>

// My Songs: the port's screen behind the main menu's MUSIC STORE, whose
// servers are long gone. It lists the music files in the "My Songs" folder
// next to the program and the custom songs already in the game, and adds a
// file to the game by building it with Pocket Encore (a one-file song: the
// whole mix plays, every part is charted from it). Leaving it returns to the
// main menu, and the game reloads its song list on the way, as it did after a
// download from the real store.
namespace portablekit::unplugged {

// GameProfile::network_stand_in: runs the screen until the player leaves.
void show_my_songs();

// GameProfile::hide_file: whether a file belongs to a song switched off in My
// Songs. The song's folder stays in MUSIC; the game just does not see it.
bool song_hidden(const std::filesystem::path &file);

} // namespace portablekit::unplugged
