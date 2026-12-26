#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QObject>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

// OpenAI 兼容的对话接口（/chat/completions，SSE 流式）
// BaseURL / Model / API Key 全部可配，默认指向 DeepSeek
//
// 健壮性：
//   - 请求超时（默认 120 秒无响应即中止，emit failed）
//   - 瞬时网络错误 / 超时自动重试（默认 1 次，仅当本轮还没收到任何正文时；emit retrying 通知上层）
//   - abort() 取消当前请求并取消尚未发出的重试
class OpenAIChatClient : public QObject
{
    Q_OBJECT
public:
    explicit OpenAIChatClient(QObject *parent = nullptr);

    void setEndpoint(const QUrl &url) { m_endpoint = url; }
    void setApiKey(const QString &key) { m_apiKey = key.trimmed(); }
    void setModel(const QString &model) { m_model = model.trimmed(); }
    void setTimeoutMs(int ms) { m_timeoutMs = qMax(1000, ms); }
    void setMaxRetries(int n) { m_retries = qBound(0, n, 3); }

    QUrl endpoint() const { return m_endpoint; }
    QString apiKey() const { return m_apiKey; }
    QString model() const { return m_model; }
    int timeoutMs() const { return m_timeoutMs; }
    int maxRetries() const { return m_retries; }
    bool busy() const { return m_reply != nullptr; }

    void sendChat(const QJsonArray &messages);
    void abort();

signals:
    void delta(const QString &chunk);
    void finished(const QString &fullText);
    void failed(const QString &errorText);
    // 第 attempt 次重试（1 起），reason 是上一次失败的原因
    void retrying(int attempt, const QString &reason);

private:
    void startRequest();
    void handleBuffer();
    void cleanupReply();

    QNetworkAccessManager *m_nam = nullptr;
    QNetworkReply *m_reply = nullptr;
    QTimer *m_timeoutTimer = nullptr;
    QTimer *m_retryTimer = nullptr;
    QByteArray m_buffer;
    QString m_full;
    QJsonArray m_lastMessages;

    QUrl m_endpoint{QStringLiteral("https://api.deepseek.com/v1/chat/completions")};
    QString m_apiKey;
    QString m_model{QStringLiteral("deepseek-chat")};
    int m_timeoutMs = 120000;
    int m_retries = 1;
    int m_attempt = 0;
    bool m_canceled = false;
    bool m_timedOut = false;
};