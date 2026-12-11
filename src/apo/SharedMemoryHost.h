#pragma once

#include "SharedState.h"
#include <windows.h>
#include <string_view>

namespace peakswap::apo {

class SharedMemoryHost {
public:
    SharedMemoryHost() = default;
    ~SharedMemoryHost();

    SharedMemoryHost(const SharedMemoryHost&) = delete;
    SharedMemoryHost& operator=(const SharedMemoryHost&) = delete;

    bool openOrCreate(std::wstring_view endpointId);
    void close() noexcept;

    SharedAudioState* state() noexcept { return state_; }
    const SharedAudioState* state() const noexcept { return state_; }
    bool isUsingLocalFallback() const noexcept { return usingLocalFallback_; }

private:
    HANDLE mapHandle_ = nullptr;
    SharedAudioState* state_ = nullptr;
    bool usingLocalFallback_ = false;
};

} // namespace peakswap::apo
