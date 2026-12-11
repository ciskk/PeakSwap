#pragma once

#include "DspUtils.h"
#include <array>
#include <cstdint>

namespace peakswap::dsp {

enum class BiquadType {
    LowShelf,
    Peaking,
    HighShelf
};

class BiquadFilter {
public:
    void configure(BiquadType type, double sampleRate, double freqHz, double qOrSlope, double gainDb) noexcept;
    void reset() noexcept;
    void processFrame(float* frame, uint32_t numChannels) noexcept;

    bool isBypassed() const noexcept { return bypass_; }

private:
    float b0_ = 1.0f;
    float b1_ = 0.0f;
    float b2_ = 0.0f;
    float a1_ = 0.0f;
    float a2_ = 0.0f;
    bool bypass_ = true;

    std::array<float, kMaxChannels> z1_{};
    std::array<float, kMaxChannels> z2_{};
};

} // namespace peakswap::dsp
