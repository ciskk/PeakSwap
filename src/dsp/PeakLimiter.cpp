#include "PeakLimiter.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace peakswap::dsp {

void PeakLimiter::prepare(uint32_t sampleRate, uint32_t numChannels, float lookaheadMs) {
    sampleRate_ = std::max(1u, sampleRate);
    numChannels_ = std::clamp(numChannels, 1u, kMaxChannels);

    const float clampedLookaheadMs = std::max(0.0f, lookaheadMs);
    lookaheadSamples_ = static_cast<uint32_t>(std::lround((clampedLookaheadMs * 0.001f) * static_cast<float>(sampleRate_)));

    if (lookaheadSamples_ > 0) {
        delayBuffer_.assign(static_cast<size_t>(lookaheadSamples_) * numChannels_, 0.0f);
        const float tau = std::max(1.0f, static_cast<float>(lookaheadSamples_) / 5.0f);
        attackCoeff_ = 1.0f - std::exp(-1.0f / tau);
    } else {
        delayBuffer_.clear();
        attackCoeff_ = 1.0f;
    }

    maxDeque_.assign(static_cast<size_t>(lookaheadSamples_) + 2u, DequeEntry{});
    reset();
}

void PeakLimiter::setParameters(float ceilingDb, float releaseMs) noexcept {
    ceilingLinear_ = std::max(kMinLinearEpsilon, dbToLinear(clampf(ceilingDb, -60.0f, 0.0f)));
    const float clampedReleaseMs = clampf(releaseMs, 5.0f, 2000.0f);
    const float releaseSamples = std::max(1.0f, (clampedReleaseMs * 0.001f) * static_cast<float>(sampleRate_));
    releaseCoeff_ = 1.0f - std::exp(-1.0f / releaseSamples);
}

void PeakLimiter::reset() noexcept {
    std::fill(delayBuffer_.begin(), delayBuffer_.end(), 0.0f);
    std::fill(maxDeque_.begin(), maxDeque_.end(), DequeEntry{});
    writePos_ = 0;
    dequeHead_ = 0;
    dequeSize_ = 0;
    sampleCounter_ = 0;
    currentGain_ = 1.0f;
}

float PeakLimiter::pushWindowPeak(float rawPeak) noexcept {
    if (lookaheadSamples_ == 0 || maxDeque_.empty()) {
        return rawPeak;
    }

    const uint32_t cap = static_cast<uint32_t>(maxDeque_.size());
    const uint64_t idx = sampleCounter_++;

    // Remove expired entries from front (older than lookaheadSamples_ + 1 window).
    const uint64_t windowLen = static_cast<uint64_t>(lookaheadSamples_) + 1u;
    while (dequeSize_ > 0 && (idx - maxDeque_[dequeHead_].index) >= windowLen) {
        dequeHead_ = (dequeHead_ + 1u) % cap;
        --dequeSize_;
    }

    // Maintain monotonic decreasing peak values from head to tail.
    while (dequeSize_ > 0) {
        const uint32_t backIdx = (dequeHead_ + dequeSize_ - 1u) % cap;
        if (maxDeque_[backIdx].peak <= rawPeak) {
            --dequeSize_;
        } else {
            break;
        }
    }

    const uint32_t insertIdx = (dequeHead_ + dequeSize_) % cap;
    maxDeque_[insertIdx] = DequeEntry{ idx, rawPeak };
    ++dequeSize_;

    return maxDeque_[dequeHead_].peak;
}

void PeakLimiter::processFrame(float* frame, uint32_t numChannels, float& outGainReductionLinear) noexcept {
    const uint32_t channels = std::min(numChannels, numChannels_);

    float rawPeak = 0.0f;
    for (uint32_t ch = 0; ch < channels; ++ch) {
        rawPeak = std::max(rawPeak, std::abs(frame[ch]));
    }

    const float windowPeak = pushWindowPeak(rawPeak);
    const float targetGain = (windowPeak > ceilingLinear_) ? (ceilingLinear_ / windowPeak) : 1.0f;

    if (targetGain < currentGain_) {
        currentGain_ += attackCoeff_ * (targetGain - currentGain_);
    } else {
        currentGain_ += releaseCoeff_ * (targetGain - currentGain_);
    }

    std::array<float, kMaxChannels> delayed{};
    if (lookaheadSamples_ > 0) {
        const size_t base = static_cast<size_t>(writePos_) * numChannels_;
        for (uint32_t ch = 0; ch < channels; ++ch) {
            delayed[ch] = delayBuffer_[base + ch];
            delayBuffer_[base + ch] = frame[ch];
        }
        writePos_ = (writePos_ + 1u) % lookaheadSamples_;
    } else {
        for (uint32_t ch = 0; ch < channels; ++ch) {
            delayed[ch] = frame[ch];
        }
    }

    // Brickwall guarantee on the outgoing delayed frame (stereo/multi-channel linked).
    float delayedPeak = 0.0f;
    for (uint32_t ch = 0; ch < channels; ++ch) {
        delayedPeak = std::max(delayedPeak, std::abs(delayed[ch]));
    }
    if (delayedPeak > kMinLinearEpsilon && (delayedPeak * currentGain_) > ceilingLinear_) {
        currentGain_ = ceilingLinear_ / delayedPeak;
    }

    currentGain_ = clampf(currentGain_, 0.0f, 1.0f);

    for (uint32_t ch = 0; ch < channels; ++ch) {
        frame[ch] = delayed[ch] * currentGain_;
    }

    outGainReductionLinear = currentGain_;
}

} // namespace peakswap::dsp
