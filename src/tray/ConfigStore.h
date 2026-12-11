#pragma once

#include "SharedState.h"
#include "WindowTargetMonitor.h"
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace peakswap::tray {

class ConfigStore {
public:
    ConfigStore();
    explicit ConfigStore(std::filesystem::path customPath);

    bool load();
    bool save() const;

    const std::filesystem::path& filePath() const noexcept { return filePath_; }

    const std::vector<std::wstring>& favoriteDeviceIds() const noexcept { return favoriteDeviceIds_; }
    bool isFavorite(const std::wstring& deviceId) const;
    void setFavorite(const std::wstring& deviceId, bool favorite);

    bool switchCommunications() const noexcept { return switchCommunications_; }
    void setSwitchCommunications(bool enabled) noexcept { switchCommunications_ = enabled; }

    bool startWithWindows() const noexcept { return startWithWindows_; }
    void setStartWithWindows(bool enabled) noexcept { startWithWindows_ = enabled; }
    static bool applyStartWithWindowsRegistry(bool enabled, const std::wstring& exePath);
    static bool queryStartWithWindowsRegistry();

    DspConfig getDeviceConfig(const std::wstring& deviceId) const;
    void setDeviceConfig(const std::wstring& deviceId, const DspConfig& cfg);

    const TargetWindowConfig& targetWindow() const noexcept { return targetWindow_; }
    void setTargetWindow(const TargetWindowConfig& target) { targetWindow_ = target; }

private:
    static std::filesystem::path defaultConfigPath();

    std::filesystem::path filePath_;
    std::vector<std::wstring> favoriteDeviceIds_;
    bool switchCommunications_ = true;
    bool startWithWindows_ = false;
    TargetWindowConfig targetWindow_{};
    std::unordered_map<std::wstring, DspConfig> deviceConfigs_;
};

} // namespace peakswap::tray
