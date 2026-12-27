#pragma once

#include <filesystem>
#include <vector>

namespace portablekit {

// The running executable, resolved through the operating system rather than
// argv[0]; empty if it cannot be determined.
[[nodiscard]] std::filesystem::path executable_path();

// The directory the executable is in. A release keeps everything it ships
// relative to it: overlays/, fonts/ and, on Linux, lib/. The macOS app bundle
// is the exception, see the two functions below.
[[nodiscard]] std::filesystem::path executable_directory();

// Where the overlay libraries a release ships are: overlays/ next to the
// executable, or Contents/Frameworks/overlays in a macOS app bundle, which
// keeps code out of Contents/MacOS other than the executable.
[[nodiscard]] std::filesystem::path bundled_overlay_directory();

// Where the fonts a release ships are: fonts/ next to the executable, or
// Contents/Resources/fonts in a macOS app bundle.
[[nodiscard]] std::filesystem::path bundled_font_directory();

// Font files a release ships in fonts/ next to the executable, as fallbacks
// after the system's own fonts.
[[nodiscard]] std::vector<std::filesystem::path> bundled_fonts();

// Where fonts/ is found instead of next to the executable. An Android app
// ships its font inside the APK and unpacks it to its own storage first.
void set_bundled_resource_directory(std::filesystem::path directory);

// The release's own pictures (the menu's art, the movies' screen): ui/ next to
// the executable, or what Android unpacked from the APK.
[[nodiscard]] std::filesystem::path bundled_ui_directory();

// A Switch .nro that carries everything (its own file system, romfs:/): game/
// with the disc image and the executable, and data/ with what the data folder
// would hold (textures/, ui/). Read only; a file in the data folder wins.
// Empty when the program carries nothing.
[[nodiscard]] std::filesystem::path bundled_game_directory();
[[nodiscard]] std::filesystem::path bundled_data_directory();

// The file that carries the disc image within the program itself: the Android
// app, when it was made with one (assets/disc.iso, kernel/iso_image.hpp).
// Empty everywhere else.
void set_bundled_disc_image(std::filesystem::path file);
[[nodiscard]] std::filesystem::path bundled_disc_image();

} // namespace portablekit
