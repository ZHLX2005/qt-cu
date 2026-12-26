#include "ComputerUseLoop.h"

#include "OpenAIChatClient.h"
#include "ScreenCapture.h"
#include "ScreenOverlay.h"
#include "WindowsInput.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QPainter>
#include <QPen>
#include <QThread>
#include <QTimer>

namespace {

// 任务结束后批注在屏幕上停留多久再自动清除（毫秒）
constexpr int kOverlayLingerMs = 2000;
// 送给模型的截图长边上限（与 MiniSkydive jpeg 缩放一致）；模型给的坐标就是这张图的像素坐标
constexpr int kModelMaxEdge = 1280;
constexpr int kModelJpegQuality = 65;
// wait 期间每隔多久抓一次小图比较屏幕是否发生明显变化（参考 MiniSkydive 的事件驱动 wait）
constexpr int kWaitScreenPollMs = 200;
constexpr double kWaitScreenDiffThreshold = 0.012;

// 粗略视觉差异比例：两帧缩到 160×90 灰度后统计差异像素占比；用于 wait 提前结束，不追求精确
double visualDiffRatio(const QImage &a, const QImage &b)
{
    if (a.isNull() || b.isNull())
        return 0.0;
    const QImage sa = a.scaled(160, 90, Qt::IgnoreAspectRatio, Qt::FastTransformation)
                          .convertToFormat(QImage::Format_Grayscale8);
    const QImage sb = b.scaled(160, 90, Qt::IgnoreAspectRatio, Qt::FastTransformation)
                          .convertToFormat(QImage::Format_Grayscale8);
    const int w = qMin(sa.width(), sb.width());
    const int h = qMin(sa.height(), sb.height());
    if (w <= 0 || h <= 0)
        return 0.0;
    int changed = 0;
    int total = 0;
    for (int y = 0; y < h; ++y) {
        const uchar *ra = sa.constScanLine(y);
        const uchar *rb = sb.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            ++total;
            if (qAbs(int(ra[x]) - int(rb[x])) > 18)
                ++changed;
        }
    }
    return total > 0 ? double(changed) / double(total) : 0.0;
}

QString stampForDir()
{
    return QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
}

void appendTextFile(const QString &path, const QString &text)
{
    QFile f(path);
    if (f.open(QIODevice::Append | QIODevice::Text))
        f.write(text.toUtf8());
}

} // namespace

ComputerUseLoop::ComputerUseLoop(QObject *parent)
    : QObject(parent)
    , m_llm(new OpenAIChatClient(this))
    , m_runsRoot(QCoreApplication::applicationDirPath() + QStringLiteral("/runs"))
{
    m_settleTimer = new QTimer(this);
    m_settleTimer->setSingleShot(true);
    connect(m_settleTimer, &QTimer::timeout, this, &ComputerUseLoop::nextStep);

    connect(m_llm, &OpenAIChatClient::delta, this, &ComputerUseLoop::onLlmDelta);
    connect(m_llm, &OpenAIChatClient::finished, this, &ComputerUseLoop::onLlmFinished);
    connect(m_llm, &OpenAIChatClient::failed, this, &ComputerUseLoop::onLlmFailed);
    connect(m_llm, &OpenAIChatClient::retrying, this, [this](int attempt, const QString &reason) {
        writeEvent(QStringLiteral("model.retry"), QJsonObject{{QStringLiteral("attempt"), attempt}, {QStringLiteral("reason"), reason}});
        writeHistory(QStringLiteral("模型请求重试 #%1：%2").arg(attempt).arg(reason));
        emit statusChanged(QStringLiteral("模型请求失败，正在自动重试（第 %1 次）…").arg(attempt));
    });
}

void ComputerUseLoop::setLlmConfig(const QUrl &endpoint, const QString &model, const QString &apiKey)
{
    m_llm->setEndpoint(endpoint);
    m_llm->setModel(model);
    m_llm->setApiKey(apiKey);
}

QJsonObject ComputerUseLoop::stats() const
{
    QJsonObject o;
    o[QStringLiteral("sessionDir")] = m_sessionDir;
    o[QStringLiteral("steps")] = m_step;
    o[QStringLiteral("maxSteps")] = m_maxSteps;
    o[QStringLiteral("actions")] = m_actionCount;
    o[QStringLiteral("messages")] = m_messages.size();
    o[QStringLiteral("running")] = m_running;
    o[QStringLiteral("paused")] = m_paused;
    return o;
}

void ComputerUseLoop::writeEvent(const QString &kind, const QJsonObject &extra)
{
    if (m_eventsPath.isEmpty())
        return;
    QJsonObject o;
    o[QStringLiteral("seq")] = ++m_eventSeq;
    o[QStringLiteral("ts")] = QDateTime::currentMSecsSinceEpoch();
    o[QStringLiteral("kind")] = kind;
    for (auto it = extra.constBegin(); it != extra.constEnd(); ++it)
        o.insert(it.key(), it.value());
    appendTextFile(m_eventsPath, QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)) + QLatin1Char('\n'));
}

void ComputerUseLoop::writeHistory(const QString &text)
{
    if (m_historyPath.isEmpty())
        return;
    const QString ts = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz"));
    appendTextFile(m_historyPath, QStringLiteral("[%1] %2\n").arg(ts, text));
}

void ComputerUseLoop::startTask(const QString &task)
{
    if (m_running)
        stopTask(QStringLiteral("新任务覆盖"));
    if (m_overlay) {
        ++m_overlayEpoch; // 作废上一场任务遗留的「延迟清理」回调
        m_overlay->clearAll();
        m_overlay->ensureOnDesktop();
    }
    ScreenCapture::enableDpiAwareness();
    m_physRect = ScreenCapture::physicalDesktopRect();
    if (m_physRect.isEmpty()) {
        emit finished(false, QStringLiteral("无法获取屏幕尺寸"));
        return;
    }
    m_modelFrameSize = ScreenCapture::modelFrameSize(m_physRect.size(), kModelMaxEdge);

    m_running = true;
    m_paused = false;
    m_awaitingReply = false;
    m_step = 0;
    m_eventSeq = 0;
    m_actionCount = 0;
    m_parseRetries = 0;
    m_stepParseErrors.clear();
    m_done = false;
    m_doneSummary.clear();
    m_lastError.clear();
    m_lastStepSummary.clear();
    m_stepActions.clear();
    m_pending.clear();
    m_streamBuf.clear();
    m_messages = QJsonArray();
    m_hasPointerMarker = false;

    // ---- 会话目录（内部会话存储）----
    // 同一秒内连续启动两次任务时，给目录名加 -2 / -3 后缀，避免两场会话写进同一个目录
    QString sessionDir = QDir(m_runsRoot).absoluteFilePath(stampForDir());
    for (int n = 2; QDir(sessionDir).exists(); ++n)
        sessionDir = QDir(m_runsRoot).absoluteFilePath(stampForDir() + QStringLiteral("-%1").arg(n));
    m_sessionDir = sessionDir;
    m_frameDir = m_sessionDir + QStringLiteral("/frames");
    QDir().mkpath(m_frameDir);
    m_eventsPath = m_sessionDir + QStringLiteral("/events.jsonl");
    m_historyPath = m_sessionDir + QStringLiteral("/history.txt");

    writeHistory(QStringLiteral("任务: ") + task);
    writeEvent(QStringLiteral("session.start"),
               QJsonObject{{QStringLiteral("task"), task},
                           {QStringLiteral("screen_w"), m_physRect.width()},
                           {QStringLiteral("screen_h"), m_physRect.height()},
                           {QStringLiteral("desktop_x"), m_physRect.x()},
                           {QStringLiteral("desktop_y"), m_physRect.y()},
                           {QStringLiteral("max_steps"), m_maxSteps},
                           {QStringLiteral("mock"), !m_mockReplies.isEmpty()},
                           {QStringLiteral("model"), m_llm->model()}});

    // ---- 对话上下文 ----
    m_messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("system")},
                                  {QStringLiteral("content"), ActionDsl::promptText()}});
    m_messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                                  {QStringLiteral("content"), task}});

    emit taskStarted(task);
    emit statusChanged(QStringLiteral("屏幕任务开始：%1").arg(task.left(24)));
    nextStep();
}

void ComputerUseLoop::stopTask(const QString &reason)
{
    if (!m_running)
        return;
    if (m_llm->busy())
        m_llm->abort();
    m_settleTimer->stop();
    m_awaitingReply = false;
    m_running = false;
    const bool wasPaused = m_paused;
    m_paused = false;
    m_pending.clear();
    if (wasPaused)
        emit pausedChanged(false);
    writeEvent(QStringLiteral("session.stop"), QJsonObject{{QStringLiteral("reason"), reason},
                                                           {QStringLiteral("step"), m_step}});
    writeHistory(QStringLiteral("用户停止: ") + reason);
    scheduleOverlayCleanup();
    emit statusChanged(QStringLiteral("屏幕任务已停止"));
    emit finished(false, reason);
}

void ComputerUseLoop::softPause(bool paused)
{
    if (m_paused == paused)
        return;
    m_paused = paused;
    writeEvent(paused ? QStringLiteral("pause") : QStringLiteral("resume"),
               QJsonObject{{QStringLiteral("pending"), m_pending.size()}});
    writeHistory(paused ? QStringLiteral("软暂停（用户开口/插话）") : QStringLiteral("恢复执行"));
    if (!paused) {
        flushPending();
        if (m_running && !m_done && !m_awaitingReply && m_pending.isEmpty())
            m_settleTimer->start(m_settleMs);
    } else {
        // 暂停期间不再进入下一步（省掉无谓的模型请求，也不会继续画新的批注）；恢复时 softPause(false) 会重启计时器
        m_settleTimer->stop();
        emit statusChanged(QStringLiteral("已暂停屏幕动作，听你说话…"));
    }
    emit pausedChanged(m_paused);
}

void ComputerUseLoop::injectUserMessage(const QString &text)
{
    if (!m_running)
        return;
    m_messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                                  {QStringLiteral("content"), QStringLiteral("[用户插话] ") + text}});
    m_done = false; // 插话意味着继续干活
    writeEvent(QStringLiteral("interject"), QJsonObject{{QStringLiteral("text"), text}});
    writeHistory(QStringLiteral("用户插话: ") + text);
    emit statusChanged(QStringLiteral("收到插话：%1").arg(text.left(24)));
}

QImage ComputerUseLoop::grabFrame()
{
    // 批注层若能被截图拍到，就临时隐藏再抓（MiniSkydive 的 HUD-excluded 语义）
    const bool hideOverlay = m_overlay && m_overlay->isVisible() && !m_overlay->excludedFromCapture();
    if (hideOverlay) {
        m_overlay->hide();
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        QThread::msleep(30);
    }
    QImage img = ScreenCapture::grabPhysicalDesktop();
    if (hideOverlay) {
        m_overlay->show();
        m_overlay->ensureOnDesktop();
    }
    return img;
}

QPoint ComputerUseLoop::toPhysical(double x, double y) const
{
    // 参考 MiniSkydive coord_space="pixel"：模型坐标是「本步发送给模型的截图」像素坐标，
    // 闭区间 [0, W-1] / [0, H-1] 映射到物理桌面闭区间；不再经过 0..1000 归一化量化。
    const int mw = qMax(2, m_modelFrameSize.width());
    const int mh = qMax(2, m_modelFrameSize.height());
    const double nx = qBound(0.0, x, double(mw - 1)) / double(mw - 1);
    const double ny = qBound(0.0, y, double(mh - 1)) / double(mh - 1);
    const int px = m_physRect.x() + int(qRound(nx * qMax(1, m_physRect.width() - 1)));
    const int py = m_physRect.y() + int(qRound(ny * qMax(1, m_physRect.height() - 1)));
    return QPoint(px, py);
}

void ComputerUseLoop::drawPointerMarker(QImage *modelImage) const
{
    if (!modelImage || modelImage->isNull() || !m_hasPointerMarker || m_physRect.width() <= 0 ||
        m_physRect.height() <= 0)
        return;
    // 同 MiniSkydive：在下一步截图上画红色圆环 + 十字，标出上一步指针实际落点，让模型能视觉校准
    const double fx = double(modelImage->width()) / double(m_physRect.width());
    const double fy = double(modelImage->height()) / double(m_physRect.height());
    const double cx = double(m_lastPointerPhys.x() - m_physRect.x() + 0.5) * fx - 0.5;
    const double cy = double(m_lastPointerPhys.y() - m_physRect.y() + 0.5) * fy - 0.5;
    QPainter p(modelImage);
    p.setRenderHint(QPainter::Antialiasing, true);
    const double rad = 13.0;
    QPen white(QColor(255, 255, 255, 235));
    white.setWidthF(4.5);
    p.setPen(white);
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(QPointF(cx, cy), rad + 1.5, rad + 1.5);
    QPen red(QColor(255, 32, 32));
    red.setWidthF(2.6);
    p.setPen(red);
    p.drawEllipse(QPointF(cx, cy), rad, rad);
    p.drawLine(QPointF(cx - rad - 7, cy), QPointF(cx + rad + 7, cy));
    p.drawLine(QPointF(cx, cy - rad - 7), QPointF(cx, cy + rad + 7));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 32, 32));
    p.drawEllipse(QPointF(cx, cy), 3.2, 3.2);
}

void ComputerUseLoop::nextStep()
{
    if (!m_running || m_awaitingReply || m_paused)
        return;
    if (m_step >= m_maxSteps) {
        finish(false, QStringLiteral("达到最大步数 %1").arg(m_maxSteps));
        return;
    }
    ++m_step;
    m_stepActions.clear();
    m_done = false;
    m_doneSummary.clear();
    m_stepSawAction = false;
    m_stepParseErrors.clear();
    m_streamBuf.clear();
    m_streamChars = 0;

    m_physRect = ScreenCapture::physicalDesktopRect();
    QImage frame = grabFrame();
    if (frame.isNull()) {
        finish(false, QStringLiteral("屏幕捕获失败（GDI BitBlt）"));
        return;
    }
    m_lastFrame = frame;

    const QString frameName = QStringLiteral("seq_%1.jpg").arg(m_step, 4, 10, QLatin1Char('0'));
    frame.save(m_frameDir + QLatin1Char('/') + frameName, "JPEG", 80);
    writeEvent(QStringLiteral("shot"), QJsonObject{{QStringLiteral("step"), m_step},
                                                   {QStringLiteral("w"), frame.width()},
                                                   {QStringLiteral("h"), frame.height()},
                                                   {QStringLiteral("file"), frameName}});
    emit stepStarted(m_step, frame.size());
    emit previewReady(ScreenOverlay::compositeOnto(frame, m_overlay));
    emit statusChanged(QStringLiteral("屏幕任务 · 第 %1 步：看屏幕 → 思考…").arg(m_step));

    // 送给模型的截图（长边 ≤1280）+ 上一步落点红十字；模型用这张截图的精确像素坐标，
    // 坐标解析在 toPhysical() 里按 m_modelFrameSize 映射回物理桌面（参考 MiniSkydive coord_space=pixel）。
    QImage modelImage = ScreenCapture::scaleToMaxEdge(frame, kModelMaxEdge);
    drawPointerMarker(&modelImage);
    m_modelFrameSize = modelImage.size();
    const QByteArray jpeg = ScreenCapture::toJpeg(modelImage, kModelJpegQuality);
    const int mw = m_modelFrameSize.width();
    const int mh = m_modelFrameSize.height();
    QString info = QStringLiteral("第 %1 步 · 截图分辨率 %2×%3 像素（X 0..%4，Y 0..%5，左上角 (0,0)，右下角 (%4,%5)）；"
                                  "所有坐标/半径直接写这张截图的像素，不要归一化。")
                       .arg(m_step)
                       .arg(mw)
                       .arg(mh)
                       .arg(mw - 1)
                       .arg(mh - 1);
    if (m_hasPointerMarker)
        info += QStringLiteral("截图上的红色圆环+十字是上一步指针动作的实际落点；若与目标有偏差，请按像素偏差修正后再点。");
    if (m_step == 1) {
        info += QStringLiteral("这是初始屏幕，请给出第一步动作。");
    } else if (!m_lastStepSummary.isEmpty()) {
        info += QStringLiteral("上一步执行结果：") + m_lastStepSummary + QStringLiteral("。请根据新截图给出下一步动作。");
    }
    const QJsonObject textPart{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), info}};
    const QJsonObject imgPart{
        {QStringLiteral("type"), QStringLiteral("image_url")},
        {QStringLiteral("image_url"),
         QJsonObject{{QStringLiteral("url"), QStringLiteral("data:image/jpeg;base64,") + QString::fromLatin1(jpeg.toBase64())}}}};
    m_messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                                  {QStringLiteral("content"), QJsonArray{textPart, imgPart}}});
    trimMessages();

    writeEvent(QStringLiteral("model.request"),
               QJsonObject{{QStringLiteral("step"), m_step},
                           {QStringLiteral("messages"), m_messages.size()},
                           {QStringLiteral("jpeg_bytes"), jpeg.size()},
                           {QStringLiteral("model_w"), m_modelFrameSize.width()},
                           {QStringLiteral("model_h"), m_modelFrameSize.height()},
                           {QStringLiteral("pointer_marker"), m_hasPointerMarker}});
    m_awaitingReply = true;

    if (!m_mockReplies.isEmpty()) {
        const QString reply = m_mockIndex < m_mockReplies.size()
                                  ? m_mockReplies.at(m_mockIndex++)
                                  : QStringLiteral("done \"mock exhausted\"");
        QTimer::singleShot(120, this, [this, reply]() {
            if (!m_running || !m_awaitingReply)
                return;
            const QStringList lines = reply.split(QLatin1Char('\n'));
            for (const QString &ln : lines) {
                if (!ln.trimmed().isEmpty())
                    onLlmDelta(ln + QLatin1Char('\n'));
            }
            onLlmFinished(reply);
        });
        return;
    }
    m_llm->sendChat(m_messages);
}

void ComputerUseLoop::onLlmDelta(const QString &piece)
{
    if (!m_running)
        return;
    m_streamChars += piece.size();
    m_streamBuf += piece;
    drainLines(false);
}

void ComputerUseLoop::drainLines(bool flush)
{
    for (;;) {
        const int nl = m_streamBuf.indexOf(QLatin1Char('\n'));
        if (nl < 0)
            break;
        const QString line = m_streamBuf.left(nl).trimmed();
        m_streamBuf.remove(0, nl + 1);
        if (!line.isEmpty())
            processLine(line, &m_stepSawAction);
    }
    if (flush) {
        const QString rest = m_streamBuf.trimmed();
        m_streamBuf.clear();
        if (!rest.isEmpty())
            processLine(rest, &m_stepSawAction);
    }
}

void ComputerUseLoop::processLine(const QString &line, bool *sawAction)
{
    const QString raw = line.trimmed();
    if (raw.isEmpty() || raw.startsWith(QLatin1Char('#')) || raw.startsWith(QStringLiteral("```")))
        return;

    ActionCommand cmd;
    if (!ActionDsl::parseLine(raw, &cmd)) {
        emit actionExecuted(raw, false, QStringLiteral("无法解析：") + cmd.error);
        writeEvent(QStringLiteral("action.parse_error"),
                   QJsonObject{{QStringLiteral("line"), raw}, {QStringLiteral("error"), cmd.error}});
        m_stepParseErrors.append(QStringLiteral("%1 → %2").arg(raw.left(80), cmd.error));
        return;
    }
    if (sawAction)
        *sawAction = true;
    writeEvent(QStringLiteral("action.parsed"),
               QJsonObject{{QStringLiteral("line"), raw}, {QStringLiteral("verb"), cmd.verb}});

    // say：立刻生效（即使软暂停中，说话不改变系统状态）
    if (cmd.verb == QLatin1String("say")) {
        writeHistory(QStringLiteral("say: ") + cmd.text);
        m_stepActions.append(QStringLiteral("say: ") + cmd.text);
        emit assistantSpeech(cmd.text);
        return;
    }
    // 终止指令：done / escalate
    if (cmd.isTerminal()) {
        // 软暂停中：终止指令也按到达顺序入队（而不是立刻 finish 把队列里的 click 等输入动作清空丢掉）。
        // 例：同一条回复里先 click 后 done，暂停中到达时两者都排队，恢复后先 click 再 done → 任务完成。
        if (m_paused) {
            m_pending.append(cmd);
            writeEvent(QStringLiteral("action.queued"), QJsonObject{{QStringLiteral("line"), raw}});
            emit actionExecuted(raw, true, QStringLiteral("已暂停，排队等待恢复（pending=%1）").arg(m_pending.size()));
            return;
        }
        m_done = true;
        m_doneSummary = cmd.text;
        const QString label = cmd.verb == QLatin1String("done") ? QStringLiteral("done") : QStringLiteral("escalate");
        writeHistory(QStringLiteral("%1: %2").arg(label, cmd.text));
        m_stepActions.append(QStringLiteral("%1: %2").arg(label, cmd.text));
        writeEvent(QStringLiteral("action.terminal"),
                   QJsonObject{{QStringLiteral("verb"), cmd.verb}, {QStringLiteral("text"), cmd.text}});
        emit actionExecuted(raw, true, cmd.verb == QLatin1String("done") ? QStringLiteral("任务完成") : QStringLiteral("请求人工接管"));
        return;
    }
    // 软暂停时把输入类动作排队，恢复后按序执行
    if (m_paused && cmd.isInput()) {
        m_pending.append(cmd);
        writeEvent(QStringLiteral("action.queued"), QJsonObject{{QStringLiteral("line"), raw}});
        emit actionExecuted(raw, true, QStringLiteral("已暂停，排队等待恢复（pending=%1）").arg(m_pending.size()));
        return;
    }

    QString detail;
    const bool ok = execute(cmd, &detail);
    ++m_actionCount;
    m_stepActions.append(QStringLiteral("%1 → %2%3")
                             .arg(raw, ok ? QStringLiteral("成功") : QStringLiteral("失败"),
                                  detail.isEmpty() ? QString() : QStringLiteral("（") + detail + QStringLiteral("）")));
    emit actionExecuted(raw, ok, detail);
    writeHistory(QStringLiteral("%1 -> %2 %3").arg(raw, ok ? QStringLiteral("ok") : QStringLiteral("fail"), detail));
    writeEvent(QStringLiteral("action.result"),
               QJsonObject{{QStringLiteral("line"), raw},
                           {QStringLiteral("verb"), cmd.verb},
                           {QStringLiteral("ok"), ok},
                           {QStringLiteral("detail"), detail}});
}

bool ComputerUseLoop::execute(const ActionCommand &cmd, QString *detail)
{
    const QString v = cmd.verb;
    auto setDetail = [detail](const QString &d) {
        if (detail)
            *detail = d;
    };

    if (v == QLatin1String("noop"))
        return true;

    if (v == QLatin1String("wait")) {
        // 参考 MiniSkydive 的自适应等待（上限 0..10000ms）：
        //   - 每 200ms 抓一张小图比较，屏幕出现明显变化（>1.2% 像素）立刻结束等待并进入下一步；
        //   - 语音插话触发软暂停时立刻结束本次等待（不再冻结倒计时），恢复后直接看新截图；
        //   - 停止任务可立刻中断。
        const int totalMs = qBound(0, int(cmd.ms), 10000);
        QElapsedTimer clock;
        clock.start();
        QImage baseline;
        if (totalMs >= 400)
            baseline = grabFrame();
        bool speechInterrupted = false;
        bool screenChanged = false;
        while (m_running) {
            const int remaining = totalMs - int(clock.elapsed());
            if (remaining <= 0)
                break;
            if (m_paused) {
                speechInterrupted = true;
                break;
            }
            const int sliceMs = qMin(remaining, kWaitScreenPollMs);
            QEventLoop l;
            QTimer::singleShot(sliceMs, &l, &QEventLoop::quit);
            l.exec();
            if (!baseline.isNull()) {
                const QImage now = grabFrame();
                if (!now.isNull() && visualDiffRatio(baseline, now) >= kWaitScreenDiffThreshold) {
                    screenChanged = true;
                    break;
                }
            }
        }
        const int spent = qBound(0, int(clock.elapsed()), totalMs);
        if (speechInterrupted)
            setDetail(QStringLiteral("等待 %1 ms（语音插话打断）").arg(spent));
        else if (screenChanged)
            setDetail(QStringLiteral("等待 %1 ms（屏幕变化提前结束）").arg(spent));
        else if (!m_running)
            setDetail(QStringLiteral("等待 %1 ms（任务已停止）").arg(spent));
        else if (spent < totalMs)
            setDetail(QStringLiteral("等待 %1 ms（提前结束）").arg(spent));
        else
            setDetail(QStringLiteral("等待 %1 ms").arg(totalMs));
        return true;
    }

    if (v == QLatin1String("move") || v == QLatin1String("click") || v == QLatin1String("drag") ||
        v == QLatin1String("scroll") || v == QLatin1String("type") || v == QLatin1String("press") ||
        v == QLatin1String("hotkey") || v == QLatin1String("open_app") || v == QLatin1String("open_url")) {
        WindowsInput::Outcome o;
        if (v == QLatin1String("move")) {
            const QPoint p = toPhysical(cmd.x, cmd.y);
            o = WindowsInput::moveTo(p.x(), p.y());
            m_lastPointerPhys = p;
            m_hasPointerMarker = true;
            setDetail(QStringLiteral("(%1,%2)").arg(p.x()).arg(p.y()));
        } else if (v == QLatin1String("click")) {
            const QPoint p = toPhysical(cmd.x, cmd.y);
            o = WindowsInput::click(p.x(), p.y(), cmd.button, cmd.count);
            m_lastPointerPhys = p;
            m_hasPointerMarker = true;
            setDetail(QStringLiteral("(%1,%2)%3").arg(p.x()).arg(p.y()).arg(cmd.count > 1 ? QStringLiteral("×%1").arg(cmd.count) : QString()));
        } else if (v == QLatin1String("drag")) {
            const QPoint a = toPhysical(cmd.x1, cmd.y1);
            const QPoint b = toPhysical(cmd.x2, cmd.y2);
            o = WindowsInput::drag(a.x(), a.y(), b.x(), b.y());
            m_lastPointerPhys = b;
            m_hasPointerMarker = true;
            setDetail(QStringLiteral("(%1,%2)→(%3,%4)").arg(a.x()).arg(a.y()).arg(b.x()).arg(b.y()));
        } else if (v == QLatin1String("scroll")) {
            const QPoint p = toPhysical(cmd.x, cmd.y);
            o = WindowsInput::scroll(p.x(), p.y(), int(cmd.dx), int(cmd.dy));
            m_lastPointerPhys = p;
            m_hasPointerMarker = true;
            setDetail(QStringLiteral("(%1,%2) dx=%3 dy=%4").arg(p.x()).arg(p.y()).arg(int(cmd.dx)).arg(int(cmd.dy)));
        } else if (v == QLatin1String("type")) {
            o = WindowsInput::typeText(cmd.text);
            setDetail(QStringLiteral("%1 字符").arg(cmd.text.size()));
        } else if (v == QLatin1String("press") || v == QLatin1String("hotkey")) {
            o = WindowsInput::pressKeys(cmd.keys);
            setDetail(cmd.keys.join(QLatin1Char('+')));
        } else if (v == QLatin1String("open_app")) {
            o = WindowsInput::openApp(cmd.text);
            setDetail(cmd.text);
        } else {
            o = WindowsInput::openUrl(cmd.text);
            setDetail(cmd.text);
        }
        if (!o.ok)
            setDetail(o.error);
        writeEvent(QStringLiteral("input.injected"),
                   QJsonObject{{QStringLiteral("verb"), v},
                               {QStringLiteral("ok"), o.ok},
                               {QStringLiteral("detail"), o.ok ? o.detail : o.error}});
        return o.ok;
    }

    // 批注变化后立刻刷新界面预览（在当前这一步的截屏上叠加最新批注）
    auto pushPreview = [this]() {
        if (m_overlay && !m_lastFrame.isNull())
            emit previewReady(ScreenOverlay::compositeOnto(m_lastFrame, m_overlay));
    };

    // ---------- 叠加层批注（零输入） ----------
    if (cmd.isOverlay()) {
        if (v == QLatin1String("clear")) {
            if (m_overlay)
                m_overlay->clearAll();
            setDetail(QStringLiteral("已清除全部批注"));
            pushPreview();
            return true;
        }
        if (!m_annotate) {
            setDetail(QStringLiteral("批注已禁用"));
            return true;
        }
        if (!m_overlay)
            return false;
        m_overlay->setPhysicalDesktop(m_physRect);
        if (!m_overlay->isVisible())
            m_overlay->ensureOnDesktop();
        // 批注坐标/半径/字号同样以模型截图（m_modelFrameSize）像素为单位，统一按比例换算到物理桌面
        const double sx = double(m_physRect.width()) / qMax(1, m_modelFrameSize.width());
        const double sy = double(m_physRect.height()) / qMax(1, m_modelFrameSize.height());

        if (v == QLatin1String("circle")) {
            const QPoint c = toPhysical(cmd.cx, cmd.cy);
            const double radius = qMax(6.0, cmd.r * sx);
            const QColor color = ScreenOverlay::parseColorName(cmd.color.isEmpty() ? QStringLiteral("red") : cmd.color);
            m_overlay->addCircle(QPointF(c), radius, color, cmd.width, cmd.ttlMs);
            setDetail(QStringLiteral("圆心(%1,%2) r=%3px color=%4 ttl=%5ms")
                          .arg(c.x()).arg(c.y()).arg(int(radius)).arg(cmd.color.isEmpty() ? QStringLiteral("red") : cmd.color).arg(cmd.ttlMs));
            pushPreview();
            return true;
        }
        if (v == QLatin1String("ellipse")) {
            const QPoint c = toPhysical(cmd.cx, cmd.cy);
            const QColor color = ScreenOverlay::parseColorName(cmd.color.isEmpty() ? QStringLiteral("red") : cmd.color);
            m_overlay->addEllipse(QPointF(c), cmd.rx * sx, cmd.ry * sy, cmd.angle, color, cmd.width, cmd.ttlMs);
            setDetail(QStringLiteral("中心(%1,%2) rx=%3 ry=%4 angle=%5")
                          .arg(c.x()).arg(c.y()).arg(int(cmd.rx * sx)).arg(int(cmd.ry * sy)).arg(cmd.angle));
            pushPreview();
            return true;
        }
        if (v == QLatin1String("pen") || v == QLatin1String("marker")) {
            QVector<QPointF> pts;
            pts.reserve(cmd.points.size());
            for (const QPointF &pt : cmd.points)
                pts.append(QPointF(toPhysical(pt.x(), pt.y())));
            const QString def = v == QLatin1String("marker") ? QStringLiteral("amber") : QStringLiteral("red");
            const QColor color = ScreenOverlay::parseColorName(cmd.color.isEmpty() ? def : cmd.color);
            m_overlay->addStroke(pts, color, cmd.width, cmd.ttlMs, v == QLatin1String("marker"));
            setDetail(QStringLiteral("%1 点 color=%2 width=%3").arg(pts.size()).arg(cmd.color.isEmpty() ? def : cmd.color).arg(cmd.width));
            pushPreview();
            return true;
        }
        if (v == QLatin1String("label")) {
            const QPoint a = toPhysical(cmd.x, cmd.y);
            const QColor color = ScreenOverlay::parseColorName(cmd.color.isEmpty() ? QStringLiteral("white") : cmd.color);
            // label 字号选项按模型截图像素给出，这里换算成物理像素交给 overlay
            const int fontPx = cmd.fontSize > 0 ? qMax(10, int(qRound(cmd.fontSize * sx))) : 0;
            m_overlay->addLabel(QPointF(a), cmd.text, color, cmd.ttlMs, cmd.bg, fontPx, cmd.align);
            setDetail(QStringLiteral("锚点(%1,%2) \"%3\" bg=%4 align=%5")
                          .arg(a.x()).arg(a.y()).arg(cmd.text, cmd.bg ? QStringLiteral("on") : QStringLiteral("off"), cmd.align));
            pushPreview();
            return true;
        }
        if (v == QLatin1String("caption")) {
            m_overlay->addCaption(cmd.text, cmd.ttlMs);
            setDetail(QStringLiteral("\"%1\"").arg(cmd.text));
            pushPreview();
            return true;
        }
    }

    setDetail(QStringLiteral("未实现的命令：%1").arg(v));
    return false;
}

void ComputerUseLoop::flushPending()
{
    while (!m_paused && !m_pending.isEmpty() && m_running) {
        const ActionCommand cmd = m_pending.takeFirst();
        if (cmd.isTerminal()) {
            m_done = true;
            m_doneSummary = cmd.text;
            writeHistory(QStringLiteral("%1: %2").arg(cmd.verb, cmd.text));
            writeEvent(QStringLiteral("action.terminal"), QJsonObject{{QStringLiteral("verb"), cmd.verb}, {QStringLiteral("text"), cmd.text}});
            emit actionExecuted(cmd.raw, true, QStringLiteral("任务完成（恢复后执行）"));
            continue;
        }
        QString detail;
        const bool ok = execute(cmd, &detail);
        ++m_actionCount;
        m_stepActions.append(QStringLiteral("%1 → %2%3")
                                 .arg(cmd.raw, ok ? QStringLiteral("成功") : QStringLiteral("失败"),
                                      detail.isEmpty() ? QString() : QStringLiteral("（") + detail + QStringLiteral("）")));
        emit actionExecuted(cmd.raw, ok, QStringLiteral("恢复后执行：") + detail);
        writeHistory(QStringLiteral("%1 -> %2 %3 (resumed)").arg(cmd.raw, ok ? QStringLiteral("ok") : QStringLiteral("fail"), detail));
        writeEvent(QStringLiteral("action.result"),
                   QJsonObject{{QStringLiteral("line"), cmd.raw},
                               {QStringLiteral("verb"), cmd.verb},
                               {QStringLiteral("ok"), ok},
                               {QStringLiteral("detail"), detail},
                               {QStringLiteral("resumed"), true}});
    }
    if (m_done) {
        m_lastStepSummary.clear();
        finish(true, m_doneSummary.isEmpty() ? QStringLiteral("任务完成") : m_doneSummary);
    }
}

void ComputerUseLoop::appendAssistantReply(const QString &reply)
{
    m_messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("assistant")},
                                  {QStringLiteral("content"), reply}});
}

void ComputerUseLoop::trimMessages()
{
    auto hasImage = [](const QJsonValue &v) {
        if (!v.isObject())
            return false;
        const QJsonValue c = v.toObject().value(QStringLiteral("content"));
        if (!c.isArray())
            return false;
        for (const QJsonValue &p : c.toArray()) {
            if (p.toObject().value(QStringLiteral("type")).toString() == QLatin1String("image_url"))
                return true;
        }
        return false;
    };
    int count = 0;
    for (const QJsonValue &v : m_messages) {
        if (hasImage(v))
            ++count;
    }
    while (count > m_maxImages && m_messages.size() > 2) {
        int idx = -1;
        for (int i = 1; i < m_messages.size(); ++i) {
            if (hasImage(m_messages.at(i))) {
                idx = i;
                break;
            }
        }
        if (idx < 0)
            break;
        m_messages.removeAt(idx);
        if (idx < m_messages.size() &&
            m_messages.at(idx).toObject().value(QStringLiteral("role")).toString() == QLatin1String("assistant"))
            m_messages.removeAt(idx);
        --count;
    }
}

void ComputerUseLoop::onLlmFinished(const QString &full)
{
    if (!m_running || !m_awaitingReply)
        return;
    m_awaitingReply = false;
    // 只有在「本轮一个 delta 都没收到」时（例如非流式响应）才把 full 当作正文处理；
    // 否则 delta 已经把内容逐行消费过了，不能再喂一遍（会重复执行动作）。
    if (m_streamChars == 0 && !full.trimmed().isEmpty())
        m_streamBuf = full;
    drainLines(true);

    const QString reply = full.trimmed().isEmpty() ? m_streamBuf.trimmed() : full.trimmed();
    writeEvent(QStringLiteral("model.reply"),
               QJsonObject{{QStringLiteral("step"), m_step},
                           {QStringLiteral("chars"), reply.size()},
                           {QStringLiteral("lines"), reply.isEmpty() ? 0 : reply.count(QLatin1Char('\n')) + 1}});
    appendAssistantReply(reply);

    m_lastStepSummary = m_stepActions.isEmpty() ? QStringLiteral("（没有执行任何动作）") : m_stepActions.join(QStringLiteral("；"));

    if (m_paused) {
        // 暂停中：即使没有待执行的输入动作、或回复里带了 done，也不自动推进/结束；
        // 排队的动作（含 done/escalate）只由 softPause(false) → flushPending() 按序执行，再继续/结束
        emit statusChanged(m_pending.isEmpty() ? QStringLiteral("已暂停：等待恢复后继续下一步")
                                               : QStringLiteral("已暂停：%1 个动作等待恢复").arg(m_pending.size()));
        return;
    }
    if (m_done) {
        m_lastStepSummary.clear();
        finish(true, m_doneSummary.isEmpty() ? QStringLiteral("任务完成") : m_doneSummary);
        return;
    }
    if (!m_stepSawAction) {
        // 模型这一步没给出任何可执行动作（实测真实视觉模型会把 DSL 语法模板/占位符原样吐回来，如
        // `label X Y "文字" [color=white]`）。不立刻判死：把解析错误喂回模型纠错重试（默认 1 次），
        // 重试后仍无有效动作才以「模型没有给出可执行动作」失败。
        const bool canRetry = m_parseRetries < m_parseRetryLimit && m_step < m_maxSteps && !m_paused;
        if (canRetry) {
            ++m_parseRetries;
            const QString why = m_stepParseErrors.isEmpty() ? reply.trimmed().left(200) : m_stepParseErrors.join(QStringLiteral("；")).left(300);
            writeEvent(QStringLiteral("action.parse_retry"),
                       QJsonObject{{QStringLiteral("step"), m_step},
                                   {QStringLiteral("attempt"), m_parseRetries},
                                   {QStringLiteral("limit"), m_parseRetryLimit},
                                   {QStringLiteral("reason"), why},
                                   {QStringLiteral("reply"), reply.left(300)}});
            writeHistory(QStringLiteral("上一步回复没有可执行动作 → 自动纠错重试 #%1").arg(m_parseRetries));
            m_messages.append(QJsonObject{
                {QStringLiteral("role"), QStringLiteral("user")},
                {QStringLiteral("content"),
                 QStringLiteral("你刚才的回复里没有一行合法的动作 DSL（%1）。请不要输出解释性文字，也不要把语法模板里的占位符"
                                "（例如 X Y 或 \"文字\"）当成动作；请只输出一行一条真实可执行的 DSL 命令，坐标用本步截图的像素整数"
                                "（X 0..W-1，Y 0..H-1），不要归一化。")
                     .arg(why)}});
            emit statusChanged(QStringLiteral("模型回复无法解析，已自动要求纠错重试（%1/%2）").arg(m_parseRetries).arg(m_parseRetryLimit));
            nextStep();
            return;
        }
        finish(false, QStringLiteral("模型没有给出可执行动作：") + reply.left(80));
        return;
    }
    m_settleTimer->start(m_settleMs);
}

void ComputerUseLoop::onLlmFailed(const QString &error)
{
    if (!m_running || !m_awaitingReply)
        return;
    m_awaitingReply = false;
    m_lastError = error;
    writeEvent(QStringLiteral("model.failed"), QJsonObject{{QStringLiteral("error"), error}});
    writeHistory(QStringLiteral("模型失败: ") + error);
    finish(false, QStringLiteral("模型请求失败：") + error);
}

void ComputerUseLoop::finish(bool ok, const QString &summary)
{
    if (!m_running)
        return;
    m_running = false;
    const bool wasPaused = m_paused;
    m_paused = false;
    m_awaitingReply = false;
    m_pending.clear();
    if (m_settleTimer)
        m_settleTimer->stop();
    if (wasPaused)
        emit pausedChanged(false);
    writeEvent(QStringLiteral("session.end"),
               QJsonObject{{QStringLiteral("ok"), ok},
                           {QStringLiteral("summary"), summary},
                           {QStringLiteral("steps"), m_step},
                           {QStringLiteral("actions"), m_actionCount}});
    writeHistory(QStringLiteral("结束: ") + summary);
    scheduleOverlayCleanup();
    emit statusChanged(ok ? QStringLiteral("屏幕任务完成") : QStringLiteral("屏幕任务结束"));
    emit finished(ok, summary);
}

// 任务结束后让批注在屏幕上再停留 kOverlayLingerMs（用户来得及看清圈在哪），然后清空并隐藏批注层。
// 用 epoch 防止旧回调误伤下一场任务：新任务 startTask / 另一场结束都会把 epoch 推进。
void ComputerUseLoop::scheduleOverlayCleanup()
{
    if (!m_overlay)
        return;
    const int epoch = ++m_overlayEpoch;
    QTimer::singleShot(kOverlayLingerMs, this, [this, epoch]() {
        if (epoch != m_overlayEpoch || m_running)
            return;
        m_overlay->clearAll();
        m_overlay->hide();
    });
}