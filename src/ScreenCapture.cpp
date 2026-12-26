#include "ScreenCapture.h"

#include <QBuffer>
#include <QGuiApplication>
#include <QScreen>
#include <QtGlobal>

#include <cstring>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ScreenCapture {

void enableDpiAwareness()
{
    static bool done = false;
    if (done)
        return;
    done = true;
#ifdef Q_OS_WIN
    // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2；若 Qt 已经设过会返回 FALSE，属正常。
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
#endif
}

QRect physicalDesktopRect()
{
#ifdef Q_OS_WIN
    const int x = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int w = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (w > 0 && h > 0)
        return QRect(x, y, w, h);
#endif
    if (QScreen *s = QGuiApplication::primaryScreen()) {
        const qreal dpr = s->devicePixelRatio();
        const QRect g = s->geometry();
        return QRect(qRound(g.x() * dpr), qRound(g.y() * dpr),
                     qRound(g.width() * dpr), qRound(g.height() * dpr));
    }
    return QRect(0, 0, 1280, 720);
}

QSize physicalDesktopSize()
{
    return physicalDesktopRect().size();
}

QImage grabPhysicalDesktop()
{
#ifdef Q_OS_WIN
    enableDpiAwareness();
    const QRect r = physicalDesktopRect();
    const int w = r.width();
    const int h = r.height();
    if (w <= 0 || h <= 0)
        return {};

    HDC hdcScreen = GetDC(nullptr);
    if (!hdcScreen)
        return {};
    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    if (!hdcMem) {
        ReleaseDC(nullptr, hdcScreen);
        return {};
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // 负高度 = top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *bits = nullptr;
    HBITMAP hbmp = CreateDIBSection(hdcMem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    QImage out;
    if (hbmp && bits) {
        HGDIOBJ old = SelectObject(hdcMem, hbmp);
        const BOOL ok = BitBlt(hdcMem, 0, 0, w, h, hdcScreen, r.x(), r.y(), SRCCOPY | CAPTUREBLT);
        if (ok) {
            // DIB 是 BGRX，QImage::Format_RGB32 在小端下正是 0xffRRGGBB（内存序 B,G,R,A）
            out = QImage(w, h, QImage::Format_RGB32);
            std::memcpy(out.bits(), bits, size_t(w) * size_t(h) * 4u);
        }
        SelectObject(hdcMem, old);
        DeleteObject(hbmp);
    }
    DeleteDC(hdcMem);
    ReleaseDC(nullptr, hdcScreen);
    return out;
#else
    if (QScreen *s = QGuiApplication::primaryScreen())
        return s->grabWindow(0).toImage().convertToFormat(QImage::Format_RGB32);
    return {};
#endif
}

QImage scaleToMaxEdge(const QImage &img, int maxEdge)
{
    if (img.isNull() || maxEdge <= 0)
        return img;
    const QSize target = modelFrameSize(img.size(), maxEdge);
    if (target == img.size())
        return img;
    // 用 QSize::scaled 的结果直接 resize（与界面预览/测试共用同一尺寸计算）
    return img.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

QSize modelFrameSize(const QSize &physical, int maxEdge)
{
    if (physical.isEmpty() || maxEdge <= 0)
        return physical;
    const int longest = qMax(physical.width(), physical.height());
    if (longest <= maxEdge)
        return physical;
    return physical.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio);
}

QByteArray toJpeg(const QImage &img, int quality)
{
    if (img.isNull())
        return {};
    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "JPEG", qBound(20, quality, 95));
    return bytes;
}

QByteArray toJpegForModel(const QImage &img, int maxEdge, int quality, QSize *outSize)
{
    const QImage scaled = scaleToMaxEdge(img, maxEdge);
    if (outSize)
        *outSize = scaled.size();
    return toJpeg(scaled, quality);
}

} // namespace ScreenCapture