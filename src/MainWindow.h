#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QImage>
#include <QMainWindow>
#include <QString>
#include <QVector>

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QResizeEvent;
class QTextBrowser;
class QTimer;

class AudioRecorder;
class BaiduAsrClient;
class ComputerUseLoop;
class HudWindow;
class OpenAIChatClient;
class ScreenOverlay;
class TtsClient;
class VoiceActivityDetector;

#ifdef Q_OS_WIN
#include <QAbstractNativeEventFilter>
// 任务运行期间的「全局 Esc 急停」：用 RegisterHotKey 注册系统级热键（不带修饰键的 Esc），
// 即使 VoiceChat 已失焦（模型点击了别的窗口）按 Esc 也能立刻停止屏幕任务；任务结束 / 停止后自动注销，
// 不长期占用 Esc。注册失败（被别的程序占用）时 registerHotkey() 返回 false，仍可用窗口内 Esc 快捷键与停止按钮。
class GlobalEscHotkey : public QObject, public QAbstractNativeEventFilter
{
    Q_OBJECT
public:
    explicit GlobalEscHotkey(QObject *parent = nullptr);
    ~GlobalEscHotkey() override;

    bool registerHotkey();
    void unregisterHotkey();
    bool isRegistered() const { return m_registered; }
    int lastError() const { return m_lastError; }
    // WM_HOTKEY 的 wParam 是否就是我们注册的 Esc 急停热键 id（供自检直接验证消息匹配逻辑）
    static bool isStopHotkeyId(quintptr wParam);
    // 供热键自检（以及需要模拟系统 WM_HOTKEY 的集成测试）使用：本进程注册的 Esc 急停热键 id
    static quintptr stopHotkeyId();
    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;

signals:
    void triggered();

private:
    bool m_registered = false;
    int m_lastError = 0;
};
#endif

// 语音聊天主窗口：
//  - 手动说话（长按 / 点击两种操作方式）：录音 -> 百度实时识别 -> 大模型 -> 朗读
//  - 免提模式（唤醒词「小乐」）：常听 -> VAD 切句 -> 识别 -> 判断是否唤醒 -> 自动回复
class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    static constexpr int kDefaultCuMaxSteps = 50; // 屏幕操作单次任务默认最大步数（[computer_use] max_steps 未配置时）
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // 以编程方式提交一条用户消息（等价于在输入框打字后发送；自检/集成测试用）
    void submitText(const QString &text);
    // computer-use loop 访问器（读会话目录/统计；自检用）
    ComputerUseLoop *computerUseLoop() const { return m_loop; }
    ScreenOverlay *screenOverlay() const { return m_overlay; }
    // 桌面置顶悬浮窗（HUD）：语音 + 回答 + 屏幕操作控制台；主窗口只是它的后台/设置页
    HudWindow *hud() const { return m_hud; }
    void showHud();
    void hideHud();
    bool isHudVisible() const;
#ifdef Q_OS_WIN
    GlobalEscHotkey *globalEscHotkey() const { return m_escHotkey; }
#endif

protected:
    void resizeEvent(QResizeEvent *e) override;

private:
    struct ChatMsg {
        QString role;   // user / assistant
        QString text;
    };

    enum class Mode {
        PushToTalk,   // 手动说话
        Handsfree     // 免提常听
    };

    // 手动模式的两种操作方式
    enum class TalkStyle {
        LongPress,    // 按住说话，松开结束
        Tap           // 点一下开始，再点一下结束
    };

    enum class Phase {
        Idle,         // 没在采集
        Capturing,    // 正在说一句话
        Recognizing,  // 等百度最终结果
        Thinking,     // 等大模型
        Speaking      // 正在朗读
    };

    void buildUi();
    void loadSettings();
    void applyConfig();
    void openSettings();

    // 手动模式
    void startTalking();
    void stopTalking();
    void setTalkStyle(TalkStyle style);
    void refreshTalkButton();

    // 免提模式
    void setHandsfree(bool on);
    void onMicChunk(const QByteArray &pcm);
    void onSpeechStarted();
    void onSpeechEnded();
    void beginUtterance(const QByteArray &preRoll);
    void endUtterance();
    void handleRecognized(const QString &text);
    void resumeListening();
    void setIdleTimer(int ms);
    void setPhase(Phase p);
    // 语音采集/识别卡死兜底：VAD 一直处于「说话中」或 ASR 迟迟不回时强制收尾并恢复，避免软暂停卡住
    void armVoiceWatchdog(int ms);
    void recoverStuckVoice(const QString &reason);

    static QString normalizeForWake(const QString &text);
    static bool stripWakeWord(const QString &text, QString *rest);

    void sendCurrentInput();
    void askModel(const QString &text);

    void appendMessage(const QString &role, const QString &text);
    void renderChat();
    void setStatus(const QString &text);

    // computer-use（截屏 → 模型 → 动作 DSL → 注入 → 批注 → 再截屏）
    void startComputerUseTask(const QString &text);
    void onLoopSpeech(const QString &text);
    void updateCuPreview();
    static bool isStopCommand(const QString &text);
    static bool isPauseCommand(const QString &text);
    static bool isResumeCommand(const QString &text);

    // 悬浮窗（HUD）
    void createHud();
    void syncHud();
    void syncHudConversation();
    void showMainWindow();
    // 悬浮窗 = 语音工作模式：打开悬浮窗时自动进入免提常听（麦克风一直开着，不用点麦克风/长按）
    void enterHudVoiceMode();

    HudWindow *m_hud = nullptr;
    QPushButton *m_hudBtn = nullptr;
    QString m_lastStatus;
    QString m_hudTaskText;

    ScreenOverlay *m_overlay = nullptr;
    ComputerUseLoop *m_loop = nullptr;
#ifdef Q_OS_WIN
    GlobalEscHotkey *m_escHotkey = nullptr;
#endif
    QCheckBox *m_cuCheck = nullptr;
    QPushButton *m_cuStopBtn = nullptr;
    QPushButton *m_cuPauseBtn = nullptr;
    QPushButton *m_cuOpenBtn = nullptr;
    QLabel *m_cuPreview = nullptr;
    QLabel *m_cuStepLabel = nullptr;
    QProgressBar *m_cuProgress = nullptr;
    QPlainTextEdit *m_cuLog = nullptr;
    QImage m_cuPreviewImage;   // 最近一帧「截屏 + 批注」合成图（物理像素），窗口缩放时重新适配

    QTextBrowser *m_chat = nullptr;
    QPlainTextEdit *m_input = nullptr;
    QPushButton *m_sendBtn = nullptr;
    QPushButton *m_talkBtn = nullptr;
    QPushButton *m_settingsBtn = nullptr;
    QPushButton *m_clearBtn = nullptr;
    QCheckBox *m_ttsCheck = nullptr;
    QCheckBox *m_handsfreeCheck = nullptr;
    QComboBox *m_styleBox = nullptr;
    QLabel *m_status = nullptr;

    TtsClient *m_tts = nullptr;
    AudioRecorder *m_recorder = nullptr;
    BaiduAsrClient *m_asr = nullptr;
    OpenAIChatClient *m_llm = nullptr;
    VoiceActivityDetector *m_vad = nullptr;
    QTimer *m_renderTimer = nullptr;
    QTimer *m_idleTimer = nullptr;
    QTimer *m_voiceWatchdog = nullptr; // 免提一句话采集/识别超时兜底（防 VAD 长期 active 把任务卡在软暂停）
    QTimer *m_simTimer = nullptr;   // 仅测试用：把 WAV 当麦克风灌进来（VOICECHAT_SIM_WAV）
    QByteArray m_simPcm;
    int m_simOffset = 0;

    QVector<ChatMsg> m_msgs;
    QString m_streamText;
    QString m_systemPrompt;

    QByteArray m_preRoll;      // 最近 ~400ms 音频，用于补上开口的前半截
    Mode m_mode = Mode::PushToTalk;
    TalkStyle m_talkStyle = TalkStyle::LongPress;
    Phase m_phase = Phase::Idle;
    bool m_waiting = false;
    bool m_talking = false;
    bool m_inDialog = false;   // 唤醒后处于对话态
    bool m_hudVoiceMode = false; // 悬浮窗语音模式：免提常听且**不需要唤醒词**，开口直接进模型 / 打断任务；收起悬浮窗即退出
    bool m_voiceInitiatedPause = false; // 当前软暂停是否由「用户开口」自动触发（手动暂停不因识别空/失败被自动解除）
    bool m_voiceCommandHandled = false; // 本次语音已由 ASR partial 提前执行过「继续/暂停」，避免重复触发/最终结果误恢复
    qint64 m_micBytes = 0;
    QElapsedTimer m_talkClock;
};
