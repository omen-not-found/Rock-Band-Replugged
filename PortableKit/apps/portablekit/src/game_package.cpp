#include "game_package.hpp"

#include "app_home.hpp"
#include "auto_profile.hpp"
#include "corpus.hpp"
#include "kit.hpp"
#include "locked_pack.hpp"
#include "process.hpp"
#include "text_format.hpp"

#include "corpus_abi.hpp"

#include "app_paths.hpp"
#include "install/user_data.hpp"

#include <cstdlib>
#include <fstream>
#include <vector>

namespace portablekit::app {
namespace {

namespace fs = std::filesystem;

constexpr const char *kPackageFile = "package.txt";

std::string program_name() {
    std::string name = edition_profile()->get().app_name;
#if defined(_WIN32)
    name += ".exe";
#endif
    return name;
}

std::string library_name() { return "compiled" + library_extension(); }

struct Copy {
    fs::path from;
    fs::path to;
    std::uint64_t bytes{};
    bool link{};  // the same file on the disk, where the disk allows it
    bool keep{};  // never replaces what is there
};

// Every file under `from`, to the same place under `to`.
void add_tree(std::vector<Copy> &copies, const fs::path &from, const fs::path &to, bool link, bool keep) {
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(from, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec)) {
        std::error_code entry_ec;
        if (!it->is_regular_file(entry_ec)) continue;
        copies.push_back({it->path(), to / it->path().lexically_relative(from), it->file_size(entry_ec), link, keep});
    }
}

// One file, in pieces so `moved` can follow a disc image. Written under
// another name and renamed, so a copy stopped halfway never looks finished.
bool copy_one(const Copy &copy, const std::function<void(std::uint64_t)> &moved, std::string &error) {
    std::error_code ec;
    if (copy.keep && fs::exists(copy.to, ec)) return true;
    fs::create_directories(copy.to.parent_path(), ec);
    if (fs::exists(copy.to, ec) && fs::equivalent(copy.from, copy.to, ec)) return true;
    fs::path partial = copy.to;
    partial += ".part";
    fs::remove(partial, ec);
    const auto finish = [&] {
        std::error_code rename_ec;
        fs::rename(partial, copy.to, rename_ec);
        if (rename_ec) error = "Cannot write " + path_text(copy.to) + ": " + rename_ec.message() + ". Is the game running?";
        return !rename_ec;
    };
    if (copy.link) {
        fs::create_hard_link(copy.from, partial, ec);
        if (!ec) return finish();
    }
    {
        std::ifstream in(copy.from, std::ios::binary);
        if (!in) {
            error = "Cannot read " + path_text(copy.from) + ".";
            return false;
        }
        std::ofstream out(partial, std::ios::binary | std::ios::trunc);
        std::vector<char> buffer(4u << 20);
        std::uint64_t done = 0;
        while (out) {
            in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            const std::streamsize got = in.gcount();
            if (got <= 0) break;
            out.write(buffer.data(), got);
            done += static_cast<std::uint64_t>(got);
            moved(done);
        }
        out.close();
        if (!out || in.bad() || done != copy.bytes) {
            error = "Cannot write " + path_text(copy.to) + ". Is the disk full?";
            fs::remove(partial, ec);
            return false;
        }
    }
    return finish();
}

// Every copy in turn, with how much of `total` is done.
bool copy_all(const std::vector<Copy> &copies, const std::function<void(double)> &progress, std::string &error) {
    std::uint64_t total = 1;
    for (const Copy &copy : copies) total += copy.bytes;
    std::uint64_t before = 0;
    for (const Copy &copy : copies) {
        const auto moved = [&](std::uint64_t bytes) {
            progress(static_cast<double>(before + bytes) / static_cast<double>(total));
        };
        if (!copy_one(copy, moved, error)) return false;
        before += copy.bytes;
        moved(0);
    }
    return true;
}

// The folder to copy to a kit's device: the program made from what was linked
// (kit.txt's "convert"), the kit's own files, the player's disc and textures.
bool write_kit_package(const Kit &kit, const GameRecord &game, const fs::path &linked,
                       const std::function<void(double)> &progress, std::string &error) {
    const fs::path folder = package_folder();
    const fs::path program = folder / kit.text("program");
    std::error_code ec;
    fs::remove(folder / kPackageFile, ec);
    fs::create_directories(program.parent_path(), ec);
    if (ec) {
        error = "Cannot write " + path_text(program.parent_path()) + ": " + ec.message();
        return false;
    }
    // The picture the device shows: the one the locked pack brought, or the kit's.
    fs::path icon = game.data_dir / "ui" / "device_icon.jpg";
    if (!fs::is_regular_file(icon, ec)) icon = kit.folder / "icon.jpg";
    const std::vector<std::string> convert = kit.words(
        "convert", {{"linked", path_text(linked)}, {"out", path_text(program)}, {"icon", path_text(icon)},
                    {"folder", path_text(folder)}, {"home", path_text(home_directory())}, {"iso", path_text(game.iso)}});
    const auto make_program = [&] {
        if (convert.empty()) {
            fs::copy_file(linked, program, fs::copy_options::overwrite_existing, ec);
        } else {
            const fs::path log = linked.parent_path() / "build.log";
            const ProcessResult made = run_process(convert, log);
            if (!made.started || made.exit_code != 0) {
                error = made.started ? "Making the " + kit.name + " program failed; see " + path_text(log) + "." : made.error;
                return false;
            }
        }
        if (!fs::is_regular_file(program, ec)) {
            error = "Cannot write " + path_text(program) + ".";
            return false;
        }
        return true;
    };
    // A folder the program is made from and that is not left for the player:
    // then the program is made last, and one that was not finished starts over.
    const std::string staging = kit.text("staging");
    if (!staging.empty()) fs::remove_all(folder / staging, ec);
    if (staging.empty() && !make_program()) return false;
    std::vector<Copy> copies;
    const auto add = [&](const fs::path &from, const fs::path &to, bool link) {
        std::error_code size_ec;
        const std::uint64_t bytes = fs::file_size(from, size_ec);
        copies.push_back({from, to, size_ec ? 0u : bytes, link, false});
    };
    add_tree(copies, kit.folder / "files", folder, false, false);
    const fs::path game_folder = folder / kit.text("game");
    const std::string executable = kit.text("executable");
    add(game.data_dir / install::kExecutableFile,
        (executable.empty() ? game_folder : folder / executable) / install::kExecutableFile, false);
    // Beside the program, unless "convert" puts it inside.
    if (kit.text("convert").find("{iso}") == std::string::npos) add(game.iso, game_folder / "disc.iso", true);
    if (const std::string textures = kit.text("textures"); !textures.empty())
        add_tree(copies, game.data_dir / "textures", folder / textures, true, false);
    if (const std::string data = kit.text("pack_to"); !data.empty())
        add_tree(copies, game.data_dir / "ui", folder / data / "ui", false, false);
    // The kit's own pack, locked to the disc as the edition's is.
    const std::string pack = kit.text("pack");
    const double share = pack.empty() ? 1.0 : 0.6;
    if (!copy_all(copies, [&](double done) { progress(done * share); }, error)) return false;
    if (!pack.empty() &&
        !unlock_pack(kit.folder / pack, game.iso, edition_profile()->get().locked_pack_key_file,
                     folder / kit.text("pack_to"), "", error,
                     [&](const std::string &, float done) { progress(share + (1.0 - share) * done); }))
        return false;
    if (!staging.empty()) {
        if (!make_program()) return false;
        fs::remove_all(folder / staging, ec);
    }
    if (!write_key_values(folder / kPackageFile, {{"id", game.id}, {"abi", kCorpusAbi}, {"kit", kit.id}, {"build", kit.text("build")}},
                          "# Written by the recompiler when this folder was finished. The device does not need it.\n")) {
        error = "Cannot write " + path_text(folder / kPackageFile) + ".";
        return false;
    }
    return true;
}

// The package in `folder`, if its record is there and its files are.
std::optional<OwnPackage> read_package(const fs::path &folder) {
    const KeyValues values = read_key_values(folder / "game" / kPackageFile);
    if (values.empty()) return std::nullopt;
    const auto get = [&](const char *key) {
        const auto it = values.find(key);
        return it != values.end() ? it->second : std::string();
    };
    OwnPackage package;
    package.folder = folder;
    package.library = folder / "game" / library_name();
    GameRecord &game = package.game;
    game.id = get("id");
    game.disc_id = get("disc_id");
    game.title = get("title");
    game.executable_sha256 = get("executable_sha256");
    game.eboot_sha256 = get("eboot_sha256");
    game.memsize = static_cast<std::uint32_t>(std::strtoul(get("memsize").c_str(), nullptr, 10));
    game.iso = folder / "game" / "disc.iso";
    game.data_dir = folder / "game";
    std::error_code ec;
    if (game.id.empty() || get("abi") != kCorpusAbi || !fs::is_regular_file(package.library, ec) ||
        !fs::is_regular_file(game.iso, ec) || !fs::is_regular_file(game.data_dir / install::kExecutableFile, ec))
        return std::nullopt;
    return package;
}

} // namespace

fs::path package_folder() {
    if (const char *folder = std::getenv("PORTABLEKIT_PACKAGE_DIR"); folder != nullptr && *folder != '\0')
        return install::path_from_utf8(folder);
    const HandProfile *edition = edition_profile();
    if (edition == nullptr) return {};
    std::string name = edition->get().project_name;
    if (const Kit *kit = active_kit()) name += " for " + kit->text("short", kit->name);
    return portablekit::executable_directory() / name;
}

std::optional<fs::path> finished_package() {
    if (edition_profile() == nullptr) return std::nullopt;
    std::error_code ec;
    if (const Kit *kit = active_kit()) {
        const fs::path made = package_folder() / kit->text("program");
        const KeyValues values = read_key_values(package_folder() / kPackageFile);
        const auto abi = values.find("abi"), build = values.find("build");
        if (abi == values.end() || abi->second != kCorpusAbi || build == values.end() ||
            build->second != kit->text("build") || !fs::is_regular_file(made, ec)) return std::nullopt;
        return made;
    }
    const fs::path program = package_folder() / program_name();
    if (!fs::is_regular_file(program, ec) || !read_package(package_folder())) return std::nullopt;
    return program;
}

std::optional<OwnPackage> own_package() {
    if (edition_profile() == nullptr) return std::nullopt;
    return read_package(portablekit::executable_directory());
}

bool write_package(const GameRecord &game, const fs::path &library, const std::function<void(double)> &progress,
                   std::string &error) {
    const fs::path folder = package_folder();
    const fs::path own = portablekit::executable_directory();
    if (folder.empty()) {
        error = "This program does not make a game of its own.";
        return false;
    }
    if (const Kit *kit = active_kit()) return write_kit_package(*kit, game, library, progress, error);
    std::error_code ec;
    fs::create_directories(folder / "game", ec);
    fs::create_directories(folder / "userdata", ec);
    // Not finished until the record is written again, last.
    fs::remove(folder / "game" / kPackageFile, ec);

    std::vector<Copy> copies;
    const auto add = [&](const fs::path &from, const fs::path &to, bool link = false, bool keep = false) {
        std::error_code size_ec;
        const std::uint64_t bytes = fs::file_size(from, size_ec);
        copies.push_back({from, to, size_ec ? 0u : bytes, link, keep});
    };
    add(portablekit::executable_path(), folder / program_name());
    for (const auto &entry : fs::directory_iterator(own, ec)) {
        if (!entry.is_regular_file()) continue;
        const std::string name = path_text(entry.path().filename());
        const std::string extension = lower(path_text(entry.path().extension()));
        if (extension == ".dll" || name.find(".so") != std::string::npos ||
            (extension == ".txt" && (name.find("LICENSE") != std::string::npos || name.find("SOURCE") != std::string::npos)))
            add(entry.path(), folder / entry.path().filename());
    }
    add_tree(copies, own / "fonts", folder / "fonts", false, false);
    add_tree(copies, own / "ui", folder / "ui", false, false);
    for (const char *name : edition_profile()->get().package_folders) add_tree(copies, own / name, folder / name, false, false);
    add(library, folder / "game" / library_name());
    add(game.data_dir / install::kExecutableFile, folder / "game" / install::kExecutableFile);
    // The disc image and the textures are only ever read: on the same disk
    // they take no more space.
    add(game.iso, folder / "game" / "disc.iso", true);
    add_tree(copies, game.data_dir / "textures", folder / "userdata" / "textures", true, false);
    add_tree(copies, game.data_dir / "ui", folder / "userdata" / "ui", false, false);
    // What the locked pack holds for the player (locked_pack.hpp).
    add_tree(copies, game.data_dir / kPackExtras, folder, false, false);
    // What the player did before the game had a folder of its own.
    if (!fs::exists(folder / "game" / "ms0", ec))
        add_tree(copies, game.data_dir / "ms0", folder / "game" / "ms0", false, true);
    if (fs::is_regular_file(keys_file_path(), ec)) add(keys_file_path(), folder / "userdata" / "keys.txt", false, true);

    if (!copy_all(copies, progress, error)) return false;
    if (!fs::exists(folder / "userdata" / install::kSettingsFile, ec)) {
        install::SettingsEntries settings = install::read_settings_file(game.data_dir);
        settings.erase("disc_image");
        install::write_settings_file(folder / "userdata", settings);
    }
    const KeyValues values{
        {"id", game.id},
        {"disc_id", game.disc_id},
        {"title", game.title},
        {"executable_sha256", game.executable_sha256},
        {"eboot_sha256", game.eboot_sha256},
        {"memsize", std::to_string(game.memsize)},
        {"abi", kCorpusAbi},
    };
    if (!write_key_values(folder / "game" / kPackageFile, values, "# The game this folder holds. Keep this file.\n")) {
        error = "Cannot write " + path_text(folder / "game" / kPackageFile) + ".";
        return false;
    }
    return true;
}

void show_folder(const fs::path &folder) {
#if defined(_WIN32)
    (void)spawn_detached({"explorer.exe", path_text(fs::path(folder).make_preferred())}, {});
#elif defined(__APPLE__)
    (void)spawn_detached({"/usr/bin/open", path_text(folder)}, "/dev/null");
#else
    (void)spawn_detached({"xdg-open", path_text(folder)}, "/dev/null");
#endif
}

} // namespace portablekit::app
