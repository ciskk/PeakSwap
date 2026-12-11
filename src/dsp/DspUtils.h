#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace peakswap::dsp {

inline constexpr uint32_t kMaxChannels = 8;
inline constexpr float kMinLinearEpsilon = 1.0e-6f; // -120 dBFS

inline float clampf(float value, float lo, float hi) noexcept {
    return std::clamp(value, lo, hi);
}

inline float dbToLinear(float db) noexcept {
    return std::pow(10.0f, db * 0.05f);
}

inline float linearToDb(float linear) noexcept {
    const float mag = std::abs(linear);
    if (mag <= kMinLinearEpsilon) {
        return -120.0f;
    }
    return 20.0f * std::log10(mag);
}

inline float sanitizeSample(float x) noexcept {
    return std::isfinite(x) ? x : 0.0f;
}

inline float softClipSafety(float x) noexcept {
    const float absX = std::abs(x);
    constexpr float kThreshold = 0.95f;
    constexpr float kHeadroom = 0.039f; // asymptote at 0.989f < 0.99f
    if (absX <= kThreshold) {
        return x;
    }
    const float excess = absX - kThreshold;
    const float shaped = kThreshold + kHeadroom * std::tanh(excess / kHeadroom);
    return (x >= 0.0f) ? shaped : -shaped;
}

class OnePoleSmoother {
public:
    void prepare(uint32_t sampleRate, float smoothingTimeMs) noexcept {
        if (sampleRate == 0 || smoothingTimeMs <= 0.0f) {
            coeff_ = 1.0f;
            return;
        }
        const float timeSamples = (smoothingTimeMs * 0.001f) * static_cast<float>(sampleRate);
        coeff_ = 1.0f - std::exp(-1.0f / (std::max)(1.0f, timeSamples));
    }

    void reset(float value) noexcept {
        current_ = value;
        target_ = value;
    }

    void setTarget(float target) noexcept {
        target_ = target;
    }

    float next() noexcept {
        current_ += coeff_ * (target_ - current_);
        return current_;
    }

    float current() const noexcept {
        return current_;
    }

private:
    float current_ = 1.0f;
    float target_ = 1.0f;
    float coeff_ = 1.0f;
};

} // namespace peakswap::dsp
