#pragma once

#include "DspUtils.h"
#include <cstdint>
#include <vector>

namespace peakswap::dsp {

class PeakLimiter {
public:
    void prepare(uint32_t sampleRate, uint32_t numChannels, float lookaheadMs = 1.5f);
    void setParameters(float ceilingDb, float releaseMs) noexcept;
    void reset() noexcept;

    void processFrame(float* frame, uint32_t numChannels, float& outGainReductionLinear) noexcept;

    uint32_t lookaheadSamples() const noexcept { return lookaheadSamples_; }

private:
    struct DequeEntry {
        uint64_t index = 0;
        float peak = 0.0f;
    };

    float pushWindowPeak(float rawPeak) noexcept;

    uint32_t sampleRate_ = 48000;
    uint32_t numChannels_ = 2;
    uint32_t lookaheadSamples_ = 72;

    float ceilingLinear_ = 0.2f;
    float attackCoeff_ = 0.1f;
    float releaseCoeff_ = 0.001f;
    float currentGain_ = 1.0f;

    std::vector<float> delayBuffer_;
    uint32_t writePos_ = 0;

    // Pre-allocated circular monotonic max deque for O(1) sliding-window peak tracking.
    std::vector<DequeEntry> maxDeque_;
    uint32_t dequeHead_ = 0;
    uint32_t dequeSize_ = 0;
    uint64_t sampleCounter_ = 0;
};

} // namespace peakswap::dsp
