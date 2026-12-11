#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "SharedMemoryHost.h"
#include "IpcProtocol.h"

#include <sddl.h>
#include <new>
#include <string>

namespace peakswap::apo {

SharedMemoryHost::~SharedMemoryHost() {
    close();
}

bool SharedMemoryHost::openOrCreate(std::wstring_view endpointId) {
    close();

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;

    // Allow SYSTEM, LOCAL SERVICE, Built-in Admins full access, and Authenticated Users read/write.
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GA;;;SY)(A;;GA;;;LS)(A;;GA;;;BA)(A;;GRGW;;;AU)",
            SDDL_REVISION_1,
            &sd,
            nullptr)) {
        sa.lpSecurityDescriptor = sd;
    }

    const std::wstring globalName = makeGlobalSharedMemoryName(endpointId);
    HANDLE hMap = CreateFileMappingW(
        INVALID_HANDLE_VALUE,
        sd ? &sa : nullptr,
        PAGE_READWRITE,
        0,
        static_cast<DWORD>(sizeof(SharedAudioState)),
        globalName.c_str());

    DWORD lastErr = GetLastError();
    if (!hMap && lastErr == ERROR_ACCESS_DENIED) {
        const std::wstring localName = makeLocalSharedMemoryName(endpointId);
        hMap = CreateFileMappingW(
            INVALID_HANDLE_VALUE,
            sd ? &sa : nullptr,
            PAGE_READWRITE,
            0,
            static_cast<DWORD>(sizeof(SharedAudioState)),
            localName.c_str());
        lastErr = GetLastError();
        if (hMap) {
            usingLocalFallback_ = true;
        }
    }

    if (sd) {
        LocalFree(sd);
    }

    if (!hMap) {
        return false;
    }

    const bool alreadyExists = (lastErr == ERROR_ALREADY_EXISTS);
    void* view = MapViewOfFile(hMap, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(SharedAudioState));
    if (!view) {
        CloseHandle(hMap);
        usingLocalFallback_ = false;
        return false;
    }

    mapHandle_ = hMap;
    state_ = static_cast<SharedAudioState*>(view);

    if (!alreadyExists || state_->magic != kSharedStateMagic || state_->structVersion != kSharedStateVersion) {
        new (state_) SharedAudioState();
    }

    return true;
}

void SharedMemoryHost::close() noexcept {
    if (state_) {
        UnmapViewOfFile(state_);
        state_ = nullptr;
    }
    if (mapHandle_) {
        CloseHandle(mapHandle_);
        mapHandle_ = nullptr;
    }
    usingLocalFallback_ = false;
}

} // namespace peakswap::apo
