#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "TrayApp.h"
#include "TrayIconRenderer.h"
#include "resource.h"

#include <algorithm>
#include <cwchar>
#include <filesystem>

namespace peakswap::tray {

namespace {

constexpr const wchar_t* kTrayHostClassName = L"PeakSwapTrayHostWnd";
constexpr UINT kTrayIconId = 1;
constexpr UINT kMsgTrayCallback = WM_APP + 1;
constexpr UINT_PTR kTimerIpcPollId = 2;
constexpr UINT kTimerIpcPollMs = 1000;

constexpr int kHotkeyCycleDevice = 1;
constexpr int kHotkeyToggleProtection = 2;

enum MenuCommandId {
    kCmdOpenSettings = 1001,
    kCmdToggleLimiter = 1002,
    kCmdToggleApoInstall = 1003,
    kCmdToggleSwitchComms = 1004,
    kCmdToggleAutostart = 1005,
    kCmdExit = 1006,
    kCmdUpdateApo = 1007,
    kCmdSelectDeviceBase = 2000
};

std::wstring getCurrentExePath() {
    std::wstring buf(MAX_PATH, L'\0');
    DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    while (len == buf.size()) {
        buf.resize(buf.size() * 2);
        len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    }
    buf.resize(len);
    return buf;
}

} // namespace

TrayApp::TrayApp() = default;

TrayApp::~TrayApp() {
    shutdown();
}

bool TrayApp::initialize(HINSTANCE hInstance) {
    hInstance_ = hInstance;
    config_.load();

    taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &TrayApp::wndProc;
    wc.hInstance = hInstance_;
    wc.hIcon = LoadIconW(hInstance_, MAKEINTRESOURCEW(IDI_PEAKSWAP_ICON));
    wc.hIconSm = wc.hIcon;
    wc.lpszClassName = kTrayHostClassName;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        0,
        kTrayHostClassName,
        L"PeakSwapTrayHost",
        0,
        0, 0, 0, 0,
        HWND_MESSAGE,
        nullptr,
        hInstance_,
        this);

    if (!hwnd_) {
        return false;
    }

    if (!deviceMgr_.initialize(hwnd_)) {
        return false;
    }

    SettingsWindow::Callbacks cb{};
    cb.onSelectDevice = [this](const std::wstring& devId) { onSelectDevice(devId); };
    cb.onToggleFavorite = [this](const std::wstring& devId) { onToggleFavorite(devId); };
    cb.onMasterVolumeChanged = [this](float scalar) {
        deviceMgr_.setMasterVolume(scalar);
    };
    cb.onDspConfigChanged = [this](const DspConfig& cfg) {
        const std::wstring defId = deviceMgr_.getDefaultDeviceId();
        config_.setDeviceConfig(defId, cfg);
        config_.save();
        evaluateAndPushEffectiveConfig();
        updateTrayVisuals();
        syncSettingsState();
    };
    cb.onToggleApoInstall = [this](bool install) {
        onToggleApoInstall(install);
    };
    cb.onTargetConfigChanged = [this](const TargetWindowConfig& nextTarget) {
        onTargetConfigChanged(nextTarget);
    };
    cb.onRefreshOpenWindows = [this]() {
        refreshOpenWindowsList();
        evaluateAndPushEffectiveConfig();
        syncSettingsState();
    };
    cb.onTargetVolumeChanged = [this](float scalar) {
        const auto& tw = config_.targetWindow();
        if (!tw.processName.empty() && tw.mode != TargetWindowMode::Always) {
            deviceMgr_.setProcessNameSessionVolume(tw.processName, matchedTargetPid_, scalar);
        }
    };
    cb.onQueryLiveTelemetry = [this]() -> LiveMeterTelemetry {
        LiveMeterTelemetry out{};
        DspTelemetry apoTel{};
        uint64_t hb = 0;
        if (ipcClient_.isConnected() && ipcClient_.readTelemetry(apoTel, hb)) {
            if (hb != lastObservedHeartbeat_) {
                lastObservedHeartbeat_ = hb;
                lastHeartbeatChangeTick_ = GetTickCount64();
            }
            const bool recentAudio = (lastHeartbeatChangeTick_ != 0) && ((GetTickCount64() - lastHeartbeatChangeTick_) < 2000);
            if (recentAudio) {
                out.peakInLinear = apoTel.peakInLinear;
                out.peakOutLinear = apoTel.peakOutLinear;
                out.gainReductionDb = apoTel.gainReductionDb;
                out.hasApoTelemetry = true;
                return out;
            }
        }
        const float sysPeak = deviceMgr_.getLivePeakLinear();
        out.peakInLinear = sysPeak;
        out.peakOutLinear = sysPeak;
        out.gainReductionDb = 0.0f;
        out.hasApoTelemetry = false;
        return out;
    };

    if (!settingsWnd_.create(hInstance_, std::move(cb))) {
        return false;
    }

    fgWatcher_.start(hwnd_);
    RegisterHotKey(hwnd_, kHotkeyCycleDevice, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'S');
    RegisterHotKey(hwnd_, kHotkeyToggleProtection, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'L');
    SetTimer(hwnd_, kTimerIpcPollId, kTimerIpcPollMs, nullptr);

    addTrayIcon();
    refreshOpenWindowsList();
    reconnectIpcAndPush();
    updateTrayVisuals();
    syncSettingsState();
    return true;
}

void TrayApp::shutdown() {
    fgWatcher_.stop();

    if (ipcClient_.isConnected()) {
        DspConfig safeBypass{};
        safeBypass.bypassAll = true;
        ipcClient_.pushConfig(safeBypass);
        ipcClient_.disconnect();
    }

    if (hwnd_) {
        KillTimer(hwnd_, kTimerIpcPollId);
        UnregisterHotKey(hwnd_, kHotkeyCycleDevice);
        UnregisterHotKey(hwnd_, kHotkeyToggleProtection);
    }
    removeTrayIcon();
    settingsWnd_.destroy();
    deviceMgr_.shutdown();

    if (currentIcon_) {
        DestroyIcon(currentIcon_);
        currentIcon_ = nullptr;
    }
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

int TrayApp::runMessageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

void TrayApp::addTrayIcon() {
    if (!hwnd_) {
        return;
    }

    if (!currentIcon_) {
        const int iconPx = GetSystemMetrics(SM_CXSMICON);
        currentIcon_ = createSwapTrayIcon(iconPx > 0 ? iconPx : 16, true);
    }

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = kMsgTrayCallback;
    nid.hIcon = currentIcon_;
    wcsncpy_s(nid.szTip, L"PeakSwap", _TRUNCATE);

    if (Shell_NotifyIconW(NIM_ADD, &nid)) {
        nid.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &nid);
        trayAdded_ = true;
    }
}

void TrayApp::removeTrayIcon() {
    if (!trayAdded_ || !hwnd_) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    trayAdded_ = false;
}

void TrayApp::evaluateAndPushEffectiveConfig() {
    targetFilterActive_ = evaluateTargetActive(config_.targetWindow(), matchedTargetPid_, targetStatusText_);
    DspConfig effective = config_.getDeviceConfig(deviceMgr_.getDefaultDeviceId());
    if (!targetFilterActive_) {
        effective.bypassAll = true;
    }
    ipcClient_.pushConfig(effective);
}

void TrayApp::refreshOpenWindowsList() {
    const auto audioPids = deviceMgr_.getActiveAudioSessionPids();
    openWindows_ = enumerateOpenWindows(audioPids);
}

void TrayApp::reconnectIpcAndPush() {
    const std::wstring defId = deviceMgr_.getDefaultDeviceId();
    currentDeviceApoInstalled_ = SharedMemoryClient::isApoInstalledForDevice(defId);
    lastObservedHeartbeat_ = 0;
    lastHeartbeatChangeTick_ = 0;

    if (ipcClient_.connectForDevice(defId)) {
        DspTelemetry t{};
        uint64_t hb = 0;
        if (ipcClient_.readTelemetry(t, hb)) {
            lastObservedHeartbeat_ = hb;
        }
    }
    evaluateAndPushEffectiveConfig();
}

ApoUiStatus TrayApp::computeApoStatus() const {
    if (ipcClient_.isConnected()) {
        const bool activeRecently = (lastHeartbeatChangeTick_ != 0) && ((GetTickCount64() - lastHeartbeatChangeTick_) < 2500);
        return activeRecently ? ApoUiStatus::ActiveProcessing : ApoUiStatus::ConnectedStandby;
    }
    return currentDeviceApoInstalled_ ? ApoUiStatus::RegisteredNotLoaded : ApoUiStatus::NotInstalled;
}

void TrayApp::updateTrayVisuals() {
    if (!trayAdded_ || !hwnd_) {
        return;
    }

    const std::wstring defId = deviceMgr_.getDefaultDeviceId();
    const std::wstring defName = deviceMgr_.getDefaultDeviceName();
    const DspConfig cfg = config_.getDeviceConfig(defId);
    const bool userProt = !cfg.bypassAll && cfg.limiterEnabled;
    const bool effProtActive = userProt && targetFilterActive_;

    const int iconPx = GetSystemMetrics(SM_CXSMICON);
    HICON nextIcon = createSwapTrayIcon(iconPx > 0 ? iconPx : 16, effProtActive);

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.hIcon = nextIcon ? nextIcon : currentIcon_;

    std::wstring stateText = L"Abafador OFF";
    if (userProt) {
        stateText = targetFilterActive_ ? L"Abafador ON" : L"Abafador Pausado (Alvo)";
    }
    const std::wstring tip = L"PeakSwap — " + defName + L" (" + stateText + L")";
    wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);

    Shell_NotifyIconW(NIM_MODIFY, &nid);

    if (nextIcon) {
        if (currentIcon_) {
            DestroyIcon(currentIcon_);
        }
        currentIcon_ = nextIcon;
    }
}

void TrayApp::syncSettingsState() {
    const std::wstring defId = deviceMgr_.getDefaultDeviceId();

    SettingsWindowState st{};
    st.devices = deviceMgr_.getDevices();
    st.favoriteIds = config_.favoriteDeviceIds();
    st.activeDeviceId = defId;
    st.masterVolumeScalar = deviceMgr_.getMasterVolume();
    st.dspConfig = config_.getDeviceConfig(defId);
    st.apoStatus = computeApoStatus();

    st.targetConfig = config_.targetWindow();
    st.openWindows = openWindows_;
    st.targetFilterActive = targetFilterActive_;
    st.targetStatusText = targetStatusText_;
    st.targetHasSessionVolume = false;
    st.targetSessionVolume = 1.0f;

    if (!st.targetConfig.processName.empty() && st.targetConfig.mode != TargetWindowMode::Always) {
        float sessVol = 1.0f;
        if (deviceMgr_.getProcessNameSessionVolume(st.targetConfig.processName, matchedTargetPid_, sessVol)) {
            st.targetHasSessionVolume = true;
            st.targetSessionVolume = sessVol;
        }
    }

    settingsWnd_.setState(std::move(st));
}

void TrayApp::onLeftClickCycleDevice() {
    std::wstring nextId;
    if (deviceMgr_.cycleNextDevice(config_.favoriteDeviceIds(), config_.switchCommunications(), &nextId)) {
        reconnectIpcAndPush();
        updateTrayVisuals();
        syncSettingsState();
    }
}

void TrayApp::onMiddleClickToggleProtection() {
    const std::wstring defId = deviceMgr_.getDefaultDeviceId();
    DspConfig cfg = config_.getDeviceConfig(defId);
    if (cfg.bypassAll) {
        cfg.bypassAll = false;
        cfg.limiterEnabled = true;
    } else {
        cfg.limiterEnabled = !cfg.limiterEnabled;
    }
    config_.setDeviceConfig(defId, cfg);
    config_.save();
    evaluateAndPushEffectiveConfig();
    updateTrayVisuals();
    syncSettingsState();
}

void TrayApp::onSelectDevice(const std::wstring& deviceId) {
    if (deviceMgr_.setDefaultDevice(deviceId, config_.switchCommunications())) {
        reconnectIpcAndPush();
        updateTrayVisuals();
        syncSettingsState();
    }
}

void TrayApp::onToggleFavorite(const std::wstring& deviceId) {
    config_.setFavorite(deviceId, !config_.isFavorite(deviceId));
    config_.save();
    syncSettingsState();
}

void TrayApp::onTargetConfigChanged(const TargetWindowConfig& nextTarget) {
    config_.setTargetWindow(nextTarget);
    config_.save();
    evaluateAndPushEffectiveConfig();
    updateTrayVisuals();
    syncSettingsState();
}

void TrayApp::onToggleApoInstall(bool install) {
    const std::wstring defId = deviceMgr_.getDefaultDeviceId();
    if (defId.empty()) {
        return;
    }

    const std::filesystem::path exeDir = std::filesystem::path(getCurrentExePath()).parent_path();
    const std::filesystem::path installerExe = exeDir / L"PeakSwap.Installer.exe";
    if (!std::filesystem::exists(installerExe)) {
        MessageBoxW(
            settingsWnd_.isVisible() ? settingsWnd_.hwnd() : hwnd_,
            L"PeakSwap.Installer.exe não foi encontrado ao lado de PeakSwap.exe.",
            L"PeakSwap",
            MB_OK | MB_ICONERROR);
        return;
    }

    const std::wstring args = (install ? L"--install \"" : L"--uninstall \"") + defId + L"\"";
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = settingsWnd_.isVisible() ? settingsWnd_.hwnd() : hwnd_;
    sei.lpVerb = L"runas";
    sei.lpFile = installerExe.c_str();
    sei.lpParameters = args.c_str();
    sei.nShow = SW_HIDE;

    if (!ShellExecuteExW(&sei)) {
        return;
    }

    DWORD exitCode = 1;
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 30000);
        GetExitCodeProcess(sei.hProcess, &exitCode);
        CloseHandle(sei.hProcess);
    }

    deviceMgr_.refreshDevices();
    reconnectIpcAndPush();
    updateTrayVisuals();
    syncSettingsState();

    if (exitCode != 0) {
        MessageBoxW(
            settingsWnd_.isVisible() ? settingsWnd_.hwnd() : hwnd_,
            install
                ? L"Não foi possível ativar o motor de áudio neste dispositivo. Verifique se o PeakSwap.APO.dll está na mesma pasta."
                : L"Não foi possível restaurar as configurações originais de áudio.",
            L"PeakSwap",
            MB_OK | MB_ICONWARNING);
    }
}

void TrayApp::showContextMenu(POINT anchorPt) {
    if (anchorPt.x == 0 && anchorPt.y == 0) {
        GetCursorPos(&anchorPt);
    }

    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }

    const auto& devices = deviceMgr_.getDevices();
    for (size_t i = 0; i < devices.size() && i < 16; ++i) {
        const auto& dev = devices[i];
        const bool isFav = config_.isFavorite(dev.id);
        std::wstring label = isFav ? (L"★ " + dev.name) : dev.name;
        UINT flags = MF_STRING | (dev.isDefault ? MF_CHECKED : MF_UNCHECKED);
        AppendMenuW(menu, flags, kCmdSelectDeviceBase + static_cast<UINT>(i), label.c_str());
    }

    if (!devices.empty()) {
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }

    AppendMenuW(menu, MF_STRING, kCmdOpenSettings, L"Configurações Avançadas...");
    SetMenuDefaultItem(menu, kCmdOpenSettings, FALSE);

    const DspConfig cfg = config_.getDeviceConfig(deviceMgr_.getDefaultDeviceId());
    const bool protOn = !cfg.bypassAll && cfg.limiterEnabled;
    AppendMenuW(menu, MF_STRING | (protOn ? MF_CHECKED : MF_UNCHECKED), kCmdToggleLimiter, L"Abafador de Tiros (Ctrl+Alt+L)");

    const bool apoInstalled = (computeApoStatus() != ApoUiStatus::NotInstalled);
    if (apoInstalled) {
        AppendMenuW(menu, MF_STRING, kCmdUpdateApo, L"Atualizar Motor de Áudio (Admin)...");
    }
    AppendMenuW(
        menu,
        MF_STRING,
        kCmdToggleApoInstall,
        apoInstalled ? L"Remover Motor de Áudio (Admin)..." : L"Ativar Motor de Áudio (Admin)...");

    AppendMenuW(menu, MF_STRING | (config_.switchCommunications() ? MF_CHECKED : MF_UNCHECKED), kCmdToggleSwitchComms, L"Trocar Comunicação (Discord) Junto");
    AppendMenuW(menu, MF_STRING | (config_.startWithWindows() ? MF_CHECKED : MF_UNCHECKED), kCmdToggleAutostart, L"Iniciar com o Windows");

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Sair do PeakSwap");

    SetForegroundWindow(hwnd_);
    const UINT cmd = static_cast<UINT>(TrackPopupMenuEx(
        menu,
        TPM_RIGHTALIGN | TPM_BOTTOMALIGN | TPM_RETURNCMD | TPM_NONOTIFY,
        anchorPt.x,
        anchorPt.y,
        hwnd_,
        nullptr));
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);

    if (cmd == kCmdOpenSettings) {
        refreshOpenWindowsList();
        evaluateAndPushEffectiveConfig();
        syncSettingsState();
        settingsWnd_.showAndFocus();
    } else if (cmd == kCmdToggleLimiter) {
        onMiddleClickToggleProtection();
    } else if (cmd == kCmdUpdateApo) {
        onToggleApoInstall(true);
    } else if (cmd == kCmdToggleApoInstall) {
        onToggleApoInstall(!apoInstalled);
    } else if (cmd == kCmdToggleSwitchComms) {
        config_.setSwitchCommunications(!config_.switchCommunications());
        config_.save();
    } else if (cmd == kCmdToggleAutostart) {
        const bool next = !config_.startWithWindows();
        if (ConfigStore::applyStartWithWindowsRegistry(next, getCurrentExePath())) {
            config_.setStartWithWindows(next);
            config_.save();
        }
    } else if (cmd == kCmdExit) {
        PostQuitMessage(0);
    } else if (cmd >= kCmdSelectDeviceBase && cmd < kCmdSelectDeviceBase + 16) {
        const size_t idx = static_cast<size_t>(cmd - kCmdSelectDeviceBase);
        if (idx < devices.size()) {
            onSelectDevice(devices[idx].id);
        }
    }
}

LRESULT CALLBACK TrayApp::wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    TrayApp* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<TrayApp*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<TrayApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->handleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT TrayApp::handleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (taskbarCreatedMsg_ != 0 && msg == taskbarCreatedMsg_) {
        trayAdded_ = false;
        addTrayIcon();
        updateTrayVisuals();
        return 0;
    }

    switch (msg) {
    case kMsgTrayCallback: {
        const UINT notif = LOWORD(lParam);
        if (notif == WM_LBUTTONUP) {
            onLeftClickCycleDevice();
        } else if (notif == WM_MBUTTONUP) {
            onMiddleClickToggleProtection();
        } else if (notif == WM_CONTEXTMENU) {
            POINT pt{ static_cast<short>(LOWORD(wParam)), static_cast<short>(HIWORD(wParam)) };
            showContextMenu(pt);
        }
        return 0;
    }

    case kMsgShowSettings:
        refreshOpenWindowsList();
        evaluateAndPushEffectiveConfig();
        syncSettingsState();
        settingsWnd_.showAndFocus();
        return 0;

    case kMsgDevicesChanged:
        deviceMgr_.refreshDevices();
        reconnectIpcAndPush();
        updateTrayVisuals();
        syncSettingsState();
        return 0;

    case kMsgForegroundChanged: {
        const bool prevActive = targetFilterActive_;
        evaluateAndPushEffectiveConfig();
        if (targetFilterActive_ != prevActive) {
            updateTrayVisuals();
        }
        if (settingsWnd_.isVisible()) {
            refreshOpenWindowsList();
            syncSettingsState();
        }
        return 0;
    }

    case WM_TIMER:
        if (wParam == kTimerIpcPollId) {
            const std::wstring defId = deviceMgr_.getDefaultDeviceId();
            const bool installedNow = SharedMemoryClient::isApoInstalledForDevice(defId);

            if (!ipcClient_.isConnected()) {
                if (ipcClient_.connectForDevice(defId)) {
                    evaluateAndPushEffectiveConfig();
                    syncSettingsState();
                }
            }

            if (ipcClient_.isConnected()) {
                DspTelemetry t{};
                uint64_t hb = 0;
                if (ipcClient_.readTelemetry(t, hb) && hb != lastObservedHeartbeat_) {
                    lastObservedHeartbeat_ = hb;
                    lastHeartbeatChangeTick_ = GetTickCount64();
                }
            }

            const bool prevTargetActive = targetFilterActive_;
            evaluateAndPushEffectiveConfig();
            if (targetFilterActive_ != prevTargetActive) {
                updateTrayVisuals();
            }

            currentDeviceApoInstalled_ = installedNow;
            if (settingsWnd_.isVisible() && !settingsWnd_.isDragging()) {
                syncSettingsState();
            }
            return 0;
        }
        break;

    case WM_HOTKEY:
        if (wParam == kHotkeyCycleDevice) {
            onLeftClickCycleDevice();
        } else if (wParam == kHotkeyToggleProtection) {
            onMiddleClickToggleProtection();
        }
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace peakswap::tray
