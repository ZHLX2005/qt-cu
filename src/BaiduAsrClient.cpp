#include "BaiduAsrClient.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>
#include <QUuid>
#include <QWebSocket>

#include <cstdarg>
#include <cstdio>

namespace {
constexpr int kFrameBytes = 5120; // 16000Hz * 2byte * 160ms

bool dbgEnabled()
{
    static const bool on = qEnvironmentVariableIsSet("VOICECHAT_DEBUG");
    return on;
}

void dbg(const char *fmt, ...)
{
    if (!dbgEnabled())
        return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
    fflush(stderr);
}
} // namespace

BaiduAsrClient::BaiduAsrClient(QObject *parent)
    : QObject(parent)
    , m_ws(new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this))
    , m_pacer(new QTimer(this))
    , m_finishGuard(new QTimer(this))
{
    m_pacer->setInterval(160);
    connect(m_pacer, &QTimer::timeout, this, &BaiduAsrClient::flushFrame);

    // 发完 FINISH 后服务端迟迟不回结果时的兜底（纯静音时百度可能一条消息都不发）
    m_finishGuard->setSingleShot(true);
    m_finishGuard->setInterval(6000);
    connect(m_finishGuard, &QTimer::timeout, this, [this]() {
        if (!running() && !m_started)
            return;
        emit failed(QStringLiteral("没有识别到语音，靠近麦克风再说一次。"));
        abort();
    });

    connect(m_ws, &QWebSocket::connected, this, [this]() {
        sendStartFrame();
        m_pacer->start();
        emit opened();
    });

    connect(m_ws, &QWebSocket::textMessageReceived, this, &BaiduAsrClient::handleMessage);

    connect(m_ws, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        const QString err = m_ws->errorString();
        if (!err.isEmpty())
            emit failed(QStringLiteral("语音识别连接错误：%1").arg(err));
    });

    connect(m_ws, &QWebSocket::disconnected, this, [this]() {
        m_pacer->stop();
        m_finishGuard->stop();
        m_started = false;
        emit closed();
        if (m_restart) {
            m_restart = false;
            m_keepPending = true; // 重开连接时保留已喂进来的音频（多半是唤醒词那半句）
            start();
        }
    });
}

bool BaiduAsrClient::running() const
{
    return m_ws->state() == QAbstractSocket::ConnectedState;
}

void BaiduAsrClient::start()
{
    if (!configured()) {
        emit failed(QStringLiteral("还没配置百度语音的 AppID / API Key，点「设置」填一下。"));
        return;
    }

    if (!m_keepPending)
        m_pending.clear();
    m_keepPending = false;
    m_lastText.clear();
    m_finishing = false;
    m_started = true;
    m_finishGuard->stop();

    // 上一次连接还没彻底关掉：先关，等 disconnected 里重开，避免复用半死的连接
    if (m_ws->state() != QAbstractSocket::UnconnectedState) {
        m_restart = true;
        m_ws->close();
        return;
    }

    const QString sn = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QUrl url(QStringLiteral("wss://vop.baidu.com/realtime_asr?sn=%1").arg(sn));
    m_ws->open(url);
}

void BaiduAsrClient::sendStartFrame()
{
    QJsonObject data;
    data.insert(QStringLiteral("appid"), m_appId);
    data.insert(QStringLiteral("appkey"), m_apiKey);
    data.insert(QStringLiteral("dev_pid"), m_devPid);
    data.insert(QStringLiteral("format"), QStringLiteral("pcm"));
    data.insert(QStringLiteral("sample"), 16000);
    data.insert(QStringLiteral("cuid"), QStringLiteral("voicechat-qt"));

    QJsonObject frame;
    frame.insert(QStringLiteral("type"), QStringLiteral("START"));
    frame.insert(QStringLiteral("data"), data);

    m_ws->sendTextMessage(QString::fromUtf8(QJsonDocument(frame).toJson(QJsonDocument::Compact)));
}

void BaiduAsrClient::feedAudio(const QByteArray &pcm)
{
    if (pcm.isEmpty())
        return;
    m_pending.append(pcm);
}

void BaiduAsrClient::flushFrame()
{
    if (!running())
        return;

    if (m_pending.size() >= kFrameBytes) {
        m_ws->sendBinaryMessage(m_pending.left(kFrameBytes));
        dbg("[ws] bin 5120 (pending=%d)", int(m_pending.size()));
        m_pending.remove(0, kFrameBytes);
        return;
    }

    // 说完后把尾巴送出去，随后发 FINISH
    if (m_finishing) {
        if (!m_pending.isEmpty()) {
            dbg("[ws] bin tail %d", int(m_pending.size()));
            m_ws->sendBinaryMessage(m_pending);
            m_pending.clear();
            return;
        }
        QJsonObject fin;
        fin.insert(QStringLiteral("type"), QStringLiteral("FINISH"));
        m_ws->sendTextMessage(QString::fromUtf8(QJsonDocument(fin).toJson(QJsonDocument::Compact)));
        dbg("[ws] FINISH");
        m_pacer->stop();
        m_finishing = false;
        return;
    }

    // 音频不足一帧时补静音凑满：百度要求 START 后 5 秒内必须有音频，
    // 否则返回 -3101 wait audio over time 直接断开。
    QByteArray frame = m_pending;
    frame.append(QByteArray(kFrameBytes - m_pending.size(), '\0'));
    dbg("[ws] bin 5120 padded (real=%d)", int(m_pending.size()));
    m_pending.clear();
    m_ws->sendBinaryMessage(frame);
}

void BaiduAsrClient::finish()
{
    if (!running()) {
        // 还在连接中就收到「说完了」：别丢音频，等连上后照常补帧并发 FINISH
        if (m_ws->state() == QAbstractSocket::ConnectingState) {
            m_finishing = true;
            m_finishGuard->start();
            return;
        }
        m_pending.clear();
        return;
    }
    m_finishing = true;
    if (!m_pacer->isActive())
        m_pacer->start();
    m_finishGuard->start();
}

void BaiduAsrClient::abort()
{
    m_pacer->stop();
    m_finishGuard->stop();
    m_pending.clear();
    m_finishing = false;
    if (m_ws->state() != QAbstractSocket::UnconnectedState)
        m_ws->close();
}

void BaiduAsrClient::handleMessage(const QString &text)
{
    dbg("[ws] << %s", text.toUtf8().constData());
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8());
    if (!doc.isObject())
        return;
    const QJsonObject obj = doc.object();
    const QString type = obj.value(QStringLiteral("type")).toString();

    if (type == QLatin1String("HEARTBEAT"))
        return;

    const int errNo = obj.value(QStringLiteral("err_no")).toInt(0);
    QString result = obj.value(QStringLiteral("result")).toString();
    if (result.isEmpty()) {
        const QJsonObject data = obj.value(QStringLiteral("data")).toObject();
        result = data.value(QStringLiteral("result")).toString();
    }

    if (errNo != 0) {
        const QString msg = obj.value(QStringLiteral("err_msg")).toString();
        QString friendly;
        switch (errNo) {
        case -3005:
            friendly = QStringLiteral("没识别到有效语音，靠近麦克风再说一次。");
            break;
        case -3101:
            friendly = QStringLiteral("连接后没收到音频，检查麦克风是否被占用或静音。");
            break;
        case 3301:
        case 3302:
        case 3305:
            friendly = QStringLiteral("百度鉴权失败，检查 AppID / API Key 是否正确。");
            break;
        default:
            friendly = QStringLiteral("百度识别返回错误 %1：%2").arg(errNo).arg(msg);
            break;
        }
        emit failed(friendly);
        abort();
        return;
    }

    if (type == QLatin1String("MID_TEXT")) {
        if (!result.isEmpty()) {
            m_lastText = result;
            emit partial(result);
        }
        return;
    }

    if (type == QLatin1String("FIN_TEXT")) {
        if (result.isEmpty())
            result = m_lastText;
        m_pacer->stop();
        m_finishGuard->stop();
        emit finalText(result);
        m_ws->close();
    }
}
