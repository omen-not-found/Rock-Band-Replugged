#pragma once

// A compiled game as a program of its own: one folder, holding nothing of the
// recompiler, that starts the game directly and can be moved anywhere.
//
//   <project name>/
//       <app name>.exe     this same program: with game/package.txt beside it
//                          it is the game, not the recompiler
//       *.dll, fonts/, ui/
//       game/              EBOOT.ELF, disc.iso, the compiled code, ms0/ (saves)
//       userdata/          settings, textures, log (install::portable_directory)
//
// Only an edition (PORTABLEKIT_APP_EDITION) makes one.

#include "game_import.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace portablekit::app {

// Where the edition's game goes: PORTABLEKIT_PACKAGE_DIR, or a folder named
// after the project beside the recompiler.
[[nodiscard]] std::filesystem::path package_folder();

// The program of the finished package there, if it is complete and holds code
// this build can run.
[[nodiscard]] std::optional<std::filesystem::path> finished_package();

// Writes the package, or brings the one there up to date: the player's
// settings and saves in it are never replaced. Returns false with `error` set.
// `progress` gets 0 to 1.
bool write_package(const GameRecord &game, const std::filesystem::path &library,
                   const std::function<void(double)> &progress, std::string &error);

// The game this program itself is the package of, when it is one.
struct OwnPackage {
    GameRecord game;
    std::filesystem::path library;
    std::filesystem::path folder;
};
[[nodiscard]] std::optional<OwnPackage> own_package();

// Shows a folder in the system's file manager.
void show_folder(const std::filesystem::path &folder);

} // namespace portablekit::app
