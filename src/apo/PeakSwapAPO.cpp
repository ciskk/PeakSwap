#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "PeakSwapAPO.h"
#include "IpcProtocol.h"
#include "SimpleAudioMediaType.h"

#include <propvarutil.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace peakswap::apo {

namespace {

void appendApoTrace(const char* fmt, ...) noexcept {
    HANDLE hFile = CreateFileW(
        kApoTraceLogPath,
        FILE_APPEND_DATA | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return;
    }

    LARGE_INTEGER sz{};
    if (GetFileSizeEx(hFile, &sz) && sz.QuadPart > 262144) {
        CloseHandle(hFile);
        return;
    }

    char msgBuf[512]{};
    va_list args;
    va_start(args, fmt);
    const int msgLen = std::vsnprintf(msgBuf, sizeof(msgBuf), fmt, args);
    va_end(args);

    if (msgLen > 0) {
        char lineBuf[600]{};
        const int lineLen = std::snprintf(
            lineBuf,
            sizeof(lineBuf),
            "[pid=%lu t=%llu] %s\r\n",
            static_cast<unsigned long>(GetCurrentProcessId()),
            static_cast<unsigned long long>(GetTickCount64()),
            msgBuf);
        if (lineLen > 0) {
            DWORD written = 0;
            WriteFile(hFile, lineBuf, static_cast<DWORD>(lineLen), &written, nullptr);
        }
    }

    CloseHandle(hFile);
}

const char* subtypeTag(const GUID& g) noexcept {
    if (g == kSubtypeIeeeFloat) return "FLOAT32";
    if (g == kSubtypePcm) return "PCM";
    return "OTHER";
}

} // namespace

std::atomic<ULONG> g_apoObjectCount{0};

PeakSwapAPO::PeakSwapAPO() {
    ++g_apoObjectCount;
    CoCreateFreeThreadedMarshaler(static_cast<IAudioProcessingObject*>(this), &ftm_);
}

PeakSwapAPO::~PeakSwapAPO() {
    if (ftm_) {
        ftm_->Release();
        ftm_ = nullptr;
    }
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
    if (riid == IID_IMarshal && ftm_) {
        return ftm_->QueryInterface(riid, ppvObject);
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
        appendApoTrace("Initialize FAILED: invalid args cb=%u", cbDataSize);
        return E_INVALIDARG;
    }

    const auto* baseInit = reinterpret_cast<const APOInitBaseStruct*>(pbyData);
    if (baseInit->clsid != CLSID_PeakSwapAPO) {
        appendApoTrace("Initialize FAILED: wrong CLSID");
        return APOERR_INVALID_APO_CLSID;
    }

    if (cbDataSize >= sizeof(APOInitSystemEffects2)) {
        const auto* sysFx2 = reinterpret_cast<const APOInitSystemEffects2*>(pbyData);
        if (sysFx2->InitializeForDiscoveryOnly) {
            discoveryOnly_ = true;
            initialized_ = true;
            appendApoTrace("Initialize discoveryOnly=1 cb=%u -> S_OK", cbDataSize);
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
                std::wstring firstValid;
                for (UINT i = 0; i < count; ++i) {
                    IMMDevice* dev = nullptr;
                    if (SUCCEEDED(sysFx->pDeviceCollection->Item(i, &dev)) && dev) {
                        LPWSTR rawId = nullptr;
                        if (SUCCEEDED(dev->GetId(&rawId)) && rawId) {
                            std::wstring idStr(rawId);
                            CoTaskMemFree(rawId);
                            if (idStr.rfind(L"{0.0.0.", 0) == 0) {
                                endpointGuid = std::move(idStr);
                                dev->Release();
                                break;
                            }
                            if (firstValid.empty() && !extractEndpointGuidLower(idStr).empty()) {
                                firstValid = std::move(idStr);
                            }
                        }
                        dev->Release();
                    }
                }
                if (endpointGuid.empty()) {
                    endpointGuid = std::move(firstValid);
                }
            }
        }
    }

    const bool shmOk = shmHost_.openOrCreate(endpointGuid);
    const std::wstring normGuid = extractEndpointGuidLower(endpointGuid);
    appendApoTrace(
        "Initialize cb=%u guid='%ls' shmOk=%d localFallback=%d",
        cbDataSize,
        normGuid.empty() ? L"<default>" : normGuid.c_str(),
        shmOk ? 1 : 0,
        shmHost_.isUsingLocalFallback() ? 1 : 0);

    lastConfigVersion_ = 0;
    initialized_ = true;
    return S_OK;
}

bool PeakSwapAPO::isSupportedUncompressedGeometry(const UNCOMPRESSEDAUDIOFORMAT& fmt) noexcept {
    return (fmt.dwSamplesPerFrame >= 1u) &&
           (fmt.dwSamplesPerFrame <= dsp::kMaxChannels) &&
           (fmt.fFramesPerSecond >= 8000.0f) &&
           (fmt.fFramesPerSecond <= 384000.0f);
}

bool PeakSwapAPO::isSupportedFloatFormat(const UNCOMPRESSEDAUDIOFORMAT& fmt) noexcept {
    return (fmt.guidFormatType == kSubtypeIeeeFloat) &&
           (fmt.dwBytesPerSampleContainer == sizeof(float)) &&
           (fmt.dwValidBitsPerSample == 32u) &&
           isSupportedUncompressedGeometry(fmt);
}

HRESULT PeakSwapAPO::validateOrSuggestFormat(
    const char* direction,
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
        appendApoTrace("%s FAILED: compressed requested format", direction);
        return APOERR_FORMAT_NOT_SUPPORTED;
    }

    UNCOMPRESSEDAUDIOFORMAT reqFmt{};
    if (FAILED(pRequestedFormat->GetUncompressedAudioFormat(&reqFmt))) {
        appendApoTrace("%s FAILED: GetUncompressedAudioFormat(req)", direction);
        return APOERR_FORMAT_NOT_SUPPORTED;
    }

    if (pOppositeFormat) {
        BOOL oppCompressed = TRUE;
        if (FAILED(pOppositeFormat->IsCompressedFormat(&oppCompressed)) || oppCompressed) {
            appendApoTrace("%s FAILED: compressed opposite format", direction);
            return APOERR_FORMAT_NOT_SUPPORTED;
        }
        UNCOMPRESSEDAUDIOFORMAT oppFmt{};
        if (FAILED(pOppositeFormat->GetUncompressedAudioFormat(&oppFmt)) || !isSupportedUncompressedGeometry(oppFmt)) {
            appendApoTrace(
                "%s FAILED: unsupported opposite ch=%u sr=%.0f",
                direction, oppFmt.dwSamplesPerFrame, oppFmt.fFramesPerSecond);
            return APOERR_FORMAT_NOT_SUPPORTED;
        }

        const bool maskCompatible =
            (oppFmt.dwChannelMask == 0) ||
            (reqFmt.dwChannelMask == 0) ||
            (reqFmt.dwChannelMask == oppFmt.dwChannelMask);

        const bool exactWithOpposite =
            isSupportedFloatFormat(reqFmt) &&
            (reqFmt.dwSamplesPerFrame == oppFmt.dwSamplesPerFrame) &&
            (std::abs(reqFmt.fFramesPerSecond - oppFmt.fFramesPerSecond) < 0.5f) &&
            maskCompatible;

        if (exactWithOpposite) {
            pRequestedFormat->AddRef();
            *ppSupportedFormat = pRequestedFormat;
            appendApoTrace(
                "%s S_OK (opp=%s/%uch/%.0fHz/%ubits, req=%s/%uch/%.0fHz/%ubits)",
                direction,
                subtypeTag(oppFmt.guidFormatType), oppFmt.dwSamplesPerFrame, oppFmt.fFramesPerSecond, oppFmt.dwValidBitsPerSample,
                subtypeTag(reqFmt.guidFormatType), reqFmt.dwSamplesPerFrame, reqFmt.fFramesPerSecond, reqFmt.dwValidBitsPerSample);
            return S_OK;
        }

        const uint32_t targetRate = static_cast<uint32_t>(std::lround(oppFmt.fFramesPerSecond));
        const HRESULT hrCreate = SimpleAudioMediaType::createFloat32(
            targetRate, oppFmt.dwSamplesPerFrame, oppFmt.dwChannelMask, ppSupportedFormat);
        const HRESULT hrOut = SUCCEEDED(hrCreate) ? S_FALSE : hrCreate;
        appendApoTrace(
            "%s -> 0x%08lX (opp=%s/%uch/%.0fHz/%ubits, req=%s/%uch/%.0fHz/%ubits)",
            direction,
            static_cast<unsigned long>(hrOut),
            subtypeTag(oppFmt.guidFormatType), oppFmt.dwSamplesPerFrame, oppFmt.fFramesPerSecond, oppFmt.dwValidBitsPerSample,
            subtypeTag(reqFmt.guidFormatType), reqFmt.dwSamplesPerFrame, reqFmt.fFramesPerSecond, reqFmt.dwValidBitsPerSample);
        return hrOut;
    }

    if (!isSupportedUncompressedGeometry(reqFmt)) {
        appendApoTrace(
            "%s FAILED (no opp): req=%s/%uch/%.0fHz/%ubits",
            direction,
            subtypeTag(reqFmt.guidFormatType), reqFmt.dwSamplesPerFrame, reqFmt.fFramesPerSecond, reqFmt.dwValidBitsPerSample);
        return APOERR_FORMAT_NOT_SUPPORTED;
    }

    if (isSupportedFloatFormat(reqFmt)) {
        pRequestedFormat->AddRef();
        *ppSupportedFormat = pRequestedFormat;
        appendApoTrace(
            "%s S_OK (no opp): req=%s/%uch/%.0fHz/%ubits",
            direction,
            subtypeTag(reqFmt.guidFormatType), reqFmt.dwSamplesPerFrame, reqFmt.fFramesPerSecond, reqFmt.dwValidBitsPerSample);
        return S_OK;
    }

    const uint32_t targetRate = static_cast<uint32_t>(std::lround(reqFmt.fFramesPerSecond));
    const HRESULT hrCreate = SimpleAudioMediaType::createFloat32(
        targetRate, reqFmt.dwSamplesPerFrame, reqFmt.dwChannelMask, ppSupportedFormat);
    const HRESULT hrOut = SUCCEEDED(hrCreate) ? S_FALSE : hrCreate;
    appendApoTrace(
        "%s -> 0x%08lX (no opp): req=%s/%uch/%.0fHz/%ubits",
        direction,
        static_cast<unsigned long>(hrOut),
        subtypeTag(reqFmt.guidFormatType), reqFmt.dwSamplesPerFrame, reqFmt.fFramesPerSecond, reqFmt.dwValidBitsPerSample);
    return hrOut;
}

HRESULT STDMETHODCALLTYPE PeakSwapAPO::IsInputFormatSupported(
    IAudioMediaType* pOppositeFormat,
    IAudioMediaType* pRequestedInputFormat,
    IAudioMediaType** ppSupportedInputFormat) {
    return validateOrSuggestFormat("IsInputFormatSupported", pOppositeFormat, pRequestedInputFormat, ppSupportedInputFormat);
}

HRESULT STDMETHODCALLTYPE PeakSwapAPO::IsOutputFormatSupported(
    IAudioMediaType* pOppositeFormat,
    IAudioMediaType* pRequestedOutputFormat,
    IAudioMediaType** ppSupportedOutputFormat) {
    return validateOrSuggestFormat("IsOutputFormatSupported", pOppositeFormat, pRequestedOutputFormat, ppSupportedOutputFormat);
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
        appendApoTrace("LockForProcess FAILED: connections in=%u out=%u", u32NumInputConnections, u32NumOutputConnections);
        return APOERR_NUM_CONNECTIONS_INVALID;
    }

    const APO_CONNECTION_DESCRIPTOR* inDesc = ppInputConnections[0];
    const APO_CONNECTION_DESCRIPTOR* outDesc = ppOutputConnections[0];
    if (inDesc->u32Signature != APO_CONNECTION_DESCRIPTOR_SIGNATURE ||
        outDesc->u32Signature != APO_CONNECTION_DESCRIPTOR_SIGNATURE) {
        appendApoTrace("LockForProcess FAILED: bad descriptor signature");
        return E_INVALIDARG;
    }
    if (!inDesc->pFormat || !outDesc->pFormat) {
        appendApoTrace("LockForProcess FAILED: null pFormat");
        return APOERR_INVALID_CONNECTION_FORMAT;
    }

    UNCOMPRESSEDAUDIOFORMAT inFmt{};
    UNCOMPRESSEDAUDIOFORMAT outFmt{};
    if (FAILED(inDesc->pFormat->GetUncompressedAudioFormat(&inFmt)) ||
        FAILED(outDesc->pFormat->GetUncompressedAudioFormat(&outFmt)) ||
        !isSupportedFloatFormat(inFmt) ||
        !isSupportedFloatFormat(outFmt)) {
        appendApoTrace("LockForProcess FAILED: non-float32 format");
        return APOERR_INVALID_CONNECTION_FORMAT;
    }

    if (inFmt.dwSamplesPerFrame != outFmt.dwSamplesPerFrame ||
        std::abs(inFmt.fFramesPerSecond - outFmt.fFramesPerSecond) >= 0.5f) {
        appendApoTrace("LockForProcess FAILED: in/out mismatch");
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
    loggedFirstProcess_.store(false, std::memory_order_relaxed);
    locked_ = true;

    appendApoTrace("LockForProcess S_OK sr=%u ch=%u maxFrames=%u", sampleRate_, channels_, inDesc->u32MaxFrameCount);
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

    const bool validInSig = (inProp->u32Signature == APO_CONNECTION_PROPERTY_SIGNATURE) ||
                            (inProp->u32Signature == APO_CONNECTION_PROPERTY_V2_SIGNATURE);
    const bool validOutSig = (outProp->u32Signature == APO_CONNECTION_PROPERTY_SIGNATURE) ||
                             (outProp->u32Signature == APO_CONNECTION_PROPERTY_V2_SIGNATURE);
    if (!validInSig || !validOutSig) {
        return;
    }

    if (!loggedFirstProcess_.exchange(true, std::memory_order_relaxed)) {
        appendApoTrace(
            "APOProcess first frame: sigIn=0x%08lX sigOut=0x%08lX flags=%d frames=%u shm=%d",
            static_cast<unsigned long>(inProp->u32Signature),
            static_cast<unsigned long>(outProp->u32Signature),
            static_cast<int>(inProp->u32BufferFlags),
            inProp->u32ValidFrameCount,
            shmHost_.state() ? 1 : 0);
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
