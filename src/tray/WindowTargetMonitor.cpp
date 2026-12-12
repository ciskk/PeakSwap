#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "WindowTargetMonitor.h"

#include <dwmapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cwctype>
#include <unordered_map>
#include <unordered_set>

namespace peakswap::tray {

namespace {

#ifndef DWMWA_CLOAKED
#define DWMWA_CLOAKED 14
#endif

HWND g_fgNotifyWindow = nullptr;

bool equalsInsensitive(const std::wstring& a, const std::wstring& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) {
            return false;
        }
    }
    return true;
}

std::wstring toLowerCopy(const std::wstring& s) {
    std::wstring out = s;
    for (wchar_t& ch : out) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return out;
}

std::unordered_map<DWORD, std::wstring> buildPidToExeMap() {
    std::unordered_map<DWORD, std::wstring> map;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return map;
    }
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            map[pe.th32ProcessID] = pe.szExeFile;
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return map;
}

DWORD findRunningProcessPid(const std::wstring& exeName, const std::unordered_map<DWORD, std::wstring>& pidMap) {
    for (const auto& [pid, name] : pidMap) {
        if (equalsInsensitive(name, exeName)) {
            return pid;
        }
    }
    return 0;
}

bool isAltTabCandidate(HWND hwnd) {
    if (!hwnd || !IsWindowVisible(hwnd)) {
        return false;
    }
    if (GetWindow(hwnd, GW_OWNER) != nullptr) {
        return false;
    }
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) && !(exStyle & WS_EX_APPWINDOW)) {
        return false;
    }
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }
    const int titleLen = GetWindowTextLengthW(hwnd);
    if (titleLen <= 0) {
        return false;
    }
    return true;
}

struct EnumContext {
    const std::unordered_map<DWORD, std::wstring>* pidMap = nullptr;
    const std::unordered_set<DWORD>* audioPids = nullptr;
    const std::unordered_set<std::wstring>* audioExeNames = nullptr;
    DWORD selfPid = 0;
    std::vector<OpenAppWindow>* results = nullptr;
    std::unordered_set<std::wstring> seenKeys;
};

BOOL CALLBACK enumWindowsProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<EnumContext*>(lParam);
    if (!ctx || !isAltTabCandidate(hwnd)) {
        return TRUE;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == ctx->selfPid) {
        return TRUE;
    }

    const int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) {
        return TRUE;
    }
    std::wstring title(static_cast<size_t>(len) + 1, L'\0');
    const int copied = GetWindowTextW(hwnd, title.data(), len + 1);
    title.resize(copied > 0 ? static_cast<size_t>(copied) : 0);
    if (title.empty()) {
        return TRUE;
    }

    // Filter out well-known Windows shell hosts that are not user applications.
    std::wstring procName = L"unknown.exe";
    if (auto it = ctx->pidMap->find(pid); it != ctx->pidMap->end()) {
        procName = it->second;
    }
    const std::wstring lowerProc = toLowerCopy(procName);
    if (lowerProc == L"shellexperiencehost.exe" ||
        lowerProc == L"searchhost.exe" ||
        lowerProc == L"startmenuexperiencehost.exe" ||
        lowerProc == L"textinputhost.exe") {
        return TRUE;
    }

    const std::wstring dedupKey = lowerProc + L"|" + title;
    if (!ctx->seenKeys.insert(dedupKey).second) {
        return TRUE;
    }

    OpenAppWindow entry;
    entry.hwnd = hwnd;
    entry.pid = pid;
    entry.title = std::move(title);
    entry.processName = std::move(procName);
    entry.hasAudioSession = (ctx->audioPids->count(pid) > 0) ||
                            (ctx->audioExeNames && ctx->audioExeNames->count(lowerProc) > 0);
    ctx->results->push_back(std::move(entry));
    return TRUE;
}

} // namespace

std::vector<OpenAppWindow> enumerateOpenWindows(const std::vector<DWORD>& activeAudioPids) {
    const auto pidMap = buildPidToExeMap();
    std::unordered_set<DWORD> audioSet(activeAudioPids.begin(), activeAudioPids.end());
    std::unordered_set<std::wstring> audioExeNames;
    for (DWORD apid : activeAudioPids) {
        if (auto it = pidMap.find(apid); it != pidMap.end()) {
            audioExeNames.insert(toLowerCopy(it->second));
        }
    }

    std::vector<OpenAppWindow> results;
    EnumContext ctx;
    ctx.pidMap = &pidMap;
    ctx.audioPids = &audioSet;
    ctx.audioExeNames = &audioExeNames;
    ctx.selfPid = GetCurrentProcessId();
    ctx.results = &results;

    EnumWindows(&enumWindowsProc, reinterpret_cast<LPARAM>(&ctx));

    std::sort(results.begin(), results.end(), [](const OpenAppWindow& a, const OpenAppWindow& b) {
        if (a.hasAudioSession != b.hasAudioSession) {
            return a.hasAudioSession > b.hasAudioSession;
        }
        return _wcsicmp(a.title.c_str(), b.title.c_str()) < 0;
    });

    return results;
}

bool evaluateTargetActive(
    const TargetWindowConfig& cfg,
    DWORD& outMatchedPid,
    std::wstring& outStatusText) {
    outMatchedPid = 0;

    if (cfg.mode == TargetWindowMode::Always || cfg.processName.empty()) {
        outStatusText = L"Todo o PC";
        return true;
    }

    const auto pidMap = buildPidToExeMap();
    const DWORD runningPid = findRunningProcessPid(cfg.processName, pidMap);

    if (cfg.mode == TargetWindowMode::WhileRunning) {
        if (runningPid != 0) {
            outMatchedPid = runningPid;
            outStatusText = L"Ativo";
            return true;
        }
        outStatusText = L"Fechado";
        return false;
    }

    // TargetWindowMode::WhileFocused
    if (runningPid == 0) {
        outStatusText = L"Fechado";
        return false;
    }

    outMatchedPid = runningPid;
    HWND fg = GetForegroundWindow();
    if (fg) {
        DWORD fgPid = 0;
        GetWindowThreadProcessId(fg, &fgPid);
        if (fgPid == GetCurrentProcessId()) {
            outStatusText = L"Ativo";
            return true;
        }
        if (auto it = pidMap.find(fgPid); it != pidMap.end() && equalsInsensitive(it->second, cfg.processName)) {
            outMatchedPid = fgPid;
            outStatusText = L"Ativo";
            return true;
        }
    }

    outStatusText = L"Em segundo plano";
    return false;
}

ForegroundWindowWatcher::~ForegroundWindowWatcher() {
    stop();
}

bool ForegroundWindowWatcher::start(HWND notifyWindow) {
    stop();
    g_fgNotifyWindow = notifyWindow;
    hook_ = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND,
        EVENT_SYSTEM_FOREGROUND,
        nullptr,
        &ForegroundWindowWatcher::winEventProc,
        0,
        0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    return hook_ != nullptr;
}

void ForegroundWindowWatcher::stop() {
    if (hook_) {
        UnhookWinEvent(hook_);
        hook_ = nullptr;
    }
    g_fgNotifyWindow = nullptr;
}

void CALLBACK ForegroundWindowWatcher::winEventProc(
    HWINEVENTHOOK,
    DWORD event,
    HWND,
    LONG,
    LONG,
    DWORD,
    DWORD) {
    if (event == EVENT_SYSTEM_FOREGROUND && g_fgNotifyWindow && IsWindow(g_fgNotifyWindow)) {
        PostMessageW(g_fgNotifyWindow, kMsgForegroundChanged, 0, 0);
    }
}

} // namespace peakswap::tray
