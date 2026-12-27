#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>

namespace portablekit::install {

// The per-user data directory holds what the installer sets up:
//
//   EBOOT.ELF      the executable prepared from the player's disc image
//   disc.iso       the copied disc image (absent when the image is used in place)
//   settings.ini   where the disc image is, and the player's settings
//
// Save data is not here yet: ms0 stays where the host has always kept it.
inline constexpr const char *kExecutableFile = "EBOOT.ELF";
inline constexpr const char *kCopiedImageFile = "disc.iso";
// Android: asks the next start to run the setup, as --install does elsewhere.
inline constexpr const char *kSetupMarkerFile = "setup-requested";
inline constexpr const char *kSettingsFile = "settings.ini";

// A portable copy: the folder holding the executable when a "userdata" folder
// sits beside it, so the whole game travels as one folder (a USB stick, a
// Steam Deck): userdata/ holds what the per-user data directory would, and
// game/ the game's files, as a game_dir has them. Empty otherwise, and always
// in a build without SDL.
[[nodiscard]] std::filesystem::path portable_directory();

// <prefix>_DATA_DIR when set, then the portable copy's userdata/, otherwise
// SDL_GetPrefPath() with the names the
// profile gives (data_organization, data_application)
// (or the same location computed by hand in a build without SDL). SDL creates
// the directory if it does not exist yet.
[[nodiscard]] std::filesystem::path user_data_directory();

// `name` in the data folder or, when it is not there, the one the program
// carries (bundled_data_directory). Not a promise that either exists.
[[nodiscard]] std::filesystem::path data_path(const std::filesystem::path &name);

// One of the port's own pictures (app_paths.hpp, bundled_ui_directory): the
// one in the data folder's ui/ if there is one, which is where a locked pack's
// are unlocked to, else the one the release ships.
[[nodiscard]] std::filesystem::path ui_file(const std::string &name);

// Every key=value line of settings.ini. The installer owns disc_image; the
// player's settings (host/settings) keep their keys next to it, and writing
// one never drops the others.
using SettingsEntries = std::map<std::string, std::string>;

[[nodiscard]] SettingsEntries read_settings_file(const std::filesystem::path &data_dir);
// Replaces settings.ini with `entries`, creating data_dir if needed.
void write_settings_file(const std::filesystem::path &data_dir, const SettingsEntries &entries);

// disc_image when the game is played from the image inside the program
// (bundled_disc_image): an app moves with every update, so its path is not kept.
inline constexpr const char *kBundledImage = "inside-the-app";

struct UserSettings {
    // Disc image to read. Relative paths are relative to the data directory.
    std::filesystem::path disc_image = kCopiedImageFile;
};

[[nodiscard]] UserSettings load_settings(const std::filesystem::path &data_dir);
void save_settings(const std::filesystem::path &data_dir, const UserSettings &settings);

struct Installation {
    std::filesystem::path executable;
    std::filesystem::path disc_image; // absolute
    bool image_copied{};              // disc image lives in the data directory
};

// The installation in data_dir, if the installer has completed there. The disc
// image is not checked for existence: callers report a missing image.
[[nodiscard]] std::optional<Installation> find_installation(const std::filesystem::path &data_dir);

// UTF-8 conversions for paths shown in dialogs, stored in settings or received
// from SDL.
[[nodiscard]] std::string path_to_utf8(const std::filesystem::path &path);
[[nodiscard]] std::filesystem::path path_from_utf8(const std::string &text);

} // namespace portablekit::install
