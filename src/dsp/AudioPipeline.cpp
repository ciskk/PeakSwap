#include "AudioPipeline.h"
#include <algorithm>
#include <cmath>

namespace peakswap::dsp {

namespace {
constexpr double kBassFreqHz = 120.0;
constexpr double kBassSlope = 1.0;
constexpr double kMidFreqHz = 1000.0;
constexpr double kMidQ = 0.8;
constexpr double kTrebleFreqHz = 6000.0;
constexpr double kTrebleSlope = 1.0;
}

void AudioPipeline::prepare(uint32_t sampleRate, uint32_t numChannels) {
    sampleRate_ = std::max(1u, sampleRate);
    numChannels_ = std::clamp(numChannels, 1u, kMaxChannels);

    preGainSmoother_.prepare(sampleRate_, 5.0f);
    limiter_.prepare(sampleRate_, numChannels_, 1.5f);

    configInitialized_ = false;
    updateConfig(activeConfig_);
    reset();
}

void AudioPipeline::reset() noexcept {
    preGainSmoother_.reset(dbToLinear(clampf(activeConfig_.preGainDb, kPreGainMinDb, kPreGainMaxDb)));
    bassEq_.reset();
    midEq_.reset();
    trebleEq_.reset();
    limiter_.reset();
}

void AudioPipeline::updateConfig(const DspConfig& cfg) noexcept {
    DspConfig clamped = cfg;
    clamped.ceilingDb = clampf(cfg.ceilingDb, kCeilingMinDb, kCeilingMaxDb);
    clamped.releaseMs = clampf(cfg.releaseMs, kReleaseMinMs, kReleaseMaxMs);
    clamped.preGainDb = clampf(cfg.preGainDb, kPreGainMinDb, kPreGainMaxDb);
    clamped.eqBassDb = clampf(cfg.eqBassDb, kEqMinDb, kEqMaxDb);
    clamped.eqMidDb = clampf(cfg.eqMidDb, kEqMinDb, kEqMaxDb);
    clamped.eqTrebleDb = clampf(cfg.eqTrebleDb, kEqMinDb, kEqMaxDb);

    const bool firstInit = !configInitialized_;
    const bool bypassChanged = firstInit || (clamped.bypassAll != activeConfig_.bypassAll);
    const bool limiterToggled = firstInit || (clamped.limiterEnabled != activeConfig_.limiterEnabled);

    if (firstInit || std::abs(clamped.eqBassDb - activeConfig_.eqBassDb) > 1.0e-4f) {
        bassEq_.configure(BiquadType::LowShelf, static_cast<double>(sampleRate_), kBassFreqHz, kBassSlope, static_cast<double>(clamped.eqBassDb));
    }
    if (firstInit || std::abs(clamped.eqMidDb - activeConfig_.eqMidDb) > 1.0e-4f) {
        midEq_.configure(BiquadType::Peaking, static_cast<double>(sampleRate_), kMidFreqHz, kMidQ, static_cast<double>(clamped.eqMidDb));
    }
    if (firstInit || std::abs(clamped.eqTrebleDb - activeConfig_.eqTrebleDb) > 1.0e-4f) {
        trebleEq_.configure(BiquadType::HighShelf, static_cast<double>(sampleRate_), kTrebleFreqHz, kTrebleSlope, static_cast<double>(clamped.eqTrebleDb));
    }

    if (limiterToggled || bypassChanged) {
        limiter_.reset();
    }
    if (bypassChanged) {
        bassEq_.reset();
        midEq_.reset();
        trebleEq_.reset();
    }

    preGainSmoother_.setTarget(dbToLinear(clamped.preGainDb));
    limiter_.setParameters(clamped.ceilingDb, clamped.releaseMs);

    activeConfig_ = clamped;
    configInitialized_ = true;
}

DspTelemetry AudioPipeline::processInterleaved(float* buffer, uint32_t frameCount) noexcept {
    DspTelemetry telemetry{};
    if (!buffer || frameCount == 0) {
        return telemetry;
    }

    float maxIn = 0.0f;
    float maxOut = 0.0f;
    float minGainReductionLinear = 1.0f;

    const uint32_t channels = numChannels_;

    for (uint32_t i = 0; i < frameCount; ++i) {
        float* frame = buffer + static_cast<size_t>(i) * channels;

        for (uint32_t ch = 0; ch < channels; ++ch) {
            const float clean = sanitizeSample(frame[ch]);
            frame[ch] = clean;
            maxIn = std::max(maxIn, std::abs(clean));
        }

        if (activeConfig_.bypassAll) {
            for (uint32_t ch = 0; ch < channels; ++ch) {
                maxOut = std::max(maxOut, std::abs(frame[ch]));
            }
            continue;
        }

        const float preGain = preGainSmoother_.next();
        if (std::abs(preGain - 1.0f) > 1.0e-5f) {
            for (uint32_t ch = 0; ch < channels; ++ch) {
                frame[ch] *= preGain;
            }
        }

        bassEq_.processFrame(frame, channels);
        midEq_.processFrame(frame, channels);
        trebleEq_.processFrame(frame, channels);

        if (activeConfig_.limiterEnabled) {
            float frameGainLinear = 1.0f;
            limiter_.processFrame(frame, channels, frameGainLinear);
            minGainReductionLinear = std::min(minGainReductionLinear, frameGainLinear);
        }

        for (uint32_t ch = 0; ch < channels; ++ch) {
            const float outSample = softClipSafety(sanitizeSample(frame[ch]));
            frame[ch] = outSample;
            maxOut = std::max(maxOut, std::abs(outSample));
        }
    }

    telemetry.peakInLinear = maxIn;
    telemetry.peakOutLinear = maxOut;
    telemetry.gainReductionDb = (minGainReductionLinear < 0.9999f)
        ? linearToDb(std::max(kMinLinearEpsilon, minGainReductionLinear))
        : 0.0f;

    return telemetry;
}

uint32_t AudioPipeline::latencySamples() const noexcept {
    if (activeConfig_.bypassAll || !activeConfig_.limiterEnabled) {
        return 0u;
    }
    return limiter_.lookaheadSamples();
}

} // namespace peakswap::dsp
