#pragma once

#include <QString>
#include <QStringList>

// Win32 输入注入（参考 MiniSkydive windows_executor.py 的 WindowsExecutor）：
//  - 64 位安全的 SendInput，鼠标坐标走「虚拟桌面 0..65535」绝对坐标（multi-monitor）
//  - 文本用 KEYEVENTF_UNICODE 直接注入 UTF-16（中文/CJK 可用）
//  - 调用前先做 UIPI 检测：目标窗口完整性级别高于本进程时 SendInput 会被静默丢弃，
//    这里提前返回 blocked 原因（对应 MiniSkydive check_windows_uipi_target）
//  - openApp / openUrl 走 ShellExecuteW
//
// 所有 px/py 都是物理像素（与 ScreenCapture 的虚拟桌面坐标一致）。
namespace WindowsInput {

struct Outcome {
    bool ok = true;
    QString error;
    QString detail; // 成功时的补充说明（如映射后的像素坐标）
};

// 目标点（或当前前台窗口）是否会被 UIPI 拦下。blocked=false 表示可以注入。
bool uipiBlockedAt(int px, int py, QString *reason = nullptr);
// 当前进程的完整性级别文字（Low / Medium / High…），诊断用。
QString selfIntegrityLabel();

Outcome moveTo(int px, int py);
Outcome click(int px, int py, const QString &button = QStringLiteral("left"), int count = 1);
Outcome drag(int x1, int y1, int x2, int y2);
// dx/dy 单位是「像素」，约定与 MiniSkydive 一致：dy>0 向下滚，dx>0 向右。
Outcome scroll(int px, int py, int dx, int dy);
Outcome typeText(const QString &text);
Outcome pressKeys(const QStringList &keys); // ["ctrl","s"] / ["enter"]
// 自检/诊断用：把 DSL 键名映射成 Win32 虚拟键码（0 表示不认识）。inCombo=true 表示它出现在组合键里。
int keyCodeForToken(const QString &token, bool inCombo);
Outcome openApp(const QString &name);
Outcome openUrl(const QString &url);

} // namespace WindowsInput