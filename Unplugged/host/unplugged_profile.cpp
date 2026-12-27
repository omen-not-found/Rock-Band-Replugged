// Rock Band Unplugged (ULUS10418), the US UMD release.
//
// A profile of constants only, read off the player's own disc. The disc
// carries no usable BOOT.BIN (it is all zeros), so the executable is the
// player's own decrypted EBOOT.BIN, placed in the game directory as EBOOT.ELF.
// No key is needed or kept here.

#include "profile.hpp"

#include "input/bindings.hpp"
#include "menu_pointer.hpp"
#include "hidden_marks.hpp"
#include "touch_lanes.hpp"
#include "tall_screen.hpp"
#include "my_songs.hpp"
#include "font_metrics.hpp"
#include "music_video.hpp"

#include "psprecomp/runtime.hpp"

#include <algorithm>
#include <atomic>
#include <iostream>
#include <array>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace portablekit {
namespace {

// The folders the game writes, as its save-data calls name them: SETTING.SAV
// (settings and progress) and BAND.SAV (the player's band), in a folder named
// after the band's ID (ULUS10418B24CB807 on a real PSP).
constexpr SaveFolder kSaveFolders[] = {
    {"ULUS10418S0000000", "Settings and progress", true},
    {"ULUS10418B*", "Band", true},
};

// A rhythm game, played on the keyboard's home row: the four note lanes
// (D-pad left, D-pad up, triangle, circle on the PSP, as the game's own
// controls tutorial shows them) on D F J K, as rhythm games on a keyboard
// usually are. The framework's defaults put them on two arrows and both mouse
// buttons. The arrow keys stay as second keys; the stick and camera keys that
// would share D, J and K are cleared (the game moves through its menus with
// the D-pad). A player's own bindings in settings.ini win.
// The keyboard of the releases up to 15 December 2026 (Backspace first on
// ○, so the rightmost lane showed BACK; no keys for L and R), so a player
// who never changed it gets the new one.
void previous_keyboard_defaults(input::Bindings &bindings, bool &mouse) {
    using input::Action;
    using input::key;
    constexpr std::uint16_t D = 7, F = 9, J = 13, K = 14, P = 19, Left = 80, Up = 82, Space = 44, Return = 40,
                            Backspace = 42, Tab = 43;
    const auto set = [&](Action action, input::Binding first, input::Binding second = input::kNone,
                         input::Binding third = input::kNone) {
        bindings[static_cast<std::size_t>(action)] = {first, second, third};
    };
    set(Action::Left, key(D), key(Left));
    set(Action::Up, key(F), key(Up));
    set(Action::Triangle, key(J));
    for (const Action unused : {Action::StickLeft, Action::StickRight,
                                Action::CameraUp, Action::CameraLeft, Action::CameraDown, Action::CameraRight})
        set(unused, input::kNone);
    // The mouse for the menus: left click confirms (cross), right click goes
    // back (circle), the middle button is START, and the wheel moves up and
    // down the lists (through the stick, which the menus follow too). The
    // first key of each is the one the game's prompts show.
    set(Action::Cross, key(Return), key(Space), input::mouse_button(1));
    set(Action::Circle, key(Backspace), key(K), input::mouse_button(3));
    set(Action::Start, key(P), input::mouse_button(2));
    set(Action::Select, key(Tab));
    set(Action::StickUp, input::mouse_button(input::kMouseWheelUp));
    set(Action::StickDown, input::mouse_button(input::kMouseWheelDown));
    mouse = true;
}

// The keyboard as PC games have it: Enter or Space confirms, P pauses, and the four
// lanes on D F J K (the arrows also work in the menus), S and L switch
// lanes (L and R). K is the game's ○, so it is the key the prompts show for
// it, in the lanes and in the menus; Backspace goes back too.
void keyboard_defaults(input::Bindings &bindings, bool &mouse) {
    using input::Action;
    using input::key;
    constexpr std::uint16_t D = 7, F = 9, J = 13, K = 14, P = 19, Left = 80, Up = 82, Space = 44, Return = 40,
                            Backspace = 42, Tab = 43, S = 22, L = 15;
    const auto set = [&](Action action, input::Binding first, input::Binding second = input::kNone,
                         input::Binding third = input::kNone) {
        bindings[static_cast<std::size_t>(action)] = {first, second, third};
    };
    set(Action::Left, key(D), key(Left));
    set(Action::Up, key(F), key(Up));
    set(Action::Triangle, key(J));
    for (const Action unused : {Action::StickLeft, Action::StickRight,
                                Action::CameraUp, Action::CameraLeft, Action::CameraDown, Action::CameraRight})
        set(unused, input::kNone);
    // The mouse for the menus: left click confirms (cross), right click goes
    // back (circle), the middle button is START, and the wheel moves up and
    // down the lists (through the stick, which the menus follow too). The
    // first key of each is the one the game's prompts show.
    set(Action::Cross, key(Return), key(Space), input::mouse_button(1));
    set(Action::Circle, key(K), key(Backspace), input::mouse_button(3));
    set(Action::L, key(S));
    set(Action::R, key(L));
    set(Action::Start, key(P), input::mouse_button(2));
    set(Action::Select, key(Tab));
    set(Action::StickUp, input::mouse_button(input::kMouseWheelUp));
    set(Action::StickDown, input::mouse_button(input::kMouseWheelDown));
    mouse = true;
}

// A path as UTF-8; path::string() throws on Windows for names outside the ANSI code page.
std::string utf8(const std::filesystem::path &p) {
    const std::u8string u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

std::string upper(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return text;
}

// Songs added on the memory stick (official DLC, and custom songs made like
// it) live in ms0:PSP/GAME/ULUS10418/MUSIC/<SONG>/: <SONG>.ATM holds the song
// as five ATRAC3 tracks, which the game streams from that one file and starts
// in this order (traced: atracIDs 0-4 right after it opens the file), and
// <SONG>_PREVIEW.AT3 the song list's preview. Audio files of the same names
// in that folder play instead, at full quality: drums, bass, guitar, vocals,
// backing (everything no player plays) and preview, as .flac, .ogg, .opus,
// .mp3, .m4a or .wav. They must line up with the game's tracks sample for
// sample: the same lead-in and length (Pocket Encore writes them so). A song
// without them plays as it always has, here and on a PSP or PPSSPP.
// UNPLUGGED_TRACE_MUSIC_VIDEO: the files the game opens in MUSIC.
// A built song's chart opened on its own: the song is about to play, and its
// video is made ready before the band's intro (music_video::song_loading).
// The game puts the PSP's "Rock Band Unplugged" logo on screen at launch,
// while it loads: a 480x272 picture (32-bit, 512 pixels a row) inside the
// executable, shown before anything is drawn. The port's own title replaces
// that logo, so the picture is made black. <prefix>_BOOT_LOGO=1 keeps it.
constexpr std::uint32_t kBootLogo = 0x088044f0u;
constexpr std::uint32_t kBootLogoBytes = 512u * 272u * 4u;

void patch_loaded_image(psprecomp::Runtime &runtime, const psprecomp::Elf32Image &) {
    ::unplugged::touch_game_memory(runtime.memory());
    if (portablekit::env_set("BOOT_LOGO")) return;
    auto &memory = runtime.memory();
    // Only the picture this edition is known to have: its first row starts black
    // and its middle holds the white of the logo.
    if (memory.load32(kBootLogo) != 0xff000000u && memory.load32(kBootLogo) != 0u) return;
    for (std::uint32_t at = 0u; at < kBootLogoBytes; at += 4u) memory.store32(kBootLogo + at, 0xff000000u);
}

void file_opened(const portablekit::OpenedFile &file) {
    ::unplugged::font_metrics::file_opened(file);
    const std::filesystem::path &path = file.host_path;
    if (path.empty() || upper(utf8(path.parent_path().parent_path().filename())) != "MUSIC") return;
    static const bool trace = portablekit::env("TRACE_MUSIC_VIDEO") != nullptr;
    if (trace) std::cout << "[video] opened " << utf8(path.parent_path().filename()) << "/" << utf8(path.filename()) << std::endl;
    if (upper(utf8(path.filename())) == "BEATMATCH.STR.EDAT") ::unplugged::music_video::song_loading(path.parent_path());
}

// A song is playing. A song's stems are tracks started one after another
// from one file; so is the menus' music, the first such file after launch.
// A song ends when a track starts from another file.
std::atomic<bool> g_in_song{false};
std::string g_menu_file, g_song_file;  // the emulation thread's

void note_track(const AtracTrackStart &track) {
    static const bool trace = portablekit::env_set("TRACE_SONG_STATE");
    if (track.since_open >= 2u) {
        if (g_menu_file.empty()) g_menu_file = track.opened_path;
        else if (track.opened_path != g_menu_file) {
            g_song_file = track.opened_path;
            g_in_song = true;
        }
    } else if (track.opened_path != g_song_file) {
        g_in_song = false;
    }
    if (trace)
        std::cout << "[song] track " << track.since_open << " of " << track.opened_path << (g_in_song ? ": in a song" : "")
                  << std::endl;
}

// K is the game's circle: a lane while playing, Back in the menus, where the
// prompts name Backspace when it is one of the keys bound to it.
std::size_t prompt_key_slot(input::Action action, const input::Slots &bound) {
    if (action != input::Action::Circle || g_in_song.load()) return 0u;
    constexpr std::uint16_t Backspace = 42;
    for (std::size_t i = 0; i < bound.size(); ++i)
        if (bound[i] == input::key(Backspace)) return i;
    return 0u;
}

std::filesystem::path external_song_audio(const AtracTrackStart &track) {
    note_track(track);
    static constexpr std::array<std::array<const char *, 2>, 5> kStems = {{
        {"drums", nullptr}, {"bass", "bass_guitar"}, {"guitar", "lead_guitar"}, {"vocals", nullptr}, {"backing", "fill"}}};
    static constexpr std::array<const char *, 2> kPreview = {"preview", nullptr};
    if (track.opened_host_path.empty()) {  // from the disc
        ::unplugged::music_video::other_audio();
        return {};
    }
    const std::filesystem::path folder = track.opened_host_path.parent_path();
    if (upper(utf8(folder.parent_path().filename())) != "MUSIC") {
        ::unplugged::music_video::other_audio();
        return {};
    }
    const std::string song = upper(utf8(folder.filename()));
    const std::string file = upper(utf8(track.opened_host_path.filename()));
    const std::array<const char *, 2> *names = nullptr;
    if (file == song + ".ATM" && track.since_open >= 1u && track.since_open <= kStems.size()) {
        names = &kStems[track.since_open - 1u];
        if (track.since_open == 1u) ::unplugged::music_video::song_started(folder);
    }
    else if (file == song + "_PREVIEW.AT3" && track.since_open == 1u)
        names = &kPreview;
    else
        return {};
    std::error_code ec;
    for (const char *name : *names) {
        if (name == nullptr) continue;
        for (const char *extension : {".flac", ".ogg", ".opus", ".mp3", ".m4a", ".wav"}) {
            const std::filesystem::path candidate = folder / (std::string(name) + extension);
            if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
        }
    }
    return {};
}

// The Music Store, served from the memory stick: the game asks Harmonix's
// long-gone metadata server for its catalog
// (https://ps3-meta.rockband.com/rb-psp/RBU1_02_NA/JUKEBOX.STR, traced), and
// the file of that path under ms0:PSP/GAME/ULUS10418/STORE answers instead.
// Anything else, or a missing file, is a 404.
[[maybe_unused]] std::filesystem::path store_file(std::string_view url) {
    for (const std::string_view host : {"https://ps3-meta.rockband.com/rb-psp/", "https://origin-ps3-meta.rockband.com/rb-psp/"}) {
        if (!url.starts_with(host)) continue;
        const std::string_view rest = url.substr(host.size());
        if (rest.empty() || rest.find("..") != std::string_view::npos || rest.find('?') != std::string_view::npos)
            return {};
        return std::filesystem::path("PSP/GAME/ULUS10418/STORE") / std::filesystem::path(std::string(rest));
    }
    return {};
}

} // namespace

constexpr MenuTheme kMenuTheme{
    .backdrop = 0x05090cb4u,
    .panel = 0x0b1116f5u,
    .panel_edge = 0x7f9aa3ffu,
    .row_hover = 0x10808030u,
    .row_focus = 0x5a5c0ae6u,
    .accent = 0xe2d03cffu,
    .accent_bright = 0xfff6c0ffu,
    .text = 0xecf0f2ffu,
    .text_dim = 0x8fa3abffu,
    .text_disabled = 0x4d5d64ffu,
    .track = 0xffffff26u,
    .panel_image = "menu_panel.png",
    .panel_image_opacity = 1.0f,
    .header_image = "menu_header.png",
};

constexpr const char *kRecompilerArguments[] = {"--entries", "analyzed"};
constexpr const char *kPackageFolders[] = {"song-tools"};

const GameProfile &game() {
    static const GameProfile profile{
        .app_name = "Rockband_Replugged",
        .project_name = "Rock Band Replugged",
        .env_prefix = "UNPLUGGED",
        .data_organization = "Unplugged",
        .data_application = "Unplugged",
        .disc_id = "ULUS10418",
        .disc_id_display = "ULUS-10418",
        .game_title = "Rock Band Unplugged",
        .executable_path_on_disc = "PSP_GAME/SYSDIR/EBOOT.BIN",
        .param_sfo_path_on_disc = "PSP_GAME/PARAM.SFO",
        .release_name = "the US release",
        .encrypted_executable_sha256 = "35677b76b9000dd0f002c73c9b3e6e14b0f1518aadad8e2de376822c4eba54aa",
        .executable_sha256 = "f79c3dd1957fa4021fd96a55455e116e07e091fc9afe375e1f00401ffd22394b",
        .decryption_tag = 0xC0CB167Cu,
        .decryption_key = {},
        // As the port's own build generates the game's code (docs/BUILDER.md).
        .recompiler_arguments = kRecompilerArguments,
        // The texture pack, published locked to the disc (docs/BUILDER.md).
        .locked_pack = "Rockband_Replugged_HD.pack",
        .locked_pack_key_file = "PSP_GAME/USRDIR/STREAMS/ROCKERMAKER.STR",
        .locked_pack_name = "HD textures",
        // What My Songs makes songs with (tools/make_song_tools.py).
        .package_folders = kPackageFolders,
        // Single PT_LOAD at 0x08804000, 0x448F44 bytes in memory.
        .load_base = 0x08804000u,
        .guest_ram_bytes = 32u * 1024u * 1024u,
        .boot_path = "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN",
        .overlay_slots = {},
        .save_game_name = "ULUS10418",
        .save_folders = kSaveFolders,
        // The only name the game asks for is the band's.
        .player_name_label = "Band name",
        .adhoc_product_code = "ULUS10418",
        // Off until the PSN store calls (sceNpCommerce2) are answered: with
        // only the catalog served, the game loops in them and hangs.
        // MUSIC_STORE_NOTES.md has where this stands.
        .http_local_file = nullptr,
        // The Music Store's servers are gone: picking it opens My Songs
        // (my_songs.hpp), where the player adds songs of their own. The game
        // then says there is no connection; confirm closes that message and
        // brings the main menu back, the song list reloaded on the way.
        .network_stand_in = &unplugged::show_my_songs,
        .network_stand_in_confirm_after = 45u,
        .keyboard_defaults = &keyboard_defaults,
        .previous_keyboard_defaults = &previous_keyboard_defaults,
        .prompt_key_slot = &prompt_key_slot,
        // The highlighted line of the game's menus follows the mouse, and a
        // click picks the line under it (menu_pointer.hpp).
        .pointer_menus = &::unplugged::menu_pointer(),
        // No ad hoc play, no camera: the port's menu leaves out those rows.
        .menu_network = false,
        .menu_camera = false,
        // A rhythm game must follow real time: no "Game speed".
        .menu_game_speed = false,
        // The port's menu in the game's look: navy, a teal wave header like
        // its category rows, olive selection like its song list.
        .menu_theme = &kMenuTheme,
        .menu_text_scale = 1.3f,
        // The "TM" beside the logo on the title and the main menu (hidden_marks.hpp).
        .hide_draw = &::unplugged::hide_draw,
        .menu_shown = &::unplugged::menu_shown,
        .touch_low_pad = true,
        .touch_play = &::unplugged::touch_lanes(),
        .tall_picture = &::unplugged::tall_picture,
        .shift_draw = &::unplugged::shift_draw,
        .interface_is_unlit = true,
        // The menu in the game's look: a geometric sans like its menus, and its
        // rock heading style for titles (both OFL, in assets/fonts).
        .ui_font = "fonts/Poppins-SemiBold.ttf",
        .ui_title_font = "fonts/NewRocker-Regular.ttf",
        // The game flips every vblank (its perf line reads "game 59.9"), so 60
        // is its own rate: interpolation must only start above it.
        .patch_loaded_image = &patch_loaded_image,
        .frame_vblanks = 1u,
        // Nothing of the game reads its picture back (every read of video
        // memory traced through menus, a song and its pause).
        .frame_write_back = false,
        // In songs the game queues ~2.5 lists a frame and never syncs before
        // the flip, so drawing them beside its code takes them off its frame.
        .ge_thread = true,
        // The company logos at launch run ahead of real time (menu_pointer.hpp).
        .fast_forward = &::unplugged::startup_fast_forward,
        .sound_muted = &::unplugged::startup_muted,
        // A US console: English, cross confirms.
        .system_language = 1u,
        .confirm_button = 1u,
        // Custom songs' own audio files, in place of their ATRAC tracks.
        .atrac_external_audio = &external_song_audio,
        .atrac_external_audio_progress = &::unplugged::music_video::audio_progress,
        .file_opened = &file_opened,
        .hide_file = &unplugged::song_hidden,
        .underlay_instead = &::unplugged::music_video::underlay_instead,
    };
    return profile;
}

} // namespace portablekit
