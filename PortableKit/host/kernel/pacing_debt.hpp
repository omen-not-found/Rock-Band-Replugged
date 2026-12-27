#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>

namespace portablekit {

// Notices a game that fell behind real time and cannot make it up: it draws
// as many frames as the display shows, so it stays exactly as late as it is.
// The clock then never makes it wait; the display does, in the middle of a
// frame, and every frame is left without slack until the song ends.
class PacingDebt {
public:
    // How far the pause goes that empties part of the full queue of frames.
    static constexpr std::int64_t kRestUs = 6000;

    // `ahead_us`: how far emulated time is ahead of where it should be. True
    // when the debt should be dropped: for two seconds the game was never
    // early, and its lateness changed by less than 4 ms a second. A game that
    // catches up, or that falls further behind, is left alone.
    bool stuck(std::int64_t real_us, std::int64_t ahead_us) {
        if (ahead_us >= 0) {
            reset();
            return false;
        }
        if (best_ == kNone) start_us_ = real_us;
        best_ = std::max(best_, ahead_us);
        if (real_us - start_us_ < 1000000) return false;
        const std::int64_t last = last_;
        last_ = best_;
        best_ = kNone;
        if (last == kNone || last_ - last > 4000 || last - last_ > 4000) return false;
        reset();
        return true;
    }
    void reset() { best_ = last_ = kNone; }

private:
    static constexpr std::int64_t kNone = std::numeric_limits<std::int64_t>::min();
    std::int64_t start_us_{};
    std::int64_t best_{kNone};  // the least late moment of this second
    std::int64_t last_{kNone};  // and of the one before
};

} // namespace portablekit
