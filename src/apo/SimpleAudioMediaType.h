#pragma once

#include <windows.h>
#include <audiomediatype.h>
#include <mmreg.h>
#include <atomic>
#include <cstdint>

namespace peakswap::apo {

class SimpleAudioMediaType final : public IAudioMediaType {
public:
    static HRESULT createFloat32(uint32_t sampleRate, uint32_t channels, DWORD channelMask, IAudioMediaType** ppOut);
    static DWORD defaultChannelMask(uint32_t channels) noexcept;

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    // IAudioMediaType
    HRESULT STDMETHODCALLTYPE IsCompressedFormat(BOOL* pfCompressed) override;
    HRESULT STDMETHODCALLTYPE IsEqual(IAudioMediaType* pIAudioType, DWORD* pdwFlags) override;
    const WAVEFORMATEX* STDMETHODCALLTYPE GetAudioFormat() override;
    HRESULT STDMETHODCALLTYPE GetUncompressedAudioFormat(UNCOMPRESSEDAUDIOFORMAT* pUncompressedAudioFormat) override;

private:
    SimpleAudioMediaType(uint32_t sampleRate, uint32_t channels, DWORD channelMask) noexcept;
    ~SimpleAudioMediaType() = default;

    std::atomic<ULONG> refCount_{1};
    WAVEFORMATEXTENSIBLE wfx_{};
    UNCOMPRESSEDAUDIOFORMAT uaf_{};
};

} // namespace peakswap::apo
