#pragma once

#include "input/touch_controls.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>

// Touching the game itself instead of a pad drawn over it, for a game whose
// profile says what lies where (GameProfile::touch_play). While it is played,
// a finger holds the button of the place it landed on until it lifts. In its
// menus a tap picks what it lands on and a drag presses the D-pad, a step at a
// time. This part is the pure logic; points are on the PSP's 480x272 screen,
// and beyond it in the bars beside the picture.
namespace portablekit::input::touch {

class DirectTouch {
public:
    struct Rules {
        // The game is being played, not showing a menu.
        std::function<bool()> playing;
        // The buttons a finger landing at a point holds.
        std::function<std::uint32_t(float, float)> held;
        // A tap in a menu: true with the buttons to press (perhaps none), or
        // false when the menu's line under it is to be clicked.
        std::function<bool(float, float, std::uint32_t &)> tapped;
    };
    void set_rules(Rules rules) { rules_ = std::move(rules); }

    void finger_down(std::uint64_t id, Point at);
    void finger_move(std::uint64_t id, Point at);
    void finger_up(std::uint64_t id);
    void release_all();

    // The PSP buttons for this pad sample, asked once per sample. A tap
    // shorter than a sample still counts, and a second finger landing on a
    // button already held lets go of it for one sample, so it is a new press.
    [[nodiscard]] std::uint32_t sample();
    // The menu line tapped since the last take.
    [[nodiscard]] std::optional<Point> take_click();

private:
    struct Finger {
        std::uint64_t id{};
        bool used{};
        bool playing{};
        bool dragged{};
        std::uint32_t buttons{};
        Point start;  // of the drag's next step
    };
    static constexpr float kDragStart = 9.0f;   // a finger that moved this far drags
    static constexpr float kDragStep = 18.0f;   // about a line of a menu
    static constexpr int kPressSamples = 3;     // a menu's press, and the gap after it
    static constexpr std::size_t kMostSteps = 12u;
    Finger *find(std::uint64_t id);

    Rules rules_;
    std::array<Finger, 10> fingers_{};
    std::uint32_t latched_{};
    std::uint32_t again_{};
    std::deque<std::uint32_t> presses_;
    int press_sample_{};
    std::optional<Point> click_;
};

} // namespace portablekit::input::touch
