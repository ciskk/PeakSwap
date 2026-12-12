#pragma once

#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <audiopolicy.h>
#include <string>
#include <vector>

namespace peakswap::tray {

inline constexpr UINT kMsgDevicesChanged = WM_APP + 10;

struct AudioOutputDevice {
    std::wstring id;
    std::wstring name;
    bool isDefault = false;
};

class AudioDeviceManager {
public:
    AudioDeviceManager();
    ~AudioDeviceManager();

    AudioDeviceManager(const AudioDeviceManager&) = delete;
    AudioDeviceManager& operator=(const AudioDeviceManager&) = delete;

    bool initialize(HWND notifyWindow);
    void shutdown();

    void refreshDevices();
    const std::vector<AudioOutputDevice>& getDevices() const noexcept { return devices_; }
    std::wstring getDefaultDeviceId() const;
    std::wstring getDefaultDeviceName() const;

    bool setDefaultDevice(const std::wstring& deviceId, bool switchComms);
    bool cycleNextDevice(const std::vector<std::wstring>& favoriteIds, bool switchComms, std::wstring* outNewDeviceId = nullptr);

    float getMasterVolume() const;
    bool setMasterVolume(float scalar);
    float getLivePeakLinear() const;

    std::vector<DWORD> getActiveAudioSessionPids() const;
    bool getProcessSessionVolume(DWORD pid, float& outScalar) const;
    bool setProcessSessionVolume(DWORD pid, float scalar);
    bool getProcessNameSessionVolume(const std::wstring& processName, DWORD preferredPid, float& outScalar) const;
    bool setProcessNameSessionVolume(const std::wstring& processName, DWORD preferredPid, float scalar);

    static bool testPolicyConfigAvailable();

private:
    class NotificationClient;

    void refreshActiveEndpointInterfaces();
    void releaseActiveEndpointInterfaces();

    IMMDeviceEnumerator* enumerator_ = nullptr;
    NotificationClient* notificationClient_ = nullptr;
    IAudioEndpointVolume* endpointVolume_ = nullptr;
    IAudioMeterInformation* meterInfo_ = nullptr;
    IAudioSessionManager2* sessionManager_ = nullptr;

    std::vector<AudioOutputDevice> devices_;
    std::wstring defaultDeviceId_;
};

} // namespace peakswap::tray
