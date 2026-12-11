#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

namespace peakswap::tests {

inline bool writeWav16(const std::filesystem::path& path,
                       const std::vector<float>& samplesInterleaved,
                       uint32_t sampleRate,
                       uint16_t channels) {
    if (channels == 0 || sampleRate == 0 || (samplesInterleaved.size() % channels) != 0) {
        return false;
    }

    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    std::ofstream out(path, std::ios::binary);
    if (!out) {
        return false;
    }

    const uint32_t numSamples = static_cast<uint32_t>(samplesInterleaved.size());
    const uint16_t bitsPerSample = 16;
    const uint16_t blockAlign = static_cast<uint16_t>(channels * (bitsPerSample / 8));
    const uint32_t byteRate = sampleRate * blockAlign;
    const uint32_t dataSize = numSamples * sizeof(int16_t);
    const uint32_t riffSize = 36u + dataSize;
    const uint16_t audioFormat = 1; // PCM
    const uint32_t fmtSize = 16;

    auto writeU32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    auto writeU16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };

    out.write("RIFF", 4);
    writeU32(riffSize);
    out.write("WAVE", 4);

    out.write("fmt ", 4);
    writeU32(fmtSize);
    writeU16(audioFormat);
    writeU16(channels);
    writeU32(sampleRate);
    writeU32(byteRate);
    writeU16(blockAlign);
    writeU16(bitsPerSample);

    out.write("data", 4);
    writeU32(dataSize);

    std::vector<int16_t> pcm(numSamples);
    for (size_t i = 0; i < numSamples; ++i) {
        const float clamped = std::clamp(samplesInterleaved[i], -1.0f, 1.0f);
        pcm[i] = static_cast<int16_t>(std::lround(clamped * 32767.0f));
    }
    out.write(reinterpret_cast<const char*>(pcm.data()), static_cast<std::streamsize>(dataSize));
    return static_cast<bool>(out);
}

} // namespace peakswap::tests
