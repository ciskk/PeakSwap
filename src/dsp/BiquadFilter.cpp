#include "BiquadFilter.h"
#include <algorithm>
#include <cmath>

namespace peakswap::dsp {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

void BiquadFilter::configure(BiquadType type, double sampleRate, double freqHz, double qOrSlope, double gainDb) noexcept {
    if (sampleRate <= 0.0 || std::abs(gainDb) < 0.05) {
        b0_ = 1.0f;
        b1_ = 0.0f;
        b2_ = 0.0f;
        a1_ = 0.0f;
        a2_ = 0.0f;
        bypass_ = true;
        return;
    }

    const double maxSafeFreq = 0.45 * sampleRate;
    const double clampedFreq = std::clamp(freqHz, 10.0, std::max(10.0, maxSafeFreq));
    const double w0 = 2.0 * kPi * clampedFreq / sampleRate;
    const double cosW0 = std::cos(w0);
    const double sinW0 = std::sin(w0);
    const double a = std::pow(10.0, gainDb / 40.0);

    double b0 = 1.0;
    double b1 = 0.0;
    double b2 = 0.0;
    double a0 = 1.0;
    double a1 = 0.0;
    double a2 = 0.0;

    switch (type) {
    case BiquadType::LowShelf: {
        const double slope = std::max(0.1, qOrSlope);
        const double alpha = (sinW0 / 2.0) * std::sqrt((a + 1.0 / a) * (1.0 / slope - 1.0) + 2.0);
        const double twoSqrtAAlpha = 2.0 * std::sqrt(a) * alpha;
        b0 = a * ((a + 1.0) - (a - 1.0) * cosW0 + twoSqrtAAlpha);
        b1 = 2.0 * a * ((a - 1.0) - (a + 1.0) * cosW0);
        b2 = a * ((a + 1.0) - (a - 1.0) * cosW0 - twoSqrtAAlpha);
        a0 = (a + 1.0) + (a - 1.0) * cosW0 + twoSqrtAAlpha;
        a1 = -2.0 * ((a - 1.0) + (a + 1.0) * cosW0);
        a2 = (a + 1.0) + (a - 1.0) * cosW0 - twoSqrtAAlpha;
        break;
    }
    case BiquadType::Peaking: {
        const double q = std::max(0.1, qOrSlope);
        const double alpha = sinW0 / (2.0 * q);
        b0 = 1.0 + alpha * a;
        b1 = -2.0 * cosW0;
        b2 = 1.0 - alpha * a;
        a0 = 1.0 + alpha / a;
        a1 = -2.0 * cosW0;
        a2 = 1.0 - alpha / a;
        break;
    }
    case BiquadType::HighShelf: {
        const double slope = std::max(0.1, qOrSlope);
        const double alpha = (sinW0 / 2.0) * std::sqrt((a + 1.0 / a) * (1.0 / slope - 1.0) + 2.0);
        const double twoSqrtAAlpha = 2.0 * std::sqrt(a) * alpha;
        b0 = a * ((a + 1.0) + (a - 1.0) * cosW0 + twoSqrtAAlpha);
        b1 = -2.0 * a * ((a - 1.0) + (a + 1.0) * cosW0);
        b2 = a * ((a + 1.0) + (a - 1.0) * cosW0 - twoSqrtAAlpha);
        a0 = (a + 1.0) - (a - 1.0) * cosW0 + twoSqrtAAlpha;
        a1 = 2.0 * ((a - 1.0) - (a + 1.0) * cosW0);
        a2 = (a + 1.0) - (a - 1.0) * cosW0 - twoSqrtAAlpha;
        break;
    }
    }

    if (std::abs(a0) < 1.0e-12) {
        bypass_ = true;
        return;
    }

    const double invA0 = 1.0 / a0;
    b0_ = static_cast<float>(b0 * invA0);
    b1_ = static_cast<float>(b1 * invA0);
    b2_ = static_cast<float>(b2 * invA0);
    a1_ = static_cast<float>(a1 * invA0);
    a2_ = static_cast<float>(a2 * invA0);
    bypass_ = false;
}

void BiquadFilter::reset() noexcept {
    z1_.fill(0.0f);
    z2_.fill(0.0f);
}

void BiquadFilter::processFrame(float* frame, uint32_t numChannels) noexcept {
    if (bypass_) {
        return;
    }
    const uint32_t channels = std::min(numChannels, kMaxChannels);
    for (uint32_t ch = 0; ch < channels; ++ch) {
        const float x = frame[ch];
        const float y = b0_ * x + z1_[ch];
        float nextZ1 = b1_ * x - a1_ * y + z2_[ch];
        float nextZ2 = b2_ * x - a2_ * y;
        if (std::abs(nextZ1) < 1.0e-20f) {
            nextZ1 = 0.0f;
        }
        if (std::abs(nextZ2) < 1.0e-20f) {
            nextZ2 = 0.0f;
        }
        z1_[ch] = nextZ1;
        z2_[ch] = nextZ2;
        frame[ch] = y;
    }
}

} // namespace peakswap::dsp
