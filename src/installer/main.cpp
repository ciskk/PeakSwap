#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "IpcProtocol.h"
#include "RegistryBackup.h"

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace peakswap;
using namespace peakswap::installer;

bool equalsInsensitive(std::wstring_view a, std::wstring_view b) {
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

bool isZeroGuid(std::wstring_view s) {
    return equalsInsensitive(s, L"{00000000-0000-0000-0000-000000000000}");
}

std::wstring fxPropertiesSubkey(const std::wstring& guidLower) {
    return L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render\\" + guidLower + L"\\FxProperties";
}

std::filesystem::path backupFilePathForGuid(const std::wstring& guidLower) {
    return std::filesystem::path(kBackupDir) / (guidLower + L".backup");
}

bool isProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION elev{};
    DWORD retLen = 0;
    const BOOL ok = GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &retLen);
    CloseHandle(token);
    return ok && elev.TokenIsElevated != 0;
}

bool enablePrivilege(const wchar_t* privName) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        return false;
    }
    LUID luid{};
    if (!LookupPrivilegeValueW(nullptr, privName, &luid)) {
        CloseHandle(token);
        return false;
    }
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    const BOOL ok = AdjustTokenPrivileges(token, FALSE, &tp, sizeof(tp), nullptr, nullptr);
    const DWORD err = GetLastError();
    CloseHandle(token);
    return ok && (err == ERROR_SUCCESS);
}

bool grantAdminAccessOnRegistryKey(const std::wstring& subkeyPath) {
    enablePrivilege(SE_TAKE_OWNERSHIP_NAME);
    enablePrivilege(SE_RESTORE_NAME);
    enablePrivilege(SE_BACKUP_NAME);

    PSID adminSid = nullptr;
    SID_IDENTIFIER_AUTHORITY ntAuth = SECURITY_NT_AUTHORITY;
    if (!AllocateAndInitializeSid(&ntAuth, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                  0, 0, 0, 0, 0, 0, &adminSid)) {
        return false;
    }

    const std::wstring objectName = L"MACHINE\\" + subkeyPath;

    // 1. Take ownership so Administrators can update the DACL on TrustedInstaller-owned keys.
    DWORD err = SetNamedSecurityInfoW(
        const_cast<LPWSTR>(objectName.c_str()),
        SE_REGISTRY_KEY,
        OWNER_SECURITY_INFORMATION,
        adminSid,
        nullptr,
        nullptr,
        nullptr);

    if (err != ERROR_SUCCESS) {
        FreeSid(adminSid);
        return false;
    }

    // 2. Read existing DACL and merge KEY_ALL_ACCESS for Administrators (preserving existing ACEs).
    PACL existingDacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    err = GetNamedSecurityInfoW(
        objectName.c_str(),
        SE_REGISTRY_KEY,
        DACL_SECURITY_INFORMATION,
        nullptr,
        nullptr,
        &existingDacl,
        nullptr,
        &sd);

    if (err != ERROR_SUCCESS) {
        FreeSid(adminSid);
        return false;
    }

    EXPLICIT_ACCESSW ea{};
    ea.grfAccessPermissions = KEY_ALL_ACCESS;
    ea.grfAccessMode = GRANT_ACCESS;
    ea.grfInheritance = NO_INHERITANCE;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_GROUP;
    ea.Trustee.ptstrName = reinterpret_cast<LPWSTR>(adminSid);

    PACL newDacl = nullptr;
    err = SetEntriesInAclW(1, &ea, existingDacl, &newDacl);
    if (err == ERROR_SUCCESS && newDacl) {
        err = SetNamedSecurityInfoW(
            const_cast<LPWSTR>(objectName.c_str()),
            SE_REGISTRY_KEY,
            DACL_SECURITY_INFORMATION,
            nullptr,
            nullptr,
            newDacl,
            nullptr);
        LocalFree(newDacl);
    }

    if (sd) {
        LocalFree(sd);
    }
    FreeSid(adminSid);
    return err == ERROR_SUCCESS;
}

bool regReadString(HKEY hKey, const wchar_t* name, std::wstring& out) {
    out.clear();
    DWORD type = 0;
    DWORD bytes = 0;
    if (RegQueryValueExW(hKey, name, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS) {
        return false;
    }
    if (type != REG_SZ && type != REG_EXPAND_SZ) {
        return false;
    }
    if (bytes < sizeof(wchar_t)) {
        return true;
    }
    std::wstring buf(bytes / sizeof(wchar_t), L'\0');
    if (RegQueryValueExW(hKey, name, nullptr, &type, reinterpret_cast<BYTE*>(buf.data()), &bytes) != ERROR_SUCCESS) {
        return false;
    }
    while (!buf.empty() && buf.back() == L'\0') {
        buf.pop_back();
    }
    out = std::move(buf);
    return true;
}

bool regReadMultiString(HKEY hKey, const wchar_t* name, std::vector<std::wstring>& out) {
    out.clear();
    DWORD type = 0;
    DWORD bytes = 0;
    if (RegQueryValueExW(hKey, name, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS) {
        return false;
    }
    if (type != REG_MULTI_SZ || bytes < sizeof(wchar_t)) {
        return false;
    }
    std::vector<wchar_t> buf(bytes / sizeof(wchar_t), L'\0');
    if (RegQueryValueExW(hKey, name, nullptr, &type, reinterpret_cast<BYTE*>(buf.data()), &bytes) != ERROR_SUCCESS) {
        return false;
    }
    const wchar_t* p = buf.data();
    const wchar_t* end = buf.data() + buf.size();
    while (p < end && *p != L'\0') {
        std::wstring s(p);
        p += s.size() + 1;
        out.push_back(std::move(s));
    }
    return true;
}

bool regWriteString(HKEY hKey, const wchar_t* name, const std::wstring& value) {
    const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    return RegSetValueExW(hKey, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), bytes) == ERROR_SUCCESS;
}

bool regWriteDword(HKEY hKey, const wchar_t* name, DWORD value) {
    return RegSetValueExW(hKey, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value)) == ERROR_SUCCESS;
}

bool regWriteMultiString(HKEY hKey, const wchar_t* name, const std::vector<std::wstring>& values) {
    std::vector<wchar_t> buf;
    for (const auto& s : values) {
        if (!s.empty()) {
            buf.insert(buf.end(), s.begin(), s.end());
            buf.push_back(L'\0');
        }
    }
    if (buf.empty()) {
        buf.push_back(L'\0');
    }
    buf.push_back(L'\0');
    return RegSetValueExW(
               hKey,
               name,
               0,
               REG_MULTI_SZ,
               reinterpret_cast<const BYTE*>(buf.data()),
               static_cast<DWORD>(buf.size() * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool containsInsensitive(const std::vector<std::wstring>& list, std::wstring_view target) {
    return std::any_of(list.begin(), list.end(), [&](const std::wstring& item) {
        return equalsInsensitive(item, target);
    });
}

bool isClsidRegisteredInRegistry() {
    HKEY hKey = nullptr;
    const std::wstring clsidKey = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + kPeakSwapApoClsidStr + L"\\InprocServer32";
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, clsidKey.c_str(), 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    std::wstring dllPath;
    const bool hasPath = regReadString(hKey, nullptr, dllPath) && !dllPath.empty();
    RegCloseKey(hKey);
    return hasPath && std::filesystem::exists(dllPath);
}

// Exit code: 0 = installed on endpoint, 2 = not installed, 1 = error
int checkStatusForDevice(const std::wstring& rawDeviceId, bool quiet = false) {
    const std::wstring guid = extractEndpointGuidLower(rawDeviceId);
    if (guid.empty()) {
        if (!quiet) std::printf("[ERROR] Invalid device ID: %ls\n", rawDeviceId.c_str());
        return 1;
    }

    HKEY hFx = nullptr;
    const std::wstring subkey = fxPropertiesSubkey(guid);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, subkey.c_str(), 0, KEY_READ, &hFx) != ERROR_SUCCESS) {
        if (!quiet) std::printf("[ERROR] FxProperties not found for endpoint %ls\n", guid.c_str());
        return 1;
    }

    bool inFx = false;
    std::wstring efxSingle;
    if (regReadString(hFx, kFxValEndpointEffectClsid, efxSingle) && equalsInsensitive(efxSingle, kPeakSwapApoClsidStr)) {
        inFx = true;
    }

    std::vector<std::wstring> efxComp;
    if (!inFx && regReadMultiString(hFx, kFxValCompositeEndpointEffectClsid, efxComp) &&
        containsInsensitive(efxComp, kPeakSwapApoClsidStr)) {
        inFx = true;
    }

    std::wstring mfxSingle;
    if (!inFx && regReadString(hFx, kFxValModeEffectClsid, mfxSingle) && equalsInsensitive(mfxSingle, kPeakSwapApoClsidStr)) {
        inFx = true;
    }

    std::vector<std::wstring> mfxComp;
    if (!inFx && regReadMultiString(hFx, kFxValCompositeModeEffectClsid, mfxComp) &&
        containsInsensitive(mfxComp, kPeakSwapApoClsidStr)) {
        inFx = true;
    }

    RegCloseKey(hFx);

    const bool clsidOk = isClsidRegisteredInRegistry();
    const bool installed = inFx && clsidOk;

    if (!quiet) {
        std::printf("Endpoint %ls: FxProperties=%s, COM=%s => %s\n",
                    guid.c_str(),
                    inFx ? "yes" : "no",
                    clsidOk ? "yes" : "no",
                    installed ? "INSTALLED" : "NOT_INSTALLED");
    }
    return installed ? 0 : 2;
}

bool waitForServiceState(SC_HANDLE svc, DWORD desiredState, DWORD timeoutMs) {
    SERVICE_STATUS_PROCESS ssp{};
    DWORD bytesNeeded = 0;
    const ULONGLONG start = GetTickCount64();
    while (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &bytesNeeded)) {
        if (ssp.dwCurrentState == desiredState) {
            return true;
        }
        if ((GetTickCount64() - start) >= timeoutMs) {
            return false;
        }
        Sleep(150);
    }
    return false;
}

bool stopAudiosrv(SC_HANDLE scm, std::vector<std::wstring>& outRestartDependents) {
    outRestartDependents.clear();
    SC_HANDLE svc = OpenServiceW(scm, L"Audiosrv", SERVICE_STOP | SERVICE_QUERY_STATUS | SERVICE_ENUMERATE_DEPENDENTS);
    if (!svc) {
        return false;
    }

    // Stop any running dependent services first.
    DWORD bytesNeeded = 0;
    DWORD numDeps = 0;
    EnumDependentServicesW(svc, SERVICE_ACTIVE, nullptr, 0, &bytesNeeded, &numDeps);
    if (bytesNeeded > 0) {
        std::vector<uint8_t> depBuf(bytesNeeded);
        auto* deps = reinterpret_cast<ENUM_SERVICE_STATUSW*>(depBuf.data());
        if (EnumDependentServicesW(svc, SERVICE_ACTIVE, deps, bytesNeeded, &bytesNeeded, &numDeps)) {
            for (DWORD i = 0; i < numDeps; ++i) {
                SC_HANDLE dep = OpenServiceW(scm, deps[i].lpServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS);
                if (dep) {
                    SERVICE_STATUS ss{};
                    if (ControlService(dep, SERVICE_CONTROL_STOP, &ss)) {
                        waitForServiceState(dep, SERVICE_STOPPED, 10000);
                        outRestartDependents.emplace_back(deps[i].lpServiceName);
                    }
                    CloseServiceHandle(dep);
                }
            }
        }
    }

    SERVICE_STATUS ss{};
    ControlService(svc, SERVICE_CONTROL_STOP, &ss);
    const bool stopped = waitForServiceState(svc, SERVICE_STOPPED, 10000);
    CloseServiceHandle(svc);
    return stopped;
}

bool startAudiosrv(SC_HANDLE scm, const std::vector<std::wstring>& dependents) {
    SC_HANDLE svc = OpenServiceW(scm, L"Audiosrv", SERVICE_START | SERVICE_QUERY_STATUS);
    if (!svc) {
        return false;
    }
    BOOL ok = StartServiceW(svc, 0, nullptr);
    if (!ok && GetLastError() == ERROR_SERVICE_ALREADY_RUNNING) {
        ok = TRUE;
    }
    const bool running = ok && waitForServiceState(svc, SERVICE_RUNNING, 10000);
    CloseServiceHandle(svc);

    for (auto it = dependents.rbegin(); it != dependents.rend(); ++it) {
        SC_HANDLE dep = OpenServiceW(scm, it->c_str(), SERVICE_START | SERVICE_QUERY_STATUS);
        if (dep) {
            StartServiceW(dep, 0, nullptr);
            waitForServiceState(dep, SERVICE_RUNNING, 10000);
            CloseServiceHandle(dep);
        }
    }
    return running;
}

bool restartAudioService() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
        return false;
    }
    std::vector<std::wstring> deps;
    stopAudiosrv(scm, deps);
    const bool ok = startAudiosrv(scm, deps);
    CloseServiceHandle(scm);
    return ok;
}

bool registerApoComAndMetadata() {
    const std::wstring clsidPath = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + kPeakSwapApoClsidStr;
    HKEY hClsid = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, clsidPath.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hClsid, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    regWriteString(hClsid, nullptr, L"PeakSwap APO");
    RegCloseKey(hClsid);

    const std::wstring inprocPath = clsidPath + L"\\InprocServer32";
    HKEY hInproc = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, inprocPath.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hInproc, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const bool okInproc = regWriteString(hInproc, nullptr, kInstalledApoDllPath) &&
                          regWriteString(hInproc, L"ThreadingModel", L"Both");
    RegCloseKey(hInproc);
    if (!okInproc) {
        return false;
    }

    const std::wstring apoPath = std::wstring(L"SOFTWARE\\Classes\\AudioEngine\\AudioProcessingObjects\\") + kPeakSwapApoClsidStr;
    HKEY hApo = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, apoPath.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hApo, nullptr) != ERROR_SUCCESS) {
        return false;
    }

    const bool okApo =
        regWriteString(hApo, L"FriendlyName", L"PeakSwap APO") &&
        regWriteString(hApo, L"Copyright", L"PeakSwap") &&
        regWriteDword(hApo, L"MajorVersion", 1) &&
        regWriteDword(hApo, L"MinorVersion", 0) &&
        regWriteDword(hApo, L"Flags", 15) &&
        regWriteDword(hApo, L"MinInputConnections", 1) &&
        regWriteDword(hApo, L"MaxInputConnections", 1) &&
        regWriteDword(hApo, L"MinOutputConnections", 1) &&
        regWriteDword(hApo, L"MaxOutputConnections", 1) &&
        regWriteDword(hApo, L"MaxInstances", 0xFFFFFFFFu) &&
        regWriteDword(hApo, L"NumAPOInterfaces", 1) &&
        regWriteString(hApo, L"APOInterface0", L"{FD7F2B29-24D0-4B5C-B177-592C39F9CA10}");

    RegCloseKey(hApo);
    return okApo;
}

std::filesystem::path getExeDir() {
    std::wstring buf(MAX_PATH, L'\0');
    DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    while (len == buf.size()) {
        buf.resize(buf.size() * 2);
        len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    }
    buf.resize(len);
    return std::filesystem::path(buf).parent_path();
}

void ensureProgramDataPermissions() {
    std::error_code ec;
    std::filesystem::create_directories(kProgramDataDir, ec);
    std::filesystem::create_directories(kBackupDir, ec);

    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)(A;OICI;GA;;;LS)(A;OICI;GRGWGX;;;AU)",
            SDDL_REVISION_1,
            &sd,
            nullptr)) {
        return;
    }

    BOOL daclPresent = FALSE;
    BOOL daclDefaulted = FALSE;
    PACL dacl = nullptr;
    if (GetSecurityDescriptorDacl(sd, &daclPresent, &dacl, &daclDefaulted) && daclPresent && dacl) {
        SetNamedSecurityInfoW(
            const_cast<LPWSTR>(kProgramDataDir),
            SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION,
            nullptr,
            nullptr,
            dacl,
            nullptr);
    }
    LocalFree(sd);
}

void ensureDisableProtectedAudioDg() {
    HKEY hAudio = nullptr;
    if (RegCreateKeyExW(
            HKEY_LOCAL_MACHINE,
            L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio",
            0, nullptr, 0, KEY_WRITE, nullptr, &hAudio, nullptr) == ERROR_SUCCESS) {
        regWriteDword(hAudio, L"DisableProtectedAudioDG", 1);
        RegCloseKey(hAudio);
    }
}

int installForDevice(const std::wstring& rawDeviceId, const std::filesystem::path& sourceDll, bool useMfxMode) {
    if (!isProcessElevated()) {
        std::printf("[ERROR] Administrator elevation required for --install.\n");
        return 5;
    }

    const std::wstring guid = extractEndpointGuidLower(rawDeviceId);
    if (guid.empty()) {
        std::printf("[ERROR] Invalid device ID.\n");
        return 1;
    }

    if (!std::filesystem::exists(sourceDll)) {
        std::printf("[ERROR] Source APO DLL not found: %ls\n", sourceDll.c_str());
        return 1;
    }

    std::error_code ec;
    std::filesystem::create_directories(kInstalledApoDir, ec);
    ensureProgramDataPermissions();
    ensureDisableProtectedAudioDg();

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    std::vector<std::wstring> stoppedDeps;
    bool stoppedAudioForCopy = false;

    // Stop Audiosrv before overwriting an already-installed DLL to prevent sharing violations.
    if (std::filesystem::exists(kInstalledApoDllPath, ec) && scm) {
        stoppedAudioForCopy = stopAudiosrv(scm, stoppedDeps);
    }

    if (!CopyFileW(sourceDll.c_str(), kInstalledApoDllPath, FALSE)) {
        const DWORD copyErr = GetLastError();
        if (!stoppedAudioForCopy && scm &&
            (copyErr == ERROR_SHARING_VIOLATION || copyErr == ERROR_USER_MAPPED_FILE || copyErr == ERROR_ACCESS_DENIED)) {
            stoppedAudioForCopy = stopAudiosrv(scm, stoppedDeps);
            if (!CopyFileW(sourceDll.c_str(), kInstalledApoDllPath, FALSE)) {
                std::printf("[ERROR] Failed to copy APO DLL (err=%lu).\n", GetLastError());
                startAudiosrv(scm, stoppedDeps);
                CloseServiceHandle(scm);
                return 1;
            }
        } else {
            std::printf("[ERROR] Failed to copy APO DLL (err=%lu).\n", copyErr);
            if (stoppedAudioForCopy && scm) startAudiosrv(scm, stoppedDeps);
            if (scm) CloseServiceHandle(scm);
            return 1;
        }
    }

    if (!registerApoComAndMetadata()) {
        std::printf("[ERROR] Failed to register PeakSwap APO COM/metadata keys.\n");
        if (stoppedAudioForCopy && scm) startAudiosrv(scm, stoppedDeps);
        if (scm) CloseServiceHandle(scm);
        return 1;
    }

    const std::wstring fxSubkey = fxPropertiesSubkey(guid);
    if (!grantAdminAccessOnRegistryKey(fxSubkey)) {
        std::printf("[ERROR] Failed to grant admin write access on FxProperties for %ls.\n", guid.c_str());
        if (stoppedAudioForCopy && scm) startAudiosrv(scm, stoppedDeps);
        if (scm) CloseServiceHandle(scm);
        return 1;
    }

    HKEY hFx = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, fxSubkey.c_str(), 0, KEY_READ | KEY_WRITE, &hFx) != ERROR_SUCCESS) {
        std::printf("[ERROR] Failed to open FxProperties for read/write.\n");
        if (stoppedAudioForCopy && scm) startAudiosrv(scm, stoppedDeps);
        if (scm) CloseServiceHandle(scm);
        return 1;
    }

    const std::filesystem::path backupPath = backupFilePathForGuid(guid);
    if (!std::filesystem::exists(backupPath, ec)) {
        std::vector<RegistryValueEntry> origValues;
        if (!captureRegistryKeyValues(hFx, origValues) || !saveBackupFile(backupPath, origValues)) {
            std::printf("[ERROR] Failed to save FxProperties backup at %ls.\n", backupPath.c_str());
            RegCloseKey(hFx);
            if (stoppedAudioForCopy && scm) startAudiosrv(scm, stoppedDeps);
            if (scm) CloseServiceHandle(scm);
            return 1;
        }
    }

    // Enable system audio enhancements.
    regWriteDword(hFx, kFxValDisableSysFx, 0);

    const wchar_t* singleVal = useMfxMode ? kFxValModeEffectClsid : kFxValEndpointEffectClsid;
    const wchar_t* compVal = useMfxMode ? kFxValCompositeModeEffectClsid : kFxValCompositeEndpointEffectClsid;
    const wchar_t* modesVal = useMfxMode ? kFxValMfxProcessingModes : kFxValEfxProcessingModes;

    std::vector<std::wstring> composite;
    std::wstring singleExisting;
    if (regReadMultiString(hFx, compVal, composite)) {
        if (!containsInsensitive(composite, kPeakSwapApoClsidStr)) {
            composite.emplace_back(kPeakSwapApoClsidStr);
            regWriteMultiString(hFx, compVal, composite);
        }
    } else if (regReadString(hFx, singleVal, singleExisting) &&
               !singleExisting.empty() && !isZeroGuid(singleExisting) &&
               !equalsInsensitive(singleExisting, kPeakSwapApoClsidStr)) {
        std::vector<std::wstring> nextComp{ singleExisting, kPeakSwapApoClsidStr };
        regWriteMultiString(hFx, compVal, nextComp);
        RegDeleteValueW(hFx, singleVal);
    } else {
        regWriteString(hFx, singleVal, kPeakSwapApoClsidStr);
    }

    std::vector<std::wstring> modes;
    regReadMultiString(hFx, modesVal, modes);
    if (!containsInsensitive(modes, kProcessingModeDefaultStr)) {
        modes.emplace_back(kProcessingModeDefaultStr);
        regWriteMultiString(hFx, modesVal, modes);
    }

    RegCloseKey(hFx);

    bool serviceOk = false;
    if (scm) {
        if (!stoppedAudioForCopy) {
            stopAudiosrv(scm, stoppedDeps);
        }
        serviceOk = startAudiosrv(scm, stoppedDeps);
        CloseServiceHandle(scm);
    }

    std::printf("[OK] PeakSwap APO (%s) installed on %ls (Audiosrv restarted: %s).\n",
                useMfxMode ? "MFX" : "EFX",
                guid.c_str(),
                serviceOk ? "yes" : "no");
    return serviceOk ? 0 : 1;
}

int uninstallForDevice(const std::wstring& rawDeviceId) {
    if (!isProcessElevated()) {
        std::printf("[ERROR] Administrator elevation required for --uninstall.\n");
        return 5;
    }

    const std::wstring guid = extractEndpointGuidLower(rawDeviceId);
    if (guid.empty()) {
        std::printf("[ERROR] Invalid device ID.\n");
        return 1;
    }

    const std::wstring fxSubkey = fxPropertiesSubkey(guid);
    if (!grantAdminAccessOnRegistryKey(fxSubkey)) {
        std::printf("[ERROR] Failed to grant admin write access on FxProperties for %ls.\n", guid.c_str());
        return 1;
    }

    HKEY hFx = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, fxSubkey.c_str(), 0, KEY_READ | KEY_WRITE, &hFx) != ERROR_SUCCESS) {
        std::printf("[ERROR] Failed to open FxProperties.\n");
        return 1;
    }

    const std::filesystem::path backupPath = backupFilePathForGuid(guid);
    std::error_code ec;
    if (std::filesystem::exists(backupPath, ec)) {
        std::vector<RegistryValueEntry> backupEntries;
        if (!loadBackupFile(backupPath, backupEntries) || !restoreRegistryKeyValues(hFx, backupEntries)) {
            std::printf("[ERROR] Failed to restore FxProperties from backup.\n");
            RegCloseKey(hFx);
            return 1;
        }
        std::filesystem::remove(backupPath, ec);
    } else {
        auto removeFromKeys = [&](const wchar_t* singleVal, const wchar_t* compVal) {
            std::wstring single;
            if (regReadString(hFx, singleVal, single) && equalsInsensitive(single, kPeakSwapApoClsidStr)) {
                RegDeleteValueW(hFx, singleVal);
            }
            std::vector<std::wstring> composite;
            if (regReadMultiString(hFx, compVal, composite)) {
                composite.erase(
                    std::remove_if(composite.begin(), composite.end(), [&](const std::wstring& s) {
                        return equalsInsensitive(s, kPeakSwapApoClsidStr);
                    }),
                    composite.end());
                if (composite.empty()) {
                    RegDeleteValueW(hFx, compVal);
                } else {
                    regWriteMultiString(hFx, compVal, composite);
                }
            }
        };
        removeFromKeys(kFxValEndpointEffectClsid, kFxValCompositeEndpointEffectClsid);
        removeFromKeys(kFxValModeEffectClsid, kFxValCompositeModeEffectClsid);
    }

    RegCloseKey(hFx);

    const bool serviceOk = restartAudioService();
    std::printf("[OK] Original audio settings restored for %ls (Audiosrv restarted: %s).\n",
                guid.c_str(), serviceOk ? "yes" : "no");
    return serviceOk ? 0 : 1;
}

int runSelfTest() {
    std::printf("[PeakSwap.Installer --self-test] Starting non-destructive verification...\n");

    // 1. Backup serialization round-trip test
    const std::filesystem::path tmpBackup = std::filesystem::temp_directory_path() / L"PeakSwap_installer_selftest.backup";
    std::error_code ec;
    std::filesystem::remove(tmpBackup, ec);

    std::vector<RegistryValueEntry> sample;
    {
        RegistryValueEntry e1;
        e1.name = kFxValEndpointEffectClsid;
        e1.type = REG_SZ;
        const std::wstring val = L"{12345678-1111-2222-3333-444444444444}";
        e1.data.assign(reinterpret_cast<const uint8_t*>(val.c_str()),
                       reinterpret_cast<const uint8_t*>(val.c_str() + val.size() + 1));
        sample.push_back(std::move(e1));

        RegistryValueEntry e2;
        e2.name = kFxValDisableSysFx;
        e2.type = REG_DWORD;
        const DWORD dw = 0;
        e2.data.assign(reinterpret_cast<const uint8_t*>(&dw),
                       reinterpret_cast<const uint8_t*>(&dw) + sizeof(dw));
        sample.push_back(std::move(e2));

        RegistryValueEntry e3;
        e3.name = kFxValEfxProcessingModes;
        e3.type = REG_MULTI_SZ;
        const wchar_t multi[] = L"{C18E2F7E-933D-4965-B7D1-1EEF228D2AF3}\0";
        e3.data.assign(reinterpret_cast<const uint8_t*>(multi),
                       reinterpret_cast<const uint8_t*>(multi) + sizeof(multi));
        sample.push_back(std::move(e3));
    }

    if (!saveBackupFile(tmpBackup, sample)) {
        std::printf("[FAIL] saveBackupFile failed.\n");
        return 1;
    }

    std::vector<RegistryValueEntry> loaded;
    const bool loadedOk = loadBackupFile(tmpBackup, loaded);
    std::filesystem::remove(tmpBackup, ec);

    if (!loadedOk || loaded.size() != sample.size()) {
        std::printf("[FAIL] loadBackupFile mismatch.\n");
        return 1;
    }
    for (size_t i = 0; i < sample.size(); ++i) {
        if (loaded[i].name != sample[i].name || loaded[i].type != sample[i].type || loaded[i].data != sample[i].data) {
            std::printf("[FAIL] Backup entry %zu corrupted.\n", i);
            return 1;
        }
    }
    std::printf("[OK] RegistryBackup round-trip verified (3 value types).\n");

    // 2. Read-only inspection of active render endpoints
    HKEY hRender = nullptr;
    int activeChecked = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render",
                      0, KEY_READ, &hRender) == ERROR_SUCCESS) {
        wchar_t subName[128]{};
        for (DWORD idx = 0;; ++idx) {
            DWORD subLen = ARRAYSIZE(subName);
            if (RegEnumKeyExW(hRender, idx, subName, &subLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
                break;
            }
            HKEY hEp = nullptr;
            if (RegOpenKeyExW(hRender, subName, 0, KEY_READ, &hEp) == ERROR_SUCCESS) {
                DWORD devState = 0;
                DWORD sz = sizeof(devState);
                if (RegQueryValueExW(hEp, L"DeviceState", nullptr, nullptr, reinterpret_cast<BYTE*>(&devState), &sz) == ERROR_SUCCESS &&
                    devState == 1) {
                    const int st = checkStatusForDevice(subName, false);
                    if (st != 0 && st != 2) {
                        std::printf("[FAIL] Unexpected status check error on %ls.\n", subName);
                        RegCloseKey(hEp);
                        RegCloseKey(hRender);
                        return 1;
                    }
                    ++activeChecked;
                }
                RegCloseKey(hEp);
            }
        }
        RegCloseKey(hRender);
    }

    std::printf("[OK] Read-only endpoint inspection checked %d active endpoints.\n", activeChecked);
    std::printf("PeakSwap.Installer --self-test PASSED.\n");
    return 0;
}

void printUsage() {
    std::printf(
        "PeakSwap.Installer.exe\n"
        "Usage:\n"
        "  PeakSwap.Installer.exe --status <deviceId>\n"
        "  PeakSwap.Installer.exe --install <deviceId> [--dll <path>] [--mode efx|mfx]\n"
        "  PeakSwap.Installer.exe --uninstall <deviceId>\n"
        "  PeakSwap.Installer.exe --self-test\n");
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        printUsage();
        return 1;
    }

    const std::wstring cmd = argv[1];
    if (cmd == L"--self-test") {
        return runSelfTest();
    }
    if (cmd == L"--status" && argc >= 3) {
        return checkStatusForDevice(argv[2], false);
    }
    if (cmd == L"--install" && argc >= 3) {
        std::filesystem::path dllPath = getExeDir() / L"PeakSwap.APO.dll";
        bool useMfxMode = false;
        for (int i = 3; i + 1 < argc; ++i) {
            if (std::wstring(argv[i]) == L"--dll") {
                dllPath = argv[i + 1];
            } else if (std::wstring(argv[i]) == L"--mode") {
                useMfxMode = equalsInsensitive(argv[i + 1], L"mfx");
            }
        }
        return installForDevice(argv[2], dllPath, useMfxMode);
    }
    if (cmd == L"--uninstall" && argc >= 3) {
        return uninstallForDevice(argv[2]);
    }

    printUsage();
    return 1;
}
