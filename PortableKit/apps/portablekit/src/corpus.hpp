#pragma once

// A game's recompiled code, compiled on the player's machine and cached.
//
//   <cache>/<game id>/<abi>-O<level>/
//       generated/       what psp_recomp wrote (removed once compiled)
//       objects/         one object per unit (removed once linked)
//       corpus.<ext>     the library the runtime loads: .dylib, .so or .dll
//       status.txt       state, progress, timings; read by the running game
//       build.log        everything the recompiler and compiler printed
//
// <abi> is kCorpusAbi (corpus_abi.hpp): a hash of the runtime headers, the
// recompiler and the compile definitions. A new build of the program that
// changes any of them has a new <abi>, so it never loads a library made for
// another; the old directory is left for `portablekit cache clear`.

#include "game_import.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace portablekit::app {

// The compiler the app found, and how it calls it.
struct Toolchain {
    bool found{};
    std::string kind;          // "apple-clang", "clang", "gcc", "clang-cl", "llvm-mingw"
    std::string compiler;      // path or name
    std::string version;       // first line of --version
    std::string problem;       // what to do when nothing was found, for the player
};

[[nodiscard]] Toolchain find_toolchain();

struct CorpusPaths {
    std::filesystem::path root;
    std::filesystem::path generated;
    std::filesystem::path objects;
    std::filesystem::path library;
    std::filesystem::path status;
    std::filesystem::path log;
    std::filesystem::path pause;  // while this file is there, the compile waits
};

[[nodiscard]] CorpusPaths corpus_paths(const GameRecord &game, int opt_level);
// Every level's directory for this game and this build, best first.
[[nodiscard]] std::vector<int> corpus_levels();

enum class CorpusState { None, Generating, Compiling, Linking, Packaging, Ready, Failed };
[[nodiscard]] const char *state_name(CorpusState state);
// A compile is at work: any of the states between None and Ready.
[[nodiscard]] bool state_running(CorpusState state);

struct CorpusStatus {
    CorpusState state{CorpusState::None};
    int opt_level{};
    unsigned jobs{};
    unsigned units_total{};
    unsigned units_done{};
    long pid{};                  // the compiling process, while it runs
    double generate_seconds{};
    double compile_seconds{};
    double link_seconds{};
    std::uint64_t library_bytes{};
    std::uint64_t peak_unit_rss{};  // bytes, when the platform reports it
    std::string message;
    std::string toolchain;
    std::string updated;
    std::int64_t started{};  // Unix time the compile began, for the elapsed time
    double step_done{};         // how much of the current step is done, 0 to 1
    double progress{};          // how much of the whole compile is done, 0 to 1; never goes back
    double started_progress{};  // what it was when this run of the compile began
    bool paused{};              // asked to wait (CorpusPaths::pause), and waiting
    double paused_seconds{};    // how long it has waited in all, not counting a pause still on
};

[[nodiscard]] CorpusStatus read_status(const CorpusPaths &paths);
// A compile that says it is running but whose process is gone reads as Failed.
[[nodiscard]] CorpusStatus current_status(const GameRecord &game, int opt_level);

// The best ready corpus for this build, if any: its level and library.
struct ReadyCorpus {
    int opt_level{};
    std::filesystem::path library;
};
[[nodiscard]] std::optional<ReadyCorpus> ready_corpus(const GameRecord &game);

struct CompileOptions {
    int opt_level{1};
    unsigned jobs{};              // 0: from memory and cores
    bool keep_intermediates{};    // keep generated/ and objects/
    bool keep_generated{};        // keep generated/ for the next level
    // generated/ of another level to take instead of running the recompiler:
    // the C++ does not depend on the level.
    std::filesystem::path reuse_generated;
    std::function<void(const CorpusStatus &)> progress;
    // One last step before the corpus is Ready, e.g. making the game a program
    // of its own (game_package.hpp). Gets the library and a progress to call
    // with 0 to 1; returns false with the string set when it failed.
    std::function<bool(const std::filesystem::path &, const std::function<void(double)> &, std::string &)> finish;
};

// `alone`: nothing is played meanwhile, so most of the cores are free.
[[nodiscard]] unsigned default_jobs(bool alone = false);

// Recompiles and compiles the game into its cache directory, updating
// status.txt as it goes. Returns 0 on success, or an exit code (app_main.cpp).
int compile_corpus(const GameRecord &game, const CompileOptions &options);

// CompileOptions::finish alone, for a corpus that is Ready already. Returns
// as compile_corpus does.
int finish_corpus(const GameRecord &game, const CompileOptions &options);

// Bytes the game's caches use, all levels and builds.
[[nodiscard]] std::uint64_t cache_bytes(const GameRecord &game);
// Removes the game's caches. Returns false with `error` set on failure.
bool clear_cache(const GameRecord &game, std::string &error);

[[nodiscard]] std::string library_extension();

// Writes the game's recompiled code to `folder` without running the game: the
// C++ the recompiler makes (source, with the headers it includes) and/or the
// best compiled library, and a NOTICE.txt saying what it is. Returns 0 or an
// exit code, with `message` for the player.
struct ExportOptions {
    bool source{true};
    bool library{true};
};
int export_corpus(const GameRecord &game, const std::filesystem::path &folder, const ExportOptions &options,
                  std::string &message);

// What NOTICE.txt and the interface say about exported code.
extern const char *const kExportNotice;

} // namespace portablekit::app
