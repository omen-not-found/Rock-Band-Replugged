#pragma once
// The game on a screen held upright (GameProfile::tall_picture): its own
// 480x272 picture cut into pieces and placed so that all that is played sits
// low, under the thumbs of hands holding the bottom of a phone.

#include "profile.hpp"

namespace unplugged {

[[nodiscard]] std::vector<portablekit::PicturePiece> tall_picture(float width, float height);

} // namespace unplugged
