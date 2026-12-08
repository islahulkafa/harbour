#pragma once

#include "ui/theme.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace harbour {

struct AnimTiming {
    static constexpr float kHoverInLambda = 55.0F;
    static constexpr float kFastLambda = 34.0F;
    static constexpr float kGlideLambda = 26.0F;
};

struct AnimatedFloat {
    float current{0.0F};
    float target{0.0F};
    float lambda{AnimTiming::kFastLambda};
    float epsilon{0.002F};
    bool initialized{false};

    void Snap(float value) noexcept {
        current = value;
        target = value;
        initialized = true;
    }

    void SetTarget(float value) noexcept {
        if (!initialized) {
            Snap(value);
            return;
        }
        target = value;
    }

    bool Step(float dt_sec, bool animations_enabled) noexcept {
        if (!initialized) {
            Snap(target);
            return false;
        }
        if (!animations_enabled) {
            current = target;
            return false;
        }
        const float diff = target - current;
        if (std::abs(diff) <= epsilon) {
            current = target;
            return false;
        }
        const float clamped_dt = std::clamp(dt_sec, 0.0F, 0.05F);
        if (clamped_dt <= 0.0F) {
            return true;
        }
        const float alpha = 1.0F - std::exp(-lambda * clamped_dt);
        current += diff * alpha;
        if (std::abs(target - current) <= epsilon) {
            current = target;
            return false;
        }
        return true;
    }

    [[nodiscard]] bool IsActive() const noexcept {
        return initialized && std::abs(target - current) > epsilon;
    }
};

[[nodiscard]] inline ColorRgba LerpColor(ColorRgba a, ColorRgba b, float t) noexcept {
    const float u = std::clamp(t, 0.0F, 1.0F);
    auto lerp_u8 = [u](std::uint8_t x, std::uint8_t y) noexcept -> std::uint8_t {
        const float v = static_cast<float>(x) + (static_cast<float>(y) - static_cast<float>(x)) * u;
        return static_cast<std::uint8_t>(std::clamp(std::lround(v), 0L, 255L));
    };
    return ColorRgba{
        lerp_u8(a.r, b.r),
        lerp_u8(a.g, b.g),
        lerp_u8(a.b, b.b),
        lerp_u8(a.a, b.a)
    };
}

} // namespace harbour
