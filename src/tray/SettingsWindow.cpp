// NOTE: Do NOT define NOMINMAX before <gdiplus.h>; GDI+ SDK headers rely on min/max macros.
#include "SettingsWindow.h"
#include "DspUtils.h"
#include "resource.h"

#include <objidl.h>
#include <gdiplus.h>
#include <dwmapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace peakswap::tray {

namespace {

constexpr const wchar_t* kSettingsClassName = L"PeakSwapSettingsDesktopWnd";
constexpr UINT_PTR kTimerMeterId = 1;
constexpr UINT kTimerMeterMs = 33; // ~30 FPS while visible

constexpr int kLogicalClientW = 740;
constexpr int kLogicalClientH = 528;
constexpr int kVisibleDeviceRows = 3;
constexpr int kVisibleWindowRows = 4;

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

// Minimalist Dark Studio Palette
constexpr COLORREF kColBg         = RGB(15, 17, 21);   // #0F1115
constexpr COLORREF kColPanel      = RGB(23, 26, 33);   // #171A21
constexpr COLORREF kColPanelBdr   = RGB(35, 40, 52);   // #232834
constexpr COLORREF kColDivider    = RGB(34, 39, 51);   // #222733
constexpr COLORREF kColText       = RGB(243, 244, 246);// #F3F4F6
constexpr COLORREF kColSecondary  = RGB(156, 163, 175);// #9CA3AF
constexpr COLORREF kColMuted      = RGB(107, 114, 128);// #6B7280
constexpr COLORREF kColEmerald    = RGB(16, 185, 129); // #10B981
constexpr COLORREF kColEmeraldHi  = RGB(52, 211, 153); // #34D399
constexpr COLORREF kColSky        = RGB(56, 189, 248); // #38BDF8
constexpr COLORREF kColCoral      = RGB(248, 113, 113);// #F87171
constexpr COLORREF kColAmber      = RGB(251, 191, 36); // #FBBF24

Gdiplus::Color toGp(COLORREF c, BYTE alpha = 255) {
    return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

void addRoundRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    if (w <= 0.0f || h <= 0.0f) {
        return;
    }
    const float maxR = (std::min)(w, h) * 0.5f;
    const float cr = std::clamp(r, 0.0f, maxR);
    if (cr < 0.5f) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    const float d = cr * 2.0f;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void fillRoundRectAA(
    HDC hdc,
    const RECT& r,
    float radius,
    Gdiplus::Color fill,
    Gdiplus::Color border = Gdiplus::Color(0, 0, 0, 0),
    float borderW = 0.0f) {
    const float x = static_cast<float>(r.left);
    const float y = static_cast<float>(r.top);
    const float w = static_cast<float>(r.right - r.left);
    const float h = static_cast<float>(r.bottom - r.top);
    if (w <= 0.0f || h <= 0.0f) {
        return;
    }

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

    Gdiplus::GraphicsPath path;
    addRoundRectPath(path, x, y, w, h, radius);

    if (fill.GetAlpha() > 0) {
        Gdiplus::SolidBrush brush(fill);
        g.FillPath(&brush, &path);
    }
    if (border.GetAlpha() > 0 && borderW > 0.0f) {
        Gdiplus::Pen pen(border, borderW);
        pen.SetAlignment(Gdiplus::PenAlignmentInset);
        g.DrawPath(&pen, &path);
    }
}

void fillCircleAA(
    HDC hdc,
    float cx,
    float cy,
    float radius,
    Gdiplus::Color fill,
    Gdiplus::Color border = Gdiplus::Color(0, 0, 0, 0),
    float borderW = 0.0f) {
    if (radius <= 0.0f) {
        return;
    }
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

    const float d = radius * 2.0f;
    const float x = cx - radius;
    const float y = cy - radius;
    if (fill.GetAlpha() > 0) {
        Gdiplus::SolidBrush brush(fill);
        g.FillEllipse(&brush, x, y, d, d);
    }
    if (border.GetAlpha() > 0 && borderW > 0.0f) {
        Gdiplus::Pen pen(border, borderW);
        g.DrawEllipse(&pen, x, y, d, d);
    }
}

void drawToggleSwitchAA(HDC hdc, const RECT& r, bool on, bool hovered) {
    const float w = static_cast<float>(r.right - r.left);
    const float h = static_cast<float>(r.bottom - r.top);
    if (w <= 2.0f || h <= 2.0f) {
        return;
    }

    const Gdiplus::Color trackCol = on
        ? (hovered ? Gdiplus::Color(255, 22, 204, 144) : Gdiplus::Color(255, 16, 185, 129))
        : (hovered ? Gdiplus::Color(255, 56, 64, 82) : Gdiplus::Color(255, 45, 51, 66));

    fillRoundRectAA(hdc, r, h * 0.5f, trackCol);

    const float pad = h * 0.14f;
    const float knobR = (h - pad * 2.0f) * 0.5f;
    const float cy = static_cast<float>(r.top) + h * 0.5f;
    const float cx = on
        ? (static_cast<float>(r.right) - pad - knobR)
        : (static_cast<float>(r.left) + pad + knobR);
    fillCircleAA(hdc, cx, cy, knobR, Gdiplus::Color(255, 255, 255, 255));
}

void fillSolidRect(HDC hdc, const RECT& r, COLORREF col) {
    HBRUSH b = CreateSolidBrush(col);
    FillRect(hdc, &r, b);
    DeleteObject(b);
}

void drawHorizontalDivider(HDC hdc, int x1, int x2, int y, COLORREF col) {
    RECT r{ x1, y, x2, y + 1 };
    fillSolidRect(hdc, r, col);
}

bool equalsInsensitive(const std::wstring& a, const std::wstring& b) {
    return !a.empty() && !b.empty() && (_wcsicmp(a.c_str(), b.c_str()) == 0);
}

} // namespace

SettingsWindow::SettingsWindow() = default;

SettingsWindow::~SettingsWindow() {
    destroy();
}

bool SettingsWindow::create(HINSTANCE hInstance, Callbacks callbacks) {
    hInstance_ = hInstance;
    callbacks_ = std::move(callbacks);

    appIcon_ = static_cast<HICON>(LoadImageW(
        hInstance_,
        MAKEINTRESOURCEW(IDI_PEAKSWAP_ICON),
        IMAGE_ICON,
        32, 32,
        LR_DEFAULTCOLOR));
    appIconSm_ = static_cast<HICON>(LoadImageW(
        hInstance_,
        MAKEINTRESOURCEW(IDI_PEAKSWAP_ICON),
        IMAGE_ICON,
        16, 16,
        LR_DEFAULTCOLOR));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &SettingsWindow::wndProc;
    wc.hInstance = hInstance_;
    wc.hIcon = appIcon_;
    wc.hIconSm = appIconSm_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kSettingsClassName;
    RegisterClassExW(&wc);

    constexpr DWORD kStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT wr{ 0, 0, kLogicalClientW, kLogicalClientH };
    AdjustWindowRectEx(&wr, kStyle, FALSE, WS_EX_APPWINDOW);

    hwnd_ = CreateWindowExW(
        WS_EX_APPWINDOW,
        kSettingsClassName,
        L"PeakSwap",
        kStyle,
        CW_USEDEFAULT, CW_USEDEFAULT,
        wr.right - wr.left,
        wr.bottom - wr.top,
        nullptr,
        nullptr,
        hInstance_,
        this);

    if (!hwnd_) {
        return false;
    }

    dpi_ = GetDpiForWindow(hwnd_);
    if (dpi_ == 0) {
        dpi_ = 96;
    }

    BOOL darkMode = TRUE;
    if (FAILED(DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode)))) {
        DwmSetWindowAttribute(hwnd_, 19, &darkMode, sizeof(darkMode));
    }

    updateFonts();
    centerOnPrimaryWorkArea();
    return true;
}

void SettingsWindow::destroy() {
    if (hwnd_) {
        KillTimer(hwnd_, kTimerMeterId);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    if (appIcon_) {
        DestroyIcon(appIcon_);
        appIcon_ = nullptr;
    }
    if (appIconSm_) {
        DestroyIcon(appIconSm_);
        appIconSm_ = nullptr;
    }
    releaseFonts();
}

int SettingsWindow::scale(int logicalPx) const {
    return MulDiv(logicalPx, static_cast<int>(dpi_), 96);
}

void SettingsWindow::updateFonts() {
    releaseFonts();
    auto makeFont = [&](int pt, int weight) -> HFONT {
        return CreateFontW(
            -MulDiv(pt, static_cast<int>(dpi_), 72),
            0, 0, 0, weight, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    };
    fontTitle_    = makeFont(14, FW_SEMIBOLD);
    fontSection_  = makeFont(10, FW_SEMIBOLD);
    fontBody_     = makeFont(9, FW_NORMAL);
    fontBodyBold_ = makeFont(9, FW_SEMIBOLD);
    fontSmall_    = makeFont(8, FW_NORMAL);
}

void SettingsWindow::releaseFonts() {
    auto del = [](HFONT& f) {
        if (f) {
            DeleteObject(f);
            f = nullptr;
        }
    };
    del(fontTitle_);
    del(fontSection_);
    del(fontBody_);
    del(fontBodyBold_);
    del(fontSmall_);
}

void SettingsWindow::centerOnPrimaryWorkArea() {
    if (!hwnd_) {
        return;
    }
    RECT wr{ 0, 0, scale(kLogicalClientW), scale(kLogicalClientH) };
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_STYLE));
    const DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_EXSTYLE));
    AdjustWindowRectExForDpi(&wr, style, FALSE, exStyle, dpi_);

    const int winW = wr.right - wr.left;
    const int winH = wr.bottom - wr.top;

    RECT workArea{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    const int x = workArea.left + ((workArea.right - workArea.left) - winW) / 2;
    const int y = workArea.top + ((workArea.bottom - workArea.top) - winH) / 2;

    SetWindowPos(hwnd_, nullptr, x, y, winW, winH, SWP_NOZORDER | SWP_NOACTIVATE);
}

void SettingsWindow::showAndFocus() {
    if (!hwnd_) {
        return;
    }
    if (!hasShownOnce_) {
        centerOnPrimaryWorkArea();
        hasShownOnce_ = true;
    }
    if (IsIconic(hwnd_)) {
        ShowWindow(hwnd_, SW_RESTORE);
    } else {
        ShowWindow(hwnd_, SW_SHOW);
    }
    SetForegroundWindow(hwnd_);
    SetTimer(hwnd_, kTimerMeterId, kTimerMeterMs, nullptr);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::hide() {
    if (!hwnd_) {
        return;
    }
    activeDragSliderId_ = kCtrlNone;
    hoverButtonId_ = kCtrlNone;
    hoverSliderId_ = kCtrlNone;
    if (GetCapture() == hwnd_) {
        ReleaseCapture();
    }
    KillTimer(hwnd_, kTimerMeterId);
    ShowWindow(hwnd_, SW_HIDE);
}

bool SettingsWindow::isVisible() const {
    return hwnd_ && IsWindowVisible(hwnd_);
}

void SettingsWindow::setState(SettingsWindowState state) {
    // Preserve live value of the slider currently being dragged so 1-second sync never jitters the thumb.
    if (activeDragSliderId_ != kCtrlNone) {
        switch (activeDragSliderId_) {
        case kCtrlMasterVol: state.masterVolumeScalar = state_.masterVolumeScalar; break;
        case kCtrlTargetVol: state.targetSessionVolume = state_.targetSessionVolume; break;
        case kCtrlCeiling:   state.dspConfig.ceilingDb = state_.dspConfig.ceilingDb; break;
        case kCtrlPreGain:   state.dspConfig.preGainDb = state_.dspConfig.preGainDb; break;
        case kCtrlBass:      state.dspConfig.eqBassDb = state_.dspConfig.eqBassDb; break;
        case kCtrlMid:       state.dspConfig.eqMidDb = state_.dspConfig.eqMidDb; break;
        case kCtrlTreble:    state.dspConfig.eqTrebleDb = state_.dspConfig.eqTrebleDb; break;
        default: break;
        }
    }

    state_ = std::move(state);
    deviceScrollOffset_ = std::clamp(deviceScrollOffset_, 0, maxDeviceScrollOffset());
    windowScrollOffset_ = std::clamp(windowScrollOffset_, 0, maxWindowScrollOffset());
    if (hwnd_ && IsWindowVisible(hwnd_)) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

int SettingsWindow::maxDeviceScrollOffset() const {
    const int total = static_cast<int>(state_.devices.size());
    return (std::max)(0, total - kVisibleDeviceRows);
}

int SettingsWindow::maxWindowScrollOffset() const {
    // +1 for the virtual "Todas as janelas" row at index 0.
    const int total = 1 + static_cast<int>(state_.openWindows.size());
    return (std::max)(0, total - kVisibleWindowRows);
}

LRESULT CALLBACK SettingsWindow::wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->handleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::handleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CLOSE:
        hide();
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            hide();
            return 0;
        }
        break;

    case WM_DPICHANGED: {
        dpi_ = HIWORD(wParam);
        updateFonts();
        const auto* suggested = reinterpret_cast<const RECT*>(lParam);
        if (suggested) {
            SetWindowPos(
                hwnd_, nullptr,
                suggested->left, suggested->top,
                suggested->right - suggested->left,
                suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    }

    case WM_TIMER:
        if (wParam == kTimerMeterId) {
            LiveMeterTelemetry t{};
            if (callbacks_.onQueryLiveTelemetry) {
                t = callbacks_.onQueryLiveTelemetry();
            }
            liveHasApoTelemetry_ = t.hasApoTelemetry;

            const float inPeak = std::clamp(t.peakInLinear, 0.0f, 1.0f);
            const float outPeak = std::clamp(t.peakOutLinear, 0.0f, 1.0f);

            livePeakInSmooth_ = (inPeak > livePeakInSmooth_) ? inPeak : (livePeakInSmooth_ * 0.82f);
            livePeakOutSmooth_ = (outPeak > livePeakOutSmooth_) ? outPeak : (livePeakOutSmooth_ * 0.82f);
            liveGrDb_ = t.gainReductionDb;

            InvalidateRect(hwnd_, &meterAreaRect_, FALSE);
            return 0;
        }
        break;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd_, &ps);
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        const int width = (std::max)(1L, rc.right - rc.left);
        const int height = (std::max)(1L, rc.bottom - rc.top);

        HDC memDc = CreateCompatibleDC(hdc);
        HBITMAP memBmp = CreateCompatibleBitmap(hdc, width, height);
        HGDIOBJ oldBmp = SelectObject(memDc, memBmp);

        paint(memDc);
        BitBlt(hdc, 0, 0, width, height, memDc, 0, 0, SRCCOPY);

        SelectObject(memDc, oldBmp);
        DeleteObject(memBmp);
        DeleteDC(memDc);
        EndPaint(hwnd_, &ps);
        return 0;
    }

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            const bool interactive = (activeDragSliderId_ != kCtrlNone) ||
                                     (hoverButtonId_ != kCtrlNone) ||
                                     (hoverSliderId_ != kCtrlNone);
            SetCursor(LoadCursorW(nullptr, interactive ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;

    case WM_LBUTTONDOWN:
        handleMouseDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;

    case WM_MOUSEMOVE:
        handleMouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;

    case WM_MOUSELEAVE:
        trackingMouse_ = false;
        if (hoverButtonId_ != kCtrlNone || hoverSliderId_ != kCtrlNone) {
            hoverButtonId_ = kCtrlNone;
            hoverSliderId_ = kCtrlNone;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONUP:
        handleMouseUp();
        return 0;

    case WM_MOUSEWHEEL: {
        POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(hwnd_, &pt);
        handleMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam), pt.x, pt.y);
        return 0;
    }

    case WM_CAPTURECHANGED:
        activeDragSliderId_ = kCtrlNone;
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

void SettingsWindow::paint(HDC hdc) {
    sliders_.clear();
    buttons_.clear();

    RECT client{};
    GetClientRect(hwnd_, &client);
    fillSolidRect(hdc, client, kColBg);
    SetBkMode(hdc, TRANSPARENT);

    const int w = client.right - client.left;
    const int margin = scale(20);
    const int colGap = scale(16);
    const int cardPad = scale(16);
    const int colW = (w - margin * 2 - colGap) / 2;
    const int leftX = margin;
    const int leftR = leftX + colW;
    const int rightX = leftR + colGap;
    const int rightR = w - margin;

    auto drawText = [&](const std::wstring& txt, const RECT& r, HFONT font, COLORREF col, UINT fmt) {
        SelectObject(hdc, font);
        SetTextColor(hdc, col);
        DrawTextW(hdc, txt.c_str(), static_cast<int>(txt.size()), const_cast<RECT*>(&r), fmt);
    };

    auto drawPanel = [&](int x, int y, int r, int height) {
        RECT card{ x, y, r, y + height };
        fillRoundRectAA(hdc, card, static_cast<float>(scale(14)), toGp(kColPanel), toGp(kColPanelBdr), 1.0f);
    };

    auto drawSlider = [&](int id, const std::wstring& label, const std::wstring& valText,
                          int sx, int sr, int rowY,
                          float minVal, float maxVal, float curVal, float step,
                          COLORREF accentCol, bool bipolar, bool enabled, bool prominentLabel) {
        const COLORREF lblCol = enabled ? kColText : kColSecondary;
        const COLORREF valCol = enabled ? (prominentLabel ? accentCol : kColSecondary) : kColMuted;

        RECT lblR{ sx, rowY, sr - scale(84), rowY + scale(18) };
        RECT valR{ sr - scale(84), rowY, sr, rowY + scale(18) };
        drawText(label, lblR, prominentLabel ? fontBodyBold_ : fontBody_, lblCol, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        drawText(valText, valR, enabled ? fontBodyBold_ : fontSmall_, valCol, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

        const int trackY = rowY + scale(25);
        const int trackH = scale(4);
        RECT trackR{ sx, trackY, sr, trackY + trackH };
        const Gdiplus::Color trackCol = enabled ? Gdiplus::Color(255, 42, 48, 62) : Gdiplus::Color(255, 32, 36, 46);
        fillRoundRectAA(hdc, trackR, static_cast<float>(trackH) * 0.5f, trackCol);

        const float spanVal = (std::max)(0.0001f, maxVal - minVal);
        const float norm = std::clamp((curVal - minVal) / spanVal, 0.0f, 1.0f);
        const int trackW = trackR.right - trackR.left;
        const int thumbX = trackR.left + static_cast<int>(std::lround(norm * static_cast<float>(trackW)));

        if (enabled) {
            if (bipolar) {
                const int centerX = trackR.left + trackW / 2;
                RECT centerTick{ centerX - 1, trackR.top - scale(3), centerX + 1, trackR.bottom + scale(3) };
                fillSolidRect(hdc, centerTick, RGB(75, 85, 99));

                const int fillLeft = (std::min)(centerX, thumbX);
                const int fillRight = (std::max)(centerX, thumbX);
                if (fillRight - fillLeft > 1) {
                    RECT activeR{ fillLeft, trackR.top, fillRight, trackR.bottom };
                    fillRoundRectAA(hdc, activeR, static_cast<float>(trackH) * 0.5f, toGp(accentCol));
                }
            } else if (thumbX > trackR.left + 1) {
                RECT activeR{ trackR.left, trackR.top, thumbX, trackR.bottom };
                fillRoundRectAA(hdc, activeR, static_cast<float>(trackH) * 0.5f, toGp(accentCol));
            }

            const bool hot = (activeDragSliderId_ == id || hoverSliderId_ == id);
            const float cy = static_cast<float>(trackR.top) + static_cast<float>(trackH) * 0.5f;
            const float cx = static_cast<float>(thumbX);
            if (hot) {
                fillCircleAA(hdc, cx, cy, static_cast<float>(scale(10)), toGp(accentCol, 65));
            }
            const float knobR = static_cast<float>(scale(hot ? 7 : 6)) + (hot ? 0.5f : 0.0f);
            fillCircleAA(hdc, cx, cy, knobR, Gdiplus::Color(255, 255, 255, 255), toGp(accentCol, 190), 1.5f);

            RECT hitR{ trackR.left - scale(8), rowY + scale(15), trackR.right + scale(8), trackR.bottom + scale(12) };
            sliders_.push_back(SliderHit{ id, hitR, minVal, maxVal, step, true });
        }
    };

    const bool hasSpecificTarget =
        !state_.targetConfig.processName.empty() &&
        state_.targetConfig.mode != TargetWindowMode::Always;

    // =========================================================================
    // 1. HEADER BAR
    // =========================================================================
    {
        if (appIcon_) {
            DrawIconEx(hdc, leftX, scale(19), appIcon_, scale(26), scale(26), 0, nullptr, DI_NORMAL);
        }
        RECT titleR{ leftX + scale(36), scale(16), leftX + scale(220), scale(48) };
        drawText(L"PeakSwap", titleR, fontTitle_, kColText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        std::wstring pillTxt;
        COLORREF pillTxtCol = kColSecondary;
        COLORREF pillDotCol = kColSecondary;
        Gdiplus::Color pillFill(255, 23, 26, 33);
        Gdiplus::Color pillBdr(0, 0, 0, 0);
        int pillBtnId = kCtrlNone;
        int pillW = scale(108);

        if (state_.apoStatus == ApoUiStatus::ActiveProcessing) {
            pillTxt = L"Filtro ativo";
            pillTxtCol = kColEmeraldHi;
            pillDotCol = kColEmerald;
            pillFill = Gdiplus::Color(255, 18, 43, 37);
            pillW = scale(102);
        } else if (state_.apoStatus == ApoUiStatus::ConnectedStandby) {
            pillTxt = L"Pronto";
            pillTxtCol = kColSky;
            pillDotCol = kColSky;
            pillFill = Gdiplus::Color(255, 19, 38, 53);
            pillW = scale(84);
        } else if (state_.apoStatus == ApoUiStatus::RegisteredNotLoaded) {
            pillTxt = L"Atualizar motor";
            pillTxtCol = kColAmber;
            pillDotCol = kColAmber;
            pillFill = (hoverButtonId_ == kCtrlApoUpdate)
                ? Gdiplus::Color(255, 58, 42, 18)
                : Gdiplus::Color(255, 44, 34, 17);
            pillBdr = toGp(kColAmber, 110);
            pillBtnId = kCtrlApoUpdate;
            pillW = scale(132);
        } else {
            pillTxt = L"Ativar motor";
            pillTxtCol = kColAmber;
            pillDotCol = kColAmber;
            pillFill = (hoverButtonId_ == kCtrlApoAction)
                ? Gdiplus::Color(255, 58, 42, 18)
                : Gdiplus::Color(255, 44, 34, 17);
            pillBdr = toGp(kColAmber, 110);
            pillBtnId = kCtrlApoAction;
            pillW = scale(116);
        }

        RECT pillR{ rightR - pillW, scale(19), rightR, scale(45) };
        fillRoundRectAA(hdc, pillR, static_cast<float>(scale(13)), pillFill, pillBdr, pillBdr.GetAlpha() > 0 ? 1.0f : 0.0f);
        fillCircleAA(
            hdc,
            static_cast<float>(pillR.left + scale(14)),
            static_cast<float>(pillR.top + pillR.bottom) * 0.5f,
            static_cast<float>(scale(7)) * 0.5f,
            toGp(pillDotCol));
        RECT pillTxtR{ pillR.left + scale(22), pillR.top, pillR.right - scale(10), pillR.bottom };
        drawText(pillTxt, pillTxtR, fontSmall_, pillTxtCol, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        if (pillBtnId != kCtrlNone) {
            buttons_.push_back(ButtonHit{ pillBtnId, pillR, state_.activeDeviceId, L"" });
        }
    }

    // =========================================================================
    // 2. LEFT COLUMN: PANEL 1 — SAÍDA DE ÁUDIO (y = 64..198, h = 134)
    // =========================================================================
    {
        const int py = scale(64);
        const int ph = scale(134);
        drawPanel(leftX, py, leftR, ph);

        RECT hdr{ leftX + cardPad, py + scale(12), leftR - cardPad, py + scale(34) };
        drawText(L"Saída de Áudio", hdr, fontSection_, kColText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        const int listTop = py + scale(42);
        const int rowH = scale(28);
        const int listBot = listTop + kVisibleDeviceRows * rowH;
        deviceListRect_ = RECT{ leftX + cardPad, listTop, leftR - cardPad, listBot };

        if (state_.devices.empty()) {
            drawText(L"Nenhuma saída encontrada", deviceListRect_, fontBody_, kColMuted, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else {
            const int total = static_cast<int>(state_.devices.size());
            const int startIdx = std::clamp(deviceScrollOffset_, 0, maxDeviceScrollOffset());
            const bool hasScroll = total > kVisibleDeviceRows;
            const int rowRight = deviceListRect_.right - (hasScroll ? scale(8) : 0);

            for (int r = 0; r < kVisibleDeviceRows && (startIdx + r) < total; ++r) {
                const int idx = startIdx + r;
                const auto& dev = state_.devices[static_cast<size_t>(idx)];
                const bool isDef = (dev.id == state_.activeDeviceId || dev.isDefault);
                const bool isFav = std::find(state_.favoriteIds.begin(), state_.favoriteIds.end(), dev.id) != state_.favoriteIds.end();

                const int ry = listTop + r * rowH;
                RECT fullRow{ deviceListRect_.left, ry + scale(1), rowRight, ry + rowH - scale(1) };
                RECT favR{ rowRight - scale(28), ry, rowRight, ry + rowH };
                RECT devR{ deviceListRect_.left, ry + scale(1), favR.left, ry + rowH - scale(1) };

                const int favId = kCtrlFavBase + idx;
                const int devId = kCtrlDeviceBase + idx;
                const bool rowHot = (hoverButtonId_ == devId || hoverButtonId_ == favId);

                if (isDef) {
                    fillRoundRectAA(hdc, fullRow, static_cast<float>(scale(8)), Gdiplus::Color(255, 18, 43, 37));
                } else if (rowHot) {
                    fillRoundRectAA(hdc, fullRow, static_cast<float>(scale(8)), Gdiplus::Color(255, 32, 37, 49));
                }

                const float dotCx = static_cast<float>(fullRow.left + scale(13));
                const float dotCy = static_cast<float>(fullRow.top + fullRow.bottom) * 0.5f;
                if (isDef) {
                    fillCircleAA(hdc, dotCx, dotCy, static_cast<float>(scale(7)) * 0.5f, toGp(kColEmerald));
                } else {
                    fillCircleAA(hdc, dotCx, dotCy, static_cast<float>(scale(7)) * 0.5f, Gdiplus::Color(0, 0, 0, 0), Gdiplus::Color(255, 75, 85, 99), 1.3f);
                }

                RECT txtR{ fullRow.left + scale(25), fullRow.top, favR.left - scale(4), fullRow.bottom };
                drawText(dev.name, txtR, isDef ? fontBodyBold_ : fontBody_, isDef ? kColText : kColSecondary, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                const COLORREF starCol = isFav ? kColAmber : (hoverButtonId_ == favId ? kColSecondary : RGB(75, 85, 99));
                drawText(isFav ? L"★" : L"☆", favR, fontBody_, starCol, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

                // Push star button before row button so star hit takes precedence.
                buttons_.push_back(ButtonHit{ favId, favR, dev.id, L"" });
                buttons_.push_back(ButtonHit{ devId, devR, dev.id, L"" });
            }

            if (hasScroll) {
                const int sbX = deviceListRect_.right - scale(3);
                const float ratio = static_cast<float>(kVisibleDeviceRows) / static_cast<float>(total);
                const int trackH = listBot - listTop - scale(4);
                const int thumbH = (std::max)(scale(14), static_cast<int>(ratio * static_cast<float>(trackH)));
                const int maxOff = (std::max)(1, maxDeviceScrollOffset());
                const int thumbY = listTop + scale(2) + ((trackH - thumbH) * startIdx) / maxOff;
                RECT thumbR{ sbX, thumbY, sbX + scale(3), thumbY + thumbH };
                fillRoundRectAA(hdc, thumbR, 2.0f, Gdiplus::Color(255, 55, 65, 81));
            }
        }
    }

    // =========================================================================
    // 3. LEFT COLUMN: PANEL 2 — APLICATIVO & DYNAMIC VOLUME (y = 212..476, h = 264)
    // =========================================================================
    {
        const int py = scale(212);
        const int ph = scale(264);
        drawPanel(leftX, py, leftR, ph);

        RECT hdr{ leftX + cardPad, py + scale(12), leftR - cardPad - scale(88), py + scale(34) };
        drawText(L"Aplicativo", hdr, fontSection_, kColText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT refBtn{ leftR - cardPad - scale(82), py + scale(12), leftR - cardPad, py + scale(34) };
        if (hoverButtonId_ == kCtrlRefreshWindows) {
            fillRoundRectAA(hdc, refBtn, static_cast<float>(scale(7)), Gdiplus::Color(255, 32, 37, 49));
        }
        drawText(L"↻ Atualizar", refBtn, fontSmall_, hoverButtonId_ == kCtrlRefreshWindows ? kColText : kColSecondary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        buttons_.push_back(ButtonHit{ kCtrlRefreshWindows, refBtn, L"", L"" });

        // Scrollable list of "Todas as janelas" + open desktop windows
        const int listTop = py + scale(42);
        const int rowH = scale(30);
        const int listBot = listTop + kVisibleWindowRows * rowH;
        windowListRect_ = RECT{ leftX + cardPad, listTop, leftR - cardPad, listBot };

        const int totalItems = 1 + static_cast<int>(state_.openWindows.size());
        const int startIdx = std::clamp(windowScrollOffset_, 0, maxWindowScrollOffset());
        const bool hasScroll = totalItems > kVisibleWindowRows;
        const int rowRight = windowListRect_.right - (hasScroll ? scale(8) : 0);

        for (int r = 0; r < kVisibleWindowRows && (startIdx + r) < totalItems; ++r) {
            const int itemIdx = startIdx + r;
            const int ry = listTop + r * rowH;
            RECT rr{ windowListRect_.left, ry + scale(1), rowRight, ry + rowH - scale(1) };

            if (itemIdx == 0) {
                const bool isSelected = !hasSpecificTarget;
                const bool hovered = (hoverButtonId_ == kCtrlSelectAllWindows);
                if (isSelected) {
                    fillRoundRectAA(hdc, rr, static_cast<float>(scale(8)), Gdiplus::Color(255, 19, 38, 53));
                } else if (hovered) {
                    fillRoundRectAA(hdc, rr, static_cast<float>(scale(8)), Gdiplus::Color(255, 32, 37, 49));
                }

                const float dotCx = static_cast<float>(rr.left + scale(13));
                const float dotCy = static_cast<float>(rr.top + rr.bottom) * 0.5f;
                if (isSelected) {
                    fillCircleAA(hdc, dotCx, dotCy, static_cast<float>(scale(7)) * 0.5f, toGp(kColSky));
                } else {
                    fillCircleAA(hdc, dotCx, dotCy, static_cast<float>(scale(7)) * 0.5f, Gdiplus::Color(0, 0, 0, 0), Gdiplus::Color(255, 75, 85, 99), 1.3f);
                }

                RECT txtR{ rr.left + scale(25), rr.top, rr.right - scale(8), rr.bottom };
                drawText(L"Todas as janelas", txtR, isSelected ? fontBodyBold_ : fontBody_, isSelected ? kColText : kColSecondary, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                buttons_.push_back(ButtonHit{ kCtrlSelectAllWindows, rr, L"", L"" });
            } else {
                const size_t winIdx = static_cast<size_t>(itemIdx - 1);
                const auto& win = state_.openWindows[winIdx];
                const bool isTarget = hasSpecificTarget && equalsInsensitive(win.processName, state_.targetConfig.processName);
                const int btnId = kCtrlWindowBase + static_cast<int>(winIdx);
                const bool hovered = (hoverButtonId_ == btnId);

                if (isTarget) {
                    fillRoundRectAA(hdc, rr, static_cast<float>(scale(8)), Gdiplus::Color(255, 19, 38, 53));
                } else if (hovered) {
                    fillRoundRectAA(hdc, rr, static_cast<float>(scale(8)), Gdiplus::Color(255, 32, 37, 49));
                }

                const float dotCx = static_cast<float>(rr.left + scale(13));
                const float dotCy = static_cast<float>(rr.top + rr.bottom) * 0.5f;
                if (isTarget) {
                    fillCircleAA(hdc, dotCx, dotCy, static_cast<float>(scale(7)) * 0.5f, toGp(kColSky));
                } else if (win.hasAudioSession) {
                    RECT noteR{ rr.left + scale(5), rr.top, rr.left + scale(21), rr.bottom };
                    drawText(L"♪", noteR, fontSmall_, kColSky, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                } else {
                    fillCircleAA(hdc, dotCx, dotCy, static_cast<float>(scale(5)) * 0.5f, Gdiplus::Color(255, 75, 85, 99));
                }

                const std::wstring& displayTitle = !win.title.empty() ? win.title : win.processName;
                RECT txtR{ rr.left + scale(25), rr.top, rr.right - scale(8), rr.bottom };
                drawText(displayTitle, txtR, isTarget ? fontBodyBold_ : fontBody_, isTarget ? kColText : kColSecondary, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                buttons_.push_back(ButtonHit{ btnId, rr, win.processName, win.title });
            }
        }

        if (hasScroll) {
            const int sbX = windowListRect_.right - scale(3);
            const float ratio = static_cast<float>(kVisibleWindowRows) / static_cast<float>(totalItems);
            const int trackH = listBot - listTop - scale(4);
            const int thumbH = (std::max)(scale(14), static_cast<int>(ratio * static_cast<float>(trackH)));
            const int maxOff = (std::max)(1, maxWindowScrollOffset());
            const int thumbY = listTop + scale(2) + ((trackH - thumbH) * startIdx) / maxOff;
            RECT thumbR{ sbX, thumbY, sbX + scale(3), thumbY + thumbH };
            fillRoundRectAA(hdc, thumbR, 2.0f, Gdiplus::Color(255, 55, 65, 81));
        }

        // Contextual behavior toggle row (y + 168..192)
        const int modeY = py + scale(168);
        if (!hasSpecificTarget) {
            RECT hintR{ leftX + cardPad, modeY, leftR - cardPad, modeY + scale(24) };
            drawText(L"Ajustes aplicados a todo o áudio do PC", hintR, fontSmall_, kColMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        } else {
            const int segW = scale(206);
            RECT segBg{ leftX + cardPad, modeY, leftX + cardPad + segW, modeY + scale(24) };
            fillRoundRectAA(hdc, segBg, static_cast<float>(scale(7)), Gdiplus::Color(255, 17, 19, 24));

            const int halfW = segW / 2;
            RECT segFocus{ segBg.left + scale(2), segBg.top + scale(2), segBg.left + halfW - scale(1), segBg.bottom - scale(2) };
            RECT segRun{ segBg.left + halfW + scale(1), segBg.top + scale(2), segBg.right - scale(2), segBg.bottom - scale(2) };

            const bool isFocus = (state_.targetConfig.mode == TargetWindowMode::WhileFocused);
            const bool isRun = (state_.targetConfig.mode == TargetWindowMode::WhileRunning);

            if (isFocus) {
                fillRoundRectAA(hdc, segFocus, static_cast<float>(scale(5)), Gdiplus::Color(255, 25, 48, 66));
            } else if (hoverButtonId_ == kCtrlModeFocused) {
                fillRoundRectAA(hdc, segFocus, static_cast<float>(scale(5)), Gdiplus::Color(255, 32, 37, 49));
            }
            if (isRun) {
                fillRoundRectAA(hdc, segRun, static_cast<float>(scale(5)), Gdiplus::Color(255, 25, 48, 66));
            } else if (hoverButtonId_ == kCtrlModeRunning) {
                fillRoundRectAA(hdc, segRun, static_cast<float>(scale(5)), Gdiplus::Color(255, 32, 37, 49));
            }

            drawText(L"Só em foco", segFocus, fontSmall_, isFocus ? kColSky : kColSecondary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            drawText(L"Sempre aberto", segRun, fontSmall_, isRun ? kColSky : kColSecondary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            buttons_.push_back(ButtonHit{ kCtrlModeFocused, segFocus, L"", L"" });
            buttons_.push_back(ButtonHit{ kCtrlModeRunning, segRun, L"", L"" });

            RECT stR{ segBg.right + scale(8), modeY, leftR - cardPad, modeY + scale(24) };
            const std::wstring stTxt = state_.targetFilterActive ? L"● Ativo" : L"○ Pausado";
            drawText(stTxt, stR, fontSmall_, state_.targetFilterActive ? kColEmeraldHi : kColAmber, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        }

        drawHorizontalDivider(hdc, leftX + cardPad, leftR - cardPad, py + scale(200), kColDivider);

        // Unified dynamic primary volume slider: "Volume Geral" vs "Volume da Janela"
        if (!hasSpecificTarget) {
            wchar_t volBuf[32]{};
            std::swprintf(volBuf, 32, L"%d%%", static_cast<int>(std::lround(state_.masterVolumeScalar * 100.0f)));
            drawSlider(
                kCtrlMasterVol,
                L"Volume Geral",
                volBuf,
                leftX + cardPad, leftR - cardPad, py + scale(210),
                0.0f, 1.0f, state_.masterVolumeScalar, 0.01f, kColEmerald, false, true, true);
        } else {
            wchar_t volBuf[32]{};
            if (state_.targetHasSessionVolume) {
                std::swprintf(volBuf, 32, L"%d%%", static_cast<int>(std::lround(state_.targetSessionVolume * 100.0f)));
            } else {
                std::swprintf(volBuf, 32, L"Sem áudio");
            }
            drawSlider(
                kCtrlTargetVol,
                L"Volume da Janela",
                volBuf,
                leftX + cardPad, leftR - cardPad, py + scale(210),
                0.0f, 1.0f, state_.targetSessionVolume, 0.01f, kColSky, false, state_.targetHasSessionVolume, true);
        }
    }

    // =========================================================================
    // 4. RIGHT COLUMN: PANEL 3 — ABAFADOR DE TIROS (y = 64..268, h = 204)
    // =========================================================================
    {
        const int py = scale(64);
        const int ph = scale(204);
        drawPanel(rightX, py, rightR, ph);

        const bool protOn = !state_.dspConfig.bypassAll && state_.dspConfig.limiterEnabled;
        RECT hdr{ rightX + cardPad, py + scale(12), rightR - cardPad - scale(50), py + scale(36) };
        drawText(L"Abafador de Tiros", hdr, fontSection_, kColText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT togR{ rightR - cardPad - scale(40), py + scale(13), rightR - cardPad, py + scale(35) };
        drawToggleSwitchAA(hdc, togR, protOn, hoverButtonId_ == kCtrlToggleLimiter);
        buttons_.push_back(ButtonHit{ kCtrlToggleLimiter, togR, L"", L"" });

        // Minimalist Live Audio Bar (-48 to 0 dBFS)
        const int barLeft = rightX + cardPad;
        const int barRight = rightR - cardPad;
        RECT barR{ barLeft, py + scale(46), barRight, py + scale(54) };
        RECT capR{ barLeft, py + scale(58), barRight, py + scale(74) };
        meterAreaRect_ = RECT{ barLeft - scale(4), py + scale(42), barRight + scale(4), py + scale(76) };

        fillRoundRectAA(hdc, barR, static_cast<float>(scale(4)), Gdiplus::Color(255, 17, 19, 24));

        const int mw = barR.right - barR.left;
        if (liveHasApoTelemetry_) {
            const float inDb = dsp::linearToDb(livePeakInSmooth_);
            const float inNorm = std::clamp((inDb + 48.0f) / 48.0f, 0.0f, 1.0f);
            const int inPx = static_cast<int>(inNorm * static_cast<float>(mw));
            if (inPx > 4) {
                RECT inR{ barR.left, barR.top, (std::min)(barR.right, barR.left + inPx), barR.bottom };
                fillRoundRectAA(hdc, inR, static_cast<float>(scale(4)), Gdiplus::Color(180, 146, 64, 14));
            }
        }

        const float outDb = dsp::linearToDb(livePeakOutSmooth_);
        const float outNorm = std::clamp((outDb + 48.0f) / 48.0f, 0.0f, 1.0f);
        const int outPx = static_cast<int>(outNorm * static_cast<float>(mw));
        if (outPx > 4) {
            RECT outR{ barR.left, barR.top, (std::min)(barR.right, barR.left + outPx), barR.bottom };
            const bool overCeiling = (outDb > state_.dspConfig.ceilingDb) && protOn;
            fillRoundRectAA(hdc, outR, static_cast<float>(scale(4)), toGp(overCeiling ? kColAmber : kColEmerald));
        }

        // Red ceiling marker pill
        const float ceilNorm = std::clamp((state_.dspConfig.ceilingDb + 48.0f) / 48.0f, 0.0f, 1.0f);
        const int ceilX = barR.left + static_cast<int>(std::lround(ceilNorm * static_cast<float>(mw)));
        RECT ceilTick{ ceilX - scale(1), barR.top - scale(3), ceilX + scale(2), barR.bottom + scale(3) };
        fillRoundRectAA(hdc, ceilTick, 1.5f, toGp(kColCoral));

        // Single clean caption line below meter
        if (!protOn) {
            drawText(L"Desativado", capR, fontSmall_, kColMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        } else if (liveHasApoTelemetry_ && liveGrDb_ < -0.2f) {
            wchar_t grBuf[64]{};
            std::swprintf(grBuf, 64, L"Reduzindo pico: %.1f dB", liveGrDb_);
            drawText(grBuf, capR, fontSmall_, kColAmber, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        } else {
            drawText(L"Nível em tempo real", capR, fontSmall_, kColMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }

        wchar_t ceilBuf[32]{};
        std::swprintf(ceilBuf, 32, L"%.0f dB", state_.dspConfig.ceilingDb);
        drawSlider(
            kCtrlCeiling,
            L"Limite de Tiros",
            ceilBuf,
            rightX + cardPad, rightR - cardPad, py + scale(86),
            kCeilingMinDb, kCeilingMaxDb, state_.dspConfig.ceilingDb, 1.0f, kColCoral, false, true, false);

        wchar_t boostBuf[32]{};
        if (state_.dspConfig.preGainDb < 0.05f) {
            std::swprintf(boostBuf, 32, L"0 dB");
        } else {
            std::swprintf(boostBuf, 32, L"+%.1f dB", state_.dspConfig.preGainDb);
        }
        drawSlider(
            kCtrlPreGain,
            L"Realce de Passos",
            boostBuf,
            rightX + cardPad, rightR - cardPad, py + scale(142),
            kPreGainMinDb, kPreGainMaxDb, state_.dspConfig.preGainDb, 0.5f, kColEmerald, false, true, false);
    }

    // =========================================================================
    // 5. RIGHT COLUMN: PANEL 4 — EQUALIZADOR (y = 282..476, h = 194)
    // =========================================================================
    {
        const int py = scale(282);
        const int ph = scale(194);
        drawPanel(rightX, py, rightR, ph);

        RECT hdr{ rightX + cardPad, py + scale(12), rightR - cardPad - scale(64), py + scale(34) };
        drawText(L"Equalizador", hdr, fontSection_, kColText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT rstR{ rightR - cardPad - scale(56), py + scale(12), rightR - cardPad, py + scale(34) };
        if (hoverButtonId_ == kCtrlResetEq) {
            fillRoundRectAA(hdc, rstR, static_cast<float>(scale(7)), Gdiplus::Color(255, 32, 37, 49));
        }
        drawText(L"Zerar", rstR, fontSmall_, hoverButtonId_ == kCtrlResetEq ? kColText : kColSecondary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        buttons_.push_back(ButtonHit{ kCtrlResetEq, rstR, L"", L"" });

        auto fmtEqDb = [](wchar_t* buf, size_t n, float v) {
            if (std::abs(v) < 0.05f) {
                std::swprintf(buf, n, L"0 dB");
            } else {
                std::swprintf(buf, n, (v > 0.0f) ? L"+%.1f dB" : L"%.1f dB", v);
            }
        };
        wchar_t bBuf[32]{}, mBuf[32]{}, tBuf[32]{};
        fmtEqDb(bBuf, 32, state_.dspConfig.eqBassDb);
        fmtEqDb(mBuf, 32, state_.dspConfig.eqMidDb);
        fmtEqDb(tBuf, 32, state_.dspConfig.eqTrebleDb);

        drawSlider(kCtrlBass,   L"Graves", bBuf, rightX + cardPad, rightR - cardPad, py + scale(46),  kEqMinDb, kEqMaxDb, state_.dspConfig.eqBassDb,   0.5f, kColEmerald, true, true, false);
        drawSlider(kCtrlMid,    L"Médios", mBuf, rightX + cardPad, rightR - cardPad, py + scale(96),  kEqMinDb, kEqMaxDb, state_.dspConfig.eqMidDb,    0.5f, kColSky,     true, true, false);
        drawSlider(kCtrlTreble, L"Agudos", tBuf, rightX + cardPad, rightR - cardPad, py + scale(146), kEqMinDb, kEqMaxDb, state_.dspConfig.eqTrebleDb, 0.5f, kColEmerald, true, true, false);
    }

    // =========================================================================
    // 6. MINIMAL FOOTER (y = 486..514)
    // =========================================================================
    {
        const int footTop = scale(486);
        const int footBot = scale(512);
        const bool isInstalled = (state_.apoStatus != ApoUiStatus::NotInstalled);

        if (!isInstalled) {
            RECT linkR{ leftX, footTop, leftX + scale(210), footBot };
            if (hoverButtonId_ == kCtrlApoAction) {
                fillRoundRectAA(hdc, linkR, static_cast<float>(scale(6)), Gdiplus::Color(255, 32, 37, 49));
            }
            drawText(L"Instalar motor de áudio (Admin)", linkR, fontSmall_, kColAmber, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            buttons_.push_back(ButtonHit{ kCtrlApoAction, linkR, state_.activeDeviceId, L"" });
        } else {
            RECT updR{ leftX, footTop, leftX + scale(104), footBot };
            if (hoverButtonId_ == kCtrlApoUpdate) {
                fillRoundRectAA(hdc, updR, static_cast<float>(scale(6)), Gdiplus::Color(255, 32, 37, 49));
            }
            const COLORREF updCol = (state_.apoStatus == ApoUiStatus::RegisteredNotLoaded)
                ? kColAmber
                : (hoverButtonId_ == kCtrlApoUpdate ? kColText : kColSecondary);
            drawText(L"Atualizar motor", updR, fontSmall_, updCol, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            buttons_.push_back(ButtonHit{ kCtrlApoUpdate, updR, state_.activeDeviceId, L"" });

            RECT sepR{ updR.right, footTop, updR.right + scale(14), footBot };
            drawText(L"·", sepR, fontSmall_, kColMuted, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            RECT remR{ sepR.right, footTop, sepR.right + scale(104), footBot };
            if (hoverButtonId_ == kCtrlApoAction) {
                fillRoundRectAA(hdc, remR, static_cast<float>(scale(6)), Gdiplus::Color(255, 32, 37, 49));
            }
            drawText(L"Remover motor", remR, fontSmall_, hoverButtonId_ == kCtrlApoAction ? kColText : kColMuted, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            buttons_.push_back(ButtonHit{ kCtrlApoAction, remR, state_.activeDeviceId, L"" });
        }

        RECT hintR{ w / 2 - scale(10), footTop, rightR, footBot };
        drawText(L"Ctrl+Alt+S trocar saída  ·  Ctrl+Alt+L abafador", hintR, fontSmall_, kColMuted, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }
}

void SettingsWindow::applySliderAtX(const SliderHit& s, int x) {
    if (!s.enabled) {
        return;
    }
    const int left = s.trackRect.left + scale(8);
    const int right = s.trackRect.right - scale(8);
    const float span = static_cast<float>((std::max)(1, right - left));
    const float norm = std::clamp(static_cast<float>(x - left) / span, 0.0f, 1.0f);
    float val = s.minVal + norm * (s.maxVal - s.minVal);
    if (s.step > 0.0f) {
        val = std::round(val / s.step) * s.step;
    }
    val = std::clamp(val, s.minVal, s.maxVal);

    if (s.id == kCtrlMasterVol) {
        state_.masterVolumeScalar = val;
        if (callbacks_.onMasterVolumeChanged) {
            callbacks_.onMasterVolumeChanged(val);
        }
    } else if (s.id == kCtrlTargetVol) {
        state_.targetSessionVolume = val;
        if (callbacks_.onTargetVolumeChanged) {
            callbacks_.onTargetVolumeChanged(val);
        }
    } else {
        switch (s.id) {
        case kCtrlCeiling: state_.dspConfig.ceilingDb = val; break;
        case kCtrlPreGain: state_.dspConfig.preGainDb = val; break;
        case kCtrlBass:    state_.dspConfig.eqBassDb = val; break;
        case kCtrlMid:     state_.dspConfig.eqMidDb = val; break;
        case kCtrlTreble:  state_.dspConfig.eqTrebleDb = val; break;
        default: break;
        }
        if (callbacks_.onDspConfigChanged) {
            callbacks_.onDspConfigChanged(state_.dspConfig);
        }
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::handleMouseDown(int x, int y) {
    POINT pt{ x, y };
    for (const auto& s : sliders_) {
        if (s.enabled && PtInRect(&s.trackRect, pt)) {
            activeDragSliderId_ = s.id;
            SetCapture(hwnd_);
            applySliderAtX(s, x);
            return;
        }
    }

    for (const auto& b : buttons_) {
        if (!PtInRect(&b.rect, pt)) {
            continue;
        }

        if (b.id == kCtrlToggleLimiter) {
            if (state_.dspConfig.bypassAll) {
                state_.dspConfig.bypassAll = false;
                state_.dspConfig.limiterEnabled = true;
            } else {
                state_.dspConfig.limiterEnabled = !state_.dspConfig.limiterEnabled;
            }
            if (callbacks_.onDspConfigChanged) {
                callbacks_.onDspConfigChanged(state_.dspConfig);
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
        } else if (b.id == kCtrlResetEq) {
            state_.dspConfig.eqBassDb = 0.0f;
            state_.dspConfig.eqMidDb = 0.0f;
            state_.dspConfig.eqTrebleDb = 0.0f;
            if (callbacks_.onDspConfigChanged) {
                callbacks_.onDspConfigChanged(state_.dspConfig);
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
        } else if (b.id == kCtrlApoAction) {
            if (callbacks_.onToggleApoInstall) {
                callbacks_.onToggleApoInstall(state_.apoStatus == ApoUiStatus::NotInstalled);
            }
        } else if (b.id == kCtrlApoUpdate) {
            if (callbacks_.onToggleApoInstall) {
                callbacks_.onToggleApoInstall(true);
            }
        } else if (b.id == kCtrlRefreshWindows) {
            if (callbacks_.onRefreshOpenWindows) {
                callbacks_.onRefreshOpenWindows();
            }
        } else if (b.id == kCtrlSelectAllWindows) {
            state_.targetConfig.mode = TargetWindowMode::Always;
            state_.targetConfig.processName.clear();
            state_.targetConfig.windowTitle.clear();
            if (callbacks_.onTargetConfigChanged) {
                callbacks_.onTargetConfigChanged(state_.targetConfig);
            }
        } else if (b.id == kCtrlModeFocused) {
            state_.targetConfig.mode = TargetWindowMode::WhileFocused;
            if (callbacks_.onTargetConfigChanged) {
                callbacks_.onTargetConfigChanged(state_.targetConfig);
            }
        } else if (b.id == kCtrlModeRunning) {
            state_.targetConfig.mode = TargetWindowMode::WhileRunning;
            if (callbacks_.onTargetConfigChanged) {
                callbacks_.onTargetConfigChanged(state_.targetConfig);
            }
        } else if (b.id >= kCtrlFavBase && b.id < kCtrlWindowBase) {
            if (callbacks_.onToggleFavorite) {
                callbacks_.onToggleFavorite(b.payloadStr);
            }
        } else if (b.id >= kCtrlDeviceBase && b.id < kCtrlFavBase) {
            if (callbacks_.onSelectDevice) {
                callbacks_.onSelectDevice(b.payloadStr);
            }
        } else if (b.id >= kCtrlWindowBase) {
            const bool alreadySelected =
                !state_.targetConfig.processName.empty() &&
                state_.targetConfig.mode != TargetWindowMode::Always &&
                equalsInsensitive(b.payloadStr, state_.targetConfig.processName);
            if (alreadySelected) {
                state_.targetConfig.mode = TargetWindowMode::Always;
                state_.targetConfig.processName.clear();
                state_.targetConfig.windowTitle.clear();
            } else {
                state_.targetConfig.processName = b.payloadStr;
                state_.targetConfig.windowTitle = b.payloadAux;
                if (state_.targetConfig.mode == TargetWindowMode::Always) {
                    state_.targetConfig.mode = TargetWindowMode::WhileFocused;
                }
            }
            if (callbacks_.onTargetConfigChanged) {
                callbacks_.onTargetConfigChanged(state_.targetConfig);
            }
        }
        return;
    }
}

void SettingsWindow::handleMouseMove(int x, int y) {
    if (!trackingMouse_) {
        TRACKMOUSEEVENT tme{};
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = hwnd_;
        trackingMouse_ = (TrackMouseEvent(&tme) != FALSE);
    }

    if (activeDragSliderId_ != kCtrlNone) {
        for (const auto& s : sliders_) {
            if (s.id == activeDragSliderId_) {
                applySliderAtX(s, x);
                return;
            }
        }
        return;
    }

    POINT pt{ x, y };
    int newHoverBtn = kCtrlNone;
    for (const auto& b : buttons_) {
        if (PtInRect(&b.rect, pt)) {
            newHoverBtn = b.id;
            break;
        }
    }

    int newHoverSlider = kCtrlNone;
    if (newHoverBtn == kCtrlNone) {
        for (const auto& s : sliders_) {
            if (s.enabled && PtInRect(&s.trackRect, pt)) {
                newHoverSlider = s.id;
                break;
            }
        }
    }

    if (newHoverBtn != hoverButtonId_ || newHoverSlider != hoverSliderId_) {
        hoverButtonId_ = newHoverBtn;
        hoverSliderId_ = newHoverSlider;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::handleMouseUp() {
    if (activeDragSliderId_ != kCtrlNone) {
        activeDragSliderId_ = kCtrlNone;
        if (GetCapture() == hwnd_) {
            ReleaseCapture();
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::handleMouseWheel(short delta, int clientX, int clientY) {
    POINT pt{ clientX, clientY };
    const int step = (delta > 0) ? -1 : 1;

    if (PtInRect(&deviceListRect_, pt)) {
        const int next = std::clamp(deviceScrollOffset_ + step, 0, maxDeviceScrollOffset());
        if (next != deviceScrollOffset_) {
            deviceScrollOffset_ = next;
            InvalidateRect(hwnd_, &deviceListRect_, FALSE);
        }
        return;
    }

    if (PtInRect(&windowListRect_, pt)) {
        const int next = std::clamp(windowScrollOffset_ + step, 0, maxWindowScrollOffset());
        if (next != windowScrollOffset_) {
            windowScrollOffset_ = next;
            InvalidateRect(hwnd_, &windowListRect_, FALSE);
        }
    }
}

} // namespace peakswap::tray
