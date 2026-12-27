#pragma once

// A port's own files (redrawn textures, say) that its program carries locked
// to the game's disc: one archive beside the program, encrypted with a key
// made from the bytes of a file on the disc (GameProfile::locked_pack and
// locked_pack_key_file). Only someone with that disc image can open it, and
// every file is checked after it is opened, so a wrong or changed disc
// unlocks nothing.
//
// The archive, version 1:
//   "PKLOCK01"  8 bytes
//   nonce       16 bytes: the counter's start
//   then, encrypted with AES-128 in counter mode:
//     "UNLOCKED"  8 bytes, to tell a wrong key at once
//     u32 count, then per file: u16 path length, the path ('/'-separated,
//     relative to the game's data folder), u64 size, 64 hex digits of its
//     SHA-256
//     the files' bytes, in that order
// The key is the first 16 bytes of SHA-256("PortableKit locked pack 1\n" +
// the disc file's bytes). Integers are little-endian.

#include <filesystem>
#include <functional>
#include <string>

namespace portablekit::app {

// The archive's folder of things for the player rather than for the game (a
// launcher's artwork, say): they end up beside the finished game.
inline constexpr const char *kPackExtras = "extras";

// Called with a short description of the step and how far it is (0 to 1).
using PackProgress = std::function<void(const std::string &stage, float fraction)>;

// The archive the program carries for the current edition, or empty when it
// carries none (no edition, or the file is not beside the program).
[[nodiscard]] std::filesystem::path locked_pack_path();

// Writes `archive` from every file under `folder` (paths kept relative to it),
// with the key from `key_file` on the disc image `iso`. False and `message`
// on failure.
bool lock_pack(const std::filesystem::path &folder, const std::filesystem::path &iso, const std::string &key_file,
               const std::filesystem::path &archive, std::string &message, const PackProgress &progress = {});

// Opens `archive` with the key from `key_file` on `iso`, and writes its files
// under `destination`. With `only_under`, only the files under that top
// folder of the archive, written without it (e.g. "textures": what an
// emulator's TEXTURES folder holds). Nothing is written when the disc does
// not open the archive. False and `message` on failure; on success `message`
// says how many files were written.
bool unlock_pack(const std::filesystem::path &archive, const std::filesystem::path &iso, const std::string &key_file,
                 const std::filesystem::path &destination, const std::string &only_under, std::string &message,
                 const PackProgress &progress = {});

// Unlocks the edition's archive into a game's data folder, unless the same
// archive was unlocked there already. True when there was nothing to do or it
// worked.
bool unlock_pack_for_game(const std::filesystem::path &iso, const std::filesystem::path &data_dir,
                          std::string &message, const PackProgress &progress = {});

} // namespace portablekit::app
