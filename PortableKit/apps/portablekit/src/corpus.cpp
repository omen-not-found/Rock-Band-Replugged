#include "corpus.hpp"

#include "app_home.hpp"
#include "auto_profile.hpp"
#include "kit.hpp"
#include "process.hpp"
#include "response_file.hpp"
#include "text_format.hpp"

#include "corpus_abi.hpp"

#include "app_paths.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <mutex>
#include <thread>

#if !defined(_WIN32)
#include <sys/resource.h>
#endif

namespace portablekit::app {
namespace {

namespace fs = std::filesystem;

// psp_recomp's command line for this game: after the defaults, the options its
// hand-written profile asks for (GameProfile::recompiler_arguments), so the
// code is generated as the port's own build generates it.
std::vector<std::string> recompiler_command(const GameRecord &game, const fs::path &folder) {
    std::vector<std::string> command{path_text(recompiler_path()), path_text(game.data_dir / "EBOOT.ELF"), "--auto",
                                     path_text(folder)};
    if (const HandProfile *hand = hand_profile_for(game.executable_sha256))
        for (const char *argument : hand->get().recompiler_arguments) command.emplace_back(argument);
    return command;
}

// Past this many characters a command goes through a response file. Windows
// starts nothing longer than 32767; this leaves room for the program path.
constexpr std::size_t kLongCommandLine = 8000u;
using Clock = std::chrono::steady_clock;

// Exit codes (app_main.cpp lists them all).
constexpr int kNoToolchain = 20;
constexpr int kRecompileFailed = 21;
constexpr int kCompileFailed = 22;
constexpr int kLinkFailed = 23;
constexpr int kAlreadyCompiling = 24;
constexpr int kExportFailed = 25;
constexpr int kPackageFailed = 26;

std::string abi_prefix() { return std::string(kCorpusAbi).substr(0, 16); }

std::string now_text() {
    const std::time_t now = std::time(nullptr);
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", std::localtime(&now));
    return text;
}

double seconds_since(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

// The whole compile as one number. The steps' shares are what they took of a
// 37 MB corpus at -O2: other games and machines differ, so the bar may move
// faster in one step than in another, but it never starts over.
double overall_progress(const CorpusStatus &status) {
    constexpr double kGenerate = 0.25, kCompile = 0.71, kLink = 0.01;
    const double step = std::clamp(status.step_done, 0.0, 1.0);
    switch (status.state) {
    case CorpusState::Generating: return kGenerate * step;
    case CorpusState::Compiling: return kGenerate + kCompile * step;
    case CorpusState::Linking: return kGenerate + kCompile;
    case CorpusState::Packaging:
        return kGenerate + kCompile + kLink + (1.0 - kGenerate - kCompile - kLink) * step;
    case CorpusState::Ready: return 1.0;
    default: return 0.0;
    }
}

// How much of the C++ is written, from the recompiler's own "written N/M"
// lines in the log since `at`, which moves past what was read.
bool read_generated(const fs::path &log, std::size_t &at, double &done) {
    std::ifstream in(log, std::ios::binary);
    if (!in) return false;
    in.seekg(static_cast<std::streamoff>(at));
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::size_t end = text.rfind('\n');
    if (end == std::string::npos) return false;
    at += end + 1u;
    const std::size_t line = text.rfind("] written ", end);
    unsigned written = 0, total = 0;
    if (line == std::string::npos ||
        std::sscanf(text.c_str() + line, "] written %u/%u", &written, &total) != 2 || total == 0u)
        return false;
    done = static_cast<double>(written) / static_cast<double>(total);
    return true;
}

const char *state_key(CorpusState state) { return state_name(state); }

CorpusState state_from(const std::string &text) {
    for (CorpusState state : {CorpusState::Generating, CorpusState::Compiling, CorpusState::Linking,
                              CorpusState::Packaging, CorpusState::Ready, CorpusState::Failed})
        if (text == state_name(state)) return state;
    return CorpusState::None;
}

void write_status(const CorpusPaths &paths, const CorpusStatus &status) {
    KeyValues values{
        {"state", state_key(status.state)},
        {"opt_level", std::to_string(status.opt_level)},
        {"jobs", std::to_string(status.jobs)},
        {"units_total", std::to_string(status.units_total)},
        {"units_done", std::to_string(status.units_done)},
        {"pid", std::to_string(status.pid)},
        {"generate_seconds", std::to_string(status.generate_seconds)},
        {"compile_seconds", std::to_string(status.compile_seconds)},
        {"link_seconds", std::to_string(status.link_seconds)},
        {"library_bytes", std::to_string(status.library_bytes)},
        {"peak_unit_rss", std::to_string(status.peak_unit_rss)},
        {"message", status.message},
        {"toolchain", status.toolchain},
        {"abi", kCorpusAbi},
        {"updated", now_text()},
        {"started", std::to_string(status.started)},
        {"step_done", std::to_string(status.step_done)},
        {"progress", std::to_string(status.progress)},
        {"started_progress", std::to_string(status.started_progress)},
        {"paused", status.paused ? "1" : "0"},
        {"paused_seconds", std::to_string(status.paused_seconds)},
    };
    (void)write_key_values(paths.status, values, "# Written by portablekit compile; read by the running game.\n");
}

std::uint64_t children_peak_rss() {
#if defined(_WIN32)
    return 0u;
#else
    rusage usage{};
    if (getrusage(RUSAGE_CHILDREN, &usage) != 0) return 0u;
#if defined(__APPLE__)
    return static_cast<std::uint64_t>(usage.ru_maxrss);
#else
    return static_cast<std::uint64_t>(usage.ru_maxrss) * 1024u;
#endif
#endif
}

std::uint64_t directory_bytes(const fs::path &root) {
    std::uint64_t total = 0;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec)) {
        std::error_code size_ec;
        if (it->is_regular_file(size_ec)) total += it->file_size(size_ec);
    }
    return total;
}

// The command prefix that runs the compiler, and the flags every unit gets.
struct CompilerCommand {
    std::vector<std::string> prefix;
    bool msvc_style{};
};

CompilerCommand command_for(const Toolchain &toolchain) {
    CompilerCommand command;
#if defined(__APPLE__)
    if (toolchain.kind == "apple-clang") {
        // xcrun picks the SDK, which a bare clang++ from the tools would not find.
        command.prefix = {"/usr/bin/xcrun", "clang++"};
        return command;
    }
#endif
    command.prefix = {toolchain.compiler};
    command.msvc_style = toolchain.kind == "clang-cl";
    return command;
}

std::vector<std::string> compile_arguments(const CompilerCommand &command, int opt_level, const fs::path &source,
                                           const fs::path &object, const fs::path &generated) {
    std::vector<std::string> args = command.prefix;
    if (const Kit *kit = active_kit()) {
        for (std::string &word : kit->words("compile", {{"generated", path_text(generated)},
                                                        {"level", std::to_string(opt_level)}}))
            args.push_back(std::move(word));
        args.insert(args.end(), {"-c", path_text(source), "-o", path_text(object)});
        return args;
    }
    const std::string include = path_text(corpus_include_directory());
    if (command.msvc_style) {
        args.insert(args.end(), {"/nologo", "/std:c++20", "/EHsc", "/bigobj", "/c"});
        args.push_back(opt_level == 0 ? "/Od" : "/O" + std::to_string(std::min(opt_level, 2)));
        args.push_back("/I" + include);
        args.push_back("/I" + path_text(generated));
        for (const char *const *definition = kCorpusDefinitions; *definition != nullptr; ++definition)
            args.push_back(std::string("/D") + (*definition + 2));
        args.push_back("/Dregister_generated_functions=portablekit_corpus_register_all");
        args.push_back(path_text(source));
        args.push_back("/Fo" + path_text(object));
        return args;
    }
    args.insert(args.end(), {"-std=c++20", "-O" + std::to_string(opt_level), "-g0", "-fvisibility=hidden",
                             "-w", "-I", include, "-I", path_text(generated)});
#if !defined(_WIN32)
    args.push_back("-fPIC");
#endif
    for (const char *const *definition = kCorpusDefinitions; *definition != nullptr; ++definition)
        args.push_back(*definition);
    // The corpus's registry is called through the library's own entry point,
    // never by this name, which the program itself defines as the loader.
    args.push_back("-Dregister_generated_functions=portablekit_corpus_register_all");
    args.insert(args.end(), {"-c", path_text(source), "-o", path_text(object)});
    return args;
}

std::vector<std::string> link_arguments(const CompilerCommand &command, const fs::path &library,
                                        const std::vector<fs::path> &objects) {
    // The corpus references nothing of the program (psprecomp/corpus_abi.hpp):
    // a plain shared library, linked on its own.
    std::vector<std::string> args = command.prefix;
    if (const Kit *kit = active_kit()) {
        // The device's whole program: the game's code with the port's own.
        for (std::string &word : kit->words("link", {{"out", path_text(library)}})) {
            if (word != "{objects}") args.push_back(std::move(word));
            else for (const fs::path &object : objects) args.push_back(path_text(object));
        }
        return args;
    }
    if (command.msvc_style) {
        args.insert(args.end(), {"/LD", "/Fe" + path_text(library)});
    } else {
#if defined(__APPLE__)
        args.insert(args.end(), {"-dynamiclib", "-Wl,-undefined,error"});
#else
        args.insert(args.end(), {"-shared"});
#if defined(_WIN32)
        // Nothing of the C++ runtime is left to share with the program, so
        // the library carries its own and needs no DLL beside it.
        args.insert(args.end(), {"-static", "-static-libgcc", "-static-libstdc++"});
#else
        args.insert(args.end(), {"-Wl,--no-undefined"});
#endif
#endif
        args.insert(args.end(), {"-o", path_text(library)});
    }
    for (const fs::path &object : objects) args.push_back(path_text(object));
    return args;
}

// The library's entry points: which build and which game it was made for,
// and the call that registers its code.
std::string entry_source(const GameRecord &game) {
    return std::string(
               "// Written by portablekit compile. The corpus library's entry points.\n"
               "#include \"psprecomp/corpus_abi.hpp\"\n\n"
               "namespace psprecomp {\n"
               "void portablekit_corpus_register_all(CorpusRuntime &runtime);\n"
               "}\n\n"
               "#if defined(_WIN32)\n#define PORTABLEKIT_CORPUS_EXPORT __declspec(dllexport)\n"
               "#else\n#define PORTABLEKIT_CORPUS_EXPORT __attribute__((visibility(\"default\")))\n#endif\n\n"
               "extern \"C\" PORTABLEKIT_CORPUS_EXPORT std::uint32_t portablekit_corpus_abi_version() {\n"
           "    return psprecomp::kCorpusAbiVersion;\n}\n"
           "extern \"C\" PORTABLEKIT_CORPUS_EXPORT const char *portablekit_corpus_abi() { return \"") +
           kCorpusAbi +
           "\"; }\n"
           "extern \"C\" PORTABLEKIT_CORPUS_EXPORT const char *portablekit_corpus_executable() { return \"" +
           game.executable_sha256 +
           "\"; }\n"
           "extern \"C\" PORTABLEKIT_CORPUS_EXPORT void portablekit_corpus_register(psprecomp::CorpusRuntime &runtime) {\n"
           "    psprecomp::portablekit_corpus_register_all(runtime);\n}\n";
}

} // namespace

const char *state_name(CorpusState state) {
    switch (state) {
    case CorpusState::None: return "none";
    case CorpusState::Generating: return "generating";
    case CorpusState::Compiling: return "compiling";
    case CorpusState::Linking: return "linking";
    case CorpusState::Packaging: return "packaging";
    case CorpusState::Ready: return "ready";
    case CorpusState::Failed: return "failed";
    }
    return "none";
}

bool state_running(CorpusState state) {
    return state == CorpusState::Generating || state == CorpusState::Compiling || state == CorpusState::Linking ||
           state == CorpusState::Packaging;
}

std::string library_extension() {
#if defined(_WIN32)
    return ".dll";
#elif defined(__APPLE__)
    return ".dylib";
#else
    return ".so";
#endif
}

Toolchain find_toolchain() {
    Toolchain toolchain;
    if (const Kit *kit = active_kit()) {
        const std::vector<std::string> compiler = kit->words("compiler");
        std::error_code kit_ec;
        toolchain.found = !compiler.empty() && fs::is_regular_file(kit->folder / compiler.front(), kit_ec);
        toolchain.kind = kit->text("compiler_name", kit->name);
        if (!toolchain.found) {
            toolchain.problem = "The compiler for the " + kit->name + " is missing from " + path_text(kit->folder) +
                                ". Unzip this program again, whole.";
            return toolchain;
        }
        toolchain.compiler = path_text(kit->folder / compiler.front());
        toolchain.version = capture_first_line({toolchain.compiler, "--version"}).value_or("");
        return toolchain;
    }
    if (const char *forced = std::getenv("PORTABLEKIT_CXX"); forced != nullptr && *forced != '\0') {
        toolchain.found = true;
        toolchain.compiler = forced;
        toolchain.kind = std::string(forced).find("clang-cl") != std::string::npos ? "clang-cl" : "clang";
        toolchain.version = capture_first_line({forced, "--version"}).value_or("");
        return toolchain;
    }
#if defined(__APPLE__)
    // Apple's Command Line Tools (or Xcode) are the compiler on a Mac. Asking
    // xcrun without them opens the system's install prompt, so ask
    // xcode-select first, which only answers.
    if (!capture_first_line({"/usr/bin/xcode-select", "-p"})) {
        toolchain.problem = "Compiling needs Apple's Command Line Tools, which are free. Install them with "
                            "\"xcode-select --install\" in Terminal (or from the prompt this program can open), "
                            "then try again.";
        return toolchain;
    }
    if (const auto path = capture_first_line({"/usr/bin/xcrun", "--find", "clang++"})) {
        toolchain.found = true;
        toolchain.kind = "apple-clang";
        toolchain.compiler = *path;
        toolchain.version = capture_first_line({"/usr/bin/xcrun", "clang++", "--version"}).value_or("");
        return toolchain;
    }
    toolchain.problem = "The Command Line Tools are installed but have no clang++. Reinstall them with "
                        "\"xcode-select --install\".";
    return toolchain;
#elif defined(_WIN32)
    // A toolchain shipped beside the program (llvm-mingw, see
    // docs/DESKTOP_APP.md), then one on PATH.
    const fs::path bundled = portablekit::executable_directory() / "toolchain" / "bin" / "clang++.exe";
    std::error_code ec;
    if (fs::is_regular_file(bundled, ec)) {
        toolchain.found = true;
        toolchain.kind = "llvm-mingw";
        toolchain.compiler = path_text(bundled);
        toolchain.version = capture_first_line({toolchain.compiler, "--version"}).value_or("");
        return toolchain;
    }
    for (const char *name : {"clang++", "clang-cl"}) {
        if (const auto found = find_on_path(name)) {
            toolchain.found = true;
            toolchain.kind = std::string(name) == "clang-cl" ? "clang-cl" : "clang";
            toolchain.compiler = path_text(*found);
            toolchain.version = capture_first_line({toolchain.compiler, "--version"}).value_or("");
            return toolchain;
        }
    }
    toolchain.problem = "No compiler was found. This build expects its own toolchain in toolchain\\ next to "
                        "portablekit.exe.";
    return toolchain;
#else
    for (const char *name : {"c++", "g++", "clang++"}) {
        if (const auto found = find_on_path(name)) {
            toolchain.found = true;
            toolchain.compiler = path_text(*found);
            toolchain.version = capture_first_line({toolchain.compiler, "--version"}).value_or("");
            toolchain.kind = toolchain.version.find("clang") != std::string::npos ? "clang" : "gcc";
            return toolchain;
        }
    }
    toolchain.problem = "No C++ compiler was found. Install your distribution's (for example "
                        "\"sudo apt install g++\"), then try again.";
    return toolchain;
#endif
}

CorpusPaths corpus_paths(const GameRecord &game, int opt_level) {
    CorpusPaths paths;
    const Kit *kit = active_kit();
    paths.root = cache_root() / game.id /
                 (abi_prefix() + (kit != nullptr ? "-" + kit->id : std::string()) + "-O" + std::to_string(opt_level));
    paths.generated = paths.root / "generated";
    paths.objects = paths.root / "objects";
    paths.library = paths.root / (kit != nullptr ? "program-" + kit->text("build", "1") : "corpus" + library_extension());
    paths.status = paths.root / "status.txt";
    paths.log = paths.root / "build.log";
    paths.pause = paths.root / "pause";
    return paths;
}

std::vector<int> corpus_levels() { return {2, 1, 0}; }

CorpusStatus read_status(const CorpusPaths &paths) {
    CorpusStatus status;
    const KeyValues values = read_key_values(paths.status);
    if (values.empty()) return status;
    const auto get = [&](const char *key) {
        const auto it = values.find(key);
        return it != values.end() ? it->second : std::string();
    };
    status.state = state_from(get("state"));
    status.opt_level = std::atoi(get("opt_level").c_str());
    status.jobs = static_cast<unsigned>(std::atoi(get("jobs").c_str()));
    status.units_total = static_cast<unsigned>(std::atoi(get("units_total").c_str()));
    status.units_done = static_cast<unsigned>(std::atoi(get("units_done").c_str()));
    status.pid = std::atol(get("pid").c_str());
    status.generate_seconds = std::atof(get("generate_seconds").c_str());
    status.compile_seconds = std::atof(get("compile_seconds").c_str());
    status.link_seconds = std::atof(get("link_seconds").c_str());
    status.library_bytes = std::strtoull(get("library_bytes").c_str(), nullptr, 10);
    status.peak_unit_rss = std::strtoull(get("peak_unit_rss").c_str(), nullptr, 10);
    status.message = get("message");
    status.toolchain = get("toolchain");
    status.updated = get("updated");
    status.started = std::atoll(get("started").c_str());
    status.step_done = std::atof(get("step_done").c_str());
    status.progress = std::atof(get("progress").c_str());
    status.started_progress = std::atof(get("started_progress").c_str());
    status.paused = get("paused") == "1";
    status.paused_seconds = std::atof(get("paused_seconds").c_str());
    if (get("abi") != kCorpusAbi) status.state = CorpusState::None;
    return status;
}

CorpusStatus current_status(const GameRecord &game, int opt_level) {
    const CorpusPaths paths = corpus_paths(game, opt_level);
    CorpusStatus status = read_status(paths);
    if (state_running(status.state) && !process_alive(status.pid)) {
        status.state = CorpusState::Failed;
        status.message = "The compile was interrupted. Start it again to continue where it stopped.";
    }
    std::error_code ec;
    if (status.state == CorpusState::Ready && !fs::is_regular_file(paths.library, ec)) status.state = CorpusState::None;
    return status;
}

std::optional<ReadyCorpus> ready_corpus(const GameRecord &game) {
    // PORTABLEKIT_MAX_OPT caps the level loaded, for comparing levels.
    const char *cap = std::getenv("PORTABLEKIT_MAX_OPT");
    const int max_level = cap != nullptr && *cap != '\0' ? std::atoi(cap) : 99;
    for (const int level : corpus_levels()) {
        if (level > max_level) continue;
        if (current_status(game, level).state == CorpusState::Ready)
            return ReadyCorpus{level, corpus_paths(game, level).library};
    }
    return std::nullopt;
}

unsigned default_jobs(bool alone) {
    // A unit's compiler peaked at 0.5 GB at -O2 with clang (measured,
    // docs/DESKTOP_APP.md); allow a gigabyte each, and leave room for the
    // game and the system. Half the cores, so the game keeps its own.
    const std::uint64_t memory = physical_memory();
    const std::uint64_t per_job = 1ull << 30;
    std::uint64_t by_memory = memory > (3ull << 30) ? (memory - (3ull << 30)) / per_job : 1u;
    if (by_memory < 1u) by_memory = 1u;
    const unsigned cpus = logical_cpus();
    const unsigned by_cpus = cpus < 2u ? 1u : alone ? cpus * 3u / 4u : cpus / 2u;
    return static_cast<unsigned>(std::min<std::uint64_t>(by_memory, by_cpus));
}

int compile_corpus(const GameRecord &game, const CompileOptions &options) {
    const CorpusPaths paths = corpus_paths(game, options.opt_level);
    std::error_code ec;
    fs::create_directories(paths.root, ec);

    CorpusStatus status = current_status(game, options.opt_level);
    if (state_running(status.state) && status.pid != current_process_id()) {
        status.message = "Another compile of this game is already running (process " + std::to_string(status.pid) + ").";
        if (options.progress) options.progress(status);
        return kAlreadyCompiling;
    }
    // A compile that continues an interrupted one starts its progress where
    // that one was: what was finished goes by quickly.
    const double reached = status.state == CorpusState::Failed ? status.progress : 0.0;
    status = CorpusStatus{};
    status.progress = status.started_progress = reached;
    status.started = static_cast<std::int64_t>(std::time(nullptr));
    status.opt_level = options.opt_level;
    status.pid = current_process_id();
    status.jobs = options.jobs != 0u ? options.jobs : default_jobs();
    // Held whenever `status` is touched: the watcher below writes it too.
    std::mutex status_lock;
    const auto publish = [&] {
        status.progress = std::max(status.progress, overall_progress(status));
        write_status(paths, status);
        if (options.progress) options.progress(status);
    };
    const auto fail = [&](int code, const std::string &message) {
        const std::lock_guard<std::mutex> guard(status_lock);
        status.state = CorpusState::Failed;
        status.message = message;
        publish();
        return code;
    };

    // Waiting while paths.pause is there: the gate keeps new work from
    // starting, and what is running is held still where it is.
    std::atomic<bool> held{fs::exists(paths.pause, ec)}, finished{false};
    const auto wait_while_paused = [&] {
        while (held) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    };
    std::size_t log_at = 0;
    std::thread watcher([&] {
        auto paused_at = Clock::now();
        bool was = false;
        while (!finished) {
            std::error_code watch_ec;
            const bool wanted = fs::exists(paths.pause, watch_ec);
            held = wanted;
            // Again at every look: a program may have been starting at the last.
            if (wanted) suspend_children(true);
            {
                const std::lock_guard<std::mutex> guard(status_lock);
                bool changed = false;
                if (wanted != was) {
                    if (wanted) paused_at = Clock::now();
                    else status.paused_seconds += seconds_since(paused_at);
                    status.paused = wanted;
                    changed = true;
                }
                if (status.state == CorpusState::Generating && read_generated(paths.log, log_at, status.step_done))
                    changed = true;
                if (changed && state_running(status.state)) publish();
            }
            if (was && !wanted) suspend_children(false);
            was = wanted;
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
        if (was) suspend_children(false);
    });
    struct Join {
        std::atomic<bool> &finished;
        std::thread &thread;
        ~Join() {
            finished = true;
            thread.join();
        }
    } join{finished, watcher};

    const Toolchain toolchain = find_toolchain();
    if (!toolchain.found) return fail(kNoToolchain, toolchain.problem);
    {
        const std::lock_guard<std::mutex> guard(status_lock);
        status.toolchain = toolchain.kind + ": " + toolchain.version;
    }
    {
        std::ofstream log(paths.log, std::ios::app);
        log << "=== " << now_text() << " compile " << game.id << " at -O" << options.opt_level << " with "
            << status.jobs << " job(s)\n=== " << status.toolchain << "\n";
    }
    {
        // An earlier run's lines are not this one's progress.
        std::error_code size_ec;
        const std::lock_guard<std::mutex> guard(status_lock);
        log_at = static_cast<std::size_t>(fs::file_size(paths.log, size_ec));
    }
    const auto enter = [&](CorpusState state, const char *message) {
        const std::lock_guard<std::mutex> guard(status_lock);
        status.state = state;
        status.message = message;
        status.step_done = 0.0;
        publish();
    };

    // 1. The recompiler: the executable to C++.
    enter(CorpusState::Generating, "Recompiling the game's code to C++");
    wait_while_paused();
    const auto generate_start = Clock::now();
    if (!options.reuse_generated.empty() && fs::is_directory(options.reuse_generated, ec) &&
        !fs::exists(paths.generated, ec)) {
        fs::rename(options.reuse_generated, paths.generated, ec);
    }
    if (!fs::exists(paths.generated / "generated_registry.cpp", ec)) {
        fs::create_directories(paths.generated, ec);
        std::vector<std::string> recompile = recompiler_command(game, paths.generated);
        recompile.insert(recompile.end(), {"--jobs", std::to_string(status.jobs)});
        const ProcessResult generated = run_process(recompile, paths.log);
        if (!generated.started) return fail(kRecompileFailed, generated.error);
        if (generated.exit_code != 0)
            return fail(kRecompileFailed, "The recompiler failed (exit " + std::to_string(generated.exit_code) +
                                              "); see " + path_text(paths.log) + ".");
    }
    {
        const std::lock_guard<std::mutex> guard(status_lock);
        status.generate_seconds = seconds_since(generate_start);
    }
    {
        // A kit's program calls the registry itself.
        std::ofstream entry(paths.generated / "portablekit_corpus_entry.cpp", std::ios::trunc);
        if (active_kit() == nullptr)
        entry << entry_source(game);
    }

    // 2. The compiler: one object per unit, the largest first so the last
    // ones to finish are short.
    std::vector<fs::path> sources;
    for (const auto &entry : fs::directory_iterator(paths.generated, ec))
        if (entry.path().extension() == ".cpp") sources.push_back(entry.path());
    std::sort(sources.begin(), sources.end(), [](const fs::path &a, const fs::path &b) {
        std::error_code size_ec;
        return fs::file_size(a, size_ec) > fs::file_size(b, size_ec);
    });
    fs::create_directories(paths.objects, ec);
    // Progress counts the size of the C++ compiled, not the files: the largest
    // go first, and take much longer than the last.
    std::vector<std::uint64_t> sizes;
    std::uint64_t all_bytes = 1, done_bytes = 0;
    for (const fs::path &source : sources) {
        std::error_code size_ec;
        sizes.push_back(fs::file_size(source, size_ec));
        all_bytes += sizes.back();
    }
    {
        const std::lock_guard<std::mutex> guard(status_lock);
        status.units_total = static_cast<unsigned>(sources.size());
    }
    enter(CorpusState::Compiling, "Compiling");
    const CompilerCommand command = command_for(toolchain);
    const auto compile_start = Clock::now();
    std::atomic<std::size_t> next{0};
    std::atomic<bool> failed{false};
    std::string failure;
    std::vector<fs::path> objects(sources.size());
    const auto worker = [&] {
        for (;;) {
            const std::size_t index = next.fetch_add(1);
            if (index >= sources.size() || failed) return;
            wait_while_paused();
            const fs::path &source = sources[index];
            const fs::path object = paths.objects / (source.stem().string() + ".o");
            objects[index] = object;
            std::error_code time_ec;
            // An object newer than its source is kept: an interrupted compile
            // continues where it stopped, and psp_recomp rewrites only units
            // whose text changed.
            const bool current = fs::exists(object, time_ec) &&
                                 fs::last_write_time(object, time_ec) >= fs::last_write_time(source, time_ec);
            if (!current) {
                // Written under another name and renamed when complete, so a
                // compile stopped halfway never leaves an object that looks
                // finished. Compile lines are short; one that is not goes
                // through a response file, as the link does.
                fs::path partial_object = object;
                partial_object += ".part";
                std::vector<std::string> arguments =
                    compile_arguments(command, options.opt_level, source, partial_object, paths.generated);
                if (command_line_length(arguments) > kLongCommandLine) {
                    fs::path rsp = object;
                    rsp += ".rsp";
                    arguments = with_response_file(arguments, command.prefix.size(), rsp);
                }
                const ProcessResult result = run_process(arguments, paths.log);
                if (!result.started || result.exit_code != 0) {
                    const std::lock_guard<std::mutex> guard(status_lock);
                    if (!failed) failure = result.started ? "Compiling " + source.filename().string() + " failed; see " + path_text(paths.log) + "." : result.error;
                    failed = true;
                    fs::remove(partial_object, time_ec);
                    return;
                }
                fs::rename(partial_object, object, time_ec);
            }
            const std::lock_guard<std::mutex> guard(status_lock);
            ++status.units_done;
            done_bytes += sizes[index];
            status.step_done = static_cast<double>(done_bytes) / static_cast<double>(all_bytes);
            status.compile_seconds = seconds_since(compile_start);
            status.peak_unit_rss = std::max(status.peak_unit_rss, children_peak_rss());
            publish();
        }
    };
    std::vector<std::thread> workers;
    for (unsigned i = 0; i < status.jobs; ++i) workers.emplace_back(worker);
    for (std::thread &thread : workers) thread.join();
    {
        const std::lock_guard<std::mutex> guard(status_lock);
        status.compile_seconds = seconds_since(compile_start);
    }
    if (failed) return fail(kCompileFailed, failure);

    // 3. The linker: one library.
    enter(CorpusState::Linking, "Linking");
    wait_while_paused();
    const auto link_start = Clock::now();
    fs::path partial = paths.library;
    partial += ".part";
    // Every object by full path is too long a command line for Windows once
    // a game has a few hundred units (32767 characters): through a file.
    const ProcessResult linked = run_process(
        with_response_file(link_arguments(command, partial, objects), command.prefix.size(), paths.root / "link.rsp"),
        paths.log);
    {
        const std::lock_guard<std::mutex> guard(status_lock);
        status.link_seconds = seconds_since(link_start);
    }
    if (!linked.started || linked.exit_code != 0)
        return fail(kLinkFailed, linked.started ? "Linking failed; see " + path_text(paths.log) + "." : linked.error);
    fs::rename(partial, paths.library, ec);
    if (ec) return fail(kLinkFailed, "Cannot move the library into place: " + ec.message());
    {
        const std::lock_guard<std::mutex> guard(status_lock);
        status.library_bytes = fs::file_size(paths.library, ec);
    }
    if (options.finish) {
        enter(CorpusState::Packaging, "Putting the game together");
        std::string error;
        auto last = Clock::now();
        const auto step = [&](double done) {
            wait_while_paused();
            if (Clock::now() - last < std::chrono::milliseconds(250)) return;
            last = Clock::now();
            const std::lock_guard<std::mutex> guard(status_lock);
            status.step_done = done;
            publish();
        };
        if (!options.finish(paths.library, step, error)) return fail(kPackageFailed, error);
    }

    if (!options.keep_intermediates) {
        fs::remove_all(paths.objects, ec);
        if (!options.keep_generated) fs::remove_all(paths.generated, ec);
    }
    {
        const std::lock_guard<std::mutex> guard(status_lock);
        status.state = CorpusState::Ready;
        status.pid = 0;
        status.message = "Ready";
        status.paused = false;
        publish();
    }
    // Corpora of other builds of the program can never be loaded again by
    // this one: once it has its own, their space is given back.
    for (const auto &entry : fs::directory_iterator(cache_root() / game.id, ec)) {
        const std::string name = entry.path().filename().string();
        if (entry.is_directory() && !name.starts_with(abi_prefix())) fs::remove_all(entry.path(), ec);
    }
    return 0;
}

int finish_corpus(const GameRecord &game, const CompileOptions &options) {
    const CorpusPaths paths = corpus_paths(game, options.opt_level);
    CorpusStatus status = current_status(game, options.opt_level);
    if (status.state != CorpusState::Ready || !options.finish) return kPackageFailed;
    const auto publish = [&] {
        status.progress = overall_progress(status);
        write_status(paths, status);
        if (options.progress) options.progress(status);
    };
    status.state = CorpusState::Packaging;
    status.message = "Putting the game together";
    status.pid = current_process_id();
    status.started = static_cast<std::int64_t>(std::time(nullptr));
    status.step_done = status.paused_seconds = status.started_progress = 0.0;
    publish();
    std::string error;
    auto last = Clock::now();
    const bool done = options.finish(
        paths.library,
        [&](double step) {
            if (Clock::now() - last < std::chrono::milliseconds(250)) return;
            last = Clock::now();
            status.step_done = step;
            publish();
        },
        error);
    // The compiled code is as good as it was either way.
    status.state = CorpusState::Ready;
    status.pid = 0;
    status.message = done ? "Ready" : error;
    publish();
    return done ? 0 : kPackageFailed;
}

std::uint64_t cache_bytes(const GameRecord &game) { return directory_bytes(cache_root() / game.id); }

bool clear_cache(const GameRecord &game, std::string &error) {
    for (const int level : corpus_levels()) {
        const CorpusStatus status = current_status(game, level);
        if (state_running(status.state)) {
            error = "A compile of this game is running (process " + std::to_string(status.pid) + ").";
            return false;
        }
    }
    // What was built for another device stays.
    std::error_code ec;
    if (!kits().empty()) {
        for (const auto &entry : fs::directory_iterator(cache_root() / game.id, ec)) {
            const std::string name = entry.path().filename().string();
            const Kit *owner = nullptr;
            for (const Kit &kit : kits())
                if (name.find("-" + kit.id + "-O") != std::string::npos) owner = &kit;
            if (entry.is_directory() && owner == active_kit()) fs::remove_all(entry.path(), ec);
            if (ec) break;
        }
    } else {
        fs::remove_all(cache_root() / game.id, ec);
    }
    if (ec) {
        error = ec.message();
        return false;
    }
    return true;
}

const char *const kExportNotice =
    "This folder holds code made from YOUR copy of a game: C++ that PortableKit's recompiler wrote from the "
    "game's executable, and/or that code compiled for this computer. It is the game's code in another form. "
    "It is for your own use only: do not share it, upload it or attach it to bug reports.";

int export_corpus(const GameRecord &game, const fs::path &folder, const ExportOptions &options,
                  std::string &message) {
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (ec) {
        message = "Cannot create " + path_text(folder) + ": " + ec.message();
        return kExportFailed;
    }
    if (options.source) {
        const fs::path generated = folder / "generated";
        fs::create_directories(generated, ec);
        const ProcessResult result = run_process(
            recompiler_command(game, generated),
            folder / "recompile.log", false);
        if (!result.started || result.exit_code != 0) {
            message = result.started ? "The recompiler failed; see " + path_text(folder / "recompile.log") + "."
                                     : result.error;
            return kRecompileFailed;
        }
        std::ofstream entry(generated / "portablekit_corpus_entry.cpp", std::ios::trunc);
        entry << entry_source(game);
        // The two headers the generated code includes, so the folder compiles
        // on its own: c++ -std=c++20 -I include -I generated -c ...
        fs::create_directories(folder / "include" / "psprecomp", ec);
        for (const char *header : {"corpus_abi.hpp", "allegrex_context.hpp"})
            fs::copy_file(corpus_include_directory() / "psprecomp" / header, folder / "include" / "psprecomp" / header,
                          fs::copy_options::overwrite_existing, ec);
    }
    if (options.library) {
        const auto ready = ready_corpus(game);
        if (!ready) {
            if (!options.source) {
                message = "The game has not been compiled yet: run portablekit compile first.";
                return kExportFailed;
            }
        } else {
            fs::copy_file(ready->library, folder / ready->library.filename(), fs::copy_options::overwrite_existing, ec);
            if (ec) {
                message = "Cannot copy the library: " + ec.message();
                return kExportFailed;
            }
        }
    }
    std::ofstream notice(folder / "NOTICE.txt", std::ios::trunc);
    notice << kExportNotice << "\n\nGame: " << game.title << " (" << game.disc_id << "), executable SHA-256 "
           << game.executable_sha256 << "\nCorpus ABI: " << kCorpusAbi << "\n";
    message = "Exported to " + path_text(folder);
    return 0;
}

} // namespace portablekit::app
