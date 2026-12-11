#include "TrayIconRenderer.h"

#include <objidl.h>
#include <gdiplus.h>

namespace peakswap::tray {

HICON createSwapTrayIcon(int sizePx, bool protectionActive) {
    if (sizePx < 16) {
        sizePx = 16;
    }

    Gdiplus::Bitmap bmp(sizePx, sizePx, PixelFormat32bppARGB);
    {
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        const Gdiplus::REAL s = static_cast<Gdiplus::REAL>(sizePx);
        const Gdiplus::Color mainColor = protectionActive
            ? Gdiplus::Color(255, 16, 185, 129)   // #10B981 emerald
            : Gdiplus::Color(255, 229, 231, 235); // #E5E7EB crisp light gray

        const Gdiplus::REAL stroke = (s >= 24.0f) ? (s * 0.115f) : 2.1f;
        Gdiplus::Pen pen(mainColor, stroke);
        pen.SetStartCap(Gdiplus::LineCapRound);
        pen.SetEndCap(Gdiplus::LineCapRound);
        pen.SetLineJoin(Gdiplus::LineJoinRound);

        const Gdiplus::REAL leftX = s * 0.16f;
        const Gdiplus::REAL rightX = s * 0.84f;
        const Gdiplus::REAL topY = s * 0.32f;
        const Gdiplus::REAL botY = s * 0.68f;
        const Gdiplus::REAL head = s * 0.18f;

        // Top arrow pointing right (→)
        g.DrawLine(&pen, leftX, topY, rightX, topY);
        g.DrawLine(&pen, rightX - head, topY - head, rightX, topY);
        g.DrawLine(&pen, rightX - head, topY + head, rightX, topY);

        // Bottom arrow pointing left (←)
        g.DrawLine(&pen, rightX, botY, leftX, botY);
        g.DrawLine(&pen, leftX + head, botY - head, leftX, botY);
        g.DrawLine(&pen, leftX + head, botY + head, leftX, botY);

        if (protectionActive) {
            const Gdiplus::REAL dotSize = s * 0.24f;
            Gdiplus::SolidBrush bgBrush(Gdiplus::Color(255, 24, 24, 27));
            Gdiplus::SolidBrush dotBrush(Gdiplus::Color(255, 52, 211, 153));
            const Gdiplus::REAL dotX = s - dotSize - s * 0.04f;
            const Gdiplus::REAL dotY = s - dotSize - s * 0.04f;
            g.FillEllipse(&bgBrush, dotX - 1.0f, dotY - 1.0f, dotSize + 2.0f, dotSize + 2.0f);
            g.FillEllipse(&dotBrush, dotX, dotY, dotSize, dotSize);
        }
    }

    HICON hIcon = nullptr;
    bmp.GetHICON(&hIcon);
    return hIcon;
}

} // namespace peakswap::tray
