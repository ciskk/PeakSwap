#pragma once

#include <atomic>
#include <cstdint>

namespace peakswap {

inline constexpr uint32_t kSharedStateMagic = 0x50535750u; // "PSWP"
inline constexpr uint32_t kSharedStateVersion = 1u;

inline constexpr float kCeilingMinDb = -30.0f;
inline constexpr float kCeilingMaxDb = 0.0f;
inline constexpr float kCeilingDefaultDb = -14.0f;

inline constexpr float kReleaseMinMs = 30.0f;
inline constexpr float kReleaseMaxMs = 250.0f;
inline constexpr float kReleaseDefaultMs = 90.0f;

inline constexpr float kPreGainMinDb = 0.0f;
inline constexpr float kPreGainMaxDb = 12.0f;
inline constexpr float kPreGainDefaultDb = 0.0f;

inline constexpr float kEqMinDb = -12.0f;
inline constexpr float kEqMaxDb = 12.0f;
inline constexpr float kEqDefaultDb = 0.0f;

struct DspConfig {
    bool bypassAll = false;
    bool limiterEnabled = true;
    float ceilingDb = kCeilingDefaultDb;
    float releaseMs = kReleaseDefaultMs;
    float preGainDb = kPreGainDefaultDb;
    float eqBassDb = kEqDefaultDb;
    float eqMidDb = kEqDefaultDb;
    float eqTrebleDb = kEqDefaultDb;
};

struct DspTelemetry {
    float peakInLinear = 0.0f;
    float peakOutLinear = 0.0f;
    float gainReductionDb = 0.0f;
};

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324) // intentional cache-line alignment padding
#endif
struct alignas(64) SharedAudioState {
    uint32_t magic = kSharedStateMagic;
    uint32_t structVersion = kSharedStateVersion;

    // UI -> APO
    std::atomic<uint32_t> configVersion{1};
    std::atomic<uint32_t> bypassAll{1};
    std::atomic<uint32_t> limiterEnabled{1};
    std::atomic<float> ceilingDb{kCeilingDefaultDb};
    std::atomic<float> releaseMs{kReleaseDefaultMs};
    std::atomic<float> preGainDb{kPreGainDefaultDb};
    std::atomic<float> eqBassDb{kEqDefaultDb};
    std::atomic<float> eqMidDb{kEqDefaultDb};
    std::atomic<float> eqTrebleDb{kEqDefaultDb};

    // APO -> UI (60 FPS)
    std::atomic<float> peakInLinear{0.0f};
    std::atomic<float> peakOutLinear{0.0f};
    std::atomic<float> gainReductionDb{0.0f};
    std::atomic<uint32_t> sampleRate{48000};
    std::atomic<uint32_t> channelCount{2};
    std::atomic<uint64_t> heartbeatCounter{0};
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

static_assert(std::atomic<uint32_t>::is_always_lock_free, "uint32_t atomic must be lock-free");
static_assert(std::atomic<uint64_t>::is_always_lock_free, "uint64_t atomic must be lock-free");
static_assert(std::atomic<float>::is_always_lock_free, "float atomic must be lock-free");

} // namespace peakswap
