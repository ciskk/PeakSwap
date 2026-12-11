#pragma once

#include "SharedState.h"
#include <windows.h>
#include <cstdint>
#include <string>

namespace peakswap::tray {

class SharedMemoryClient {
public:
    SharedMemoryClient() = default;
    ~SharedMemoryClient();

    SharedMemoryClient(const SharedMemoryClient&) = delete;
    SharedMemoryClient& operator=(const SharedMemoryClient&) = delete;

    bool connectForDevice(const std::wstring& deviceId);
    void disconnect() noexcept;

    bool isConnected() const noexcept { return state_ != nullptr; }
    const std::wstring& connectedDeviceId() const noexcept { return connectedDeviceId_; }

    bool pushConfig(const DspConfig& cfg) noexcept;
    bool readTelemetry(DspTelemetry& outTelemetry, uint64_t& outHeartbeat) const noexcept;

    static bool isApoInstalledForDevice(const std::wstring& deviceId);

private:
    HANDLE mapHandle_ = nullptr;
    SharedAudioState* state_ = nullptr;
    std::wstring connectedDeviceId_;
};

} // namespace peakswap::tray
