#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "DspUtils.h"
#include "IpcProtocol.h"
#include "SharedMemoryClient.h"
#include "SharedState.h"

#include <windows.h>
#include <audioenginebaseapo.h>
#include <audiomediatype.h>
#include <mmreg.h>
#include <propvarutil.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <vector>

namespace {

using namespace peakswap;

class TestAudioMediaType final : public IAudioMediaType {
public:
    TestAudioMediaType(uint32_t sr, uint32_t ch, GUID subtype, WORD bitsPerSample) noexcept {
        const WORD blockAlign = static_cast<WORD>(ch * (bitsPerSample / 8));
        wfx_.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        wfx_.Format.nChannels = static_cast<WORD>(ch);
        wfx_.Format.nSamplesPerSec = sr;
        wfx_.Format.nAvgBytesPerSec = sr * blockAlign;
        wfx_.Format.nBlockAlign = blockAlign;
        wfx_.Format.wBitsPerSample = bitsPerSample;
        wfx_.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
        wfx_.Samples.wValidBitsPerSample = bitsPerSample;
        wfx_.dwChannelMask = (ch == 2) ? 0x3u : ((ch < 32) ? ((1u << ch) - 1u) : 0u);
        wfx_.SubFormat = subtype;

        uaf_.guidFormatType = subtype;
        uaf_.dwSamplesPerFrame = ch;
        uaf_.dwBytesPerSampleContainer = bitsPerSample / 8;
        uaf_.dwValidBitsPerSample = bitsPerSample;
        uaf_.fFramesPerSecond = static_cast<FLOAT>(sr);
        uaf_.dwChannelMask = wfx_.dwChannelMask;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioMediaType)) {
            *ppv = static_cast<IAudioMediaType*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --ref_;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE IsCompressedFormat(BOOL* pfCompressed) override {
        if (!pfCompressed) return E_POINTER;
        *pfCompressed = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE IsEqual(IAudioMediaType* other, DWORD* pdwFlags) override {
        if (!other || !pdwFlags) return E_POINTER;
        *pdwFlags = 0;
        return S_FALSE;
    }
    const WAVEFORMATEX* STDMETHODCALLTYPE GetAudioFormat() override { return &wfx_.Format; }
    HRESULT STDMETHODCALLTYPE GetUncompressedAudioFormat(UNCOMPRESSEDAUDIOFORMAT* pOut) override {
        if (!pOut) return E_POINTER;
        *pOut = uaf_;
        return S_OK;
    }

private:
    ~TestAudioMediaType() = default;
    std::atomic<ULONG> ref_{1};
    WAVEFORMATEXTENSIBLE wfx_{};
    UNCOMPRESSEDAUDIOFORMAT uaf_{};
};

class TestEndpointPropertyStore final : public IPropertyStore {
public:
    explicit TestEndpointPropertyStore(std::wstring guidStr) : guidStr_(std::move(guidStr)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IPropertyStore)) {
            *ppv = static_cast<IPropertyStore*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --ref_;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE GetCount(DWORD* cProps) override {
        if (!cProps) return E_POINTER;
        *cProps = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetAt(DWORD, PROPERTYKEY* pkey) override {
        if (!pkey) return E_POINTER;
        *pkey = kPkeyAudioEndpointGuid;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetValue(REFPROPERTYKEY key, PROPVARIANT* pv) override {
        if (!pv) return E_POINTER;
        PropVariantInit(pv);
        if (key.fmtid == kPkeyAudioEndpointGuid.fmtid && key.pid == kPkeyAudioEndpointGuid.pid) {
            return InitPropVariantFromString(guidStr_.c_str(), pv);
        }
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetValue(REFPROPERTYKEY, REFPROPVARIANT) override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE Commit() override { return S_OK; }

private:
    ~TestEndpointPropertyStore() = default;
    std::atomic<ULONG> ref_{1};
    std::wstring guidStr_;
};

template <typename T>
void safeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

} // namespace

int main(int argc, char** argv) {
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    std::filesystem::path exeDir = ".";
    if (argc > 0 && argv && argv[0]) {
        const std::filesystem::path p(argv[0]);
        if (p.has_parent_path()) {
            exeDir = p.parent_path();
        }
    }

    const std::filesystem::path dllPath = exeDir / "PeakSwap.APO.dll";
    HMODULE hMod = LoadLibraryW(dllPath.c_str());
    if (!hMod) {
        std::cerr << "[FAIL] Could not load " << dllPath.string() << "\n";
        CoUninitialize();
        return 1;
    }

    using FnGetClassObject = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, LPVOID*);
    using FnCanUnloadNow = HRESULT(STDAPICALLTYPE*)();
    auto pGetClassObj = reinterpret_cast<FnGetClassObject>(GetProcAddress(hMod, "DllGetClassObject"));
    auto pCanUnloadNow = reinterpret_cast<FnCanUnloadNow>(GetProcAddress(hMod, "DllCanUnloadNow"));
    if (!pGetClassObj || !pCanUnloadNow) {
        std::cerr << "[FAIL] Missing COM exports in PeakSwap.APO.dll.\n";
        FreeLibrary(hMod);
        CoUninitialize();
        return 1;
    }

    bool allPassed = true;
    auto check = [&](bool cond, const char* msg) {
        if (!cond) {
            std::cerr << "[FAIL] " << msg << "\n";
            allPassed = false;
        } else {
            std::cout << "[OK] " << msg << "\n";
        }
    };

    IClassFactory* factory = nullptr;
    check(SUCCEEDED(pGetClassObj(CLSID_PeakSwapAPO, __uuidof(IClassFactory), reinterpret_cast<void**>(&factory))) && factory != nullptr,
          "DllGetClassObject returned IClassFactory");

    // 1. Discovery-only initialization + interface checks
    if (factory) {
        IAudioProcessingObject* apo = nullptr;
        check(SUCCEEDED(factory->CreateInstance(nullptr, __uuidof(IAudioProcessingObject), reinterpret_cast<void**>(&apo))) && apo != nullptr,
              "CreateInstance(IAudioProcessingObject)");

        if (apo) {
            IUnknown* unk1 = nullptr;
            IMarshal* marshal = nullptr;
            IAudioProcessingObjectRT* apoRt = nullptr;
            IAudioProcessingObjectConfiguration* apoCfg = nullptr;
            IAudioSystemEffects* sysFx = nullptr;
            IAudioSystemEffects2* sysFx2 = nullptr;

            check(SUCCEEDED(apo->QueryInterface(__uuidof(IUnknown), reinterpret_cast<void**>(&unk1))) && unk1 != nullptr, "QI IUnknown");
            check(SUCCEEDED(apo->QueryInterface(__uuidof(IMarshal), reinterpret_cast<void**>(&marshal))) && marshal != nullptr, "QI IMarshal (Free-Threaded Marshaler)");
            check(SUCCEEDED(apo->QueryInterface(__uuidof(IAudioProcessingObjectRT), reinterpret_cast<void**>(&apoRt))) && apoRt != nullptr, "QI IAudioProcessingObjectRT");
            check(SUCCEEDED(apo->QueryInterface(__uuidof(IAudioProcessingObjectConfiguration), reinterpret_cast<void**>(&apoCfg))) && apoCfg != nullptr, "QI IAudioProcessingObjectConfiguration");
            check(SUCCEEDED(apo->QueryInterface(__uuidof(IAudioSystemEffects), reinterpret_cast<void**>(&sysFx))) && sysFx != nullptr, "QI IAudioSystemEffects");
            check(SUCCEEDED(apo->QueryInterface(__uuidof(IAudioSystemEffects2), reinterpret_cast<void**>(&sysFx2))) && sysFx2 != nullptr, "QI IAudioSystemEffects2");

            APO_REG_PROPERTIES* regProps = nullptr;
            check(SUCCEEDED(apo->GetRegistrationProperties(&regProps)) && regProps != nullptr &&
                      regProps->clsid == CLSID_PeakSwapAPO &&
                      regProps->Flags == static_cast<APO_FLAG>(APO_FLAG_INPLACE | APO_FLAG_DEFAULT) &&
                      regProps->u32NumAPOInterfaces == 1,
                  "GetRegistrationProperties valid");
            if (regProps) CoTaskMemFree(regProps);

            if (sysFx2) {
                GUID* effects = nullptr;
                UINT cEffects = 0;
                check(SUCCEEDED(sysFx2->GetEffectsList(&effects, &cEffects, nullptr)) && cEffects == 2 && effects != nullptr,
                      "IAudioSystemEffects2::GetEffectsList returned 2 effects");
                if (effects) CoTaskMemFree(effects);
            }

            APOInitSystemEffects2 discInit{};
            discInit.APOInit.cbSize = sizeof(discInit);
            discInit.APOInit.clsid = CLSID_PeakSwapAPO;
            discInit.InitializeForDiscoveryOnly = TRUE;
            check(SUCCEEDED(apo->Initialize(sizeof(discInit), reinterpret_cast<BYTE*>(&discInit))),
                  "InitializeForDiscoveryOnly == TRUE");

            safeRelease(sysFx2);
            safeRelease(sysFx);
            safeRelease(apoCfg);
            safeRelease(apoRt);
            safeRelease(marshal);
            safeRelease(unk1);
            safeRelease(apo);
        }
    }

    // 2. Full initialization + Format negotiation + LockForProcess + Live IPC + APOProcess
    if (factory) {
        IAudioProcessingObject* apo = nullptr;
        IAudioProcessingObjectRT* apoRt = nullptr;
        IAudioProcessingObjectConfiguration* apoCfg = nullptr;

        factory->CreateInstance(nullptr, __uuidof(IAudioProcessingObject), reinterpret_cast<void**>(&apo));
        if (apo) {
            apo->QueryInterface(__uuidof(IAudioProcessingObjectRT), reinterpret_cast<void**>(&apoRt));
            apo->QueryInterface(__uuidof(IAudioProcessingObjectConfiguration), reinterpret_cast<void**>(&apoCfg));

            const std::wstring testEndpointId = L"{0.0.0.00000000}.{11111111-2222-3333-4444-555555555555}";
            auto* propStore = new TestEndpointPropertyStore(testEndpointId);

            APOInitSystemEffects2 init2{};
            init2.APOInit.cbSize = sizeof(init2);
            init2.APOInit.clsid = CLSID_PeakSwapAPO;
            init2.pAPOEndpointProperties = propStore;
            init2.InitializeForDiscoveryOnly = FALSE;

            check(SUCCEEDED(apo->Initialize(sizeof(init2), reinterpret_cast<BYTE*>(&init2))), "Initialize with endpoint GUID");
            propStore->Release();

            // Format negotiation (including 24-bit PCM USB headset opposite format!)
            auto* fmtFloat = new TestAudioMediaType(48000, 2, kSubtypeIeeeFloat, 32);
            auto* fmtPcm16 = new TestAudioMediaType(48000, 2, kSubtypePcm, 16);
            auto* fmtPcm24 = new TestAudioMediaType(48000, 2, kSubtypePcm, 24);
            auto* fmt16Ch = new TestAudioMediaType(48000, 16, kSubtypeIeeeFloat, 32);

            IAudioMediaType* suggested = nullptr;
            check(apo->IsInputFormatSupported(nullptr, fmtFloat, &suggested) == S_OK && suggested == fmtFloat,
                  "IsInputFormatSupported 48kHz stereo float32 -> S_OK");
            safeRelease(suggested);

            check(apo->IsInputFormatSupported(fmtPcm24, fmtFloat, &suggested) == S_OK && suggested == fmtFloat,
                  "IsInputFormatSupported (opp=24-bit PCM, req=float32) -> S_OK");
            safeRelease(suggested);

            check(apo->IsInputFormatSupported(fmtPcm24, fmtPcm24, &suggested) == S_FALSE && suggested != nullptr,
                  "IsInputFormatSupported (opp=24-bit PCM, req=24-bit PCM) -> S_FALSE with float32 suggestion");
            safeRelease(suggested);

            check(apo->IsInputFormatSupported(nullptr, fmtPcm16, &suggested) == S_FALSE && suggested != nullptr,
                  "IsInputFormatSupported 16-bit PCM -> S_FALSE with float32 suggestion");
            if (suggested) {
                UNCOMPRESSEDAUDIOFORMAT uaf{};
                suggested->GetUncompressedAudioFormat(&uaf);
                check(uaf.guidFormatType == kSubtypeIeeeFloat && uaf.dwValidBitsPerSample == 32,
                      "Suggested format is 32-bit IEEE float");
            }
            safeRelease(suggested);

            check(apo->IsOutputFormatSupported(nullptr, fmt16Ch, &suggested) == APOERR_FORMAT_NOT_SUPPORTED,
                  "IsOutputFormatSupported 16 channels -> APOERR_FORMAT_NOT_SUPPORTED");
            safeRelease(suggested);

            // LockForProcess
            constexpr uint32_t kBlockFrames = 480;
            APO_CONNECTION_DESCRIPTOR inDesc{};
            inDesc.Type = APO_CONNECTION_BUFFER_TYPE_EXTERNAL;
            inDesc.u32MaxFrameCount = kBlockFrames;
            inDesc.pFormat = fmtFloat;
            inDesc.u32Signature = APO_CONNECTION_DESCRIPTOR_SIGNATURE;

            APO_CONNECTION_DESCRIPTOR outDesc = inDesc;
            APO_CONNECTION_DESCRIPTOR* inDescs[1] = { &inDesc };
            APO_CONNECTION_DESCRIPTOR* outDescs[1] = { &outDesc };

            check(apoCfg && SUCCEEDED(apoCfg->LockForProcess(1, inDescs, 1, outDescs)), "LockForProcess 48kHz stereo");

            // Connect SharedMemoryClient to APO
            peakswap::tray::SharedMemoryClient client;
            check(client.connectForDevice(testEndpointId), "SharedMemoryClient connected to APO shared memory");

            DspConfig liveCfg{};
            liveCfg.bypassAll = false;
            liveCfg.limiterEnabled = true;
            liveCfg.ceilingDb = -14.0f;
            liveCfg.releaseMs = 90.0f;
            liveCfg.preGainDb = 6.0f;
            liveCfg.eqBassDb = 3.0f;
            check(client.pushConfig(liveCfg), "SharedMemoryClient pushed live config");

            std::vector<float> inBuf(kBlockFrames * 2, 0.0f);
            std::vector<float> outBuf(kBlockFrames * 2, 0.0f);

            APO_CONNECTION_PROPERTY inProp{};
            inProp.pBuffer = reinterpret_cast<UINT_PTR>(inBuf.data());
            inProp.u32ValidFrameCount = kBlockFrames;
            inProp.u32BufferFlags = BUFFER_SILENT;
            inProp.u32Signature = APO_CONNECTION_PROPERTY_SIGNATURE;

            APO_CONNECTION_PROPERTY outProp{};
            outProp.pBuffer = reinterpret_cast<UINT_PTR>(outBuf.data());
            outProp.u32ValidFrameCount = 0;
            outProp.u32BufferFlags = BUFFER_INVALID;
            outProp.u32Signature = APO_CONNECTION_PROPERTY_SIGNATURE;

            APO_CONNECTION_PROPERTY* inProps[1] = { &inProp };
            APO_CONNECTION_PROPERTY* outProps[1] = { &outProp };

            // Silent buffer check
            apoRt->APOProcess(1, inProps, 1, outProps);
            check(outProp.u32BufferFlags == BUFFER_SILENT, "APOProcess handles BUFFER_SILENT");

            // Test APO_CONNECTION_PROPERTY_V2_SIGNATURE ('ACP2') with live 3-Band EQ (+12 dB Bass @ 80 Hz)
            DspConfig eqCfg{};
            eqCfg.bypassAll = false;
            eqCfg.limiterEnabled = false;
            eqCfg.eqBassDb = 12.0f;
            check(client.pushConfig(eqCfg), "SharedMemoryClient pushed +12 dB Bass EQ config");

            APO_CONNECTION_PROPERTY_V2 inPropV2{};
            inPropV2.property.pBuffer = reinterpret_cast<UINT_PTR>(inBuf.data());
            inPropV2.property.u32ValidFrameCount = kBlockFrames;
            inPropV2.property.u32BufferFlags = BUFFER_VALID;
            inPropV2.property.u32Signature = APO_CONNECTION_PROPERTY_V2_SIGNATURE;

            APO_CONNECTION_PROPERTY_V2 outPropV2{};
            outPropV2.property.pBuffer = reinterpret_cast<UINT_PTR>(outBuf.data());
            outPropV2.property.u32ValidFrameCount = 0;
            outPropV2.property.u32BufferFlags = BUFFER_INVALID;
            outPropV2.property.u32Signature = APO_CONNECTION_PROPERTY_V2_SIGNATURE;

            APO_CONNECTION_PROPERTY* inPropsV2[1] = { &inPropV2.property };
            APO_CONNECTION_PROPERTY* outPropsV2[1] = { &outPropV2.property };

            constexpr double kPi = 3.14159265358979323846;
            double inSqSum = 0.0;
            double outSqSum = 0.0;
            uint64_t phaseSample = 0;
            for (int blk = 0; blk < 20; ++blk) {
                for (uint32_t f = 0; f < kBlockFrames; ++f) {
                    const float s = 0.05f * static_cast<float>(std::sin(2.0 * kPi * 80.0 * static_cast<double>(phaseSample++) / 48000.0));
                    inBuf[f * 2 + 0] = s;
                    inBuf[f * 2 + 1] = s;
                    if (blk >= 10) {
                        inSqSum += static_cast<double>(s) * static_cast<double>(s);
                    }
                }
                apoRt->APOProcess(1, inPropsV2, 1, outPropsV2);
                if (blk >= 10) {
                    for (uint32_t f = 0; f < kBlockFrames; ++f) {
                        const float o = outBuf[f * 2];
                        outSqSum += static_cast<double>(o) * static_cast<double>(o);
                    }
                }
            }
            const double eqGainDb = 10.0 * std::log10(std::max(1e-12, outSqSum) / std::max(1e-12, inSqSum));
            std::cout << "  Measured V2-signature +12dB Bass@80Hz gain=" << eqGainDb << " dB\n";
            check(outPropV2.property.u32BufferFlags == BUFFER_VALID && eqGainDb > 8.0,
                  "APOProcess (V2 signature 'ACP2') applied live +12 dB Bass EQ");

            // Gunshot transient blocks using V2 signature (-0.5 dBFS + +6 dB preGain -> strictly clamped at -14 dBFS)
            check(client.pushConfig(liveCfg), "SharedMemoryClient pushed live limiter config");
            const float shotAmp = dsp::dbToLinear(-0.5f);
            float maxOutObserved = 0.0f;
            float minObservedGrDb = 0.0f;

            for (int blk = 0; blk < 10; ++blk) {
                for (uint32_t f = 0; f < kBlockFrames; ++f) {
                    const float s = (blk < 4) ? (shotAmp * ((f % 2 == 0) ? 1.0f : -1.0f)) : 0.0f;
                    inBuf[f * 2 + 0] = s;
                    inBuf[f * 2 + 1] = s * 0.8f;
                }
                apoRt->APOProcess(1, inPropsV2, 1, outPropsV2);
                for (float v : outBuf) {
                    maxOutObserved = std::max(maxOutObserved, std::abs(v));
                }
                DspTelemetry snap{};
                uint64_t snapHb = 0;
                if (client.readTelemetry(snap, snapHb)) {
                    minObservedGrDb = std::min(minObservedGrDb, snap.gainReductionDb);
                }
            }

            HNSTIME latHns = 0;
            check(SUCCEEDED(apo->GetLatency(&latHns)) && latHns == 15000, "GetLatency == 15000 (1.5 ms)");

            const float ceilingLin = dsp::dbToLinear(-14.0f);
            check(outPropV2.property.u32BufferFlags == BUFFER_VALID && maxOutObserved <= ceilingLin + 1.0e-4f,
                  "APOProcess (V2 signature 'ACP2') clamped loud gunshots strictly <= -14 dBFS");

            DspTelemetry tel{};
            uint64_t hb = 0;
            check(client.readTelemetry(tel, hb) && hb >= 11 && minObservedGrDb <= -12.0f,
                  "SharedMemoryClient received live heartbeat & gainReductionDb");

            std::cout << "  Measured maxOut=" << maxOutObserved
                      << " (limit=" << ceilingLin << "), heartbeat=" << hb
                      << ", minGR=" << minObservedGrDb << " dB\n";

            check(apoCfg && SUCCEEDED(apoCfg->UnlockForProcess()), "UnlockForProcess");

            fmtFloat->Release();
            fmtPcm16->Release();
            fmtPcm24->Release();
            fmt16Ch->Release();
            safeRelease(apoCfg);
            safeRelease(apoRt);
            safeRelease(apo);
        }
    }

    safeRelease(factory);
    check(pCanUnloadNow() == S_OK, "DllCanUnloadNow() == S_OK (zero leaked COM references)");

    FreeLibrary(hMod);
    CoUninitialize();

    std::cout << "APO Integration Tests: " << (allPassed ? "ALL PASSED" : "FAILED") << "\n";
    return allPassed ? 0 : 1;
}
