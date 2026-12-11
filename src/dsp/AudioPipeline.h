#pragma once

#include "BiquadFilter.h"
#include "DspUtils.h"
#include "PeakLimiter.h"
#include "SharedState.h"
#include <cstdint>

namespace peakswap::dsp {

class AudioPipeline {
public:
    void prepare(uint32_t sampleRate, uint32_t numChannels);
    void reset() noexcept;
    void updateConfig(const DspConfig& cfg) noexcept;

    DspTelemetry processInterleaved(float* buffer, uint32_t frameCount) noexcept;

    uint32_t latencySamples() const noexcept;

private:
    uint32_t sampleRate_ = 48000;
    uint32_t numChannels_ = 2;
    DspConfig activeConfig_{};
    bool configInitialized_ = false;

    OnePoleSmoother preGainSmoother_;
    BiquadFilter bassEq_;
    BiquadFilter midEq_;
    BiquadFilter trebleEq_;
    PeakLimiter limiter_;
};

} // namespace peakswap::dsp
