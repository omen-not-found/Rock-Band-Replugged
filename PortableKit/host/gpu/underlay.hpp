#pragma once
// A picture a port shows under part of the game's frame: a music video
// behind a song's note highway, say. The port hands frames in from any
// thread; the renderer draws the newest one, stretched over the whole
// screen, just before the draw GameProfile::underlay_before picks.
// <prefix>_NO_UNDERLAY never draws it.
#include <cstdint>
#include <memory>
#include <vector>

namespace portablekit::gpu {

struct UnderlayFrame {
    std::uint32_t width{};
    std::uint32_t height{};
    std::vector<std::uint32_t> pixels;  // RGBA, top row first
};

// The picture to show from now on; null shows none.
void set_underlay(std::shared_ptr<const UnderlayFrame> frame);
// The picture, and a number that changes with every set_underlay.
std::shared_ptr<const UnderlayFrame> underlay(std::uint64_t &serial);

} // namespace portablekit::gpu
