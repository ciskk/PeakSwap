#include "ConfigStore.h"

#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string_view>

namespace peakswap::tray {

namespace {

std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

std::string trim(std::string_view sv) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return std::string(sv);
}

float parseFloatOr(const std::string& s, float fallback) {
    if (s.empty()) {
        return fallback;
    }
    char* endPtr = nullptr;
    const float v = std::strtof(s.c_str(), &endPtr);
    if (endPtr == s.c_str()) {
        return fallback;
    }
    return v;
}

bool parseBoolOr(const std::string& s, bool fallback) {
    if (s == "1" || s == "true" || s == "TRUE") {
        return true;
    }
    if (s == "0" || s == "false" || s == "FALSE") {
        return false;
    }
    return fallback;
}

constexpr const wchar_t* kRunKeyPath = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr const wchar_t* kRunValueName = L"PeakSwap";

} // namespace

std::filesystem::path ConfigStore::defaultConfigPath() {
    PWSTR appDataPath = nullptr;
    std::filesystem::path baseDir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appDataPath)) && appDataPath) {
        baseDir = appDataPath;
        CoTaskMemFree(appDataPath);
    } else {
        baseDir = std::filesystem::current_path();
    }
    return baseDir / L"PeakSwap" / L"settings.ini";
}

ConfigStore::ConfigStore()
    : filePath_(defaultConfigPath()) {}

ConfigStore::ConfigStore(std::filesystem::path customPath)
    : filePath_(std::move(customPath)) {}

bool ConfigStore::load() {
    favoriteDeviceIds_.clear();
    deviceConfigs_.clear();
    switchCommunications_ = true;
    startWithWindows_ = queryStartWithWindowsRegistry();
    targetWindow_ = TargetWindowConfig{};

    std::ifstream in(filePath_, std::ios::binary);
    if (!in) {
        return false;
    }

    std::string currentSection;
    std::wstring currentDeviceId;
    std::string line;

    while (std::getline(in, line)) {
        const std::string t = trim(line);
        if (t.empty() || t[0] == ';' || t[0] == '#') {
            continue;
        }
        if (t.front() == '[' && t.back() == ']') {
            currentSection = t.substr(1, t.size() - 2);
            currentDeviceId.clear();
            if (currentSection.rfind("Device:", 0) == 0) {
                currentDeviceId = utf8ToWide(currentSection.substr(7));
                if (!currentDeviceId.empty() && deviceConfigs_.find(currentDeviceId) == deviceConfigs_.end()) {
                    deviceConfigs_[currentDeviceId] = DspConfig{};
                }
            }
            continue;
        }

        const size_t eqPos = t.find('=');
        if (eqPos == std::string::npos) {
            continue;
        }
        const std::string key = trim(std::string_view(t).substr(0, eqPos));
        const std::string val = trim(std::string_view(t).substr(eqPos + 1));

        if (currentSection == "General") {
            if (key == "switchCommunications") {
                switchCommunications_ = parseBoolOr(val, true);
            } else if (key == "startWithWindows") {
                startWithWindows_ = parseBoolOr(val, startWithWindows_);
            } else if (key == "favorites") {
                std::stringstream ss(val);
                std::string item;
                while (std::getline(ss, item, '|')) {
                    const std::string itemTrimmed = trim(item);
                    if (!itemTrimmed.empty()) {
                        favoriteDeviceIds_.push_back(utf8ToWide(itemTrimmed));
                    }
                }
            } else if (key == "targetMode") {
                const int m = std::atoi(val.c_str());
                if (m >= 0 && m <= 2) {
                    targetWindow_.mode = static_cast<TargetWindowMode>(m);
                }
            } else if (key == "targetProcess") {
                targetWindow_.processName = utf8ToWide(val);
            } else if (key == "targetTitle") {
                targetWindow_.windowTitle = utf8ToWide(val);
            }
        } else if (!currentDeviceId.empty()) {
            DspConfig& cfg = deviceConfigs_[currentDeviceId];
            if (key == "bypassAll") {
                cfg.bypassAll = parseBoolOr(val, cfg.bypassAll);
            } else if (key == "limiterEnabled") {
                cfg.limiterEnabled = parseBoolOr(val, cfg.limiterEnabled);
            } else if (key == "ceilingDb") {
                cfg.ceilingDb = std::clamp(parseFloatOr(val, cfg.ceilingDb), kCeilingMinDb, kCeilingMaxDb);
            } else if (key == "releaseMs") {
                cfg.releaseMs = std::clamp(parseFloatOr(val, cfg.releaseMs), kReleaseMinMs, kReleaseMaxMs);
            } else if (key == "preGainDb") {
                cfg.preGainDb = std::clamp(parseFloatOr(val, cfg.preGainDb), kPreGainMinDb, kPreGainMaxDb);
            } else if (key == "eqBassDb") {
                cfg.eqBassDb = std::clamp(parseFloatOr(val, cfg.eqBassDb), kEqMinDb, kEqMaxDb);
            } else if (key == "eqMidDb") {
                cfg.eqMidDb = std::clamp(parseFloatOr(val, cfg.eqMidDb), kEqMinDb, kEqMaxDb);
            } else if (key == "eqTrebleDb") {
                cfg.eqTrebleDb = std::clamp(parseFloatOr(val, cfg.eqTrebleDb), kEqMinDb, kEqMaxDb);
            }
        }
    }

    return true;
}

bool ConfigStore::save() const {
    if (filePath_.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(filePath_.parent_path(), ec);
    }

    std::ofstream out(filePath_, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }

    out << "[General]\n";
    out << "switchCommunications=" << (switchCommunications_ ? 1 : 0) << "\n";
    out << "startWithWindows=" << (startWithWindows_ ? 1 : 0) << "\n";
    out << "targetMode=" << static_cast<int>(targetWindow_.mode) << "\n";
    out << "targetProcess=" << wideToUtf8(targetWindow_.processName) << "\n";
    out << "targetTitle=" << wideToUtf8(targetWindow_.windowTitle) << "\n";
    out << "favorites=";
    for (size_t i = 0; i < favoriteDeviceIds_.size(); ++i) {
        if (i > 0) {
            out << "|";
        }
        out << wideToUtf8(favoriteDeviceIds_[i]);
    }
    out << "\n\n";

    for (const auto& [devId, cfg] : deviceConfigs_) {
        out << "[Device:" << wideToUtf8(devId) << "]\n";
        out << "bypassAll=" << (cfg.bypassAll ? 1 : 0) << "\n";
        out << "limiterEnabled=" << (cfg.limiterEnabled ? 1 : 0) << "\n";
        out << "ceilingDb=" << cfg.ceilingDb << "\n";
        out << "releaseMs=" << cfg.releaseMs << "\n";
        out << "preGainDb=" << cfg.preGainDb << "\n";
        out << "eqBassDb=" << cfg.eqBassDb << "\n";
        out << "eqMidDb=" << cfg.eqMidDb << "\n";
        out << "eqTrebleDb=" << cfg.eqTrebleDb << "\n\n";
    }

    return static_cast<bool>(out);
}

bool ConfigStore::isFavorite(const std::wstring& deviceId) const {
    return std::find(favoriteDeviceIds_.begin(), favoriteDeviceIds_.end(), deviceId) != favoriteDeviceIds_.end();
}

void ConfigStore::setFavorite(const std::wstring& deviceId, bool favorite) {
    auto it = std::find(favoriteDeviceIds_.begin(), favoriteDeviceIds_.end(), deviceId);
    if (favorite && it == favoriteDeviceIds_.end()) {
        favoriteDeviceIds_.push_back(deviceId);
    } else if (!favorite && it != favoriteDeviceIds_.end()) {
        favoriteDeviceIds_.erase(it);
    }
}

DspConfig ConfigStore::getDeviceConfig(const std::wstring& deviceId) const {
    const auto it = deviceConfigs_.find(deviceId);
    if (it != deviceConfigs_.end()) {
        return it->second;
    }
    return DspConfig{};
}

void ConfigStore::setDeviceConfig(const std::wstring& deviceId, const DspConfig& cfg) {
    if (!deviceId.empty()) {
        deviceConfigs_[deviceId] = cfg;
    }
}

bool ConfigStore::applyStartWithWindowsRegistry(bool enabled, const std::wstring& exePath) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    LSTATUS status = ERROR_SUCCESS;
    if (enabled) {
        const std::wstring quoted = L"\"" + exePath + L"\"";
        status = RegSetValueExW(
            hKey,
            kRunValueName,
            0,
            REG_SZ,
            reinterpret_cast<const BYTE*>(quoted.c_str()),
            static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t)));
    } else {
        status = RegDeleteValueW(hKey, kRunValueName);
        if (status == ERROR_FILE_NOT_FOUND) {
            status = ERROR_SUCCESS;
        }
    }
    RegCloseKey(hKey);
    return status == ERROR_SUCCESS;
}

bool ConfigStore::queryStartWithWindowsRegistry() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    const LSTATUS status = RegQueryValueExW(hKey, kRunValueName, nullptr, &type, nullptr, &size);
    RegCloseKey(hKey);
    return status == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && size > sizeof(wchar_t);
}

} // namespace peakswap::tray
