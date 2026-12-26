#pragma once

#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPoint>
#include <QRect>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>

#include "ActionDsl.h"

class OpenAIChatClient;
class ScreenOverlay;
class QTimer;

// computer-use loop（截屏 → 模型 → 动作 DSL → 注入 → 复核 → 再截屏）
//
// 参考 MiniSkydive 的 agent loop 语义：
//   - 逐行流式解析动作，边吐边执行（delta 里出现 \n 就执行那一行）
//   - 一次一步：回复结束后间隔 settleMs 再抓新截图进入下一步
//   - 软暂停（barge-in）：用户开口说话时 softPause(true)，本步新到的输入类动作排队、且不再进入下一步；
//     恢复后 flush 队列再继续（批注 / say 这类零输入动作暂停时仍立即生效）
//   - 插话：injectUserMessage("...") 把新指令追加进对话，下一轮模型能看到
//   - 会话落盘（内部会话存储）：runs/<时间戳>/{history.txt, events.jsonl, frames/seq_NNNN.jpg}
//   - 批注生命周期：任务结束（完成/停止）后批注在屏幕上停留 kOverlayLingerMs 供用户看清，然后自动清除并隐藏批注层；
//     新任务开始时也会先清掉上一场遗留的批注
class ComputerUseLoop : public QObject
{
    Q_OBJECT
public:
    explicit ComputerUseLoop(QObject *parent = nullptr);

    // 把主界面的 LLM 配置（endpoint/model/key）同步进来；loop 用自己的 OpenAIChatClient 发请求
    void setLlmConfig(const QUrl &endpoint, const QString &model, const QString &apiKey);
    void setOverlay(ScreenOverlay *overlay) { m_overlay = overlay; }
    void setRunsRoot(const QString &dir) { m_runsRoot = dir; }
    void setMaxSteps(int n) { m_maxSteps = qBound(1, n, 500); }
    void setSettleMs(int ms) { m_settleMs = qMax(0, ms); }
    void setAnnotateEnabled(bool on) { m_annotate = on; }
    void setMaxImagesInContext(int n) { m_maxImages = qBound(1, n, 12); }
    // 某一步模型回复里没有任何可执行动作（例如把 DSL 语法模板/占位符原样吐回来）时，
    // 把解析错误喂回模型纠错重试的最大次数（默认 1；仍不行才以「没有给出可执行动作」失败）
    void setParseRetryLimit(int n) { m_parseRetryLimit = qBound(0, n, 3); }
    // 自测钩子：不联网，按顺序回放这些「模型输出」（仍走真实的流式解析/执行路径）
    void setMockReplies(const QStringList &replies) { m_mockReplies = replies; m_mockIndex = 0; }

    bool running() const { return m_running; }
    bool paused() const { return m_paused; }
    int step() const { return m_step; }
    int maxSteps() const { return m_maxSteps; }
    QString sessionDir() const { return m_sessionDir; }
    int pendingCount() const { return m_pending.size(); }
    QString lastError() const { return m_lastError; }
    QString doneSummary() const { return m_doneSummary; }
    QJsonObject stats() const;

public slots:
    void startTask(const QString &task);
    void stopTask(const QString &reason = QStringLiteral("用户停止"));
    void softPause(bool paused);
    void injectUserMessage(const QString &text);

signals:
    void taskStarted(const QString &task);
    void stepStarted(int step, const QSize &frameSize);
    // 界面预览用：物理像素截屏 + 当前批注层合成后的整屏图（每步截屏后、每次批注变化后都会发）
    void previewReady(const QImage &annotatedFrame);
    void actionExecuted(const QString &line, bool ok, const QString &detail);
    void assistantSpeech(const QString &text);
    void pausedChanged(bool paused);
    void statusChanged(const QString &status);
    void finished(bool ok, const QString &summary);

private slots:
    void onLlmDelta(const QString &piece);
    void onLlmFinished(const QString &full);
    void onLlmFailed(const QString &error);

private:
    void nextStep();
    void drainLines(bool flush);
    void processLine(const QString &line, bool *sawAction);
    bool execute(const ActionCommand &cmd, QString *detail);
    void flushPending();
    void finish(bool ok, const QString &summary);
    void scheduleOverlayCleanup();
    QImage grabFrame();
    QPoint toPhysical(double x, double y) const;
    void drawPointerMarker(QImage *modelImage) const;
    void writeEvent(const QString &kind, const QJsonObject &extra = QJsonObject());
    void writeHistory(const QString &text);
    void appendAssistantReply(const QString &reply);
    void trimMessages();

    OpenAIChatClient *m_llm = nullptr;
    ScreenOverlay *m_overlay = nullptr;
    QTimer *m_settleTimer = nullptr;

    QString m_runsRoot;
    QString m_sessionDir;
    QString m_frameDir;
    QString m_eventsPath;
    QString m_historyPath;

    QRect m_physRect;
    QImage m_lastFrame;
    QSize m_modelFrameSize{1280, 720}; // 本步送给模型的截图尺寸（像素坐标基准，随物理屏幕比例缩放）
    QPoint m_lastPointerPhys;          // 上一步指针动作实际落点（物理像素），下一步截图叠红色十字用于自校准
    bool m_hasPointerMarker = false;

    QJsonArray m_messages;
    QString m_streamBuf;
    QString m_lastStepSummary;
    QStringList m_stepActions;
    QVector<ActionCommand> m_pending;
    QStringList m_mockReplies;
    int m_mockIndex = 0;
    QStringList m_stepParseErrors; // 本步解析失败的原始行 + 错误原因（纠错重试时喂回模型）

    int m_maxSteps = 50;
    int m_settleMs = 180; // 参考 MiniSkydive 默认 180ms；旧值 400ms 每步白等
    int m_maxImages = 4;
    int m_parseRetryLimit = 1;
    int m_parseRetries = 0; // 本场任务已经用掉的「无有效动作 → 纠错重试」次数
    int m_step = 0;
    int m_eventSeq = 0;
    int m_actionCount = 0;
    int m_overlayEpoch = 0; // 批注延迟清理的「代」：新任务开始 / 任务结束时自增，旧的回调自动作废
    int m_streamChars = 0; // 本轮 delta 已收到的字符数（>0 说明 full 文本已经被流式消费过）
    bool m_running = false;
    bool m_paused = false;
    bool m_awaitingReply = false;
    bool m_annotate = true;
    bool m_done = false;
    bool m_stepSawAction = false;
    QString m_doneSummary;
    QString m_lastError;
};