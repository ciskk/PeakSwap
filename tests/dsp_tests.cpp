#include "AudioPipeline.h"
#include "WavIO.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <random>
#include <vector>

namespace {

using namespace peakswap;
using namespace peakswap::dsp;

constexpr double kPi = 3.14159265358979323846;

float computeRms(const std::vector<float>& interleaved, uint32_t channels, uint32_t startFrame, uint32_t endFrame) {
    double sumSq = 0.0;
    uint64_t count = 0;
    for (uint32_t f = startFrame; f < endFrame; ++f) {
        for (uint32_t ch = 0; ch < channels; ++ch) {
            const double s = interleaved[static_cast<size_t>(f) * channels + ch];
            sumSq += s * s;
            ++count;
        }
    }
    if (count == 0) {
        return 0.0f;
    }
    return static_cast<float>(std::sqrt(sumSq / static_cast<double>(count)));
}

float computePeak(const std::vector<float>& interleaved, uint32_t channels, uint32_t startFrame, uint32_t endFrame) {
    float peak = 0.0f;
    for (uint32_t f = startFrame; f < endFrame; ++f) {
        for (uint32_t ch = 0; ch < channels; ++ch) {
            peak = std::max(peak, std::abs(interleaved[static_cast<size_t>(f) * channels + ch]));
        }
    }
    return peak;
}

void generateSine(std::vector<float>& interleaved, uint32_t sampleRate, uint32_t channels, double freqHz, float amplitude) {
    const uint32_t frames = static_cast<uint32_t>(interleaved.size() / channels);
    for (uint32_t f = 0; f < frames; ++f) {
        const float s = amplitude * static_cast<float>(std::sin(2.0 * kPi * freqHz * static_cast<double>(f) / static_cast<double>(sampleRate)));
        for (uint32_t ch = 0; ch < channels; ++ch) {
            interleaved[static_cast<size_t>(f) * channels + ch] = s;
        }
    }
}

void addFootstepBurst(std::vector<float>& buf, uint32_t sampleRate, uint32_t startFrame, float peakAmp, float panL, float panR, std::mt19937& rng) {
    const uint32_t len = static_cast<uint32_t>(0.085 * sampleRate); // 85 ms step
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
    for (uint32_t i = 0; i < len && (startFrame + i) * 2 + 1 < buf.size(); ++i) {
        const double t = static_cast<double>(i) / sampleRate;
        const float env = static_cast<float>(std::exp(-t * 42.0) * std::min(1.0, t / 0.004));
        const float thump = static_cast<float>(std::sin(2.0 * kPi * 165.0 * t));
        const float crunch = noise(rng) * 0.45f;
        const float sample = peakAmp * env * (0.70f * thump + crunch);
        const size_t idx = static_cast<size_t>(startFrame + i) * 2;
        buf[idx] += sample * panL;
        buf[idx + 1] += sample * panR;
    }
}

void addGunshotTransient(std::vector<float>& buf, uint32_t sampleRate, uint32_t startFrame, float peakAmp, float panL, float panR, std::mt19937& rng) {
    const uint32_t len = static_cast<uint32_t>(0.220 * sampleRate); // 220 ms crack + tail
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
    for (uint32_t i = 0; i < len && (startFrame + i) * 2 + 1 < buf.size(); ++i) {
        const double t = static_cast<double>(i) / sampleRate;
        const float crackEnv = static_cast<float>(std::exp(-t * 28.0));
        const float punch = static_cast<float>(std::sin(2.0 * kPi * 110.0 * t) * std::exp(-t * 18.0));
        const float snap = noise(rng) * crackEnv;
        const float raw = 0.35f * punch + 0.85f * snap;
        const float sample = std::clamp(raw, -1.0f, 1.0f) * peakAmp;
        const size_t idx = static_cast<size_t>(startFrame + i) * 2;
        buf[idx] += sample * panL;
        buf[idx + 1] += sample * panR;
    }
}

bool test1_FootstepsTransparency() {
    constexpr uint32_t sr = 48000;
    constexpr uint32_t ch = 2;
    constexpr uint32_t frames = sr; // 1 second

    AudioPipeline pipe;
    pipe.prepare(sr, ch);
    DspConfig cfg{};
    cfg.bypassAll = false;
    cfg.limiterEnabled = true;
    cfg.ceilingDb = -14.0f;
    cfg.preGainDb = 0.0f;
    cfg.eqBassDb = 0.0f;
    cfg.eqMidDb = 0.0f;
    cfg.eqTrebleDb = 0.0f;
    pipe.updateConfig(cfg);

    std::mt19937 rng(42);
    std::vector<float> input(frames * ch, 0.0f);
    const float stepAmp = dbToLinear(-28.0f);
    addFootstepBurst(input, sr, 4800, stepAmp, 0.9f, 0.6f, rng);
    addFootstepBurst(input, sr, 24000, stepAmp, 0.7f, 0.9f, rng);

    std::vector<float> output = input;
    const DspTelemetry tel = pipe.processInterleaved(output.data(), frames);
    const uint32_t latency = pipe.latencySamples();

    const float inRms = computeRms(input, ch, 4800, 9000);
    const float outRms = computeRms(output, ch, 4800 + latency, 9000 + latency);
    const float diffDb = std::abs(linearToDb(outRms) - linearToDb(inRms));

    std::cout << "[Test 1] Footsteps transparency: diffDb=" << diffDb
              << " dB, gainReductionDb=" << tel.gainReductionDb << " dB\n";

    return diffDb <= 0.05f && std::abs(tel.gainReductionDb) < 1.0e-4f;
}

bool test2_BrickwallClampingAndRecovery() {
    constexpr uint32_t sr = 48000;
    constexpr uint32_t ch = 2;
    constexpr uint32_t frames = sr * 2; // 2 seconds

    AudioPipeline pipe;
    pipe.prepare(sr, ch);
    DspConfig cfg{};
    cfg.limiterEnabled = true;
    cfg.ceilingDb = -14.0f;
    cfg.releaseMs = 90.0f;
    pipe.updateConfig(cfg);

    std::mt19937 rng(1337);
    std::vector<float> input(frames * ch, 0.0f);
    const float shotAmp = dbToLinear(-0.5f);
    const float stepAmp = dbToLinear(-28.0f);

    const uint32_t shotStart = 4800; // 0.1s
    addGunshotTransient(input, sr, shotStart, shotAmp, 1.0f, 0.95f, rng);

    // Footsteps 250 ms after the gunshot finishes (~0.22s duration -> 0.57s)
    const uint32_t recoveryStepStart = shotStart + static_cast<uint32_t>(0.22 * sr) + static_cast<uint32_t>(0.25 * sr);
    addFootstepBurst(input, sr, recoveryStepStart, stepAmp, 0.85f, 0.85f, rng);

    std::vector<float> output = input;
    DspTelemetry shotTel{};
    const uint32_t block = 480;
    for (uint32_t pos = 0; pos < frames; pos += block) {
        const uint32_t n = std::min(block, frames - pos);
        const DspTelemetry t = pipe.processInterleaved(output.data() + static_cast<size_t>(pos) * ch, n);
        if (pos <= shotStart + 2400 && t.gainReductionDb < shotTel.gainReductionDb) {
            shotTel = t;
        }
    }

    const float ceilingLin = dbToLinear(-14.0f);
    const float globalMaxOut = computePeak(output, ch, 0, frames);

    const uint32_t latency = pipe.latencySamples();
    const float refStepRms = computeRms(input, ch, recoveryStepStart, recoveryStepStart + 3600);
    const float outStepRms = computeRms(output, ch, recoveryStepStart + latency, recoveryStepStart + 3600 + latency);
    const float recoveryDiffDb = std::abs(linearToDb(outStepRms) - linearToDb(refStepRms));

    std::cout << "[Test 2] Brickwall clamp & recovery: maxOut=" << globalMaxOut
              << " (limit=" << ceilingLin << "), minGR=" << shotTel.gainReductionDb
              << " dB, postShotFootstepDiff=" << recoveryDiffDb << " dB\n";

    return (globalMaxOut <= ceilingLin + 1.0e-4f) &&
           (shotTel.gainReductionDb <= -12.5f) &&
           (recoveryDiffDb <= 0.5f);
}

bool test3_StereoLinkPreservation() {
    constexpr uint32_t sr = 48000;
    constexpr uint32_t ch = 2;
    constexpr uint32_t frames = 4800; // 100 ms

    AudioPipeline pipe;
    pipe.prepare(sr, ch);
    DspConfig cfg{};
    cfg.limiterEnabled = true;
    cfg.ceilingDb = -14.0f;
    pipe.updateConfig(cfg);

    std::vector<float> buf(frames * ch, 0.0f);
    for (uint32_t f = 240; f < 1200; ++f) {
        buf[f * 2 + 0] = 0.90f;
        buf[f * 2 + 1] = 0.15f; // exact 6.0x L/R ratio
    }

    pipe.processInterleaved(buf.data(), frames);
    const uint32_t lat = pipe.latencySamples();
    const uint32_t probe = 400 + lat;
    const float outL = buf[probe * 2 + 0];
    const float outR = buf[probe * 2 + 1];
    const float ratio = (outR > 1.0e-6f) ? (outL / outR) : 0.0f;
    const float ratioErr = std::abs(ratio - 6.0f);

    std::cout << "[Test 3] Stereo-Link 3D preservation: outL=" << outL
              << ", outR=" << outR << ", ratio=" << ratio << " (err=" << ratioErr << ")\n";

    return outL <= dbToLinear(-14.0f) + 1.0e-4f && ratioErr < 1.0e-4f;
}

bool test4_ThreeBandEqAccuracy() {
    constexpr uint32_t sr = 48000;
    constexpr uint32_t ch = 2;
    constexpr uint32_t frames = sr; // 1 second

    auto measureToneGainDb = [&](const DspConfig& cfg, double freqHz) -> float {
        AudioPipeline pipe;
        pipe.prepare(sr, ch);
        pipe.updateConfig(cfg);
        std::vector<float> buf(frames * ch, 0.0f);
        generateSine(buf, sr, ch, freqHz, 0.1f);
        const std::vector<float> orig = buf;
        pipe.processInterleaved(buf.data(), frames);
        const float inRms = computeRms(orig, ch, sr / 2, frames);
        const float outRms = computeRms(buf, ch, sr / 2, frames);
        return linearToDb(outRms) - linearToDb(inRms);
    };

    DspConfig bassCfg{};
    bassCfg.limiterEnabled = false;
    bassCfg.eqBassDb = 6.0f;
    const float bassAt80 = measureToneGainDb(bassCfg, 80.0);
    const float bassAt6k = measureToneGainDb(bassCfg, 6000.0);

    DspConfig midCfg{};
    midCfg.limiterEnabled = false;
    midCfg.eqMidDb = 6.0f;
    const float midAt1k = measureToneGainDb(midCfg, 1000.0);

    DspConfig trebleCfg{};
    trebleCfg.limiterEnabled = false;
    trebleCfg.eqTrebleDb = -6.0f;
    const float trebleAt8k = measureToneGainDb(trebleCfg, 8000.0);

    // Flat bypass (0, 0, 0) with limiter disabled should match bit-for-bit
    DspConfig flatCfg{};
    flatCfg.limiterEnabled = false;
    AudioPipeline flatPipe;
    flatPipe.prepare(sr, ch);
    flatPipe.updateConfig(flatCfg);
    std::vector<float> flatIn(frames * ch, 0.0f);
    generateSine(flatIn, sr, ch, 1000.0, 0.25f);
    std::vector<float> flatOut = flatIn;
    flatPipe.processInterleaved(flatOut.data(), frames);
    float maxDiff = 0.0f;
    for (size_t i = 0; i < flatIn.size(); ++i) {
        maxDiff = std::max(maxDiff, std::abs(flatOut[i] - flatIn[i]));
    }

    std::cout << "[Test 4] 3-Band EQ: Bass@80Hz=" << bassAt80 << " dB (at 6kHz=" << bassAt6k
              << " dB), Mid@1kHz=" << midAt1k << " dB, Treble@8kHz=" << trebleAt8k
              << " dB, FlatMaxDiff=" << maxDiff << "\n";

    return (bassAt80 > 4.0f && bassAt80 < 6.5f) &&
           (std::abs(bassAt6k) < 0.3f) &&
           (std::abs(midAt1k - 6.0f) < 0.25f) &&
           (trebleAt8k < -4.0f && trebleAt8k > -6.5f) &&
           (maxDiff == 0.0f);
}

bool test5_SafetyAndNanHandling() {
    constexpr uint32_t sr = 48000;
    constexpr uint32_t ch = 2;
    constexpr uint32_t frames = 4800;

    AudioPipeline pipe;
    pipe.prepare(sr, ch);
    DspConfig cfg{};
    cfg.limiterEnabled = true;
    cfg.ceilingDb = 0.0f;
    cfg.preGainDb = 12.0f;
    cfg.eqBassDb = 12.0f;
    pipe.updateConfig(cfg);

    std::vector<float> buf(frames * ch, 0.0f);
    generateSine(buf, sr, ch, 90.0, 0.9f);
    buf[100] = std::numeric_limits<float>::quiet_NaN();
    buf[101] = std::numeric_limits<float>::infinity();
    buf[250] = -std::numeric_limits<float>::infinity();

    pipe.processInterleaved(buf.data(), frames);

    float maxAbs = 0.0f;
    for (float s : buf) {
        if (!std::isfinite(s)) {
            std::cout << "[Test 5] Found non-finite output sample!\n";
            return false;
        }
        maxAbs = std::max(maxAbs, std::abs(s));
    }

    std::cout << "[Test 5] NaN/Inf & extreme boost safety: all finite, maxAbs=" << maxAbs << "\n";
    return maxAbs <= 1.0f;
}

bool test6_PubgDemoWavGeneration(const std::filesystem::path& outputDir) {
    constexpr uint32_t sr = 48000;
    constexpr uint32_t ch = 2;
    constexpr uint32_t totalSeconds = 6;
    constexpr uint32_t frames = sr * totalSeconds;

    std::mt19937 rng(2026);
    std::vector<float> original(frames * ch, 0.0f);

    // Subtle ambient wind floor (-52 dBFS)
    std::uniform_real_distribution<float> amb(-1.0f, 1.0f);
    const float ambAmp = dbToLinear(-52.0f);
    for (size_t i = 0; i < original.size(); ++i) {
        original[i] = amb(rng) * ambAmp;
    }

    const float stepAmp = dbToLinear(-28.0f);
    const float shotAmp = dbToLinear(-1.0f);

    // 0.3s - 2.3s: quiet footsteps panning left -> right
    for (int s = 0; s < 5; ++s) {
        const float pan = static_cast<float>(s) / 4.0f; // 0 (left) to 1 (right)
        const uint32_t start = static_cast<uint32_t>((0.3 + s * 0.42) * sr);
        addFootstepBurst(original, sr, start, stepAmp, 1.0f - 0.7f * pan, 0.3f + 0.7f * pan, rng);
    }

    // 2.6s - 3.6s: 3 sudden loud gunshots
    addGunshotTransient(original, sr, static_cast<uint32_t>(2.6 * sr), shotAmp, 0.95f, 0.65f, rng);
    addGunshotTransient(original, sr, static_cast<uint32_t>(3.05 * sr), shotAmp, 0.90f, 0.70f, rng);
    addGunshotTransient(original, sr, static_cast<uint32_t>(3.45 * sr), shotAmp, 0.85f, 0.75f, rng);

    // 4.1s - 5.6s: footsteps immediately audible again
    for (int s = 0; s < 4; ++s) {
        const uint32_t start = static_cast<uint32_t>((4.1 + s * 0.38) * sr);
        addFootstepBurst(original, sr, start, stepAmp, 0.5f, 0.95f, rng);
    }

    std::vector<float> processed = original;
    AudioPipeline pipe;
    pipe.prepare(sr, ch);
    DspConfig cfg{};
    cfg.bypassAll = false;
    cfg.limiterEnabled = true;
    cfg.preGainDb = 6.0f;
    cfg.ceilingDb = -12.0f;
    cfg.releaseMs = 90.0f;
    pipe.updateConfig(cfg);

    const uint32_t block = 480;
    for (uint32_t pos = 0; pos < frames; pos += block) {
        const uint32_t n = std::min(block, frames - pos);
        pipe.processInterleaved(processed.data() + static_cast<size_t>(pos) * ch, n);
    }

    const float origPeak = computePeak(original, ch, 0, frames);
    const float procPeak = computePeak(processed, ch, 0, frames);

    const auto origPath = outputDir / "pubg_sim_original.wav";
    const auto procPath = outputDir / "pubg_sim_abafado.wav";
    const bool ok1 = peakswap::tests::writeWav16(origPath, original, sr, ch);
    const bool ok2 = peakswap::tests::writeWav16(procPath, processed, sr, ch);

    std::cout << "[Test 6] PUBG Demo WAVs: origPeak=" << linearToDb(origPeak)
              << " dBFS, abafadoPeak=" << linearToDb(procPeak)
              << " dBFS (ceiling -12 dBFS) -> " << procPath.string() << "\n";

    return ok1 && ok2 && (procPeak <= dbToLinear(-12.0f) + 1.0e-4f);
}

} // namespace

int main(int argc, char** argv) {
    std::filesystem::path exeDir = ".";
    if (argc > 0 && argv && argv[0]) {
        const std::filesystem::path p(argv[0]);
        if (p.has_parent_path()) {
            exeDir = p.parent_path();
        }
    }
    const std::filesystem::path outDir = exeDir / "test_output";

    int passed = 0;
    constexpr int kTotal = 6;

    if (test1_FootstepsTransparency()) { ++passed; } else { std::cerr << "FAILED: Test 1\n"; }
    if (test2_BrickwallClampingAndRecovery()) { ++passed; } else { std::cerr << "FAILED: Test 2\n"; }
    if (test3_StereoLinkPreservation()) { ++passed; } else { std::cerr << "FAILED: Test 3\n"; }
    if (test4_ThreeBandEqAccuracy()) { ++passed; } else { std::cerr << "FAILED: Test 4\n"; }
    if (test5_SafetyAndNanHandling()) { ++passed; } else { std::cerr << "FAILED: Test 5\n"; }
    if (test6_PubgDemoWavGeneration(outDir)) { ++passed; } else { std::cerr << "FAILED: Test 6\n"; }

    std::cout << "DSP Test Summary: " << passed << "/" << kTotal << " passed.\n";
    return (passed == kTotal) ? 0 : 1;
}
