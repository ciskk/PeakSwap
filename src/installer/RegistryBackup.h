#pragma once

#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace peakswap::installer {

struct RegistryValueEntry {
    std::wstring name;
    DWORD type = REG_NONE;
    std::vector<uint8_t> data;
};

bool saveBackupFile(const std::filesystem::path& path, const std::vector<RegistryValueEntry>& entries);
bool loadBackupFile(const std::filesystem::path& path, std::vector<RegistryValueEntry>& outEntries);

bool captureRegistryKeyValues(HKEY hKey, std::vector<RegistryValueEntry>& outEntries);
bool restoreRegistryKeyValues(HKEY hKey, const std::vector<RegistryValueEntry>& entries);

} // namespace peakswap::installer
