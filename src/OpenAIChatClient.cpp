#include "OpenAIChatClient.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>

OpenAIChatClient::OpenAIChatClient(QObject *parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this))
{
    m_timeoutTimer = new QTimer(this);
    m_timeoutTimer->setSingleShot(true);
    connect(m_timeoutTimer, &QTimer::timeout, this, [this]() {
        if (!m_reply)
            return;
        // 让 finished 处理器走「超时」路径（可能重试）；这里不把 m_reply 置空
        m_timedOut = true;
        m_reply->abort();
    });

    m_retryTimer = new QTimer(this);
    m_retryTimer->setSingleShot(true);
    connect(m_retryTimer, &QTimer::timeout, this, [this]() {
        if (!m_canceled && !m_reply)
            startRequest();
    });
}

void OpenAIChatClient::abort()
{
    m_canceled = true;
    if (m_timeoutTimer)
        m_timeoutTimer->stop();
    if (m_retryTimer)
        m_retryTimer->stop();
    if (!m_reply)
        return;
    QNetworkReply *r = m_reply;
    m_reply = nullptr;
    r->abort();
    r->deleteLater();
}

void OpenAIChatClient::sendChat(const QJsonArray &messages)
{
    if (m_reply) {
        emit failed(QStringLiteral("上一条请求还没结束，请稍候。"));
        return;
    }
    if (m_apiKey.isEmpty()) {
        emit failed(QStringLiteral("还没有配置大模型 API Key，点右上角「设置」填一个。"));
        return;
    }
    if (!m_endpoint.isValid() || m_endpoint.isEmpty()) {
        emit failed(QStringLiteral("接口地址无效，请在「设置」里填写 Base URL。"));
        return;
    }

    m_lastMessages = messages;
    m_canceled = false;
    m_attempt = 0;
    startRequest();
}

void OpenAIChatClient::startRequest()
{
    if (m_reply || m_canceled)
        return;

    QJsonObject payload;
    payload.insert(QStringLiteral("model"), m_model.isEmpty() ? QStringLiteral("deepseek-chat") : m_model);
    payload.insert(QStringLiteral("messages"), m_lastMessages);
    payload.insert(QStringLiteral("stream"), true);
    payload.insert(QStringLiteral("temperature"), 0.7);

    QNetworkRequest req(m_endpoint);
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setRawHeader("Authorization", "Bearer " + m_apiKey.toUtf8());
    req.setRawHeader("Accept", "text/event-stream");
    req.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);

    m_buffer.clear();
    m_full.clear();
    m_timedOut = false;

    QNetworkReply *r = m_nam->post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    m_reply = r;
    m_timeoutTimer->start(m_timeoutMs);

    connect(r, &QNetworkReply::readyRead, this, [this, r]() {
        if (m_reply != r)
            return;
        m_buffer.append(r->readAll());
        handleBuffer();
    });

    connect(r, &QNetworkReply::finished, this, [this, r]() {
        m_timeoutTimer->stop();
        if (m_reply != r) {
            r->deleteLater();
            return;
        }
        m_buffer.append(r->readAll());
        handleBuffer();

        const QNetworkReply::NetworkError err = r->error();
        const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QString body = QString::fromUtf8(r->readAll());
        const QString errString = r->errorString();
        const bool timedOut = m_timedOut && err == QNetworkReply::OperationCanceledError;
        cleanupReply();

        if (err != QNetworkReply::NoError || status >= 400) {
            QString reason;
            if (timedOut) {
                reason = QStringLiteral("请求超时（%1 秒无响应）").arg(m_timeoutMs / 1000);
            } else {
                QString detail = body.isEmpty() ? errString : body;
                if (detail.size() > 600)
                    detail = detail.left(600) + QStringLiteral("...");
                reason = status > 0 ? QStringLiteral("请求失败（HTTP %1）：%2").arg(status).arg(detail)
                                    : QStringLiteral("请求失败（网络错误）：%1").arg(detail);
            }

            const bool transient = status == 0 &&
                                   (timedOut || err == QNetworkReply::ConnectionRefusedError ||
                                    err == QNetworkReply::RemoteHostClosedError || err == QNetworkReply::HostNotFoundError ||
                                    err == QNetworkReply::TimeoutError || err == QNetworkReply::TemporaryNetworkFailureError ||
                                    err == QNetworkReply::NetworkSessionFailedError || err == QNetworkReply::ProxyTimeoutError ||
                                    err == QNetworkReply::UnknownNetworkError);
            if (transient && !m_canceled && m_full.isEmpty() && m_attempt < m_retries) {
                ++m_attempt;
                emit retrying(m_attempt, reason);
                m_retryTimer->start(900);
                return;
            }
            emit failed(reason);
            return;
        }

        emit finished(m_full);
    });
}

void OpenAIChatClient::cleanupReply()
{
    if (!m_reply)
        return;
    QNetworkReply *r = m_reply;
    m_reply = nullptr;
    r->deleteLater();
}

void OpenAIChatClient::handleBuffer()
{
    int idx;
    while ((idx = m_buffer.indexOf('\n')) >= 0) {
        QByteArray line = m_buffer.left(idx).trimmed();
        m_buffer.remove(0, idx + 1);

        if (line.isEmpty() || line.startsWith(':'))
            continue;
        if (!line.startsWith("data:"))
            continue;

        const QByteArray data = line.mid(5).trimmed();
        if (data == "[DONE]")
            continue;

        QJsonParseError pe{};
        const QJsonDocument doc = QJsonDocument::fromJson(data, &pe);
        if (pe.error != QJsonParseError::NoError || !doc.isObject())
            continue;

        const QJsonObject obj = doc.object();
        if (obj.contains(QStringLiteral("error"))) {
            const QJsonObject e = obj.value(QStringLiteral("error")).toObject();
            const QString msg = e.value(QStringLiteral("message")).toString();
            if (!msg.isEmpty())
                emit failed(msg);
            continue;
        }

        const QJsonArray choices = obj.value(QStringLiteral("choices")).toArray();
        if (choices.isEmpty())
            continue;
        const QJsonObject deltaObj = choices.at(0).toObject().value(QStringLiteral("delta")).toObject();
        const QString piece = deltaObj.value(QStringLiteral("content")).toString();
        if (!piece.isEmpty()) {
            m_full += piece;
            emit delta(piece);
        }
    }
}