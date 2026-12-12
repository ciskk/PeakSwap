#pragma once

#include "AudioDeviceManager.h"
#include "SharedState.h"
#include "WindowTargetMonitor.h"

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

namespace peakswap::tray {

enum class ApoUiStatus {
    NotInstalled = 0,
    RegisteredNotLoaded = 1,
    ConnectedStandby = 2,
    ActiveProcessing = 3
};

struct LiveMeterTelemetry {
    float peakInLinear = 0.0f;
    float peakOutLinear = 0.0f;
    float gainReductionDb = 0.0f;
    bool hasApoTelemetry = false;
};

struct SettingsWindowState {
    std::vector<AudioOutputDevice> devices;
    std::vector<std::wstring> favoriteIds;
    std::wstring activeDeviceId;
    float masterVolumeScalar = 1.0f;
    DspConfig dspConfig{};
    ApoUiStatus apoStatus = ApoUiStatus::NotInstalled;

    TargetWindowConfig targetConfig{};
    std::vector<OpenAppWindow> openWindows;
    bool targetFilterActive = true;
    std::wstring targetStatusText;
    bool targetHasSessionVolume = false;
    float targetSessionVolume = 1.0f;
};

class SettingsWindow {
public:
    struct Callbacks {
        std::function<void(const std::wstring& deviceId)> onSelectDevice;
        std::function<void(const std::wstring& deviceId)> onToggleFavorite;
        std::function<void(float scalar)> onMasterVolumeChanged;
        std::function<void(const DspConfig& cfg)> onDspConfigChanged;
        std::function<void(bool install)> onToggleApoInstall;
        std::function<void(const TargetWindowConfig& cfg)> onTargetConfigChanged;
        std::function<void()> onRefreshOpenWindows;
        std::function<void(float scalar)> onTargetVolumeChanged;
        std::function<LiveMeterTelemetry()> onQueryLiveTelemetry;
    };

    SettingsWindow();
    ~SettingsWindow();

    bool create(HINSTANCE hInstance, Callbacks callbacks);
    void destroy();

    void showAndFocus();
    void hide();
    bool isVisible() const;
    HWND hwnd() const noexcept { return hwnd_; }

    void setState(SettingsWindowState state);

private:
    enum ControlId {
        kCtrlNone = 0,
        kCtrlMasterVol = 1,
        kCtrlTargetVol = 2,
        kCtrlCeiling = 3,
        kCtrlPreGain = 4,
        kCtrlRelease = 5,
        kCtrlBass = 6,
        kCtrlMid = 7,
        kCtrlTreble = 8,

        kCtrlToggleLimiter = 20,
        kCtrlResetEq = 21,
        kCtrlApoAction = 22,
        kCtrlModeAlways = 23,
        kCtrlModeFocused = 24,
        kCtrlModeRunning = 25,
        kCtrlRefreshWindows = 26,
        kCtrlClearTarget = 27,
        kCtrlHideToTray = 28,
        kCtrlApoUpdate = 29,

        kCtrlDeviceBase = 100,
        kCtrlFavBase = 200,
        kCtrlWindowBase = 300
    };

    struct SliderHit {
        int id = kCtrlNone;
        RECT trackRect{};
        float minVal = 0.0f;
        float maxVal = 1.0f;
        float step = 0.5f;
        bool enabled = true;
    };

    struct ButtonHit {
        int id = kCtrlNone;
        RECT rect{};
        std::wstring payloadStr;
        std::wstring payloadAux;
    };

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    int scale(int logicalPx) const;
    void updateFonts();
    void releaseFonts();
    void centerOnPrimaryWorkArea();
    void paint(HDC hdc);

    void handleMouseDown(int x, int y);
    void handleMouseMove(int x, int y);
    void handleMouseUp();
    void handleMouseWheel(short delta, int clientX, int clientY);
    void applySliderAtX(const SliderHit& s, int x);
    int maxWindowScrollOffset() const;

    HWND hwnd_ = nullptr;
    HINSTANCE hInstance_ = nullptr;
    Callbacks callbacks_;
    UINT dpi_ = 96;
    bool hasShownOnce_ = false;

    SettingsWindowState state_{};
    int windowScrollOffset_ = 0;

    float livePeakInSmooth_ = 0.0f;
    float livePeakOutSmooth_ = 0.0f;
    float liveGrDb_ = 0.0f;
    bool liveHasApoTelemetry_ = false;

    std::vector<SliderHit> sliders_;
    std::vector<ButtonHit> buttons_;
    int activeDragSliderId_ = kCtrlNone;
    int hoverButtonId_ = kCtrlNone;

    HICON appIcon_ = nullptr;
    HICON appIconSm_ = nullptr;
    HFONT fontTitle_ = nullptr;
    HFONT fontSubtitle_ = nullptr;
    HFONT fontSection_ = nullptr;
    HFONT fontBody_ = nullptr;
    HFONT fontSmall_ = nullptr;
    HFONT fontBadge_ = nullptr;

    RECT meterAreaRect_{};
    RECT windowListRect_{};
};

} // namespace peakswap::tray
