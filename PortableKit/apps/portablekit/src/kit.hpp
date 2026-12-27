#pragma once

// Building the game for another device than this computer.
//
// A kit is a folder kits/<id>/ beside the program: a compiler for the device,
// the port's own code already compiled for it (no game code, no keys), and
// kit.txt, which says how the two become the device's program. The player's
// computer recompiles the game, compiles it with the kit's compiler and links
// it with that code; the result is a folder to copy to the device.
// tools/make_kit.py makes one from a finished build; docs/DESKTOP_APP.md,
// "Kits", lists kit.txt's entries.

#include "text_format.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace portablekit::app {

struct Kit {
    std::string id;     // the folder's name, e.g. "switch"
    std::string name;   // the device, as the player reads it
    std::filesystem::path folder;
    KeyValues values;

    [[nodiscard]] std::string text(const std::string &key, const std::string &fallback = {}) const;
    // The entry's words, with {kit} and the given names replaced afterwards,
    // so a path with spaces stays one argument.
    [[nodiscard]] std::vector<std::string> words(const std::string &key,
                                                 const std::vector<std::pair<std::string, std::string>> &names = {}) const;
};

[[nodiscard]] const std::vector<Kit> &kits();

// What this program builds for now: a kit's device, or this computer when
// null. Without a compiler for this computer beside it, an edition that
// carries a kit starts with the kit.
[[nodiscard]] const Kit *active_kit();
// By id; "pc" is this computer. False when there is no such kit.
bool set_active_kit(const std::string &id);
// Whether this program can build for this computer too.
[[nodiscard]] bool builds_for_this_computer();

// "PC version", or the kit's: "Switch version".
[[nodiscard]] std::string version_name();

} // namespace portablekit::app
