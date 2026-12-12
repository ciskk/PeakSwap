#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "AudioDeviceManager.h"
#include "PolicyConfig.h"

#include <functiondiscoverykeys_devpkey.h>
#include <propvarutil.h>
#include <tlhelp32.h>
#include <algorithm>
#include <atomic>
#include <unordered_map>

namespace peakswap::tray {

namespace {

std::unordered_map<DWORD, std::wstring> buildPidToExeMap() {
    std::unordered_map<DWORD, std::wstring> map;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return map;
    }
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            map[pe.th32ProcessID] = pe.szExeFile;
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return map;
}

bool matchesProcess(
    DWORD sessPid,
    DWORD preferredPid,
    const std::wstring& processName,
    const std::unordered_map<DWORD, std::wstring>& pidMap) {
    if (preferredPid != 0 && sessPid == preferredPid) {
        return true;
    }
    if (!processName.empty()) {
        const auto it = pidMap.find(sessPid);
        if (it != pidMap.end() && _wcsicmp(it->second.c_str(), processName.c_str()) == 0) {
            return true;
        }
    }
    return false;
}

} // namespace

class AudioDeviceManager::NotificationClient final : public IMMNotificationClient {
public:
    explicit NotificationClient(HWND notifyWindow)
        : refCount_(1), notifyWindow_(notifyWindow) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(++refCount_);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const long next = --refCount_;
        if (next == 0) {
            delete this;
            return 0;
        }
        return static_cast<ULONG>(next);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) {
            return E_POINTER;
        }
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
            *ppvObject = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override {
        postUpdate();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override {
        postUpdate();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override {
        postUpdate();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && (role == eConsole || role == eMultimedia)) {
            postUpdate();
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override {
        return S_OK;
    }

private:
    void postUpdate() const {
        if (notifyWindow_ && IsWindow(notifyWindow_)) {
            PostMessageW(notifyWindow_, kMsgDevicesChanged, 0, 0);
        }
    }

    std::atomic<long> refCount_;
    HWND notifyWindow_ = nullptr;
};

AudioDeviceManager::AudioDeviceManager() = default;

AudioDeviceManager::~AudioDeviceManager() {
    shutdown();
}

bool AudioDeviceManager::initialize(HWND notifyWindow) {
    shutdown();

    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator),
        nullptr,
        CLSCTX_ALL,
        __uuidof(IMMDeviceEnumerator),
        reinterpret_cast<void**>(&enumerator_));
    if (FAILED(hr) || !enumerator_) {
        return false;
    }

    if (notifyWindow) {
        notificationClient_ = new NotificationClient(notifyWindow);
        enumerator_->RegisterEndpointNotificationCallback(notificationClient_);
    }

    refreshDevices();
    return true;
}

void AudioDeviceManager::shutdown() {
    releaseActiveEndpointInterfaces();

    if (enumerator_ && notificationClient_) {
        enumerator_->UnregisterEndpointNotificationCallback(notificationClient_);
    }
    if (notificationClient_) {
        notificationClient_->Release();
        notificationClient_ = nullptr;
    }
    if (enumerator_) {
        enumerator_->Release();
        enumerator_ = nullptr;
    }
    devices_.clear();
    defaultDeviceId_.clear();
}

void AudioDeviceManager::releaseActiveEndpointInterfaces() {
    if (endpointVolume_) {
        endpointVolume_->Release();
        endpointVolume_ = nullptr;
    }
    if (meterInfo_) {
        meterInfo_->Release();
        meterInfo_ = nullptr;
    }
    if (sessionManager_) {
        sessionManager_->Release();
        sessionManager_ = nullptr;
    }
}

void AudioDeviceManager::refreshActiveEndpointInterfaces() {
    releaseActiveEndpointInterfaces();
    if (!enumerator_) {
        return;
    }

    IMMDevice* defaultDev = nullptr;
    if (FAILED(enumerator_->GetDefaultAudioEndpoint(eRender, eMultimedia, &defaultDev)) || !defaultDev) {
        return;
    }

    defaultDev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&endpointVolume_));
    defaultDev->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&meterInfo_));
    defaultDev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&sessionManager_));
    defaultDev->Release();
}

void AudioDeviceManager::refreshDevices() {
    devices_.clear();
    defaultDeviceId_.clear();

    if (!enumerator_) {
        return;
    }

    IMMDevice* defaultDev = nullptr;
    if (SUCCEEDED(enumerator_->GetDefaultAudioEndpoint(eRender, eMultimedia, &defaultDev)) && defaultDev) {
        LPWSTR rawId = nullptr;
        if (SUCCEEDED(defaultDev->GetId(&rawId)) && rawId) {
            defaultDeviceId_ = rawId;
            CoTaskMemFree(rawId);
        }
        defaultDev->Release();
    }

    IMMDeviceCollection* collection = nullptr;
    if (FAILED(enumerator_->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection)) || !collection) {
        refreshActiveEndpointInterfaces();
        return;
    }

    UINT count = 0;
    collection->GetCount(&count);
    for (UINT i = 0; i < count; ++i) {
        IMMDevice* dev = nullptr;
        if (FAILED(collection->Item(i, &dev)) || !dev) {
            continue;
        }

        AudioOutputDevice entry;
        LPWSTR rawId = nullptr;
        if (SUCCEEDED(dev->GetId(&rawId)) && rawId) {
            entry.id = rawId;
            CoTaskMemFree(rawId);
        }

        IPropertyStore* props = nullptr;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
            PROPVARIANT varName;
            PropVariantInit(&varName);
            if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &varName)) && varName.vt == VT_LPWSTR && varName.pwszVal) {
                entry.name = varName.pwszVal;
            }
            PropVariantClear(&varName);
            props->Release();
        }
        if (entry.name.empty()) {
            entry.name = L"Dispositivo de Áudio";
        }
        entry.isDefault = (!defaultDeviceId_.empty() && entry.id == defaultDeviceId_);
        devices_.push_back(std::move(entry));
        dev->Release();
    }

    collection->Release();
    refreshActiveEndpointInterfaces();
}

std::wstring AudioDeviceManager::getDefaultDeviceId() const {
    return defaultDeviceId_;
}

std::wstring AudioDeviceManager::getDefaultDeviceName() const {
    for (const auto& d : devices_) {
        if (d.isDefault) {
            return d.name;
        }
    }
    return L"Nenhum dispositivo ativo";
}

bool AudioDeviceManager::setDefaultDevice(const std::wstring& deviceId, bool switchComms) {
    if (deviceId.empty()) {
        return false;
    }

    IPolicyConfig* policyConfig = nullptr;
    HRESULT hr = CoCreateInstance(
        CLSID_CPolicyConfigClient,
        nullptr,
        CLSCTX_ALL,
        IID_IPolicyConfig,
        reinterpret_cast<void**>(&policyConfig));
    if (FAILED(hr) || !policyConfig) {
        return false;
    }

    HRESULT hrConsole = policyConfig->SetDefaultEndpoint(deviceId.c_str(), eConsole);
    HRESULT hrMulti = policyConfig->SetDefaultEndpoint(deviceId.c_str(), eMultimedia);
    HRESULT hrComms = S_OK;
    if (switchComms) {
        hrComms = policyConfig->SetDefaultEndpoint(deviceId.c_str(), eCommunications);
    }

    policyConfig->Release();

    if (SUCCEEDED(hrConsole) && SUCCEEDED(hrMulti) && SUCCEEDED(hrComms)) {
        refreshDevices();
        return true;
    }
    return false;
}

bool AudioDeviceManager::cycleNextDevice(const std::vector<std::wstring>& favoriteIds, bool switchComms, std::wstring* outNewDeviceId) {
    if (devices_.size() < 2) {
        return false;
    }

    std::vector<std::wstring> pool;
    for (const auto& fav : favoriteIds) {
        const bool active = std::any_of(devices_.begin(), devices_.end(), [&](const AudioOutputDevice& d) {
            return d.id == fav;
        });
        if (active) {
            pool.push_back(fav);
        }
    }

    if (pool.size() < 2) {
        pool.clear();
        for (const auto& d : devices_) {
            pool.push_back(d.id);
        }
    }

    if (pool.size() < 2) {
        return false;
    }

    auto it = std::find(pool.begin(), pool.end(), defaultDeviceId_);
    size_t nextIndex = 0;
    if (it != pool.end()) {
        nextIndex = static_cast<size_t>((it - pool.begin() + 1) % static_cast<ptrdiff_t>(pool.size()));
    }

    const std::wstring targetId = pool[nextIndex];
    if (setDefaultDevice(targetId, switchComms)) {
        if (outNewDeviceId) {
            *outNewDeviceId = targetId;
        }
        return true;
    }
    return false;
}

float AudioDeviceManager::getMasterVolume() const {
    if (!endpointVolume_) {
        return 1.0f;
    }
    float level = 1.0f;
    if (SUCCEEDED(endpointVolume_->GetMasterVolumeLevelScalar(&level))) {
        return std::clamp(level, 0.0f, 1.0f);
    }
    return 1.0f;
}

bool AudioDeviceManager::setMasterVolume(float scalar) {
    if (!endpointVolume_) {
        return false;
    }
    const float clamped = std::clamp(scalar, 0.0f, 1.0f);
    return SUCCEEDED(endpointVolume_->SetMasterVolumeLevelScalar(clamped, nullptr));
}

float AudioDeviceManager::getLivePeakLinear() const {
    if (!meterInfo_) {
        return 0.0f;
    }
    float peak = 0.0f;
    if (SUCCEEDED(meterInfo_->GetPeakValue(&peak))) {
        return std::clamp(peak, 0.0f, 1.0f);
    }
    return 0.0f;
}

std::vector<DWORD> AudioDeviceManager::getActiveAudioSessionPids() const {
    std::vector<DWORD> pids;
    if (!sessionManager_) {
        return pids;
    }

    IAudioSessionEnumerator* enumerator = nullptr;
    if (FAILED(sessionManager_->GetSessionEnumerator(&enumerator)) || !enumerator) {
        return pids;
    }

    int count = 0;
    if (SUCCEEDED(enumerator->GetCount(&count))) {
        for (int i = 0; i < count; ++i) {
            IAudioSessionControl* ctrl = nullptr;
            if (FAILED(enumerator->GetSession(i, &ctrl)) || !ctrl) {
                continue;
            }
            AudioSessionState state = AudioSessionStateInactive;
            ctrl->GetState(&state);

            IAudioSessionControl2* ctrl2 = nullptr;
            if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                DWORD pid = 0;
                if (SUCCEEDED(ctrl2->GetProcessId(&pid)) && pid != 0 && state != AudioSessionStateExpired) {
                    if (std::find(pids.begin(), pids.end(), pid) == pids.end()) {
                        pids.push_back(pid);
                    }
                }
                ctrl2->Release();
            }
            ctrl->Release();
        }
    }

    enumerator->Release();
    return pids;
}

bool AudioDeviceManager::getProcessSessionVolume(DWORD pid, float& outScalar) const {
    if (!sessionManager_ || pid == 0) {
        return false;
    }

    IAudioSessionEnumerator* enumerator = nullptr;
    if (FAILED(sessionManager_->GetSessionEnumerator(&enumerator)) || !enumerator) {
        return false;
    }

    bool found = false;
    int count = 0;
    if (SUCCEEDED(enumerator->GetCount(&count))) {
        for (int i = 0; i < count && !found; ++i) {
            IAudioSessionControl* ctrl = nullptr;
            if (FAILED(enumerator->GetSession(i, &ctrl)) || !ctrl) {
                continue;
            }
            IAudioSessionControl2* ctrl2 = nullptr;
            if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                DWORD sessPid = 0;
                if (SUCCEEDED(ctrl2->GetProcessId(&sessPid)) && sessPid == pid) {
                    ISimpleAudioVolume* vol = nullptr;
                    if (SUCCEEDED(ctrl->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&vol))) && vol) {
                        float level = 1.0f;
                        if (SUCCEEDED(vol->GetMasterVolume(&level))) {
                            outScalar = std::clamp(level, 0.0f, 1.0f);
                            found = true;
                        }
                        vol->Release();
                    }
                }
                ctrl2->Release();
            }
            ctrl->Release();
        }
    }

    enumerator->Release();
    return found;
}

bool AudioDeviceManager::setProcessSessionVolume(DWORD pid, float scalar) {
    if (!sessionManager_ || pid == 0) {
        return false;
    }

    IAudioSessionEnumerator* enumerator = nullptr;
    if (FAILED(sessionManager_->GetSessionEnumerator(&enumerator)) || !enumerator) {
        return false;
    }

    bool updated = false;
    const float clamped = std::clamp(scalar, 0.0f, 1.0f);
    int count = 0;
    if (SUCCEEDED(enumerator->GetCount(&count))) {
        for (int i = 0; i < count; ++i) {
            IAudioSessionControl* ctrl = nullptr;
            if (FAILED(enumerator->GetSession(i, &ctrl)) || !ctrl) {
                continue;
            }
            IAudioSessionControl2* ctrl2 = nullptr;
            if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                DWORD sessPid = 0;
                if (SUCCEEDED(ctrl2->GetProcessId(&sessPid)) && sessPid == pid) {
                    ISimpleAudioVolume* vol = nullptr;
                    if (SUCCEEDED(ctrl->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&vol))) && vol) {
                        if (SUCCEEDED(vol->SetMasterVolume(clamped, nullptr))) {
                            updated = true;
                        }
                        vol->Release();
                    }
                }
                ctrl2->Release();
            }
            ctrl->Release();
        }
    }

    enumerator->Release();
    return updated;
}

bool AudioDeviceManager::getProcessNameSessionVolume(const std::wstring& processName, DWORD preferredPid, float& outScalar) const {
    if (!sessionManager_ || (processName.empty() && preferredPid == 0)) {
        return false;
    }

    IAudioSessionEnumerator* enumerator = nullptr;
    if (FAILED(sessionManager_->GetSessionEnumerator(&enumerator)) || !enumerator) {
        return false;
    }

    const auto pidMap = buildPidToExeMap();
    bool foundAny = false;
    float fallbackScalar = 1.0f;
    bool foundActive = false;
    float activeScalar = 1.0f;

    int count = 0;
    if (SUCCEEDED(enumerator->GetCount(&count))) {
        for (int i = 0; i < count && !foundActive; ++i) {
            IAudioSessionControl* ctrl = nullptr;
            if (FAILED(enumerator->GetSession(i, &ctrl)) || !ctrl) {
                continue;
            }
            AudioSessionState state = AudioSessionStateInactive;
            ctrl->GetState(&state);
            if (state != AudioSessionStateExpired) {
                IAudioSessionControl2* ctrl2 = nullptr;
                if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                    DWORD sessPid = 0;
                    if (SUCCEEDED(ctrl2->GetProcessId(&sessPid)) &&
                        sessPid != 0 &&
                        matchesProcess(sessPid, preferredPid, processName, pidMap)) {
                        ISimpleAudioVolume* vol = nullptr;
                        if (SUCCEEDED(ctrl->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&vol))) && vol) {
                            float level = 1.0f;
                            if (SUCCEEDED(vol->GetMasterVolume(&level))) {
                                const float clamped = std::clamp(level, 0.0f, 1.0f);
                                if (!foundAny) {
                                    foundAny = true;
                                    fallbackScalar = clamped;
                                }
                                if (state == AudioSessionStateActive) {
                                    foundActive = true;
                                    activeScalar = clamped;
                                }
                            }
                            vol->Release();
                        }
                    }
                    ctrl2->Release();
                }
            }
            ctrl->Release();
        }
    }

    enumerator->Release();
    if (foundActive) {
        outScalar = activeScalar;
        return true;
    }
    if (foundAny) {
        outScalar = fallbackScalar;
        return true;
    }
    return false;
}

bool AudioDeviceManager::setProcessNameSessionVolume(const std::wstring& processName, DWORD preferredPid, float scalar) {
    if (!sessionManager_ || (processName.empty() && preferredPid == 0)) {
        return false;
    }

    IAudioSessionEnumerator* enumerator = nullptr;
    if (FAILED(sessionManager_->GetSessionEnumerator(&enumerator)) || !enumerator) {
        return false;
    }

    const auto pidMap = buildPidToExeMap();
    bool updated = false;
    const float clamped = std::clamp(scalar, 0.0f, 1.0f);
    int count = 0;
    if (SUCCEEDED(enumerator->GetCount(&count))) {
        for (int i = 0; i < count; ++i) {
            IAudioSessionControl* ctrl = nullptr;
            if (FAILED(enumerator->GetSession(i, &ctrl)) || !ctrl) {
                continue;
            }
            AudioSessionState state = AudioSessionStateInactive;
            ctrl->GetState(&state);
            if (state != AudioSessionStateExpired) {
                IAudioSessionControl2* ctrl2 = nullptr;
                if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                    DWORD sessPid = 0;
                    if (SUCCEEDED(ctrl2->GetProcessId(&sessPid)) &&
                        sessPid != 0 &&
                        matchesProcess(sessPid, preferredPid, processName, pidMap)) {
                        ISimpleAudioVolume* vol = nullptr;
                        if (SUCCEEDED(ctrl->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&vol))) && vol) {
                            if (SUCCEEDED(vol->SetMasterVolume(clamped, nullptr))) {
                                updated = true;
                            }
                            vol->Release();
                        }
                    }
                    ctrl2->Release();
                }
            }
            ctrl->Release();
        }
    }

    enumerator->Release();
    return updated;
}

bool AudioDeviceManager::testPolicyConfigAvailable() {
    IPolicyConfig* policyConfig = nullptr;
    HRESULT hr = CoCreateInstance(
        CLSID_CPolicyConfigClient,
        nullptr,
        CLSCTX_ALL,
        IID_IPolicyConfig,
        reinterpret_cast<void**>(&policyConfig));
    if (SUCCEEDED(hr) && policyConfig) {
        policyConfig->Release();
        return true;
    }
    return false;
}

} // namespace peakswap::tray
