#pragma once
// The left stick as the D-pad during a game's play (settings: "Left stick as
// arrows"). Pure arithmetic, tested in tests/tilt_tests.cpp.

#include <cmath>
#include <cstdint>

namespace portablekit::input {

class StickArrows {
public:
    // The D-pad bits of SceCtrlButtons for a stick at (x, y), each -1..1 with
    // y down, which presses once it is `point` away from its middle. It has
    // to come back well inside that before the next press counts, so a stick
    // resting on the point does not press twice. Between two arrows, within
    // kDiagonal degrees of the exact diagonal, it presses both; the way it
    // already leans keeps kKeep degrees more, so a wobble changes nothing.
    std::uint32_t update(float x, float y, float point) {
        const float length = std::sqrt(x * x + y * y);
        if (length < (way_ < 0 ? point : point * kRelease)) return reset();
        // Degrees clockwise from up, 0 to 360.
        float angle = std::atan2(x, -y) * 57.29578f;
        if (angle < 0.0f) angle += 360.0f;
        if (way_ >= 0 && away(angle, way_) <= half_width(way_) + kKeep) return kBits[way_];
        for (int way = 0; way < 8; ++way)
            if (away(angle, way) <= half_width(way)) way_ = way;
        return way_ < 0 ? 0u : kBits[way_];
    }
    std::uint32_t reset() {
        way_ = -1;
        return 0u;
    }

private:
    static constexpr float kRelease = 0.7f;
    static constexpr float kDiagonal = 17.0f;
    static constexpr float kKeep = 5.0f;
    // Up, then clockwise in eighths.
    static constexpr std::uint32_t kBits[8] = {0x10u, 0x30u, 0x20u, 0x60u, 0x40u, 0xC0u, 0x80u, 0x90u};

    static float half_width(int way) { return (way & 1) != 0 ? kDiagonal : 45.0f - kDiagonal; }
    static float away(float angle, int way) {
        const float turn = std::fabs(angle - 45.0f * static_cast<float>(way));
        return turn > 180.0f ? 360.0f - turn : turn;
    }

    int way_{-1};
};

} // namespace portablekit::input
