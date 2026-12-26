#pragma once

#include <QList>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVector>

// 动作 DSL（参考 MiniSkydive src/skydive_agent/actions/parser.py 的命令集）。
// 坐标/半径/字号都与「本步发送给模型的截图」像素一致（如 1280×720），由 ComputerUseLoop 按模型截图尺寸
// 映射到物理桌面；不再使用 0..1000 归一化网格（避免两位小数级量化误差，且模型对像素坐标更稳）。
struct ActionCommand {
    QString verb;
    double x = 0, y = 0;
    double x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    double cx = 0, cy = 0, r = 0, rx = 0, ry = 0, angle = 0;
    double ms = 0;
    double dx = 0, dy = 0;
    QString text;                 // say / done / escalate / type / open_app / open_url / label / caption
    QString button = QStringLiteral("left");
    int count = 1;
    QStringList keys;             // press / hotkey
    QVector<QPointF> points;      // pen / marker / line / underline
    QString color;                // overlay color name
    int width = 5;
    int ttlMs = 60000; // 批注默认停留 60s：真实视觉模型单步可能思考 10~25s，太短会在任务中途消失；任务结束由 loop 延迟 2s 统一清理
    // label 样式选项（参考 MiniSkydive label ... [bg=on|off]）：背景底板、字号（模型截图像素，0=自动）、对齐
    bool bg = true;
    int fontSize = 0;             // <=0 用默认字号；10..96 与模型截图像素一致
    QString align = QStringLiteral("center"); // center / left / right（相对锚点 X）
    QString raw;
    QString error;
    bool valid = false;

    bool isOverlay() const;   // circle/ellipse/pen/marker/label/caption/clear
    bool isTerminal() const;  // done / escalate
    bool isInput() const;     // 会触碰鼠标键盘/打开程序的动词
    QString describe() const;
};

namespace ActionDsl {

// 解析一行命令；失败返回 false 并填 cmd->error。
bool parseLine(const QString &rawLine, ActionCommand *out);
// 解析整段文本（逐行）。
QList<ActionCommand> parseBlock(const QString &text);
// 内置的给模型的 DSL 系统提示。
QString promptText();

} // namespace ActionDsl