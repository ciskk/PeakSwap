#pragma once

#include "AudioPipeline.h"
#include "SharedMemoryHost.h"

#include <windows.h>
#include <audioenginebaseapo.h>
#include <atomic>
#include <cstdint>

namespace peakswap::apo {

extern std::atomic<ULONG> g_apoObjectCount;

class PeakSwapAPO final
    : public IAudioProcessingObject
    , public IAudioProcessingObjectRT
    , public IAudioProcessingObjectConfiguration
    , public IAudioSystemEffects2 {
public:
    PeakSwapAPO();
    ~PeakSwapAPO();

    PeakSwapAPO(const PeakSwapAPO&) = delete;
    PeakSwapAPO& operator=(const PeakSwapAPO&) = delete;

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    // IAudioProcessingObject
    HRESULT STDMETHODCALLTYPE Reset() override;
    HRESULT STDMETHODCALLTYPE GetLatency(HNSTIME* pTime) override;
    HRESULT STDMETHODCALLTYPE GetRegistrationProperties(APO_REG_PROPERTIES** ppRegProps) override;
    HRESULT STDMETHODCALLTYPE Initialize(UINT32 cbDataSize, BYTE* pbyData) override;
    HRESULT STDMETHODCALLTYPE IsInputFormatSupported(
        IAudioMediaType* pOppositeFormat,
        IAudioMediaType* pRequestedInputFormat,
        IAudioMediaType** ppSupportedInputFormat) override;
    HRESULT STDMETHODCALLTYPE IsOutputFormatSupported(
        IAudioMediaType* pOppositeFormat,
        IAudioMediaType* pRequestedOutputFormat,
        IAudioMediaType** ppSupportedOutputFormat) override;
    HRESULT STDMETHODCALLTYPE GetInputChannelCount(UINT32* pu32ChannelCount) override;

    // IAudioProcessingObjectConfiguration
    HRESULT STDMETHODCALLTYPE LockForProcess(
        UINT32 u32NumInputConnections,
        APO_CONNECTION_DESCRIPTOR** ppInputConnections,
        UINT32 u32NumOutputConnections,
        APO_CONNECTION_DESCRIPTOR** ppOutputConnections) override;
    HRESULT STDMETHODCALLTYPE UnlockForProcess() override;

    // IAudioProcessingObjectRT
    void STDMETHODCALLTYPE APOProcess(
        UINT32 u32NumInputConnections,
        APO_CONNECTION_PROPERTY** ppInputConnections,
        UINT32 u32NumOutputConnections,
        APO_CONNECTION_PROPERTY** ppOutputConnections) override;
    UINT32 STDMETHODCALLTYPE CalcInputFrames(UINT32 u32OutputFrameCount) override;
    UINT32 STDMETHODCALLTYPE CalcOutputFrames(UINT32 u32InputFrameCount) override;

    // IAudioSystemEffects2
    HRESULT STDMETHODCALLTYPE GetEffectsList(GUID** ppEffectsIds, UINT* pcEffects, HANDLE Event) override;

private:
    HRESULT validateOrSuggestFormat(
        const char* direction,
        IAudioMediaType* pOppositeFormat,
        IAudioMediaType* pRequestedFormat,
        IAudioMediaType** ppSupportedFormat) const;

    static bool isSupportedUncompressedGeometry(const UNCOMPRESSEDAUDIOFORMAT& fmt) noexcept;
    static bool isSupportedFloatFormat(const UNCOMPRESSEDAUDIOFORMAT& fmt) noexcept;
    void pollSharedConfig() noexcept;

    std::atomic<ULONG> refCount_{1};
    IUnknown* ftm_ = nullptr;
    bool initialized_ = false;
    bool discoveryOnly_ = false;
    bool locked_ = false;
    std::atomic<bool> loggedFirstProcess_{false};

    uint32_t sampleRate_ = 48000;
    uint32_t channels_ = 2;
    uint32_t lastConfigVersion_ = 0;

    float heldPeakIn_ = 0.0f;
    float heldPeakOut_ = 0.0f;
    float heldGainReductionDb_ = 0.0f;

    SharedMemoryHost shmHost_;
    dsp::AudioPipeline pipeline_;
};

} // namespace peakswap::apo
