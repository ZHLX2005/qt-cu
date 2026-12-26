#include "HudWindow.h"

#include <QFontMetrics>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QMoveEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStyle>
#include <QTextBrowser>
#include <QTimer>
#include <QVBoxLayout>

#include <cstdio>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011 // Win10 2004+：窗口对 BitBlt/PrintWindow 等屏幕捕获不可见
#endif
#endif

namespace {

constexpr int kHudWidth = 432;
constexpr int kHeaderZone = 50; // 顶部可拖动区域高度

QString shortPhaseText(const QString &key)
{
    if (key == QLatin1String("standby"))
        return QStringLiteral("待唤醒");
    if (key == QLatin1String("listening"))
        return QStringLiteral("正在听…");
    if (key == QLatin1String("recognizing"))
        return QStringLiteral("识别中…");
    if (key == QLatin1String("thinking"))
        return QStringLiteral("思考中…");
    if (key == QLatin1String("speaking"))
        return QStringLiteral("播报中…");
    if (key == QLatin1String("acting"))
        return QStringLiteral("屏幕操作中");
    if (key == QLatin1String("paused"))
        return QStringLiteral("已暂停");
    if (key == QLatin1String("error"))
        return QStringLiteral("出错了");
    return QStringLiteral("就绪");
}

QString dotColor(const QString &key)
{
    if (key == QLatin1String("listening"))
        return QStringLiteral("#38bdf8");
    if (key == QLatin1String("recognizing"))
        return QStringLiteral("#a78bfa");
    if (key == QLatin1String("thinking"))
        return QStringLiteral("#818cf8");
    if (key == QLatin1String("speaking"))
        return QStringLiteral("#34d399");
    if (key == QLatin1String("acting"))
        return QStringLiteral("#f59e0b");
    if (key == QLatin1String("paused"))
        return QStringLiteral("#fbbf24");
    if (key == QLatin1String("error"))
        return QStringLiteral("#f87171");
    return QStringLiteral("#64748b");
}

} // namespace

HudWindow::HudWindow(QWidget *parent)
    : QWidget(parent)
{
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating); // 弹出悬浮窗不抢当前窗口焦点（任务进行中也不打断用户）
    setObjectName(QStringLiteral("hudRoot"));
    setWindowTitle(QStringLiteral("VoiceChat 悬浮助手"));
    setFixedWidth(kHudWidth);
    setCursor(Qt::ArrowCursor);

    buildUi();
    setPhase(QStringLiteral("idle"), QStringLiteral("就绪"));

    // 恢复上次拖动的位置（只读；只有用户真的拖过才写回，见 savePosition）
    QSettings s(QCoreApplication::applicationDirPath() + QStringLiteral("/config.ini"), QSettings::IniFormat);
    const QVariant px = s.value(QStringLiteral("hud/x"));
    const QVariant py = s.value(QStringLiteral("hud/y"));
    if (px.isValid() && py.isValid()) {
        m_restoringPos = true;
        move(px.toInt(), py.toInt());
        m_restoringPos = false;
        ensureOnScreen();
    } else {
        placeDefault();
    }
}

HudWindow::~HudWindow() = default;

// ---------------------------------------------------------------- 构建界面

void HudWindow::buildUi()
{
    setStyleSheet(QStringLiteral(R"QSS(
QWidget#hudRoot { background: transparent; }
QLabel { background: transparent; }
QLabel#hudLogo { background: qlineargradient(x1:0,y1:0,x2:1,y2:1, stop:0 #6366f1, stop:1 #0ea5e9);
                 color: #ffffff; font-weight: 800; font-size: 13px; border-radius: 7px; }
QLabel#hudTitle { color: #f8fafc; font-size: 13px; font-weight: 700; }
QLabel#hudPhase { color: #e2e8f0; font-size: 12px; font-weight: 600; }
QLabel#hudHint { color: #e2e8f0; font-size: 12px; font-weight: 600; }
QLabel#hudSub { color: #7c8ba1; font-size: 11px; }
QLabel#hudTaskLabel { color: #fde68a; font-size: 12px; font-weight: 700; }
QLabel#hudStepLabel { color: #fcd34d; font-size: 11px; }
QPushButton { background: rgba(255,255,255,0.08); border: 1px solid rgba(255,255,255,0.10); border-radius: 9px;
              color: #e2e8f0; font-size: 12px; font-weight: 600; padding: 3px 7px; }
QPushButton:hover { background: rgba(255,255,255,0.16); }
QPushButton:pressed { background: rgba(255,255,255,0.24); }
QPushButton:disabled { color: rgba(226,232,240,0.30); background: rgba(255,255,255,0.04); border-color: rgba(255,255,255,0.05); }
QPushButton#hudCuBtn { padding: 3px 8px; }
QPushButton#hudCuBtn:checked { background: rgba(180,83,9,0.92); border: 1px solid #f59e0b; color: #fff7ed; }
QPushButton#hudIconBtn { padding: 0; min-width: 26px; max-width: 26px; min-height: 26px; max-height: 26px; }
QPushButton#hudSettingsBtn { padding: 0; min-width: 36px; max-width: 36px; min-height: 26px; max-height: 26px; }
QPushButton#hudCloseBtn { padding: 0; min-width: 26px; max-width: 26px; min-height: 26px; max-height: 26px; }
QPushButton#hudCloseBtn:hover { background: rgba(220,38,38,0.85); color: #ffffff; }
QPushButton#hudPauseBtn { background: rgba(245,158,11,0.22); border: 1px solid rgba(251,191,36,0.50); color: #fde68a; }
QPushButton#hudPauseBtn:hover { background: rgba(245,158,11,0.36); }
QPushButton#hudPauseBtn:disabled { background: rgba(255,255,255,0.04); border-color: rgba(255,255,255,0.05); color: rgba(226,232,240,0.30); }
QPushButton#hudStopBtn { background: rgba(220,38,38,0.88); border: 1px solid rgba(248,113,113,0.65); color: #ffffff; font-weight: 700; padding: 4px 12px; }
QPushButton#hudStopBtn:hover { background: #dc2626; }
QPushButton#hudStopBtn:disabled { background: rgba(255,255,255,0.05); border-color: rgba(255,255,255,0.06); color: rgba(226,232,240,0.30); }
QPushButton#hudMicBtn { background: qlineargradient(x1:0,y1:0,x2:1,y2:1, stop:0 #6366f1, stop:1 #0ea5e9);
                        border: none; border-radius: 23px; color: #ffffff; font-weight: 800; font-size: 17px; padding: 0; }
QPushButton#hudMicBtn:hover { background: qlineargradient(x1:0,y1:0,x2:1,y2:1, stop:0 #4f46e5, stop:1 #0284c7); }
QPushButton#hudMicBtn:pressed { background: #4338ca; }
QPushButton#hudMicBtn[recording="true"] { background: qlineargradient(x1:0,y1:0,x2:1,y2:1, stop:0 #ef4444, stop:1 #b91c1c); }
QPushButton#hudMicBtn:disabled { background: rgba(255,255,255,0.08); color: #94a3b8; }
QPushButton#hudHandsfreeBtn:checked { background: rgba(16,185,129,0.28); border: 1px solid rgba(52,211,153,0.65); color: #a7f3d0; }
QPushButton#hudMainBtn { padding: 4px 8px; }
QLineEdit#hudInput { background: rgba(255,255,255,0.06); border: 1px solid rgba(255,255,255,0.10); border-radius: 12px;
                     padding: 6px 10px; color: #f1f5f9; font-size: 12px; selection-background-color: #6366f1; }
QLineEdit#hudInput:focus { border: 1px solid #818cf8; background: rgba(255,255,255,0.10); }
QFrame#hudChatCard { background: rgba(255,255,255,0.055); border: 1px solid rgba(255,255,255,0.08); border-radius: 14px; }
QFrame#hudTaskCard { background: rgba(245,158,11,0.08); border: 1px solid rgba(251,191,36,0.30); border-radius: 14px; }
QScrollArea { background: transparent; border: none; }
QScrollArea > QWidget > QWidget { background: transparent; }
QTextBrowser#hudSteps { background: transparent; border: none; color: #e2e8f0; font-size: 11px; }
QProgressBar#hudProgress { background: rgba(255,255,255,0.12); border: none; border-radius: 2px; }
QProgressBar#hudProgress::chunk { background: qlineargradient(x1:0,y1:0,x2:1,y2:0, stop:0 #f59e0b, stop:1 #fbbf24); border-radius: 2px; }
QLabel#hudPreview { background: #0b1220; border-radius: 8px; color: #64748b; font-size: 10px; }
)QSS"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(14, 10, 14, 12);
    root->setSpacing(8);

    // ---------------- 顶栏（可拖动） ----------------
    auto *header = new QHBoxLayout();
    header->setSpacing(6);
    auto *logo = new QLabel(QStringLiteral("V"), this);
    logo->setObjectName(QStringLiteral("hudLogo"));
    logo->setFixedSize(22, 22);
    logo->setAlignment(Qt::AlignCenter);
    logo->setAttribute(Qt::WA_TransparentForMouseEvents);
    header->addWidget(logo);

    auto *title = new QLabel(QStringLiteral("VoiceChat"), this);
    title->setObjectName(QStringLiteral("hudTitle"));
    title->setAttribute(Qt::WA_TransparentForMouseEvents);
    header->addWidget(title);

    m_phaseDot = new QLabel(this);
    m_phaseDot->setFixedSize(8, 8);
    m_phaseDot->setStyleSheet(QStringLiteral("background:#64748b; border-radius:4px;"));
    m_phaseDot->setAttribute(Qt::WA_TransparentForMouseEvents);
    header->addSpacing(2);
    header->addWidget(m_phaseDot);

    m_phaseLabel = new QLabel(QStringLiteral("就绪"), this);
    m_phaseLabel->setObjectName(QStringLiteral("hudPhase"));
    m_phaseLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
    header->addWidget(m_phaseLabel);
    header->addStretch(1);

    m_cuBtn = new QPushButton(QStringLiteral("屏幕"), this);
    m_cuBtn->setObjectName(QStringLiteral("hudCuBtn"));
    m_cuBtn->setCheckable(true);
    m_cuBtn->setToolTip(QStringLiteral("屏幕操作开关：开启后，下一条语音/文字直接交给 computer-use（看屏幕 → 点击/打字 → 画圈批注）"));
    m_cuBtn->setCursor(Qt::PointingHandCursor);
    header->addWidget(m_cuBtn);

    m_pauseBtn = new QPushButton(QStringLiteral("暂停"), this);
    m_pauseBtn->setObjectName(QStringLiteral("hudPauseBtn"));
    m_pauseBtn->setFixedSize(40, 26);
    m_pauseBtn->setEnabled(false);
    m_pauseBtn->setToolTip(QStringLiteral("软暂停 / 继续（等同于开口打断）"));
    m_pauseBtn->setCursor(Qt::PointingHandCursor);
    header->addWidget(m_pauseBtn);

    m_settingsBtn = new QPushButton(QStringLiteral("设置"), this);
    m_settingsBtn->setObjectName(QStringLiteral("hudSettingsBtn"));
    m_settingsBtn->setToolTip(QStringLiteral("打开主窗口的设置"));
    m_settingsBtn->setCursor(Qt::PointingHandCursor);
    header->addWidget(m_settingsBtn);

    m_collapseBtn = new QPushButton(QStringLiteral("–"), this);
    m_collapseBtn->setObjectName(QStringLiteral("hudIconBtn"));
    m_collapseBtn->setToolTip(QStringLiteral("折叠成胶囊 / 展开（也可双击顶栏）"));
    m_collapseBtn->setCursor(Qt::PointingHandCursor);
    header->addWidget(m_collapseBtn);

    m_closeBtn = new QPushButton(QStringLiteral("×"), this);
    m_closeBtn->setObjectName(QStringLiteral("hudCloseBtn"));
    m_closeBtn->setToolTip(QStringLiteral("收起悬浮窗（主窗口「悬浮窗」按钮可重新打开）"));
    m_closeBtn->setCursor(Qt::PointingHandCursor);
    header->addWidget(m_closeBtn);
    root->addLayout(header);

    // ---------------- 主体（折叠时整块隐藏） ----------------
    m_body = new QWidget(this);
    // 注意：不要给 m_body 设 setStyleSheet("background: transparent")——父级样式表会级联覆盖子按钮的
    // 背景（实测会让麦克风圆形渐变按钮只剩下一个纯文字/图标）。普通 QWidget 默认就不画背景。
    auto *bodyLay = new QVBoxLayout(m_body);
    bodyLay->setContentsMargins(0, 0, 0, 0);
    bodyLay->setSpacing(8);

    // 对话气泡（真圆角气泡，深色卡片里的浅色 AI 气泡 / 靛蓝用户气泡）
    m_chatCard = new QFrame(m_body);
    m_chatCard->setObjectName(QStringLiteral("hudChatCard"));
    auto *cl = new QVBoxLayout(m_chatCard);
    cl->setContentsMargins(6, 6, 6, 6);
    cl->setSpacing(0);
    m_chatScroll = new QScrollArea(m_chatCard);
    m_chatScroll->setWidgetResizable(true);
    m_chatScroll->setFrameShape(QFrame::NoFrame);
    m_chatScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_chatScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_chatScroll->setFixedHeight(132);
    m_msgHost = new QWidget(m_chatScroll);
    m_msgLay = new QVBoxLayout(m_msgHost);
    m_msgLay->setContentsMargins(2, 2, 2, 2);
    m_msgLay->setSpacing(6);
    m_msgLay->addStretch(1);
    m_chatScroll->setWidget(m_msgHost);
    cl->addWidget(m_chatScroll);
    m_chatPlaceholder = new QLabel(QStringLiteral("对我说话，答案会显示在这里。\n例：今天适合去哪儿玩？ / 打开「屏幕」后说：帮我把这个按钮点一下"), m_msgHost);
    m_chatPlaceholder->setWordWrap(true);
    m_chatPlaceholder->setStyleSheet(QStringLiteral("color:#7c8ba1; font-size:12px; padding:10px 8px;"));
    m_msgLay->insertWidget(0, m_chatPlaceholder);
    bodyLay->addWidget(m_chatCard);

    // 屏幕操作（computer-use）任务面板
    m_taskCard = new QFrame(m_body);
    m_taskCard->setObjectName(QStringLiteral("hudTaskCard"));
    m_taskCard->setVisible(false);
    auto *tl = new QVBoxLayout(m_taskCard);
    tl->setContentsMargins(10, 8, 10, 8);
    tl->setSpacing(6);
    auto *taskRow = new QHBoxLayout();
    taskRow->setSpacing(6);
    m_taskLabel = new QLabel(m_taskCard);
    m_taskLabel->setObjectName(QStringLiteral("hudTaskLabel"));
    taskRow->addWidget(m_taskLabel, 1);
    m_stepLabel = new QLabel(QStringLiteral("空闲"), m_taskCard);
    m_stepLabel->setObjectName(QStringLiteral("hudStepLabel"));
    taskRow->addWidget(m_stepLabel);
    m_stopBtn = new QPushButton(QStringLiteral("停止"), m_taskCard);
    m_stopBtn->setObjectName(QStringLiteral("hudStopBtn"));
    m_stopBtn->setEnabled(false);
    m_stopBtn->setCursor(Qt::PointingHandCursor);
    m_stopBtn->setToolTip(QStringLiteral("立即中止屏幕任务（等同于 Esc 急停）"));
    taskRow->addWidget(m_stopBtn);
    tl->addLayout(taskRow);

    m_progress = new QProgressBar(m_taskCard);
    m_progress->setObjectName(QStringLiteral("hudProgress"));
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(5);
    m_progress->setRange(0, 50);
    m_progress->setValue(0);
    tl->addWidget(m_progress);

    auto *taskBody = new QHBoxLayout();
    taskBody->setSpacing(8);
    m_preview = new QLabel(QStringLiteral("无预览"), m_taskCard);
    m_preview->setObjectName(QStringLiteral("hudPreview"));
    m_preview->setFixedSize(112, 63);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setToolTip(QStringLiteral("最近一帧「截屏 + 批注」缩略图"));
    taskBody->addWidget(m_preview, 0, Qt::AlignTop);
    m_steps = new QTextBrowser(m_taskCard);
    m_steps->setObjectName(QStringLiteral("hudSteps"));
    m_steps->setFrameShape(QFrame::NoFrame);
    m_steps->setFixedHeight(66);
    m_steps->setOpenExternalLinks(false);
    m_steps->setToolTip(QStringLiteral("步骤时间线：模型给的每一条动作及执行结果"));
    taskBody->addWidget(m_steps, 1);
    tl->addLayout(taskBody);
    bodyLay->addWidget(m_taskCard);

    // 打字输入（可选，语音为主）
    m_input = new QLineEdit(m_body);
    m_input->setObjectName(QStringLiteral("hudInput"));
    m_input->setPlaceholderText(QStringLiteral("也可以直接打字，回车发送（任务进行中 = 插话）"));
    m_input->setClearButtonEnabled(false);
    bodyLay->addWidget(m_input);

    // 底部：大麦克风 + 提示 + 免提/主窗口
    auto *bottom = new QHBoxLayout();
    bottom->setSpacing(10);
    m_micBtn = new QPushButton(QStringLiteral("麦"), m_body);
    m_micBtn->setObjectName(QStringLiteral("hudMicBtn"));
    m_micBtn->setFixedSize(46, 46);
    m_micBtn->setCursor(Qt::PointingHandCursor);
    m_micBtn->setToolTip(QStringLiteral("长按说话 / 点击说话（跟随主窗口的说话方式）"));
    bottom->addWidget(m_micBtn);

    auto *hintCol = new QVBoxLayout();
    hintCol->setSpacing(1);
    m_hint = new QLabel(m_body);
    m_hint->setObjectName(QStringLiteral("hudHint"));
    hintCol->addWidget(m_hint);
    m_statusSub = new QLabel(m_body);
    m_statusSub->setObjectName(QStringLiteral("hudSub"));
    hintCol->addWidget(m_statusSub);
    bottom->addLayout(hintCol, 1);

    auto *sideCol = new QVBoxLayout();
    sideCol->setSpacing(4);
    m_handsfreeBtn = new QPushButton(QStringLiteral("免提"), m_body);
    m_handsfreeBtn->setObjectName(QStringLiteral("hudHandsfreeBtn"));
    m_handsfreeBtn->setCheckable(true);
    m_handsfreeBtn->setCursor(Qt::PointingHandCursor);
    m_handsfreeBtn->setToolTip(QStringLiteral("免提常听：悬浮窗语音模式下无需唤醒词，直接说话；任务中开口可暂停/插话"));
    sideCol->addWidget(m_handsfreeBtn);
    m_mainBtn = new QPushButton(QStringLiteral("主窗口"), m_body);
    m_mainBtn->setObjectName(QStringLiteral("hudMainBtn"));
    m_mainBtn->setCursor(Qt::PointingHandCursor);
    m_mainBtn->setToolTip(QStringLiteral("显示主窗口（完整日志/预览/设置）"));
    sideCol->addWidget(m_mainBtn);
    bottom->addLayout(sideCol);
    bodyLay->addLayout(bottom);

    root->addWidget(m_body);

    // ---------------- 信号 ----------------
    connect(m_micBtn, &QPushButton::pressed, this, [this]() {
        if (!m_handsfree && m_talkStyle == 0)
            emit talkPressed();
    });
    connect(m_micBtn, &QPushButton::released, this, [this]() {
        if (!m_handsfree && m_talkStyle == 0)
            emit talkReleased();
    });
    connect(m_micBtn, &QPushButton::clicked, this, [this]() {
        if (!m_handsfree && m_talkStyle == 1)
            emit talkClicked();
    });
    connect(m_stopBtn, &QPushButton::clicked, this, &HudWindow::stopRequested);
    connect(m_pauseBtn, &QPushButton::clicked, this, &HudWindow::pauseToggled);
    connect(m_cuBtn, &QPushButton::toggled, this, [this](bool on) {
        m_cuEnabled = on;
        emit computerUseToggled(on);
    });
    connect(m_handsfreeBtn, &QPushButton::toggled, this, [this](bool on) {
        if (m_handsfree == on)
            return;
        emit handsfreeToggled(on);
    });
    connect(m_settingsBtn, &QPushButton::clicked, this, &HudWindow::settingsRequested);
    connect(m_mainBtn, &QPushButton::clicked, this, &HudWindow::openMainRequested);
    connect(m_closeBtn, &QPushButton::clicked, this, &HudWindow::closeRequested);
    connect(m_collapseBtn, &QPushButton::clicked, this, &HudWindow::toggleCollapsed);
    connect(m_input, &QLineEdit::returnPressed, this, [this]() {
        const QString t = m_input->text().trimmed();
        if (t.isEmpty())
            return;
        m_input->clear();
        emit textSubmitted(t);
    });

    layout()->activate();
    adjustSize();
    syncMicStyle();
}

// ---------------------------------------------------------------- 绘制

void HudWindow::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF r = QRectF(rect()).adjusted(0.8, 0.8, -0.8, -0.8);
    QPainterPath path;
    path.addRoundedRect(r, 18, 18);

    // 深色毛玻璃底
    QLinearGradient g(r.topLeft(), r.bottomRight());
    g.setColorAt(0.0, QColor(15, 23, 42, 247));
    g.setColorAt(0.6, QColor(17, 24, 39, 247));
    g.setColorAt(1.0, QColor(23, 23, 42, 247));
    p.fillPath(path, g);

    // 顶部彩色微光
    p.setClipPath(path);
    QLinearGradient glow(r.topLeft(), r.topRight());
    glow.setColorAt(0.0, QColor(99, 102, 241, 70));
    glow.setColorAt(0.45, QColor(14, 165, 233, 28));
    glow.setColorAt(1.0, QColor(16, 185, 129, 26));
    p.fillRect(QRectF(r.left(), r.top(), r.width(), 58), glow);
    p.setClipping(false);

    // 描边
    QPen pen(QColor(129, 140, 248, 95), 1.2);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
}

void HudWindow::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton && e->position().y() <= kHeaderZone) {
        m_dragging = true;
        m_dragOffset = e->globalPosition().toPoint() - frameGeometry().topLeft();
        e->accept();
        return;
    }
    QWidget::mousePressEvent(e);
}

void HudWindow::mouseMoveEvent(QMouseEvent *e)
{
    if (m_dragging && (e->buttons() & Qt::LeftButton)) {
        move(e->globalPosition().toPoint() - m_dragOffset);
        e->accept();
        return;
    }
    QWidget::mouseMoveEvent(e);
}

void HudWindow::mouseReleaseEvent(QMouseEvent *e)
{
    if (m_dragging && e->button() == Qt::LeftButton) {
        m_dragging = false;
        ensureOnScreen();
        savePosition();
        e->accept();
        return;
    }
    QWidget::mouseReleaseEvent(e);
}

void HudWindow::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton && e->position().y() <= kHeaderZone) {
        toggleCollapsed();
        e->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(e);
}

void HudWindow::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    if (!m_captureExcluded)
        applyCaptureExclusion();
}

void HudWindow::moveEvent(QMoveEvent *e)
{
    QWidget::moveEvent(e);
}

void HudWindow::applyCaptureExclusion()
{
#ifdef Q_OS_WIN
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    if (SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE))
        m_captureExcluded = true; // 悬浮窗不会出现在发给视觉模型的截图里
#endif
}

// ---------------------------------------------------------------- 位置

void HudWindow::placeDefault()
{
    QScreen *scr = QGuiApplication::primaryScreen();
    const QRect avail = scr ? scr->availableGeometry() : QRect(0, 0, 1536, 864);
    const int w = width() > 0 ? width() : kHudWidth;
    const int h = height() > 0 ? height() : 340;
    Q_UNUSED(h);
    m_restoringPos = true;
    move(avail.x() + avail.width() - w - 18, avail.y() + 48);
    m_restoringPos = false;
}

void HudWindow::ensureOnScreen()
{
    QScreen *scr = QGuiApplication::primaryScreen();
    if (!scr)
        return;
    const QRect avail = scr->availableGeometry();
    const int nx = qBound(avail.left() - 20, this->x(), avail.right() - 80);
    const int ny = qBound(avail.top(), this->y(), avail.bottom() - 40);
    if (nx != this->x() || ny != this->y()) {
        m_restoringPos = true;
        move(nx, ny);
        m_restoringPos = false;
    }
}

void HudWindow::savePosition()
{
    if (m_restoringPos)
        return;
    QSettings s(QCoreApplication::applicationDirPath() + QStringLiteral("/config.ini"), QSettings::IniFormat);
    s.setValue(QStringLiteral("hud/x"), x());
    s.setValue(QStringLiteral("hud/y"), y());
    s.sync();
}

void HudWindow::setCollapsed(bool collapsed)
{
    if (m_collapsed == collapsed)
        return;
    m_collapsed = collapsed;
    m_body->setVisible(!collapsed);
    m_collapseBtn->setText(collapsed ? QStringLiteral("+") : QStringLiteral("–"));
    layout()->activate();
    adjustSize();
}

// ---------------------------------------------------------------- 状态更新

void HudWindow::setPhase(const QString &key, const QString &statusText)
{
    m_phaseKey = key;
    m_statusDetail = statusText;
    m_phaseLabel->setText(shortPhaseText(key));
    m_phaseDot->setStyleSheet(QStringLiteral("background:%1; border-radius:4px;").arg(dotColor(key)));
    m_statusSub->setText(fontMetrics().elidedText(statusText, Qt::ElideRight, qMax(80, width() - 190)));
    m_statusSub->setToolTip(statusText);

    QString hint;
    if (key == QLatin1String("standby"))
        hint = m_handsfree ? QStringLiteral("免提常听中 · 说「小乐」唤醒，或直接说话")
                           : QStringLiteral("说「小乐」唤醒，或点右侧「免提」开启常听");
    else if (key == QLatin1String("listening"))
        hint = QStringLiteral("正在听… 直接说话，说完自动发送（免唤醒）");
    else if (key == QLatin1String("recognizing"))
        hint = QStringLiteral("识别中…");
    else if (key == QLatin1String("thinking"))
        hint = QStringLiteral("大模型思考中…");
    else if (key == QLatin1String("speaking"))
        hint = QStringLiteral("正在播报 · 直接说话可打断");
    else if (key == QLatin1String("acting"))
        hint = QStringLiteral("屏幕操作中 · 说话可暂停/插话 · Esc 急停");
    else if (key == QLatin1String("paused"))
        hint = QStringLiteral("已暂停 · 说话或点「继续」恢复");
    else if (key == QLatin1String("error"))
        hint = QStringLiteral("出错了 · 看下面状态说明");
    else
        hint = m_talkStyle == 1 ? QStringLiteral("点麦克风说话，再点一下发送")
                                : QStringLiteral("按住麦克风说话，松开即发送");
    m_hint->setText(hint);
    m_hint->setToolTip(hint);
    syncMicStyle();
}

QString HudWindow::phaseShortText() const
{
    return m_phaseLabel ? m_phaseLabel->text() : QString();
}

QString HudWindow::hintText() const
{
    return m_hint ? m_hint->text() : QString();
}

bool HudWindow::bubblesFit() const
{
    if (!m_msgHost)
        return false;
    int checked = 0;
    const QList<QLabel *> labels = m_msgHost->findChildren<QLabel *>(QString(), Qt::FindDirectChildrenOnly);
    for (QLabel *b : labels) {
        if (!b || !b->isVisible() || b == m_chatPlaceholder)
            continue;
        const int need = b->heightForWidth(b->width());
        if (need > 0 && need > b->height() + 1)
            return false;
        ++checked;
    }
    return checked > 0;
}

void HudWindow::setConversation(const QStringList &roles, const QStringList &texts, bool streaming)
{
    if (roles == m_bubbleRoles && texts == m_bubbleTexts && streaming == m_streaming)
        return;
    m_bubbleRoles = roles;
    m_bubbleTexts = texts;
    m_streaming = streaming;
    rebuildBubbles();
}

void HudWindow::rebuildBubbles()
{
    if (!m_msgLay)
        return;
    while (m_msgLay->count() > 1) {
        QLayoutItem *it = m_msgLay->takeAt(0);
        if (QWidget *w = it->widget()) {
            if (w == m_chatPlaceholder)
                w->hide(); // 占位提示要复用，不能 deleteLater（否则 m_chatPlaceholder 悬空 → 下次刷新崩溃）
            else
                w->deleteLater();
        }
        delete it;
    }
    m_bubbleCount = 0;

    const int total = m_bubbleRoles.size();
    const int start = qMax(0, total - 14);
    for (int i = start; i < total; ++i) {
        const QString role = m_bubbleRoles.at(i);
        const bool user = role == QLatin1String("user");
        const bool last = i == total - 1;
        const bool lastAssistant = last && !user;
        QString text = m_bubbleTexts.value(i);
        const bool streamingThis = lastAssistant && m_streaming;
        if (lastAssistant && text.isEmpty())
            text = streamingThis ? QStringLiteral("思考中…") : QString();
        else if (text.trimmed().isEmpty())
            continue;
        if (streamingThis && !text.endsWith(QStringLiteral("▍")))
            text += QStringLiteral(" ▍");

        auto *b = new QLabel(m_msgHost);
        b->setWordWrap(true);
        b->setTextFormat(Qt::PlainText);
        b->setText(text);
        b->setTextInteractionFlags(Qt::TextSelectableByMouse);
        // 气泡宽度：短句按内容收缩，长句到上限后自动换行。
        // 关键：必须在套用样式表（font-size:13px）之后用控件自己的字体量文字宽度，并留余量——否则 QLabel
        // 会按过窄宽度/单行高度布局，长句或最后一个字被裁掉（实测「我点击了目标按」「…标注完」）。
        const int maxBubbleW = user ? 296 : 336;
        const int padX = 26;
        QString qss;
        if (user) {
            qss = QStringLiteral("background:#4f46e5; color:#ffffff; border-radius:13px; padding:7px 12px; font-size:13px;");
        } else if (text.startsWith(QStringLiteral("出错：")) || text.startsWith(QStringLiteral("已中止："))) {
            qss = QStringLiteral("background:#fde8e8; color:#991b1b; border-radius:13px; padding:7px 12px; font-size:13px;");
        } else if (text.startsWith(QStringLiteral("思考中"))) {
            qss = QStringLiteral("background:rgba(226,232,240,0.75); color:#64748b; border-radius:13px; padding:7px 12px; font-size:13px;");
        } else {
            qss = QStringLiteral("background:#e2e8f0; color:#0f172a; border-radius:13px; padding:7px 12px; font-size:13px;");
        }
        b->setStyleSheet(qss);
        b->ensurePolished();
        const QFontMetrics fm(b->font());
        int naturalW = 0;
        const QStringList lines = text.split(QLatin1Char('\n'));
        for (const QString &ln : lines) {
            // 混合中英文时 horizontalAdvance 偶尔偏小，逐字符 advance 累加更稳
            int lw = 0;
            for (const QChar &ch : ln)
                lw += fm.horizontalAdvance(QString(ch));
            naturalW = qMax(naturalW, lw);
        }
        const int bubbleW = qBound(56, naturalW + padX + 12, maxBubbleW);
        b->setFixedWidth(bubbleW);
        int bubbleH = b->heightForWidth(bubbleW);
        if (bubbleH <= 0) {
            const QRect wrapped = fm.boundingRect(QRect(0, 0, bubbleW - padX, 10000),
                                                  Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop, text);
            bubbleH = qMax(fm.height(), wrapped.height()) + 14;
        }
        b->setFixedHeight(bubbleH + 4);
        b->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        m_msgLay->insertWidget(m_msgLay->count() - 1, b, 0, user ? Qt::AlignRight : Qt::AlignLeft);
        ++m_bubbleCount;
    }
    if (m_chatPlaceholder) {
        if (total == 0) {
            m_msgLay->insertWidget(0, m_chatPlaceholder);
            m_chatPlaceholder->show();
        } else {
            m_chatPlaceholder->hide();
        }
    }
    scrollToBottom();
}

void HudWindow::scrollToBottom()
{
    QTimer::singleShot(0, this, [this]() {
        if (m_chatScroll && m_chatScroll->verticalScrollBar())
            m_chatScroll->verticalScrollBar()->setValue(m_chatScroll->verticalScrollBar()->maximum());
    });
}

QString HudWindow::lastAssistantText() const
{
    for (int i = m_bubbleRoles.size() - 1; i >= 0; --i) {
        if (m_bubbleRoles.at(i) == QLatin1String("assistant")) {
            const QString t = m_bubbleTexts.value(i);
            if (!t.isEmpty())
                return t;
        }
    }
    return {};
}

void HudWindow::setComputerUseEnabled(bool on)
{
    if (m_cuBtn->isChecked() != on) {
        QSignalBlocker blk(m_cuBtn);
        m_cuBtn->setChecked(on);
    }
    m_cuEnabled = on;
}

void HudWindow::setHandsfree(bool on)
{
    m_handsfree = on;
    if (m_handsfreeBtn->isChecked() != on) {
        QSignalBlocker blk(m_handsfreeBtn);
        m_handsfreeBtn->setChecked(on);
    }
    syncMicStyle();
    // 免提/手动状态切换会改变底部提示语（「点麦克风说话」vs「免提常听中」）与麦克风按钮可用性
    if (m_phaseKey == QLatin1String("standby") || m_phaseKey == QLatin1String("idle"))
        setPhase(m_phaseKey, m_statusDetail);
}

void HudWindow::setTalkStyle(int style)
{
    m_talkStyle = style;
    if (m_phaseKey == QLatin1String("idle"))
        setPhase(QStringLiteral("idle"), m_statusDetail);
    syncMicStyle();
}

void HudWindow::setMicActive(bool active)
{
    m_micActive = active;
    syncMicStyle();
}

void HudWindow::syncMicStyle()
{
    if (!m_micBtn)
        return;
    m_micBtn->setEnabled(!m_handsfree);
    const bool rec = m_micActive && !m_handsfree;
    if (m_micBtn->property("recording").toBool() != rec) {
        m_micBtn->setProperty("recording", rec);
        m_micBtn->style()->unpolish(m_micBtn);
        m_micBtn->style()->polish(m_micBtn);
        m_micBtn->update();
    }
    m_micBtn->setText(m_handsfree ? QStringLiteral("免") : (rec ? QStringLiteral("停") : QStringLiteral("麦")));
}

void HudWindow::setTaskState(bool running, bool paused, int step, int maxSteps, const QString &taskText)
{
    m_taskRunning = running;
    m_taskPaused = paused;
    m_step = step;
    m_maxSteps = qMax(1, maxSteps);
    m_taskText = taskText;
    const bool show = running || paused || !taskText.isEmpty();
    if (show && !m_taskCard->isVisible()) {
        m_taskCard->setVisible(true);
        m_taskEverShown = true;
        layout()->activate();
        adjustSize();
    }
    m_progress->setRange(0, m_maxSteps);
    m_progress->setValue(qBound(0, step, m_maxSteps));
    m_taskLabel->setText(fontMetrics().elidedText(taskText, Qt::ElideRight, 216));
    m_taskLabel->setToolTip(taskText);
    m_stopBtn->setEnabled(running);
    m_pauseBtn->setEnabled(running);
    m_pauseBtn->setText(paused ? QStringLiteral("继续") : QStringLiteral("暂停"));
    m_pauseBtn->setToolTip(paused ? QStringLiteral("继续执行") : QStringLiteral("软暂停（等同于开口打断）"));
}

void HudWindow::setStepText(const QString &text)
{
    if (m_stepLabel)
        m_stepLabel->setText(fontMetrics().elidedText(text, Qt::ElideRight, 150));
}

void HudWindow::pushAction(const QString &line, bool ok, const QString &detail)
{
    m_stepsPlain.append(QStringLiteral("%1 %2").arg(ok ? QStringLiteral("成功") : QStringLiteral("失败"), line));
    while (m_stepsPlain.size() > 40)
        m_stepsPlain.removeFirst();
    if (m_steps) {
        QString html = QStringLiteral("<span style='color:%1; font-weight:700;'>%2</span> <span style='color:#e2e8f0;'>%3</span>")
                           .arg(ok ? QStringLiteral("#4ade80") : QStringLiteral("#f87171"),
                                ok ? QStringLiteral("成功") : QStringLiteral("失败"), line.toHtmlEscaped());
        if (!detail.isEmpty())
            html += QStringLiteral(" <span style='color:#94a3b8;'>— %1</span>").arg(detail.toHtmlEscaped());
        m_steps->append(html);
        m_steps->verticalScrollBar()->setValue(m_steps->verticalScrollBar()->maximum());
    }
}

void HudWindow::pushResult(bool ok, const QString &summary)
{
    const QString plain = QStringLiteral("%1：%2").arg(ok ? QStringLiteral("任务完成") : QStringLiteral("任务中止"), summary);
    m_stepsPlain.append(plain);
    while (m_stepsPlain.size() > 40)
        m_stepsPlain.removeFirst();
    if (m_steps) {
        m_steps->append(QStringLiteral("<span style='color:%1; font-weight:700;'>%2</span> <span style='color:#cbd5e1;'>%3</span>")
                            .arg(ok ? QStringLiteral("#4ade80") : QStringLiteral("#fbbf24"),
                                 ok ? QStringLiteral("任务完成") : QStringLiteral("任务中止"), summary.toHtmlEscaped()));
        m_steps->verticalScrollBar()->setValue(m_steps->verticalScrollBar()->maximum());
    }
}

void HudWindow::setPreview(const QImage &frame)
{
    if (!m_preview)
        return;
    if (frame.isNull()) {
        m_hasPreview = false;
        m_preview->setPixmap(QPixmap());
        m_preview->setText(QStringLiteral("无预览"));
        return;
    }
    const QSize target = m_preview->size() * devicePixelRatioF();
    const QPixmap pm = QPixmap::fromImage(frame.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    m_preview->setPixmap(pm);
    m_hasPreview = true;
}

void HudWindow::resetTask()
{
    m_taskRunning = false;
    m_taskPaused = false;
    m_taskText.clear();
    m_taskEverShown = false;
    m_stepsPlain.clear();
    m_hasPreview = false;
    if (m_steps)
        m_steps->clear();
    if (m_preview) {
        m_preview->setPixmap(QPixmap());
        m_preview->setText(QStringLiteral("无预览"));
    }
    if (m_taskCard) {
        m_taskCard->setVisible(false);
        layout()->activate();
        adjustSize();
    }
    m_stopBtn->setEnabled(false);
    m_pauseBtn->setEnabled(false);
}

QString HudWindow::taskLabelText() const
{
    return m_taskLabel ? m_taskLabel->text() : QString();
}

QString HudWindow::stepLabelText() const
{
    return m_stepLabel ? m_stepLabel->text() : QString();
}