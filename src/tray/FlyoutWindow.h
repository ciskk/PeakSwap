#pragma once

#include "AudioDeviceManager.h"
#include "SharedState.h"

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

namespace peakswap::tray {

enum class ApoUiStatus {
    NotInstalled = 0,
    InstalledStandby = 1,
    ActiveProcessing = 2
};

struct LiveMeterTelemetry {
    float peakInLinear = 0.0f;
    float peakOutLinear = 0.0f;
    float gainReductionDb = 0.0f;
    bool hasApoTelemetry = false;
};

class FlyoutWindow {
public:
    struct Callbacks {
        std::function<void(const std::wstring& deviceId)> onSelectDevice;
        std::function<void(const std::wstring& deviceId)> onToggleFavorite;
        std::function<void(float scalar)> onMasterVolumeChanged;
        std::function<void(const DspConfig& cfg)> onDspConfigChanged;
        std::function<void(bool install)> onToggleApoInstall;
        std::function<LiveMeterTelemetry()> onQueryLiveTelemetry;
    };

    FlyoutWindow();
    ~FlyoutWindow();

    bool create(HINSTANCE hInstance, Callbacks callbacks);
    void destroy();

    void showNearTray();
    void hide();
    bool isVisible() const;

    void setState(
        const std::vector<AudioOutputDevice>& devices,
        const std::vector<std::wstring>& favoriteIds,
        const std::wstring& activeDeviceId,
        float masterVolumeScalar,
        const DspConfig& dspConfig,
        ApoUiStatus apoStatus);

private:
    enum ControlId {
        kCtrlNone = 0,
        kCtrlMasterVol = 1,
        kCtrlCeiling = 2,
        kCtrlPreGain = 3,
        kCtrlBass = 4,
        kCtrlMid = 5,
        kCtrlTreble = 6,
        kCtrlToggleLimiter = 7,
        kCtrlResetEq = 8,
        kCtrlApoAction = 9,
        kCtrlDeviceBase = 100,
        kCtrlFavBase = 200
    };

    struct SliderHit {
        int id = kCtrlNone;
        RECT trackRect{};
        float minVal = 0.0f;
        float maxVal = 1.0f;
        float step = 0.5f;
    };

    struct ButtonHit {
        int id = kCtrlNone;
        RECT rect{};
        std::wstring deviceId;
    };

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    int scale(int logicalPx) const;
    void updateFonts();
    void releaseFonts();
    void rebuildLayout();
    void paint(HDC hdc);
    void positionNearWorkArea();

    void handleMouseDown(int x, int y);
    void handleMouseMove(int x, int y);
    void handleMouseUp();
    void applySliderAtX(const SliderHit& s, int x);

    HWND hwnd_ = nullptr;
    HINSTANCE hInstance_ = nullptr;
    Callbacks callbacks_;
    UINT dpi_ = 96;

    std::vector<AudioOutputDevice> devices_;
    std::vector<std::wstring> favoriteIds_;
    std::wstring activeDeviceId_;
    float masterVolume_ = 1.0f;
    DspConfig config_{};
    ApoUiStatus apoStatus_ = ApoUiStatus::NotInstalled;

    float livePeakInSmooth_ = 0.0f;
    float livePeakOutSmooth_ = 0.0f;
    float liveGrDb_ = 0.0f;
    bool liveHasApoTelemetry_ = false;

    std::vector<SliderHit> sliders_;
    std::vector<ButtonHit> buttons_;
    int activeDragSliderId_ = kCtrlNone;
    int hoverButtonId_ = kCtrlNone;

    HFONT fontTitle_ = nullptr;
    HFONT fontSection_ = nullptr;
    HFONT fontBody_ = nullptr;
    HFONT fontSmall_ = nullptr;

    RECT meterAreaRect_{};
};

} // namespace peakswap::tray
