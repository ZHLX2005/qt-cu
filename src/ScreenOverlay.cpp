#include "ScreenOverlay.h"

#include "ScreenCapture.h"

#include <QDateTime>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QTimer>
#include <QtGlobal>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

ScreenOverlay::ScreenOverlay(QWidget *parent)
    : QWidget(parent)
{
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                   Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setFocusPolicy(Qt::NoFocus);
    setCursor(Qt::BlankCursor);
    setWindowTitle(QStringLiteral("VoiceChat 批注层"));

    m_tick = new QTimer(this);
    m_tick->setInterval(200);
    connect(m_tick, &QTimer::timeout, this, [this]() { pruneExpired(); });
}

QColor ScreenOverlay::parseColorName(const QString &name)
{
    const QString k = name.trimmed().toLower();
    static const QHash<QString, QColor> table{
        {QStringLiteral("red"), QColor(239, 68, 68)},
        {QStringLiteral("coral"), QColor(251, 113, 133)},
        {QStringLiteral("rose"), QColor(244, 63, 94)},
        {QStringLiteral("green"), QColor(34, 197, 94)},
        {QStringLiteral("mint"), QColor(52, 211, 153)},
        {QStringLiteral("blue"), QColor(59, 130, 246)},
        {QStringLiteral("sky"), QColor(14, 165, 233)},
        {QStringLiteral("yellow"), QColor(250, 204, 21)},
        {QStringLiteral("amber"), QColor(245, 158, 11)},
        {QStringLiteral("gold"), QColor(234, 179, 8)},
        {QStringLiteral("orange"), QColor(249, 115, 22)},
        {QStringLiteral("violet"), QColor(139, 92, 246)},
        {QStringLiteral("white"), QColor(255, 255, 255)},
        {QStringLiteral("ink"), QColor(15, 23, 42)},
    };
    const auto it = table.constFind(k);
    if (it != table.constEnd())
        return it.value();
    const QColor c(name);
    return c.isValid() ? c : QColor(239, 68, 68);
}

void ScreenOverlay::ensureOnDesktop()
{
    ScreenCapture::enableDpiAwareness();
    m_phys = ScreenCapture::physicalDesktopRect();
    QRect lg;
    if (QScreen *s = QGuiApplication::primaryScreen())
        lg = s->virtualGeometry();
    if (lg.isEmpty())
        lg = QRect(0, 0, m_phys.width(), m_phys.height());
    setGeometry(lg);
    if (!isVisible())
        show();
    raise();
#ifdef Q_OS_WIN
    HWND hwnd = reinterpret_cast<HWND>(winId());
    LONG_PTR ex = GetWindowLongPtr(hwnd, GWL_EXSTYLE);
    ex |= WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    ex &= ~WS_EX_APPWINDOW;
    SetWindowLongPtr(hwnd, GWL_EXSTYLE, ex);
    // Windows 10 2004+：把自己从屏幕截图里排除（模型看不到自己的笔迹）
    const DWORD kExcludeFromCapture = 0x00000011; // WDA_EXCLUDEFROMCAPTURE
    m_captureExcluded = SetWindowDisplayAffinity(hwnd, kExcludeFromCapture) != 0;
#endif
    if (!m_tick->isActive())
        m_tick->start();
    update();
}

void ScreenOverlay::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
#ifdef Q_OS_WIN
    if (HWND hwnd = reinterpret_cast<HWND>(winId())) {
        const DWORD kExcludeFromCapture = 0x00000011;
        m_captureExcluded = SetWindowDisplayAffinity(hwnd, kExcludeFromCapture) != 0;
    }
#endif
}

QPointF ScreenOverlay::toWidget(const QPointF &phys) const
{
    const double sx = (m_phys.width() > 0 && width() > 0) ? double(width()) / double(m_phys.width()) : 1.0;
    const double sy = (m_phys.height() > 0 && height() > 0) ? double(height()) / double(m_phys.height()) : 1.0;
    return QPointF((phys.x() - m_phys.x()) * sx, (phys.y() - m_phys.y()) * sy);
}

void ScreenOverlay::addCircle(const QPointF &center, double radius, const QColor &color, int width, int ttlMs)
{
    Ink ink;
    ink.kind = Kind::Circle;
    ink.pts = {center};
    ink.rx = ink.ry = qMax(2.0, radius);
    ink.color = color;
    ink.width = qMax(1, width);
    ink.expiresAt = ttlMs > 0 ? QDateTime::currentMSecsSinceEpoch() + ttlMs : 0;
    m_inks.append(ink);
    update();
}

void ScreenOverlay::addEllipse(const QPointF &center, double rx, double ry, double angle,
                               const QColor &color, int width, int ttlMs)
{
    Ink ink;
    ink.kind = Kind::Ellipse;
    ink.pts = {center};
    ink.rx = qMax(2.0, rx);
    ink.ry = qMax(2.0, ry);
    ink.angle = angle;
    ink.color = color;
    ink.width = qMax(1, width);
    ink.expiresAt = ttlMs > 0 ? QDateTime::currentMSecsSinceEpoch() + ttlMs : 0;
    m_inks.append(ink);
    update();
}

void ScreenOverlay::addStroke(const QVector<QPointF> &pts, const QColor &color, int width, int ttlMs, bool marker)
{
    if (pts.size() < 2)
        return;
    Ink ink;
    ink.kind = Kind::Stroke;
    ink.pts = pts;
    ink.color = color;
    ink.width = qMax(1, width);
    ink.marker = marker;
    ink.expiresAt = ttlMs > 0 ? QDateTime::currentMSecsSinceEpoch() + ttlMs : 0;
    m_inks.append(ink);
    update();
}

void ScreenOverlay::addLabel(const QPointF &anchor, const QString &text, const QColor &color, int ttlMs,
                             bool bg, int fontSizePx, const QString &align)
{
    if (text.trimmed().isEmpty())
        return;
    Ink ink;
    ink.kind = Kind::Label;
    ink.pts = {anchor};
    ink.text = text;
    ink.color = color;
    ink.bg = bg;
    ink.fontSize = fontSizePx;
    ink.align = align.isEmpty() ? QStringLiteral("center") : align;
    ink.expiresAt = ttlMs > 0 ? QDateTime::currentMSecsSinceEpoch() + ttlMs : 0;
    m_inks.append(ink);
    update();
}

void ScreenOverlay::addCaption(const QString &text, int ttlMs)
{
    if (text.trimmed().isEmpty())
        return;
    Ink ink;
    ink.kind = Kind::Caption;
    ink.text = text;
    ink.color = QColor(255, 255, 255);
    ink.expiresAt = ttlMs > 0 ? QDateTime::currentMSecsSinceEpoch() + ttlMs : 0;
    m_inks.append(ink);
    update();
}

void ScreenOverlay::clearAll()
{
    if (m_inks.isEmpty())
        return;
    m_inks.clear();
    update();
}

void ScreenOverlay::pruneExpired()
{
    if (m_inks.isEmpty())
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    int w = 0;
    for (int i = 0; i < m_inks.size(); ++i) {
        const Ink &ink = m_inks.at(i);
        if (ink.expiresAt == 0 || ink.expiresAt > now)
            m_inks[w++] = ink;
    }
    if (w != m_inks.size()) {
        m_inks.resize(w);
        update();
    }
}

void ScreenOverlay::paintEvent(QPaintEvent *e)
{
    Q_UNUSED(e);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    paintInk(p);
}

QImage ScreenOverlay::compositeOnto(const QImage &physicalShot, ScreenOverlay *overlay)
{
    if (physicalShot.isNull())
        return physicalShot;
    QImage out = physicalShot.convertToFormat(QImage::Format_RGB32);
    if (!overlay || overlay->m_inks.isEmpty() || overlay->m_phys.width() <= 0)
        return out;
    QSize layerSize = overlay->size();
    if (layerSize.isEmpty())
        layerSize = overlay->m_phys.size();
    // 用与屏幕批注层同样的逻辑坐标系画一张透明层，再整体缩放到物理像素截屏上
    QImage layer(layerSize, QImage::Format_ARGB32_Premultiplied);
    layer.fill(Qt::transparent);
    {
        QPainter p(&layer);
        p.setRenderHint(QPainter::Antialiasing, true);
        overlay->paintInk(p);
    }
    QPainter p2(&out);
    p2.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p2.drawImage(QRect(0, 0, out.width(), out.height()), layer);
    p2.end();
    return out;
}

void ScreenOverlay::paintInk(QPainter &p) const
{
    if (m_inks.isEmpty() || m_phys.width() <= 0 || m_phys.height() <= 0)
        return;
    const double sx = double(width()) / double(m_phys.width());
    const double sy = double(height()) / double(m_phys.height());

    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);

    for (const Ink &ink : m_inks) {
        if (ink.kind == Kind::Circle || ink.kind == Kind::Ellipse) {
            const QPointF c = toWidget(ink.pts.value(0));
            QPen pen(ink.color);
            pen.setWidthF(qMax(1.0, ink.width * sx));
            pen.setCapStyle(Qt::RoundCap);
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            if (ink.kind == Kind::Circle) {
                p.drawEllipse(c, ink.rx * sx, ink.rx * sy);
            } else {
                p.save();
                p.translate(c);
                p.rotate(ink.angle);
                p.drawEllipse(QPointF(0, 0), ink.rx * sx, ink.ry * sy);
                p.restore();
            }
        } else if (ink.kind == Kind::Stroke) {
            if (ink.pts.size() < 2)
                continue;
            QPainterPath path;
            path.moveTo(toWidget(ink.pts.first()));
            if (ink.pts.size() == 2) {
                path.lineTo(toWidget(ink.pts.at(1)));
            } else {
                // 中点二次贝塞尔：让折线看起来像手绘曲线
                for (int i = 1; i < ink.pts.size() - 1; ++i) {
                    const QPointF mid = (toWidget(ink.pts.at(i)) + toWidget(ink.pts.at(i + 1))) / 2.0;
                    path.quadTo(toWidget(ink.pts.at(i)), mid);
                }
                path.lineTo(toWidget(ink.pts.last()));
            }
            QColor strokeColor = ink.color;
            QPen pen(strokeColor);
            if (ink.marker) {
                // 半透明荧光笔：参考 MiniSkydive 的 marker 语义（宽、透明、可叠加），不是实心线
                strokeColor.setAlpha(118);
                pen.setColor(strokeColor);
                pen.setWidthF(qMax(4.0, ink.width * sx));
                pen.setCapStyle(Qt::FlatCap);
            } else {
                pen.setWidthF(qMax(1.0, ink.width * sx));
                pen.setCapStyle(Qt::RoundCap);
                pen.setJoinStyle(Qt::RoundJoin);
            }
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            p.drawPath(path);
        } else if (ink.kind == Kind::Label) {
            const QPointF a = toWidget(ink.pts.value(0));
            QFont f = p.font();
            f.setBold(true);
            const int px = ink.fontSize > 0 ? qMax(10, int(qRound(ink.fontSize * sx)))
                                            : qMax(14, int(20 * sx));
            f.setPixelSize(px);
            p.setFont(f);
            const QFontMetricsF fm(f);
            const double pad = qMax(5.0, 7.0 * sx);
            // 长文本自动换行 + 限制最大宽度，避免 label 被屏幕右/左边缘裁掉
            const double maxTextW = qMax(140.0, width() * 0.46 - 2.0 * pad);
            const int wrapFlags = int(Qt::TextWordWrap) | int(Qt::TextWrapAnywhere);
            const QRectF tb = fm.boundingRect(QRectF(0, 0, maxTextW, 1e6), wrapFlags, ink.text);
            const double bw = qBound(40.0, tb.width() + 2.0 * pad, maxTextW + 2.0 * pad);
            const double bh = qMax(20.0, tb.height() + 2.0 * pad);
            double x = a.x() - bw / 2.0;
            if (ink.align == QLatin1String("left"))
                x = a.x();
            else if (ink.align == QLatin1String("right"))
                x = a.x() - bw;
            double y = a.y() - bh; // 默认显示在锚点上方，不挡住目标本身
            if (y < 8.0)
                y = a.y() + 10.0; // 上方放不下时自动落到锚点下方
            x = qBound(8.0, x, qMax(8.0, width() - bw - 8.0));
            y = qBound(8.0, y, qMax(8.0, height() - bh - 8.0));
            const QRectF box(x, y, bw, bh);
            QColor tc = ink.color;
            if (ink.bg) {
                // 深色/中暗色先提亮（保持色相），仍太暗才退回近白色，保证深色底板上可读
                if (tc.lightness() < 140)
                    tc = tc.lighter(170);
                if (tc.lightness() < 70)
                    tc = QColor(248, 250, 252);
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(15, 23, 42, 215));
                p.drawRoundedRect(box, 8, 8);
                p.setPen(tc);
                p.drawText(box, int(Qt::AlignCenter) | wrapFlags, ink.text);
            } else {
                // bg=off：无底板，用描边阴影保证彩色/白色文字都清晰
                if (tc.lightness() < 120)
                    tc = tc.lighter(180);
                p.setPen(QColor(2, 6, 23, 205));
                const double off = qMax(1.0, 1.6 * sx);
                p.drawText(box.translated(off, off), int(Qt::AlignCenter) | wrapFlags, ink.text);
                p.drawText(box.translated(-off, -off), int(Qt::AlignCenter) | wrapFlags, ink.text);
                p.drawText(box.translated(off, -off), int(Qt::AlignCenter) | wrapFlags, ink.text);
                p.drawText(box.translated(-off, off), int(Qt::AlignCenter) | wrapFlags, ink.text);
                p.setPen(tc);
                p.drawText(box, int(Qt::AlignCenter) | wrapFlags, ink.text);
            }
        } else if (ink.kind == Kind::Caption) {
            QFont f = p.font();
            f.setBold(true);
            f.setPixelSize(qMax(18, int(26 * sx)));
            p.setFont(f);
            const QFontMetricsF fm(f);
            const double pad = 12.0;
            const double maxTextW = qMax(180.0, width() * 0.78 - 2.0 * pad);
            const int wrapFlags = int(Qt::TextWordWrap) | int(Qt::TextWrapAnywhere);
            const QRectF tb = fm.boundingRect(QRectF(0, 0, maxTextW, 1e6), wrapFlags, ink.text);
            const double bw = qBound(60.0, tb.width() + 2.0 * pad, maxTextW + 2.0 * pad);
            const double bh = qMax(28.0, tb.height() + 2.0 * pad);
            const double x = qBound(8.0, (width() - bw) / 2.0, qMax(8.0, width() - bw - 8.0));
            double y = height() - bh - 3.0 * pad - 40.0;
            y = qBound(8.0, y, qMax(8.0, height() - bh - 8.0));
            const QRectF box(x, y, bw, bh);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(2, 6, 23, 200));
            p.drawRoundedRect(box, 16, 16);
            p.setPen(QColor(248, 250, 252));
            p.drawText(box, int(Qt::AlignCenter) | wrapFlags, ink.text);
        }
    }
    p.restore();
}