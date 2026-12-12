#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "SettingsWindow.h"
#include "DspUtils.h"
#include "resource.h"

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

constexpr int kLogicalClientW = 856;
constexpr int kLogicalClientH = 612;
constexpr int kVisibleWindowRows = 4;

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

// Modern Obsidian & Emerald/Cyan Dark Palette
constexpr COLORREF kColBg = RGB(14, 17, 23);           // #0E1117
constexpr COLORREF kColCard = RGB(22, 27, 38);         // #161B26
constexpr COLORREF kColCardInner = RGB(17, 21, 30);    // #11151E
constexpr COLORREF kColCardBorder = RGB(37, 45, 61);   // #252D3D
constexpr COLORREF kColRowHover = RGB(35, 44, 62);     // #232C3E
constexpr COLORREF kColRowActive = RGB(14, 58, 47);    // deep emerald tint
constexpr COLORREF kColRowTarget = RGB(16, 48, 66);    // deep cyan tint
constexpr COLORREF kColText = RGB(243, 244, 246);      // #F3F4F6
constexpr COLORREF kColMuted = RGB(148, 163, 184);     // #94A3B8
constexpr COLORREF kColDim = RGB(100, 116, 139);       // #64748B
constexpr COLORREF kColEmerald = RGB(16, 185, 129);    // #10B981
constexpr COLORREF kColEmeraldHi = RGB(52, 211, 153);  // #34D399
constexpr COLORREF kColCyan = RGB(34, 211, 238);       // #22D3EE
constexpr COLORREF kColTrack = RGB(45, 55, 72);        // #2D3748
constexpr COLORREF kColRed = RGB(239, 68, 68);         // #EF4444
constexpr COLORREF kColAmber = RGB(245, 158, 11);      // #F59E0B
constexpr COLORREF kColGhostIn = RGB(146, 64, 14);     // warm amber input bar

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
        L"PeakSwap — Configurações Avançadas",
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
    fontTitle_ = makeFont(14, FW_BOLD);
    fontSubtitle_ = makeFont(9, FW_NORMAL);
    fontSection_ = makeFont(8, FW_BOLD);
    fontBody_ = makeFont(9, FW_NORMAL);
    fontSmall_ = makeFont(8, FW_NORMAL);
    fontBadge_ = makeFont(8, FW_SEMIBOLD);
}

void SettingsWindow::releaseFonts() {
    auto del = [](HFONT& f) {
        if (f) {
            DeleteObject(f);
            f = nullptr;
        }
    };
    del(fontTitle_);
    del(fontSubtitle_);
    del(fontSection_);
    del(fontBody_);
    del(fontSmall_);
    del(fontBadge_);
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
    state_ = std::move(state);
    windowScrollOffset_ = std::clamp(windowScrollOffset_, 0, maxWindowScrollOffset());
    if (hwnd_ && IsWindowVisible(hwnd_)) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

int SettingsWindow::maxWindowScrollOffset() const {
    const int total = static_cast<int>(state_.openWindows.size());
    return std::max(0, total - kVisibleWindowRows);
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
        handleMouseDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;

    case WM_MOUSEMOVE:
        handleMouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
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
    fillSolid(hdc, client, kColBg);
    SetBkMode(hdc, TRANSPARENT);

    const int w = client.right - client.left;
    const int h = client.bottom - client.top;
    const int margin = scale(18);
    const int colGap = scale(12);
    const int cardPad = scale(14);

    auto drawText = [&](const std::wstring& txt, const RECT& r, HFONT font, COLORREF col, UINT fmt) {
        SelectObject(hdc, font);
        SetTextColor(hdc, col);
        DrawTextW(hdc, txt.c_str(), static_cast<int>(txt.size()), const_cast<RECT*>(&r), fmt);
    };

    auto drawSlider = [&](int id, const std::wstring& label, const std::wstring& valText,
                          int leftX, int rightX, int rowY,
                          float minVal, float maxVal, float curVal, float step,
                          COLORREF fillCol, bool bipolar, bool enabled) {
        const COLORREF lblCol = enabled ? kColText : kColDim;
        const COLORREF valCol = enabled ? kColMuted : kColDim;

        RECT lblR{ leftX, rowY, rightX - scale(76), rowY + scale(16) };
        RECT valR{ rightX - scale(76), rowY, rightX, rowY + scale(16) };
        drawText(label, lblR, fontBody_, lblCol, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        drawText(valText, valR, fontBody_, valCol, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

        const int trackY = rowY + scale(21);
        const int trackH = scale(6);
        RECT trackR{ leftX, trackY, rightX, trackY + trackH };
        fillRoundRect(hdc, trackR, scale(4), kColTrack, kColTrack);

        const float spanVal = std::max(0.0001f, maxVal - minVal);
        const float norm = std::clamp((curVal - minVal) / spanVal, 0.0f, 1.0f);
        const int trackW = trackR.right - trackR.left;
        const int thumbX = trackR.left + static_cast<int>(norm * static_cast<float>(trackW));

        if (enabled) {
            if (bipolar) {
                const int centerX = trackR.left + trackW / 2;
                const int fillLeft = std::min(centerX, thumbX);
                const int fillRight = std::max(centerX, thumbX);
                if (fillRight - fillLeft > 1) {
                    RECT activeR{ fillLeft, trackR.top, fillRight, trackR.bottom };
                    fillRoundRect(hdc, activeR, scale(3), fillCol, fillCol);
                }
                RECT tick{ centerX - 1, trackR.top - scale(3), centerX + 1, trackR.bottom + scale(3) };
                fillSolid(hdc, tick, kColMuted);
            } else if (thumbX > trackR.left + 1) {
                RECT activeR{ trackR.left, trackR.top, thumbX, trackR.bottom };
                fillRoundRect(hdc, activeR, scale(4), fillCol, fillCol);
            }

            const int thumbR = scale(6);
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
        }

        if (enabled) {
            RECT hitR{ trackR.left - scale(6), rowY + scale(13), trackR.right + scale(6), trackR.bottom + scale(10) };
            sliders_.push_back(SliderHit{ id, hitR, minVal, maxVal, step, true });
        }
    };

    // =========================================================================
    // 1. HEADER BAR
    // =========================================================================
    int curY = scale(14);
    {
        if (appIcon_) {
            DrawIconEx(hdc, margin, curY + scale(2), appIcon_, scale(32), scale(32), 0, nullptr, DI_NORMAL);
        }
        const int textX = margin + scale(42);
        RECT titleR{ textX, curY, textX + scale(260), curY + scale(22) };
        drawText(L"PeakSwap", titleR, fontTitle_, kColText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT subR{ textX, curY + scale(22), textX + scale(320), curY + scale(38) };
        drawText(L"Áudio Competitivo  •  Latência ~1,5 ms", subR, fontSubtitle_, kColMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        // Right-aligned status pills
        std::wstring apoTxt = L"○ APO Não instalado";
        COLORREF apoCol = kColAmber;
        COLORREF apoBdr = kColCardBorder;
        if (state_.apoStatus == ApoUiStatus::ActiveProcessing) {
            apoTxt = L"● APO Ativo (Tempo Real)";
            apoCol = kColEmeraldHi;
            apoBdr = kColEmerald;
        } else if (state_.apoStatus == ApoUiStatus::ConnectedStandby) {
            apoTxt = L"● APO Conectado";
            apoCol = kColCyan;
            apoBdr = kColCardBorder;
        } else if (state_.apoStatus == ApoUiStatus::RegisteredNotLoaded) {
            apoTxt = L"⚠ APO Aguardando áudio";
            apoCol = kColAmber;
            apoBdr = kColAmber;
        }

        RECT apoBadge{ w - margin - scale(186), curY + scale(6), w - margin, curY + scale(30) };
        fillRoundRect(hdc, apoBadge, scale(10), kColCard, apoBdr);
        drawText(apoTxt, apoBadge, fontBadge_, apoCol, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        const bool userProtOn = !state_.dspConfig.bypassAll && state_.dspConfig.limiterEnabled;
        std::wstring effTxt = L"○ Abafador OFF";
        COLORREF effCol = kColMuted;
        COLORREF effBdr = kColCardBorder;
        if (userProtOn) {
            if (state_.targetFilterActive) {
                effTxt = L"● Filtro Ativo";
                effCol = kColEmeraldHi;
                effBdr = kColEmerald;
            } else {
                effTxt = L"○ Pausado (Alvo)";
                effCol = kColAmber;
                effBdr = kColAmber;
            }
        }
        RECT effBadge{ apoBadge.left - scale(142), curY + scale(6), apoBadge.left - scale(8), curY + scale(30) };
        fillRoundRect(hdc, effBadge, scale(10), kColCard, effBdr);
        drawText(effTxt, effBadge, fontBadge_, effCol, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        curY += scale(48);
    }

    const int leftW = scale(392);
    const int leftX = margin;
    const int leftR = leftX + leftW;
    const int rightX = leftR + colGap;
    const int rightR = w - margin;

    // =========================================================================
    // 2. LEFT COLUMN
    // =========================================================================
    int ly = curY;

    // Card 1: Audio Outputs & Master Volume & APO Activation
    {
        const int cardH = scale(254);
        RECT card{ leftX, ly, leftR, ly + cardH };
        fillRoundRect(hdc, card, scale(12), kColCard, kColCardBorder);

        RECT hdr{ leftX + cardPad, ly + scale(10), leftR - cardPad, ly + scale(26) };
        drawText(L"SAÍDAS DE ÁUDIO (★ = CLIQUE ESQUERDO)", hdr, fontSection_, kColMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        int ry = ly + scale(32);
        const size_t shown = std::min<size_t>(state_.devices.size(), 4);
        if (state_.devices.empty()) {
            RECT emptyR{ leftX + cardPad, ry, leftR - cardPad, ry + scale(26) };
            drawText(L"Nenhuma saída ativa encontrada", emptyR, fontBody_, kColMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        } else {
            for (size_t i = 0; i < shown; ++i) {
                const auto& dev = state_.devices[i];
                const bool isDef = (dev.id == state_.activeDeviceId || dev.isDefault);
                const bool isFav = std::find(state_.favoriteIds.begin(), state_.favoriteIds.end(), dev.id) != state_.favoriteIds.end();

                const int favW = scale(24);
                RECT favR{ leftX + cardPad, ry + scale(2), leftX + cardPad + favW, ry + scale(26) };
                RECT devR{ favR.right + scale(6), ry + scale(1), leftR - cardPad, ry + scale(27) };

                const int favId = kCtrlFavBase + static_cast<int>(i);
                const int devId = kCtrlDeviceBase + static_cast<int>(i);

                if (isDef) {
                    fillRoundRect(hdc, devR, scale(7), kColRowActive, kColEmerald);
                } else if (hoverButtonId_ == devId) {
                    fillRoundRect(hdc, devR, scale(7), kColRowHover, kColCardBorder);
                } else {
                    fillRoundRect(hdc, devR, scale(7), kColCardInner, kColCardBorder);
                }

                drawText(isFav ? L"★" : L"☆", favR, fontBody_, isFav ? kColAmber : kColMuted, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                RECT txtR{ devR.left + scale(8), devR.top, devR.right - scale(8), devR.bottom };
                const std::wstring prefix = isDef ? L"● " : L"";
                drawText(prefix + dev.name, txtR, fontBody_, kColText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                buttons_.push_back(ButtonHit{ favId, favR, dev.id, L"" });
                buttons_.push_back(ButtonHit{ devId, devR, dev.id, L"" });
                ry += scale(31);
            }
        }

        // Master Volume Slider
        wchar_t volBuf[32]{};
        std::swprintf(volBuf, 32, L"%d%%", static_cast<int>(std::lround(state_.masterVolumeScalar * 100.0f)));
        drawSlider(
            kCtrlMasterVol,
            L"Volume do Dispositivo",
            volBuf,
            leftX + cardPad, leftR - cardPad, ly + scale(164),
            0.0f, 1.0f, state_.masterVolumeScalar, 0.01f, kColEmerald, false, true);

        // 1-Click APO Install / Update / Restore Buttons
        const bool isInstalled = (state_.apoStatus != ApoUiStatus::NotInstalled);
        if (!isInstalled) {
            RECT apoBtnR{ leftX + cardPad, ly + scale(210), leftR - cardPad, ly + scale(240) };
            const COLORREF btnBg = (hoverButtonId_ == kCtrlApoAction) ? kColEmerald : kColRowActive;
            fillRoundRect(hdc, apoBtnR, scale(8), btnBg, kColEmerald);
            drawText(
                L"Ativar Motor APO neste Dispositivo (Admin)",
                apoBtnR, fontBadge_, kColText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            buttons_.push_back(ButtonHit{ kCtrlApoAction, apoBtnR, state_.activeDeviceId, L"" });
        } else {
            const int availBtnW = (leftR - cardPad) - (leftX + cardPad);
            const int btnGap = scale(8);
            const int halfW = (availBtnW - btnGap) / 2;
            RECT updR{ leftX + cardPad, ly + scale(210), leftX + cardPad + halfW, ly + scale(240) };
            RECT rstR{ updR.right + btnGap, ly + scale(210), leftR - cardPad, ly + scale(240) };

            const COLORREF updBg = (hoverButtonId_ == kCtrlApoUpdate) ? kColRowTarget : kColCardInner;
            const COLORREF updBdr = (state_.apoStatus == ApoUiStatus::RegisteredNotLoaded) ? kColAmber : kColCyan;
            fillRoundRect(hdc, updR, scale(8), updBg, updBdr);
            drawText(L"Atualizar APO (Admin)", updR, fontBadge_, kColText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            buttons_.push_back(ButtonHit{ kCtrlApoUpdate, updR, state_.activeDeviceId, L"" });

            const COLORREF rstBg = (hoverButtonId_ == kCtrlApoAction) ? kColRowHover : kColCardInner;
            fillRoundRect(hdc, rstR, scale(8), rstBg, kColCardBorder);
            drawText(L"Restaurar Original", rstR, fontBadge_, kColMuted, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            buttons_.push_back(ButtonHit{ kCtrlApoAction, rstR, state_.activeDeviceId, L"" });
        }

        ly += cardH + scale(12);
    }

    // Card 2: Target Window / Application Picker
    {
        const int cardH = scale(246);
        RECT card{ leftX, ly, leftR, ly + cardH };
        fillRoundRect(hdc, card, scale(12), kColCard, kColCardBorder);

        RECT hdr{ leftX + cardPad, ly + scale(10), leftR - cardPad - scale(140), ly + scale(26) };
        drawText(L"JANELA / APLICATIVO ALVO", hdr, fontSection_, kColMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT refBtn{ leftR - cardPad - scale(134), ly + scale(7), leftR - cardPad - scale(60), ly + scale(27) };
        fillRoundRect(hdc, refBtn, scale(6), hoverButtonId_ == kCtrlRefreshWindows ? kColRowHover : kColCardInner, kColCardBorder);
        drawText(L"↻ Atualizar", refBtn, fontSmall_, kColText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        buttons_.push_back(ButtonHit{ kCtrlRefreshWindows, refBtn, L"", L"" });

        RECT clrBtn{ leftR - cardPad - scale(54), ly + scale(7), leftR - cardPad, ly + scale(27) };
        fillRoundRect(hdc, clrBtn, scale(6), hoverButtonId_ == kCtrlClearTarget ? kColRowHover : kColCardInner, kColCardBorder);
        drawText(L"Limpar", clrBtn, fontSmall_, kColMuted, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        buttons_.push_back(ButtonHit{ kCtrlClearTarget, clrBtn, L"", L"" });

        // Mode Pills: [ Todos ] [ Ao Focar ] [ Aberto ]
        const int pillY = ly + scale(34);
        const int pillH = scale(24);
        const int availW = (leftR - cardPad) - (leftX + cardPad);
        const int gapP = scale(6);
        const int pillW = (availW - gapP * 2) / 3;

        auto drawModePill = [&](int id, const wchar_t* text, int idx, bool selected) {
            const int px = leftX + cardPad + idx * (pillW + gapP);
            RECT pr{ px, pillY, px + pillW, pillY + pillH };
            const COLORREF bg = selected ? kColRowTarget : (hoverButtonId_ == id ? kColRowHover : kColCardInner);
            const COLORREF bdr = selected ? kColCyan : kColCardBorder;
            fillRoundRect(hdc, pr, scale(7), bg, bdr);
            drawText(text, pr, fontBadge_, selected ? kColCyan : kColMuted, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            buttons_.push_back(ButtonHit{ id, pr, L"", L"" });
        };

        drawModePill(kCtrlModeAlways, L"Todos os Apps", 0, state_.targetConfig.mode == TargetWindowMode::Always);
        drawModePill(kCtrlModeFocused, L"Só ao Focar", 1, state_.targetConfig.mode == TargetWindowMode::WhileFocused);
        drawModePill(kCtrlModeRunning, L"Enquanto Aberto", 2, state_.targetConfig.mode == TargetWindowMode::WhileRunning);

        // Selected Target Status Strip
        RECT statR{ leftX + cardPad, ly + scale(64), leftR - cardPad, ly + scale(84) };
        fillRoundRect(hdc, statR, scale(6), kColCardInner, kColCardBorder);
        std::wstring targetLabel = state_.targetConfig.processName.empty()
            ? L"Alvo: Todos (sem restrição de janela)"
            : (state_.targetConfig.processName + L"  •  " + state_.targetStatusText);
        RECT statTxt{ statR.left + scale(8), statR.top, statR.right - scale(8), statR.bottom };
        const COLORREF statCol = state_.targetConfig.processName.empty()
            ? kColMuted
            : (state_.targetFilterActive ? kColEmeraldHi : kColAmber);
        drawText(targetLabel, statTxt, fontSmall_, statCol, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        // Scrollable Open Windows List (4 rows)
        const int listTop = ly + scale(90);
        const int rowH = scale(26);
        const int listBot = listTop + kVisibleWindowRows * rowH;
        windowListRect_ = RECT{ leftX + cardPad, listTop, leftR - cardPad, listBot };

        if (state_.openWindows.empty()) {
            fillRoundRect(hdc, windowListRect_, scale(7), kColCardInner, kColCardBorder);
            drawText(L"Nenhuma janela detectada — clique em Atualizar", windowListRect_, fontSmall_, kColMuted, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else {
            const int total = static_cast<int>(state_.openWindows.size());
            const int startIdx = std::clamp(windowScrollOffset_, 0, maxWindowScrollOffset());
            for (int r = 0; r < kVisibleWindowRows && (startIdx + r) < total; ++r) {
                const auto& win = state_.openWindows[static_cast<size_t>(startIdx + r)];
                const int ry = listTop + r * rowH;
                RECT rr{ leftX + cardPad, ry + scale(1), leftR - cardPad, ry + rowH - scale(1) };

                const bool isTarget = equalsInsensitive(win.processName, state_.targetConfig.processName);
                const int btnId = kCtrlWindowBase + startIdx + r;

                if (isTarget) {
                    fillRoundRect(hdc, rr, scale(6), kColRowTarget, kColCyan);
                } else if (hoverButtonId_ == btnId) {
                    fillRoundRect(hdc, rr, scale(6), kColRowHover, kColCardBorder);
                } else {
                    fillRoundRect(hdc, rr, scale(6), kColCardInner, kColCardBorder);
                }

                const std::wstring audioTag = win.hasAudioSession ? L"♪ " : L"  ";
                RECT tagR{ rr.left + scale(6), rr.top, rr.left + scale(22), rr.bottom };
                drawText(audioTag, tagR, fontBody_, win.hasAudioSession ? kColCyan : kColDim, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

                RECT titleR{ rr.left + scale(22), rr.top, rr.right - scale(104), rr.bottom };
                drawText(win.title, titleR, fontSmall_, kColText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                RECT exeR{ rr.right - scale(102), rr.top, rr.right - scale(6), rr.bottom };
                drawText(win.processName, exeR, fontSmall_, isTarget ? kColCyan : kColDim, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                buttons_.push_back(ButtonHit{ btnId, rr, win.processName, win.title });
            }
        }

        // Per-App Target Session Volume Slider
        wchar_t appVolBuf[32]{};
        if (state_.targetHasSessionVolume) {
            std::swprintf(appVolBuf, 32, L"%d%%", static_cast<int>(std::lround(state_.targetSessionVolume * 100.0f)));
        } else {
            std::swprintf(appVolBuf, 32, L"—");
        }
        drawSlider(
            kCtrlTargetVol,
            state_.targetHasSessionVolume ? L"Volume do App Alvo" : L"Volume do App Alvo (sem áudio ativo)",
            appVolBuf,
            leftX + cardPad, leftR - cardPad, ly + scale(202),
            0.0f, 1.0f, state_.targetSessionVolume, 0.01f, kColCyan, false, state_.targetHasSessionVolume);
    }

    // =========================================================================
    // 3. RIGHT COLUMN
    // =========================================================================
    int rgy = curY;

    // Card 3: Abafador de Tiros + Dual Live Meter
    {
        const int cardH = scale(296);
        RECT card{ rightX, rgy, rightR, rgy + cardH };
        fillRoundRect(hdc, card, scale(12), kColCard, kColCardBorder);

        const bool protOn = !state_.dspConfig.bypassAll && state_.dspConfig.limiterEnabled;
        RECT hdr{ rightX + cardPad, rgy + scale(10), rightR - cardPad - scale(82), rgy + scale(28) };
        drawText(L"ABAFADOR DE TIROS (POR ALTURA)", hdr, fontSection_, kColMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT togR{ rightR - cardPad - scale(72), rgy + scale(7), rightR - cardPad, rgy + scale(29) };
        fillRoundRect(hdc, togR, scale(11), protOn ? kColEmerald : kColTrack, protOn ? kColEmeraldHi : kColCardBorder);
        drawText(protOn ? L"ATIVO" : L"OFF", togR, fontBadge_, protOn ? RGB(10, 12, 16) : kColText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        buttons_.push_back(ButtonHit{ kCtrlToggleLimiter, togR, L"", L"" });

        // Live Dual Meter Bar (-48 to 0 dBFS) + dB ruler + Corte badge
        const int meterBarW = (rightR - cardPad) - (rightX + cardPad) - scale(96);
        RECT meterR{ rightX + cardPad, rgy + scale(42), rightX + cardPad + meterBarW, rgy + scale(58) };
        RECT grBadge{ meterR.right + scale(8), rgy + scale(39), rightR - cardPad, rgy + scale(61) };
        RECT rulerR{ meterR.left, rgy + scale(62), meterR.right, rgy + scale(76) };
        meterAreaRect_ = RECT{ rightX + cardPad, rgy + scale(36), rightR - cardPad, rgy + scale(78) };

        fillRoundRect(hdc, meterR, scale(5), kColCardInner, kColCardBorder);

        const int mw = meterR.right - meterR.left;
        if (liveHasApoTelemetry_) {
            const float inDb = dsp::linearToDb(livePeakInSmooth_);
            const float inNorm = std::clamp((inDb + 48.0f) / 48.0f, 0.0f, 1.0f);
            const int inPx = static_cast<int>(inNorm * static_cast<float>(mw));
            if (inPx > 2) {
                RECT inR{ meterR.left + 1, meterR.top + 1, std::min(meterR.right - 1, meterR.left + inPx), meterR.bottom - 1 };
                fillSolid(hdc, inR, kColGhostIn);
            }
        }

        const float outDb = dsp::linearToDb(livePeakOutSmooth_);
        const float outNorm = std::clamp((outDb + 48.0f) / 48.0f, 0.0f, 1.0f);
        const int outPx = static_cast<int>(outNorm * static_cast<float>(mw));
        if (outPx > 2) {
            RECT outR{ meterR.left + 1, meterR.top + 1, std::min(meterR.right - 1, meterR.left + outPx), meterR.bottom - 1 };
            const bool overCeiling = (outDb > state_.dspConfig.ceilingDb) && protOn;
            fillSolid(hdc, outR, overCeiling ? kColAmber : kColEmerald);
        }

        // Red ceiling marker line
        const float ceilNorm = std::clamp((state_.dspConfig.ceilingDb + 48.0f) / 48.0f, 0.0f, 1.0f);
        const int ceilX = meterR.left + static_cast<int>(ceilNorm * static_cast<float>(mw));
        RECT ceilMarker{ ceilX - scale(1), meterR.top - scale(3), ceilX + scale(2), meterR.bottom + scale(3) };
        fillSolid(hdc, ceilMarker, kColRed);

        const bool cutting = liveHasApoTelemetry_ && (liveGrDb_ < -0.1f);
        fillRoundRect(hdc, grBadge, scale(6), kColCardInner, cutting ? kColAmber : kColCardBorder);
        wchar_t grBuf[32]{};
        std::swprintf(grBuf, 32, L"Corte: %.1f dB", cutting ? liveGrDb_ : 0.0f);
        drawText(grBuf, grBadge, fontSmall_, cutting ? kColAmber : kColMuted, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        // dB Ruler labels
        const wchar_t* ticks[5] = { L"-48", L"-36", L"-24", L"-12", L"0 dB" };
        for (int i = 0; i < 5; ++i) {
            const int tx = rulerR.left + (mw * i) / 4;
            RECT tr{ tx - scale(18), rulerR.top, tx + scale(18), rulerR.bottom };
            UINT align = DT_CENTER;
            if (i == 0) { tr = RECT{ rulerR.left, rulerR.top, rulerR.left + scale(30), rulerR.bottom }; align = DT_LEFT; }
            if (i == 4) { tr = RECT{ rulerR.right - scale(34), rulerR.top, rulerR.right, rulerR.bottom }; align = DT_RIGHT; }
            drawText(ticks[i], tr, fontSmall_, kColDim, align | DT_VCENTER | DT_SINGLELINE);
        }

        wchar_t ceilBuf[32]{};
        std::swprintf(ceilBuf, 32, L"%.0f dB", state_.dspConfig.ceilingDb);
        drawSlider(
            kCtrlCeiling,
            L"Teto Máximo (Corta tiros acima)",
            ceilBuf,
            rightX + cardPad, rightR - cardPad, rgy + scale(92),
            kCeilingMinDb, kCeilingMaxDb, state_.dspConfig.ceilingDb, 1.0f, kColRed, false, true);

        wchar_t boostBuf[32]{};
        std::swprintf(boostBuf, 32, L"+%.1f dB", state_.dspConfig.preGainDb);
        drawSlider(
            kCtrlPreGain,
            L"Boost de Passos (Pré-Ganho)",
            boostBuf,
            rightX + cardPad, rightR - cardPad, rgy + scale(152),
            kPreGainMinDb, kPreGainMaxDb, state_.dspConfig.preGainDb, 0.5f, kColEmerald, false, true);

        wchar_t relBuf[32]{};
        std::swprintf(relBuf, 32, L"%.0f ms", state_.dspConfig.releaseMs);
        drawSlider(
            kCtrlRelease,
            L"Retorno após Tiro (Release)",
            relBuf,
            rightX + cardPad, rightR - cardPad, rgy + scale(212),
            kReleaseMinMs, kReleaseMaxMs, state_.dspConfig.releaseMs, 5.0f, kColCyan, false, true);

        RECT tipR{ rightX + cardPad, rgy + scale(262), rightR - cardPad, rgy + scale(284) };
        drawText(L"Dica: ajuste o Teto em -14 a -18 dB e suba o Boost para ouvir passos.", tipR, fontSmall_, kColDim, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        rgy += cardH + scale(12);
    }

    // Card 4: 3-Band Equalizer
    {
        const int cardH = scale(204);
        RECT card{ rightX, rgy, rightR, rgy + cardH };
        fillRoundRect(hdc, card, scale(12), kColCard, kColCardBorder);

        RECT hdr{ rightX + cardPad, rgy + scale(10), rightR - cardPad - scale(88), rgy + scale(26) };
        drawText(L"EQUALIZADOR DE 3 BANDAS (TONALIDADE)", hdr, fontSection_, kColMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT rstR{ rightR - cardPad - scale(80), rgy + scale(7), rightR - cardPad, rgy + scale(27) };
        fillRoundRect(hdc, rstR, scale(6), hoverButtonId_ == kCtrlResetEq ? kColRowHover : kColCardInner, kColCardBorder);
        drawText(L"Resetar EQ", rstR, fontSmall_, kColText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        buttons_.push_back(ButtonHit{ kCtrlResetEq, rstR, L"", L"" });

        auto fmtDb = [](wchar_t* buf, size_t n, float v) {
            std::swprintf(buf, n, (v >= 0.05f) ? L"+%.1f dB" : L"%.1f dB", v);
        };
        wchar_t bBuf[32]{}, mBuf[32]{}, tBuf[32]{};
        fmtDb(bBuf, 32, state_.dspConfig.eqBassDb);
        fmtDb(mBuf, 32, state_.dspConfig.eqMidDb);
        fmtDb(tBuf, 32, state_.dspConfig.eqTrebleDb);

        drawSlider(kCtrlBass, L"Graves (120 Hz)", bBuf, rightX + cardPad, rightR - cardPad, rgy + scale(42), kEqMinDb, kEqMaxDb, state_.dspConfig.eqBassDb, 0.5f, kColEmerald, true, true);
        drawSlider(kCtrlMid, L"Médios (1 kHz)", mBuf, rightX + cardPad, rightR - cardPad, rgy + scale(96), kEqMinDb, kEqMaxDb, state_.dspConfig.eqMidDb, 0.5f, kColCyan, true, true);
        drawSlider(kCtrlTreble, L"Agudos (6 kHz)", tBuf, rightX + cardPad, rightR - cardPad, rgy + scale(150), kEqMinDb, kEqMaxDb, state_.dspConfig.eqTrebleDb, 0.5f, kColEmerald, true, true);
    }

    // =========================================================================
    // 4. BOTTOM STATUS BAR
    // =========================================================================
    {
        const int footY = h - scale(34);
        RECT leftFoot{ margin, footY, w - margin - scale(310), h - scale(8) };
        drawText(L"Atalhos: Ctrl+Alt+S (Trocar saída)  •  Ctrl+Alt+L (Abafador)", leftFoot, fontSmall_, kColDim, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT rightFoot{ w - margin - scale(306), footY, w - margin - scale(140), h - scale(8) };
        drawText(L"Perfis salvos por dispositivo", rightFoot, fontSmall_, kColDim, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

        RECT hideBtn{ w - margin - scale(130), footY + scale(1), w - margin, h - scale(10) };
        fillRoundRect(hdc, hideBtn, scale(7), hoverButtonId_ == kCtrlHideToTray ? kColRowHover : kColCard, kColCardBorder);
        drawText(L"Ocultar p/ Bandeja", hideBtn, fontSmall_, kColText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        buttons_.push_back(ButtonHit{ kCtrlHideToTray, hideBtn, L"", L"" });
    }
}

void SettingsWindow::applySliderAtX(const SliderHit& s, int x) {
    if (!s.enabled) {
        return;
    }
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
        case kCtrlRelease: state_.dspConfig.releaseMs = val; break;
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
        } else if (b.id == kCtrlClearTarget) {
            state_.targetConfig.mode = TargetWindowMode::Always;
            state_.targetConfig.processName.clear();
            state_.targetConfig.windowTitle.clear();
            if (callbacks_.onTargetConfigChanged) {
                callbacks_.onTargetConfigChanged(state_.targetConfig);
            }
        } else if (b.id == kCtrlModeAlways) {
            state_.targetConfig.mode = TargetWindowMode::Always;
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
        } else if (b.id == kCtrlHideToTray) {
            hide();
        } else if (b.id >= kCtrlFavBase && b.id < kCtrlFavBase + 64) {
            if (callbacks_.onToggleFavorite) {
                callbacks_.onToggleFavorite(b.payloadStr);
            }
        } else if (b.id >= kCtrlDeviceBase && b.id < kCtrlFavBase) {
            if (callbacks_.onSelectDevice) {
                callbacks_.onSelectDevice(b.payloadStr);
            }
        } else if (b.id >= kCtrlWindowBase) {
            state_.targetConfig.processName = b.payloadStr;
            state_.targetConfig.windowTitle = b.payloadAux;
            if (state_.targetConfig.mode == TargetWindowMode::Always) {
                state_.targetConfig.mode = TargetWindowMode::WhileFocused;
            }
            if (callbacks_.onTargetConfigChanged) {
                callbacks_.onTargetConfigChanged(state_.targetConfig);
            }
        }
        return;
    }
}

void SettingsWindow::handleMouseMove(int x, int y) {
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

void SettingsWindow::handleMouseUp() {
    if (activeDragSliderId_ != kCtrlNone) {
        activeDragSliderId_ = kCtrlNone;
        if (GetCapture() == hwnd_) {
            ReleaseCapture();
        }
    }
}

void SettingsWindow::handleMouseWheel(short delta, int clientX, int clientY) {
    POINT pt{ clientX, clientY };
    if (!PtInRect(&windowListRect_, pt)) {
        return;
    }
    const int step = (delta > 0) ? -1 : 1;
    const int next = std::clamp(windowScrollOffset_ + step, 0, maxWindowScrollOffset());
    if (next != windowScrollOffset_) {
        windowScrollOffset_ = next;
        InvalidateRect(hwnd_, &windowListRect_, FALSE);
    }
}

} // namespace peakswap::tray
