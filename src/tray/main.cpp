#include "AudioDeviceManager.h"
#include "ConfigStore.h"
#include "SettingsWindow.h"
#include "SharedMemoryClient.h"
#include "TrayApp.h"
#include "TrayIconRenderer.h"
#include "WindowTargetMonitor.h"

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace {

void attachConsoleForSelfTest() {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut == nullptr || hOut == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            FILE* f = nullptr;
            freopen_s(&f, "CONOUT$", "w", stdout);
            freopen_s(&f, "CONOUT$", "w", stderr);
        }
    }
}

int runSelfTest(HINSTANCE hInstance) {
    attachConsoleForSelfTest();
    std::printf("[PeakSwap --self-test] Starting non-destructive verification...\n");

    // 1. Core Audio enumeration & IPolicyConfig check
    peakswap::tray::AudioDeviceManager devMgr;
    if (!devMgr.initialize(nullptr)) {
        std::printf("[FAIL] AudioDeviceManager::initialize failed.\n");
        return 1;
    }

    const auto& devices = devMgr.getDevices();
    const std::wstring defId = devMgr.getDefaultDeviceId();
    const std::wstring defName = devMgr.getDefaultDeviceName();
    const bool policyOk = peakswap::tray::AudioDeviceManager::testPolicyConfigAvailable();
    const bool apoInstalled = peakswap::tray::SharedMemoryClient::isApoInstalledForDevice(defId);
    std::printf("[OK] Active output devices: %zu | Default: %ls | IPolicyConfig: %s | APO installed: %s\n",
                devices.size(),
                defName.c_str(),
                policyOk ? "available" : "unavailable",
                apoInstalled ? "yes" : "no");

    if (!policyOk) {
        std::printf("[FAIL] IPolicyConfig COM instantiation failed.\n");
        return 1;
    }

    // 2. GDI+ Tray icon rendering check
    auto verifyIcon = [](bool active) -> bool {
        HICON hIcon = peakswap::tray::createSwapTrayIcon(32, active);
        if (!hIcon) {
            return false;
        }
        ICONINFO ii{};
        const BOOL gotInfo = GetIconInfo(hIcon, &ii);
        BITMAP bm{};
        bool validBmp = false;
        if (gotInfo && ii.hbmColor) {
            validBmp = (GetObjectW(ii.hbmColor, sizeof(bm), &bm) != 0) && (bm.bmWidth == 32) && (bm.bmHeight == 32);
        }
        if (ii.hbmColor) DeleteObject(ii.hbmColor);
        if (ii.hbmMask) DeleteObject(ii.hbmMask);
        DestroyIcon(hIcon);
        return gotInfo && validBmp;
    };

    if (!verifyIcon(true) || !verifyIcon(false)) {
        std::printf("[FAIL] TrayIconRenderer failed 32x32 HICON verification.\n");
        return 1;
    }
    std::printf("[OK] GDI+ Swap Tray Icon rendered (active + inactive, 32x32).\n");

    // 3. ConfigStore round-trip using temp file
    const std::filesystem::path tempPath = std::filesystem::temp_directory_path() / L"PeakSwap_selftest.ini";
    {
        std::error_code ec;
        std::filesystem::remove(tempPath, ec);
    }

    {
        peakswap::tray::ConfigStore writer(tempPath);
        writer.setSwitchCommunications(false);
        writer.setFavorite(L"{0.0.0.00000000}.{test-headset}", true);
        peakswap::tray::TargetWindowConfig tw{};
        tw.mode = peakswap::tray::TargetWindowMode::WhileFocused;
        tw.processName = L"TslGame.exe";
        tw.windowTitle = L"PUBG: BATTLEGROUNDS";
        writer.setTargetWindow(tw);
        peakswap::DspConfig cfg{};
        cfg.ceilingDb = -16.0f;
        cfg.preGainDb = 5.5f;
        cfg.eqBassDb = -2.0f;
        cfg.eqMidDb = 1.5f;
        cfg.eqTrebleDb = 3.0f;
        writer.setDeviceConfig(L"{0.0.0.00000000}.{test-headset}", cfg);
        if (!writer.save()) {
            std::printf("[FAIL] ConfigStore::save failed.\n");
            return 1;
        }
    }

    {
        peakswap::tray::ConfigStore reader(tempPath);
        if (!reader.load()) {
            std::printf("[FAIL] ConfigStore::load failed.\n");
            return 1;
        }
        const auto loadedCfg = reader.getDeviceConfig(L"{0.0.0.00000000}.{test-headset}");
        const auto& loadedTw = reader.targetWindow();
        const bool ok = !reader.switchCommunications() &&
                        reader.isFavorite(L"{0.0.0.00000000}.{test-headset}") &&
                        loadedTw.mode == peakswap::tray::TargetWindowMode::WhileFocused &&
                        loadedTw.processName == L"TslGame.exe" &&
                        loadedTw.windowTitle == L"PUBG: BATTLEGROUNDS" &&
                        std::abs(loadedCfg.ceilingDb - (-16.0f)) < 0.01f &&
                        std::abs(loadedCfg.preGainDb - 5.5f) < 0.01f &&
                        std::abs(loadedCfg.eqBassDb - (-2.0f)) < 0.01f &&
                        std::abs(loadedCfg.eqMidDb - 1.5f) < 0.01f &&
                        std::abs(loadedCfg.eqTrebleDb - 3.0f) < 0.01f;
        std::error_code ec;
        std::filesystem::remove(tempPath, ec);
        if (!ok) {
            std::printf("[FAIL] ConfigStore round-trip mismatch.\n");
            return 1;
        }
    }
    std::printf("[OK] ConfigStore save/load round-trip (with TargetWindowConfig) verified.\n");

    // 4. Open windows enumeration + SettingsWindow creation check
    const auto audioPids = devMgr.getActiveAudioSessionPids();
    const auto openWins = peakswap::tray::enumerateOpenWindows(audioPids);
    std::printf("[OK] WindowTargetMonitor enumerated %zu open desktop windows (%zu active audio PIDs).\n",
                openWins.size(), audioPids.size());

    {
        peakswap::tray::SettingsWindow wnd;
        if (!wnd.create(hInstance, {})) {
            std::printf("[FAIL] SettingsWindow::create failed.\n");
            return 1;
        }
        wnd.destroy();
    }
    std::printf("[OK] SettingsWindow creation & destruction verified.\n");

    std::printf("PeakSwap --self-test PASSED.\n");
    return 0;
}

bool hasSelfTestFlag() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        return false;
    }
    bool found = false;
    for (int i = 1; i < argc; ++i) {
        if (std::wstring(argv[i]) == L"--self-test") {
            found = true;
            break;
        }
    }
    LocalFree(argv);
    return found;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(comHr)) {
        return 1;
    }

    Gdiplus::GdiplusStartupInput gdiInput;
    ULONG_PTR gdiToken = 0;
    if (Gdiplus::GdiplusStartup(&gdiToken, &gdiInput, nullptr) != Gdiplus::Ok) {
        CoUninitialize();
        return 1;
    }

    int exitCode = 0;

    if (hasSelfTestFlag()) {
        exitCode = runSelfTest(hInstance);
    } else {
        HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\PeakSwap_SingleInstance");
        if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            HWND existing = FindWindowW(L"PeakSwapTrayHostWnd", nullptr);
            if (existing) {
                PostMessageW(existing, peakswap::tray::kMsgShowSettings, 0, 0);
            }
            CloseHandle(mutex);
            Gdiplus::GdiplusShutdown(gdiToken);
            CoUninitialize();
            return 0;
        }

        peakswap::tray::TrayApp app;
        if (app.initialize(hInstance)) {
            exitCode = app.runMessageLoop();
        } else {
            exitCode = 1;
        }
        app.shutdown();

        if (mutex) {
            ReleaseMutex(mutex);
            CloseHandle(mutex);
        }
    }

    Gdiplus::GdiplusShutdown(gdiToken);
    CoUninitialize();
    return exitCode;
}
