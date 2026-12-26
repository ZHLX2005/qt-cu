#include "MainWindow.h"

#include "AudioRecorder.h"
#include "BaiduAsrClient.h"
#include "ComputerUseLoop.h"
#include "HudWindow.h"
#include "OpenAIChatClient.h"
#include "ScreenCapture.h"
#include "ScreenOverlay.h"
#include "TtsClient.h"
#include "VoiceActivityDetector.h"

#include <QBuffer>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QImage>
#include <QIntValidator>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSpinBox>
#include <QTextBrowser>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <cstdio>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

#ifdef Q_OS_WIN
constexpr int kEscHotkeyId = 0x5643; // 'VC'：本进程的 Esc 急停热键 id
#endif

QSettings *appSettings()
{
    static QSettings s(QCoreApplication::applicationDirPath() + QStringLiteral("/config.ini"),
                       QSettings::IniFormat);
    return &s;
}

QString plainForSpeech(const QString &htmlText)
{
    QString t = htmlText;
    t.remove(QLatin1Char('#'));
    t.remove(QLatin1Char('*'));
    t.remove(QLatin1Char('`'));
    t.remove(QLatin1Char('>'));
    t.replace(QStringLiteral("\n"), QStringLiteral("。"));
    return t.trimmed();
}

const QStringList &wakeWords()
{
    // 优先「小乐」（实测百度稳定识别），其余为别名兜底
    static const QStringList words{QStringLiteral("小乐"), QStringLiteral("乐乐"),
                                   QStringLiteral("乐心"), QStringLiteral("了心"),
                                   QStringLiteral("小月"), QStringLiteral("小岳")};
    return words;
}

// 测试用：读 16k/16bit/单声道 WAV 的纯 PCM
QByteArray loadWav16k(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const QByteArray all = f.readAll();
    if (all.size() < 12 || !all.startsWith("RIFF"))
        return {};

    int rate = 0, channels = 0, bits = 0;
    int pos = 12;
    while (pos + 8 <= all.size()) {
        const QByteArray id = all.mid(pos, 4);
        const quint32 size = *reinterpret_cast<const quint32 *>(all.constData() + pos + 4);
        const int body = pos + 8;
        if (id == "fmt " && body + 16 <= all.size()) {
            channels = *reinterpret_cast<const quint16 *>(all.constData() + body + 2);
            rate = int(*reinterpret_cast<const quint32 *>(all.constData() + body + 4));
            bits = *reinterpret_cast<const quint16 *>(all.constData() + body + 14);
        } else if (id == "data") {
            const int len = qMin<int>(int(size), all.size() - body);
            if (rate == 16000 && channels == 1 && bits == 16)
                return all.mid(body, len);
            return {};
        }
        pos = body + int(size) + (int(size) & 1);
    }
    return {};
}

} // namespace

#ifdef Q_OS_WIN
GlobalEscHotkey::GlobalEscHotkey(QObject *parent)
    : QObject(parent)
{
}

GlobalEscHotkey::~GlobalEscHotkey()
{
    unregisterHotkey();
}

bool GlobalEscHotkey::isStopHotkeyId(quintptr wParam)
{
    return wParam == static_cast<quintptr>(kEscHotkeyId);
}

quintptr GlobalEscHotkey::stopHotkeyId()
{
    return static_cast<quintptr>(kEscHotkeyId);
}

bool GlobalEscHotkey::registerHotkey()
{
    if (m_registered)
        return true;
    // hWnd = nullptr：把热键绑到当前线程；WM_HOTKEY 会作为线程消息进入 Qt 事件循环，被 nativeEventFilter 收到
    if (!RegisterHotKey(nullptr, kEscHotkeyId, MOD_NOREPEAT, VK_ESCAPE)) {
        m_lastError = int(GetLastError());
        m_registered = false;
        return false;
    }
    m_lastError = 0;
    m_registered = true;
    if (qApp)
        qApp->installNativeEventFilter(this);
    return true;
}

void GlobalEscHotkey::unregisterHotkey()
{
    if (!m_registered)
        return;
    if (qApp)
        qApp->removeNativeEventFilter(this);
    UnregisterHotKey(nullptr, kEscHotkeyId);
    m_registered = false;
}

bool GlobalEscHotkey::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result)
{
    Q_UNUSED(eventType);
    Q_UNUSED(result);
    if (!m_registered || !message)
        return false;
    const MSG *msg = static_cast<const MSG *>(message);
    if (msg->message == WM_HOTKEY && isStopHotkeyId(static_cast<quintptr>(msg->wParam))) {
        emit triggered();
        return true;
    }
    return false;
}
#endif

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_recorder(new AudioRecorder(this))
    , m_asr(new BaiduAsrClient(this))
    , m_llm(new OpenAIChatClient(this))
    , m_vad(new VoiceActivityDetector(this))
    , m_tts(new TtsClient(this))
    , m_renderTimer(new QTimer(this))
    , m_idleTimer(new QTimer(this))
    , m_voiceWatchdog(new QTimer(this))
    , m_simTimer(new QTimer(this))
{
    ScreenCapture::enableDpiAwareness();
    m_overlay = new ScreenOverlay(this);
    m_loop = new ComputerUseLoop(this);
    m_loop->setOverlay(m_overlay);
    m_loop->setRunsRoot(QCoreApplication::applicationDirPath() + QStringLiteral("/runs"));
#ifdef Q_OS_WIN
    // 全局 Esc 急停：任务运行期间注册系统热键（失焦也生效），任务结束注销
    m_escHotkey = new GlobalEscHotkey(this);
    connect(m_escHotkey, &GlobalEscHotkey::triggered, this, [this]() {
        if (m_loop && m_loop->running())
            m_loop->stopTask(QStringLiteral("Esc 全局急停"));
    });
#endif

    buildUi();
    createHud();
    loadSettings();
    applyConfig();

    // computer-use loop → 界面 / 朗读 / 状态 / 悬浮窗
    connect(m_loop, &ComputerUseLoop::taskStarted, this, [this](const QString &task) {
        m_cuLog->clear();
        m_cuLog->appendHtml(QStringLiteral("<span style='color:#818cf8;font-weight:700;'>任务</span>"
                                           "<span style='color:#e2e8f0;'>：%1</span>")
                                .arg(task.toHtmlEscaped()));
        m_cuLog->appendHtml(QStringLiteral("<span style='color:#64748b;'>  会话存储：%1</span>")
                                .arg(m_loop->sessionDir().toHtmlEscaped()));
#ifdef Q_OS_WIN
        if (m_escHotkey) {
            const bool escHot = m_escHotkey->registerHotkey();
            m_cuLog->appendHtml(escHot ? QStringLiteral("<span style='color:#4ade80;'>Esc 全局急停已生效：运行期间切到其他窗口按 Esc 也会立即停止</span>")
                                       : QStringLiteral("<span style='color:#fbbf24;'>全局 Esc 热键注册失败（可能被其他程序占用）：请用窗口内 Esc 或「停止」按钮</span>"));
        }
#endif
        m_cuStopBtn->setEnabled(true);
        if (m_cuPauseBtn) {
            m_cuPauseBtn->setEnabled(true);
            m_cuPauseBtn->setText(QStringLiteral("暂停"));
        }
        if (m_cuOpenBtn)
            m_cuOpenBtn->setEnabled(true);
        if (m_cuProgress) {
            m_cuProgress->setRange(0, qMax(1, m_loop->maxSteps()));
            m_cuProgress->setValue(0);
        }
        if (m_cuStepLabel)
            m_cuStepLabel->setText(QStringLiteral("第 1 步 · 正在截屏…"));
        if (m_cuPreview) {
            m_cuPreviewImage = QImage();
            updateCuPreview(); // 清掉上一轮的预览，显示占位文字
        }
        m_hudTaskText = task;
        if (m_hud) {
            m_hud->resetTask();
            m_hud->setTaskState(true, false, 1, m_loop->maxSteps(), task);
            m_hud->setStepText(QStringLiteral("第 1 步 · 正在截屏…"));
            if (m_cuCheck)
                m_hud->setComputerUseEnabled(m_cuCheck->isChecked());
        }
    });
    connect(m_loop, &ComputerUseLoop::stepStarted, this, [this](int step, const QSize &sz) {
        m_cuLog->appendHtml(QStringLiteral("<span style='color:#64748b;'>── 第 %1 步 · 截图 %2×%3</span>")
                                .arg(step)
                                .arg(sz.width())
                                .arg(sz.height()));
        m_cuLog->verticalScrollBar()->setValue(m_cuLog->verticalScrollBar()->maximum());
        if (m_cuProgress)
            m_cuProgress->setValue(step);
        if (m_cuStepLabel)
            m_cuStepLabel->setText(QStringLiteral("第 %1 / %2 步 · 看屏幕 → 思考…").arg(step).arg(m_loop->maxSteps()));
        if (m_hud) {
            m_hud->setTaskState(true, m_loop->paused(), step, m_loop->maxSteps(), m_hudTaskText);
            m_hud->setStepText(QStringLiteral("第 %1 / %2 步 · 看屏幕 → 思考…").arg(step).arg(m_loop->maxSteps()));
        }
    });
    connect(m_loop, &ComputerUseLoop::previewReady, this, [this](const QImage &frame) {
        m_cuPreviewImage = frame;
        updateCuPreview();
        if (m_hud)
            m_hud->setPreview(frame);
    });
    connect(m_loop, &ComputerUseLoop::actionExecuted, this, [this](const QString &line, bool ok, const QString &detail) {
        const QString mark = ok ? QStringLiteral("成功") : QStringLiteral("失败");
        QString html = QStringLiteral("<span style='color:%1;font-weight:700;'>%2</span> <span style='color:%3;'>%4</span>")
                           .arg(ok ? QStringLiteral("#4ade80") : QStringLiteral("#f87171"),
                                mark,
                                ok ? QStringLiteral("#f1f5f9") : QStringLiteral("#fca5a5"),
                                line.toHtmlEscaped());
        if (!detail.isEmpty())
            html += QStringLiteral(" <span style='color:#94a3b8;'>— %1</span>").arg(detail.toHtmlEscaped());
        m_cuLog->appendHtml(html);
        m_cuLog->verticalScrollBar()->setValue(m_cuLog->verticalScrollBar()->maximum());
        if (m_hud)
            m_hud->pushAction(line, ok, detail);
        setStatus(QStringLiteral("屏幕操作：%1 %2").arg(mark, line.left(60)));
    });
    connect(m_loop, &ComputerUseLoop::pausedChanged, this, [this](bool paused) {
        if (!paused)
            m_voiceInitiatedPause = false;
        if (m_cuPauseBtn) {
            m_cuPauseBtn->setText(paused ? QStringLiteral("继续") : QStringLiteral("暂停"));
            m_cuPauseBtn->setEnabled(m_loop->running());
        }
        if (m_cuStepLabel && m_loop->running()) {
            m_cuStepLabel->setText(paused ? QStringLiteral("已暂停 · 说「继续」或点「继续」恢复")
                                          : QStringLiteral("第 %1 / %2 步 · 继续执行").arg(m_loop->step()).arg(m_loop->maxSteps()));
        }
        if (m_hud) {
            m_hud->setTaskState(m_loop->running(), paused, m_loop->step(), m_loop->maxSteps(), m_hudTaskText);
            if (m_loop->running()) {
                m_hud->setStepText(paused ? QStringLiteral("已暂停 · 说「继续」或点「继续」恢复")
                                          : QStringLiteral("第 %1 / %2 步 · 继续执行").arg(m_loop->step()).arg(m_loop->maxSteps()));
            }
        }
        syncHud();
    });
    connect(m_loop, &ComputerUseLoop::assistantSpeech, this, &MainWindow::onLoopSpeech);
    connect(m_loop, &ComputerUseLoop::statusChanged, this, &MainWindow::setStatus);
    connect(m_loop, &ComputerUseLoop::finished, this, [this](bool ok, const QString &summary) {
#ifdef Q_OS_WIN
        if (m_escHotkey)
            m_escHotkey->unregisterHotkey();
#endif
        m_cuStopBtn->setEnabled(false);
        m_voiceInitiatedPause = false;
        if (m_voiceWatchdog)
            m_voiceWatchdog->stop();
        if (m_cuPauseBtn) {
            m_cuPauseBtn->setEnabled(false);
            m_cuPauseBtn->setText(QStringLiteral("暂停"));
        }
        if (m_cuProgress)
            m_cuProgress->setValue(m_loop->step());
        if (m_cuStepLabel) {
            m_cuStepLabel->setText(QStringLiteral("%1 · 共 %2 步")
                                       .arg(ok ? QStringLiteral("已完成") : QStringLiteral("已中止"))
                                       .arg(m_loop->step()));
        }
        m_cuLog->appendHtml(QStringLiteral("<span style='color:%1;font-weight:700;'>结束（%2）</span>"
                                           "<span style='color:#e2e8f0;'>：%3</span>")
                                .arg(ok ? QStringLiteral("#4ade80") : QStringLiteral("#fbbf24"),
                                     ok ? QStringLiteral("完成") : QStringLiteral("中止"),
                                     summary.toHtmlEscaped()));
        m_cuLog->verticalScrollBar()->setValue(m_cuLog->verticalScrollBar()->maximum());
        if (m_hud) {
            m_hud->setTaskState(false, false, m_loop->step(), m_loop->maxSteps(), m_hudTaskText);
            m_hud->setStepText(QStringLiteral("%1 · 共 %2 步").arg(ok ? QStringLiteral("已完成") : QStringLiteral("已中止")).arg(m_loop->step()));
            m_hud->pushResult(ok, summary);
        }
        appendMessage(QStringLiteral("assistant"), (ok ? QStringLiteral("完成：") : QStringLiteral("已中止：")) + summary);
        if (m_mode == Mode::Handsfree) {
            m_phase = Phase::Idle;
            m_vad->setThresholdScale(1.0);
        }
        setStatus(ok ? QStringLiteral("屏幕任务完成：%1").arg(summary) : QStringLiteral("屏幕任务已结束：%1").arg(summary));
    });

    // 测试钩子：VOICECHAT_SIM_WAV 指向 16k 单声道 WAV 时，用它代替麦克风
    const QString simEnv = qEnvironmentVariable("VOICECHAT_SIM_WAV");
    if (!simEnv.isEmpty())
        m_simPcm = loadWav16k(simEnv);

    m_simTimer->setInterval(160);
    connect(m_simTimer, &QTimer::timeout, this, [this]() {
        if (m_simOffset >= m_simPcm.size()) {
            m_simTimer->stop();
            return;
        }
        const int n = qMin(5120, m_simPcm.size() - m_simOffset);
        onMicChunk(m_simPcm.mid(m_simOffset, n));
        m_simOffset += n;
    });

    m_renderTimer->setSingleShot(true);
    m_renderTimer->setInterval(60);
    connect(m_renderTimer, &QTimer::timeout, this, &MainWindow::renderChat);

    m_idleTimer->setSingleShot(true);
    connect(m_idleTimer, &QTimer::timeout, this, [this]() {
        if (m_mode != Mode::Handsfree)
            return;
        if (m_loop && m_loop->running()) { // 屏幕任务进行中不退出对话
            setIdleTimer(20000);
            return;
        }
        if (m_hudVoiceMode) { // 悬浮窗语音模式永不「待唤醒」：一直听，直接说话即可
            m_inDialog = true;
            return;
        }
        m_inDialog = false;
        setStatus(QStringLiteral("对话结束，待唤醒：说「小乐」"));
    });

    // 语音看门狗：VAD 若因环境噪/回声一直停留在「说话中」，将永远等不到 speechEnded，
    // 任务也会停在软暂停里；超时后强制把已录到的音频交给 ASR，识别超时则中止本次识别并恢复。
    m_voiceWatchdog->setSingleShot(true);
    connect(m_voiceWatchdog, &QTimer::timeout, this, [this]() {
        if (m_phase == Phase::Capturing && m_mode == Mode::Handsfree) {
            m_vad->reset();
            endUtterance();
            return;
        }
        if (m_phase == Phase::Recognizing)
            recoverStuckVoice(QStringLiteral("语音识别超时，请再说一次"));
    });

    // 麦克风 -> 分发给 ASR / VAD
    connect(m_recorder, &AudioRecorder::pcmChunk, this, &MainWindow::onMicChunk);

    connect(m_vad, &VoiceActivityDetector::speechStarted, this, &MainWindow::onSpeechStarted);
    connect(m_vad, &VoiceActivityDetector::speechEnded, this, &MainWindow::onSpeechEnded);

    connect(m_asr, &BaiduAsrClient::opened, this, [this]() {
        if (m_talking || m_phase == Phase::Capturing)
            setStatus(QStringLiteral("正在听…"));
    });
    connect(m_asr, &BaiduAsrClient::partial, this, [this](const QString &text) {
        if (!m_voiceCommandHandled &&
            (m_talking || m_phase == Phase::Capturing || m_phase == Phase::Recognizing))
            setStatus(QStringLiteral("识别中：%1").arg(text));
        // 关键修复：语音「继续/暂停」不再等 VAD 判定说完 + final 才生效。
        // 百度流式 ASR 的 partial 在开口后几百毫秒就会带出关键词；即使环境噪声让 VAD 一直 active，
        // 暂停中听到 partial「继续…」也能立刻恢复执行（参考 MiniSkydive 的 streaming_partial 思路）。
        if (m_mode != Mode::Handsfree || m_voiceCommandHandled || !m_loop || !m_loop->running())
            return;
        const QString norm = normalizeForWake(text);
        if (norm.isEmpty())
            return;
        const auto resumeLike = [&norm]() {
            if (norm.size() > 20)
                return false;
            static const QStringList prefixes{QStringLiteral("继续"), QStringLiteral("恢复"), QStringLiteral("接着"),
                                              QStringLiteral("往下"), QStringLiteral("continue"), QStringLiteral("resume")};
            for (const QString &w : prefixes) {
                if (norm.startsWith(w))
                    return true;
            }
            return false;
        };
        const auto pauseLike = [&norm]() {
            if (norm.size() > 16)
                return false;
            static const QStringList prefixes{QStringLiteral("暂停"), QStringLiteral("先暂停"), QStringLiteral("停一下")};
            for (const QString &w : prefixes) {
                if (norm.startsWith(w))
                    return true;
            }
            return false;
        };
        if (m_loop->paused()) {
            if (resumeLike()) {
                m_voiceCommandHandled = true;
                m_loop->softPause(false);
                setStatus(QStringLiteral("已恢复执行（语音「%1」）").arg(norm.left(16)));
            }
        } else if (pauseLike()) {
            m_voiceCommandHandled = true;
            m_voiceInitiatedPause = false; // 语音暂停保持暂停，不因本次识别空/失败被自动恢复
            m_loop->softPause(true);
            setStatus(QStringLiteral("已暂停屏幕动作 · 说「继续」或点「继续」恢复"));
        }
    });
    connect(m_asr, &BaiduAsrClient::finalText, this, [this](const QString &text) {
        m_talking = false;
        refreshTalkButton();
        handleRecognized(text.trimmed());
    });
    connect(m_asr, &BaiduAsrClient::failed, this, [this](const QString &err) {
        m_talking = false;
        m_voiceCommandHandled = false;
        refreshTalkButton();
        m_phase = Phase::Idle;
        if (m_voiceWatchdog)
            m_voiceWatchdog->stop();
        // 开口插话后识别失败：只有当这次软暂停是「开口说话」引起的才自动恢复；
        // 用户手动按的暂停不能被识别失败/环境噪声偷偷解除（需用户说「继续」或点「继续」）。
        if (m_loop && m_loop->running() && m_loop->paused() && m_voiceInitiatedPause)
            m_loop->softPause(false);
        setStatus(err);
        resumeListening();
    });

    connect(m_llm, &OpenAIChatClient::delta, this, [this](const QString &chunk) {
        m_streamText += chunk;
        if (!m_renderTimer->isActive())
            m_renderTimer->start();
    });
    connect(m_llm, &OpenAIChatClient::finished, this, [this](const QString &full) {
        m_waiting = false;
        m_sendBtn->setEnabled(true);
        if (m_msgs.isEmpty() || m_msgs.last().role != QLatin1String("assistant"))
            m_msgs.append({QStringLiteral("assistant"), full});
        else
            m_msgs.last().text = full;
        m_streamText.clear();
        renderChat();
        setStatus(QStringLiteral("就绪"));

        const bool canSpeak = m_ttsCheck->isChecked() && !full.isEmpty();
        if (canSpeak) {
            m_phase = Phase::Speaking;
            m_vad->setThresholdScale(2.5); // 播报时抬高门限，防止自己的声音触发打断
            m_tts->speak(plainForSpeech(full));
        } else {
            resumeListening();
        }
    });
    connect(m_llm, &OpenAIChatClient::failed, this, [this](const QString &err) {
        m_waiting = false;
        m_sendBtn->setEnabled(true);
        if (m_msgs.isEmpty() || m_msgs.last().role != QLatin1String("assistant"))
            m_msgs.append({QStringLiteral("assistant"), QStringLiteral("出错：%1").arg(err)});
        else
            m_msgs.last().text = QStringLiteral("出错：%1").arg(err);
        m_streamText.clear();
        renderChat();
        setStatus(err);
        resumeListening();
    });

    // 朗读结束回到监听
    connect(m_tts, &TtsClient::finished, this, [this]() {
        if (m_phase != Phase::Speaking)
            return;
        QTimer::singleShot(150, this, [this]() {
            if (m_phase == Phase::Speaking)
                resumeListening();
        });
    });
    connect(m_tts, &TtsClient::failed, this, [this](const QString &reason) {
        if (qEnvironmentVariableIsSet("VOICECHAT_DEBUG"))
            setStatus(QStringLiteral("朗读：%1").arg(reason));
    });

    if (!qEnvironmentVariableIsEmpty("VOICECHAT_SIM_WAV"))
        m_handsfreeCheck->setChecked(true);

    // 悬浮窗初始状态（loadSettings 用 QSignalBlocker 预置了「屏幕操作」勾选，这里同步一次）
    if (m_hud) {
        m_hud->setHandsfree(m_mode == Mode::Handsfree);
        m_hud->setTalkStyle(m_talkStyle == TalkStyle::Tap ? 1 : 0);
        m_hud->setComputerUseEnabled(m_cuCheck && m_cuCheck->isChecked());
        syncHud();
        syncHudConversation();
        if (m_cuCheck && m_cuCheck->isChecked())
            showHud(); // VOICECHAT_CU=1 / [computer_use] enabled=true：启动即进入悬浮窗工作模式
    }
}

void MainWindow::createHud()
{
    m_hud = new HudWindow(nullptr);
    connect(m_hud, &HudWindow::talkPressed, this, [this]() {
        if (m_talkStyle == TalkStyle::LongPress)
            startTalking();
    });
    connect(m_hud, &HudWindow::talkReleased, this, [this]() {
        if (m_talkStyle == TalkStyle::LongPress)
            stopTalking();
    });
    connect(m_hud, &HudWindow::talkClicked, this, [this]() {
        if (m_talkStyle != TalkStyle::Tap)
            return;
        if (m_talking)
            stopTalking();
        else
            startTalking();
    });
    connect(m_hud, &HudWindow::stopRequested, this, [this]() {
        if (m_loop && m_loop->running())
            m_loop->stopTask(QStringLiteral("悬浮窗「停止」按钮"));
    });
    connect(m_hud, &HudWindow::pauseToggled, this, [this]() {
        if (!m_loop || !m_loop->running())
            return;
        const bool toPause = !m_loop->paused();
        if (toPause) {
            m_voiceInitiatedPause = false; // 手动暂停：识别空/失败/环境噪声不自动解除
            if (m_phase == Phase::Idle)
                m_vad->reset(); // 清掉可能卡住的 VAD active，保证「继续」能被立即检测
        }
        m_loop->softPause(toPause);
    });
    connect(m_hud, &HudWindow::computerUseToggled, this, [this](bool on) {
        if (m_cuCheck && m_cuCheck->isChecked() != on)
            m_cuCheck->setChecked(on); // 走主窗口勾选槽：同步状态文案 / 停止任务 / 显示悬浮窗
    });
    connect(m_hud, &HudWindow::handsfreeToggled, this, [this](bool on) {
        if (m_handsfreeCheck && m_handsfreeCheck->isChecked() != on)
            m_handsfreeCheck->setChecked(on);
    });
    connect(m_hud, &HudWindow::settingsRequested, this, [this]() {
        showMainWindow();
        openSettings();
    });
    connect(m_hud, &HudWindow::openMainRequested, this, &MainWindow::showMainWindow);
    connect(m_hud, &HudWindow::closeRequested, this, [this]() {
        hideHud();
        setStatus(QStringLiteral("悬浮窗已收起（主窗口右上角「悬浮窗」按钮可重新打开）"));
    });
    connect(m_hud, &HudWindow::textSubmitted, this, [this](const QString &t) {
        if (m_loop && m_loop->running()) {
            // 任务进行中在悬浮窗里打字 = 插话（与语音插话同一路径）
            appendMessage(QStringLiteral("user"), t);
            m_loop->injectUserMessage(t);
            m_loop->softPause(false);
            return;
        }
        submitText(t);
    });
}

void MainWindow::showHud()
{
    if (!m_hud)
        return;
    m_hud->show();
    m_hud->raise();
    if (m_hudBtn)
        m_hudBtn->setText(QStringLiteral("隐藏悬浮窗"));
    syncHud();
    syncHudConversation();
    enterHudVoiceMode();
}

// 悬浮窗打开 = 进入全语音工作模式：自动开启免提常听（麦克风持续输入），用户不用再点麦克风或长按；
// 任务中开口即软暂停+插话，说「停止/别动/取消」中止任务，播报时开口直接打断。
// VOICECHAT_CU=1（自检钩子）时不自动开麦，避免自动化测试占用真实麦克风/打真实 ASR 连接。
void MainWindow::enterHudVoiceMode()
{
    if (qEnvironmentVariableIntValue("VOICECHAT_CU") != 0)
        return;
    if (!m_handsfreeCheck)
        return;
    const bool already = (m_mode == Mode::Handsfree);
    if (!already && (!m_asr || !m_asr->configured())) {
        m_hudVoiceMode = false;
        setStatus(QStringLiteral("悬浮窗已就绪 · 在「设置」填好百度语音并确定后会自动开启免提常听（当前可先打字或点麦克风说话）"));
        return;
    }
    // 悬浮窗语音模式：免提常听、**不需要唤醒词**——开口说话直接进模型 / 任务中当作打断插话
    m_hudVoiceMode = true;
    if (!already)
        m_handsfreeCheck->setChecked(true); // → setHandsfree(true)：开麦克风常听 + 悬浮窗免提高亮
    if (m_mode != Mode::Handsfree)
        return; // 开麦失败：setHandsfree 已给出错误状态
    m_inDialog = true;
    setIdleTimer(0);
    setStatus(QStringLiteral("免提常听中 · 无需唤醒词，直接说话即可；任务中开口 = 打断/插话（悬浮窗语音模式）"));
}

void MainWindow::hideHud()
{
    if (!m_hud)
        return;
    m_hud->hide();
    if (m_hudBtn)
        m_hudBtn->setText(QStringLiteral("悬浮窗"));
    if (m_mode == Mode::Handsfree && m_handsfreeCheck) {
        // 收起悬浮窗 = 退出语音工作模式，同时关掉常听麦克风，避免「看不见的麦克风」
        m_handsfreeCheck->setChecked(false);
        setStatus(QStringLiteral("悬浮窗已收起 · 免提语音已停止（点顶部「悬浮窗」可重新进入语音模式）"));
    }
    m_hudVoiceMode = false;
}

bool MainWindow::isHudVisible() const
{
    return m_hud && m_hud->isVisible();
}

void MainWindow::showMainWindow()
{
    showNormal();
    raise();
    activateWindow();
}

// 把主窗口的状态机（语音阶段 / 屏幕任务运行与暂停）折算成悬浮窗的 phase + 文案
void MainWindow::syncHud()
{
    if (!m_hud)
        return;
    const bool running = m_loop && m_loop->running();
    QString key;
    if (running) {
        key = m_loop->paused() ? QStringLiteral("paused") : QStringLiteral("acting");
    } else {
        switch (m_phase) {
        case Phase::Capturing:
            key = QStringLiteral("listening");
            break;
        case Phase::Recognizing:
            key = QStringLiteral("recognizing");
            break;
        case Phase::Thinking:
            key = QStringLiteral("thinking");
            break;
        case Phase::Speaking:
            key = QStringLiteral("speaking");
            break;
        case Phase::Idle:
        default:
            key = m_mode == Mode::Handsfree ? (m_inDialog ? QStringLiteral("listening") : QStringLiteral("standby"))
                                            : QStringLiteral("idle");
            break;
        }
    }
    m_hud->setPhase(key, m_lastStatus);
    m_hud->setMicActive(m_talking);
}

void MainWindow::syncHudConversation()
{
    if (!m_hud)
        return;
    QStringList roles;
    QStringList texts;
    const int n = m_msgs.size();
    for (int i = 0; i < n; ++i) {
        const ChatMsg &m = m_msgs.at(i);
        QString t = m.text;
        if (m.role == QLatin1String("assistant") && i == n - 1 && !m_streamText.isEmpty())
            t = m_streamText;
        roles << m.role;
        texts << t;
    }
    const bool streaming = m_waiting && n > 0 && m_msgs.last().role == QLatin1String("assistant");
    m_hud->setConversation(roles, texts, streaming);
}

MainWindow::~MainWindow()
{
    delete m_hud; // 悬浮窗无父对象（独立置顶窗口），主窗口销毁时一并回收
    m_hud = nullptr;
}

void MainWindow::buildUi()
{
    setWindowTitle(QStringLiteral("VoiceChat · 语音双工 + Computer-Use"));
    resize(1060, 720);
    setMinimumSize(900, 600);
    setStyleSheet(QStringLiteral(R"QSS(
QMainWindow, QWidget#centralRoot { background: #eef2f7; }
QFrame#card { background: #ffffff; border: 1px solid #e2e8f0; border-radius: 14px; }
QLabel#appTitle { font-size: 22px; font-weight: 700; color: #0f172a; }
QLabel#appBadge { color: #4338ca; background: #e0e7ff; border-radius: 9px; padding: 3px 10px; font-size: 11px; font-weight: 600; }
QLabel#appSub { color: #64748b; font-size: 12px; }
QLabel#sectionLabel { color: #64748b; font-size: 12px; font-weight: 700; }
QLabel#cuPreview { background: #0b1220; border-radius: 12px; color: #64748b; font-size: 12px; }
QLabel#cuStepLabel { color: #64748b; font-size: 12px; }
QLabel#cuHint { color: #94a3b8; font-size: 11px; }
QLabel#statusBar { color: #475569; font-size: 12px; padding: 0 4px; }
QTextBrowser#chatView { background: transparent; border: none; }
QPlainTextEdit#chatInput { background: #f8fafc; border: 1px solid #e2e8f0; border-radius: 10px; padding: 6px 8px; color: #0f172a; font-size: 13px; }
QPlainTextEdit#chatInput:focus { border: 1px solid #818cf8; background: #ffffff; }
QPushButton { background: #ffffff; border: 1px solid #cbd5e1; border-radius: 10px; padding: 6px 14px; color: #0f172a; font-weight: 600; font-size: 12px; }
QPushButton:hover { background: #f1f5f9; }
QPushButton:pressed { background: #e2e8f0; }
QPushButton:disabled { color: #94a3b8; background: #f1f5f9; border-color: #e2e8f0; }
QPushButton#talkBtn { background: #6366f1; color: #ffffff; border: none; border-radius: 20px; font-size: 14px; }
QPushButton#talkBtn:hover { background: #4f46e5; }
QPushButton#talkBtn:pressed { background: #4338ca; }
QPushButton#talkBtn:disabled { background: #c7d2fe; color: #eef2ff; }
QPushButton#sendBtn { background: #0ea5e9; color: #ffffff; border: none; }
QPushButton#sendBtn:hover { background: #0284c7; }
QPushButton#sendBtn:pressed { background: #0369a1; }
QPushButton#sendBtn:disabled { background: #bae6fd; color: #f0f9ff; }
QPushButton#stopBtn { background: #fee2e2; color: #b91c1c; border: 1px solid #fecaca; }
QPushButton#stopBtn:hover { background: #fecaca; }
QPushButton#stopBtn:disabled { background: #f8fafc; color: #cbd5e1; border-color: #e2e8f0; }
QPushButton#cuPauseBtn { background: #fef3c7; color: #92400e; border: 1px solid #fde68a; }
QPushButton#cuPauseBtn:hover { background: #fde68a; }
QPushButton#cuPauseBtn:disabled { background: #f8fafc; color: #cbd5e1; border-color: #e2e8f0; }
QCheckBox { color: #334155; spacing: 6px; font-size: 12px; }
QCheckBox#cuCheck { color: #0f172a; font-weight: 700; font-size: 13px; }
QComboBox { border: 1px solid #cbd5e1; border-radius: 10px; padding: 4px 10px; background: #ffffff; color: #0f172a; font-size: 12px; }
QProgressBar#cuProgress { background: #e2e8f0; border: none; border-radius: 3px; }
QProgressBar#cuProgress::chunk { background: #6366f1; border-radius: 3px; }
QPlainTextEdit#cuLog { background: #0f172a; color: #e2e8f0; border: 1px solid #1e293b; border-radius: 10px; font-family: Consolas, 'Microsoft YaHei'; font-size: 12px; padding: 6px; }
)QSS"));

    auto *central = new QWidget(this);
    central->setObjectName(QStringLiteral("centralRoot"));
    auto *root = new QVBoxLayout(central);
    root->setContentsMargins(18, 14, 18, 10);
    root->setSpacing(12);

    // ---------------- 顶部标题 ----------------
    auto *header = new QHBoxLayout();
    header->setSpacing(10);
    auto *titleBox = new QVBoxLayout();
    titleBox->setSpacing(2);
    auto *titleRow = new QHBoxLayout();
    titleRow->setSpacing(8);
    auto *title = new QLabel(QStringLiteral("VoiceChat"), central);
    title->setObjectName(QStringLiteral("appTitle"));
    auto *badge = new QLabel(QStringLiteral("Skydive 式语音双工 · Computer-Use"), central);
    badge->setObjectName(QStringLiteral("appBadge"));
    titleRow->addWidget(title);
    titleRow->addWidget(badge, 0, Qt::AlignVCenter);
    titleRow->addStretch(1);
    auto *sub = new QLabel(QStringLiteral("长按/点击说话，或开「免提模式」说「小乐」唤醒；打开悬浮窗即自动免提常听、无需唤醒词。勾选右侧「屏幕操作」后，打字或说话即可让 AI 看屏幕、点鼠标、画圈批注"), central);
    sub->setObjectName(QStringLiteral("appSub"));
    titleBox->addLayout(titleRow);
    titleBox->addWidget(sub);
    header->addLayout(titleBox, 1);
    m_hudBtn = new QPushButton(QStringLiteral("悬浮窗"), central);
    m_hudBtn->setMinimumHeight(32);
    m_hudBtn->setToolTip(QStringLiteral("桌面置顶悬浮窗：说话 / 回答 / 屏幕操作都在悬浮窗里完成，不用切回主窗口（也可用 --hud 启动）"));
    header->addWidget(m_hudBtn, 0, Qt::AlignVCenter);
    root->addLayout(header);

    // ---------------- 主体：左对话 / 右屏幕操作 ----------------
    auto *body = new QHBoxLayout();
    body->setSpacing(14);

    // ============ 左：对话卡片 ============
    auto *leftCard = new QFrame(central);
    leftCard->setObjectName(QStringLiteral("card"));
    auto *leftLay = new QVBoxLayout(leftCard);
    leftLay->setContentsMargins(16, 12, 16, 14);
    leftLay->setSpacing(10);

    auto *chatHead = new QHBoxLayout();
    chatHead->setSpacing(8);
    auto *chatTitle = new QLabel(QStringLiteral("对话"), leftCard);
    chatTitle->setObjectName(QStringLiteral("sectionLabel"));
    chatHead->addWidget(chatTitle);
    chatHead->addStretch(1);
    m_clearBtn = new QPushButton(QStringLiteral("清空对话"), leftCard);
    m_clearBtn->setMinimumHeight(30);
    chatHead->addWidget(m_clearBtn);
    m_settingsBtn = new QPushButton(QStringLiteral("设置"), leftCard);
    m_settingsBtn->setMinimumHeight(30);
    chatHead->addWidget(m_settingsBtn);
    leftLay->addLayout(chatHead);

    m_chat = new QTextBrowser(leftCard);
    m_chat->setObjectName(QStringLiteral("chatView"));
    m_chat->setOpenExternalLinks(false);
    leftLay->addWidget(m_chat, 1);

    m_input = new QPlainTextEdit(leftCard);
    m_input->setObjectName(QStringLiteral("chatInput"));
    m_input->setPlaceholderText(QStringLiteral("直接打字，或用下面的「长按/点击说话」录音；Ctrl+Enter 发送"));
    m_input->setFixedHeight(74);
    leftLay->addWidget(m_input);

    auto *row = new QHBoxLayout();
    row->setSpacing(8);

    m_styleBox = new QComboBox(leftCard);
    m_styleBox->addItem(QStringLiteral("长按说话"), int(TalkStyle::LongPress));
    m_styleBox->addItem(QStringLiteral("点击说话"), int(TalkStyle::Tap));
    m_styleBox->setToolTip(QStringLiteral("长按：按住说话、松开结束；点击：点一下开始，再点一下结束"));
    m_styleBox->setMinimumHeight(38);
    row->addWidget(m_styleBox);

    m_talkBtn = new QPushButton(QStringLiteral("按住说话"), leftCard);
    m_talkBtn->setObjectName(QStringLiteral("talkBtn"));
    m_talkBtn->setMinimumHeight(38);
    m_talkBtn->setMinimumWidth(124);
    row->addWidget(m_talkBtn);

    m_sendBtn = new QPushButton(QStringLiteral("发送"), leftCard);
    m_sendBtn->setObjectName(QStringLiteral("sendBtn"));
    m_sendBtn->setMinimumHeight(38);
    m_sendBtn->setMinimumWidth(72);
    row->addWidget(m_sendBtn);

    m_ttsCheck = new QCheckBox(QStringLiteral("朗读回答"), leftCard);
    m_ttsCheck->setObjectName(QStringLiteral("ttsCheck"));
    m_ttsCheck->setChecked(true);
    row->addWidget(m_ttsCheck);
    row->addStretch(1);

    m_handsfreeCheck = new QCheckBox(QStringLiteral("免提模式（主窗口内说「小乐」唤醒；悬浮窗内直接说话，无需唤醒词）"), leftCard);
    row->addWidget(m_handsfreeCheck);
    leftLay->addLayout(row);

    // ============ 右：屏幕操作（computer-use）工作台 ============
    auto *rightCard = new QFrame(central);
    rightCard->setObjectName(QStringLiteral("card"));
    rightCard->setMinimumWidth(420);
    rightCard->setMaximumWidth(480);
    auto *rightLay = new QVBoxLayout(rightCard);
    rightLay->setContentsMargins(16, 12, 16, 14);
    rightLay->setSpacing(8);

    auto *cuHead = new QHBoxLayout();
    cuHead->setSpacing(6);
    auto *cuTitle = new QLabel(QStringLiteral("屏幕操作 · COMPUTER-USE"), rightCard);
    cuTitle->setObjectName(QStringLiteral("sectionLabel"));
    cuHead->addWidget(cuTitle);
    cuHead->addStretch(1);
    m_cuPauseBtn = new QPushButton(QStringLiteral("暂停"), rightCard);
    m_cuPauseBtn->setObjectName(QStringLiteral("cuPauseBtn"));
    m_cuPauseBtn->setMinimumHeight(28);
    m_cuPauseBtn->setEnabled(false);
    m_cuPauseBtn->setToolTip(QStringLiteral("软暂停：暂停注入鼠标/键盘动作，恢复后按序补执行（等同于用户开口打断）"));
    cuHead->addWidget(m_cuPauseBtn);
    m_cuStopBtn = new QPushButton(QStringLiteral("停止"), rightCard);
    m_cuStopBtn->setObjectName(QStringLiteral("stopBtn"));
    m_cuStopBtn->setMinimumHeight(28);
    m_cuStopBtn->setEnabled(false);
    m_cuStopBtn->setToolTip(QStringLiteral("立即中止当前屏幕任务（等同于 Esc）"));
    cuHead->addWidget(m_cuStopBtn);
    rightLay->addLayout(cuHead);

    m_cuCheck = new QCheckBox(QStringLiteral("启用屏幕操作（截屏 → 看图 → 点鼠标 / 打字 / 画圈批注）"), rightCard);
    m_cuCheck->setObjectName(QStringLiteral("cuCheck"));
    m_cuCheck->setToolTip(QStringLiteral(
        "勾选后，下一条消息/语音会启动 computer-use loop：\n"
        "截屏 → 视觉大模型 → 动作 DSL（click/type/circle/label…）→ SendInput 注入 → 复核 → 再截屏。\n"
        "免提模式下开口说话会自动软暂停并作为插话；Esc 或「停止」随时急停。"));
    rightLay->addWidget(m_cuCheck);

    m_cuPreview = new QLabel(rightCard);
    m_cuPreview->setObjectName(QStringLiteral("cuPreview"));
    m_cuPreview->setAlignment(Qt::AlignCenter);
    m_cuPreview->setMinimumHeight(212);
    m_cuPreview->setMaximumHeight(260);
    m_cuPreview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_cuPreview->setText(QStringLiteral("实时预览（截屏 + 批注）\n勾选上方开关后，发送一条消息即可开始"));
    m_cuPreview->setToolTip(QStringLiteral("每一步模型看到的屏幕截图 + AI 刚画上的批注，合成后在这里实时预览"));
    rightLay->addWidget(m_cuPreview, 1);

    auto *progressRow = new QHBoxLayout();
    progressRow->setSpacing(8);
    m_cuProgress = new QProgressBar(rightCard);
    m_cuProgress->setObjectName(QStringLiteral("cuProgress"));
    m_cuProgress->setTextVisible(false);
    m_cuProgress->setFixedHeight(6);
    m_cuProgress->setRange(0, 12);
    m_cuProgress->setValue(0);
    progressRow->addWidget(m_cuProgress, 1);
    m_cuStepLabel = new QLabel(QStringLiteral("空闲 · 等待指令"), rightCard);
    m_cuStepLabel->setObjectName(QStringLiteral("cuStepLabel"));
    progressRow->addWidget(m_cuStepLabel);
    rightLay->addLayout(progressRow);

    m_cuLog = new QPlainTextEdit(rightCard);
    m_cuLog->setObjectName(QStringLiteral("cuLog"));
    m_cuLog->setReadOnly(true);
    m_cuLog->setMinimumHeight(120);
    m_cuLog->setPlaceholderText(QStringLiteral("动作日志：每一步截图、模型给的动作行、执行结果都会出现在这里"));
    rightLay->addWidget(m_cuLog, 1);

    auto *cuFoot = new QHBoxLayout();
    cuFoot->setSpacing(8);
    m_cuOpenBtn = new QPushButton(QStringLiteral("打开会话目录"), rightCard);
    m_cuOpenBtn->setMinimumHeight(28);
    m_cuOpenBtn->setEnabled(false);
    m_cuOpenBtn->setToolTip(QStringLiteral("在资源管理器里打开本次任务的会话存储（history.txt / events.jsonl / frames）"));
    cuFoot->addWidget(m_cuOpenBtn);
    cuFoot->addStretch(1);
    auto *cuHint = new QLabel(QStringLiteral("Esc 全局急停（任务期间生效）· 说话可打断/插话"), rightCard);
    cuHint->setObjectName(QStringLiteral("cuHint"));
    cuFoot->addWidget(cuHint);
    rightLay->addLayout(cuFoot);

    body->addWidget(leftCard, 5);
    body->addWidget(rightCard, 4);
    root->addLayout(body, 1);

    // ---------------- 底部状态栏 ----------------
    m_status = new QLabel(central);
    m_status->setObjectName(QStringLiteral("statusBar"));
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(m_status);

    setCentralWidget(central);

    connect(m_cuStopBtn, &QPushButton::clicked, this, [this]() {
        m_loop->stopTask(QStringLiteral("用户点击「停止屏幕任务」"));
    });
    connect(m_cuPauseBtn, &QPushButton::clicked, this, [this]() {
        if (!m_loop->running())
            return;
        const bool toPause = !m_loop->paused();
        if (toPause) {
            m_voiceInitiatedPause = false;
            if (m_phase == Phase::Idle)
                m_vad->reset();
        }
        m_loop->softPause(toPause);
    });
    connect(m_cuOpenBtn, &QPushButton::clicked, this, [this]() {
        const QString dir = m_loop->sessionDir();
        if (!dir.isEmpty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });
    connect(m_cuCheck, &QCheckBox::toggled, this, [this](bool on) {
        if (!on && m_loop->running())
            m_loop->stopTask(QStringLiteral("关闭「屏幕操作」开关"));
        if (m_hud) {
            m_hud->setComputerUseEnabled(on);
            // 开启「屏幕操作」= 进入悬浮窗工作模式：语音、回答、步骤时间线、暂停/停止都在悬浮窗里
            if (on)
                showHud();
        }
        if (!on) {
            setStatus(QStringLiteral("屏幕操作已关闭"));
        } else if (m_mode == Mode::Handsfree) {
            setStatus(QStringLiteral("屏幕操作已开启 · 悬浮窗语音模式：免提常听中（无需唤醒词，直接说话；任务中开口 = 打断/插话）"));
        } else {
            setStatus(QStringLiteral("屏幕操作已开启 · 悬浮窗已就绪（配好百度语音后打开悬浮窗即免提常听、无需唤醒词；当前可打字或点悬浮窗麦克风说话）"));
        }
    });
    connect(m_hudBtn, &QPushButton::clicked, this, [this]() {
        if (m_hud && m_hud->isVisible())
            hideHud();
        else
            showHud();
    });
    auto *escShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(escShortcut, &QShortcut::activated, this, [this]() {
        if (m_loop && m_loop->running())
            m_loop->stopTask(QStringLiteral("Esc 急停"));
    });

    connect(m_sendBtn, &QPushButton::clicked, this, &MainWindow::sendCurrentInput);
    connect(m_settingsBtn, &QPushButton::clicked, this, &MainWindow::openSettings);
    connect(m_clearBtn, &QPushButton::clicked, this, [this]() {
        m_msgs.clear();
        m_streamText.clear();
        renderChat();
        setStatus(QStringLiteral("已清空对话"));
    });

    connect(m_styleBox, &QComboBox::currentIndexChanged, this, [this](int idx) {
        setTalkStyle(static_cast<TalkStyle>(m_styleBox->itemData(idx).toInt()));
        QSettings *s = appSettings();
        s->setValue(QStringLiteral("voice/style"),
                    m_talkStyle == TalkStyle::Tap ? QStringLiteral("tap") : QStringLiteral("longpress"));
        s->sync();
    });

    connect(m_talkBtn, &QPushButton::pressed, this, [this]() {
        if (m_talkStyle == TalkStyle::LongPress)
            startTalking();
    });
    connect(m_talkBtn, &QPushButton::released, this, [this]() {
        if (m_talkStyle == TalkStyle::LongPress)
            stopTalking();
    });
    connect(m_talkBtn, &QPushButton::clicked, this, [this]() {
        if (m_talkStyle != TalkStyle::Tap)
            return;
        if (m_talking)
            stopTalking();
        else
            startTalking();
    });

    connect(m_handsfreeCheck, &QCheckBox::toggled, this, &MainWindow::setHandsfree);

    auto *sendShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Return")), this);
    connect(sendShortcut, &QShortcut::activated, this, &MainWindow::sendCurrentInput);
    auto *sendShortcut2 = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Enter")), this);
    connect(sendShortcut2, &QShortcut::activated, this, &MainWindow::sendCurrentInput);

    renderChat();
}

void MainWindow::loadSettings()
{
    QSettings *s = appSettings();
    m_asr->setAppId(s->value(QStringLiteral("asr/appid"), 0).toInt());
    m_asr->setApiKey(s->value(QStringLiteral("asr/apikey")).toString());
    m_asr->setDevPid(s->value(QStringLiteral("asr/devpid"), 15372).toInt());

    m_llm->setEndpoint(QUrl(s->value(QStringLiteral("llm/baseurl"),
                                    QStringLiteral("https://api.deepseek.com/v1/chat/completions")).toString()));
    m_llm->setModel(s->value(QStringLiteral("llm/model"), QStringLiteral("deepseek-chat")).toString());
    m_llm->setApiKey(s->value(QStringLiteral("llm/apikey")).toString());

    m_systemPrompt = s->value(QStringLiteral("llm/system"),
                              QStringLiteral("你是一个中文语音助手，回答简洁口语化，适合朗读，不要使用 Markdown 格式。"))
                         .toString();

    // 朗读：默认走百度语音合成（音色更好、可调速），失败自动回退本机 SAPI
    m_tts->setCredentials(s->value(QStringLiteral("asr/apikey")).toString(),
                          s->value(QStringLiteral("asr/secret")).toString());
    m_tts->setEngine(s->value(QStringLiteral("tts/engine"), QStringLiteral("baidu")).toString());
    m_tts->setVoice(s->value(QStringLiteral("tts/per"), 4).toInt());
    m_tts->setSpeed(s->value(QStringLiteral("tts/spd"), 8).toInt());

    // 手动说话方式：长按 / 点击
    const QString style = s->value(QStringLiteral("voice/style"), QStringLiteral("longpress")).toString();
    setTalkStyle(style == QLatin1String("tap") ? TalkStyle::Tap : TalkStyle::LongPress);
    if (m_styleBox) {
        const int idx = m_styleBox->findData(int(m_talkStyle));
        if (idx >= 0 && idx != m_styleBox->currentIndex()) {
            QSignalBlocker block(m_styleBox);
            m_styleBox->setCurrentIndex(idx);
        }
    }

    // 测试钩子（与 VOICECHAT_SIM_WAV / VOICECHAT_DEBUG 同风格）：
    //   VOICECHAT_LLM_BASEURL / _MODEL / _APIKEY 覆盖 [llm] 配置（例如指向本地 mock）；
    //   VOICECHAT_CU=1 预置勾选「屏幕操作」。
    const QString envBase = qEnvironmentVariable("VOICECHAT_LLM_BASEURL");
    if (!envBase.isEmpty()) {
        m_llm->setEndpoint(QUrl(envBase));
        m_llm->setModel(qEnvironmentVariable("VOICECHAT_LLM_MODEL", QStringLiteral("mock-vl")));
        m_llm->setApiKey(qEnvironmentVariable("VOICECHAT_LLM_APIKEY", QStringLiteral("sk-local-test")));
    }
    if (qEnvironmentVariableIntValue("VOICECHAT_CU") != 0 && m_cuCheck) {
        QSignalBlocker block(m_cuCheck);
        m_cuCheck->setChecked(true);
    }

    // computer-use 参数（[computer_use] 节）
    if (m_loop) {
        m_loop->setMaxSteps(s->value(QStringLiteral("computer_use/max_steps"), kDefaultCuMaxSteps).toInt());
        m_loop->setSettleMs(s->value(QStringLiteral("computer_use/settle_ms"), 400).toInt());
        m_loop->setAnnotateEnabled(s->value(QStringLiteral("computer_use/annotate"), true).toBool());
        const bool cuOn = s->value(QStringLiteral("computer_use/enabled"), false).toBool();
        if (m_cuCheck && qEnvironmentVariableIntValue("VOICECHAT_CU") == 0) {
            QSignalBlocker block(m_cuCheck);
            m_cuCheck->setChecked(cuOn);
        }
    }
}

void MainWindow::setTalkStyle(TalkStyle style)
{
    m_talkStyle = style;
    refreshTalkButton();
    if (m_hud)
        m_hud->setTalkStyle(style == TalkStyle::Tap ? 1 : 0);
    if (m_styleBox) {
        m_styleBox->setToolTip(style == TalkStyle::Tap
                                   ? QStringLiteral("点击模式：点一下开始录音，再点一下结束并识别")
                                   : QStringLiteral("长按模式：按住按钮说话，松开结束并识别"));
    }
}

void MainWindow::refreshTalkButton()
{
    if (m_hud) {
        m_hud->setMicActive(m_talking);
        syncHud();
    }
    if (!m_talkBtn)
        return;
    if (m_mode == Mode::Handsfree) {
        m_talkBtn->setText(QStringLiteral("免提中"));
        return;
    }
    if (m_talkStyle == TalkStyle::Tap)
        m_talkBtn->setText(m_talking ? QStringLiteral("点击结束") : QStringLiteral("点击说话"));
    else
        m_talkBtn->setText(m_talking ? QStringLiteral("松开结束") : QStringLiteral("按住说话"));
}

void MainWindow::applyConfig()
{
    const bool asrOk = m_asr->configured();
    const bool llmOk = !m_llm->apiKey().isEmpty();
    if (!asrOk || !llmOk) {
        setStatus(QStringLiteral("缺少凭据：%1%2")
                      .arg(asrOk ? QString() : QStringLiteral("百度语音 AppID/API Key "))
                      .arg(llmOk ? QString() : QStringLiteral("大模型 API Key")));
    } else {
        setStatus(QStringLiteral("就绪 · %1").arg(m_llm->model()));
    }
}

void MainWindow::openSettings()
{
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("设置"));
    dlg.resize(620, 700);

    auto *form = new QFormLayout();
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setSpacing(10);

    auto *appIdEdit = new QLineEdit(QString::number(m_asr->appId()), &dlg);
    appIdEdit->setValidator(new QIntValidator(0, 999999999, appIdEdit));
    auto *asrKeyEdit = new QLineEdit(m_asr->apiKey(), &dlg);
    asrKeyEdit->setEchoMode(QLineEdit::PasswordEchoOnEdit);
    auto *asrSecretEdit = new QLineEdit(appSettings()->value(QStringLiteral("asr/secret")).toString(), &dlg);
    asrSecretEdit->setEchoMode(QLineEdit::PasswordEchoOnEdit);
    asrSecretEdit->setPlaceholderText(QStringLiteral("用于百度语音合成取 token（识别本身不需要）"));

    auto *voiceCombo = new QComboBox(&dlg);
    voiceCombo->addItem(QStringLiteral("度小美 · 女声（标准播报）"), 0);
    voiceCombo->addItem(QStringLiteral("度小鹿 · 女声（年轻活泼，推荐）"), 4);
    voiceCombo->addItem(QStringLiteral("度逍遥 · 男声"), 1);
    voiceCombo->addItem(QStringLiteral("度丫丫 · 女声（童声）"), 3);
    voiceCombo->addItem(QStringLiteral("度小娇 · 女声（偏甜）"), 5);
    voiceCombo->addItem(QStringLiteral("度小鹿Plus · 高清音质"), 5118);
    {
        const int vi = voiceCombo->findData(m_tts->voice());
        voiceCombo->setCurrentIndex(vi >= 0 ? vi : 0);
    }

    auto *speedCombo = new QComboBox(&dlg);
    speedCombo->addItem(QStringLiteral("5 · 正常（百度默认）"), 5);
    speedCombo->addItem(QStringLiteral("7 · 略快"), 7);
    speedCombo->addItem(QStringLiteral("8 · 快（默认）"), 8);
    speedCombo->addItem(QStringLiteral("10 · 很快"), 10);
    speedCombo->addItem(QStringLiteral("12 · 极快"), 12);
    {
        const int si = speedCombo->findData(m_tts->speed());
        speedCombo->setCurrentIndex(si >= 0 ? si : 2);
    }

    auto *pidCombo = new QComboBox(&dlg);
    pidCombo->addItem(QStringLiteral("15372 · 普通话（推荐）"), 15372);
    pidCombo->addItem(QStringLiteral("1537 · 纯中文（无标点）"), 1537);
    pidCombo->addItem(QStringLiteral("19362 · 远场中文"), 19362);
    const int idx = pidCombo->findData(m_asr->devPid());
    pidCombo->setCurrentIndex(idx >= 0 ? idx : 0);

    auto *baseEdit = new QLineEdit(m_llm->endpoint().toString(), &dlg);
    baseEdit->setPlaceholderText(QStringLiteral("如 https://api.deepseek.com/v1/chat/completions"));
    auto *modelEdit = new QLineEdit(m_llm->model(), &dlg);
    auto *llmKeyEdit = new QLineEdit(m_llm->apiKey(), &dlg);
    llmKeyEdit->setEchoMode(QLineEdit::PasswordEchoOnEdit);

    auto *sysEdit = new QPlainTextEdit(m_systemPrompt, &dlg);
    sysEdit->setFixedHeight(80);

    // 屏幕操作单次任务最大步数：默认 50，可在这里按需修改（写入 [computer_use] max_steps）
    auto *maxStepsSpin = new QSpinBox(&dlg);
    maxStepsSpin->setObjectName(QStringLiteral("maxStepsSpin"));
    maxStepsSpin->setRange(1, 500);
    maxStepsSpin->setSingleStep(5);
    maxStepsSpin->setValue(m_loop ? m_loop->maxSteps() : kDefaultCuMaxSteps);
    maxStepsSpin->setSuffix(QStringLiteral(" 步"));
    maxStepsSpin->setToolTip(QStringLiteral("单次屏幕操作任务最多执行多少步（每步 = 截一张屏 → 模型思考 → 执行动作）；默认 50，范围 1–500"));

    // 视觉模型快捷填充（屏幕操作需要能看图的模型）+「测试视觉能力」按钮（发一张 64×64 小图，看模型是否回复）
    auto *presetCombo = new QComboBox(&dlg);
    presetCombo->addItem(QStringLiteral("自定义（不改接口地址 / 模型）"), 0);
    presetCombo->addItem(QStringLiteral("SiliconFlow · deepseek-ai/DeepSeek-V4.1-Flash（已实测能看图）"), 1);
    presetCombo->addItem(QStringLiteral("DeepSeek 官方 · deepseek-flash（需账户有余额）"), 2);
    presetCombo->addItem(QStringLiteral("通义千问兼容模式 · qwen-vl-max"), 3);
    connect(presetCombo, &QComboBox::activated, &dlg, [presetCombo, baseEdit, modelEdit](int idx) {
        switch (presetCombo->itemData(idx).toInt()) {
        case 1:
            baseEdit->setText(QStringLiteral("https://api.siliconflow.cn/v1/chat/completions"));
            modelEdit->setText(QStringLiteral("deepseek-ai/DeepSeek-V4.1-Flash"));
            break;
        case 2:
            baseEdit->setText(QStringLiteral("https://api.deepseek.com/v1/chat/completions"));
            modelEdit->setText(QStringLiteral("deepseek-flash"));
            break;
        case 3:
            baseEdit->setText(QStringLiteral("https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions"));
            modelEdit->setText(QStringLiteral("qwen-vl-max"));
            break;
        default:
            break;
        }
    });
    auto *visionRow = new QWidget(&dlg);
    {
        auto *vr = new QHBoxLayout(visionRow);
        vr->setContentsMargins(0, 0, 0, 0);
        vr->setSpacing(8);
        auto *testVisionBtn = new QPushButton(QStringLiteral("测试视觉能力"), visionRow);
        testVisionBtn->setObjectName(QStringLiteral("testVisionBtn"));
        testVisionBtn->setToolTip(QStringLiteral("用当前填写的接口地址 / 模型 / Key 发一张 64×64 双色小图，能回复即说明支持图片输入"));
        auto *visionTestLabel = new QLabel(QStringLiteral("未测试"), visionRow);
        visionTestLabel->setObjectName(QStringLiteral("visionTestLabel"));
        visionTestLabel->setStyleSheet(QStringLiteral("color:#64748b; font-size:12px;"));
        visionTestLabel->setWordWrap(true);
        vr->addWidget(testVisionBtn);
        vr->addWidget(visionTestLabel, 1);
        connect(testVisionBtn, &QPushButton::clicked, &dlg, [=, &dlg]() {
            const QString ep = baseEdit->text().trimmed();
            const QString md = modelEdit->text().trimmed();
            const QString key = llmKeyEdit->text().trimmed();
            if (ep.isEmpty() || md.isEmpty()) {
                visionTestLabel->setStyleSheet(QStringLiteral("color:#dc2626; font-size:12px;"));
                visionTestLabel->setText(QStringLiteral("请先填接口地址和模型名"));
                return;
            }
            QImage img(64, 64, QImage::Format_RGB32);
            img.fill(QColor(QStringLiteral("#2563eb")));
            for (int y = 0; y < 64; ++y)
                for (int x = 34; x < 64; ++x)
                    img.setPixelColor(x, y, QColor(QStringLiteral("#f97316")));
            QByteArray png;
            QBuffer buf(&png);
            buf.open(QIODevice::WriteOnly);
            img.save(&buf, "PNG");
            buf.close();
            const QString dataUrl = QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
            QJsonArray content;
            content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                       {QStringLiteral("text"), QStringLiteral("这是一张测试图片：左边蓝色右边橙色。请只回复四个字符：看到了")}});
            content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("image_url")},
                                       {QStringLiteral("image_url"), QJsonObject{{QStringLiteral("url"), dataUrl}}}});
            QJsonArray msgs;
            msgs.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), content}});
            testVisionBtn->setEnabled(false);
            visionTestLabel->setStyleSheet(QStringLiteral("color:#64748b; font-size:12px;"));
            visionTestLabel->setText(QStringLiteral("请求中…（最多等 30 秒）"));
            auto *cli = new OpenAIChatClient(&dlg);
            cli->setTimeoutMs(30000);
            cli->setMaxRetries(0);
            cli->setEndpoint(QUrl(ep));
            cli->setModel(md);
            cli->setApiKey(key);
            connect(cli, &OpenAIChatClient::finished, &dlg, [=](const QString &full) {
                QString r = full.simplified();
                if (r.size() > 40)
                    r = r.left(40) + QStringLiteral("…");
                visionTestLabel->setStyleSheet(QStringLiteral("color:#15803d; font-size:12px; font-weight:600;"));
                visionTestLabel->setText(QStringLiteral("通过：模型能看图，回复：%1").arg(r.isEmpty() ? QStringLiteral("（空）") : r));
                testVisionBtn->setEnabled(true);
                cli->deleteLater();
            });
            connect(cli, &OpenAIChatClient::failed, &dlg, [=](const QString &err) {
                QString e = err.simplified();
                if (e.size() > 90)
                    e = e.left(90) + QStringLiteral("…");
                visionTestLabel->setStyleSheet(QStringLiteral("color:#dc2626; font-size:12px;"));
                visionTestLabel->setText(QStringLiteral("未通过：不支持图片或调用失败：%1").arg(e));
                testVisionBtn->setEnabled(true);
                cli->deleteLater();
            });
            cli->sendChat(msgs);
        });
    }

    form->addRow(QStringLiteral("百度 AppID"), appIdEdit);
    form->addRow(QStringLiteral("百度 API Key"), asrKeyEdit);
    form->addRow(QStringLiteral("百度 Secret Key"), asrSecretEdit);
    form->addRow(QStringLiteral("识别模型 dev_pid"), pidCombo);
    form->addRow(QStringLiteral("朗读音色"), voiceCombo);
    form->addRow(QStringLiteral("朗读语速"), speedCombo);
    form->addRow(QStringLiteral("大模型 接口地址"), baseEdit);
    form->addRow(QStringLiteral("大模型 模型名"), modelEdit);
    form->addRow(QStringLiteral("视觉模型快捷填充"), presetCombo);
    form->addRow(QStringLiteral("看图能力测试"), visionRow);
    form->addRow(QStringLiteral("屏幕操作最大步数"), maxStepsSpin);
    form->addRow(QStringLiteral("大模型 API Key"), llmKeyEdit);
    form->addRow(QStringLiteral("系统提示词"), sysEdit);

    auto *hint = new QLabel(QStringLiteral(
        "百度凭据在 console.bce.baidu.com → 语音技术 → 应用列表 → 应用详情「展开」可见；\n"
        "接口地址填 OpenAI 兼容的 /chat/completions 完整 URL（DeepSeek、SiliconFlow、通义、Kimi、本地 Ollama 均可）。\n"
        "「屏幕操作」要把整屏截图发给模型，必须用支持图片输入的视觉模型：先选「视觉模型快捷填充」，填好 Key 后点「测试视觉能力」。\n"
        "「屏幕操作最大步数」默认 50 步，范围 1–500，改完点确定立即生效。"),
        &dlg);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color:#64748b;"));

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    auto *layout = new QVBoxLayout(&dlg);
    layout->addLayout(form);
    layout->addWidget(hint);
    layout->addWidget(buttons);

    if (dlg.exec() != QDialog::Accepted)
        return;

    QSettings *s = appSettings();
    s->setValue(QStringLiteral("asr/appid"), appIdEdit->text().toInt());
    s->setValue(QStringLiteral("asr/apikey"), asrKeyEdit->text().trimmed());
    s->setValue(QStringLiteral("asr/secret"), asrSecretEdit->text().trimmed());
    s->setValue(QStringLiteral("asr/devpid"), pidCombo->currentData().toInt());
    s->setValue(QStringLiteral("tts/per"), voiceCombo->currentData().toInt());
    s->setValue(QStringLiteral("tts/spd"), speedCombo->currentData().toInt());
    s->setValue(QStringLiteral("llm/baseurl"), baseEdit->text().trimmed());
    s->setValue(QStringLiteral("llm/model"), modelEdit->text().trimmed());
    s->setValue(QStringLiteral("llm/apikey"), llmKeyEdit->text().trimmed());
    s->setValue(QStringLiteral("llm/system"), sysEdit->toPlainText().trimmed());
    const int maxSteps = maxStepsSpin->value();
    s->setValue(QStringLiteral("computer_use/max_steps"), maxSteps);
    s->sync();

    m_asr->setAppId(appIdEdit->text().toInt());
    m_asr->setApiKey(asrKeyEdit->text().trimmed());
    m_asr->setDevPid(pidCombo->currentData().toInt());
    m_tts->setCredentials(asrKeyEdit->text().trimmed(), asrSecretEdit->text().trimmed());
    m_tts->setVoice(voiceCombo->currentData().toInt());
    m_tts->setSpeed(speedCombo->currentData().toInt());
    m_llm->setEndpoint(QUrl(baseEdit->text().trimmed()));
    m_llm->setModel(modelEdit->text().trimmed());
    m_llm->setApiKey(llmKeyEdit->text().trimmed());
    m_systemPrompt = sysEdit->toPlainText().trimmed();
    if (m_loop)
        m_loop->setMaxSteps(maxSteps);

    applyConfig();
    // 刚填好百度语音凭据且悬浮窗正开着：立刻进入免提常听（否则用户要重新开关一次悬浮窗才会开麦）
    if (isHudVisible())
        enterHudVoiceMode();
}

// ---------------------------------------------------------------- 手动模式

void MainWindow::startTalking()
{
    if (m_mode != Mode::PushToTalk || m_talking || m_waiting)
        return;
    if (!m_asr->configured()) {
        setStatus(QStringLiteral("请先在「设置」里填百度语音 AppID 与 API Key"));
        return;
    }
    if (m_phase == Phase::Speaking)
        m_tts->stop();

    m_talking = true;
    m_phase = Phase::Capturing;
    m_micBytes = 0;
    m_talkClock.start();
    refreshTalkButton();
    m_input->clear();
    m_asr->start();

    if (!m_simPcm.isEmpty()) {
        // 测试钩子：用 WAV 顶替麦克风
        m_simOffset = 0;
        m_simTimer->start();
    } else {
        QString err;
        if (!m_recorder->start(&err)) {
            m_talking = false;
            m_phase = Phase::Idle;
            refreshTalkButton();
            m_asr->abort();
            setStatus(err);
            return;
        }
    }
    setStatus(m_talkStyle == TalkStyle::Tap ? QStringLiteral("正在听… 再点一下结束")
                                            : QStringLiteral("正在听… 松开按钮结束"));
}

void MainWindow::stopTalking()
{
    if (!m_talking)
        return;
    m_talking = false;
    refreshTalkButton();
    m_phase = Phase::Recognizing;
    if (m_simTimer->isActive())
        m_simTimer->stop();
    else
        m_recorder->stop();
    m_asr->finish();
    armVoiceWatchdog(8000);

    const bool tooShort = m_talkClock.isValid() && m_talkClock.elapsed() < 350;
    if (tooShort)
        setStatus(m_talkStyle == TalkStyle::Tap ? QStringLiteral("说话时间太短，说完整句再点结束")
                                                : QStringLiteral("按住时间太短，说完整句再松开"));
    else
        setStatus(QStringLiteral("识别中…"));
}

// ---------------------------------------------------------------- 免提模式

void MainWindow::setHandsfree(bool on)
{
    if (on) {
        if (!m_asr->configured()) {
            setStatus(QStringLiteral("请先在「设置」里填百度语音 AppID 与 API Key"));
            m_handsfreeCheck->setChecked(false);
            return;
        }
        const QString simWav = qEnvironmentVariable("VOICECHAT_SIM_WAV");
        if (!simWav.isEmpty()) {
            m_simPcm = loadWav16k(simWav);
            m_simOffset = 0;
            if (m_simPcm.isEmpty()) {
                setStatus(QStringLiteral("模拟音频读取失败：%1").arg(simWav));
                m_handsfreeCheck->setChecked(false);
                return;
            }
        } else {
            QString err;
            if (!m_recorder->start(&err)) {
                setStatus(err);
                m_handsfreeCheck->setChecked(false);
                return;
            }
        }
        m_mode = Mode::Handsfree;
        m_inDialog = m_hudVoiceMode; // 悬浮窗语音模式无需唤醒词，直接处于对话态
        m_phase = Phase::Idle;
        m_preRoll.clear();
        m_vad->reset();
        m_vad->setThresholdScale(1.0);
        m_talkBtn->setEnabled(false);
        refreshTalkButton();
        m_idleTimer->stop();
        if (m_hud)
            m_hud->setHandsfree(true);
        setStatus(m_hudVoiceMode ? QStringLiteral("免提常听中 · 无需唤醒词，直接说话即可（悬浮窗语音模式）")
                                 : QStringLiteral("待唤醒：说「小乐」"));
        if (!simWav.isEmpty())
            m_simTimer->start();
    } else {
        if (m_hud)
            m_hud->setHandsfree(false);
        m_hudVoiceMode = false;
        m_mode = Mode::PushToTalk;
        if (m_voiceWatchdog)
            m_voiceWatchdog->stop();
        m_voiceInitiatedPause = false;
        m_voiceCommandHandled = false;
        m_simTimer->stop();
        m_idleTimer->stop();
        m_asr->abort();
        m_recorder->stop();
        m_vad->reset();
        m_vad->setThresholdScale(1.0);
        m_preRoll.clear();
        m_phase = Phase::Idle;
        m_inDialog = false;
        m_talkBtn->setEnabled(true);
        refreshTalkButton();
        setStatus(QStringLiteral("就绪（免提已关闭）"));
    }
}

void MainWindow::onMicChunk(const QByteArray &pcm)
{
    m_micBytes += pcm.size();

    if (m_mode == Mode::Handsfree) {
        m_preRoll.append(pcm);
        if (m_preRoll.size() > 24000) // 约 750ms 的预录，避免吃掉唤醒词的开头
            m_preRoll.remove(0, m_preRoll.size() - 24000);
    }

    if (m_talking || m_phase == Phase::Capturing)
        m_asr->feedAudio(pcm);

    if (m_mode == Mode::Handsfree)
        m_vad->feed(pcm);
}

void MainWindow::onSpeechStarted()
{
    // computer-use 运行中：用户一开口就软暂停（新到的输入动作排队，等恢复后执行）。
    // 只有「由这次开口触发」的暂停才允许在识别空/失败时自动恢复；手动暂停保持不动。
    if (m_loop && m_loop->running() && !m_loop->paused()) {
        m_voiceInitiatedPause = true;
        m_loop->softPause(true);
    }

    if (m_mode != Mode::Handsfree)
        return;

    if (m_phase == Phase::Speaking) {
        // 打断播报：立刻停掉 TTS，把正在说的话当成新问题
        m_tts->stop();
        setStatus(QStringLiteral("打断播报，正在听…"));
        beginUtterance(m_preRoll);
        return;
    }

    if (m_phase == Phase::Idle || m_phase == Phase::Recognizing) {
        // Idle：正常开始新一轮；Recognizing：上一条 final 迟迟不回时，用户已再次开口，
        // 直接中止旧识别、把新语音当成新一轮（避免旧连接卡住导致后面所有语音都“没反应”）
        if (m_phase == Phase::Recognizing) {
            if (m_voiceWatchdog)
                m_voiceWatchdog->stop();
            m_asr->abort();
        }
        beginUtterance(m_preRoll);
    }
    // Capturing / Thinking 时不重复开一轮
}

void MainWindow::onSpeechEnded()
{
    if (m_mode != Mode::Handsfree)
        return;
    if (m_phase == Phase::Capturing)
        endUtterance();
}

void MainWindow::beginUtterance(const QByteArray &preRoll)
{
    m_voiceCommandHandled = false; // 新一轮语音：partial 命令触发标记归零
    m_talking = false;
    m_phase = Phase::Capturing;
    m_idleTimer->stop();
    m_asr->start();
    if (!preRoll.isEmpty())
        m_asr->feedAudio(preRoll);
    // VAD 迟迟不判「说完」（环境噪/回声让 m_active 一直为真）时强制收尾，别让任务永远卡在软暂停
    armVoiceWatchdog(9000);
    setStatus(m_inDialog ? QStringLiteral("我在听…") : QStringLiteral("正在听…"));
}

void MainWindow::endUtterance()
{
    m_phase = Phase::Recognizing;
    m_asr->finish();
    armVoiceWatchdog(8000);
    setStatus(QStringLiteral("识别中…"));
}

void MainWindow::armVoiceWatchdog(int ms)
{
    if (m_voiceWatchdog)
        m_voiceWatchdog->start(ms);
}

void MainWindow::recoverStuckVoice(const QString &reason)
{
    if (m_voiceWatchdog)
        m_voiceWatchdog->stop();
    m_talking = false;
    refreshTalkButton();
    m_asr->abort();
    m_vad->reset();
    m_phase = Phase::Idle;
    const bool wasPaused = m_loop && m_loop->running() && m_loop->paused();
    if (wasPaused && m_voiceInitiatedPause)
        m_loop->softPause(false);
    setStatus(wasPaused ? QStringLiteral("%1（若处于暂停，请再说「继续」）").arg(reason) : reason);
    resumeListening();
}

void MainWindow::handleRecognized(const QString &text)
{
    if (text.isEmpty()) {
        // 只有「开口说话」触发的软暂停才在没听清时自动恢复；手动暂停必须听到「继续/恢复」或点「继续」才恢复
        if (m_loop && m_loop->running() && m_loop->paused() && m_voiceInitiatedPause)
            m_loop->softPause(false);
        setStatus(m_loop && m_loop->running() && m_loop->paused()
                      ? QStringLiteral("没听清 · 暂停中，说「继续」恢复")
                      : QStringLiteral("没听清，再说一次？"));
        resumeListening();
        return;
    }

    // computer-use 运行中：把识别到的话当「插话」（或停止指令），而不是新问题
    if (m_loop && m_loop->running()) {
        const bool wasPaused = m_loop->paused();
        QString t = text.trimmed();
        QString rest;
        if (stripWakeWord(t, &rest) && !rest.isEmpty())
            t = rest;
        if (isStopCommand(t)) {
            m_loop->stopTask(QStringLiteral("语音停止：%1").arg(t));
        } else if (wasPaused && (isPauseCommand(t) || (m_voiceCommandHandled && !isResumeCommand(t)))) {
            // 暂停中又说「暂停」，或 partial 已经触发过暂停、final 是同句剩余识别结果：
            // 必须保持暂停，绝不能掉进下面的通用插话分支把任务误恢复（旧版 bug）
            m_voiceInitiatedPause = false;
            setStatus(QStringLiteral("已暂停屏幕动作 · 说「继续」或点「继续」恢复"));
        } else if (wasPaused && isResumeCommand(t)) {
            // 暂停中明确说「继续/恢复」：立即解除软暂停并继续（手动暂停 / 语音打断暂停都适用）
            if (m_msgs.isEmpty() || m_msgs.last().text != t)
                appendMessage(QStringLiteral("user"), t);
            m_loop->injectUserMessage(t);
            m_loop->softPause(false);
            setStatus(QStringLiteral("已恢复执行（语音「%1」）").arg(t));
        } else if (!wasPaused && isPauseCommand(t)) {
            // 运行中说「暂停」：纯软暂停，不往模型上下文里塞指令，等用户说「继续」/点「继续」
            if (m_msgs.isEmpty() || m_msgs.last().text != t)
                appendMessage(QStringLiteral("user"), t);
            m_voiceInitiatedPause = false;
            m_loop->softPause(true);
            setStatus(QStringLiteral("已暂停屏幕动作 · 说「继续」或点「继续」恢复"));
        } else if (!wasPaused && m_voiceCommandHandled && isResumeCommand(t)) {
            // partial 已经在开口瞬间恢复执行，final 只是同一句「继续」：不重复插入一条无意义插话
            setStatus(QStringLiteral("已恢复执行（语音「%1」）").arg(t));
        } else {
            if (m_msgs.isEmpty() || m_msgs.last().text != t)
                appendMessage(QStringLiteral("user"), t);
            m_loop->injectUserMessage(t);
            m_loop->softPause(false); // 恢复被软暂停的动作并继续下一轮
            if (wasPaused)
                setStatus(QStringLiteral("已恢复执行（语音「%1」）").arg(t.left(16)));
        }
        resumeListening();
        return;
    }

    // 手动按住说话：识别结果直接当问题
    if (m_mode == Mode::PushToTalk) {
        askModel(text);
        return;
    }

    // 悬浮窗语音模式：**不需要唤醒词**——任何一句话直接当问题/指令（顺口带「小乐」会自动去掉）
    if (m_hudVoiceMode) {
        m_inDialog = true;
        QString rest;
        const bool hasWake = stripWakeWord(text, &rest);
        if (hasWake && rest.isEmpty()) {
            setStatus(QStringLiteral("我在，请说"));
            resumeListening();
            return;
        }
        const QString question = (hasWake && !rest.isEmpty()) ? rest : text;
        appendMessage(QStringLiteral("user"), question);
        askModel(question);
        return;
    }

    QString rest;
    const bool hasWake = stripWakeWord(text, &rest);

    if (!m_inDialog) {
        if (!hasWake) {
            setStatus(QStringLiteral("未唤醒（听到「%1」），说「小乐」叫我").arg(text));
            resumeListening();
            return;
        }
        m_inDialog = true;
        if (rest.isEmpty()) {
            setStatus(QStringLiteral("我在，请说"));
            resumeListening();
            return;
        }
        appendMessage(QStringLiteral("user"), rest); // 让界面看到去掉了唤醒词
        askModel(rest);
        return;
    }

    // 对话中
    if (hasWake && rest.isEmpty()) {
        setStatus(QStringLiteral("我在，请说"));
        resumeListening();
        return;
    }
    askModel(hasWake ? rest : text);
}

void MainWindow::resumeListening()
{
    if (m_voiceWatchdog)
        m_voiceWatchdog->stop();
    m_voiceCommandHandled = false;
    const bool loopRunning = m_loop && m_loop->running();
    if (m_mode == Mode::Handsfree) {
        m_phase = Phase::Idle;
        m_vad->setThresholdScale(1.0);
        m_vad->reset();
        m_preRoll.clear();
        if (m_hudVoiceMode) {
            // 悬浮窗语音模式：无需唤醒词、不设空闲退出，一直保持「我在听」
            m_inDialog = true;
            setIdleTimer(0);
            setStatus(loopRunning ? QStringLiteral("屏幕任务进行中：直接说话可打断/补充，Esc 或「停止」中止")
                                  : QStringLiteral("我在听…直接说话（无需唤醒词）"));
        } else if (m_inDialog) {
            setIdleTimer(20000);
            setStatus(loopRunning ? QStringLiteral("屏幕任务进行中：说话可打断/补充，Esc 或「停止」中止")
                                  : QStringLiteral("我在听…（20 秒没说话就退出对话）"));
        } else {
            setIdleTimer(0);
            setStatus(loopRunning ? QStringLiteral("屏幕任务进行中（说「小乐」可插话）")
                                  : QStringLiteral("待唤醒：说「小乐」"));
        }
    } else {
        m_phase = Phase::Idle;
        if (!m_waiting && !loopRunning)
            setStatus(QStringLiteral("就绪"));
    }
}

void MainWindow::setIdleTimer(int ms)
{
    if (ms > 0)
        m_idleTimer->start(ms);
    else
        m_idleTimer->stop();
}

void MainWindow::setPhase(Phase p)
{
    m_phase = p;
    syncHud();
}

QString MainWindow::normalizeForWake(const QString &text)
{
    QString out;
    out.reserve(text.size());
    for (const QChar &c : text) {
        if (c.isLetterOrNumber())
            out.append(c);
    }
    return out;
}

bool MainWindow::stripWakeWord(const QString &text, QString *rest)
{
    const QString norm = normalizeForWake(text);
    for (const QString &word : wakeWords()) {
        const int idx = norm.indexOf(word);
        if (idx < 0)
            continue;
        // 去掉唤醒词本身：在原始文本里找它的边界不现实，直接按归一化后的剩余部分处理
        QString after = norm.mid(idx + word.size());
        after.remove(QRegularExpression(QStringLiteral("^[的了啊呀呢吧，。！？~ ]+")));
        if (rest)
            *rest = after;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- 对话

void MainWindow::sendCurrentInput()
{
    if (m_waiting)
        return;
    const QString text = m_input->toPlainText().trimmed();
    if (text.isEmpty())
        return;
    m_input->clear();
    submitText(text);
}

void MainWindow::submitText(const QString &text)
{
    const QString t = text.trimmed();
    if (t.isEmpty() || m_waiting)
        return;
    appendMessage(QStringLiteral("user"), t);
    askModel(t);
}

void MainWindow::askModel(const QString &text)
{
    if (m_llm->apiKey().isEmpty()) {
        setStatus(QStringLiteral("请先在「设置」里填大模型 API Key"));
        resumeListening();
        return;
    }

    // computer-use 分支：交给 ComputerUseLoop（它用自己的 OpenAIChatClient 发带截图的 vision 请求）
    if (m_cuCheck && m_cuCheck->isChecked()) {
        if (m_msgs.isEmpty() || m_msgs.last().text != text)
            appendMessage(QStringLiteral("user"), text);
        startComputerUseTask(text);
        return;
    }

    QJsonArray messages;
    if (!m_systemPrompt.isEmpty()) {
        QJsonObject sys;
        sys.insert(QStringLiteral("role"), QStringLiteral("system"));
        sys.insert(QStringLiteral("content"), m_systemPrompt);
        messages.append(sys);
    }
    const int start = qMax(0, m_msgs.size() - 21);
    for (int i = start; i < m_msgs.size(); ++i) {
        QJsonObject m;
        m.insert(QStringLiteral("role"), m_msgs.at(i).role);
        m.insert(QStringLiteral("content"), m_msgs.at(i).text);
        messages.append(m);
    }
    // 当前这句话还没进 m_msgs（免提路径由 handleRecognized 决定是否已有）
    if (m_msgs.isEmpty() || m_msgs.last().text != text) {
        QJsonObject m;
        m.insert(QStringLiteral("role"), QStringLiteral("user"));
        m.insert(QStringLiteral("content"), text);
        messages.append(m);
        appendMessage(QStringLiteral("user"), text);
    }

    m_streamText.clear();
    appendMessage(QStringLiteral("assistant"), QString());
    m_phase = Phase::Thinking;
    m_waiting = true;
    m_sendBtn->setEnabled(false);
    setStatus(QStringLiteral("大模型思考中…"));
    m_llm->sendChat(messages);
}

void MainWindow::appendMessage(const QString &role, const QString &text)
{
    m_msgs.append({role, text});
    renderChat();
}

void MainWindow::renderChat()
{
    QString html;
    html += QStringLiteral("<html><body style=\"font-family:'Microsoft YaHei',sans-serif;font-size:14px;\">");

    if (m_msgs.isEmpty()) {
        html += QStringLiteral("<p style=\"color:#94a3b8;\">长按或点击「说话」按钮开始，或勾选「免提模式」后说「小乐」唤醒。</p>");
    }

    for (int i = 0; i < m_msgs.size(); ++i) {
        const ChatMsg &m = m_msgs.at(i);
        QString text = m.text;
        if (m.role == QLatin1String("assistant") && i == m_msgs.size() - 1 && !m_streamText.isEmpty())
            text = m_streamText;
        text = text.toHtmlEscaped();
        text.replace(QStringLiteral("\n"), QStringLiteral("<br/>"));

        const bool user = m.role == QLatin1String("user");
        const QString bg = user ? QStringLiteral("#2563eb") : QStringLiteral("#f1f5f9");
        const QString fg = user ? QStringLiteral("#ffffff") : QStringLiteral("#0f172a");
        const QString align = user ? QStringLiteral("right") : QStringLiteral("left");

        QString body;
        if (!user && text.isEmpty())
            body = QStringLiteral("<span style=\"color:#94a3b8;\">思考中…</span>");
        else
            body = QStringLiteral("<span style=\"color:%1;\">%2</span>").arg(fg, text);

        html += QStringLiteral(
                    "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\"><tr><td align=\"%1\">"
                    "<table cellspacing=\"0\" cellpadding=\"7\" bgcolor=\"%2\" width=\"78%\"><tr><td>%3</td></tr></table>"
                    "<div style=\"height:6px;\"></div>"
                    "</td></tr></table>")
                    .arg(align, bg, body);
    }

    html += QStringLiteral("</body></html>");
    m_chat->setHtml(html);
    m_chat->verticalScrollBar()->setValue(m_chat->verticalScrollBar()->maximum());
    syncHudConversation();
}

void MainWindow::setStatus(const QString &text)
{
    m_lastStatus = text;
    if (qEnvironmentVariableIsSet("VOICECHAT_DEBUG")) {
        fprintf(stderr, "[ui] status: %s\n", text.toUtf8().constData());
        fflush(stderr);
    }
    m_status->setText(text);
    syncHud();
}

// ---------------------------------------------------------------- computer-use

bool MainWindow::isStopCommand(const QString &text)
{
    const QString n = normalizeForWake(text);
    if (n.isEmpty())
        return false;
    static const QStringList words{QStringLiteral("停"), QStringLiteral("停止"), QStringLiteral("停下"),
                                   QStringLiteral("停下来"), QStringLiteral("停止任务"), QStringLiteral("停止屏幕任务"),
                                   QStringLiteral("别动"), QStringLiteral("不要动"), QStringLiteral("取消"),
                                   QStringLiteral("取消任务"), QStringLiteral("取消屏幕任务"), QStringLiteral("够了"),
                                   QStringLiteral("结束"), QStringLiteral("结束任务"), QStringLiteral("stop")};
    if (words.contains(n))
        return true;
    return n.startsWith(QStringLiteral("停止")) || n.startsWith(QStringLiteral("别动")) ||
           n.startsWith(QStringLiteral("取消屏幕"));
}

bool MainWindow::isPauseCommand(const QString &text)
{
    const QString n = normalizeForWake(text);
    static const QStringList words{QStringLiteral("暂停"), QStringLiteral("暂停一下"), QStringLiteral("先暂停"),
                                   QStringLiteral("暂停任务"), QStringLiteral("暂停屏幕任务"), QStringLiteral("暂停屏幕操作"),
                                   QStringLiteral("暂停执行"), QStringLiteral("停一下")};
    return words.contains(n);
}

bool MainWindow::isResumeCommand(const QString &text)
{
    const QString n = normalizeForWake(text);
    static const QStringList words{QStringLiteral("继续"), QStringLiteral("继续吧"), QStringLiteral("继续执行"),
                                   QStringLiteral("继续任务"), QStringLiteral("继续屏幕任务"), QStringLiteral("继续屏幕操作"),
                                   QStringLiteral("恢复"), QStringLiteral("恢复吧"), QStringLiteral("恢复执行"),
                                   QStringLiteral("恢复任务"), QStringLiteral("接着"), QStringLiteral("接着做"),
                                   QStringLiteral("接着来"), QStringLiteral("往下"), QStringLiteral("往下做"),
                                   QStringLiteral("continue"), QStringLiteral("resume")};
    return words.contains(n);
}

void MainWindow::startComputerUseTask(const QString &text)
{
    ScreenCapture::enableDpiAwareness();
    m_loop->setLlmConfig(m_llm->endpoint(), m_llm->model(), m_llm->apiKey());
    if (m_mode == Mode::Handsfree) {
        // 免提：保持可监听，方便用户随时开口软暂停 / 插话
        m_phase = Phase::Idle;
        m_inDialog = true;
        m_vad->setThresholdScale(1.0);
        setIdleTimer(0);
    } else {
        m_phase = Phase::Idle;
    }
    m_loop->startTask(text);
}

void MainWindow::onLoopSpeech(const QString &text)
{
    if (text.trimmed().isEmpty())
        return;
    appendMessage(QStringLiteral("assistant"), text);
    if (m_cuLog) {
        m_cuLog->appendHtml(QStringLiteral("<span style='color:#c4b5fd;'>播报：%1</span>").arg(text.toHtmlEscaped()));
        m_cuLog->verticalScrollBar()->setValue(m_cuLog->verticalScrollBar()->maximum());
    }
    if (m_ttsCheck && m_ttsCheck->isChecked()) {
        m_phase = Phase::Speaking;
        m_vad->setThresholdScale(2.5); // 播报时抬高 VAD 门限，避免自己的声音触发打断
        m_tts->speak(plainForSpeech(text));
    }
    syncHud();
}

void MainWindow::resizeEvent(QResizeEvent *e)
{
    QMainWindow::resizeEvent(e);
    updateCuPreview();
}

// 把最近一帧「截屏 + 批注」合成图按预览框大小等比缩放后显示（窗口缩放时也调用）
void MainWindow::updateCuPreview()
{
    if (!m_cuPreview)
        return;
    if (m_cuPreviewImage.isNull()) {
        m_cuPreview->setPixmap(QPixmap());
        m_cuPreview->setText(QStringLiteral("实时预览（截屏 + 批注）\n勾选上方开关后，发送一条消息即可开始"));
        return;
    }
    const QSize avail = m_cuPreview->contentsRect().size();
    if (avail.width() < 16 || avail.height() < 16)
        return;
    const qreal dpr = m_cuPreview->devicePixelRatioF();
    const QSize targetPx(qMax(1, int(avail.width() * dpr)), qMax(1, int(avail.height() * dpr)));
    const QImage scaled = m_cuPreviewImage.scaled(targetPx, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QPixmap pm = QPixmap::fromImage(scaled);
    pm.setDevicePixelRatio(dpr);
    m_cuPreview->setPixmap(pm);
    m_cuPreview->setText(QString());
}

