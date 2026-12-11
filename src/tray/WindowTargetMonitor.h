#pragma once

#include <windows.h>
#include <string>
#include <vector>

namespace peakswap::tray {

inline constexpr UINT kMsgForegroundChanged = WM_APP + 11;

enum class TargetWindowMode {
    Always = 0,
    WhileFocused = 1,
    WhileRunning = 2
};

struct TargetWindowConfig {
    TargetWindowMode mode = TargetWindowMode::Always;
    std::wstring processName;
    std::wstring windowTitle;
};

struct OpenAppWindow {
    HWND hwnd = nullptr;
    DWORD pid = 0;
    std::wstring title;
    std::wstring processName;
    bool hasAudioSession = false;
};

std::vector<OpenAppWindow> enumerateOpenWindows(const std::vector<DWORD>& activeAudioPids);

bool evaluateTargetActive(
    const TargetWindowConfig& cfg,
    DWORD& outMatchedPid,
    std::wstring& outStatusText);

class ForegroundWindowWatcher {
public:
    ForegroundWindowWatcher() = default;
    ~ForegroundWindowWatcher();

    ForegroundWindowWatcher(const ForegroundWindowWatcher&) = delete;
    ForegroundWindowWatcher& operator=(const ForegroundWindowWatcher&) = delete;

    bool start(HWND notifyWindow);
    void stop();

private:
    static void CALLBACK winEventProc(
        HWINEVENTHOOK hWinEventHook,
        DWORD event,
        HWND hwnd,
        LONG idObject,
        LONG idChild,
        DWORD idEventThread,
        DWORD dwmsEventTime);

    HWINEVENTHOOK hook_ = nullptr;
};

} // namespace peakswap::tray
