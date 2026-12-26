#include "CuSelfTest.h"

#include "ActionDsl.h"
#include "ComputerUseLoop.h"
#include "HudWindow.h"
#include "MainWindow.h"
#include "ScreenCapture.h"
#include "ScreenOverlay.h"
#include "WindowsInput.h"

#include <QApplication>
#include <QCheckBox>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QTextBrowser>
#include <QTextStream>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QWidget>

#include <cmath>
#include <functional>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

struct Check {
    QString name;
    bool ok = false;
    QString detail;
};

bool waitMs(int ms)
{
    QEventLoop l;
    QTimer::singleShot(ms, &l, &QEventLoop::quit);
    l.exec();
    return true;
}

bool waitUntil(const std::function<bool()> &cond, int timeoutMs)
{
    QElapsedTimer t;
    t.start();
    while (!cond() && t.elapsed() < timeoutMs)
        waitMs(25);
    return cond();
}

int countFiles(const QString &dirPath, const QString &filter)
{
    return QDir(dirPath).entryList(QStringList{filter}, QDir::Files).size();
}

int countLines(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return 0;
    int n = 0;
    while (!f.atEnd()) {
        if (!f.readLine().trimmed().isEmpty())
            ++n;
    }
    return n;
}

QString readAllText(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll());
}

// 自测用沙箱窗口：一个置顶窗口 + 一个大按钮 + 点击计数
class SandboxWindow : public QWidget
{
public:
    explicit SandboxWindow(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setWindowTitle(QStringLiteral("VoiceChat computer-use selftest target"));
        setStyleSheet(QStringLiteral("QWidget{background:#0f172a;color:#e2e8f0;}"));
        setGeometry(60, 60, 760, 460);
        auto *lay = new QVBoxLayout(this);
        lay->setContentsMargins(24, 24, 24, 24);
        lay->setSpacing(14);
        auto *title = new QLabel(QStringLiteral("VoiceChat · computer-use 自测目标窗口"), this);
        {
            QFont f = title->font();
            f.setPointSize(16);
            f.setBold(true);
            title->setFont(f);
        }
        lay->addWidget(title);
        auto *hint = new QLabel(QStringLiteral("loop 会先 circle 圈住下面的按钮，再用 SendInput 真的点它一次。"), this);
        hint->setStyleSheet(QStringLiteral("color:#94a3b8;"));
        lay->addWidget(hint);
        m_btn = new QPushButton(QStringLiteral("目标按钮 · Target"), this);
        m_btn->setMinimumHeight(140);
        m_btn->setStyleSheet(QStringLiteral(
            "QPushButton{background:#2563eb;color:#fff;border:none;border-radius:14px;font-size:22px;font-weight:700;}"
            "QPushButton:hover{background:#1d4ed8;}"));
        m_btn->setFocusPolicy(Qt::StrongFocus);
        lay->addWidget(m_btn, 1);
        m_count = new QLabel(QStringLiteral("clicked = 0"), this);
        m_count->setStyleSheet(QStringLiteral("color:#22c55e;font-family:Consolas;font-size:15px;"));
        lay->addWidget(m_count);
        // 键盘注入目标：真正接收 type / hotkey / press 的输入框
        m_edit = new QLineEdit(this);
        m_edit->setObjectName(QStringLiteral("sandboxEdit"));
        m_edit->setPlaceholderText(QStringLiteral("自测输入框：click 聚焦后，type / hotkey ctrl+a / backspace 会打到这里"));
        m_edit->setMinimumHeight(38);
        m_edit->setStyleSheet(QStringLiteral(
            "QLineEdit{background:#1e293b;color:#f8fafc;border:1px solid #334155;border-radius:8px;"
            "padding:6px 10px;font-size:15px;}"
            "QLineEdit:focus{border:1px solid #818cf8;}"));
        lay->addWidget(m_edit);
        connect(m_btn, &QPushButton::clicked, this, [this]() {
            ++clicks;
            m_count->setText(QStringLiteral("clicked = %1").arg(clicks));
        });
    }

    void showOnTop()
    {
        setWindowFlags(windowFlags() | Qt::WindowStaysOnTopHint);
        show();
        raise();
        activateWindow();
    }

    // 重新把沙箱窗口顶到最前并设为前台窗口。
    // 自检期间用户可能在别的窗口里点来点去（实测：用户用聊天软件时，焦点被抢走会让下一次点击的首击被系统吞掉，
    // 表现为 drag 选不中字 / click 不触发 clicked）。每个要真实点鼠标的用例开始前调用一次。
    void bringToFront()
    {
#ifdef Q_OS_WIN
        HWND hwnd = reinterpret_cast<HWND>(winId());
        if (!IsWindowVisible(hwnd))
            show(); // 不调用 setWindowFlags()/Qt show()：那会让 Qt 重建窗口并可能把窗口挪到别处（实测坐标漂到屏外）
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        if (GetForegroundWindow() != hwnd) {
            // 轻敲一下 Alt 让本进程获得「最近输入」，解除 Windows 的前台锁限制，再抢回前台
            keybd_event(VK_MENU, 0, 0, 0);
            keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
            SetForegroundWindow(hwnd);
            BringWindowToTop(hwnd);
        }
        SetActiveWindow(hwnd);
#else
        show();
#endif
        raise();
        activateWindow();
    }

    // 目标按钮中心的物理像素坐标（GetWindowRect 在 Per-Monitor V2 下就是物理像素）
    QPoint buttonCenterPhysical() const
    {
#ifdef Q_OS_WIN
        HWND bh = reinterpret_cast<HWND>(m_btn->winId());
        RECT rc{};
        GetWindowRect(bh, &rc);
        return QPoint((rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2);
#else
        return m_btn->mapToGlobal(m_btn->rect().center());
#endif
    }

    QPoint editCenterPhysical() const
    {
#ifdef Q_OS_WIN
        HWND eh = reinterpret_cast<HWND>(m_edit->winId());
        RECT rc{};
        GetWindowRect(eh, &rc);
        return QPoint((rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2);
#else
        return m_edit->mapToGlobal(m_edit->rect().center());
#endif
    }

    QRect editRectPhysical() const
    {
#ifdef Q_OS_WIN
        HWND eh = reinterpret_cast<HWND>(m_edit->winId());
        RECT rc{};
        GetWindowRect(eh, &rc);
        return QRect(rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top);
#else
        return QRect(m_edit->mapToGlobal(QPoint(0, 0)), m_edit->size());
#endif
    }

    void setEditText(const QString &text)
    {
        if (m_edit) {
            m_edit->clearFocus();
            m_edit->setText(text);
            m_edit->deselect();
        }
    }
    void focusEdit()
    {
        if (m_edit)
            m_edit->setFocus(Qt::MouseFocusReason);
    }
    void clearEditText() { setEditText(QString()); }
    QString editText() const { return m_edit ? m_edit->text() : QString(); }
    QString editSelectedText() const { return m_edit ? m_edit->selectedText() : QString(); }

    int clicks = 0;

private:
    QPushButton *m_btn = nullptr;
    QLabel *m_count = nullptr;
    QLineEdit *m_edit = nullptr;
};

// 把当前屏幕 + 批注层合成为一张证据图（批注层被 WDA_EXCLUDEFROMCAPTURE 排除在截图外，所以要自己叠）
void saveCompositeShot(ScreenOverlay &overlay, const QString &path)
{
    const QImage now = ScreenCapture::grabPhysicalDesktop();
    if (now.isNull())
        return;
    ScreenOverlay::compositeOnto(now, &overlay).save(path);
}

} // namespace

// ============================================================================
// --cu-selftest：离线端到端自检（mock 模型回复，但走真实的 loop / 解析 / SendInput / 批注 / 会话存储）
// ============================================================================
int runComputerUseSelfTest(const QStringList &args)
{
    QTextStream out(stdout);
    ScreenCapture::enableDpiAwareness();

    const QRect phys = ScreenCapture::physicalDesktopRect();
    out << "[cu-selftest] physical desktop: " << phys.x() << "," << phys.y() << " " << phys.width() << "x"
        << phys.height() << " | self integrity: " << WindowsInput::selfIntegrityLabel() << "\n";
    out.flush();

    // ---- 证据目录：默认 <exe>/../evindence/e2e ----
    QString evDir = QDir(QCoreApplication::applicationDirPath())
                        .absoluteFilePath(QStringLiteral("../evindence/e2e"));
    const int ei = args.indexOf(QStringLiteral("--cu-evidence"));
    if (ei >= 0 && ei + 1 < args.size())
        evDir = args.at(ei + 1);
    evDir = QDir(evDir).absolutePath();
    QDir().mkpath(evDir);
    out << "[cu-selftest] evidence dir: " << evDir << "\n";

    QVector<Check> checks;
    auto addCheck = [&](const QString &name, bool ok, const QString &detail) {
        checks.append({name, ok, detail});
        out << "  [" << (ok ? "PASS" : "FAIL") << "] " << name << (detail.isEmpty() ? QString() : QStringLiteral(" — ") + detail)
            << "\n";
        out.flush();
    };

    // ================= 0. DSL 解析单元自检 =================
    out << "[cu-selftest] DSL 解析\n";
    {
        ActionCommand c;
        bool ok = ActionDsl::parseLine(QStringLiteral("click 100 200"), &c) && c.verb == QLatin1String("click") &&
                  qFuzzyCompare(c.x, 100.0) && qFuzzyCompare(c.y, 200.0) && c.button == QLatin1String("left");
        addCheck(QStringLiteral("dsl.click"), ok, c.describe());

        ok = ActionDsl::parseLine(QStringLiteral("click 100 200 right"), &c) && c.button == QLatin1String("right");
        addCheck(QStringLiteral("dsl.click.right"), ok, c.describe());

        ok = ActionDsl::parseLine(QStringLiteral("double_click 300 400"), &c) && c.verb == QLatin1String("click") && c.count == 2;
        addCheck(QStringLiteral("dsl.double_click"), ok, c.describe());

        ok = ActionDsl::parseLine(QStringLiteral("drag 10 20 30 40"), &c) && qFuzzyCompare(c.x2, 30.0) && qFuzzyCompare(c.y2, 40.0);
        addCheck(QStringLiteral("dsl.drag"), ok, c.describe());

        ok = ActionDsl::parseLine(QStringLiteral("scroll 500 500 0 600"), &c) && qFuzzyCompare(c.dy, 600.0);
        addCheck(QStringLiteral("dsl.scroll"), ok, c.describe());

        ok = ActionDsl::parseLine(QStringLiteral("circle 500 500 40 color=green width=7 ttl=3000"), &c) &&
             c.verb == QLatin1String("circle") && qFuzzyCompare(c.r, 40.0) && c.color == QLatin1String("green") &&
             c.width == 7 && c.ttlMs == 3000;
        addCheck(QStringLiteral("dsl.circle.options"), ok, c.describe());

        ok = ActionDsl::parseLine(QStringLiteral("ellipse 500 500 100 50 30 color=blue"), &c) &&
             qFuzzyCompare(c.rx, 100.0) && qFuzzyCompare(c.ry, 50.0) && qFuzzyCompare(c.angle, 30.0) &&
             c.color == QLatin1String("blue");
        addCheck(QStringLiteral("dsl.ellipse"), ok, c.describe());

        ok = ActionDsl::parseLine(QStringLiteral("pen 100 100 200 200 300 150 color=red"), &c) && c.points.size() == 3 &&
             c.color == QLatin1String("red");
        addCheck(QStringLiteral("dsl.pen"), ok, c.describe());

        ok = ActionDsl::parseLine(QStringLiteral("label 590 345 \u201C已点击\u201D color=yellow size=24"), &c) &&
             c.text == QStringLiteral("已点击") && c.fontSize == 24; // 视觉模型输出的中文弯引号也要能解析
        addCheck(QStringLiteral("dsl.label.curly_quotes"), ok, c.text);

        ok = ActionDsl::parseLine(QStringLiteral("label 500 400 \"已点击\" color=white"), &c) && c.text == QStringLiteral("已点击");
        addCheck(QStringLiteral("dsl.label"), ok, c.describe());

        ok = ActionDsl::parseLine(QStringLiteral("label 500 400 \"很长的一段批注文字\" color=yellow bg=off size=24 align=left"),
                                  &c) &&
             c.verb == QLatin1String("label") && !c.bg && c.fontSize == 24 && c.align == QLatin1String("left") &&
             c.color == QLatin1String("yellow");
        addCheck(QStringLiteral("dsl.label.options"), ok, c.describe());

        ok = ActionDsl::parseLine(QStringLiteral("marker 100 100 300 100 color=amber width=22"), &c) &&
             c.verb == QLatin1String("marker") && c.points.size() == 2 && c.width == 22 &&
             c.color == QLatin1String("amber");
        addCheck(QStringLiteral("dsl.marker.options"), ok, c.describe());

        ok = ActionDsl::parseLine(QStringLiteral("underline 100 120 320 120 color=yellow width=4"), &c) &&
             c.verb == QLatin1String("pen") && c.points.size() == 2 && c.width == 4 &&
             c.color == QLatin1String("yellow");
        addCheck(QStringLiteral("dsl.underline.alias"), ok, c.describe());

        ok = ActionDsl::parseLine(QStringLiteral("type \"你好 world\""), &c) && c.text == QStringLiteral("你好 world");
        addCheck(QStringLiteral("dsl.type"), ok, c.describe());

        ok = ActionDsl::parseLine(QStringLiteral("hotkey ctrl+shift+esc"), &c) && c.keys.size() == 3 && c.keys.at(0) == QLatin1String("ctrl");
        addCheck(QStringLiteral("dsl.hotkey"), ok, c.describe());

        ok = ActionDsl::parseLine(QStringLiteral("done \"完成\""), &c) && c.isTerminal() && c.text == QStringLiteral("完成");
        addCheck(QStringLiteral("dsl.done"), ok, c.describe());

        ok = ActionDsl::parseLine(QStringLiteral("say \"hello 你好\""), &c) && c.text == QStringLiteral("hello 你好");
        addCheck(QStringLiteral("dsl.say"), ok, c.describe());

        ok = !ActionDsl::parseLine(QStringLiteral("frobnicate 1 2"), &c) && !c.error.isEmpty();
        addCheck(QStringLiteral("dsl.invalid"), ok, c.error);

        ok = !ActionDsl::parseLine(QStringLiteral("# 注释行"), &c);
        addCheck(QStringLiteral("dsl.comment"), ok, c.error);
    }

    // ================= 1. 沙箱目标窗口 =================
    SandboxWindow win;
    win.showOnTop();
    waitMs(700); // 等窗口画出来

    const QPoint cphys = win.buttonCenterPhysical();
    const int cx = cphys.x();
    const int cy = cphys.y();
    // 模型坐标 = 送给模型的缩放截图（长边 ≤1280）上的精确像素，与 MiniSkydive coord_space="pixel" 一致
    const QSize modelSz = ScreenCapture::modelFrameSize(phys.size());
    auto toModelX = [&](int px) {
        return int(qRound((px - phys.x()) * double(qMax(1, modelSz.width() - 1)) / qMax(1, phys.width() - 1)));
    };
    auto toModelY = [&](int py) {
        return int(qRound((py - phys.y()) * double(qMax(1, modelSz.height() - 1)) / qMax(1, phys.height() - 1)));
    };
    const int nxI = toModelX(cx);
    const int nyI = toModelY(cy);
    out << "[cu-selftest] target button center physical=(" << cx << "," << cy << ") screenshot_pixel=(" << nxI << ","
        << nyI << ") model_frame=" << modelSz.width() << "x" << modelSz.height() << "\n";
    out.flush();

    // 初始截图（证据）
    const QImage before = ScreenCapture::grabPhysicalDesktop();
    before.save(evDir + QStringLiteral("/shot_before.jpg"), "JPEG", 85);
    addCheck(QStringLiteral("capture.physical_desktop"), !before.isNull() && before.size() == phys.size(),
             QStringLiteral("%1x%2").arg(before.width()).arg(before.height()));

    // ================= 2. 透明批注层 + loop（测试 1：点击 + 画圈批注） =================
    ScreenOverlay overlay;
    overlay.ensureOnDesktop();
    waitMs(400);
    addCheck(QStringLiteral("overlay.shown"), overlay.isVisible(),
             QStringLiteral("excludedFromCapture=%1").arg(overlay.excludedFromCapture() ? QStringLiteral("yes") : QStringLiteral("no")));

    ComputerUseLoop loop;
    loop.setOverlay(&overlay);
    loop.setRunsRoot(evDir + QStringLiteral("/runs"));
    loop.setMaxSteps(6);
    loop.setSettleMs(250);
    loop.setAnnotateEnabled(true);

    bool lastOk = false;
    QString lastSummary;
    int finishCount = 0;
    QEventLoop *waitLoop = nullptr;
    bool annotatedSaved = false;
    QStringList actionLog;
    // 测试 3（真实键盘注入）用：在 hotkey / backspace 执行完的瞬间采样输入框状态
    QString typedBeforeHotkey;
    QString selectedBeforeBackspace;

    QObject::connect(&loop, &ComputerUseLoop::finished, [&](bool ok, const QString &summary) {
        lastOk = ok;
        lastSummary = summary;
        ++finishCount;
        if (waitLoop)
            waitLoop->quit();
    });
    QObject::connect(&loop, &ComputerUseLoop::actionExecuted, [&](const QString &line, bool ok, const QString &detail) {
        actionLog.append(QStringLiteral("%1 %2 — %3").arg(ok ? QStringLiteral("OK") : QStringLiteral("FAIL"), line, detail));
        out << "    action: " << (ok ? "OK  " : "FAIL") << " " << line << " — " << detail << "\n";
        out.flush();
        if (!annotatedSaved && line.startsWith(QLatin1String("click")) && ok) {
            waitMs(300);
            saveCompositeShot(overlay, evDir + QStringLiteral("/shot_annotated.png"));
            annotatedSaved = true;
        }
        if (ok && line.startsWith(QLatin1String("hotkey")))
            typedBeforeHotkey = win.editText();
        if (ok && line.startsWith(QLatin1String("press")))
            selectedBeforeBackspace = win.editSelectedText();
    });

    out << "[cu-selftest] 测试 1：mock 模型 → circle + click → label + say + done\n";
    loop.setMockReplies({
        QStringLiteral("circle %1 %2 60 color=red width=5 ttl=60000\nclick %1 %2\n").arg(nxI).arg(nyI),
        QStringLiteral("label %1 %2 \"已点击\" color=green\nsay \"已经帮你点击了测试按钮。\"\ndone \"点击测试按钮完成\"\n")
            .arg(nxI)
            .arg(nyI - 75),
    });
    lastOk = false;
    lastSummary.clear();
    const int finBefore1 = finishCount;
    {
        QEventLoop wl;
        waitLoop = &wl;
        QTimer::singleShot(15000, &wl, &QEventLoop::quit);
        win.bringToFront();
        waitMs(120);
        loop.startTask(QStringLiteral("点击屏幕上的「目标按钮」并在按钮上画圈标注"));
        if (finishCount == finBefore1)
            wl.exec();
        waitLoop = nullptr;
    }
    const QString session1 = loop.sessionDir();
    const int frames1 = countFiles(session1 + QStringLiteral("/frames"), QStringLiteral("*.jpg"));
    const int events1 = countLines(session1 + QStringLiteral("/events.jsonl"));
    const int history1 = countLines(session1 + QStringLiteral("/history.txt"));
    // 快照：测试 1 结束时立刻记录 clicks / actions。之前直接引用 win.clicks 与 actionLog，
    // 结果 JSON 里 test1 被后续测试 2–7 的点击和动作（含 FAIL frobnicate）污染
    const int clicksAt1 = win.clicks;
    const QStringList actionsAt1 = actionLog;

    addCheck(QStringLiteral("t1.loop_finished_ok"), lastOk && lastSummary == QStringLiteral("点击测试按钮完成"),
             QStringLiteral("ok=%1 summary=%2 steps=%3").arg(lastOk ? 1 : 0).arg(lastSummary).arg(loop.step()));
    addCheck(QStringLiteral("t1.button_clicked"), win.clicks >= 1, QStringLiteral("clicks=%1").arg(win.clicks));
    addCheck(QStringLiteral("t1.overlay_ink"), overlay.inkCount() >= 2, QStringLiteral("inkCount=%1").arg(overlay.inkCount()));
    addCheck(QStringLiteral("t1.frames_saved"), frames1 >= 2, QStringLiteral("frames=%1 dir=%2").arg(frames1).arg(session1));
    addCheck(QStringLiteral("t1.session_store"), events1 >= 6 && history1 >= 4,
             QStringLiteral("events.jsonl=%1 lines, history.txt=%2 lines").arg(events1).arg(history1));
    addCheck(QStringLiteral("t1.annotated_evidence_png"), QFileInfo::exists(evDir + QStringLiteral("/shot_annotated.png")),
             QStringLiteral("shot_annotated.png（点击瞬间的 circle 批注）"));
    {
        const QString ev1 = readAllText(session1 + QStringLiteral("/events.jsonl"));
        const bool markerOk = ev1.contains(QStringLiteral("\"pointer_marker\":false")) &&
                              ev1.contains(QStringLiteral("\"pointer_marker\":true")) &&
                              ev1.contains(QStringLiteral("\"model_w\":%1").arg(modelSz.width())) &&
                              ev1.contains(QStringLiteral("\"model_h\":%1").arg(modelSz.height()));
        addCheck(QStringLiteral("t1.pointer_marker_and_pixel_frame"), markerOk,
                 QStringLiteral("第 1 步 pointer_marker=false → click 后第 2 步 pointer_marker=true；model_frame=%1x%2")
                     .arg(modelSz.width()).arg(modelSz.height()));
    }

    // 收尾状态的批注合成图（此时 overlay 里同时有 circle + label 两笔）
    saveCompositeShot(overlay, evDir + QStringLiteral("/shot_annotated_final.png"));
    addCheck(QStringLiteral("t1.annotated_final_png"), QFileInfo::exists(evDir + QStringLiteral("/shot_annotated_final.png")),
             QStringLiteral("circle+label, ink=%1").arg(overlay.inkCount()));

    // ================= 3. 测试 2：语音双工语义（软暂停 / 插话 / 恢复） =================
    out << "[cu-selftest] 测试 2：软暂停（barge-in）→ 动作排队不执行 → 恢复 → 完成\n";
    const int clicksBefore2 = win.clicks;
    overlay.clearAll();
    loop.setMockReplies({
        QStringLiteral("click %1 %2\n").arg(nxI).arg(nyI),
        QStringLiteral("done \"第二次点击完成\"\n"),
    });
    lastOk = false;
    lastSummary.clear();
    const int finBefore2 = finishCount;
    bool pausedHold = false;
    bool sawPending = false;
    {
        QEventLoop wl;
        waitLoop = &wl;
        QTimer::singleShot(20000, &wl, &QEventLoop::quit);
        win.bringToFront();
        waitMs(120);
        loop.startTask(QStringLiteral("再次点击测试按钮（软暂停/恢复验证）"));
        loop.softPause(true); // 模拟：用户开口说话
        loop.injectUserMessage(QStringLiteral("慢一点，先别点")); // 模拟：语音插话
        sawPending = waitUntil([&]() { return loop.pendingCount() > 0; }, 4000);
        waitMs(250);
        pausedHold = loop.paused() && win.clicks == clicksBefore2 && loop.pendingCount() >= 1;
        loop.softPause(false); // 模拟：插话结束，恢复执行
        if (finishCount == finBefore2)
            wl.exec();
        waitLoop = nullptr;
    }
    const QString session2 = loop.sessionDir();
    const int clicksAfter2 = win.clicks;
    addCheck(QStringLiteral("t2.pending_while_paused"), sawPending && pausedHold,
             QStringLiteral("pendingSeen=%1 hold(noClick=%2 paused=%3 pending>=1)=%4")
                 .arg(sawPending ? 1 : 0)
                 .arg(win.clicks == clicksBefore2 ? 1 : 0)
                 .arg(loop.paused() ? 1 : 0)
                 .arg(pausedHold ? 1 : 0));
    addCheck(QStringLiteral("t2.resumed_and_finished"), lastOk && lastSummary == QStringLiteral("第二次点击完成") && win.clicks == clicksBefore2 + 1,
             QStringLiteral("ok=%1 summary=%2 clicks=%3").arg(lastOk ? 1 : 0).arg(lastSummary).arg(win.clicks));
    addCheck(QStringLiteral("t2.session2_store"),
             countLines(session2 + QStringLiteral("/events.jsonl")) >= 6 &&
                 countFiles(session2 + QStringLiteral("/frames"), QStringLiteral("*.jpg")) >= 2,
             session2);

    // ================= 5. 测试 3：真实键盘注入（type / hotkey / press） =================
    out << "[cu-selftest] 测试 3：真实键盘注入 → click 聚焦输入框 → type 中英文 → hotkey ctrl+a → press backspace\n";
    const QPoint ephys = win.editCenterPhysical();
    const int enxI = toModelX(ephys.x());
    const int enyI = toModelY(ephys.y());
    out << "[cu-selftest] sandbox edit center physical=(" << ephys.x() << "," << ephys.y() << ") screenshot_pixel=(" << enxI
        << "," << enyI << ")\n";
    out.flush();
    const QString kSample = QStringLiteral("Hello Skydive 你好，双工语音！");
    typedBeforeHotkey.clear();
    selectedBeforeBackspace.clear();
    loop.setMockReplies({
        QStringLiteral("click %1 %2\n").arg(enxI).arg(enyI),
        QStringLiteral("type \"%1\"\n").arg(kSample),
        QStringLiteral("hotkey ctrl+a\n"),
        QStringLiteral("press backspace\n"),
        QStringLiteral("done \"键盘注入验证完成\"\n"),
    });
    lastOk = false;
    lastSummary.clear();
    const int finBefore3 = finishCount;
    {
        QEventLoop wl;
        waitLoop = &wl;
        QTimer::singleShot(20000, &wl, &QEventLoop::quit);
        win.bringToFront();
        waitMs(120);
        loop.startTask(QStringLiteral("在自测输入框里键入一段中英文并清空（键盘注入验证）"));
        if (finishCount == finBefore3)
            wl.exec();
        waitLoop = nullptr;
    }
    waitMs(200);
    const QString session3 = loop.sessionDir();
    const QString editAfter3 = win.editText();
    addCheck(QStringLiteral("t3.typed_text"), typedBeforeHotkey == kSample,
             QStringLiteral("edit.text()=%1").arg(typedBeforeHotkey));
    addCheck(QStringLiteral("t3.hotkey_select_all"), selectedBeforeBackspace == kSample,
             QStringLiteral("selectedText()=%1").arg(selectedBeforeBackspace));
    addCheck(QStringLiteral("t3.backspace_cleared"), win.editText().isEmpty(),
             QStringLiteral("edit.text()=\"%1\"").arg(win.editText()));
    addCheck(QStringLiteral("t3.loop_finished_ok"), lastOk && lastSummary == QStringLiteral("键盘注入验证完成"),
             QStringLiteral("ok=%1 summary=%2 steps=%3").arg(lastOk ? 1 : 0).arg(lastSummary).arg(loop.step()));
    addCheck(QStringLiteral("t3.session3_store"), countLines(session3 + QStringLiteral("/events.jsonl")) >= 10,
             QStringLiteral("events=%1 dir=%2").arg(countLines(session3 + QStringLiteral("/events.jsonl"))).arg(session3));

    // ================= 6. 测试 4：失败路径（模型乱答 / 达到最大步数） =================
    out << "[cu-selftest] 测试 4：失败路径 → 模型只回不可解析内容 → 自动纠错重试 1 次仍不行 → 明确失败；达到最大步数 → 明确失败\n";
    // 两条都不可解析：第 1 条触发「无有效动作 → 纠错重试」，重试后仍不可解析才失败
    loop.setMockReplies({QStringLiteral("frobnicate 1 2 3\n"), QStringLiteral("frobnicate 1 2 3\n")});
    lastOk = true;
    lastSummary.clear();
    const int finBefore4a = finishCount;
    {
        QEventLoop wl;
        waitLoop = &wl;
        QTimer::singleShot(8000, &wl, &QEventLoop::quit);
        loop.startTask(QStringLiteral("失败路径 A：模型不按 DSL 回复"));
        if (finishCount == finBefore4a)
            wl.exec();
        waitLoop = nullptr;
    }
    const QString session4a = loop.sessionDir();
    const QString summary4a = lastSummary;
    const QString ev4a = readAllText(session4a + QStringLiteral("/events.jsonl"));
    const bool failNoAction = !lastOk && lastSummary.contains(QStringLiteral("没有给出可执行动作"));
    addCheck(QStringLiteral("t4.no_action_fails_cleanly"), failNoAction,
             QStringLiteral("ok=%1 summary=%2").arg(lastOk ? 1 : 0).arg(lastSummary));
    addCheck(QStringLiteral("t4.parse_error_logged"),
             ev4a.contains(QStringLiteral("\"kind\":\"action.parse_error\"")) &&
                 ev4a.contains(QStringLiteral("\"kind\":\"session.end\"")) && ev4a.contains(QStringLiteral("\"ok\":false")),
             QStringLiteral("events=%1").arg(countLines(session4a + QStringLiteral("/events.jsonl"))));
    addCheck(QStringLiteral("t4.parse_retry_once_then_fail"),
             ev4a.contains(QStringLiteral("\"kind\":\"action.parse_retry\"")) &&
                 ev4a.count(QStringLiteral("\"kind\":\"action.parse_error\"")) == 2 && loop.step() == 2,
             QStringLiteral("parse_retry=1 次 + parse_error=%1 条 + steps=%2（喂回错误后仍不可解析才失败）")
                 .arg(ev4a.count(QStringLiteral("\"kind\":\"action.parse_error\"")))
                 .arg(loop.step()));

    loop.setMaxSteps(1);
    loop.setMockReplies({QStringLiteral("noop\n")});
    lastOk = true;
    lastSummary.clear();
    const int finBefore4b = finishCount;
    {
        QEventLoop wl;
        waitLoop = &wl;
        QTimer::singleShot(8000, &wl, &QEventLoop::quit);
        loop.startTask(QStringLiteral("失败路径 B：步数上限 1"));
        if (finishCount == finBefore4b)
            wl.exec();
        waitLoop = nullptr;
    }
    const QString session4b = loop.sessionDir();
    const QString summary4b = lastSummary;
    const bool failMaxSteps = !lastOk && lastSummary.contains(QStringLiteral("达到最大步数"));
    addCheck(QStringLiteral("t4.max_steps_fails_cleanly"), failMaxSteps,
             QStringLiteral("ok=%1 summary=%2 steps=%3").arg(lastOk ? 1 : 0).arg(lastSummary).arg(loop.step()));
    addCheck(QStringLiteral("t4.sessions_isolated"), session4a != session4b,
             QStringLiteral("session4a=%1 session4b=%2").arg(session4a.section(QLatin1Char('/'), -1), session4b.section(QLatin1Char('/'), -1)));
    loop.setMaxSteps(6);

    // ================= 6b. 测试 5：暂停保持当前步 + 任务结束后批注生命周期 =================
    out << "[cu-selftest] 测试 5：软暂停 → 纯批注动作立即生效但停住不进入下一步 → 恢复 → 完成 → 批注停留后自动清除并隐藏\n";
    waitMs(2300); // 等测试 4 结束后的「批注延迟清除」落定，保证从干净状态开始
    const int inkAfterPreviousCleanup = overlay.inkCount();
    const bool overlayHiddenAfterPreviousCleanup = !overlay.isVisible();
    int stepSignalCount = 0;
    QObject::connect(&loop, &ComputerUseLoop::stepStarted, [&](int, const QSize &) { ++stepSignalCount; });
    loop.setMockReplies({
        QStringLiteral("circle %1 %2 40 color=red width=5 ttl=60000\n").arg(nxI).arg(nyI),
        QStringLiteral("done \"暂停后恢复完成\"\n"),
    });
    lastOk = false;
    lastSummary.clear();
    const int finBefore5 = finishCount;
    const int stepsBefore5 = stepSignalCount;
    win.bringToFront();
    waitMs(120);
    loop.startTask(QStringLiteral("暂停保持验证：暂停中不进入下一步"));
    loop.softPause(true); // 第 1 步的 mock 回复 120ms 后才到；在此之前就暂停
    waitMs(800);          // settleMs=250，若没有「暂停保持」这时早就进入第 2 步了
    const bool pausedNow = loop.paused();
    const int stepWhilePaused = loop.step();
    const int stepsWhilePaused = stepSignalCount - stepsBefore5;
    const int inkWhilePaused = overlay.inkCount();
    const bool holdStep = pausedNow && stepWhilePaused == 1 && stepsWhilePaused == 1 && inkWhilePaused >= 1;
    loop.softPause(false); // 恢复 → 重启 settle 计时器 → 第 2 步 → done
    {
        QEventLoop wl;
        waitLoop = &wl;
        QTimer::singleShot(15000, &wl, &QEventLoop::quit);
        if (finishCount == finBefore5)
            wl.exec();
        waitLoop = nullptr;
    }
    const QString session5 = loop.sessionDir();
    const bool resumedOk = lastOk && lastSummary == QStringLiteral("暂停后恢复完成") && loop.step() == 2;
    const int inkAtFinish = overlay.inkCount();
    const bool visibleAtFinish = overlay.isVisible();
    waitMs(2600); // 超过 kOverlayLingerMs(2000)：批注应被自动清除、批注层隐藏
    const int inkAfterLinger = overlay.inkCount();
    const bool hiddenAfterLinger = !overlay.isVisible();
    addCheck(QStringLiteral("t5.pause_holds_next_step"), holdStep,
             QStringLiteral("paused=%1 step=%2 stepStarted=%3 inkWhilePaused=%4（等 800ms 仍未进入第 2 步）")
                 .arg(pausedNow ? 1 : 0).arg(stepWhilePaused).arg(stepsWhilePaused).arg(inkWhilePaused));
    addCheck(QStringLiteral("t5.resume_advances_and_finishes"), resumedOk,
             QStringLiteral("ok=%1 summary=%2 steps=%3").arg(lastOk ? 1 : 0).arg(lastSummary).arg(loop.step()));
    addCheck(QStringLiteral("t5.overlay_lingers_then_clears"),
             overlayHiddenAfterPreviousCleanup && inkAfterPreviousCleanup == 0 && inkAtFinish >= 1 && visibleAtFinish &&
                 inkAfterLinger == 0 && hiddenAfterLinger,
             QStringLiteral("prevClean(ink=%1 hidden=%2) ink@finish=%3 visible@finish=%4 ink@after2.6s=%5 hidden@after2.6s=%6")
                 .arg(inkAfterPreviousCleanup)
                 .arg(overlayHiddenAfterPreviousCleanup ? 1 : 0)
                 .arg(inkAtFinish)
                 .arg(visibleAtFinish ? 1 : 0)
                 .arg(inkAfterLinger)
                 .arg(hiddenAfterLinger ? 1 : 0));
    addCheck(QStringLiteral("t5.session5_store"),
             countFiles(session5 + QStringLiteral("/frames"), QStringLiteral("*.jpg")) >= 2 &&
                 countLines(session5 + QStringLiteral("/events.jsonl")) >= 8,
             QStringLiteral("events=%1 dir=%2")
                 .arg(countLines(session5 + QStringLiteral("/events.jsonl")))
                 .arg(session5.section(QLatin1Char('/'), -1)));

    // ================= 6c. 测试 6：输入健壮性（win 键 / 未知按键报错 / 真实 drag 拖选） =================
    out << "[cu-selftest] 测试 6：输入健壮性 → win 映射 VK_LWIN → hotkey ctrl+bogus 明确报错 → 真实 drag 在输入框里拖选文字\n";
    out.flush();
    const int vkWinCombo = WindowsInput::keyCodeForToken(QStringLiteral("win"), true);
    const int vkWinSolo = WindowsInput::keyCodeForToken(QStringLiteral("win"), false);
    const int vkCtrl = WindowsInput::keyCodeForToken(QStringLiteral("ctrl"), true);
    const int vkCmdCombo = WindowsInput::keyCodeForToken(QStringLiteral("cmd"), true);
    addCheck(QStringLiteral("t6.win_maps_to_lwin"),
             vkWinCombo == 0x5B && vkWinSolo == 0x5B && vkCtrl == 0x11 && vkCmdCombo == 0x11,
             QStringLiteral("win(combo)=0x%1 win(solo)=0x%2 ctrl=0x%3 cmd(combo)=0x%4（0x5B=VK_LWIN，0x11=VK_CONTROL）")
                 .arg(vkWinCombo, 0, 16).arg(vkWinSolo, 0, 16).arg(vkCtrl, 0, 16).arg(vkCmdCombo, 0, 16));
    // 组合键里有不认识的 token：必须整条报错，不能静默丢掉 bogus 把 ctrl+bogus 降级成 ctrl
    const WindowsInput::Outcome bogusKeys = WindowsInput::pressKeys(QStringList{QStringLiteral("ctrl"), QStringLiteral("bogus")});
    addCheck(QStringLiteral("t6.unknown_key_in_combo_errors"),
             !bogusKeys.ok && bogusKeys.error.contains(QStringLiteral("bogus")),
             QStringLiteral("pressKeys(ctrl+bogus): ok=%1 error=%2").arg(bogusKeys.ok ? 1 : 0).arg(bogusKeys.error));

    // 真实 drag：在沙箱输入框里从文字左侧按住左键拖到右侧 → QLineEdit 应选中一段文字（ActionDsl drag → WindowsInput::drag）
    // 坐标必须在 bringToFront 之后量（窗口位置以那一刻为准）；若首击被桌面抢焦点吞掉，自动重试一次并如实记录尝试次数。
    const QString dragSample = QStringLiteral("drag-select-sample");
    auto toNxI = [&](int px) { return toModelX(px); };
    auto toNyI = [&](int py) { return toModelY(py); };
    QString selectedAfterDrag;
    QString ev6;
    QString session6;
    QRect erect;
    QPoint d1;
    QPoint d2;
    int dragAttempts = 0;
    bool dragOk6 = false;
    for (int attempt = 1; attempt <= 2 && !dragOk6; ++attempt) {
        ++dragAttempts;
        win.bringToFront();
        waitMs(160);
        win.setEditText(dragSample);
        win.focusEdit(); // setEditText 会 clearFocus，这里重新把键盘焦点给输入框
        waitMs(40);
        erect = win.editRectPhysical();
        d1 = QPoint(erect.left() + 80, erect.center().y());
        d2 = QPoint(erect.left() + 420, erect.center().y()); // 拖过 "drag-select-sample" 的末尾，选中前半段文字
        loop.setMockReplies({
            QStringLiteral("drag %1 %2 %3 %4\n")
                .arg(toNxI(d1.x())).arg(toNyI(d1.y())).arg(toNxI(d2.x())).arg(toNyI(d2.y())),
            QStringLiteral("done \"拖拽选择验证完成\"\n"),
        });
        lastOk = false;
        lastSummary.clear();
        const int finBefore6 = finishCount;
        {
            QEventLoop wl;
            waitLoop = &wl;
            QTimer::singleShot(15000, &wl, &QEventLoop::quit);
            loop.startTask(QStringLiteral("在自测输入框里从文字左侧拖到右侧选中整段文字（drag 验证）"));
            if (finishCount == finBefore6)
                wl.exec();
            waitLoop = nullptr;
        }
        waitMs(200);
        session6 = loop.sessionDir();
        selectedAfterDrag = win.editSelectedText();
        ev6 = readAllText(session6 + QStringLiteral("/events.jsonl"));
        dragOk6 = !selectedAfterDrag.isEmpty() && dragSample.contains(selectedAfterDrag) &&
                  selectedAfterDrag.size() < dragSample.size();
    }
    addCheck(QStringLiteral("t6.drag_selects_text"), dragOk6,
             QStringLiteral("selectedText()=\"%1\" ⊆ \"%2\"（drag 物理 (%3,%4)→(%5,%6)，真实按住左键拖动选中，第 %7 次尝试成功）")
                 .arg(selectedAfterDrag, dragSample).arg(d1.x()).arg(d1.y()).arg(d2.x()).arg(d2.y()).arg(dragAttempts));
    addCheck(QStringLiteral("t6.drag_loop_finished_ok"),
             lastOk && lastSummary == QStringLiteral("拖拽选择验证完成") &&
                 ev6.contains(QStringLiteral("\"verb\":\"drag\"")) && ev6.contains(QStringLiteral("\"ok\":true")),
             QStringLiteral("ok=%1 summary=%2 steps=%3").arg(lastOk ? 1 : 0).arg(lastSummary).arg(loop.step()));
    win.clearEditText(); // 复原输入框，避免影响其他测试/快照

    // ================= 6d. 测试 7：暂停期间「同一条回复既有输入动作又有 done」不丢动作 =================
    out << "[cu-selftest] 测试 7：暂停中同一条回复含 click + done → 两者都排队且不结束 → 恢复 → 先 click 再 done 完成\n";
    out.flush();
    const int clicksBefore7 = win.clicks;
    loop.setMockReplies({
        QStringLiteral("click %1 %2\ndone \"暂停中同回复的点击已补执行\"\n").arg(nxI).arg(nyI),
    });
    lastOk = true;
    lastSummary.clear();
    const int finBefore7 = finishCount;
    win.bringToFront();
    waitMs(120);
    loop.startTask(QStringLiteral("暂停中收到 click+done 同回复（队列顺序验证）"));
    loop.softPause(true);
    // mock 回复约 120ms 后到：click 和 done 都要入队，任务既不能结束也不能点击
    waitMs(700);
    const bool paused7 = loop.paused();
    const int pending7 = loop.pendingCount();
    const int clicksWhilePaused7 = win.clicks - clicksBefore7;
    const bool notFinished7 = finishCount == finBefore7;
    const bool stillRunning7 = loop.running();
    loop.softPause(false);
    {
        QEventLoop wl;
        waitLoop = &wl;
        QTimer::singleShot(15000, &wl, &QEventLoop::quit);
        if (finishCount == finBefore7)
            wl.exec();
        waitLoop = nullptr;
    }
    waitMs(200);
    const QString session7 = loop.sessionDir();
    const QString ev7 = readAllText(session7 + QStringLiteral("/events.jsonl"));
    const bool resume7Ok = lastOk && lastSummary == QStringLiteral("暂停中同回复的点击已补执行") &&
                           win.clicks == clicksBefore7 + 1 && loop.step() == 1;
    addCheck(QStringLiteral("t7.pause_queues_action_and_done"),
             paused7 && pending7 == 2 && clicksWhilePaused7 == 0 && notFinished7 && stillRunning7,
             QStringLiteral("paused=%1 pending=%2 clicksWhilePaused=%3 finished=%4 running=%5")
                 .arg(paused7 ? 1 : 0).arg(pending7).arg(clicksWhilePaused7).arg(notFinished7 ? 0 : 1).arg(stillRunning7 ? 1 : 0));
    addCheck(QStringLiteral("t7.resume_runs_click_then_done"),
             resume7Ok && ev7.contains(QStringLiteral("\"kind\":\"action.queued\"")) &&
                 ev7.contains(QStringLiteral("\"kind\":\"action.result\"")) &&
                 ev7.contains(QStringLiteral("\"kind\":\"session.end\"")),
             QStringLiteral("ok=%1 summary=%2 clicksDelta=%3 steps=%4")
                 .arg(lastOk ? 1 : 0).arg(lastSummary).arg(win.clicks - clicksBefore7).arg(loop.step()));

    // ================= 7b. 测试 8：批注样式灵活性（椭圆/荧光笔/长文字标签/下划线） =================
    out << "[cu-selftest] 测试 8：批注样式 → ellipse + marker + label(bg=off size align 长文本换行) + underline\n";
    out.flush();
    overlay.clearAll();
    loop.setMockReplies({
        QStringLiteral(
            "ellipse 400 280 150 44 color=blue width=5\n"
            "marker 250 340 550 340 color=amber width=20\n"
            "label 250 330 \"这是一段很长的黄色批注文字，用来验证自动换行、无底板阴影和左对齐\" color=yellow bg=off size=24 align=left\n"
            "underline 250 370 550 370 color=red width=4\n"
            "done \"批注样式验证完成\"\n"),
    });
    lastOk = false;
    lastSummary.clear();
    const int finBefore8 = finishCount;
    {
        QEventLoop wl;
        waitLoop = &wl;
        QTimer::singleShot(15000, &wl, &QEventLoop::quit);
        if (finishCount == finBefore8)
            loop.startTask(QStringLiteral("批注样式验证"));
        if (finishCount == finBefore8)
            wl.exec();
        waitLoop = nullptr;
    }
    const int stylesInk = overlay.inkCount();
    saveCompositeShot(overlay, evDir + QStringLiteral("/shot_styles.png"));
    addCheck(QStringLiteral("t8.overlay_styles_ink_count"),
             lastOk && lastSummary == QStringLiteral("批注样式验证完成") && stylesInk == 4,
             QStringLiteral("ok=%1 inkCount=%2（ellipse+marker+label+underline）").arg(lastOk ? 1 : 0).arg(stylesInk));
    addCheck(QStringLiteral("t8.overlay_styles_png"),
             QFileInfo::exists(evDir + QStringLiteral("/shot_styles.png")),
             QStringLiteral("shot_styles.png（新批注样式合成证据图）"));

    // ================= 7. 证据落盘 =================
    const bool allOk = [&]() {
        for (const Check &c : checks)
            if (!c.ok)
                return false;
        return true;
    }();

    QJsonArray chkArr;
    for (const Check &c : checks)
        chkArr.append(QJsonObject{{QStringLiteral("name"), c.name}, {QStringLiteral("ok"), c.ok}, {QStringLiteral("detail"), c.detail}});

    QJsonObject res;
    res[QStringLiteral("time")] = QDateTime::currentDateTime().toString(Qt::ISODate);
    res[QStringLiteral("screen")] = QStringLiteral("%1x%2@%3,%4").arg(phys.width()).arg(phys.height()).arg(phys.x()).arg(phys.y());
    res[QStringLiteral("dpi_aware")] = true;
    res[QStringLiteral("self_integrity")] = WindowsInput::selfIntegrityLabel();
    res[QStringLiteral("target_physical")] = QJsonArray{cx, cy};
    res[QStringLiteral("target_screenshot_pixel")] = QJsonArray{nxI, nyI};
    res[QStringLiteral("model_frame")] = QStringLiteral("%1x%2").arg(modelSz.width()).arg(modelSz.height());
    res[QStringLiteral("all_pass")] = allOk;
    res[QStringLiteral("checks")] = chkArr;
    res[QStringLiteral("test1")] = QJsonObject{{QStringLiteral("session"), session1},
                                                {QStringLiteral("steps"), 2},
                                                {QStringLiteral("clicks"), clicksAt1},
                                                {QStringLiteral("clicks_note"), QStringLiteral("测试 1 结束瞬间的快照（不再被后续测试污染）")},
                                                {QStringLiteral("frames"), frames1},
                                                {QStringLiteral("events_lines"), events1},
                                                {QStringLiteral("history_lines"), history1},
                                                {QStringLiteral("actions"), QJsonArray::fromStringList(actionsAt1)}};
    res[QStringLiteral("test2")] = QJsonObject{{QStringLiteral("session"), session2},
                                                {QStringLiteral("paused_hold"), pausedHold},
                                                {QStringLiteral("clicks_after"), clicksAfter2}};
    res[QStringLiteral("test3")] = QJsonObject{{QStringLiteral("session"), session3},
                                                {QStringLiteral("edit_center_physical"), QJsonArray{ephys.x(), ephys.y()}},
                                                {QStringLiteral("edit_center_screenshot_pixel"), QJsonArray{enxI, enyI}},
                                                {QStringLiteral("sample"), kSample},
                                                {QStringLiteral("typed"), typedBeforeHotkey},
                                                {QStringLiteral("selected"), selectedBeforeBackspace},
                                                {QStringLiteral("edit_after"), editAfter3}};
    res[QStringLiteral("test4")] = QJsonObject{{QStringLiteral("session_no_action"), session4a},
                                                {QStringLiteral("no_action_summary"), summary4a},
                                                {QStringLiteral("session_max_steps"), session4b},
                                                {QStringLiteral("max_steps_summary"), summary4b}};
    res[QStringLiteral("test5")] = QJsonObject{{QStringLiteral("session"), session5},
                                                {QStringLiteral("pause_holds_next_step"), holdStep},
                                                {QStringLiteral("resume_summary"), QStringLiteral("暂停后恢复完成")},
                                                {QStringLiteral("ink_at_finish"), inkAtFinish},
                                                {QStringLiteral("ink_after_linger"), inkAfterLinger},
                                                {QStringLiteral("overlay_hidden_after_linger"), hiddenAfterLinger}};
    res[QStringLiteral("test6")] = QJsonObject{{QStringLiteral("session"), session6},
                                                {QStringLiteral("win_vk_combo"), vkWinCombo},
                                                {QStringLiteral("win_vk_solo"), vkWinSolo},
                                                {QStringLiteral("ctrl_vk"), vkCtrl},
                                                {QStringLiteral("bogus_keys_error"), bogusKeys.error},
                                                {QStringLiteral("drag_sample"), dragSample},
                                                {QStringLiteral("drag_selected"), selectedAfterDrag}};
    res[QStringLiteral("test7")] = QJsonObject{{QStringLiteral("session"), session7},
                                                {QStringLiteral("pending_while_paused"), pending7},
                                                {QStringLiteral("clicks_while_paused"), clicksWhilePaused7},
                                                {QStringLiteral("resume_summary"), lastSummary}};

    QFile rf(evDir + QStringLiteral("/cu_selftest_result.json"));
    if (rf.open(QIODevice::WriteOnly)) {
        rf.write(QJsonDocument(res).toJson(QJsonDocument::Indented));
        rf.close();
    }
    // 把两次会话的会话存储复制一份到 e2e 根目录，方便直接看
    QFile::remove(evDir + QStringLiteral("/test1_events.jsonl"));
    QFile::remove(evDir + QStringLiteral("/test1_history.txt"));
    QFile::copy(session1 + QStringLiteral("/events.jsonl"), evDir + QStringLiteral("/test1_events.jsonl"));
    QFile::copy(session1 + QStringLiteral("/history.txt"), evDir + QStringLiteral("/test1_history.txt"));
    QFile::remove(evDir + QStringLiteral("/test2_events.jsonl"));
    QFile::copy(session2 + QStringLiteral("/events.jsonl"), evDir + QStringLiteral("/test2_events.jsonl"));
    QFile::remove(evDir + QStringLiteral("/test3_events.jsonl"));
    QFile::copy(session3 + QStringLiteral("/events.jsonl"), evDir + QStringLiteral("/test3_events.jsonl"));
    QFile::remove(evDir + QStringLiteral("/test4_events.jsonl"));
    QFile::copy(session4b + QStringLiteral("/events.jsonl"), evDir + QStringLiteral("/test4_events.jsonl"));
    QFile::remove(evDir + QStringLiteral("/test4a_events.jsonl"));
    QFile::copy(session4a + QStringLiteral("/events.jsonl"), evDir + QStringLiteral("/test4a_events.jsonl"));
    QFile::remove(evDir + QStringLiteral("/test5_events.jsonl"));
    QFile::copy(session5 + QStringLiteral("/events.jsonl"), evDir + QStringLiteral("/test5_events.jsonl"));
    QFile::remove(evDir + QStringLiteral("/test6_events.jsonl"));
    QFile::copy(session6 + QStringLiteral("/events.jsonl"), evDir + QStringLiteral("/test6_events.jsonl"));
    QFile::remove(evDir + QStringLiteral("/test7_events.jsonl"));
    QFile::copy(session7 + QStringLiteral("/events.jsonl"), evDir + QStringLiteral("/test7_events.jsonl"));

    overlay.clearAll();
    overlay.hide();
    win.hide();

    out << "[cu-selftest] RESULT: " << (allOk ? "PASS" : "FAIL") << QStringLiteral("  （%1 项检查）\n").arg(checks.size());
    out.flush();
    return allOk ? 0 : 1;
}

// ============================================================================
// --cu-net-selftest <url>：走真实 HTTP 的端到端自检（配 tools/chatprobe/mock_cu_server.py 当「视觉模型」）
//   验证：OpenAIChatClient → vision JSON（image_url data:image/jpeg;base64,...）→ SSE 流式半行缓冲
//        → ActionDsl → SendInput / 批注层 → 再截屏 → done → 会话存储
// ============================================================================
int runComputerUseNetSelfTest(const QStringList &args)
{
    QTextStream out(stdout);
    ScreenCapture::enableDpiAwareness();
    const QRect phys = ScreenCapture::physicalDesktopRect();

    QString evDir = QDir(QCoreApplication::applicationDirPath())
                        .absoluteFilePath(QStringLiteral("../evindence/e2e"));
    const int ei = args.indexOf(QStringLiteral("--cu-evidence"));
    if (ei >= 0 && ei + 1 < args.size())
        evDir = args.at(ei + 1);
    evDir = QDir(evDir).absolutePath();
    QDir().mkpath(evDir);

    QString url = QStringLiteral("http://127.0.0.1:18081/v1/chat/completions");
    const int ui = args.indexOf(QStringLiteral("--cu-net-selftest"));
    if (ui >= 0 && ui + 1 < args.size() && !args.at(ui + 1).startsWith(QStringLiteral("--")))
        url = args.at(ui + 1);

    QVector<Check> checks;
    auto addCheck = [&](const QString &name, bool ok, const QString &detail) {
        checks.append({name, ok, detail});
        out << "  [" << (ok ? "PASS" : "FAIL") << "] " << name << (detail.isEmpty() ? QString() : QStringLiteral(" — ") + detail)
            << "\n";
        out.flush();
    };

    SandboxWindow win;
    win.showOnTop();
    waitMs(700);
    const QPoint cphys = win.buttonCenterPhysical();
    const QSize modelSz = ScreenCapture::modelFrameSize(phys.size());
    auto toModelX = [&](int px) {
        return int(qRound((px - phys.x()) * double(qMax(1, modelSz.width() - 1)) / qMax(1, phys.width() - 1)));
    };
    auto toModelY = [&](int py) {
        return int(qRound((py - phys.y()) * double(qMax(1, modelSz.height() - 1)) / qMax(1, phys.height() - 1)));
    };
    const int nxI = toModelX(cphys.x());
    const int nyI = toModelY(cphys.y());

    // 目标坐标通过 query 传给本地 mock 视觉模型（真实视觉模型从截图里自己算），单位=模型截图精确像素
    QUrl endpoint(url);
    QUrlQuery q(endpoint);
    q.addQueryItem(QStringLiteral("nx"), QString::number(nxI));
    q.addQueryItem(QStringLiteral("ny"), QString::number(nyI));
    endpoint.setQuery(q);
    out << "[cu-net] endpoint=" << endpoint.toString() << " target=(" << nxI << "," << nyI << ")\n";
    out.flush();

    ScreenOverlay overlay;
    overlay.ensureOnDesktop();
    waitMs(400);

    ComputerUseLoop loop;
    loop.setOverlay(&overlay);
    loop.setRunsRoot(evDir + QStringLiteral("/runs-net"));
    loop.setMaxSteps(5);
    loop.setSettleMs(350);
    loop.setAnnotateEnabled(true);
    loop.setLlmConfig(endpoint, QStringLiteral("mock-vl"), QStringLiteral("sk-local-vision-test"));

    bool lastOk = false;
    QString lastSummary;
    int finishCount = 0;
    QEventLoop *waitLoop = nullptr;
    QStringList actionLog;
    QObject::connect(&loop, &ComputerUseLoop::finished, [&](bool ok, const QString &summary) {
        lastOk = ok;
        lastSummary = summary;
        ++finishCount;
        if (waitLoop)
            waitLoop->quit();
    });
    QObject::connect(&loop, &ComputerUseLoop::actionExecuted, [&](const QString &line, bool ok, const QString &detail) {
        actionLog.append(QStringLiteral("%1 %2 — %3").arg(ok ? QStringLiteral("OK") : QStringLiteral("FAIL"), line, detail));
        out << "    action: " << (ok ? "OK  " : "FAIL") << " " << line << " — " << detail << "\n";
        out.flush();
    });

    {
        QEventLoop wl;
        waitLoop = &wl;
        QTimer::singleShot(30000, &wl, &QEventLoop::quit);
        win.bringToFront();
        waitMs(120);
        loop.startTask(QStringLiteral("点击屏幕上的「目标按钮」并在按钮上画圈标注"));
        if (finishCount == 0)
            wl.exec();
        waitLoop = nullptr;
    }

    const QString session = loop.sessionDir();
    const int frames = countFiles(session + QStringLiteral("/frames"), QStringLiteral("*.jpg"));
    const int events = countLines(session + QStringLiteral("/events.jsonl"));
    const int history = countLines(session + QStringLiteral("/history.txt"));
    saveCompositeShot(overlay, evDir + QStringLiteral("/net_shot_annotated.png"));

    addCheck(QStringLiteral("net.loop_finished_ok"), lastOk && lastSummary.contains(QStringLiteral("完成")),
             QStringLiteral("ok=%1 summary=%2 steps=%3").arg(lastOk ? 1 : 0).arg(lastSummary).arg(loop.step()));
    addCheck(QStringLiteral("net.button_clicked"), win.clicks >= 1, QStringLiteral("clicks=%1").arg(win.clicks));
    addCheck(QStringLiteral("net.overlay_ink"), overlay.inkCount() >= 2, QStringLiteral("inkCount=%1").arg(overlay.inkCount()));
    addCheck(QStringLiteral("net.frames_saved"), frames >= 2, QStringLiteral("frames=%1").arg(frames));
    addCheck(QStringLiteral("net.session_store"), events >= 10 && history >= 5,
             QStringLiteral("events.jsonl=%1 lines, history.txt=%2 lines, dir=%3").arg(events).arg(history).arg(session));
    addCheck(QStringLiteral("net.annotated_png"), QFileInfo::exists(evDir + QStringLiteral("/net_shot_annotated.png")),
             QStringLiteral("net_shot_annotated.png"));

    const bool allOk = [&]() {
        for (const Check &c : checks)
            if (!c.ok)
                return false;
        return true;
    }();

    QJsonArray chkArr;
    for (const Check &c : checks)
        chkArr.append(QJsonObject{{QStringLiteral("name"), c.name}, {QStringLiteral("ok"), c.ok}, {QStringLiteral("detail"), c.detail}});
    QJsonObject res;
    res[QStringLiteral("time")] = QDateTime::currentDateTime().toString(Qt::ISODate);
    res[QStringLiteral("endpoint")] = endpoint.toString();
    res[QStringLiteral("screen")] = QStringLiteral("%1x%2").arg(phys.width()).arg(phys.height());
    res[QStringLiteral("target_screenshot_pixel")] = QJsonArray{nxI, nyI};
    res[QStringLiteral("model_frame")] = QStringLiteral("%1x%2").arg(modelSz.width()).arg(modelSz.height());
    res[QStringLiteral("all_pass")] = allOk;
    res[QStringLiteral("checks")] = chkArr;
    res[QStringLiteral("session")] = session;
    res[QStringLiteral("steps")] = loop.step();
    res[QStringLiteral("clicks")] = win.clicks;
    res[QStringLiteral("frames")] = frames;
    res[QStringLiteral("events_lines")] = events;
    res[QStringLiteral("actions")] = QJsonArray::fromStringList(actionLog);

    QFile rf(evDir + QStringLiteral("/cu_netselftest_result.json"));
    if (rf.open(QIODevice::WriteOnly)) {
        rf.write(QJsonDocument(res).toJson(QJsonDocument::Indented));
        rf.close();
    }
    QFile::remove(evDir + QStringLiteral("/net_events.jsonl"));
    QFile::remove(evDir + QStringLiteral("/net_history.txt"));
    QFile::copy(session + QStringLiteral("/events.jsonl"), evDir + QStringLiteral("/net_events.jsonl"));
    QFile::copy(session + QStringLiteral("/history.txt"), evDir + QStringLiteral("/net_history.txt"));

    overlay.clearAll();
    overlay.hide();
    win.hide();

    out << "[cu-net] RESULT: " << (allOk ? "PASS" : "FAIL") << QStringLiteral("  （%1 项检查）\n").arg(checks.size());
    out.flush();
    return allOk ? 0 : 1;
}

// ============================================================================
// --cu-ui-selftest <url>：主窗口(GUI)级端到端自检
//   真实构造 MainWindow → 环境变量钩子指向本地 mock 视觉模型 + 预置勾选「屏幕操作」→
//   submitText() → askModel() 的 computer-use 分支 → loop → 点中沙箱按钮 / 批注层有笔迹 /
//   动作日志面板有内容 / 聊天区出现「完成：」总结。
// ============================================================================
int runComputerUseUiSelfTest(const QStringList &args)
{
    QTextStream out(stdout);
    ScreenCapture::enableDpiAwareness();
    const QRect phys = ScreenCapture::physicalDesktopRect();

    QString evDir = QDir(QCoreApplication::applicationDirPath())
                        .absoluteFilePath(QStringLiteral("../evindence/e2e"));
    const int ei = args.indexOf(QStringLiteral("--cu-evidence"));
    if (ei >= 0 && ei + 1 < args.size())
        evDir = args.at(ei + 1);
    evDir = QDir(evDir).absolutePath();
    QDir().mkpath(evDir);

    QString url = QStringLiteral("http://127.0.0.1:18081/v1/chat/completions");
    const int ui = args.indexOf(QStringLiteral("--cu-ui-selftest"));
    if (ui >= 0 && ui + 1 < args.size() && !args.at(ui + 1).startsWith(QStringLiteral("--")))
        url = args.at(ui + 1);

    QVector<Check> checks;
    auto addCheck = [&](const QString &name, bool ok, const QString &detail) {
        checks.append({name, ok, detail});
        out << "  [" << (ok ? "PASS" : "FAIL") << "] " << name << (detail.isEmpty() ? QString() : QStringLiteral(" — ") + detail)
            << "\n";
        out.flush();
    };

    // 沙箱目标窗口（左上）
    SandboxWindow sandbox;
    sandbox.showOnTop();
    waitMs(500);
    const QPoint cphys = sandbox.buttonCenterPhysical();
    const QSize modelSz = ScreenCapture::modelFrameSize(phys.size());
    auto toModelX = [&](int px) {
        return int(qRound((px - phys.x()) * double(qMax(1, modelSz.width() - 1)) / qMax(1, phys.width() - 1)));
    };
    auto toModelY = [&](int py) {
        return int(qRound((py - phys.y()) * double(qMax(1, modelSz.height() - 1)) / qMax(1, phys.height() - 1)));
    };
    const int nxI = toModelX(cphys.x());
    const int nyI = toModelY(cphys.y());

    QUrl endpoint(url);
    QUrlQuery q(endpoint);
    q.addQueryItem(QStringLiteral("nx"), QString::number(nxI));
    q.addQueryItem(QStringLiteral("ny"), QString::number(nyI));
    endpoint.setQuery(q);

    // 环境变量钩子（MainWindow::loadSettings 读取）
    qputenv("VOICECHAT_LLM_BASEURL", endpoint.toString().toUtf8());
    qputenv("VOICECHAT_LLM_MODEL", "mock-vl");
    qputenv("VOICECHAT_LLM_APIKEY", "sk-local-vision-test");
    qputenv("VOICECHAT_CU", "1");

    MainWindow window;
    // 本机 125% 缩放：物理 1920×1080 对应 Qt 逻辑 1536×864。
    // 把主窗口摆到逻辑屏幕右下角（宽 1050 / 高 655），让右侧「屏幕操作」工作台完整可见。
    {
        QScreen *scr = QGuiApplication::primaryScreen();
        const QRect lg = scr ? scr->geometry() : QRect(0, 0, 1536, 864);
        const QSize ws(qMin(1050, lg.width() - 8), qMin(655, lg.height() - 8));
        window.resize(ws);
        window.move(lg.x() + lg.width() - ws.width() - 4, lg.y() + lg.height() - ws.height() - 6);
        out << "[cu-ui] logical screen=" << lg.width() << "x" << lg.height() << " dpr=" << (scr ? scr->devicePixelRatio() : 1.0)
            << "\n";
        out.flush();
    }
    window.show();
    waitMs(800);
    // 窗口几何在 show() 之后才稳定（show 前 geometry() 含窗口边框估算，会和最终值差 ~31px）。
    // 这里读一次并同时用于 stdout 与 JSON window_geometry，保证两处一致。
    const QString windowGeom = QStringLiteral("%1,%2 %3x%4")
                                   .arg(window.geometry().x())
                                   .arg(window.geometry().y())
                                   .arg(window.width())
                                   .arg(window.height());
    out << "[cu-ui] window=" << windowGeom << " (after show)\n";
    out.flush();
    HudWindow *hud = window.hud();
    const bool hudAutoShown = window.isHudVisible() && hud && hud->isVisible();
    if (hud) {
        out << "[cu-ui] hud visible=" << (hud->isVisible() ? 1 : 0) << " geom=" << hud->x() << "," << hud->y() << " "
            << hud->width() << "x" << hud->height() << " topmost=" << (hud->windowFlags().testFlag(Qt::WindowStaysOnTopHint) ? 1 : 0)
            << " captureExcluded=" << 1 << "\n";
        out.flush();
    }

    auto *ttsCheck = window.findChild<QCheckBox *>(QStringLiteral("ttsCheck"));
    if (ttsCheck)
        ttsCheck->setChecked(false); // 自检不触发真实百度 TTS
    auto *cuCheck = window.findChild<QCheckBox *>(QStringLiteral("cuCheck"));
    addCheck(QStringLiteral("ui.env_hook_cu_checkbox"), cuCheck && cuCheck->isChecked(),
             QStringLiteral("VOICECHAT_CU=1 → 「屏幕操作」勾选=%1").arg(cuCheck && cuCheck->isChecked() ? 1 : 0));

    ComputerUseLoop *loop = window.computerUseLoop();
    ScreenOverlay *overlay = window.screenOverlay();

    bool lastOk = false;
    QString lastSummary;
    int finishCount = 0;
    QEventLoop *waitLoop = nullptr;
    QObject::connect(loop, &ComputerUseLoop::finished, [&](bool ok, const QString &summary) {
        lastOk = ok;
        lastSummary = summary;
        ++finishCount;
        if (waitLoop)
            waitLoop->quit();
    });

    out << "[cu-ui] endpoint=" << endpoint.toString() << " target=(" << nxI << "," << nyI << ")\n";
    out.flush();
    // 真实点击偶发被桌面抢焦点吞掉（用户同时在用电脑）：没点中就再跑一次同一任务（如实记录尝试次数）
    int task1Attempts = 0;
    for (int attempt = 1; attempt <= 2; ++attempt) {
        ++task1Attempts;
        sandbox.bringToFront(); // 保证真实点击落在沙箱窗口上（用户可能刚点过别的窗口抢走焦点）
        waitMs(220);
        const int finBefore = finishCount;
        window.submitText(QStringLiteral("点击屏幕上的目标按钮并在按钮上画圈标注"));
        {
            QEventLoop wl;
            waitLoop = &wl;
            QTimer::singleShot(30000, &wl, &QEventLoop::quit);
            if (finishCount == finBefore)
                wl.exec();
            waitLoop = nullptr;
        }
        waitMs(350); // 等主窗口把 finished 槽（聊天区/日志/状态栏）处理完
        if (sandbox.clicks >= 1 && lastOk)
            break;
        out << "[cu-ui] 第 " << attempt << " 次任务点击未命中（clicks=" << sandbox.clicks << " ok=" << (lastOk ? 1 : 0)
            << "），重试一次\n";
        out.flush();
    }

    const QString session = loop->sessionDir();
    // 快照：第一场任务（用户路径）结束时的步数/点击。后面还有一场「Esc 全局急停」任务，不能等到写 JSON 时再读 loop->step()
    const int stepsAtUi1 = loop->step();
    const int clicksAtUi1 = sandbox.clicks;
    const int frames = countFiles(session + QStringLiteral("/frames"), QStringLiteral("*.jpg"));
    const int events = countLines(session + QStringLiteral("/events.jsonl"));
    auto *cuLog = window.findChild<QPlainTextEdit *>(QStringLiteral("cuLog"));
    const QString logText = cuLog ? cuLog->toPlainText() : QString();
    auto *chat = window.findChild<QTextBrowser *>();
    const QString chatText = chat ? chat->toPlainText() : QString();

    addCheck(QStringLiteral("ui.loop_finished_ok"), lastOk && lastSummary.contains(QStringLiteral("完成")),
             QStringLiteral("ok=%1 summary=%2 steps=%3").arg(lastOk ? 1 : 0).arg(lastSummary).arg(loop->step()));
    addCheck(QStringLiteral("ui.button_clicked"), sandbox.clicks >= 1, QStringLiteral("clicks=%1").arg(sandbox.clicks));
    addCheck(QStringLiteral("ui.overlay_ink"), overlay && overlay->inkCount() >= 2,
             QStringLiteral("inkCount=%1").arg(overlay ? overlay->inkCount() : -1));
    addCheck(QStringLiteral("ui.action_log_panel"),
             logText.contains(QStringLiteral("任务：")) && logText.contains(QStringLiteral("成功 circle")) &&
                 logText.contains(QStringLiteral("成功 click")) && logText.contains(QStringLiteral("结束（")),
             QStringLiteral("logChars=%1").arg(logText.size()));
    addCheck(QStringLiteral("ui.chat_summary"), chatText.contains(QStringLiteral("完成：")) && chatText.contains(lastSummary),
             QStringLiteral("chatChars=%1").arg(chatText.size()));
    addCheck(QStringLiteral("ui.session_store"), events >= 10 && frames >= 2,
             QStringLiteral("events=%1 frames=%2 dir=%3").arg(events).arg(frames).arg(session));

    // 工作台控件：实时预览（截屏+批注合成）、进度、暂停/继续按钮复位
    auto *preview = window.findChild<QLabel *>(QStringLiteral("cuPreview"));
    const QPixmap previewPm = preview ? preview->pixmap(Qt::ReturnByValue) : QPixmap();
    addCheck(QStringLiteral("ui.preview_frame"), !previewPm.isNull(),
             QStringLiteral("cuPreview pixmap=%1x%2").arg(previewPm.width()).arg(previewPm.height()));
    auto *progress = window.findChild<QProgressBar *>(QStringLiteral("cuProgress"));
    auto *stepLabel = window.findChild<QLabel *>(QStringLiteral("cuStepLabel"));
    const QString stepText = stepLabel ? stepLabel->text() : QString();
    addCheck(QStringLiteral("ui.progress_and_step"),
             progress && progress->maximum() == loop->maxSteps() && progress->value() == loop->step() && stepText.contains(QStringLiteral("已完成")),
             QStringLiteral("progress=%1/%2 stepLabel=%3").arg(progress ? progress->value() : -1).arg(progress ? progress->maximum() : -1).arg(stepText));
    addCheck(QStringLiteral("ui.default_max_steps"),
             MainWindow::kDefaultCuMaxSteps == 50 && loop && loop->maxSteps() >= 1 && progress &&
                 progress->maximum() == loop->maxSteps(),
             QStringLiteral("默认最大步数=%1（[computer_use] 未配置时）；当前生效=%2（进度条范围 0..%3；设置页可改 1–500）")
                 .arg(MainWindow::kDefaultCuMaxSteps)
                 .arg(loop ? loop->maxSteps() : -1)
                 .arg(progress ? progress->maximum() : -1));
    auto *pauseBtn = window.findChild<QPushButton *>(QStringLiteral("cuPauseBtn"));
    addCheck(QStringLiteral("ui.controls_reset"), pauseBtn && !pauseBtn->isEnabled() && pauseBtn->text() == QStringLiteral("暂停"),
             QStringLiteral("pauseBtn enabled=%1 text=%2").arg(pauseBtn && pauseBtn->isEnabled() ? 1 : 0).arg(pauseBtn ? pauseBtn->text() : QString()));
    const QString cuLogTextFinal = cuLog ? cuLog->toPlainText() : QString();
    // 主窗口自身的离屏抓图（完整、无遮挡、与 DPI 无关）——UI 级视觉证据
    // 注意：grab() 返回的是设备像素（125% 缩放下 1050×655 逻辑 → 1313×819 物理像素）
    const QPixmap winGrab = window.grab();
    winGrab.save(evDir + QStringLiteral("/ui_window.png"));
    const int expectPxW = qRound(window.width() * window.devicePixelRatioF());
    addCheck(QStringLiteral("ui.window_grab"), !winGrab.isNull() && winGrab.width() == expectPxW,
             QStringLiteral("ui_window.png %1x%2（逻辑 %3x%4 @dpr %5）")
                 .arg(winGrab.width())
                 .arg(winGrab.height())
                 .arg(window.width())
                 .arg(window.height())
                 .arg(window.devicePixelRatioF()));

    if (overlay)
        saveCompositeShot(*overlay, evDir + QStringLiteral("/ui_shot_annotated.png"));
    addCheck(QStringLiteral("ui.annotated_png"), QFileInfo::exists(evDir + QStringLiteral("/ui_shot_annotated.png")),
             QStringLiteral("ui_shot_annotated.png"));

    // ---- 悬浮窗（HUD）：语音问答 + computer-use 控制台 ----
    const bool hudFrameless = hud && hud->windowFlags().testFlag(Qt::WindowStaysOnTopHint) &&
                              hud->windowFlags().testFlag(Qt::FramelessWindowHint) &&
                              hud->testAttribute(Qt::WA_TranslucentBackground) &&
                              hud->testAttribute(Qt::WA_ShowWithoutActivating);
    addCheck(QStringLiteral("ui.hud_auto_shown_with_cu"), hudAutoShown && hudFrameless,
             QStringLiteral("VOICECHAT_CU=1 → 悬浮窗随「屏幕操作」自动出现=%1 置顶/无边框/半透明/不抢焦点=%2 位置=%3,%4 %5x%6")
                 .arg(hudAutoShown ? 1 : 0).arg(hudFrameless ? 1 : 0)
                 .arg(hud ? hud->x() : -1).arg(hud ? hud->y() : -1).arg(hud ? hud->width() : -1).arg(hud ? hud->height() : -1));
    const QString hudReply = hud ? hud->lastAssistantText() : QString();
    addCheck(QStringLiteral("ui.hud_mirrors_conversation"), hud && hud->bubbleCount() >= 2 && hudReply.contains(QStringLiteral("完成")),
             QStringLiteral("bubbles=%1 lastAssistant=\"%2\"").arg(hud ? hud->bubbleCount() : -1).arg(hudReply.left(60)));
    addCheck(QStringLiteral("ui.hud_bubbles_not_clipped"), hud && hud->bubblesFit(),
             QStringLiteral("所有可见气泡 height >= heightForWidth(width)：%1").arg(hud && hud->bubblesFit() ? QStringLiteral("是") : QStringLiteral("否（有裁切）")));
    const QStringList hudSteps = hud ? hud->stepsPlain() : QStringList();
    const QString hudStepsJoined = hudSteps.join(QStringLiteral(" | "));
    addCheck(QStringLiteral("ui.hud_task_timeline"),
             hud && !hud->taskLabelText().isEmpty() && hud->stepLabelText().contains(QStringLiteral("已完成")) &&
                 hudStepsJoined.contains(QStringLiteral("成功 circle")) && hudStepsJoined.contains(QStringLiteral("成功 click")) &&
                 hudStepsJoined.contains(QStringLiteral("完成")),
             QStringLiteral("task=\"%1\" step=\"%2\" timeline(%3): %4")
                 .arg(hud ? hud->taskLabelText() : QString(), hud ? hud->stepLabelText() : QString())
                 .arg(hudSteps.size()).arg(hudStepsJoined.left(140)));
    const QPixmap hudPreviewPm = hud && hud->previewLabel() ? hud->previewLabel()->pixmap(Qt::ReturnByValue) : QPixmap();
    addCheck(QStringLiteral("ui.hud_preview_thumbnail"), hud && hud->hasPreview() && !hudPreviewPm.isNull(),
             QStringLiteral("hasPreview=%1 pixmap=%2x%3").arg(hud && hud->hasPreview() ? 1 : 0)
                 .arg(hudPreviewPm.width()).arg(hudPreviewPm.height()));
    // 折叠成胶囊 → 再展开；并抓一张悬浮窗自身渲染图（离屏抓图，不受桌面遮挡影响）
    const int hudHExpanded = hud ? hud->height() : 0;
    int hudHCollapsed = -1;
    bool hudWasCollapsed = false;
    if (hud) {
        hud->toggleCollapsed();
        waitMs(150);
        hudHCollapsed = hud->height();
        hudWasCollapsed = hud->isCollapsed();
    }
    const bool hudCollapsedOk = hud && hudWasCollapsed && hudHCollapsed > 0 && hudHCollapsed < hudHExpanded;
    if (hud) {
        hud->toggleCollapsed();
        waitMs(150);
    }
    const int hudHAfter = hud ? hud->height() : -1;
    const bool hudExpandedOk = hud && !hud->isCollapsed() && hudHAfter >= hudHExpanded - 2;
    addCheck(QStringLiteral("ui.hud_collapse_toggle"), hudCollapsedOk && hudExpandedOk,
             QStringLiteral("展开=%1 → 折叠=%2(isCollapsed=%3) → 再展开=%4(isCollapsed=0)")
                 .arg(hudHExpanded).arg(hudHCollapsed).arg(hudWasCollapsed ? 1 : 0).arg(hudHAfter));
    QPixmap hudGrab;
    if (hud) {
        hud->update();
        QApplication::processEvents();
        waitMs(80);
        hudGrab = hud->grab();
        if (!hudGrab.isNull())
            hudGrab.save(evDir + QStringLiteral("/ui_hud.png"));
    }
    const int hudGrabExpectW = hud ? qRound(hud->width() * hud->devicePixelRatioF()) : -1;
    addCheck(QStringLiteral("ui.hud_grab_png"),
             !hudGrab.isNull() && QFileInfo::exists(evDir + QStringLiteral("/ui_hud.png")) && hudGrab.width() == hudGrabExpectW,
             QStringLiteral("ui_hud.png %1x%2（逻辑 %3x%4 @dpr %5）").arg(hudGrab.width()).arg(hudGrab.height())
                 .arg(hud ? hud->width() : -1).arg(hud ? hud->height() : -1).arg(hud ? hud->devicePixelRatioF() : 0.0));

    // 免提常听状态下的 HUD 呈现：麦克风按钮禁用并显示「免」、免提键高亮、底部提示改为「正在听… 直接说话（免唤醒）」（不再说「点麦克风」/「小乐」）
    bool hudHandsfreeOk = false;
    QString hudHandsfreeDetail;
    if (hud) {
        hud->setHandsfree(true);
        hud->setPhase(QStringLiteral("listening"), QStringLiteral("我在听…直接说话（无需唤醒词）"));
        QApplication::processEvents();
        const QString hfHint = hud->hintText();
        const bool micDisabled = hud->micButton() && !hud->micButton()->isEnabled() &&
                                 hud->micButton()->text() == QStringLiteral("免");
        hudHandsfreeOk = micDisabled && hud->handsfreeButton() && hud->handsfreeButton()->isChecked() &&
                         hud->phaseKey() == QLatin1String("listening") && hfHint.contains(QStringLiteral("正在听")) &&
                         hfHint.contains(QStringLiteral("免唤醒")) && !hfHint.contains(QStringLiteral("点麦克风")) &&
                         !hfHint.contains(QStringLiteral("小乐"));
        hudHandsfreeDetail = QStringLiteral("micEnabled=%1 micText=\"%2\" handsfreeChecked=%3 phase=%4 hint=\"%5\"")
                                 .arg(hud->micButton() && hud->micButton()->isEnabled() ? 1 : 0)
                                 .arg(hud->micButton() ? hud->micButton()->text() : QString())
                                 .arg(hud->handsfreeButton() && hud->handsfreeButton()->isChecked() ? 1 : 0)
                                 .arg(hud->phaseKey(), hfHint);
        // 留一张「免提常听（免唤醒）」形态的 HUD 证据图
        hud->update();
        QApplication::processEvents();
        waitMs(60);
        const QPixmap hfGrab = hud->grab();
        if (!hfGrab.isNull())
            hfGrab.save(evDir + QStringLiteral("/ui_hud_handsfree.png"));
        hud->setHandsfree(false);
        hud->setPhase(QStringLiteral("idle"), QStringLiteral("就绪"));
    }
    addCheck(QStringLiteral("ui.hud_handsfree_state"), hudHandsfreeOk, hudHandsfreeDetail);

    // ---- 全局 Esc 急停（RegisterHotKey 系统热键 + nativeEventFilter → stopTask）----
    bool escRegisteredDuringTask = false;
    bool escStoppedByHotkey = false;
#ifdef Q_OS_WIN
    GlobalEscHotkey *escHot = window.globalEscHotkey();
    const bool escIdMatch = GlobalEscHotkey::isStopHotkeyId(GlobalEscHotkey::stopHotkeyId()) &&
                            !GlobalEscHotkey::isStopHotkeyId(GlobalEscHotkey::stopHotkeyId() + 1);
    auto *cuHint = window.findChild<QLabel *>(QStringLiteral("cuHint"));
    const QString hintText = cuHint ? cuHint->text() : QString();
    addCheck(QStringLiteral("ui.esc_hotkey_idle_unregistered"),
             escHot && !escHot->isRegistered() && escIdMatch && hintText.contains(QStringLiteral("全局")),
             QStringLiteral("escHotkey=%1 任务结束后已注销=%2 hotkeyId=0x%3 匹配校验=%4 cuHint=\"%5\"")
                 .arg(escHot ? 1 : 0)
                 .arg(escHot && !escHot->isRegistered() ? 1 : 0)
                 .arg(GlobalEscHotkey::stopHotkeyId(), 0, 16)
                 .arg(escIdMatch ? 1 : 0)
                 .arg(hintText));

    // 再启动一次任务：在 taskStarted 瞬间（MainWindow 槽已注册热键）向本线程投递系统同款 WM_HOTKEY 消息 →
    // nativeEventFilter → triggered → stopTask("Esc 全局急停")。等价于「任务运行中按下已注册的全局 Esc」。
    QString escSummary;
    bool escOk = true;
    int escFinishCount = 0;
    QEventLoop escWait;
    auto escConn1 = QObject::connect(loop, &ComputerUseLoop::taskStarted, [&](const QString &) {
        escRegisteredDuringTask = escHot && escHot->isRegistered();
        PostThreadMessageW(GetCurrentThreadId(), WM_HOTKEY, WPARAM(GlobalEscHotkey::stopHotkeyId()),
                           LPARAM((0u << 16) | 0x1Bu));
    });
    auto escConn2 = QObject::connect(loop, &ComputerUseLoop::finished, [&](bool ok, const QString &summary) {
        if (escFinishCount == 0) {
            escFinishCount = 1;
            escOk = ok;
            escSummary = summary;
            escWait.quit();
        }
    });
    window.submitText(QStringLiteral("点击屏幕上的目标按钮并在按钮上画圈标注"));
    {
        QTimer::singleShot(10000, &escWait, &QEventLoop::quit);
        if (escFinishCount == 0)
            escWait.exec();
    }
    waitMs(300);
    QObject::disconnect(escConn1);
    QObject::disconnect(escConn2);
    escStoppedByHotkey = escFinishCount == 1 && !escOk && escSummary.contains(QStringLiteral("Esc 全局急停")) &&
                         escHot && !escHot->isRegistered();
    addCheck(QStringLiteral("ui.esc_hotkey_registered_during_task"), escRegisteredDuringTask,
             QStringLiteral("taskStarted 时 isRegistered()=%1 lastError=%2")
                 .arg(escRegisteredDuringTask ? 1 : 0)
                 .arg(escHot ? escHot->lastError() : -1));
    addCheck(QStringLiteral("ui.esc_hotkey_stops_task"), escStoppedByHotkey,
             QStringLiteral("finish=%1 ok=%2 summary=%3 结束后已注销=%4")
                 .arg(escFinishCount)
                 .arg(escOk ? 1 : 0)
                 .arg(escSummary)
                 .arg(escHot && !escHot->isRegistered() ? 1 : 0));
#endif

    // ---- 悬浮窗控制台驱动第三场任务：悬浮窗输入行回车提交 → 暂停（▼变▶）→ 继续 → 停止按钮 ----
    int hudFinishCount = 0;
    bool hudTaskOk = true;
    QString hudTaskSummary;
    bool hudPausedSeen = false;
    bool hudResumedSeen = false;
    bool hudPauseTextOk = false;
    bool hudStopEnabledInTask = false;
    bool hudStopEnabledAfter = false;
    bool hudInputCleared = false;
    int hudPauseClicks = 0;
    int hudStopClicks = 0;
    {
        QEventLoop hw;
        auto cStep = QObject::connect(loop, &ComputerUseLoop::stepStarted, [&](int step, const QSize &) {
            if (step == 1 && hud && hud->stopButton() && hud->stopButton()->isEnabled() && !hudPausedSeen) {
                hudStopEnabledInTask = true;
                QTimer::singleShot(90, hud->pauseButton(), [&]() {
                    ++hudPauseClicks;
                    hud->pauseButton()->click();
                });
            }
        });
        auto cPause = QObject::connect(loop, &ComputerUseLoop::pausedChanged, [&](bool paused) {
            if (!hud)
                return;
            if (paused && !hudPausedSeen) {
                hudPausedSeen = true;
                hudPauseTextOk = hud->pauseButton() && hud->pauseButton()->text() == QStringLiteral("继续") &&
                                 hud->phaseKey() == QStringLiteral("paused");
                QTimer::singleShot(240, hud->pauseButton(), [&]() {
                    ++hudPauseClicks;
                    hud->pauseButton()->click();
                });
            } else if (!paused && hudPausedSeen && !hudResumedSeen) {
                hudResumedSeen = true;
                // 恢复后立刻用悬浮窗「停止」按钮收尾（避免 mock 太快自然跑完）
                QTimer::singleShot(20, hud->stopButton(), [&]() {
                    ++hudStopClicks;
                    hud->stopButton()->click();
                });
            }
        });
        auto cFin = QObject::connect(loop, &ComputerUseLoop::finished, [&](bool ok, const QString &summary) {
            if (hudFinishCount == 0) {
                hudFinishCount = 1;
                hudTaskOk = ok;
                hudTaskSummary = summary;
                hw.quit();
            }
        });
        if (hud && hud->inputLine()) {
            hud->inputLine()->setText(QStringLiteral("点击屏幕上的目标按钮并在按钮上画圈标注"));
            QMetaObject::invokeMethod(hud->inputLine(), "returnPressed");
            hudInputCleared = hud->inputLine()->text().isEmpty();
        }
        QTimer::singleShot(20000, &hw, &QEventLoop::quit);
        if (hudFinishCount == 0)
            hw.exec();
        waitMs(300);
        QObject::disconnect(cStep);
        QObject::disconnect(cPause);
        QObject::disconnect(cFin);
        hudStopEnabledAfter = hud && hud->stopButton() && !hud->stopButton()->isEnabled();
    }
    addCheck(QStringLiteral("ui.hud_input_submits_task"), hudInputCleared && hudFinishCount == 1,
             QStringLiteral("悬浮窗输入行回车 → 任务启动=%1 输入框已清空=%2 finish=%3")
                 .arg(hudFinishCount == 1 ? 1 : 0).arg(hudInputCleared ? 1 : 0).arg(hudFinishCount));
    addCheck(QStringLiteral("ui.hud_pause_button"), hudPausedSeen && hudResumedSeen && hudPauseTextOk,
             QStringLiteral("paused=%1（按钮变「继续」且 phase=paused=%2）resumed=%3 pauseClicks=%4")
                 .arg(hudPausedSeen ? 1 : 0).arg(hudPauseTextOk ? 1 : 0).arg(hudResumedSeen ? 1 : 0).arg(hudPauseClicks));
    addCheck(QStringLiteral("ui.hud_stop_button"),
             hudStopEnabledInTask && hudStopEnabledAfter && hudStopClicks == 1 && hudFinishCount == 1 && !hudTaskOk &&
                 hudTaskSummary.contains(QStringLiteral("悬浮窗")),
             QStringLiteral("任务中停止键可用=%1 结束后复位=%2 stopClicks=%3 finish=%4 ok=%5 summary=%6")
                 .arg(hudStopEnabledInTask ? 1 : 0).arg(hudStopEnabledAfter ? 1 : 0).arg(hudStopClicks)
                 .arg(hudFinishCount).arg(hudTaskOk ? 1 : 0).arg(hudTaskSummary));

    const bool allOk = [&]() {
        for (const Check &c : checks)
            if (!c.ok)
                return false;
        return true;
    }();

    QJsonArray chkArr;
    for (const Check &c : checks)
        chkArr.append(QJsonObject{{QStringLiteral("name"), c.name}, {QStringLiteral("ok"), c.ok}, {QStringLiteral("detail"), c.detail}});
    QJsonObject res;
    res[QStringLiteral("time")] = QDateTime::currentDateTime().toString(Qt::ISODate);
    res[QStringLiteral("endpoint")] = endpoint.toString();
    res[QStringLiteral("target_screenshot_pixel")] = QJsonArray{nxI, nyI};
    res[QStringLiteral("model_frame")] = QStringLiteral("%1x%2").arg(modelSz.width()).arg(modelSz.height());
    res[QStringLiteral("all_pass")] = allOk;
    res[QStringLiteral("checks")] = chkArr;
    res[QStringLiteral("session")] = session;
    res[QStringLiteral("steps")] = stepsAtUi1;
    res[QStringLiteral("clicks")] = clicksAtUi1;
    res[QStringLiteral("steps_note")] = QStringLiteral("第一场任务（用户路径）结束瞬间的快照；之后还有 Esc 全局急停 / 悬浮窗控制台两场验证任务不计入");
    res[QStringLiteral("task1_attempts")] = task1Attempts;
    res[QStringLiteral("frames")] = frames;
    res[QStringLiteral("events_lines")] = events;
    res[QStringLiteral("cu_log")] = cuLogTextFinal;
    res[QStringLiteral("preview_pixmap")] = QStringLiteral("%1x%2").arg(previewPm.width()).arg(previewPm.height());
    res[QStringLiteral("step_label")] = stepText;
    res[QStringLiteral("esc_hotkey")] = QJsonObject{{QStringLiteral("registered_during_task"), escRegisteredDuringTask},
                                                   {QStringLiteral("stopped_task_by_wm_hotkey"), escStoppedByHotkey}};
    res[QStringLiteral("hud")] = QJsonObject{
        {QStringLiteral("auto_shown_with_cu"), hudAutoShown},
        {QStringLiteral("frameless_topmost_translucent"), hudFrameless},
        {QStringLiteral("geometry"), hud ? QStringLiteral("%1,%2 %3x%4").arg(hud->x()).arg(hud->y()).arg(hud->width()).arg(hud->height()) : QString()},
        {QStringLiteral("bubbles"), hud ? hud->bubbleCount() : -1},
        {QStringLiteral("task_timeline_lines"), hudSteps.size()},
        {QStringLiteral("hud_grab"), hudGrab.isNull() ? QString() : QStringLiteral("%1x%2").arg(hudGrab.width()).arg(hudGrab.height())},
        {QStringLiteral("input_submitted_task"), hudInputCleared && hudFinishCount == 1},
        {QStringLiteral("pause_button_cycle"), hudPausedSeen && hudResumedSeen && hudPauseTextOk},
        {QStringLiteral("stop_button_stopped_task"), hudStopClicks == 1 && hudFinishCount == 1 && !hudTaskOk},
    };
    {
        QScreen *scr = QGuiApplication::primaryScreen();
        const QRect lg = scr ? scr->geometry() : QRect();
        res[QStringLiteral("logical_screen")] = QStringLiteral("%1x%2").arg(lg.width()).arg(lg.height());
        res[QStringLiteral("dpr")] = scr ? scr->devicePixelRatio() : 1.0;
        res[QStringLiteral("window_geometry")] = windowGeom;
    }

    QFile rf(evDir + QStringLiteral("/cu_uiselftest_result.json"));
    if (rf.open(QIODevice::WriteOnly)) {
        rf.write(QJsonDocument(res).toJson(QJsonDocument::Indented));
        rf.close();
    }
    QFile::remove(evDir + QStringLiteral("/ui_events.jsonl"));
    QFile::remove(evDir + QStringLiteral("/ui_history.txt"));
    QFile::copy(session + QStringLiteral("/events.jsonl"), evDir + QStringLiteral("/ui_events.jsonl"));
    QFile::copy(session + QStringLiteral("/history.txt"), evDir + QStringLiteral("/ui_history.txt"));

    window.close();
    sandbox.hide();

    out << "[cu-ui] RESULT: " << (allOk ? "PASS" : "FAIL") << QStringLiteral("  （%1 项检查）\n").arg(checks.size());
    out.flush();
    return allOk ? 0 : 1;
}

// ============================================================================
// --cu-live-selftest [endpoint] [model] [apikey]：真实视觉大模型联网端到端自检（不 mock）
//   - loop / OpenAIChatClient / SSE / DSL / SendInput / 批注层 / 会话存储全部与正式运行同一条路径
//   - 只有「模型」是真的：视觉模型（如 DeepSeek-V4.1-Flash，deepseek-flash）自己看整屏截图、算模型截图像素坐标，
//     决定 circle / click / label / say / done
//   - 用来回答「真实视觉模型（不是 mock）能不能把这一套跑通」这个问题
// ============================================================================
int runComputerUseLiveSelfTest(const QStringList &args)
{
    QTextStream out(stdout);
    ScreenCapture::enableDpiAwareness();
    const QRect phys = ScreenCapture::physicalDesktopRect();

    QString evDir = QDir(QCoreApplication::applicationDirPath())
                        .absoluteFilePath(QStringLiteral("../evindence/e2e"));
    const int ei = args.indexOf(QStringLiteral("--cu-evidence"));
    if (ei >= 0 && ei + 1 < args.size())
        evDir = args.at(ei + 1);
    evDir = QDir(evDir).absolutePath();
    QDir().mkpath(evDir);

    QString endpoint = QStringLiteral("https://api.deepseek.com/v1/chat/completions");
    QString model = QStringLiteral("deepseek-flash");
    QString apiKey = qEnvironmentVariable("VOICECHAT_LLM_APIKEY");
    {
        const int li = args.indexOf(QStringLiteral("--cu-live-selftest"));
        QStringList vals;
        for (int i = li + 1; li >= 0 && i < args.size(); ++i) {
            const QString a = args.at(i);
            if (a == QLatin1String("--cu-evidence")) {
                ++i;
                continue;
            }
            if (a.startsWith(QStringLiteral("--")))
                break;
            vals << a;
        }
        if (vals.size() > 0)
            endpoint = vals.at(0);
        if (vals.size() > 1)
            model = vals.at(1);
        if (vals.size() > 2)
            apiKey = vals.at(2);
    }
    if (apiKey.isEmpty()) {
        out << "[cu-live] 缺少 API Key：请用 `--cu-live-selftest <endpoint> <model> <apikey>` 或环境变量 VOICECHAT_LLM_APIKEY 传入\n";
        out.flush();
        return 2;
    }

    QVector<Check> checks;
    auto addCheck = [&](const QString &name, bool ok, const QString &detail) {
        checks.append({name, ok, detail});
        out << "  [" << (ok ? "PASS" : "FAIL") << "] " << name << (detail.isEmpty() ? QString() : QStringLiteral(" — ") + detail)
            << "\n";
        out.flush();
    };

    // 沙箱目标窗口：左上角置顶（与离线自测同一个窗口：蓝色大按钮「目标按钮 · Target」+ clicked 计数 + 输入框）
    SandboxWindow win;
    win.showOnTop();
    waitMs(700);
    const QPoint cphys = win.buttonCenterPhysical();
    out << "[cu-live] physical desktop=" << phys.width() << "x" << phys.height() << " target button center physical=("
        << cphys.x() << "," << cphys.y() << ") model=" << model << " key.len=" << apiKey.size() << "\n";
    out.flush();

    ScreenOverlay overlay;
    overlay.ensureOnDesktop();
    waitMs(400);

    const QString task = QStringLiteral(
        "请操作屏幕上左上角那个写着「VoiceChat · computer-use 自测目标窗口」的窗口：\n"
        "1) 先用 circle 在这个窗口的蓝色大按钮「目标按钮 · Target」上画一个红色圆圈标注（这一步只画圈，不要点任何东西）；\n"
        "2) 再用 click 真实点击这个蓝色按钮一次；\n"
        "3) 再用 label 在按钮上/旁边写一句「已点击」；\n"
        "4) 最后用 done 结束。\n"
        "补充约束：只允许操作这个自测窗口里的蓝色按钮，不要点击任务栏、桌面或其它窗口；整段任务只用 circle / click / label / done 这四种动作，"
        "不要按 Esc、不要用 hotkey / alt+tab 切换窗口，也不要打开其它程序。只输出动作 DSL 行，不要输出解释性文字。");

    ComputerUseLoop loop;
    loop.setOverlay(&overlay);
    loop.setRunsRoot(evDir + QStringLiteral("/runs-live"));
    loop.setMaxSteps(8);
    loop.setSettleMs(300); // 参考 MiniSkydive 默认 180ms，live 自检留 300ms 让界面反应落定
    loop.setAnnotateEnabled(true);
    loop.setLlmConfig(QUrl(endpoint), model, apiKey);

    bool lastOk = false;
    QString lastSummary;
    int finishCount = 0;
    int stepStartedCount = 0;
    QEventLoop *waitLoop = nullptr;
    QStringList actionLog;
    QObject::connect(&loop, &ComputerUseLoop::finished, [&](bool ok, const QString &summary) {
        lastOk = ok;
        lastSummary = summary;
        ++finishCount;
        if (waitLoop)
            waitLoop->quit();
    });
    QObject::connect(&loop, &ComputerUseLoop::stepStarted, [&](int step, const QSize &sz) {
        ++stepStartedCount;
        out << "  [step " << step << "] frame " << sz.width() << "x" << sz.height() << " → 请求真实视觉模型…\n";
        out.flush();
    });
    QObject::connect(&loop, &ComputerUseLoop::actionExecuted, [&](const QString &line, bool ok, const QString &detail) {
        actionLog.append(QStringLiteral("%1 %2 — %3").arg(ok ? QStringLiteral("OK") : QStringLiteral("FAIL"), line, detail));
        out << "    action: " << (ok ? "OK  " : "FAIL") << " " << line << " — " << detail << "\n";
        out.flush();
    });
    QObject::connect(&loop, &ComputerUseLoop::assistantSpeech, [&](const QString &t) {
        out << "    say: " << t << "\n";
        out.flush();
    });

    QElapsedTimer timer;
    timer.start();
    win.bringToFront();
    waitMs(150);
    {
        QEventLoop wl;
        waitLoop = &wl;
        QTimer::singleShot(180000, &wl, &QEventLoop::quit); // 真实视觉模型（带推理）单步可能十几秒，给足 3 分钟
        const int before = finishCount;
        loop.startTask(task);
        if (finishCount == before)
            wl.exec();
        waitLoop = nullptr;
    }
    const int elapsedMs = int(timer.elapsed());
    waitMs(300); // 等主界面/事件落稳（批注此时仍在 2s 停留期内）

    const QString session = loop.sessionDir();
    const int frames = countFiles(session + QStringLiteral("/frames"), QStringLiteral("*.jpg"));
    const int events = countLines(session + QStringLiteral("/events.jsonl"));
    const QString evText = readAllText(session + QStringLiteral("/events.jsonl"));
    const int parseErrors = evText.count(QStringLiteral("\"kind\":\"action.parse_error\""));
    const int inkAtFinish = overlay.inkCount();
    const bool visibleAtFinish = overlay.isVisible();
    saveCompositeShot(overlay, evDir + QStringLiteral("/live_shot_annotated.png"));

    addCheck(QStringLiteral("live.loop_finished_ok"), lastOk && !lastSummary.isEmpty(),
             QStringLiteral("ok=%1 summary=%2 steps=%3 elapsed=%4ms").arg(lastOk ? 1 : 0).arg(lastSummary).arg(loop.step()).arg(elapsedMs));
    addCheck(QStringLiteral("live.button_clicked"), win.clicks >= 1, QStringLiteral("clicks=%1（真实 SendInput，由视觉模型自己定位按钮）").arg(win.clicks));
    addCheck(QStringLiteral("live.overlay_ink"), inkAtFinish >= 1 && visibleAtFinish,
             QStringLiteral("inkCount=%1（circle/label 由视觉模型自己给的截图像素坐标绘制）").arg(inkAtFinish));
    addCheck(QStringLiteral("live.multi_step"), loop.step() >= 2 && stepStartedCount >= 2,
             QStringLiteral("steps=%1 stepStarted=%2（至少 1 步动作 + 1 步复核）").arg(loop.step()).arg(stepStartedCount));
    addCheck(QStringLiteral("live.frames_saved"), frames >= 2, QStringLiteral("frames=%1").arg(frames));
    addCheck(QStringLiteral("live.session_store"), events >= 8,
             QStringLiteral("events=%1 parse_errors=%2 dir=%3").arg(events).arg(parseErrors).arg(session));
    // 只有「文件存在 + 保存瞬间批注层里真的有笔迹且可见」才算数（之前只查文件存在，ink=0 的失败场景也会 PASS）
    addCheck(QStringLiteral("live.annotated_png"),
             QFileInfo::exists(evDir + QStringLiteral("/live_shot_annotated.png")) && inkAtFinish >= 1 && visibleAtFinish,
             QStringLiteral("live_shot_annotated.png（存在 + 保存时批注可见 ink=%1 visible=%2）")
                 .arg(inkAtFinish)
                 .arg(visibleAtFinish ? 1 : 0));

    waitMs(2400); // 超过 kOverlayLingerMs(2000)：批注应被自动清除、批注层隐藏
    addCheck(QStringLiteral("live.overlay_cleaned_after_finish"), overlay.inkCount() == 0 && !overlay.isVisible(),
             QStringLiteral("inkAfterLinger=%1 hidden=%2").arg(overlay.inkCount()).arg(overlay.isVisible() ? 0 : 1));

    const bool allOk = [&]() {
        for (const Check &c : checks)
            if (!c.ok)
                return false;
        return true;
    }();

    QJsonArray chkArr;
    for (const Check &c : checks)
        chkArr.append(QJsonObject{{QStringLiteral("name"), c.name}, {QStringLiteral("ok"), c.ok}, {QStringLiteral("detail"), c.detail}});
    QJsonObject res;
    res[QStringLiteral("time")] = QDateTime::currentDateTime().toString(Qt::ISODate);
    res[QStringLiteral("endpoint")] = endpoint;
    res[QStringLiteral("model")] = model;
    res[QStringLiteral("screen")] = QStringLiteral("%1x%2").arg(phys.width()).arg(phys.height());
    res[QStringLiteral("target_physical")] = QJsonArray{cphys.x(), cphys.y()};
    res[QStringLiteral("all_pass")] = allOk;
    res[QStringLiteral("checks")] = chkArr;
    res[QStringLiteral("session")] = session;
    res[QStringLiteral("elapsed_ms")] = elapsedMs;
    res[QStringLiteral("steps")] = loop.step();
    res[QStringLiteral("clicks")] = win.clicks;
    res[QStringLiteral("frames")] = frames;
    res[QStringLiteral("events_lines")] = events;
    res[QStringLiteral("parse_errors")] = parseErrors;
    res[QStringLiteral("ink_at_finish")] = inkAtFinish;
    res[QStringLiteral("actions")] = QJsonArray::fromStringList(actionLog);
    QFile rf(evDir + QStringLiteral("/cu_liveselftest_result.json"));
    if (rf.open(QIODevice::WriteOnly)) {
        rf.write(QJsonDocument(res).toJson(QJsonDocument::Indented));
        rf.close();
    }
    QFile::remove(evDir + QStringLiteral("/live_events.jsonl"));
    QFile::remove(evDir + QStringLiteral("/live_history.txt"));
    QFile::copy(session + QStringLiteral("/events.jsonl"), evDir + QStringLiteral("/live_events.jsonl"));
    QFile::copy(session + QStringLiteral("/history.txt"), evDir + QStringLiteral("/live_history.txt"));

    overlay.clearAll();
    overlay.hide();
    win.hide();

    out << "[cu-live] RESULT: " << (allOk ? "PASS" : "FAIL") << QStringLiteral("  （%1 项检查）\n").arg(checks.size());
    out.flush();
    return allOk ? 0 : 1;
}