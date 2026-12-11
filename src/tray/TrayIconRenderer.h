#pragma once

#include <windows.h>

namespace peakswap::tray {

// Renders a crisp two-inverted-arrows swap icon (⇄) for the Windows tray.
// Caller owns the returned HICON and must release it with DestroyIcon().
HICON createSwapTrayIcon(int sizePx, bool protectionActive);

} // namespace peakswap::tray
