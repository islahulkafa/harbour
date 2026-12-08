#pragma once

#include "ui/layout/theme.hpp"

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkRect.h"

#include <cstdint>
#include <vector>

namespace harbour {

void DrawPieceHeatmap(SkCanvas* canvas, SkRect rect, const std::vector<bool>& have_pieces,
                      const std::vector<std::uint32_t>& availability, const ThemePalette& palette,
                      const SkFont* label_font = nullptr);

} // namespace harbour
