#include "WindowsInput.h"

#include <QByteArray>
#include <QDesktopServices>
#include <QHash>
#include <QProcess>
#include <QRect>
#include <QUrl>
#include <QVector>
#include <QtGlobal>

#include <string>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace WindowsInput {

#ifdef Q_OS_WIN
namespace {

int g_selfRid = -1; // 缓存本进程完整性 RID

QString ridLabel(int rid)
{
    if (rid < 0)
        return QStringLiteral("Unknown");
    if (rid >= 0x4000)
        return QStringLiteral("System");
    if (rid >= 0x3000)
        return QStringLiteral("High/Admin");
    if (rid >= 0x2000)
        return QStringLiteral("Medium");
    if (rid >= 0x1000)
        return QStringLiteral("Low");
    return QStringLiteral("Untrusted");
}

// 从进程句柄读 TokenIntegrityLevel 的 RID；失败返回 -1。
int integrityRidOf(HANDLE hProcess)
{
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(hProcess, TOKEN_QUERY, &hToken))
        return -1;
    DWORD needed = 0;
    GetTokenInformation(hToken, TokenIntegrityLevel, nullptr, 0, &needed);
    int rid = -1;
    if (needed > 0) {
        QByteArray buf(int(needed), '\0');
        DWORD got = 0;
        if (GetTokenInformation(hToken, TokenIntegrityLevel, buf.data(), needed, &got)) {
            const auto *tml = reinterpret_cast<const TOKEN_MANDATORY_LABEL *>(buf.constData());
            if (tml->Label.Sid) {
                const UCHAR cnt = *GetSidSubAuthorityCount(tml->Label.Sid);
                if (cnt > 0) {
                    const PDWORD sub = GetSidSubAuthority(tml->Label.Sid, DWORD(cnt - 1));
                    if (sub)
                        rid = int(*sub);
                }
            }
        }
    }
    CloseHandle(hToken);
    return rid;
}

int selfRid()
{
    if (g_selfRid < 0)
        g_selfRid = integrityRidOf(GetCurrentProcess());
    return g_selfRid;
}

// 目标窗口（点命中窗口 + 其顶层窗口）是否比本进程完整性高。
bool uipiBlockedAtImpl(int px, int py, bool hasPoint, QString *reason)
{
    int self = selfRid();
    if (self >= 0x3000) // 自己就是 High/Admin，不受 UIPI 限制
        return false;

    HWND hwnds[2] = {nullptr, nullptr};
    int n = 0;
    if (hasPoint) {
        POINT pt{px, py};
        hwnds[n] = WindowFromPoint(pt);
        if (hwnds[n])
            ++n;
    } else {
        hwnds[n] = GetForegroundWindow();
        if (hwnds[n])
            ++n;
    }
    if (n > 0) {
        HWND root = GetAncestor(hwnds[0], GA_ROOT);
        if (root && root != hwnds[0])
            hwnds[n++] = root;
    }

    const DWORD myPid = GetCurrentProcessId();
    for (int i = 0; i < n; ++i) {
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnds[i], &pid);
        if (pid == 0 || pid == myPid)
            continue;
        HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        int rid = -1;
        if (!hp) {
            const DWORD err = GetLastError();
            if (err == ERROR_ACCESS_DENIED) {
                if (reason)
                    *reason = QStringLiteral("Windows UIPI 拦截：目标窗口运行在更高完整性级别（管理员权限），"
                                             "SendInput 会被系统静默丢弃。请以管理员身份重启 VoiceChat，或手动执行这一步。");
                return true;
            }
            continue;
        }
        rid = integrityRidOf(hp);
        CloseHandle(hp);
        if (rid > self) {
            if (reason)
                *reason = QStringLiteral("Windows UIPI 拦截：目标窗口完整性级别 %1 高于本进程 %2，"
                                         "SendInput 会被系统静默丢弃。请以管理员身份重启 VoiceChat，或手动执行这一步。")
                              .arg(ridLabel(rid), ridLabel(self));
            return true;
        }
    }
    return false;
}

bool sendInputs(INPUT *items, int count, QString *error)
{
    if (count <= 0)
        return true;
    const UINT sent = SendInput(UINT(count), items, int(sizeof(INPUT)));
    if (int(sent) == count)
        return true;
    if (error) {
        const DWORD err = GetLastError();
        *error = err == ERROR_ACCESS_DENIED
                     ? QStringLiteral("SendInput 被拒绝（ERROR_ACCESS_DENIED，目标窗口权限更高）")
                     : QStringLiteral("SendInput 失败（GetLastError=%1）").arg(err);
    }
    return false;
}

void mouseAbs(INPUT *in, int px, int py, DWORD flagsExtra)
{
    const QRect v = [&]() {
        const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        const int vw = qMax(2, int(GetSystemMetrics(SM_CXVIRTUALSCREEN)));
        const int vh = qMax(2, int(GetSystemMetrics(SM_CYVIRTUALSCREEN)));
        return QRect(vx, vy, vw, vh);
    }();
    const int ax = qBound(0, int(qRound((px - v.x()) * 65535.0 / double(v.width() - 1))), 65535);
    const int ay = qBound(0, int(qRound((py - v.y()) * 65535.0 / double(v.height() - 1))), 65535);
    *in = INPUT{};
    in->type = INPUT_MOUSE;
    in->mi.dx = ax;
    in->mi.dy = ay;
    in->mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK | flagsExtra;
    in->mi.dwExtraInfo = 0x534B5944; // "SKYD" 合成事件标记（与 MiniSkydive SYNTHETIC_WIN_TAG 相同）
}

int vkFor(const QString &raw, bool inCombo, bool *ok)
{
    if (ok)
        *ok = true;
    const QString k = raw.trimmed().toLower();
    if (k.isEmpty()) {
        if (ok)
            *ok = false;
        return 0;
    }
    // Win / Super / Meta 键：无论单独按还是作为组合键修饰，都必须是 VK_LWIN(0x5B)。
    // （之前误把组合键里的 win 映射成 0x11=Ctrl，导致 hotkey win+r 变成 ctrl+r）
    if (k == QLatin1String("win") || k == QLatin1String("super") || k == QLatin1String("meta"))
        return 0x5B;
    if (k == QLatin1String("cmd") || k == QLatin1String("command"))
        return inCombo ? 0x11 : 0x5B;
    if (k == QLatin1String("ctrl") || k == QLatin1String("control"))
        return 0x11;
    if (k == QLatin1String("shift"))
        return 0x10;
    if (k == QLatin1String("alt") || k == QLatin1String("opt"))
        return 0x12;
    if (k == QLatin1String("enter") || k == QLatin1String("return"))
        return 0x0D;
    if (k == QLatin1String("esc") || k == QLatin1String("escape"))
        return 0x1B;
    if (k == QLatin1String("tab"))
        return 0x09;
    if (k == QLatin1String("space"))
        return 0x20;
    if (k == QLatin1String("backspace") || k == QLatin1String("bksp"))
        return 0x08;
    if (k == QLatin1String("delete") || k == QLatin1String("del"))
        return 0x2E;
    if (k == QLatin1String("insert"))
        return 0x2D;
    if (k == QLatin1String("home"))
        return 0x24;
    if (k == QLatin1String("end"))
        return 0x23;
    if (k == QLatin1String("pageup") || k == QLatin1String("pgup"))
        return 0x21;
    if (k == QLatin1String("pagedown") || k == QLatin1String("pgdn"))
        return 0x22;
    if (k == QLatin1String("up") || k == QLatin1String("arrowup"))
        return 0x26;
    if (k == QLatin1String("down") || k == QLatin1String("arrowdown"))
        return 0x28;
    if (k == QLatin1String("left") || k == QLatin1String("arrowleft"))
        return 0x25;
    if (k == QLatin1String("right") || k == QLatin1String("arrowright"))
        return 0x27;
    if (k == QLatin1String("printscreen"))
        return 0x2C;
    if (k.size() >= 2 && k[0] == QLatin1Char('f')) {
        bool numOk = false;
        const int fn = k.mid(1).toInt(&numOk);
        if (numOk && fn >= 1 && fn <= 12)
            return 0x70 + (fn - 1);
    }
    if (k.size() == 1) {
        const QChar c = k.at(0);
        if (c >= QLatin1Char('a') && c <= QLatin1Char('z'))
            return c.toUpper().unicode();
        if (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
            return c.unicode();
        if (c == QLatin1Char(';'))
            return 0xBA;
        if (c == QLatin1Char('=') || c == QLatin1Char('+'))
            return 0xBB;
        if (c == QLatin1Char(','))
            return 0xBC;
        if (c == QLatin1Char('-'))
            return 0xBD;
        if (c == QLatin1Char('.'))
            return 0xBE;
        if (c == QLatin1Char('/'))
            return 0xBF;
        if (c == QLatin1Char('`'))
            return 0xC0;
        if (c == QLatin1Char('['))
            return 0xDB;
        if (c == QLatin1Char('\\'))
            return 0xDC;
        if (c == QLatin1Char(']'))
            return 0xDD;
        if (c == QLatin1Char('\''))
            return 0xDE;
    }
    if (ok)
        *ok = false;
    return 0;
}

bool isExtendedVk(int vk)
{
    switch (vk) {
    case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27: case 0x28:
    case 0x2D: case 0x2E: case 0x5B: case 0x5C: case 0x5D:
        return true;
    default:
        return false;
    }
}

INPUT vkInput(int vk, bool up)
{
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = WORD(vk);
    DWORD flags = up ? KEYEVENTF_KEYUP : 0;
    if (isExtendedVk(vk))
        flags |= KEYEVENTF_EXTENDEDKEY;
    in.ki.dwFlags = flags;
    in.ki.dwExtraInfo = 0x534B5944;
    return in;
}

// 常用 App 别名 → 可执行名（摘自 MiniSkydive WINDOWS_APP_ALIASES 的子集）
QString mapAppAlias(const QString &raw)
{
    static const QHash<QString, QString> alias{
        {QStringLiteral("记事本"), QStringLiteral("notepad.exe")},
        {QStringLiteral("notepad"), QStringLiteral("notepad.exe")},
        {QStringLiteral("计算器"), QStringLiteral("calc.exe")},
        {QStringLiteral("calculator"), QStringLiteral("calc.exe")},
        {QStringLiteral("calc"), QStringLiteral("calc.exe")},
        {QStringLiteral("画图"), QStringLiteral("mspaint.exe")},
        {QStringLiteral("paint"), QStringLiteral("mspaint.exe")},
        {QStringLiteral("mspaint"), QStringLiteral("mspaint.exe")},
        {QStringLiteral("资源管理器"), QStringLiteral("explorer.exe")},
        {QStringLiteral("explorer"), QStringLiteral("explorer.exe")},
        {QStringLiteral("cmd"), QStringLiteral("cmd.exe")},
        {QStringLiteral("powershell"), QStringLiteral("powershell.exe")},
        {QStringLiteral("终端"), QStringLiteral("wt.exe")},
        {QStringLiteral("terminal"), QStringLiteral("wt.exe")},
        {QStringLiteral("设置"), QStringLiteral("ms-settings:")},
        {QStringLiteral("settings"), QStringLiteral("ms-settings:")},
    };
    const auto it = alias.constFind(raw.trimmed().toLower());
    return it == alias.constEnd() ? raw.trimmed() : it.value();
}

} // namespace
#endif // Q_OS_WIN

int keyCodeForToken(const QString &token, bool inCombo)
{
#ifdef Q_OS_WIN
    bool ok = false;
    const int vk = vkFor(token, inCombo, &ok);
    return ok ? vk : 0;
#else
    Q_UNUSED(token);
    Q_UNUSED(inCombo);
    return 0;
#endif
}

bool uipiBlockedAt(int px, int py, QString *reason)
{
#ifdef Q_OS_WIN
    return uipiBlockedAtImpl(px, py, true, reason);
#else
    Q_UNUSED(px);
    Q_UNUSED(py);
    Q_UNUSED(reason);
    return false;
#endif
}

QString selfIntegrityLabel()
{
#ifdef Q_OS_WIN
    return ridLabel(selfRid());
#else
    return QStringLiteral("N/A");
#endif
}

Outcome moveTo(int px, int py)
{
#ifdef Q_OS_WIN
    INPUT in{};
    mouseAbs(&in, px, py, 0);
    Outcome o;
    o.ok = sendInputs(&in, 1, &o.error);
    o.detail = QStringLiteral("move (%1,%2)").arg(px).arg(py);
    return o;
#else
    Q_UNUSED(px);
    Q_UNUSED(py);
    return {false, QStringLiteral("只支持 Windows"), {}};
#endif
}

Outcome click(int px, int py, const QString &button, int count)
{
#ifdef Q_OS_WIN
    Outcome o;
    QString why;
    if (uipiBlockedAtImpl(px, py, true, &why)) {
        o.ok = false;
        o.error = why;
        return o;
    }
    QString err;
    INPUT mv{};
    mouseAbs(&mv, px, py, 0);
    if (!sendInputs(&mv, 1, &err)) {
        o.ok = false;
        o.error = err;
        return o;
    }
    Sleep(12);

    DWORD down = MOUSEEVENTF_LEFTDOWN;
    DWORD up = MOUSEEVENTF_LEFTUP;
    const QString b = button.trimmed().toLower();
    if (b == QLatin1String("right")) {
        down = MOUSEEVENTF_RIGHTDOWN;
        up = MOUSEEVENTF_RIGHTUP;
    } else if (b == QLatin1String("middle")) {
        down = MOUSEEVENTF_MIDDLEDOWN;
        up = MOUSEEVENTF_MIDDLEUP;
    }

    const int n = qBound(1, count, 3);
    for (int i = 0; i < n; ++i) {
        INPUT pair[2];
        pair[0] = INPUT{};
        pair[1] = INPUT{};
        pair[0].type = INPUT_MOUSE;
        pair[0].mi.dwFlags = down;
        pair[0].mi.dwExtraInfo = 0x534B5944;
        pair[1].type = INPUT_MOUSE;
        pair[1].mi.dwFlags = up;
        pair[1].mi.dwExtraInfo = 0x534B5944;
        if (!sendInputs(pair, 2, &err)) {
            o.ok = false;
            o.error = err;
            return o;
        }
        if (i + 1 < n)
            Sleep(35); // 双击间隔（对应 MiniSkydive time.sleep(0.035)）
    }
    o.detail = QStringLiteral("%1%2 (%3,%4)")
                   .arg(b == QLatin1String("left") ? QStringLiteral("click") : (b + QStringLiteral("_click")),
                        n > 1 ? QStringLiteral("×%1").arg(n) : QString(), QString::number(px), QString::number(py));
    return o;
#else
    Q_UNUSED(px);
    Q_UNUSED(py);
    Q_UNUSED(button);
    Q_UNUSED(count);
    return {false, QStringLiteral("只支持 Windows"), {}};
#endif
}

Outcome drag(int x1, int y1, int x2, int y2)
{
#ifdef Q_OS_WIN
    Outcome o;
    QString why;
    if (uipiBlockedAtImpl(x1, y1, true, &why)) {
        o.ok = false;
        o.error = why;
        return o;
    }
    QString err;
    INPUT mv{};
    mouseAbs(&mv, x1, y1, 0);
    if (!sendInputs(&mv, 1, &err)) {
        o.ok = false;
        o.error = err;
        return o;
    }
    Sleep(15);
    INPUT dn{};
    dn.type = INPUT_MOUSE;
    dn.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    dn.mi.dwExtraInfo = 0x534B5944;
    if (!sendInputs(&dn, 1, &err)) {
        o.ok = false;
        o.error = err;
        return o;
    }

    bool failed = false;
    QString failErr;
    const int steps = 14;
    for (int i = 1; i <= steps; ++i) {
        const double t = double(i) / double(steps);
        const int ix = int(qRound(x1 + (x2 - x1) * t));
        const int iy = int(qRound(y1 + (y2 - y1) * t));
        mouseAbs(&mv, ix, iy, 0);
        if (!sendInputs(&mv, 1, &err)) {
            failed = true; // 移动失败也要继续走到抬起左键，避免把鼠标留在按下状态
            failErr = err;
            break;
        }
        Sleep(10);
    }
    INPUT up{};
    up.type = INPUT_MOUSE;
    up.mi.dwFlags = MOUSEEVENTF_LEFTUP;
    up.mi.dwExtraInfo = 0x534B5944;
    if (!sendInputs(&up, 1, &err) && !failed) {
        failed = true;
        failErr = err;
    }
    if (failed) {
        o.ok = false;
        o.error = failErr;
        return o;
    }
    o.detail = QStringLiteral("drag (%1,%2)→(%3,%4)").arg(x1).arg(y1).arg(x2).arg(y2);
    return o;
#else
    Q_UNUSED(x1);
    Q_UNUSED(y1);
    Q_UNUSED(x2);
    Q_UNUSED(y2);
    return {false, QStringLiteral("只支持 Windows"), {}};
#endif
}

Outcome scroll(int px, int py, int dx, int dy)
{
#ifdef Q_OS_WIN
    Outcome o;
    QString why;
    if (uipiBlockedAtImpl(px, py, true, &why)) {
        o.ok = false;
        o.error = why;
        return o;
    }
    QString err;
    INPUT mv{};
    mouseAbs(&mv, px, py, 0);
    if (!sendInputs(&mv, 1, &err)) {
        o.ok = false;
        o.error = err;
        return o;
    }
    Sleep(12);

    // 像素 → 滚轮格数：<=20 按 1:1，否则约 60px 一格，单次最多 20 格（同 MiniSkydive）
    auto ticks = [](int pixels) {
        const int n = qAbs(pixels);
        if (n == 0)
            return 0;
        return qBound(1, n <= 20 ? n : n / 60, 20);
    };
    const int wdy = dy == 0 ? 0 : ticks(dy);
    const int wdx = dx == 0 ? 0 : ticks(dx);
    QVector<INPUT> evs;
    if (wdy != 0) {
        INPUT w{};
        w.type = INPUT_MOUSE;
        w.mi.dwFlags = MOUSEEVENTF_WHEEL;
        // 协议约定 DY>0 向下滚；Windows 滚轮正值 = 向上
        w.mi.mouseData = DWORD(int((dy > 0 ? -wdy : wdy) * 120));
        w.mi.dwExtraInfo = 0x534B5944;
        evs.append(w);
    }
    if (wdx != 0) {
        INPUT w{};
        w.type = INPUT_MOUSE;
        w.mi.dwFlags = MOUSEEVENTF_HWHEEL;
        w.mi.mouseData = DWORD(int((wdx > 0 ? wdx : -wdx) * 120));
        w.mi.dwExtraInfo = 0x534B5944;
        evs.append(w);
    }
    if (!evs.isEmpty()) {
        if (!sendInputs(evs.data(), evs.size(), &err)) {
            o.ok = false;
            o.error = err;
            return o;
        }
    }
    o.detail = QStringLiteral("scroll (%1,%2) dx=%3 dy=%4").arg(px).arg(py).arg(dx).arg(dy);
    return o;
#else
    Q_UNUSED(px);
    Q_UNUSED(py);
    Q_UNUSED(dx);
    Q_UNUSED(dy);
    return {false, QStringLiteral("只支持 Windows"), {}};
#endif
}

Outcome typeText(const QString &text)
{
#ifdef Q_OS_WIN
    Outcome o;
    QString why;
    if (uipiBlockedAtImpl(0, 0, false, &why)) {
        o.ok = false;
        o.error = why;
        return o;
    }
    if (text.isEmpty()) {
        o.detail = QStringLiteral("type (空)");
        return o;
    }
    // 逐字符 KEYEVENTF_UNICODE（UTF-16 code unit，中文/emoji 代理对直接可用）
    QVector<INPUT> evs;
    evs.reserve(text.size() * 2);
    auto addVk = [&evs](int vk) {
        evs.append(vkInput(vk, false));
        evs.append(vkInput(vk, true));
    };
    for (const QChar ch : text) {
        const ushort u = ch.unicode();
        if (u == '\r')
            continue;
        if (u == '\n') {
            addVk(0x0D);
            continue;
        }
        if (u == '\t') {
            addVk(0x09);
            continue;
        }
        INPUT down{};
        down.type = INPUT_KEYBOARD;
        down.ki.wVk = 0;
        down.ki.wScan = u;
        down.ki.dwFlags = KEYEVENTF_UNICODE;
        down.ki.dwExtraInfo = 0x534B5944;
        INPUT up = down;
        up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        evs.append(down);
        evs.append(up);
    }
    QString err;
    // 每批最多 64 个事件，避免超过 UIPI 输入队列（同 MiniSkydive 的分批）
    for (int i = 0; i < evs.size(); i += 64) {
        const int n = qMin(64, int(evs.size()) - i);
        if (!sendInputs(evs.data() + i, n, &err)) {
            o.ok = false;
            o.error = err;
            return o;
        }
        if (i + 64 < evs.size())
            Sleep(8);
    }
    o.detail = QStringLiteral("type %1 字符").arg(text.size());
    return o;
#else
    Q_UNUSED(text);
    return {false, QStringLiteral("只支持 Windows"), {}};
#endif
}

Outcome pressKeys(const QStringList &keys)
{
#ifdef Q_OS_WIN
    Outcome o;
    QString why;
    if (uipiBlockedAtImpl(0, 0, false, &why)) {
        o.ok = false;
        o.error = why;
        return o;
    }
    QStringList raw;
    for (const QString &k : keys) {
        for (const QString &p : k.split(QLatin1Char('+'), Qt::SkipEmptyParts))
            raw.append(p.trimmed());
    }
    if (raw.isEmpty()) {
        o.ok = true;
        return o;
    }
    const bool inCombo = raw.size() >= 2;
    QVector<int> vks;
    QStringList unknown;
    for (const QString &k : raw) {
        bool ok = false;
        const int vk = vkFor(k, inCombo, &ok);
        if (ok && vk)
            vks.append(vk);
        else
            unknown.append(k);
    }
    if (vks.isEmpty()) {
        // 单 token 且不是已知键名：按文本输入（对应 MiniSkydive 的兜底）
        if (raw.size() == 1)
            return typeText(raw.first());
        o.ok = false;
        o.error = QStringLiteral("无法识别的按键：%1").arg(raw.join(QLatin1Char('+')));
        return o;
    }
    if (inCombo && !unknown.isEmpty()) {
        // 组合键里有不认识的键名：明确报错，不静默丢掉那个 token 把 hotkey 降级成别的组合键
        o.ok = false;
        o.error = QStringLiteral("无法识别的按键：%1（组合键 %2）").arg(unknown.join(QLatin1Char('+')), raw.join(QLatin1Char('+')));
        return o;
    }
    QString err;
    QVector<int> pressed;
    bool failed = false;
    for (int vk : vks) {
        INPUT in = vkInput(vk, false);
        if (!sendInputs(&in, 1, &err)) {
            failed = true;
            break;
        }
        pressed.append(vk);
        Sleep(6);
    }
    for (int i = pressed.size() - 1; i >= 0; --i) {
        INPUT up = vkInput(pressed.at(i), true);
        sendInputs(&up, 1, &err);
    }
    if (failed) {
        o.ok = false;
        o.error = err;
        return o;
    }
    o.detail = QStringLiteral("press %1").arg(raw.join(QLatin1Char('+')));
    return o;
#else
    Q_UNUSED(keys);
    return {false, QStringLiteral("只支持 Windows"), {}};
#endif
}

Outcome openApp(const QString &name)
{
#ifdef Q_OS_WIN
    Outcome o;
    const QString cleaned = name.trimmed();
    if (cleaned.isEmpty()) {
        o.ok = false;
        o.error = QStringLiteral("open_app 需要应用名");
        return o;
    }
    static const QString bad = QStringLiteral("&|<>^;`\r\n");
    for (const QChar c : cleaned) {
        if (bad.contains(c)) {
            o.ok = false;
            o.error = QStringLiteral("open_app 名称含非法字符");
            return o;
        }
    }
    const QString mapped = mapAppAlias(cleaned);
    const std::wstring w = mapped.toStdWString();
    const HINSTANCE h = ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<qintptr>(h) > 32) {
        o.detail = QStringLiteral("open_app %1").arg(mapped);
        return o;
    }
    // 兜底：cmd start
    if (QProcess::startDetached(QStringLiteral("cmd"), {QStringLiteral("/c"), QStringLiteral("start"), QString(),
                                                         cleaned})) {
        o.detail = QStringLiteral("open_app %1 (cmd start)").arg(cleaned);
        return o;
    }
    o.ok = false;
    o.error = QStringLiteral("无法打开应用：%1").arg(cleaned);
    return o;
#else
    Q_UNUSED(name);
    return {false, QStringLiteral("只支持 Windows"), {}};
#endif
}

Outcome openUrl(const QString &url)
{
    QString u = url.trimmed();
    if (u.isEmpty()) {
        return {false, QStringLiteral("open_url 需要地址"), {}};
    }
    if (!u.contains(QLatin1String("://")) && !u.startsWith(QLatin1String("mailto:")))
        u = QStringLiteral("https://") + u;
#ifdef Q_OS_WIN
    const std::wstring w = u.toStdWString();
    const HINSTANCE h = ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<qintptr>(h) > 32)
        return {true, {}, QStringLiteral("open_url %1").arg(u)};
#endif
    const bool ok = QDesktopServices::openUrl(QUrl(u));
    return {ok, ok ? QString() : QStringLiteral("打开 URL 失败"), QStringLiteral("open_url %1").arg(u)};
}

} // namespace WindowsInput