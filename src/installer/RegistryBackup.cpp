#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "RegistryBackup.h"

#include <algorithm>
#include <fstream>

namespace peakswap::installer {

namespace {
constexpr uint32_t kBackupMagic = 0x4B425350u; // "PSBK"
constexpr uint32_t kBackupVersion = 1u;
}

bool saveBackupFile(const std::filesystem::path& path, const std::vector<RegistryValueEntry>& entries) {
    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }

    auto writeU32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), sizeof(v)); };

    writeU32(kBackupMagic);
    writeU32(kBackupVersion);
    writeU32(static_cast<uint32_t>(entries.size()));

    for (const auto& e : entries) {
        const uint32_t nameChars = static_cast<uint32_t>(e.name.size());
        writeU32(nameChars);
        if (nameChars > 0) {
            out.write(reinterpret_cast<const char*>(e.name.data()), static_cast<std::streamsize>(nameChars * sizeof(wchar_t)));
        }
        writeU32(static_cast<uint32_t>(e.type));
        const uint32_t dataSize = static_cast<uint32_t>(e.data.size());
        writeU32(dataSize);
        if (dataSize > 0) {
            out.write(reinterpret_cast<const char*>(e.data.data()), static_cast<std::streamsize>(dataSize));
        }
    }

    return static_cast<bool>(out);
}

bool loadBackupFile(const std::filesystem::path& path, std::vector<RegistryValueEntry>& outEntries) {
    outEntries.clear();

    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }

    auto readU32 = [&](uint32_t& v) -> bool {
        return static_cast<bool>(in.read(reinterpret_cast<char*>(&v), sizeof(v)));
    };

    uint32_t magic = 0;
    uint32_t version = 0;
    uint32_t count = 0;
    if (!readU32(magic) || !readU32(version) || !readU32(count)) {
        return false;
    }
    if (magic != kBackupMagic || version != kBackupVersion || count > 4096) {
        return false;
    }

    outEntries.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t nameChars = 0;
        if (!readU32(nameChars) || nameChars > 4096) {
            outEntries.clear();
            return false;
        }
        RegistryValueEntry entry;
        entry.name.resize(nameChars);
        if (nameChars > 0) {
            if (!in.read(reinterpret_cast<char*>(entry.name.data()), static_cast<std::streamsize>(nameChars * sizeof(wchar_t)))) {
                outEntries.clear();
                return false;
            }
        }
        uint32_t type = 0;
        uint32_t dataSize = 0;
        if (!readU32(type) || !readU32(dataSize) || dataSize > 1024u * 1024u) {
            outEntries.clear();
            return false;
        }
        entry.type = static_cast<DWORD>(type);
        entry.data.resize(dataSize);
        if (dataSize > 0) {
            if (!in.read(reinterpret_cast<char*>(entry.data.data()), static_cast<std::streamsize>(dataSize))) {
                outEntries.clear();
                return false;
            }
        }
        outEntries.push_back(std::move(entry));
    }

    return true;
}

bool captureRegistryKeyValues(HKEY hKey, std::vector<RegistryValueEntry>& outEntries) {
    outEntries.clear();

    DWORD valueCount = 0;
    DWORD maxValueNameLen = 0;
    DWORD maxValueDataLen = 0;
    const LSTATUS infoStatus = RegQueryInfoKeyW(
        hKey, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
        &valueCount, &maxValueNameLen, &maxValueDataLen, nullptr, nullptr);
    if (infoStatus != ERROR_SUCCESS) {
        return false;
    }

    std::vector<wchar_t> nameBuf(std::max<DWORD>(16, maxValueNameLen + 2));
    std::vector<uint8_t> dataBuf(std::max<DWORD>(16, maxValueDataLen + 4));

    for (DWORD i = 0; i < valueCount; ++i) {
        DWORD nameLen = static_cast<DWORD>(nameBuf.size());
        DWORD dataLen = static_cast<DWORD>(dataBuf.size());
        DWORD type = REG_NONE;

        const LSTATUS enumStatus = RegEnumValueW(
            hKey, i, nameBuf.data(), &nameLen, nullptr, &type, dataBuf.data(), &dataLen);
        if (enumStatus != ERROR_SUCCESS) {
            return false;
        }

        RegistryValueEntry entry;
        entry.name.assign(nameBuf.data(), nameLen);
        entry.type = type;
        entry.data.assign(dataBuf.begin(), dataBuf.begin() + dataLen);
        outEntries.push_back(std::move(entry));
    }

    return true;
}

bool restoreRegistryKeyValues(HKEY hKey, const std::vector<RegistryValueEntry>& entries) {
    std::vector<RegistryValueEntry> current;
    if (!captureRegistryKeyValues(hKey, current)) {
        return false;
    }

    for (const auto& cur : current) {
        if (RegDeleteValueW(hKey, cur.name.c_str()) != ERROR_SUCCESS) {
            return false;
        }
    }

    for (const auto& e : entries) {
        const BYTE* ptr = e.data.empty() ? nullptr : e.data.data();
        const LSTATUS st = RegSetValueExW(
            hKey,
            e.name.c_str(),
            0,
            e.type,
            ptr,
            static_cast<DWORD>(e.data.size()));
        if (st != ERROR_SUCCESS) {
            return false;
        }
    }

    return true;
}

} // namespace peakswap::installer
