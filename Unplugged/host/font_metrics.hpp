#pragma once

#include "profile.hpp"

namespace unplugged::font_metrics {

// The game opened a file: for its data on the disc (the fonts are in
// UI/UI_*.STR, which the game opens in slices by sector), which holds each
// font's letter table (where each letter is in its sheet, how far the pen
// moves after it, and where its box starts from the pen), the letters a
// texture pack redrew get the new font's spacing. The values come from the
// pack's fonts/*.metrics files (tools/retype_atlas.ps1 -Metrics); without
// them, or with UNPLUGGED_FONT_METRICS=0, the game reads its own.
void file_opened(const portablekit::OpenedFile &file);

} // namespace unplugged::font_metrics
