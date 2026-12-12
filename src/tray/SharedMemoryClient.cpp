#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "SharedMemoryClient.h"
#include "IpcProtocol.h"

#include <algorithm>
#include <cwctype>
#include <vector>

namespace peakswap::tray {

namespace {

bool equalsInsensitive(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) {
            return false;
        }
    }
    return true;
}

bool regReadString(HKEY hKey, const wchar_t* name, std::wstring& out) {
    out.clear();
    DWORD type = 0;
    DWORD bytes = 0;
    if (RegQueryValueExW(hKey, name, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS) {
        return false;
    }
    if ((type != REG_SZ && type != REG_EXPAND_SZ) || bytes < sizeof(wchar_t)) {
        return false;
    }
    std::wstring buf(bytes / sizeof(wchar_t), L'\0');
    if (RegQueryValueExW(hKey, name, nullptr, &type, reinterpret_cast<BYTE*>(buf.data()), &bytes) != ERROR_SUCCESS) {
        return false;
    }
    while (!buf.empty() && buf.back() == L'\0') {
        buf.pop_back();
    }
    out = std::move(buf);
    return true;
}

bool regReadMultiStringContains(HKEY hKey, const wchar_t* name, std::wstring_view target) {
    DWORD type = 0;
    DWORD bytes = 0;
    if (RegQueryValueExW(hKey, name, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS) {
        return false;
    }
    if (type != REG_MULTI_SZ || bytes < sizeof(wchar_t)) {
        return false;
    }
    std::vector<wchar_t> buf(bytes / sizeof(wchar_t), L'\0');
    if (RegQueryValueExW(hKey, name, nullptr, &type, reinterpret_cast<BYTE*>(buf.data()), &bytes) != ERROR_SUCCESS) {
        return false;
    }
    const wchar_t* p = buf.data();
    const wchar_t* end = buf.data() + buf.size();
    while (p < end && *p != L'\0') {
        std::wstring_view s(p);
        if (equalsInsensitive(s, target)) {
            return true;
        }
        p += s.size() + 1;
    }
    return false;
}

} // namespace

SharedMemoryClient::~SharedMemoryClient() {
    disconnect();
}

bool SharedMemoryClient::connectForDevice(const std::wstring& deviceId) {
    disconnect();

    const std::wstring globalName = makeGlobalSharedMemoryName(deviceId);
    HANDLE hMap = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, globalName.c_str());
    if (!hMap) {
        const std::wstring localName = makeLocalSharedMemoryName(deviceId);
        hMap = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, localName.c_str());
    }
    if (!hMap) {
        return false;
    }

    void* view = MapViewOfFile(hMap, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(SharedAudioState));
    if (!view) {
        CloseHandle(hMap);
        return false;
    }

    auto* st = static_cast<SharedAudioState*>(view);
    if (st->magic != kSharedStateMagic || st->structVersion != kSharedStateVersion) {
        UnmapViewOfFile(view);
        CloseHandle(hMap);
        return false;
    }

    mapHandle_ = hMap;
    state_ = st;
    connectedDeviceId_ = deviceId;
    return true;
}

void SharedMemoryClient::disconnect() noexcept {
    if (state_) {
        UnmapViewOfFile(state_);
        state_ = nullptr;
    }
    if (mapHandle_) {
        CloseHandle(mapHandle_);
        mapHandle_ = nullptr;
    }
    connectedDeviceId_.clear();
}

bool SharedMemoryClient::pushConfig(const DspConfig& cfg) noexcept {
    if (!state_ || state_->magic != kSharedStateMagic) {
        return false;
    }

    state_->bypassAll.store(cfg.bypassAll ? 1u : 0u, std::memory_order_relaxed);
    state_->limiterEnabled.store(cfg.limiterEnabled ? 1u : 0u, std::memory_order_relaxed);
    state_->ceilingDb.store(std::clamp(cfg.ceilingDb, kCeilingMinDb, kCeilingMaxDb), std::memory_order_relaxed);
    state_->releaseMs.store(std::clamp(cfg.releaseMs, kReleaseMinMs, kReleaseMaxMs), std::memory_order_relaxed);
    state_->preGainDb.store(std::clamp(cfg.preGainDb, kPreGainMinDb, kPreGainMaxDb), std::memory_order_relaxed);
    state_->eqBassDb.store(std::clamp(cfg.eqBassDb, kEqMinDb, kEqMaxDb), std::memory_order_relaxed);
    state_->eqMidDb.store(std::clamp(cfg.eqMidDb, kEqMinDb, kEqMaxDb), std::memory_order_relaxed);
    state_->eqTrebleDb.store(std::clamp(cfg.eqTrebleDb, kEqMinDb, kEqMaxDb), std::memory_order_relaxed);

    state_->configVersion.fetch_add(1u, std::memory_order_release);
    return true;
}

bool SharedMemoryClient::readTelemetry(DspTelemetry& outTelemetry, uint64_t& outHeartbeat) const noexcept {
    if (!state_ || state_->magic != kSharedStateMagic) {
        return false;
    }
    outTelemetry.peakInLinear = state_->peakInLinear.load(std::memory_order_relaxed);
    outTelemetry.peakOutLinear = state_->peakOutLinear.load(std::memory_order_relaxed);
    outTelemetry.gainReductionDb = state_->gainReductionDb.load(std::memory_order_relaxed);
    outHeartbeat = state_->heartbeatCounter.load(std::memory_order_relaxed);
    return true;
}

bool SharedMemoryClient::isApoInstalledForDevice(const std::wstring& deviceId) {
    const std::wstring guid = extractEndpointGuidLower(deviceId);
    if (guid.empty()) {
        return false;
    }

    const std::wstring clsidKey = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + kPeakSwapApoClsidStr + L"\\InprocServer32";
    HKEY hClsid = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, clsidKey.c_str(), 0, KEY_READ, &hClsid) != ERROR_SUCCESS) {
        return false;
    }
    std::wstring dllPath;
    const bool hasDll = regReadString(hClsid, nullptr, dllPath) && !dllPath.empty();
    RegCloseKey(hClsid);
    if (!hasDll) {
        return false;
    }

    const std::wstring fxSubkey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render\\" + guid + L"\\FxProperties";
    HKEY hFx = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, fxSubkey.c_str(), 0, KEY_READ, &hFx) != ERROR_SUCCESS) {
        return false;
    }

    bool inFx = false;
    std::wstring singleEfx;
    if (regReadString(hFx, kFxValEndpointEffectClsid, singleEfx) && equalsInsensitive(singleEfx, kPeakSwapApoClsidStr)) {
        inFx = true;
    }
    if (!inFx && regReadMultiStringContains(hFx, kFxValCompositeEndpointEffectClsid, kPeakSwapApoClsidStr)) {
        inFx = true;
    }

    std::wstring singleMfx;
    if (!inFx && regReadString(hFx, kFxValModeEffectClsid, singleMfx) && equalsInsensitive(singleMfx, kPeakSwapApoClsidStr)) {
        inFx = true;
    }
    if (!inFx && regReadMultiStringContains(hFx, kFxValCompositeModeEffectClsid, kPeakSwapApoClsidStr)) {
        inFx = true;
    }

    RegCloseKey(hFx);
    return inFx;
}

} // namespace peakswap::tray
