#pragma once

#include <windows.h>
#include <wtypes.h>
#include <string>
#include <string_view>

namespace peakswap {

// Fixed COM CLSID for PeakSwapAPO: {B7E31D20-9A4C-4F8E-8D52-31C9E20B88F2}
inline constexpr GUID CLSID_PeakSwapAPO = {
    0xB7E31D20u, 0x9A4Cu, 0x4F8Eu, { 0x8Du, 0x52u, 0x31u, 0xC9u, 0xE2u, 0x0Bu, 0x88u, 0xF2u }
};

inline constexpr const wchar_t* kPeakSwapApoClsidStr = L"{B7E31D20-9A4C-4F8E-8D52-31C9E20B88F2}";

// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT: {00000003-0000-0010-8000-00aa00389b71}
inline constexpr GUID kSubtypeIeeeFloat = {
    0x00000003u, 0x0000u, 0x0010u, { 0x80u, 0x00u, 0x00u, 0xAAu, 0x00u, 0x38u, 0x9Bu, 0x71u }
};

// KSDATAFORMAT_SUBTYPE_PCM: {00000001-0000-0010-8000-00aa00389b71}
inline constexpr GUID kSubtypePcm = {
    0x00000001u, 0x0000u, 0x0010u, { 0x80u, 0x00u, 0x00u, 0xAAu, 0x00u, 0x38u, 0x9Bu, 0x71u }
};

// AUDIO_SIGNALPROCESSINGMODE_DEFAULT: {C18E2F7E-933D-4965-B7D1-1EEF228D2AF3}
inline constexpr const wchar_t* kProcessingModeDefaultStr = L"{C18E2F7E-933D-4965-B7D1-1EEF228D2AF3}";

// AUDIO_EFFECT_TYPE_EQUALIZER: {6f64adc3-8211-11e2-8c70-2c27d7f001fa}
inline constexpr GUID kAudioEffectTypeEqualizer = {
    0x6F64ADC3u, 0x8211u, 0x11E2u, { 0x8Cu, 0x70u, 0x2Cu, 0x27u, 0xD7u, 0xF0u, 0x01u, 0xFAu }
};

// AUDIO_EFFECT_TYPE_LOUDNESS_EQUALIZER: {6f64adc4-8211-11e2-8c70-2c27d7f001fa}
inline constexpr GUID kAudioEffectTypeLoudnessEqualizer = {
    0x6F64ADC4u, 0x8211u, 0x11E2u, { 0x8Cu, 0x70u, 0x2Cu, 0x27u, 0xD7u, 0xF0u, 0x01u, 0xFAu }
};

// PKEY_AudioEndpoint_GUID: {1da5d803-d492-4edd-8c23-e0c0ffee7f0e}, 4
inline constexpr PROPERTYKEY kPkeyAudioEndpointGuid = {
    { 0x1DA5D803u, 0xD492u, 0x4EDDu, { 0x8Cu, 0x23u, 0xE0u, 0xC0u, 0xFFu, 0xEEu, 0x7Fu, 0x0Eu } },
    4u
};

// Registry value names under MMDevices\Audio\Render\{guid}\FxProperties
inline constexpr const wchar_t* kFxValDisableSysFx = L"{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},5";
inline constexpr const wchar_t* kFxValModeEffectClsid = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},6";
inline constexpr const wchar_t* kFxValEndpointEffectClsid = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},7";
inline constexpr const wchar_t* kFxValCompositeModeEffectClsid = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},14";
inline constexpr const wchar_t* kFxValCompositeEndpointEffectClsid = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},15";
inline constexpr const wchar_t* kFxValMfxProcessingModes = L"{d3993a3f-99c2-4402-b5ec-a92a0367664b},6";
inline constexpr const wchar_t* kFxValEfxProcessingModes = L"{d3993a3f-99c2-4402-b5ec-a92a0367664b},7";

inline constexpr const wchar_t* kInstalledApoDir = L"C:\\Program Files\\PeakSwap";
inline constexpr const wchar_t* kInstalledApoDllPath = L"C:\\Program Files\\PeakSwap\\PeakSwap.APO.dll";
inline constexpr const wchar_t* kProgramDataDir = L"C:\\ProgramData\\PeakSwap";
inline constexpr const wchar_t* kBackupDir = L"C:\\ProgramData\\PeakSwap\\backups";
inline constexpr const wchar_t* kApoTraceLogPath = L"C:\\ProgramData\\PeakSwap\\apo_trace.log";

inline std::wstring extractEndpointGuidLower(std::wstring_view rawId) {
    const size_t open = rawId.rfind(L'{');
    if (open == std::wstring_view::npos) {
        return {};
    }
    const size_t close = rawId.find(L'}', open);
    if (close == std::wstring_view::npos || close <= open + 1) {
        return {};
    }
    std::wstring guid(rawId.substr(open, close - open + 1));
    for (wchar_t& ch : guid) {
        if (ch >= L'A' && ch <= L'Z') {
            ch = static_cast<wchar_t>(ch - L'A' + L'a');
        }
    }
    return guid;
}

inline std::wstring makeGlobalSharedMemoryName(std::wstring_view endpointId) {
    const std::wstring guid = extractEndpointGuidLower(endpointId);
    if (guid.empty()) {
        return L"Global\\PeakSwap_IPC_default";
    }
    return L"Global\\PeakSwap_IPC_" + guid;
}

inline std::wstring makeLocalSharedMemoryName(std::wstring_view endpointId) {
    const std::wstring guid = extractEndpointGuidLower(endpointId);
    if (guid.empty()) {
        return L"Local\\PeakSwap_IPC_default";
    }
    return L"Local\\PeakSwap_IPC_" + guid;
}

} // namespace peakswap
