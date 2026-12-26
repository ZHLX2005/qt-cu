#pragma once

#include <QImage>
#include <QPoint>
#include <QString>
#include <QStringList>
#include <QWidget>

class QFrame;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QTextBrowser;
class QVBoxLayout;

// 桌面常驻「悬浮窗」（HUD）：
//   - 无边框 / 置顶 / 圆角毛玻璃深色面板 / 可拖动 / 可折叠成胶囊；
//   - 语音全程在这里完成：说话 → 实时识别 → 大模型流式回答（真圆角气泡）→ 播报状态；
//   - 开启「屏幕操作」后作为 computer-use 控制台：任务、步骤时间线、进度、批注预览缩略图、暂停/停止；
//   - 不抢焦点（WA_ShowWithoutActivating），并从屏幕捕获中排除（WDA_EXCLUDEFROMCAPTURE），
//     不会出现在发给视觉模型的截图里。
class HudWindow : public QWidget
{
    Q_OBJECT
public:
    explicit HudWindow(QWidget *parent = nullptr);
    ~HudWindow() override;

    // ---- 主窗口 → 悬浮窗：状态同步 ----
    void setPhase(const QString &key, const QString &statusText); // idle/standby/listening/recognizing/thinking/speaking/acting/paused/error
    void setConversation(const QStringList &roles, const QStringList &texts, bool streaming);
    void setComputerUseEnabled(bool on);
    void setHandsfree(bool on);
    void setTalkStyle(int style); // 0 = 长按说话，1 = 点击说话
    void setMicActive(bool active);
    void setTaskState(bool running, bool paused, int step, int maxSteps, const QString &taskText);
    void setStepText(const QString &text);
    void pushAction(const QString &line, bool ok, const QString &detail);
    void pushResult(bool ok, const QString &summary);
    void setPreview(const QImage &frame);
    void resetTask();

    // ---- 折叠 / 位置 ----
    void setCollapsed(bool collapsed);
    bool isCollapsed() const { return m_collapsed; }
    void toggleCollapsed() { setCollapsed(!m_collapsed); }
    void placeDefault();

    // ---- 自检 / 测试读取 ----
    QString phaseKey() const { return m_phaseKey; }
    QString phaseShortText() const;
    QString statusDetail() const { return m_statusDetail; }
    QString hintText() const;
    // 自检用：当前所有可见气泡的固定高度是否足以容纳其宽度下换行后的全文（false = 有气泡被裁切）
    bool bubblesFit() const;
    QString lastAssistantText() const;
    int bubbleCount() const { return m_bubbleCount; }
    QStringList stepsPlain() const { return m_stepsPlain; }
    QString taskLabelText() const;
    QString stepLabelText() const;
    bool hasPreview() const { return m_hasPreview; }
    QPushButton *stopButton() const { return m_stopBtn; }
    QPushButton *pauseButton() const { return m_pauseBtn; }
    QPushButton *micButton() const { return m_micBtn; }
    QPushButton *cuButton() const { return m_cuBtn; }
    QPushButton *collapseButton() const { return m_collapseBtn; }
    QPushButton *handsfreeButton() const { return m_handsfreeBtn; }
    QLineEdit *inputLine() const { return m_input; }
    QLabel *previewLabel() const { return m_preview; }

signals:
    void talkPressed();
    void talkReleased();
    void talkClicked();
    void stopRequested();
    void pauseToggled();
    void computerUseToggled(bool on);
    void handsfreeToggled(bool on);
    void settingsRequested();
    void openMainRequested();
    void closeRequested();
    void textSubmitted(const QString &text);

protected:
    void paintEvent(QPaintEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void showEvent(QShowEvent *e) override;
    void moveEvent(QMoveEvent *e) override;

private:
    void buildUi();
    void ensureOnScreen();
    void savePosition();
    void rebuildBubbles();
    void scrollToBottom();
    void syncMicStyle();
    void applyCaptureExclusion();

    QLabel *m_phaseDot = nullptr;
    QLabel *m_phaseLabel = nullptr;
    QLabel *m_statusSub = nullptr;
    QWidget *m_body = nullptr;

    QFrame *m_chatCard = nullptr;
    QScrollArea *m_chatScroll = nullptr;
    QWidget *m_msgHost = nullptr;
    QVBoxLayout *m_msgLay = nullptr;
    QLabel *m_chatPlaceholder = nullptr;

    QFrame *m_taskCard = nullptr;
    QLabel *m_taskLabel = nullptr;
    QLabel *m_stepLabel = nullptr;
    QProgressBar *m_progress = nullptr;
    QLabel *m_preview = nullptr;
    QLabel *m_previewPlaceholder = nullptr;
    QTextBrowser *m_steps = nullptr;

    QPushButton *m_cuBtn = nullptr;
    QPushButton *m_pauseBtn = nullptr;
    QPushButton *m_settingsBtn = nullptr;
    QPushButton *m_collapseBtn = nullptr;
    QPushButton *m_closeBtn = nullptr;
    QPushButton *m_stopBtn = nullptr;
    QPushButton *m_micBtn = nullptr;
    QPushButton *m_handsfreeBtn = nullptr;
    QPushButton *m_mainBtn = nullptr;
    QLineEdit *m_input = nullptr;
    QLabel *m_hint = nullptr;

    // 状态
    QString m_phaseKey = QStringLiteral("idle");
    QString m_statusDetail;
    QStringList m_bubbleRoles;
    QStringList m_bubbleTexts;
    bool m_streaming = false;
    int m_bubbleCount = 0;
    bool m_cuEnabled = false;
    bool m_handsfree = false;
    bool m_micActive = false;
    int m_talkStyle = 0;
    bool m_collapsed = false;
    bool m_taskEverShown = false;
    bool m_taskRunning = false;
    bool m_taskPaused = false;
    int m_step = 0;
    int m_maxSteps = 50;
    QString m_taskText;
    QStringList m_stepsPlain;
    bool m_hasPreview = false;
    bool m_captureExcluded = false;

    // 拖动
    bool m_dragging = false;
    QPoint m_dragOffset;
    bool m_restoringPos = false;
};