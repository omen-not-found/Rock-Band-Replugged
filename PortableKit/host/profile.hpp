#pragma once

// What the framework has to ask a game rather than assume about it.
//
// Everything under host/ is meant to work for any PSP title. Wherever it used
// to name Monster Hunter Portable 3rd, its disc, its memory layout or its save
// folders, it now reads one of these fields instead. A port supplies exactly
// one definition of portablekit::game() and the framework links against it.
//
// The rule for what belongs here: a value the framework needs but cannot
// derive from the executable it was given. Anything the ELF already says (its
// entry point, its segments, its imports) is read from the ELF, not declared.

#include "input/bindings.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>
#include <string_view>

namespace psprecomp {
class Elf32Image;
class Runtime;
} // namespace psprecomp

namespace portablekit {

class HleRegistrar;

// A draw the renderer asks GameProfile::underlay_before about.
struct UnderlayPoint {
    bool through{};        // screen-space vertices
    bool clear_mode{};     // a GE clear
    std::uint32_t clear_flags{};  // CLEARMODE bits 8..10: color, alpha/stencil, depth
    bool after_3d{};       // transformed geometry was drawn earlier this frame
    std::uint32_t target{};   // the framebuffer it draws into
    std::uint32_t texture{};  // the texture it samples; 0 without one
};

// A music track the game hands to sceAtrac (SetData and its variants), as
// GameProfile::atrac_external_audio is told about it.
// A file the game just opened.
struct OpenedFile {
    std::string_view guest_path;         // as the game named it, with its device
    std::filesystem::path host_path;     // on the memory stick: the host file; empty otherwise
    std::uint32_t fd{};                  // its descriptor
};

struct AtracTrackStart {
    std::uint32_t id{};           // the atracID it is given
    std::uint32_t file_size{};    // the size its WAVE header states
    std::uint32_t channels{};     // its own channels
    // The last file the game opened before it, as the game named it, and that
    // file on the host when it is on the memory stick (empty for the disc).
    std::string opened_path;
    std::filesystem::path opened_host_path;
    // Tracks handed over since that file was opened, this one included: 1 for
    // the first. A game that streams several tracks from one file starts them
    // in a fixed order.
    std::uint32_t since_open{};
};

namespace gpu::interpolation {
struct CutThresholds;
}

// One save folder on the memory stick, as the game names it.
struct SaveFolder {
    const char *name;        // SAVEDATA_DIRECTORY, e.g. "ULJM05800QST"
    const char *description; // shown in the save screen, e.g. "Downloaded quests"
    bool exported;           // included when the player exports or backs up
};

// A choice of what LT/RT (L2/R2) press past the trigger point, beside the
// framework's own: L and R, like the shoulders.
struct TriggerProfile {
    const char *key;     // settings.ini and <prefix>_PAD_TRIGGERS, e.g. "bows"
    const char *label;   // the menu, e.g. "Bows (R / △)"
    std::uint32_t left;  // the PSP buttons L2 presses, as SceCtrlButtons bits
    std::uint32_t right; // and R2
};

// A game played by tilting its world (LocoRoco tilts with L and R): what the
// device's roll presses when the player turns tilt controls on
// (input/tilt.hpp, input/motion.hpp).
struct TiltControls {
    std::uint32_t left;  // the PSP buttons held to tilt left, as SceCtrlButtons bits
    std::uint32_t right; // and right
    // True when the game eases its tilt towards the held side, so pressing
    // a button part of the time tilts it part of the way: the roll between
    // the dead zone and a full tilt then presses for that share of frames.
    // False: past the dead zone the button is simply held.
    bool proportional;
    // What the menu adds about the game's own controls, a whole sentence.
    const char *note;
};

// Another release of the game than the one a port supports, and what the
// installer tells a player who hands it that one.
struct OtherRelease {
    const char *disc_id; // DISC_ID in its PARAM.SFO, e.g. "ULJM05800"
    const char *note;    // a whole sentence, e.g. "This is the original PSP release of the game, ..."
};

// Where a game keeps the atlas of glyphs it has drawn, so that changing the
// font while it runs can make it draw them again. Read off the game's own
// text code; every number is the game's.
struct GlyphCacheLayout {
    // Return address of the game's call to sceFontGetCharGlyphImage, and the
    // register that holds the atlas object there (17 is s1).
    std::uint32_t caller;
    std::uint32_t object_register;
    // Offsets in that object: the cell width and height (u8 each), the
    // number of cells in the whole atlas (u16), and the table from character
    // code to cell (u16 each, 0xFFFF meaning not drawn yet).
    std::uint32_t cell_width_offset;
    std::uint32_t cell_height_offset;
    std::uint32_t cell_count_offset;
    std::uint32_t code_to_cell_offset;
    std::uint32_t code_to_cell_entries;
    // Pages of 256x256 the atlas spans, and the extra rows between cell rows;
    // with the cell size, what the cell count must be for the object to be
    // the one expected.
    std::uint32_t atlas_pages;
    std::uint32_t row_gap;
};

// A driver for the game's own camera. Every member may be null; the framework
// reads camera/camera_driver.hpp's defaults for those.
struct CameraDriver {
    // Once per game frame, at the flip (never per interpolated present).
    void (*frame)(psprecomp::Runtime &) = nullptr;
    // The port is driving the camera right now, so the game must not also act
    // on the second stick: its own turn would fight the driver's.
    bool (*driving)() = nullptr;
    // The game is aiming under the driver: the second stick goes to the game
    // stretched to full length, so the game's aim code steps and the driver
    // sizes each step.
    bool (*aim_boost)() = nullptr;
    // While aiming with the mouse, the direction (-1..1 each axis) the second
    // stick should show the game this sample. False: the mouse has not moved.
    bool (*mouse_aim)(float &x, float &y) = nullptr;
    // Where the port does not drive the camera, the mouse can only switch the
    // game's own turn: -1 or +1 while it moves left or right, 0 otherwise.
    int (*mouse_stock_turn)() = nullptr;
    // Full-deflection speed of the current camera, in degrees a second. Null:
    // the Camera speed setting.
    float (*degrees_per_second)() = nullptr;
};

// One edition of the game a profile covers beside the one its own fields
// describe: another executable of the same disc id, such as the release with
// a fan patch applied (FUComplete on Monster Hunter Portable 2nd G) or a
// translation. Each is known by its executable's hash, runs its own corpus
// (a port builds it from generated-variants/<key>/), and shares the saves.
// A small textured draw, where it landed on the PSP's 480x272 screen.
struct ScreenDraw {
    std::uint32_t texture_address;
    std::uint16_t texture_width;
    std::uint16_t texture_height;
    // The first vertex's colour, or the material colour for a draw whose
    // vertices have none (ABGR, as the GE holds it).
    std::uint32_t color;
    std::uint32_t vertices;
    float x0, y0, x1, y1;
    // The part of the texture it shows, as its vertices give it.
    float u0, v0, u1, v1;
};

// The mouse over the game's picture, read once per pad sample.
struct PointerReading {
    // The pointer is shown over the game's picture and the game has input.
    // It hides after a moment without moving (keyboard and pad play).
    bool over_picture;
    // It moved since the last reading.
    bool moved;
    // Where, on the PSP's 480x272 screen.
    float x, y;
    // The left button went down since the last reading, or is down.
    bool left_pressed;
    bool left_held;
    // Game frames presented so far, to time presses by.
    std::uint64_t frame;
};

// For a game whose menus the mouse can point at: the game draws them, so
// only it can tell its menu lines from the rest of a screen and which line
// is chosen. The framework reports the draws and the pointer and presses the
// buttons the game asks for.
struct PointerMenus {
    // Textured draws of at most this many vertices are reported.
    std::uint32_t max_vertices = 6u;
    // Every such draw, on the thread that draws (the GE thread with
    // ge_thread on).
    void (*draw)(const ScreenDraw &) = nullptr;
    // At each flip, on that same thread: the frame's draws are all in.
    void (*frame_drawn)() = nullptr;
    // Once per pad sample, on the thread that pumps window events: the PSP
    // buttons to press for the player now (SceCtrlButtons bits). `hide`
    // gets the buttons the player's own input must not press now, such as
    // the click the game turned into a move.
    std::uint32_t (*pointer)(const PointerReading &, std::uint32_t &hide) = nullptr;
};

// Touching the game itself instead of a pad drawn over it
// (input/touch_play.hpp). Points are on the PSP's 480x272 screen, and beyond
// it in the bars beside the picture. Called on the thread that pumps events.
struct TouchPlay {
    // The setting's name in the port's menu, and what it says.
    const char *option;
    const char *description;
    bool (*playing)();
    // (x below -100000: a tall screen's part without any picture)
    std::uint32_t (*held)(float x, float y);
    bool (*tapped)(float x, float y, std::uint32_t &press);
};

// A part of the finished picture and where it goes on a screen held upright.
struct PicturePiece {
    // The part, on the PSP's 480x272 screen. One without a size draws nothing
    // of the picture: it is a button, and a finger on it lands at that point.
    float x0, y0, x1, y1;
    // Its place, in pixels of the area it was asked for. Two parts of the
    // picture must not overlap; a button may lie over one.
    float left, top, right, bottom;
    // A finger here lands on the picture (TouchPlay).
    bool touch;
    enum class Symbol { None, Left, Right, Pause } symbol;
};

struct ProfileVariant {
    const char *key;  // "fuc-1.4": its corpus's name; lower case, digits, '-' and '_'
    const char *name; // "FUComplete 1.4", for the player
    // SHA-256 of EBOOT.BIN on the disc when it is encrypted (the installer
    // decrypts it with the profile's key), or null when this edition's
    // EBOOT.BIN is the plain executable already.
    const char *encrypted_executable_sha256 = nullptr;
    const char *executable_sha256 = nullptr;
    // What this edition does differently; null or empty: the profile's own.
    void (*register_extra_hle)(HleRegistrar &) = nullptr;
    void (*patch_loaded_image)(psprecomp::Runtime &, const psprecomp::Elf32Image &) = nullptr;
    std::span<const std::uint32_t> overlay_slots = {};
};

// The colours and art of the port's own menu, for a game whose look is not
// the framework's dark brown and gold. Colours are 0xRRGGBBAA.
struct MenuTheme {
    std::uint32_t backdrop = 0x0c0805aau;      // over the game behind the menu
    std::uint32_t panel = 0x1e150ff6u;         // the panel; also the ink on accent fills
    std::uint32_t panel_edge = 0x8f5d24ffu;    // the panel's border, rules, scroll bars
    std::uint32_t row_hover = 0xe9c77a1cu;
    std::uint32_t row_focus = 0xd9a64b40u;     // the selected row
    std::uint32_t accent = 0xd9a64bffu;        // marks, switches, sliders, the tab underline
    std::uint32_t accent_bright = 0xfbe6a6ffu; // the title, values being changed
    std::uint32_t text = 0xf6dcaeffu;
    std::uint32_t text_dim = 0xb39a7cffu;
    std::uint32_t text_disabled = 0x786756ffu;
    std::uint32_t track = 0xfff0d224u;         // a switch or slider's empty track
    // Art in the program's ui folder, or null: panel_image is tiled over the
    // panel, faintly, over its colour; header_image is stretched as a strip
    // along the panel's top edge, behind the title.
    const char *panel_image = nullptr;
    float panel_image_opacity = 0.15f;
    const char *header_image = nullptr;
};

struct GameProfile {
    // --- What the port is called -------------------------------------------
    const char *app_name;          // the executable: "MHP3rdNative"
    const char *project_name;      // what the player sees: "Yakumo"
    // Environment variables are read as "<env_prefix>_NAME", so every port has
    // its own set and two of them can run side by side without sharing state.
    const char *env_prefix;        // "MHP3RD"
    const char *data_organization; // SDL_GetPrefPath organization
    const char *data_application;  // SDL_GetPrefPath application

    // --- The one release the installer accepts -----------------------------
    const char *disc_id;                 // DISC_ID in PSP_GAME/PARAM.SFO
    const char *disc_id_display;         // the same, as it is printed
    const char *game_title;
    const char *executable_path_on_disc; // "PSP_GAME/SYSDIR/EBOOT.BIN"
    const char *param_sfo_path_on_disc;  // "PSP_GAME/PARAM.SFO"
    // Which release that is, as the installer names it when it is handed
    // another one: "the Japanese release". Null: it is named by disc id alone.
    const char *release_name = nullptr;
    // Releases a player may mistake for it. The installer says the note of
    // the one it was handed, instead of "Other releases and regions are not
    // supported."
    std::span<const OtherRelease> other_releases = {};
    // SHA-256 of the encrypted executable on the disc, and of the executable
    // the recompiled code was generated from. The installer checks both.
    const char *encrypted_executable_sha256;
    const char *executable_sha256;
    // The "~PSP" header's tag at offset 0xD0 and the key it selects. The
    // framework knows the header layout; only the key is per-release.
    std::uint32_t decryption_tag;
    std::array<std::uint8_t, 16> decryption_key;
    // For a tag that selects the older header layout, the 0x90-byte table it
    // selects instead of a 16-byte key, as the published tables give it
    // (already scrambled). Empty: the tag selects decryption_key.
    std::span<const std::uint8_t> decryption_key_table = {};
    // Other editions of the same disc (see ProfileVariant). Empty: only the
    // executable above is known.
    std::span<const ProfileVariant> variants = {};
    // An unencrypted executable that is none of the known ones (a patch in a
    // version nobody listed yet): true installs and runs it under the
    // interpreter, with a warning; false refuses it at setup.
    bool run_unknown_executables = false;
    // Options a program that recompiles the game on the player's machine
    // (apps/portablekit) passes to psp_recomp after "--auto <folder>", so its
    // code is generated as the port's own build generated it, e.g.
    // {"--entries", "analyzed"}. Empty: the recompiler's defaults.
    std::span<const char *const> recompiler_arguments = {};
    // The port's own files (redrawn textures, say) that its program carries
    // locked to the disc (apps/portablekit/src/locked_pack.hpp): the archive's
    // name beside the program, and the disc file whose bytes make its key.
    // Null: no locked pack.
    const char *locked_pack = nullptr;
    const char *locked_pack_key_file = nullptr;
    // What the player calls it, for the edition's window: "HD textures".
    const char *locked_pack_name = nullptr;
    // Folders beside the program that a finished PC game gets a copy of
    // (apps/portablekit/src/game_package.cpp), e.g. {"song-tools"}. One that
    // is not there is left out.
    std::span<const char *const> package_folders = {};

    // --- How the game sits in guest memory ---------------------------------
    std::uint32_t load_base;
    std::uint32_t guest_ram_bytes;
    // argv[0] the game is started with, e.g. "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN".
    const char *boot_path;
    // Addresses of the code overlay slots inside the load image's BSS, from
    // the executable's section table. The end of each slot is the start of the
    // next, so the last entry is the end of the load image. Empty for a game
    // that loads no overlays.
    std::span<const std::uint32_t> overlay_slots;
    // Overlay libraries export <prefix>_overlay_info and
    // <prefix>_register_overlay. The framework's own are "portablekit_"; a
    // port that built its overlay libraries before it moved onto the framework
    // names the prefix they were built with, so they load without being
    // rebuilt. Null: only the framework's own names are looked for.
    // Temporary: meant to go at a port's next planned rebuild of its overlays
    // (for Yakumo, the next release build), and then from here as well.
    const char *legacy_overlay_symbol_prefix = nullptr;

    // --- Save data ---------------------------------------------------------
    const char *save_game_name;             // the main folder, e.g. "ULJM05800"
    std::span<const SaveFolder> save_folders;

    // --- What the player is called -----------------------------------------
    // How the interface names the name the game asks for: "Hunter name".
    const char *player_name_label = "Player name";
    // The name given when the game asks and the on-screen keyboard is off,
    // until the player sets one.
    const char *default_player_name = "Player";

    // --- Ad hoc multiplayer ------------------------------------------------
    // The product code the game announces to other players. Two players must
    // agree on it, so it is the original release's code even when the port's
    // disc id is a different one.
    const char *adhoc_product_code;

    // --- Online services -----------------------------------------------------
    // A game whose online part (a store, downloads) is served from files on
    // the player's machine: given the address of an HTTP or HTTPS GET, the
    // file to answer with (a relative path is under the memory stick's folder,
    // ms0:), or an empty path for 404. With it the PSP is
    // online for the game: the WLAN switch is on, joining an access point and
    // signing in to PSN succeed, and nothing ever goes out to the network.
    // Called on the emulation thread. Null: the PSP has no network.
    std::filesystem::path (*http_local_file)(std::string_view url) = nullptr;
    // A game whose online service is gone can show a screen of the port's
    // own in its place (Rock Band Unplugged's Music Store becomes where the
    // player adds songs). Called when the game reads the WLAN switch, which
    // it does on its way online, on the emulation thread with the game
    // paused and its sound stopped; it draws with ui::Layer::run and returns
    // when the player is done. The switch then reads off, as on a PSP with no
    // network, and `network_stand_in_confirm_after` frames later (when not
    // zero) the port presses confirm once, to close the "no connection"
    // message the game shows next. Not called while ad hoc play is on or the
    // game is online (http_local_file). Null: nothing opens.
    void (*network_stand_in)() = nullptr;
    std::uint32_t network_stand_in_confirm_after = 0u;

    // --- Controls ----------------------------------------------------------
    // What the triggers may press instead of L and R, for the way this game is
    // played. Empty: they press L and R, and the menu offers nothing else.
    std::span<const TriggerProfile> trigger_profiles = {};
    // What the menu says about them, after "Standard: L and R, like the
    // shoulders."
    const char *trigger_profiles_note = nullptr;
    // Tilt controls from motion sensors. Null: the game does not tilt, and
    // the menu offers none.
    const TiltControls *tilt = nullptr;
    // The keyboard and mouse this game starts with, for a game played
    // otherwise than the framework's defaults suppose (WASD and the mouse
    // for a camera): gets the framework's bindings and mouse setting and
    // changes what it needs. Only what settings.ini does not hold is taken
    // from here, so a player's own bindings stay. Null: the framework's.
    void (*keyboard_defaults)(input::Bindings &bindings, bool &mouse) = nullptr;
    // The keyboard_defaults an earlier release started with, when they have
    // changed since: a control settings.ini still binds exactly as they did
    // was never changed by the player, so it follows the new defaults. Null:
    // saved bindings stay as saved.
    void (*previous_keyboard_defaults)(input::Bindings &bindings, bool &mouse) = nullptr;
    // Which of an action's bound keys the keyboard's button prompts name now:
    // 0 the first, 1 the second... For a key that means two things, such as
    // a lane while playing and Back in the menus. Asked before every frame;
    // a change redraws the prompts. A slot with no key falls back to the
    // first. Null: always the first.
    std::size_t (*prompt_key_slot)(input::Action action, const input::Slots &bound) = nullptr;
    // The mouse pointing at the game's own menus (PointerMenus). Only for a
    // game without a camera driver, whose pointer stays visible. Null: the
    // mouse's buttons and wheel reach the game through the bindings alone.
    const PointerMenus *pointer_menus = nullptr;
    // --- The port's menu -----------------------------------------------------
    // What the port's own menu offers, for a game that has no use for part of
    // it. menu_network false: no Network tab and no multiplayer rows (a game
    // without ad hoc play). menu_camera false: no camera rows: the right
    // stick's mode, inverting the camera and the mouse turning it (a game
    // with no camera to turn), and no keys for the left stick or a camera.
    bool menu_network = true;
    bool menu_camera = true;
    // menu_game_speed false: no "Game speed" row, for a game whose timing
    // must follow real time (a rhythm game).
    bool menu_game_speed = true;
    // The menu's colours and art. Null: the framework's.
    // <prefix>_NO_MENU_THEME draws the framework's whatever this says.
    const MenuTheme *menu_theme = nullptr;
    // The menu's text size against the framework's (about a thirtieth of the
    // window's height), for a game whose own text is large.
    float menu_text_scale = 1.0f;
    // A few of the game's own small textured draws (six vertices at most) it
    // would rather not show, such as a mark the port's own art replaces.
    // Asked for each such draw, on the thread that draws; true leaves it out.
    // <prefix>_NO_HIDDEN_DRAWS shows them all. Null: every draw shows.
    bool (*hide_draw)(const ScreenDraw &) = nullptr;
    // For consoles whose games confirm with the east button in menus while
    // this game's play wants its buttons where they are on the PSP
    // (settings::menus_confirm_east()): whether the game's buttons are a
    // menu's now, asked at every pad sample; and how far along the texture
    // (in its u coordinate) a small draw is to read, 0 for as it is, so that
    // the menu's prompts name the buttons as they work. The second is asked
    // for each draw of six vertices at most, on the thread that draws.
    // menu_shown also says when the left stick may press the arrows
    // (settings::Settings::stick_arrows): while it is false.
    bool (*menu_shown)() = nullptr;
    // The game is played on the arrows and the face buttons, not walked with
    // the stick: on a touch screen the D-pad mirrors the face buttons and L
    // and R sit right above the two (input::touch::Arrangement::LowPad).
    // <prefix>_NO_LOW_TOUCH_PAD keeps the usual places.
    bool touch_low_pad = false;
    // The game can be touched directly (settings::Settings::touch_direct).
    // Null: only the pad drawn over it. <prefix>_NO_TOUCH_PLAY: the same.
    const TouchPlay *touch_play = nullptr;
    // How the picture is laid out on a screen at least 1.6 times as tall as it
    // is wide, asked for every frame shown. With it the game can also be held
    // upright on a phone (settings::Settings::rotation). Null, or
    // <prefix>_NO_TALL_PICTURE: the whole picture in the middle, a phone
    // always sideways.
    std::vector<PicturePiece> (*tall_picture)(float width, float height) = nullptr;
    float (*shift_draw)(const ScreenDraw &) = nullptr;
    // The game never lights what hide_draw, shift_draw and the pointer menus look
    // for, so lit draws, the thousands of a 3D scene, are not shown to them
    // (<prefix>_WATCH_LIT_DRAWS shows them all).
    bool interface_is_unlit{};
    // The menu's fonts, as paths relative to the program's folder (a port
    // installs them there): text, and panel titles. Null: the system's.
    const char *ui_font = nullptr;
    const char *ui_title_font = nullptr;

    // --- Hooks -------------------------------------------------------------
    // Called after the framework has registered its own HLE, so a game can add
    // calls no other game makes or replace one the framework gets wrong for it.
    // Null means there are none.
    void (*register_extra_hle)(HleRegistrar &) = nullptr;
    // Called once the executable is in memory and before it runs, for the
    // per-game patches that have no better home. Null means there are none.
    void (*patch_loaded_image)(psprecomp::Runtime &, const psprecomp::Elf32Image &) = nullptr;

    // --- The game's camera and view ----------------------------------------
    // Drives the game's own camera from what the player asks of it
    // (camera/camera_input.hpp). Only a game knows where its camera lives and
    // when it may be moved. Null: the framework never touches the camera, and
    // the second stick and the mouse reach the game as they are.
    const CameraDriver *camera = nullptr;
    // Once per game frame, at the flip: gives the game's 3D view `aspect`
    // (width over height of the picture it is drawn into). Only a game knows
    // where it keeps its projection. Null: the game draws only the PSP's
    // 480:272, and the renderer does not offer to widen it.
    void (*view_aspect_frame)(psprecomp::Runtime &, float aspect) = nullptr;

    // --- Frame interpolation -----------------------------------------------
    // What tells a camera cut from motion when frames are blended
    // (gpu/frame_interpolation.hpp). The angles and fractions there hold for
    // any game; the distances are in the game's own world units, and the
    // defaults were measured on Monster Hunter Portable 3rd. A game whose world
    // is on another scale gives its own. Null: the defaults.
    const gpu::interpolation::CutThresholds *interpolation_thresholds = nullptr;
    // The game's own frame, in vblanks of the PSP's display: 2 for a game
    // that makes 30 frames a second (Yakumo), 1 for one that makes 60
    // (Purun). Frame interpolation presents between frames of this length,
    // and the Frame rate setting offers only rates above the game's own.
    std::uint32_t frame_vblanks = 2;
    // Each frame shown is copied back into the game's memory, a frame later,
    // for a game that reads its own picture there. False for one known never
    // to: the copy costs a millisecond of the game's thread on a slow machine
    // and a wait for the GPU. <prefix>_FRAME_WRITE_BACK=0 or 1 overrides it.
    bool frame_write_back = true;
    // Run display lists on a worker thread while the game's code goes on, as
    // the PSP's GE runs beside its CPU; the game waits for them only where it
    // would on a PSP (sceGeListSync, sceGeDrawSync, the flip, all threads
    // waiting). <prefix>_GE_THREAD=0 or 1 overrides this either way.
    bool ge_thread = false;

    // --- Loading -------------------------------------------------------------
    // Fast loading (kernel/fast_loading.hpp) lets emulated time run ahead
    // while the game reads the disc in silence, with no button held, no
    // movie, no menu and no ad hoc play. For what only a game can tell apart
    // from a load, such as a scene that reads the disc silently while the
    // player watches: false keeps real time now. Called at every vblank on
    // the emulation thread. Null: the framework's own guards decide alone.
    bool (*fast_loading_allowed)() = nullptr;
    // The other way: a speed above 1 runs emulated time that many times as
    // fast as real time now although the game is not loading, for what the
    // player has no need to watch at the PSP's pace (the company logos at
    // launch); 0 does nothing. Sound plays on; a button held, a movie, the
    // menu, ad hoc play and the Fast loading setting turned off still keep
    // real time. Called at every vblank on the emulation thread.
    double (*fast_forward)() = nullptr;
    // True while the game's sound is not to be heard, such as the click of a
    // question the port answers out of sight. Called for every buffer the
    // game plays, on the emulation thread.
    bool (*sound_muted)() = nullptr;

    // --- The console's settings the game reads ----------------------------
    // What sceUtilityGetSystemParamInt and sceImposeGetLanguageMode report: the
    // system language (0 Japanese, 1 English, 2 French, ...) and the confirm
    // button (0 circle, 1 cross). A console of the release's region is what
    // the game expects; the defaults are a Japanese one.
    std::uint32_t system_language = 0u;
    std::uint32_t confirm_button = 0u;

    // --- Music ---------------------------------------------------------------
    // An audio file to play instead of a track the game starts with sceAtrac,
    // for music a player adds to a game (its own songs, better recordings).
    // The file is decoded on another thread (audio/audio_file.hpp: WAV, and
    // FLAC, MP3, Ogg and the rest where the build has FFmpeg's avformat) and
    // replaces the track sample for sample from its position 0, as the game
    // decodes it, so the game keeps its own timing, mixing and muting. Until
    // the file is decoded the game hears the track itself; past the file's
    // end, silence.
    // Called on the emulation thread for every track; returns an empty path
    // to leave it alone. Null: no track is replaced.
    std::filesystem::path (*atrac_external_audio)(const AtracTrackStart &track) = nullptr;
    // Told, on the emulation thread, each time the game decodes more of a
    // track atrac_external_audio named a file for: the file, and the sample
    // the decode started at. Also when that file cannot be read and the track
    // itself plays. A clock for anything that follows the song.
    void (*atrac_external_audio_progress)(const std::filesystem::path &file, std::int64_t sample) = nullptr;
    // The game opened a file (OpenedFile); the hook may give its descriptor a
    // file filter (portablekit/hle_extension.hpp) to change what the game
    // reads. Null: not told.
    void (*file_opened)(const OpenedFile &file) = nullptr;
    // Whether the game is not to see a file or folder of the memory stick (its
    // path on the host): it cannot be opened and no folder lists it, and it
    // stays where it is. Asked each time, on the emulation thread. Null: the
    // game sees all of them.
    bool (*hide_file)(const std::filesystem::path &file) = nullptr;

    // --- Underlay --------------------------------------------------------------
    // A picture the port shows under part of the game's frame
    // (gpu/underlay.hpp), drawn just before each draw this returns true for.
    // Asked at every draw, in order, so a port can follow the game's own
    // draw order (frames and flips need not line up). `after_3d`: the
    // renderer's frame has drawn transformed (3D) geometry before this draw.
    // Null: never.
    bool (*underlay_before)(const UnderlayPoint &point) = nullptr;
    // The same picture drawn in place of a draw this returns true for (the
    // draw itself is left out): a game's background, say. Null: never.
    bool (*underlay_instead)(const UnderlayPoint &point) = nullptr;

    // --- Text ----------------------------------------------------------------
    // Where the game caches the glyphs it has drawn. Null: a font changed while
    // the game runs applies to text the game has not drawn yet.
    const GlyphCacheLayout *glyph_cache = nullptr;
};

// Defined by the port, exactly once. Everything under host/ reads the game
// through this and nothing else.
[[nodiscard]] const GameProfile &game();

// --- Editions (ProfileVariant) ----------------------------------------------
// The edition whose executable, or encrypted EBOOT.BIN, has this SHA-256; null
// for the profile's own and for an unknown one.
[[nodiscard]] const ProfileVariant *find_variant(std::string_view executable_sha256);
[[nodiscard]] const ProfileVariant *find_variant_by_encrypted(std::string_view eboot_sha256);
// The profile's own executable or one of its editions'.
[[nodiscard]] bool is_known_executable(std::string_view executable_sha256);
// The edition running now, chosen by host/main.cpp from the executable's hash;
// null for the profile's own (and before it is known).
void set_active_variant(const ProfileVariant *variant);
[[nodiscard]] const ProfileVariant *active_variant();
// The profile's hooks and overlay slots as the running edition sets them.
using ExtraHleHook = void (*)(HleRegistrar &);
using PatchImageHook = void (*)(psprecomp::Runtime &, const psprecomp::Elf32Image &);
[[nodiscard]] ExtraHleHook active_register_extra_hle();
[[nodiscard]] PatchImageHook active_patch_loaded_image();
[[nodiscard]] std::span<const std::uint32_t> active_overlay_slots();

// getenv("<env_prefix>_" + name), so host code names the variable without the
// game's prefix: env("TRACE_GE") reads <prefix>_TRACE_GE in Yakumo.
[[nodiscard]] const char *env(const char *name);
// True when the variable is set to anything at all, the convention every
// switch in the port already used.
[[nodiscard]] bool env_set(const char *name);
// The full name of that variable, for messages and for the menu's list of
// settings the environment has overridden.
[[nodiscard]] std::string env_name(const char *name);

} // namespace portablekit
