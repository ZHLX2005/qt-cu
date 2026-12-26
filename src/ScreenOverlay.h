#pragma once

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QRect>
#include <QVector>
#include <QWidget>

class QTimer;

// 屏幕透明批注层（参考 MiniSkydive 的 GPU 透明叠加层语义：pen / marker / circle / ellipse /
// label / caption / clear，ttl 到期自动消失，全部点击穿透、不抢焦点）。
//
// 实现：一个覆盖整个虚拟桌面的无边框透明顶窗，
//   Qt::WindowTransparentForInput + WS_EX_TRANSPARENT  → 鼠标事件穿透到下层窗口
//   SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)   → 批注不进入截图（模型看不到自己的笔迹）
//   形状一律用「物理像素（虚拟桌面坐标）」存储，绘制时按控件尺寸换算。
class ScreenOverlay : public QWidget
{
    Q_OBJECT
public:
    enum class Kind { Circle, Ellipse, Stroke, Label, Caption };

    struct Ink {
        Kind kind = Kind::Circle;
        QVector<QPointF> pts;   // Circle/Ellipse: [中心]; Stroke: 折线；Label: [锚点]
        QColor color = QColor(239, 68, 68);
        int width = 5;
        qint64 expiresAt = 0;   // 毫秒时间戳；0 = 永不过期
        QString text;
        double angle = 0;
        double rx = 0, ry = 0;  // Circle: rx=ry=r
        bool marker = false;    // marker：半透明荧光笔
        bool bg = true;         // label：是否画深色底板（bg=off 时只画带描边文字）
        int fontSize = 0;       // label：字号（物理像素；0=按屏幕缩放的默认字号）
        QString align = QStringLiteral("center"); // label：center/left/right（相对锚点 X）
    };

    explicit ScreenOverlay(QWidget *parent = nullptr);

    // 铺满整个虚拟桌面并显示（幂等）；把自身标记为「不进截图」。
    void ensureOnDesktop();
    bool excludedFromCapture() const { return m_captureExcluded; }

    void setPhysicalDesktop(const QRect &r) { m_phys = r; }
    QRect physicalDesktop() const { return m_phys; }

    // 以下坐标均为物理像素（虚拟桌面坐标）；ttlMs<=0 表示不过期
    void addCircle(const QPointF &center, double radius, const QColor &color, int width, int ttlMs);
    void addEllipse(const QPointF &center, double rx, double ry, double angle,
                    const QColor &color, int width, int ttlMs);
    void addStroke(const QVector<QPointF> &pts, const QColor &color, int width, int ttlMs, bool marker = false);
    // fontSizePx：物理像素字号，0=默认；align：center/left/right（相对锚点 X）
    void addLabel(const QPointF &anchor, const QString &text, const QColor &color, int ttlMs,
                  bool bg = true, int fontSizePx = 0, const QString &align = QStringLiteral("center"));
    void addCaption(const QString &text, int ttlMs);
    void clearAll();

    int inkCount() const { return m_inks.size(); }
    const QVector<Ink> &inks() const { return m_inks; }

    // 把批注画进任意 painter（坐标系 = 本控件的逻辑坐标）
    void paintInk(QPainter &p) const;

    // 把「物理像素截屏 + 当前批注」合成为一张图（批注层被 WDA_EXCLUDEFROMCAPTURE 排除在截图之外，
    // 所以给界面预览 / 证据图要用这里自己叠）。overlay 为空或没有笔迹时原样返回截屏。
    static QImage compositeOnto(const QImage &physicalShot, ScreenOverlay *overlay);

    static QColor parseColorName(const QString &name);

protected:
    void paintEvent(QPaintEvent *e) override;
    void showEvent(QShowEvent *e) override;

private:
    void pruneExpired();
    QPointF toWidget(const QPointF &phys) const;

    QVector<Ink> m_inks;
    QRect m_phys;
    QTimer *m_tick = nullptr;
    bool m_captureExcluded = false;
};