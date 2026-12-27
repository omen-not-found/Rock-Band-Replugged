#include "compile_control.hpp"

#include "app_home.hpp"
#include "auto_profile.hpp"
#include "kit.hpp"
#include "process.hpp"
#include "text_format.hpp"

#include "app_paths.hpp"

#include <chrono>
#include <ctime>
#include <fstream>
#include <thread>

#if defined(_WIN32)
#else
#include <csignal>
#include <sys/types.h>
#endif

namespace portablekit::app {
namespace {

// Since the compile began, without the time it was paused.
std::int64_t elapsed_seconds(const CorpusStatus &status) {
    if (status.started == 0) return -1;
    return static_cast<std::int64_t>(std::time(nullptr)) - status.started -
           static_cast<std::int64_t>(status.paused_seconds);
}

std::string elapsed_text(const CorpusStatus &status) {
    const std::int64_t seconds = elapsed_seconds(status);
    if (seconds < 0) return {};
    const std::int64_t minutes = seconds / 60, hours = minutes / 60;
    char text[32];
    if (hours != 0) std::snprintf(text, sizeof(text), "%lld:%02lld:%02lld", static_cast<long long>(hours),
                                  static_cast<long long>(minutes % 60), static_cast<long long>(seconds % 60));
    else std::snprintf(text, sizeof(text), "%lld:%02lld", static_cast<long long>(minutes), static_cast<long long>(seconds % 60));
    return text;
}

} // namespace

CompileActivity compile_activity(const GameRecord &game) {
    CompileActivity activity;
    const std::vector<int> levels = corpus_levels();  // best first
    for (const int level : levels) {
        const CorpusStatus status = current_status(game, level);
        std::error_code ec;
        if (status.state != CorpusState::Ready && std::filesystem::exists(corpus_paths(game, level).pause, ec)) {
            activity.paused = true;
            activity.status = status;
        }
        if (state_running(status.state)) {
            activity.running = true;
            activity.status = status;
        } else if (status.state == CorpusState::Ready && !activity.ready_level) {
            activity.ready_level = level;
            // The code is there, but the step after it failed (finish_corpus).
            if (!status.message.empty() && status.message != "Ready") activity.failure = status.message;
        }
    }
    activity.ready_best = activity.ready_level && !levels.empty() && *activity.ready_level == levels.front();
    if (activity.running || activity.paused) return activity;
    // A failure matters unless a level at least as good is ready.
    for (const int level : levels) {
        if (activity.ready_level && *activity.ready_level >= level) break;
        const CorpusStatus status = current_status(game, level);
        if (status.state == CorpusState::Failed) {
            activity.status = status;
            activity.failure = status.message.empty() ? std::string("The compile failed.") : status.message;
            break;
        }
    }
    return activity;
}

std::string activity_text(const CompileActivity &activity) {
    const CorpusStatus &status = activity.status;
    std::string text;
    switch (status.state) {
    case CorpusState::Generating: text = "Recompiling to C++"; break;
    case CorpusState::Compiling:
        text = "Compiling " + std::to_string(status.units_done) + "/" + std::to_string(status.units_total);
        break;
    case CorpusState::Linking: text = "Linking"; break;
    case CorpusState::Packaging: text = "Putting the game together"; break;
    default: return {};
    }
    text += " at -O" + std::to_string(status.opt_level);
    const std::string elapsed = elapsed_text(status);
    if (!elapsed.empty()) text += ", " + elapsed;
    return text;
}

std::string activity_step(const CompileActivity &activity) {
    switch (activity.status.state) {
    case CorpusState::Generating: return "Step 1 of 3: translating the game's code";
    case CorpusState::Compiling: 
        return "Step 2 of 3: compiling it for " +
               (active_kit() != nullptr ? "the " + active_kit()->name : std::string("this computer"));
    case CorpusState::Linking:
    case CorpusState::Packaging: return "Step 3 of 3: putting the game together";
    default: return "Starting";
    }
}

std::string activity_time(const CompileActivity &activity) {
    const CorpusStatus &status = activity.status;
    const std::int64_t seconds = elapsed_seconds(status);
    if (seconds < 0) return {};
    std::string text = elapsed_text(status) + " so far";
    // A guess only once there is something to guess from.
    const double gained = status.progress - status.started_progress;
    if (gained > 0.05 && seconds > 20) {
        const double left = static_cast<double>(seconds) * (1.0 - status.progress) / gained;
        const int minutes = static_cast<int>(left / 60.0 + 0.5);
        text += minutes < 1 ? ", less than a minute left"
                            : ", about " + std::to_string(minutes) + (minutes == 1 ? " minute left" : " minutes left");
    }
    return text;
}

bool pause_compile(const GameRecord &game) {
    const CompileActivity activity = compile_activity(game);
    if (!activity.running) return false;
    const std::filesystem::path file = corpus_paths(game, activity.status.opt_level).pause;
    std::ofstream(file) << "paused\n";
    std::error_code ec;
    return std::filesystem::exists(file, ec);
}

bool resume_compile(const GameRecord &game, const std::string &level) {
    for (const int each : corpus_levels()) {
        std::error_code ec;
        std::filesystem::remove(corpus_paths(game, each).pause, ec);
        if (ec) return false;
    }
    return compile_activity(game).running || start_background_compile(game, level);
}

bool start_background_compile(const GameRecord &game, const std::string &level, unsigned jobs) {
    const std::filesystem::path self = portablekit::executable_path();
    if (self.empty()) return false;
    std::vector<std::string> command{path_text(self), "compile", game.id, "--opt", level};
    // An edition's compile ends with the game as a program of its own.
    if (edition_profile() != nullptr) command.push_back("--package");
    command.insert(command.end(), {"--kit", active_kit() != nullptr ? active_kit()->id : "pc"});
    if (jobs != 0u) {
        command.push_back("--jobs");
        command.push_back(std::to_string(jobs));
    }
    const std::filesystem::path log_dir = cache_root() / game.id;
    std::error_code ec;
    std::filesystem::create_directories(log_dir, ec);
    return spawn_detached(command, log_dir / "compile-process.log");
}

bool stop_compile(const GameRecord &game, std::string &error) {
    const CompileActivity activity = compile_activity(game);
    if (!activity.running || activity.status.pid <= 0) {
        error = "No compile of this game is running.";
        return false;
    }
    const long pid = activity.status.pid;
#if defined(_WIN32)
    // The compile, the recompiler and the compilers it started.
    const ProcessResult result =
        run_process({"taskkill", "/PID", std::to_string(pid), "/T", "/F"}, {}, false);
    if (!result.started) {
        error = result.error;
        return false;
    }
#else
    // The compile was started in a session of its own (spawn_detached): its
    // process group is its id, and holds everything it started.
    (void)::kill(-static_cast<pid_t>(pid), SIGTERM);
    for (int i = 0; i < 20 && process_alive(pid); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (process_alive(pid)) (void)::kill(-static_cast<pid_t>(pid), SIGKILL);
#endif
    for (int i = 0; i < 40 && process_alive(pid); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (process_alive(pid)) {
        error = "The compile (process " + std::to_string(pid) + ") did not stop.";
        return false;
    }
    return true;
}

} // namespace portablekit::app
