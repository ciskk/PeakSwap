#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "SimpleAudioMediaType.h"
#include "IpcProtocol.h"

#include <cmath>
#include <cstring>
#include <new>

namespace peakswap::apo {

DWORD SimpleAudioMediaType::defaultChannelMask(uint32_t channels) noexcept {
    switch (channels) {
    case 1: return 0x4u;    // FC
    case 2: return 0x3u;    // FL | FR
    case 4: return 0x33u;   // FL | FR | BL | BR
    case 6: return 0x3Fu;   // 5.1
    case 8: return 0x63Fu;  // 7.1
    default:
        return (channels < 32) ? ((1u << channels) - 1u) : 0u;
    }
}

SimpleAudioMediaType::SimpleAudioMediaType(uint32_t sampleRate, uint32_t channels, DWORD channelMask) noexcept {
    const DWORD resolvedMask = (channelMask != 0) ? channelMask : defaultChannelMask(channels);
    const WORD blockAlign = static_cast<WORD>(channels * sizeof(float));

    wfx_.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wfx_.Format.nChannels = static_cast<WORD>(channels);
    wfx_.Format.nSamplesPerSec = sampleRate;
    wfx_.Format.nAvgBytesPerSec = sampleRate * blockAlign;
    wfx_.Format.nBlockAlign = blockAlign;
    wfx_.Format.wBitsPerSample = 32;
    wfx_.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    wfx_.Samples.wValidBitsPerSample = 32;
    wfx_.dwChannelMask = resolvedMask;
    wfx_.SubFormat = kSubtypeIeeeFloat;

    uaf_.guidFormatType = kSubtypeIeeeFloat;
    uaf_.dwSamplesPerFrame = channels;
    uaf_.dwBytesPerSampleContainer = sizeof(float);
    uaf_.dwValidBitsPerSample = 32;
    uaf_.fFramesPerSecond = static_cast<FLOAT>(sampleRate);
    uaf_.dwChannelMask = resolvedMask;
}

HRESULT SimpleAudioMediaType::createFloat32(uint32_t sampleRate, uint32_t channels, DWORD channelMask, IAudioMediaType** ppOut) {
    if (!ppOut) {
        return E_POINTER;
    }
    *ppOut = nullptr;
    if (sampleRate == 0 || channels == 0) {
        return E_INVALIDARG;
    }
    auto* obj = new (std::nothrow) SimpleAudioMediaType(sampleRate, channels, channelMask);
    if (!obj) {
        return E_OUTOFMEMORY;
    }
    *ppOut = obj;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE SimpleAudioMediaType::QueryInterface(REFIID riid, void** ppvObject) {
    if (!ppvObject) {
        return E_POINTER;
    }
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioMediaType)) {
        *ppvObject = static_cast<IAudioMediaType*>(this);
        AddRef();
        return S_OK;
    }
    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE SimpleAudioMediaType::AddRef() {
    return ++refCount_;
}

ULONG STDMETHODCALLTYPE SimpleAudioMediaType::Release() {
    const ULONG next = --refCount_;
    if (next == 0) {
        delete this;
    }
    return next;
}

HRESULT STDMETHODCALLTYPE SimpleAudioMediaType::IsCompressedFormat(BOOL* pfCompressed) {
    if (!pfCompressed) {
        return E_POINTER;
    }
    *pfCompressed = FALSE;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE SimpleAudioMediaType::IsEqual(IAudioMediaType* pIAudioType, DWORD* pdwFlags) {
    if (!pIAudioType || !pdwFlags) {
        return E_POINTER;
    }
    *pdwFlags = 0;

    BOOL compressed = TRUE;
    if (FAILED(pIAudioType->IsCompressedFormat(&compressed)) || compressed) {
        return S_FALSE;
    }

    UNCOMPRESSEDAUDIOFORMAT other{};
    if (FAILED(pIAudioType->GetUncompressedAudioFormat(&other))) {
        return S_FALSE;
    }

    const bool maskEqual =
        (other.dwChannelMask == uaf_.dwChannelMask) ||
        (other.dwChannelMask == 0) ||
        (uaf_.dwChannelMask == 0);

    const bool equal =
        (other.guidFormatType == uaf_.guidFormatType) &&
        (other.dwSamplesPerFrame == uaf_.dwSamplesPerFrame) &&
        (other.dwBytesPerSampleContainer == uaf_.dwBytesPerSampleContainer) &&
        (other.dwValidBitsPerSample == uaf_.dwValidBitsPerSample) &&
        (std::abs(other.fFramesPerSecond - uaf_.fFramesPerSecond) < 0.5f) &&
        maskEqual;

    if (equal) {
        *pdwFlags = AUDIOMEDIATYPE_EQUAL_FORMAT_TYPES |
                    AUDIOMEDIATYPE_EQUAL_FORMAT_DATA |
                    AUDIOMEDIATYPE_EQUAL_FORMAT_USER_DATA;
        return S_OK;
    }
    return S_FALSE;
}

const WAVEFORMATEX* STDMETHODCALLTYPE SimpleAudioMediaType::GetAudioFormat() {
    return &wfx_.Format;
}

HRESULT STDMETHODCALLTYPE SimpleAudioMediaType::GetUncompressedAudioFormat(UNCOMPRESSEDAUDIOFORMAT* pUncompressedAudioFormat) {
    if (!pUncompressedAudioFormat) {
        return E_POINTER;
    }
    *pUncompressedAudioFormat = uaf_;
    return S_OK;
}

} // namespace peakswap::apo
