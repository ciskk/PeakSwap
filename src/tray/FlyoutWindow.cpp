#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "FlyoutWindow.h"
#include "DspUtils.h"
#include "resource.h"

#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace peakswap::tray {

namespace {

constexpr const wchar_t* kFlyoutClassName = L"PeakSwapFlyoutWnd";
constexpr UINT_PTR kTimerMeterId = 1;
constexpr UINT kTimerMeterMs = 33; // ~30 FPS when visible

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

constexpr COLORREF kColBg = RGB(24, 24, 27);           // #18181B
constexpr COLORREF kColCard = RGB(39, 39, 42);         // #27272A
constexpr COLORREF kColCardBorder = RGB(63, 63, 70);   // #3F3F46
constexpr COLORREF kColRowHover = RGB(52, 52, 58);     // #34343A
constexpr COLORREF kColRowActive = RGB(20, 83, 45);    // dark emerald tint
constexpr COLORREF kColText = RGB(244, 244, 245);      // #F4F4F5
constexpr COLORREF kColMuted = RGB(161, 161, 170);     // #A1A1AA
constexpr COLORREF kColAccent = RGB(16, 185, 129);     // #10B981
constexpr COLORREF kColAccentBright = RGB(52, 211, 153);
constexpr COLORREF kColTrack = RGB(63, 63, 70);
constexpr COLORREF kColRed = RGB(239, 68, 68);         // #EF4444
constexpr COLORREF kColAmber = RGB(245, 158, 11);      // #F59E0B
constexpr COLORREF kColGhostIn = RGB(120, 53, 15);     // muted amber input ghost

void fillRoundRect(HDC hdc, const RECT& r, int radius, COLORREF fill, COLORREF border) {
    HBRUSH hBrush = CreateSolidBrush(fill);
    HPEN hPen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ oldBrush = SelectObject(hdc, hBrush);
    HGDIOBJ oldPen = SelectObject(hdc, hPen);
    RoundRect(hdc, r.left, r.top, r.right, r.bottom, radius, radius);
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
    DeleteObject(hPen);
    DeleteObject(hBrush);
}

void fillSolid(HDC hdc, const RECT& r, COLORREF col) {
    HBRUSH hBrush = CreateSolidBrush(col);
    FillRect(hdc, &r, hBrush);
    DeleteObject(hBrush);
}

} // namespace

FlyoutWindow::FlyoutWindow() = default;

FlyoutWindow::~FlyoutWindow() {
    destroy();
}

bool FlyoutWindow::create(HINSTANCE hInstance, Callbacks callbacks) {
    hInstance_ = hInstance;
    callbacks_ = std::move(callbacks);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &FlyoutWindow::wndProc;
    wc.hInstance = hInstance_;
    wc.hIcon = LoadIconW(hInstance_, MAKEINTRESOURCEW(IDI_PEAKSWAP_ICON));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kFlyoutClassName;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kFlyoutClassName,
        L"PeakSwap",
        WS_POPUP,
        0, 0, 368, 560,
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
    DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));
    DWORD cornerPref = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));

    updateFonts();
    return true;
}

void FlyoutWindow::destroy() {
    if (hwnd_) {
        KillTimer(hwnd_, kTimerMeterId);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    releaseFonts();
}

int FlyoutWindow::scale(int logicalPx) const {
    return MulDiv(logicalPx, static_cast<int>(dpi_), 96);
}

void FlyoutWindow::updateFonts() {
    releaseFonts();
    auto makeFont = [&](int pt, int weight) -> HFONT {
        return CreateFontW(
            -MulDiv(pt, static_cast<int>(dpi_), 72),
            0, 0, 0, weight, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    };
    fontTitle_ = makeFont(12, FW_SEMIBOLD);
    fontSection_ = makeFont(9, FW_SEMIBOLD);
    fontBody_ = makeFont(9, FW_NORMAL);
    fontSmall_ = makeFont(8, FW_NORMAL);
}

void FlyoutWindow::releaseFonts() {
    auto del = [](HFONT& f) {
        if (f) {
            DeleteObject(f);
            f = nullptr;
        }
    };
    del(fontTitle_);
    del(fontSection_);
    del(fontBody_);
    del(fontSmall_);
}

void FlyoutWindow::setState(
    const std::vector<AudioOutputDevice>& devices,
    const std::vector<std::wstring>& favoriteIds,
    const std::wstring& activeDeviceId,
    float masterVolumeScalar,
    const DspConfig& dspConfig,
    ApoUiStatus apoStatus) {
    devices_ = devices;
    favoriteIds_ = favoriteIds;
    activeDeviceId_ = activeDeviceId;
    masterVolume_ = std::clamp(masterVolumeScalar, 0.0f, 1.0f);
    config_ = dspConfig;
    apoStatus_ = apoStatus;

    if (hwnd_ && IsWindowVisible(hwnd_)) {
        positionNearWorkArea();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void FlyoutWindow::positionNearWorkArea() {
    if (!hwnd_) {
        return;
    }
    const size_t shownDevices = std::min<size_t>(devices_.size(), 4);
    const int devRows = static_cast<int>(std::max<size_t>(1, shownDevices));
    const int logicalW = 374;
    const int logicalH = 478 + devRows * 28;
    const int w = scale(logicalW);
    const int h = scale(logicalH);

    RECT workArea{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    const int margin = scale(10);
    const int x = workArea.right - w - margin;
    const int y = workArea.bottom - h - margin;

    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
}

void FlyoutWindow::showNearTray() {
    if (!hwnd_) {
        return;
    }
    positionNearWorkArea();
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
    SetTimer(hwnd_, kTimerMeterId, kTimerMeterMs, nullptr);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void FlyoutWindow::hide() {
    if (!hwnd_) {
        return;
    }
    activeDragSliderId_ = kCtrlNone;
    if (GetCapture() == hwnd_) {
        ReleaseCapture();
    }
    KillTimer(hwnd_, kTimerMeterId);
    ShowWindow(hwnd_, SW_HIDE);
}

bool FlyoutWindow::isVisible() const {
    return hwnd_ && IsWindowVisible(hwnd_);
}

LRESULT CALLBACK FlyoutWindow::wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    FlyoutWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<FlyoutWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<FlyoutWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->handleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT FlyoutWindow::handleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) {
            hide();
        }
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
        positionNearWorkArea();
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
        const int width = std::max(1L, rc.right - rc.left);
        const int height = std::max(1L, rc.bottom - rc.top);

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

    case WM_LBUTTONDOWN:
        handleMouseDown(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
        return 0;

    case WM_MOUSEMOVE:
        handleMouseMove(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
        return 0;

    case WM_LBUTTONUP:
        handleMouseUp();
        return 0;

    case WM_CAPTURECHANGED:
        activeDragSliderId_ = kCtrlNone;
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

void FlyoutWindow::rebuildLayout() {
    sliders_.clear();
    buttons_.clear();
}

void FlyoutWindow::paint(HDC hdc) {
    rebuildLayout();

    RECT client{};
    GetClientRect(hwnd_, &client);
    fillSolid(hdc, client, kColBg);

    SetBkMode(hdc, TRANSPARENT);
    const int pad = scale(14);
    const int cardPad = scale(10);
    const int w = client.right - client.left;
    int y = pad;

    auto drawText = [&](const std::wstring& txt, const RECT& r, HFONT font, COLORREF col, UINT fmt) {
        SelectObject(hdc, font);
        SetTextColor(hdc, col);
        DrawTextW(hdc, txt.c_str(), static_cast<int>(txt.size()), const_cast<RECT*>(&r), fmt);
    };

    // 1. Header
    {
        RECT titleRect{ pad, y, w - pad - scale(210), y + scale(22) };
        drawText(L"PeakSwap", titleRect, fontTitle_, kColText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        std::wstring chipText = L"Motor APO: Não instalado neste fone";
        COLORREF chipTextCol = kColAmber;
        COLORREF chipBorderCol = kColCardBorder;
        if (apoStatus_ == ApoUiStatus::ActiveProcessing) {
            chipText = L"Motor APO: Ativo (Tempo Real)";
            chipTextCol = kColAccentBright;
            chipBorderCol = kColAccent;
        } else if (apoStatus_ == ApoUiStatus::InstalledStandby) {
            chipText = L"Motor APO: Conectado (Aguardando som)";
            chipTextCol = kColAccentBright;
            chipBorderCol = kColCardBorder;
        }

        RECT chipRect{ w - pad - scale(216), y + scale(2), w - pad, y + scale(20) };
        fillRoundRect(hdc, chipRect, scale(8), kColCard, chipBorderCol);
        drawText(chipText, chipRect, fontSmall_, chipTextCol, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        y += scale(24);

        std::wstring devName = L"Nenhum dispositivo";
        for (const auto& d : devices_) {
            if (d.id == activeDeviceId_ || d.isDefault) {
                devName = d.name;
                break;
            }
        }
        RECT devRect{ pad, y, w - pad, y + scale(18) };
        drawText(devName, devRect, fontSmall_, kColAccentBright, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        y += scale(24);
    }

    auto drawSlider = [&](int id, const std::wstring& label, const std::wstring& valText,
                          int cardLeft, int cardRight, int rowY,
                          float minVal, float maxVal, float curVal, float step, COLORREF fillCol) {
        RECT lblR{ cardLeft + cardPad, rowY, cardRight - cardPad - scale(72), rowY + scale(16) };
        RECT valR{ cardRight - cardPad - scale(72), rowY, cardRight - cardPad, rowY + scale(16) };
        drawText(label, lblR, fontBody_, kColText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        drawText(valText, valR, fontBody_, kColMuted, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

        const int trackY = rowY + scale(22);
        const int trackH = scale(5);
        RECT trackR{ cardLeft + cardPad, trackY, cardRight - cardPad, trackY + trackH };
        fillRoundRect(hdc, trackR, scale(4), kColTrack, kColTrack);

        const float norm = std::clamp((curVal - minVal) / std::max(0.0001f, maxVal - minVal), 0.0f, 1.0f);
        const int fillW = static_cast<int>(norm * static_cast<float>(trackR.right - trackR.left));
        if (fillW > 0) {
            RECT activeR{ trackR.left, trackR.top, trackR.left + fillW, trackR.bottom };
            fillRoundRect(hdc, activeR, scale(4), fillCol, fillCol);
        }

        const int thumbR = scale(6);
        const int thumbX = trackR.left + fillW;
        const int thumbCY = trackR.top + trackH / 2;
        HBRUSH tb = CreateSolidBrush(kColText);
        HPEN tp = CreatePen(PS_SOLID, 1, fillCol);
        HGDIOBJ ob = SelectObject(hdc, tb);
        HGDIOBJ op = SelectObject(hdc, tp);
        Ellipse(hdc, thumbX - thumbR, thumbCY - thumbR, thumbX + thumbR, thumbCY + thumbR);
        SelectObject(hdc, op);
        SelectObject(hdc, ob);
        DeleteObject(tp);
        DeleteObject(tb);

        RECT hitRect{ trackR.left - scale(6), rowY + scale(14), trackR.right + scale(6), trackR.bottom + scale(10) };
        sliders_.push_back(SliderHit{ id, hitRect, minVal, maxVal, step });
    };

    // 2. Output Devices Card
    {
        const size_t shown = std::min<size_t>(devices_.size(), 4);
        const int rows = static_cast<int>(std::max<size_t>(1, shown));
        const int cardH = scale(32) + rows * scale(28);
        RECT card{ pad, y, w - pad, y + cardH };
        fillRoundRect(hdc, card, scale(10), kColCard, kColCardBorder);

        RECT hdr{ card.left + cardPad, y + scale(7), card.right - cardPad, y + scale(23) };
        drawText(L"SAÍDAS DE SOM (★ = FAVORITO DO CLIQUE ESQUERDO)", hdr, fontSection_, kColMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        int ry = y + scale(27);
        if (devices_.empty()) {
            RECT emptyR{ card.left + cardPad, ry, card.right - cardPad, ry + scale(24) };
            drawText(L"Nenhuma saída ativa encontrada", emptyR, fontBody_, kColMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        } else {
            for (size_t i = 0; i < shown; ++i) {
                const auto& dev = devices_[i];
                const bool isDef = (dev.id == activeDeviceId_ || dev.isDefault);
                const bool isFav = std::find(favoriteIds_.begin(), favoriteIds_.end(), dev.id) != favoriteIds_.end();

                const int favSize = scale(22);
                RECT favR{ card.left + cardPad, ry + scale(2), card.left + cardPad + favSize, ry + scale(24) };
                RECT devBtnR{ favR.right + scale(6), ry + scale(1), card.right - cardPad, ry + scale(25) };

                const int favId = kCtrlFavBase + static_cast<int>(i);
                const int devId = kCtrlDeviceBase + static_cast<int>(i);

                if (isDef) {
                    fillRoundRect(hdc, devBtnR, scale(6), kColRowActive, kColAccent);
                } else if (hoverButtonId_ == devId) {
                    fillRoundRect(hdc, devBtnR, scale(6), kColRowHover, kColCardBorder);
                }

                drawText(isFav ? L"★" : L"☆", favR, fontBody_, isFav ? kColAmber : kColMuted, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

                RECT devTextR{ devBtnR.left + scale(8), devBtnR.top, devBtnR.right - scale(8), devBtnR.bottom };
                const std::wstring prefix = isDef ? L"● " : L"";
                drawText(prefix + dev.name, devTextR, fontBody_, kColText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                buttons_.push_back(ButtonHit{ favId, favR, dev.id });
                buttons_.push_back(ButtonHit{ devId, devBtnR, dev.id });
                ry += scale(28);
            }
        }
        y += cardH + scale(10);
    }

    // 3. Master Volume Card
    {
        const int cardH = scale(48);
        RECT card{ pad, y, w - pad, y + cardH };
        fillRoundRect(hdc, card, scale(10), kColCard, kColCardBorder);

        wchar_t volBuf[32]{};
        std::swprintf(volBuf, 32, L"%d%%", static_cast<int>(std::lround(masterVolume_ * 100.0f)));
        drawSlider(
            kCtrlMasterVol,
            L"Volume do Dispositivo",
            volBuf,
            card.left, card.right, y + scale(7),
            0.0f, 1.0f, masterVolume_, 0.01f, kColAccent);

        y += cardH + scale(10);
    }

    // 4. Abafador de Tiros Card + Dual Live Meter + 1-Click APO Button
    {
        const int cardH = scale(182);
        RECT card{ pad, y, w - pad, y + cardH };
        fillRoundRect(hdc, card, scale(10), kColCard, kColCardBorder);

        const bool protOn = !config_.bypassAll && config_.limiterEnabled;
        RECT hdrR{ card.left + cardPad, y + scale(8), card.right - cardPad - scale(76), y + scale(26) };
        drawText(L"ABAFADOR DE TIROS (POR ALTURA)", hdrR, fontSection_, kColMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT togR{ card.right - cardPad - scale(68), y + scale(6), card.right - cardPad, y + scale(26) };
        fillRoundRect(hdc, togR, scale(10), protOn ? kColAccent : kColTrack, protOn ? kColAccentBright : kColCardBorder);
        drawText(protOn ? L"ATIVO" : L"OFF", togR, fontSmall_, protOn ? RGB(10, 10, 12) : kColText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        buttons_.push_back(ButtonHit{ kCtrlToggleLimiter, togR, L"" });

        // Live meter bar (-48 dB to 0 dB) + Corte label
        const int meterBarW = (card.right - cardPad) - (card.left + cardPad) - scale(78);
        RECT meterR{ card.left + cardPad, y + scale(34), card.left + cardPad + meterBarW, y + scale(46) };
        RECT grTextR{ meterR.right + scale(6), y + scale(31), card.right - cardPad, y + scale(49) };
        meterAreaRect_ = RECT{ card.left + cardPad, y + scale(30), card.right - cardPad, y + scale(50) };

        fillRoundRect(hdc, meterR, scale(4), RGB(20, 20, 24), kColCardBorder);

        const int mw = meterR.right - meterR.left;
        if (liveHasApoTelemetry_) {
            const float inDb = peakswap::dsp::linearToDb(livePeakInSmooth_);
            const float inNorm = std::clamp((inDb + 48.0f) / 48.0f, 0.0f, 1.0f);
            const int inPx = static_cast<int>(inNorm * static_cast<float>(mw));
            if (inPx > 2) {
                RECT inR{ meterR.left + 1, meterR.top + 1, std::min(meterR.right - 1, meterR.left + inPx), meterR.bottom - 1 };
                fillSolid(hdc, inR, kColGhostIn);
            }
        }

        const float outDb = peakswap::dsp::linearToDb(livePeakOutSmooth_);
        const float outNorm = std::clamp((outDb + 48.0f) / 48.0f, 0.0f, 1.0f);
        const int outPx = static_cast<int>(outNorm * static_cast<float>(mw));
        if (outPx > 2) {
            RECT outR{ meterR.left + 1, meterR.top + 1, std::min(meterR.right - 1, meterR.left + outPx), meterR.bottom - 1 };
            const bool overCeiling = (outDb > config_.ceilingDb) && protOn;
            fillSolid(hdc, outR, overCeiling ? kColAmber : kColAccent);
        }

        // Red ceiling marker
        const float ceilNorm = std::clamp((config_.ceilingDb + 48.0f) / 48.0f, 0.0f, 1.0f);
        const int ceilX = meterR.left + static_cast<int>(ceilNorm * static_cast<float>(mw));
        RECT ceilMarker{ ceilX - scale(1), meterR.top - scale(2), ceilX + scale(2), meterR.bottom + scale(2) };
        fillSolid(hdc, ceilMarker, kColRed);

        wchar_t grBuf[32]{};
        if (liveHasApoTelemetry_ && liveGrDb_ < -0.1f) {
            std::swprintf(grBuf, 32, L"Corte: %.1f dB", liveGrDb_);
            drawText(grBuf, grTextR, fontSmall_, kColAmber, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        } else {
            drawText(L"Corte: 0.0 dB", grTextR, fontSmall_, kColMuted, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        }

        wchar_t ceilBuf[32]{};
        std::swprintf(ceilBuf, 32, L"%.0f dB", config_.ceilingDb);
        drawSlider(
            kCtrlCeiling,
            L"Teto Máximo (Corta acima)",
            ceilBuf,
            card.left, card.right, y + scale(54),
            kCeilingMinDb, kCeilingMaxDb, config_.ceilingDb, 1.0f, kColRed);

        wchar_t boostBuf[32]{};
        std::swprintf(boostBuf, 32, L"+%.0f dB", config_.preGainDb);
        drawSlider(
            kCtrlPreGain,
            L"Boost de Passos (Pré-Ganho)",
            boostBuf,
            card.left, card.right, y + scale(98),
            kPreGainMinDb, kPreGainMaxDb, config_.preGainDb, 0.5f, kColAccent);

        // 1-Click APO Install / Restore Button
        RECT apoBtnR{ card.left + cardPad, y + scale(146), card.right - cardPad, y + scale(172) };
        const bool isInstalled = (apoStatus_ != ApoUiStatus::NotInstalled);
        const COLORREF btnBg = isInstalled
            ? (hoverButtonId_ == kCtrlApoAction ? kColRowHover : kColBg)
            : (hoverButtonId_ == kCtrlApoAction ? kColAccentBright : kColRowActive);
        const COLORREF btnBorder = isInstalled ? kColCardBorder : kColAccent;
        const COLORREF btnTxt = isInstalled ? kColText : kColText;
        fillRoundRect(hdc, apoBtnR, scale(6), btnBg, btnBorder);
        drawText(
            isInstalled ? L"Restaurar Áudio Original (Remover APO)" : L"Ativar Motor APO neste Dispositivo (Admin)",
            apoBtnR,
            fontSmall_,
            btnTxt,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        buttons_.push_back(ButtonHit{ kCtrlApoAction, apoBtnR, activeDeviceId_ });

        y += cardH + scale(10);
    }

    // 5. Equalizer 3-Band Card
    {
        const int cardH = scale(152);
        RECT card{ pad, y, w - pad, y + cardH };
        fillRoundRect(hdc, card, scale(10), kColCard, kColCardBorder);

        RECT hdrR{ card.left + cardPad, y + scale(8), card.right - cardPad - scale(82), y + scale(24) };
        drawText(L"EQUALIZADOR (TONALIDADE)", hdrR, fontSection_, kColMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT rstR{ card.right - cardPad - scale(76), y + scale(6), card.right - cardPad, y + scale(24) };
        fillRoundRect(hdc, rstR, scale(6), hoverButtonId_ == kCtrlResetEq ? kColRowHover : kColBg, kColCardBorder);
        drawText(L"Resetar EQ", rstR, fontSmall_, kColText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        buttons_.push_back(ButtonHit{ kCtrlResetEq, rstR, L"" });

        auto fmtDb = [](wchar_t* buf, size_t n, float v) {
            std::swprintf(buf, n, (v >= 0.05f) ? L"+%.1f dB" : L"%.1f dB", v);
        };
        wchar_t bBuf[32]{}, mBuf[32]{}, tBuf[32]{};
        fmtDb(bBuf, 32, config_.eqBassDb);
        fmtDb(mBuf, 32, config_.eqMidDb);
        fmtDb(tBuf, 32, config_.eqTrebleDb);

        drawSlider(kCtrlBass, L"Graves (120 Hz)", bBuf, card.left, card.right, y + scale(28), kEqMinDb, kEqMaxDb, config_.eqBassDb, 0.5f, kColAccent);
        drawSlider(kCtrlMid, L"Médios (1 kHz)", mBuf, card.left, card.right, y + scale(68), kEqMinDb, kEqMaxDb, config_.eqMidDb, 0.5f, kColAccent);
        drawSlider(kCtrlTreble, L"Agudos (6 kHz)", tBuf, card.left, card.right, y + scale(108), kEqMinDb, kEqMaxDb, config_.eqTrebleDb, 0.5f, kColAccent);

        y += cardH + scale(8);
    }

    // 6. Footer
    {
        RECT footR{ pad, y, w - pad, y + scale(18) };
        drawText(L"Ctrl+Alt+S: Trocar saída  •  Ctrl+Alt+L: Abafador  •  Salvo por dispositivo",
                 footR, fontSmall_, kColMuted, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

void FlyoutWindow::applySliderAtX(const SliderHit& s, int x) {
    const int left = s.trackRect.left + scale(6);
    const int right = s.trackRect.right - scale(6);
    const float span = static_cast<float>(std::max(1, right - left));
    const float norm = std::clamp(static_cast<float>(x - left) / span, 0.0f, 1.0f);
    float val = s.minVal + norm * (s.maxVal - s.minVal);
    if (s.step > 0.0f) {
        val = std::round(val / s.step) * s.step;
    }
    val = std::clamp(val, s.minVal, s.maxVal);

    if (s.id == kCtrlMasterVol) {
        masterVolume_ = val;
        if (callbacks_.onMasterVolumeChanged) {
            callbacks_.onMasterVolumeChanged(masterVolume_);
        }
    } else {
        switch (s.id) {
        case kCtrlCeiling: config_.ceilingDb = val; break;
        case kCtrlPreGain: config_.preGainDb = val; break;
        case kCtrlBass:    config_.eqBassDb = val; break;
        case kCtrlMid:     config_.eqMidDb = val; break;
        case kCtrlTreble:  config_.eqTrebleDb = val; break;
        default: break;
        }
        if (callbacks_.onDspConfigChanged) {
            callbacks_.onDspConfigChanged(config_);
        }
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void FlyoutWindow::handleMouseDown(int x, int y) {
    POINT pt{ x, y };
    for (const auto& s : sliders_) {
        if (PtInRect(&s.trackRect, pt)) {
            activeDragSliderId_ = s.id;
            SetCapture(hwnd_);
            applySliderAtX(s, x);
            return;
        }
    }

    for (const auto& b : buttons_) {
        if (PtInRect(&b.rect, pt)) {
            if (b.id == kCtrlToggleLimiter) {
                if (config_.bypassAll) {
                    config_.bypassAll = false;
                    config_.limiterEnabled = true;
                } else {
                    config_.limiterEnabled = !config_.limiterEnabled;
                }
                if (callbacks_.onDspConfigChanged) {
                    callbacks_.onDspConfigChanged(config_);
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
            } else if (b.id == kCtrlResetEq) {
                config_.eqBassDb = 0.0f;
                config_.eqMidDb = 0.0f;
                config_.eqTrebleDb = 0.0f;
                if (callbacks_.onDspConfigChanged) {
                    callbacks_.onDspConfigChanged(config_);
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
            } else if (b.id == kCtrlApoAction) {
                if (callbacks_.onToggleApoInstall) {
                    const bool shouldInstall = (apoStatus_ == ApoUiStatus::NotInstalled);
                    callbacks_.onToggleApoInstall(shouldInstall);
                }
            } else if (b.id >= kCtrlFavBase && b.id < kCtrlFavBase + 64) {
                if (callbacks_.onToggleFavorite) {
                    callbacks_.onToggleFavorite(b.deviceId);
                }
            } else if (b.id >= kCtrlDeviceBase && b.id < kCtrlFavBase) {
                if (callbacks_.onSelectDevice) {
                    callbacks_.onSelectDevice(b.deviceId);
                }
            }
            return;
        }
    }
}

void FlyoutWindow::handleMouseMove(int x, int y) {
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
    int newHover = kCtrlNone;
    for (const auto& b : buttons_) {
        if (PtInRect(&b.rect, pt)) {
            newHover = b.id;
            break;
        }
    }
    if (newHover != hoverButtonId_) {
        hoverButtonId_ = newHover;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void FlyoutWindow::handleMouseUp() {
    if (activeDragSliderId_ != kCtrlNone) {
        activeDragSliderId_ = kCtrlNone;
        if (GetCapture() == hwnd_) {
            ReleaseCapture();
        }
    }
}

} // namespace peakswap::tray
