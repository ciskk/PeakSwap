#pragma once

#include "AudioDeviceManager.h"
#include "ConfigStore.h"
#include "SettingsWindow.h"
#include "SharedMemoryClient.h"
#include "WindowTargetMonitor.h"

#include <windows.h>
#include <shellapi.h>
#include <cstdint>
#include <string>
#include <vector>

namespace peakswap::tray {

inline constexpr UINT kMsgShowSettings = WM_APP + 2;

class TrayApp {
public:
    TrayApp();
    ~TrayApp();

    bool initialize(HINSTANCE hInstance);
    void shutdown();
    int runMessageLoop();

private:
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void addTrayIcon();
    void removeTrayIcon();
    void updateTrayVisuals();
    void showContextMenu(POINT anchorPt);

    void onLeftClickCycleDevice();
    void onMiddleClickToggleProtection();
    void onSelectDevice(const std::wstring& deviceId);
    void onToggleFavorite(const std::wstring& deviceId);
    void onToggleApoInstall(bool install);
    void onTargetConfigChanged(const TargetWindowConfig& nextTarget);

    void reconnectIpcAndPush();
    void evaluateAndPushEffectiveConfig();
    void refreshOpenWindowsList();
    ApoUiStatus computeApoStatus() const;
    void syncSettingsState();

    HINSTANCE hInstance_ = nullptr;
    HWND hwnd_ = nullptr;
    UINT taskbarCreatedMsg_ = 0;
    HICON currentIcon_ = nullptr;
    bool trayAdded_ = false;

    ConfigStore config_;
    AudioDeviceManager deviceMgr_;
    SharedMemoryClient ipcClient_;
    SettingsWindow settingsWnd_;
    ForegroundWindowWatcher fgWatcher_;

    std::vector<OpenAppWindow> openWindows_;
    DWORD matchedTargetPid_ = 0;
    bool targetFilterActive_ = true;
    std::wstring targetStatusText_;

    uint64_t lastObservedHeartbeat_ = 0;
    ULONGLONG lastHeartbeatChangeTick_ = 0;
    bool currentDeviceApoInstalled_ = false;
};

} // namespace peakswap::tray
