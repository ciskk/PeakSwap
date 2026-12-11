#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "PeakSwapAPO.h"
#include "IpcProtocol.h"
#include "SimpleAudioMediaType.h"

#include <propvarutil.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>

namespace peakswap::apo {

std::atomic<ULONG> g_apoObjectCount{0};

PeakSwapAPO::PeakSwapAPO() {
    ++g_apoObjectCount;
}

PeakSwapAPO::~PeakSwapAPO() {
    shmHost_.close();
    --g_apoObjectCount;
}

HRESULT STDMETHODCALLTYPE PeakSwapAPO::QueryInterface(REFIID riid, void** ppvObject) {
    if (!ppvObject) {
        return E_POINTER;
    }

    if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioProcessingObject)) {
        *ppvObject = static_cast<IAudioProcessingObject*>(this);
        AddRef();
        return S_OK;
    }
    if (riid == __uuidof(IAudioProcessingObjectRT)) {
        *ppvObject = static_cast<IAudioProcessingObjectRT*>(this);
        AddRef();
        return S_OK;
    }
    if (riid == __uuidof(IAudioProcessingObjectConfiguration)) {
        *ppvObject = static_cast<IAudioProcessingObjectConfiguration*>(this);
        AddRef();
        return S_OK;
    }
    if (riid == __uuidof(IAudioSystemEffects)) {
        *ppvObject = static_cast<IAudioSystemEffects*>(static_cast<IAudioSystemEffects2*>(this));
        AddRef();
        return S_OK;
    }
    if (riid == __uuidof(IAudioSystemEffects2)) {
        *ppvObject = static_cast<IAudioSystemEffects2*>(this);
        AddRef();
        return S_OK;
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE PeakSwapAPO::AddRef() {
    return ++refCount_;
}

ULONG STDMETHODCALLTYPE PeakSwapAPO::Release() {
    const ULONG next = --refCount_;
    if (next == 0) {
        delete this;
    }
    return next;
}

HRESULT STDMETHODCALLTYPE PeakSwapAPO::Reset() {
    if (!initialized_) {
        return APOERR_NOT_INITIALIZED;
    }
    pipeline_.reset();
    heldPeakIn_ = 0.0f;
    heldPeakOut_ = 0.0f;
    heldGainReductionDb_ = 0.0f;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE PeakSwapAPO::GetLatency(HNSTIME* pTime) {
    if (!pTime) {
        return E_POINTER;
    }
    if (!initialized_) {
        return APOERR_NOT_INITIALIZED;
    }
    const uint32_t sr = std::max(1u, sampleRate_);
    const uint32_t latSamples = pipeline_.latencySamples();
    *pTime = (static_cast<HNSTIME>(latSamples) * 10000000LL) / static_cast<HNSTIME>(sr);
    return S_OK;
}

HRESULT STDMETHODCALLTYPE PeakSwapAPO::GetRegistrationProperties(APO_REG_PROPERTIES** ppRegProps) {
    if (!ppRegProps) {
        return E_POINTER;
    }
    *ppRegProps = nullptr;

    auto* props = static_cast<APO_REG_PROPERTIES*>(CoTaskMemAlloc(sizeof(APO_REG_PROPERTIES)));
    if (!props) {
        return E_OUTOFMEMORY;
    }
    std::memset(props, 0, sizeof(APO_REG_PROPERTIES));

    props->clsid = CLSID_PeakSwapAPO;
    props->Flags = static_cast<APO_FLAG>(APO_FLAG_INPLACE | APO_FLAG_DEFAULT);
    wcsncpy_s(props->szFriendlyName, L"PeakSwap APO", _TRUNCATE);
    wcsncpy_s(props->szCopyrightInfo, L"PeakSwap", _TRUNCATE);
    props->u32MajorVersion = 1;
    props->u32MinorVersion = 0;
    props->u32MinInputConnections = 1;
    props->u32MaxInputConnections = 1;
    props->u32MinOutputConnections = 1;
    props->u32MaxOutputConnections = 1;
    props->u32MaxInstances = 0xFFFFFFFFu;
    props->u32NumAPOInterfaces = 1;
    props->iidAPOInterfaceList[0] = __uuidof(IAudioProcessingObject);

    *ppRegProps = props;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE PeakSwapAPO::Initialize(UINT32 cbDataSize, BYTE* pbyData) {
    if (initialized_) {
        return APOERR_ALREADY_INITIALIZED;
    }
    if (!pbyData || cbDataSize < sizeof(APOInitBaseStruct)) {
        return E_INVALIDARG;
    }

    const auto* baseInit = reinterpret_cast<const APOInitBaseStruct*>(pbyData);
    if (baseInit->clsid != CLSID_PeakSwapAPO) {
        return APOERR_INVALID_APO_CLSID;
    }

    if (cbDataSize >= sizeof(APOInitSystemEffects2)) {
        const auto* sysFx2 = reinterpret_cast<const APOInitSystemEffects2*>(pbyData);
        if (sysFx2->InitializeForDiscoveryOnly) {
            discoveryOnly_ = true;
            initialized_ = true;
            return S_OK;
        }
    }

    std::wstring endpointGuid;
    if (cbDataSize >= sizeof(APOInitSystemEffects)) {
        const auto* sysFx = reinterpret_cast<const APOInitSystemEffects*>(pbyData);
        if (sysFx->pAPOEndpointProperties) {
            PROPVARIANT pv{};
            PropVariantInit(&pv);
            if (SUCCEEDED(sysFx->pAPOEndpointProperties->GetValue(kPkeyAudioEndpointGuid, &pv)) &&
                pv.vt == VT_LPWSTR && pv.pwszVal) {
                endpointGuid = pv.pwszVal;
            }
            PropVariantClear(&pv);
        }

        if (endpointGuid.empty() && sysFx->pDeviceCollection) {
            UINT count = 0;
            if (SUCCEEDED(sysFx->pDeviceCollection->GetCount(&count)) && count > 0) {
                IMMDevice* dev = nullptr;
                if (SUCCEEDED(sysFx->pDeviceCollection->Item(0, &dev)) && dev) {
                    LPWSTR rawId = nullptr;
                    if (SUCCEEDED(dev->GetId(&rawId)) && rawId) {
                        endpointGuid = rawId;
                        CoTaskMemFree(rawId);
                    }
                    dev->Release();
                }
            }
        }
    }

    shmHost_.openOrCreate(endpointGuid);
    lastConfigVersion_ = 0;
    initialized_ = true;
    return S_OK;
}

bool PeakSwapAPO::isSupportedFloatFormat(const UNCOMPRESSEDAUDIOFORMAT& fmt) noexcept {
    return (fmt.guidFormatType == kSubtypeIeeeFloat) &&
           (fmt.dwBytesPerSampleContainer == sizeof(float)) &&
           (fmt.dwValidBitsPerSample == 32u) &&
           (fmt.dwSamplesPerFrame >= 1u) &&
           (fmt.dwSamplesPerFrame <= dsp::kMaxChannels) &&
           (fmt.fFramesPerSecond >= 8000.0f) &&
           (fmt.fFramesPerSecond <= 384000.0f);
}

HRESULT PeakSwapAPO::validateOrSuggestFormat(
    IAudioMediaType* pOppositeFormat,
    IAudioMediaType* pRequestedFormat,
    IAudioMediaType** ppSupportedFormat) const {
    if (ppSupportedFormat) {
        *ppSupportedFormat = nullptr;
    }
    if (!pRequestedFormat || !ppSupportedFormat) {
        return E_POINTER;
    }

    BOOL reqCompressed = TRUE;
    if (FAILED(pRequestedFormat->IsCompressedFormat(&reqCompressed)) || reqCompressed) {
        return APOERR_FORMAT_NOT_SUPPORTED;
    }

    UNCOMPRESSEDAUDIOFORMAT reqFmt{};
    if (FAILED(pRequestedFormat->GetUncompressedAudioFormat(&reqFmt))) {
        return APOERR_FORMAT_NOT_SUPPORTED;
    }

    if (pOppositeFormat) {
        BOOL oppCompressed = TRUE;
        if (FAILED(pOppositeFormat->IsCompressedFormat(&oppCompressed)) || oppCompressed) {
            return APOERR_FORMAT_NOT_SUPPORTED;
        }
        UNCOMPRESSEDAUDIOFORMAT oppFmt{};
        if (FAILED(pOppositeFormat->GetUncompressedAudioFormat(&oppFmt)) || !isSupportedFloatFormat(oppFmt)) {
            return APOERR_FORMAT_NOT_SUPPORTED;
        }

        const bool exactWithOpposite =
            isSupportedFloatFormat(reqFmt) &&
            (reqFmt.dwSamplesPerFrame == oppFmt.dwSamplesPerFrame) &&
            (std::abs(reqFmt.fFramesPerSecond - oppFmt.fFramesPerSecond) < 0.5f) &&
            (oppFmt.dwChannelMask == 0 || reqFmt.dwChannelMask == oppFmt.dwChannelMask);

        if (exactWithOpposite) {
            pRequestedFormat->AddRef();
            *ppSupportedFormat = pRequestedFormat;
            return S_OK;
        }

        const uint32_t targetRate = static_cast<uint32_t>(std::lround(oppFmt.fFramesPerSecond));
        const HRESULT hrCreate = SimpleAudioMediaType::createFloat32(
            targetRate, oppFmt.dwSamplesPerFrame, oppFmt.dwChannelMask, ppSupportedFormat);
        return SUCCEEDED(hrCreate) ? S_FALSE : hrCreate;
    }

    if (reqFmt.dwSamplesPerFrame < 1u || reqFmt.dwSamplesPerFrame > dsp::kMaxChannels ||
        reqFmt.fFramesPerSecond < 8000.0f || reqFmt.fFramesPerSecond > 384000.0f) {
        return APOERR_FORMAT_NOT_SUPPORTED;
    }

    if (isSupportedFloatFormat(reqFmt)) {
        pRequestedFormat->AddRef();
        *ppSupportedFormat = pRequestedFormat;
        return S_OK;
    }

    const uint32_t targetRate = static_cast<uint32_t>(std::lround(reqFmt.fFramesPerSecond));
    const HRESULT hrCreate = SimpleAudioMediaType::createFloat32(
        targetRate, reqFmt.dwSamplesPerFrame, reqFmt.dwChannelMask, ppSupportedFormat);
    return SUCCEEDED(hrCreate) ? S_FALSE : hrCreate;
}

HRESULT STDMETHODCALLTYPE PeakSwapAPO::IsInputFormatSupported(
    IAudioMediaType* pOppositeFormat,
    IAudioMediaType* pRequestedInputFormat,
    IAudioMediaType** ppSupportedInputFormat) {
    return validateOrSuggestFormat(pOppositeFormat, pRequestedInputFormat, ppSupportedInputFormat);
}

HRESULT STDMETHODCALLTYPE PeakSwapAPO::IsOutputFormatSupported(
    IAudioMediaType* pOppositeFormat,
    IAudioMediaType* pRequestedOutputFormat,
    IAudioMediaType** ppSupportedOutputFormat) {
    return validateOrSuggestFormat(pOppositeFormat, pRequestedOutputFormat, ppSupportedOutputFormat);
}

HRESULT STDMETHODCALLTYPE PeakSwapAPO::GetInputChannelCount(UINT32* pu32ChannelCount) {
    if (!pu32ChannelCount) {
        return E_POINTER;
    }
    if (!initialized_) {
        return APOERR_NOT_INITIALIZED;
    }
    *pu32ChannelCount = channels_;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE PeakSwapAPO::LockForProcess(
    UINT32 u32NumInputConnections,
    APO_CONNECTION_DESCRIPTOR** ppInputConnections,
    UINT32 u32NumOutputConnections,
    APO_CONNECTION_DESCRIPTOR** ppOutputConnections) {
    if (!initialized_) {
        return APOERR_NOT_INITIALIZED;
    }
    if (locked_) {
        return APOERR_APO_LOCKED;
    }
    if (u32NumInputConnections != 1 || u32NumOutputConnections != 1 ||
        !ppInputConnections || !ppOutputConnections ||
        !ppInputConnections[0] || !ppOutputConnections[0]) {
        return APOERR_NUM_CONNECTIONS_INVALID;
    }

    const APO_CONNECTION_DESCRIPTOR* inDesc = ppInputConnections[0];
    const APO_CONNECTION_DESCRIPTOR* outDesc = ppOutputConnections[0];
    if (inDesc->u32Signature != APO_CONNECTION_DESCRIPTOR_SIGNATURE ||
        outDesc->u32Signature != APO_CONNECTION_DESCRIPTOR_SIGNATURE) {
        return E_INVALIDARG;
    }
    if (!inDesc->pFormat || !outDesc->pFormat) {
        return APOERR_INVALID_CONNECTION_FORMAT;
    }

    UNCOMPRESSEDAUDIOFORMAT inFmt{};
    UNCOMPRESSEDAUDIOFORMAT outFmt{};
    if (FAILED(inDesc->pFormat->GetUncompressedAudioFormat(&inFmt)) ||
        FAILED(outDesc->pFormat->GetUncompressedAudioFormat(&outFmt)) ||
        !isSupportedFloatFormat(inFmt) ||
        !isSupportedFloatFormat(outFmt)) {
        return APOERR_INVALID_CONNECTION_FORMAT;
    }

    if (inFmt.dwSamplesPerFrame != outFmt.dwSamplesPerFrame ||
        std::abs(inFmt.fFramesPerSecond - outFmt.fFramesPerSecond) >= 0.5f) {
        return APOERR_INVALID_CONNECTION_FORMAT;
    }

    sampleRate_ = static_cast<uint32_t>(std::lround(inFmt.fFramesPerSecond));
    channels_ = inFmt.dwSamplesPerFrame;

    pipeline_.prepare(sampleRate_, channels_);
    lastConfigVersion_ = 0;
    pollSharedConfig();

    if (SharedAudioState* st = shmHost_.state()) {
        if (st->magic == kSharedStateMagic) {
            st->sampleRate.store(sampleRate_, std::memory_order_relaxed);
            st->channelCount.store(channels_, std::memory_order_relaxed);
        }
    }

    heldPeakIn_ = 0.0f;
    heldPeakOut_ = 0.0f;
    heldGainReductionDb_ = 0.0f;
    locked_ = true;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE PeakSwapAPO::UnlockForProcess() {
    if (!locked_) {
        return APOERR_ALREADY_UNLOCKED;
    }
    locked_ = false;
    return S_OK;
}

void PeakSwapAPO::pollSharedConfig() noexcept {
    SharedAudioState* st = shmHost_.state();
    if (!st || st->magic != kSharedStateMagic) {
        return;
    }

    st->heartbeatCounter.fetch_add(1, std::memory_order_relaxed);

    const uint32_t ver = st->configVersion.load(std::memory_order_acquire);
    if (ver != lastConfigVersion_) {
        DspConfig cfg{};
        cfg.bypassAll = (st->bypassAll.load(std::memory_order_relaxed) != 0);
        cfg.limiterEnabled = (st->limiterEnabled.load(std::memory_order_relaxed) != 0);
        cfg.ceilingDb = st->ceilingDb.load(std::memory_order_relaxed);
        cfg.releaseMs = st->releaseMs.load(std::memory_order_relaxed);
        cfg.preGainDb = st->preGainDb.load(std::memory_order_relaxed);
        cfg.eqBassDb = st->eqBassDb.load(std::memory_order_relaxed);
        cfg.eqMidDb = st->eqMidDb.load(std::memory_order_relaxed);
        cfg.eqTrebleDb = st->eqTrebleDb.load(std::memory_order_relaxed);

        pipeline_.updateConfig(cfg);
        lastConfigVersion_ = ver;
    }
}

void STDMETHODCALLTYPE PeakSwapAPO::APOProcess(
    UINT32 u32NumInputConnections,
    APO_CONNECTION_PROPERTY** ppInputConnections,
    UINT32 u32NumOutputConnections,
    APO_CONNECTION_PROPERTY** ppOutputConnections) {
    if (!locked_ || u32NumInputConnections == 0 || u32NumOutputConnections == 0 ||
        !ppInputConnections || !ppOutputConnections ||
        !ppInputConnections[0] || !ppOutputConnections[0]) {
        return;
    }

    const APO_CONNECTION_PROPERTY* inProp = ppInputConnections[0];
    APO_CONNECTION_PROPERTY* outProp = ppOutputConnections[0];

    if (inProp->u32Signature != APO_CONNECTION_PROPERTY_SIGNATURE ||
        outProp->u32Signature != APO_CONNECTION_PROPERTY_SIGNATURE) {
        return;
    }

    pollSharedConfig();

    const UINT32 frameCount = inProp->u32ValidFrameCount;
    outProp->u32ValidFrameCount = frameCount;

    if (inProp->u32BufferFlags == BUFFER_INVALID) {
        outProp->u32BufferFlags = BUFFER_INVALID;
        return;
    }

    if (inProp->u32BufferFlags == BUFFER_SILENT || frameCount == 0 || !inProp->pBuffer || !outProp->pBuffer) {
        heldPeakIn_ *= 0.88f;
        heldPeakOut_ *= 0.88f;
        heldGainReductionDb_ *= 0.88f;
        if (heldGainReductionDb_ > -0.05f) {
            heldGainReductionDb_ = 0.0f;
        }

        if (SharedAudioState* st = shmHost_.state()) {
            if (st->magic == kSharedStateMagic) {
                st->peakInLinear.store(heldPeakIn_, std::memory_order_relaxed);
                st->peakOutLinear.store(heldPeakOut_, std::memory_order_relaxed);
                st->gainReductionDb.store(heldGainReductionDb_, std::memory_order_relaxed);
            }
        }

        outProp->u32BufferFlags = BUFFER_SILENT;
        return;
    }

    const auto* inBuf = reinterpret_cast<const float*>(inProp->pBuffer);
    auto* outBuf = reinterpret_cast<float*>(outProp->pBuffer);
    if (inBuf != outBuf) {
        std::memcpy(outBuf, inBuf, static_cast<size_t>(frameCount) * channels_ * sizeof(float));
    }

    const DspTelemetry tel = pipeline_.processInterleaved(outBuf, frameCount);

    heldPeakIn_ = std::max(tel.peakInLinear, heldPeakIn_ * 0.88f);
    heldPeakOut_ = std::max(tel.peakOutLinear, heldPeakOut_ * 0.88f);
    if (tel.gainReductionDb < heldGainReductionDb_) {
        heldGainReductionDb_ = tel.gainReductionDb;
    } else {
        heldGainReductionDb_ *= 0.88f;
        if (heldGainReductionDb_ > -0.05f) {
            heldGainReductionDb_ = 0.0f;
        }
    }

    if (SharedAudioState* st = shmHost_.state()) {
        if (st->magic == kSharedStateMagic) {
            st->peakInLinear.store(heldPeakIn_, std::memory_order_relaxed);
            st->peakOutLinear.store(heldPeakOut_, std::memory_order_relaxed);
            st->gainReductionDb.store(heldGainReductionDb_, std::memory_order_relaxed);
        }
    }

    outProp->u32BufferFlags = BUFFER_VALID;
}

UINT32 STDMETHODCALLTYPE PeakSwapAPO::CalcInputFrames(UINT32 u32OutputFrameCount) {
    return u32OutputFrameCount;
}

UINT32 STDMETHODCALLTYPE PeakSwapAPO::CalcOutputFrames(UINT32 u32InputFrameCount) {
    return u32InputFrameCount;
}

HRESULT STDMETHODCALLTYPE PeakSwapAPO::GetEffectsList(GUID** ppEffectsIds, UINT* pcEffects, HANDLE) {
    if (!ppEffectsIds || !pcEffects) {
        return E_POINTER;
    }
    *ppEffectsIds = nullptr;
    *pcEffects = 0;

    constexpr UINT kNumEffects = 2;
    auto* guids = static_cast<GUID*>(CoTaskMemAlloc(sizeof(GUID) * kNumEffects));
    if (!guids) {
        return E_OUTOFMEMORY;
    }
    guids[0] = kAudioEffectTypeLoudnessEqualizer;
    guids[1] = kAudioEffectTypeEqualizer;

    *ppEffectsIds = guids;
    *pcEffects = kNumEffects;
    return S_OK;
}

} // namespace peakswap::apo
