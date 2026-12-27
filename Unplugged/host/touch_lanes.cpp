#include "touch_lanes.hpp"

#include "hidden_marks.hpp"
#include "menu_pointer.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iostream>

namespace unplugged {
namespace {

// SceCtrlButtons.
constexpr std::uint32_t kStart = 0x0008u, kUp = 0x0010u, kRight = 0x0020u, kDown = 0x0040u, kLeft = 0x0080u,
                        kL = 0x0100u, kR = 0x0200u, kTriangle = 0x1000u, kCircle = 0x2000u, kCross = 0x4000u,
                        kSquare = 0x8000u;

// What a button does in a song, as the game numbers it.
enum Function : std::uint32_t { kRed, kYellow, kGreen, kBlue, kTrackLeft, kTrackRight, kOverdrive, kUnassigned };

// The game's Controls screen has four presets and one the player fills in.
// Its settings object keeps the preset (0 to 4), then what each button does in
// the fifth, in this order (read from memory while each was chosen).
constexpr std::uint32_t kButtons[10] = {kL, kR, kTriangle, kCircle, kCross, kSquare, kRight, kDown, kLeft, kUp};
constexpr std::uint32_t kPresets[4][10] = {
    {kTrackLeft, kTrackRight, kGreen, kBlue, kOverdrive, kUnassigned, kUnassigned, kOverdrive, kRed, kYellow},
    {kUnassigned, kUnassigned, kOverdrive, kTrackRight, kBlue, kGreen, kYellow, kRed, kTrackLeft, kOverdrive},
    {kRed, kBlue, kGreen, kTrackRight, kOverdrive, kTrackLeft, kTrackRight, kOverdrive, kTrackLeft, kYellow},
    {kTrackLeft, kTrackRight, kOverdrive, kBlue, kGreen, kYellow, kGreen, kYellow, kRed, kOverdrive},
};
constexpr std::uint32_t kSettingsPointer = 0x08b77424u, kPresetOffset = 0x69c4u;
std::atomic<const psprecomp::GuestMemory *> g_memory{nullptr};

// The button that does this in the controls the player chose. With settings
// that do not read as expected, the game's default controls.
std::uint32_t button_for(Function function) {
    std::uint32_t map[10];
    std::copy(std::begin(kPresets[0]), std::end(kPresets[0]), map);
    if (const psprecomp::GuestMemory *memory = g_memory.load(); memory != nullptr) {
        const auto *settings = memory->raw_pointer(kSettingsPointer, 4u);
        std::uint32_t at = 0u;
        if (settings != nullptr) std::memcpy(&at, settings, 4u);
        std::uint32_t words[11];
        const auto *chosen = at != 0u && at % 4u == 0u ? memory->raw_pointer(at + kPresetOffset, sizeof(words)) : nullptr;
        if (chosen != nullptr) {
            std::memcpy(words, chosen, sizeof(words));
            const bool sound = words[0] < 5u && std::all_of(words + 1, words + 11, [](std::uint32_t f) { return f <= kUnassigned; });
            if (sound && words[0] < 4u) std::copy(std::begin(kPresets[words[0]]), std::end(kPresets[words[0]]), map);
            else if (sound) std::copy(words + 1, words + 11, map);
        }
    }
    for (std::size_t i = 0; i < 10u; ++i)
        if (map[i] == function) return kButtons[i];
    return 0u;  // the player's own controls leave it out
}

// The tabs as the game draws them, 42 wide from 159 to 327; the outer two
// reach half a tab further out, for a thumb coming from the side.
constexpr float kTabs = 159.0f, kTab = 42.0f, kReach = 21.0f;
// The instrument's logo, in the middle of the Overdrive bar.
constexpr float kLogoX = 239.0f, kLogoY = 255.0f, kLogo = 22.0f;
// Pause: the top middle, between the crowd meter and the score.
constexpr float kPauseX0 = 170.0f, kPauseX1 = 310.0f, kPauseY = 42.0f;

bool traced() {
    static const bool on = portablekit::env_set("TRACE_TOUCH");
    return on;
}

bool playing() { return !menu_shown() && lanes_shown(); }

std::uint32_t held(float x, float y) {
    if (x < -100000.0f) return 0u;  // beside every piece of a tall screen
    std::uint32_t button = 0u;
    if (std::hypot(x - kLogoX, y - kLogoY) <= kLogo) button = button_for(kOverdrive);
    else if (y < kPauseY && x >= kPauseX0 && x < kPauseX1) button = kStart;
    else if (x < kTabs - kReach) button = button_for(kTrackLeft);
    else if (x >= kTabs + 4.0f * kTab + kReach) button = button_for(kTrackRight);
    else if (x < kTabs + kTab) button = button_for(kRed);
    else if (x < kTabs + 2.0f * kTab) button = button_for(kYellow);
    else if (x < kTabs + 3.0f * kTab) button = button_for(kGreen);
    else button = button_for(kBlue);
    if (traced()) std::cout << "[touch] play " << x << "," << y << " holds 0x" << std::hex << button << std::dec << std::endl;
    return button;
}

bool tapped(float x, float y, std::uint32_t &press) {
    const std::vector<BarButton> bar = bar_buttons();
    press = 0u;
    if (!bar.empty() && y >= 222.0f) {
        // Each label stands beside its button, so the nearest button of the
        // row under the finger is the one meant.
        float row = 1e9f, best = 1e9f;
        for (const BarButton &b : bar) row = std::min(row, std::fabs(b.y - y));
        for (const BarButton &b : bar) {
            const float distance = std::fabs(b.x - x);
            if (std::fabs(std::fabs(b.y - y) - row) > 4.0f || distance >= best) continue;
            best = distance;
            press = b.button;
        }
    } else if (menu_item_at(x, y)) {
        if (traced()) std::cout << "[touch] tap " << x << "," << y << " on a line" << std::endl;
        return false;
    } else if (bar.empty()) {
        // The title, a film: any tap goes on. With a bar, a tap beside the
        // lines does nothing rather than confirm what was not aimed at.
        press = kCross;
    }
    if (traced()) std::cout << "[touch] tap " << x << "," << y << " presses 0x" << std::hex << press << std::dec << std::endl;
    return true;
}

} // namespace

void touch_game_memory(const psprecomp::GuestMemory &memory) { g_memory = &memory; }

const portablekit::TouchPlay &touch_lanes() {
    static const portablekit::TouchPlay play{
        .option = "Touch the game itself",
        .description = "Tap the coloured tabs to play, the sides or arrows to change instrument, the logo for "
                       "Overdrive. In menus, tap or drag. Off shows a pad instead.",
        .playing = &playing,
        .held = &held,
        .tapped = &tapped,
    };
    return play;
}

} // namespace unplugged
