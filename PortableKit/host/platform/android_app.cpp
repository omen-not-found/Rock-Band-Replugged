// The entry point of the Android app. SDLActivity loads libmain.so and calls
// SDL_main on a Java thread whose stack is far too small for chained AOT
// calls, and an app cannot restart itself with a larger one the way the Linux
// executable does. So the game runs on a thread of its own with the 64 MiB
// stack the other platforms give their main thread.

#include "app_paths.hpp"
#include "install/user_data.hpp"
#include "platform/android_jni.hpp"
#include "profile.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <pthread.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

int portablekit_main(int argc, char **argv);

namespace {

constexpr std::size_t kGameStackBytes = 64u * 1024u * 1024u;

struct Launch {
    int argc;
    char **argv;
    int result;
};

void *run_game(void *argument) {
    auto *launch = static_cast<Launch *>(argument);
    launch->result = portablekit_main(launch->argc, launch->argv);
    return nullptr;
}

// The APK carries what a release ships next to its executable (the fonts in
// fonts/, the pictures in ui/) as assets; bundled.txt lists them, one path a
// line. The code that reads them wants files, so they are unpacked to the
// app's storage once and found there. Those under data/ (a texture pack) go
// into the data folder instead, and never replace a file there.
std::vector<std::string> bundled_files() {
    std::vector<std::string> files{"fonts/NotoSansCJKjp-Regular.otf"};
    std::size_t length = 0;
    char *list = static_cast<char *>(SDL_LoadFile("bundled.txt", &length));
    if (list == nullptr) return files;
    std::istringstream lines(std::string(list, length));
    SDL_free(list);
    for (std::string line; std::getline(lines, line);)
        if (!line.empty() && line.find("..") == std::string::npos) files.push_back(line);
    return files;
}

void unpack_bundled_files() {
    const char *storage = SDL_GetAndroidInternalStoragePath();
    if (storage == nullptr) return;
    const std::filesystem::path root = std::filesystem::path(storage) / "bundled";
    std::error_code ec;
    for (const std::string &asset : bundled_files()) {
        const bool player_data = asset.starts_with("data/");
        const std::filesystem::path target =
            player_data ? portablekit::install::user_data_directory() / asset.substr(5) : root / asset;
        if (player_data && std::filesystem::exists(target, ec)) continue;
        std::filesystem::create_directories(target.parent_path(), ec);
        SDL_IOStream *stream = SDL_IOFromFile(asset.c_str(), "rb");
        if (stream == nullptr) continue;
        const Sint64 size = SDL_GetIOSize(stream);
        if (size > 0 && std::filesystem::file_size(target, ec) == static_cast<std::uintmax_t>(size)) {
            SDL_CloseIO(stream);
            continue;
        }
        // In pieces: one file may be hundreds of megabytes (textures.astc).
        const std::filesystem::path partial = target.string() + ".partial";
        bool whole = false;
        {
            std::ofstream out(partial, std::ios::binary | std::ios::trunc);
            std::vector<char> piece(1u << 20u);
            std::size_t got = 0;
            while (out && (got = SDL_ReadIO(stream, piece.data(), piece.size())) > 0)
                out.write(piece.data(), static_cast<std::streamsize>(got));
            out.flush();
            whole = static_cast<bool>(out) && SDL_GetIOStatus(stream) == SDL_IO_STATUS_EOF;
        }
        SDL_CloseIO(stream);
        if (!whole) {
            std::cout << "[android] could not unpack " << asset << " (is the storage full?)\n";
            std::filesystem::remove(partial, ec);
            continue;
        }
        std::filesystem::rename(partial, target, ec);
    }
    portablekit::set_bundled_resource_directory(root);
}

// A folder named "data" in the app's own folder on the shared storage,
// Android/data/<application id>/files, is the data folder instead of the
// internal one, which only the app can reach: it can be prepared on a
// computer over USB with everything in it (the disc image and the executable,
// ms0 with saves and add-ons, textures), and taken back the same way.
void use_shared_data_folder() {
    const std::string name = std::string(portablekit::game().env_prefix) + "_DATA_DIR";
    if (std::getenv(name.c_str()) != nullptr) return;
    const char *shared = SDL_GetAndroidExternalStoragePath();  // makes the folder it names
    if (shared == nullptr) return;
    std::error_code ec;
    const std::string folder = std::string(shared) + "/data";
    if (!std::filesystem::is_directory(folder, ec)) return;
    setenv(name.c_str(), folder.c_str(), 1);
}

// NAME=value lines set as environment variables, as on the Switch: the APK's
// own environment.txt, then one in the data folder, which wins. An app has no
// other way to be given <prefix>_PERF=log and the like.
void read_environment(const std::filesystem::path &path) {
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        const std::size_t equals = line.find('=');
        if (line.empty() || line[0] == '#' || equals == std::string::npos || equals == 0u) continue;
        setenv(line.substr(0, equals).c_str(), line.c_str() + equals + 1u, 1);
        std::cout << "[android] " << path.filename().string() << ": " << line << "\n";
    }
}

// Beside the player's data, wherever that is.
std::string log_folder() {
    if (const char *shared = portablekit::env("DATA_DIR"); shared != nullptr && *shared != '\0') return shared;
    const char *internal = SDL_GetAndroidInternalStoragePath();
    return internal != nullptr ? internal : "";
}

// An app has no terminal: what the program prints goes to <app_name>.log in
// its data folder, where `adb shell run-as` and the menu's Save the log
// reach it; the one before is kept as <app_name>-previous.log.
void redirect_output() {
    const std::string storage = log_folder();
    if (storage.empty()) return;
    const std::string log = storage + "/" + portablekit::game().app_name + ".log";
    // The previous run's log survives one start, for reporting a crash.
    std::rename(log.c_str(),
                (storage + "/" + portablekit::game().app_name + "-previous.log").c_str());
    if (std::freopen(log.c_str(), "w", stdout) != nullptr) std::setvbuf(stdout, nullptr, _IOLBF, 0);
    if (std::freopen(log.c_str(), "a", stderr) != nullptr) std::setvbuf(stderr, nullptr, _IONBF, 0);
}

} // namespace

int main(int argc, char *argv[]) {
    use_shared_data_folder();
    redirect_output();
    if (const char *folder = portablekit::env("DATA_DIR")) std::cout << "[android] the data folder is " << folder << std::endl;
    // Back opens the in-game menu instead of leaving the app.
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    unpack_bundled_files();
    if (const char *internal = SDL_GetAndroidInternalStoragePath(); internal != nullptr)
        read_environment(std::filesystem::path(internal) / "bundled" / "environment.txt");
    read_environment(portablekit::install::user_data_directory() / "environment.txt");
    // The disc image stays in the app and is read there; it is not in
    // bundled.txt, so it is not unpacked.
    if (SDL_IOStream *disc = SDL_IOFromFile("disc.iso", "rb"); disc != nullptr) {
        SDL_CloseIO(disc);
        portablekit::set_bundled_disc_image(portablekit::android::package_file());
        std::cout << "[android] the disc image is inside " << portablekit::bundled_disc_image().string() << std::endl;
    }
    Launch launch{argc, argv, 1};
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, kGameStackBytes);
    pthread_t thread;
    if (pthread_create(&thread, &attributes, run_game, &launch) != 0) {
        std::fprintf(stderr, "%s: cannot start the game thread with a %zu MiB stack\n", portablekit::game().project_name,
                     kGameStackBytes >> 20);
        pthread_attr_destroy(&attributes);
        return 1;
    }
    pthread_attr_destroy(&attributes);
    pthread_join(thread, nullptr);
    std::fflush(stdout);
    return launch.result;
}
