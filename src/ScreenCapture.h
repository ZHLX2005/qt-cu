#pragma once

#include <QByteArray>
#include <QImage>
#include <QRect>
#include <QSize>

// 屏幕捕获（参考 MiniSkydive src/skydive_agent/actions/windows_executor.py 的
// GDI BitBlt + CreateDIBSection 做法）。
//
// 约定：本文件里所有坐标/尺寸都是「物理像素」（Per-Monitor DPI Aware v2），
// 与 SendInput 的虚拟桌面坐标一致，不做任何逻辑坐标换算。
namespace ScreenCapture {

// 进程 DPI 感知：Per-Monitor Awareness v2（与 MiniSkydive enable_windows_dpi_awareness 相同）。
// 幂等；Qt 6 自身也会设置，重复调用失败无副作用。
void enableDpiAwareness();

// 整个虚拟桌面的物理像素矩形（对应 Win32 SM_XVIRTUALSCREEN / SM_CXVIRTUALSCREEN）。
QRect physicalDesktopRect();
QSize physicalDesktopSize();

// 抓整个虚拟桌面（Windows：GDI BitBlt SRCCOPY|CAPTUREBLT；其它平台：QScreen 兜底）。
QImage grabPhysicalDesktop();

// 等比缩到长边 <= maxEdge。
QImage scaleToMaxEdge(const QImage &img, int maxEdge);

// 给定物理桌面尺寸，计算送给模型的截图尺寸（与 scaleToMaxEdge 的等比缩放一致）。
// 模型截图像素坐标 → 物理像素的换算基准（ComputerUseLoop::toPhysical / 自检都用它）。
QSize modelFrameSize(const QSize &physical, int maxEdge = 1280);

// JPEG 编码（quality 20..95）。
QByteArray toJpeg(const QImage &img, int quality = 65);

// 给模型看的 JPEG：先等比缩到长边 <= maxEdge 再编码。
QByteArray toJpegForModel(const QImage &img, int maxEdge = 1280, int quality = 65,
                          QSize *outSize = nullptr);

} // namespace ScreenCapture