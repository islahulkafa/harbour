#pragma once

#include "ui/theme.hpp"

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkRect.h"

#include <cstdint>
#include <deque>

namespace harbour {

class SpeedChart {
public:
    static constexpr std::size_t kMaxSamples = 90;

    void Clear();
    void PushSample(std::uint64_t down_bps, std::uint64_t up_bps);

    void Draw(
        SkCanvas* canvas,
        SkRect rect,
        const SkFont& font,
        const ThemePalette& palette
    ) const;

private:
    struct Sample {
        std::uint64_t down_bps{0};
        std::uint64_t up_bps{0};
    };

    std::deque<Sample> samples_;
};

} // namespace harbour
