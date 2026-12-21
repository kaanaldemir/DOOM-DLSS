#pragma once
#include <cstdint>
#include <cmath>

namespace doom {
// NVIDIA DLSS guide 3.7.1.1. Select by scaling mode, independently of
// the model preset, FG multiplier, display resolution and refresh rate.
struct Sampling {
    unsigned numerator,denominator,phases;
    constexpr float scale() const { return float(numerator)/denominator; }
    constexpr uint32_t render(uint32_t pixels) const {
        return uint32_t((uint64_t(pixels)*numerator+denominator/2)/denominator);
    }
    float mipBias(float native=0.f) const {
        return native+std::log2(scale())-1.f;
    }
};
inline constexpr Sampling dlaa{1,1,8},quality{2,3,18},balanced{58,100,24},
                          performance{1,2,32},ultraPerformance{1,3,72};
}
