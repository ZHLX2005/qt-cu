#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QTimer>

class QWebSocket;

// 百度实时语音识别（WebSocket 流式）
// wss://vop.baidu.com/realtime_asr?sn=<uuid>
//   -> {"type":"START","data":{appid,appkey,dev_pid,format:pcm,sample:16000,cuid}}
//   -> 二进制 PCM（5120 字节 = 160ms）
//   -> {"type":"FINISH"}
// <- MID_TEXT / FIN_TEXT / HEARTBEAT
class BaiduAsrClient : public QObject
{
    Q_OBJECT
public:
    explicit BaiduAsrClient(QObject *parent = nullptr);

    void setAppId(int id) { m_appId = id; }
    void setApiKey(const QString &key) { m_apiKey = key.trimmed(); }
    void setDevPid(int pid) { m_devPid = pid; }

    int appId() const { return m_appId; }
    QString apiKey() const { return m_apiKey; }
    int devPid() const { return m_devPid; }

    bool configured() const { return m_appId > 0 && !m_apiKey.isEmpty(); }
    bool running() const;

    void start();
    void feedAudio(const QByteArray &pcm);
    void finish();
    void abort();

signals:
    void opened();
    void partial(const QString &text);
    void finalText(const QString &text);
    void failed(const QString &errorText);
    void closed();

private:
    void sendStartFrame();
    void flushFrame();
    void handleMessage(const QString &text);

    QWebSocket *m_ws = nullptr;
    QTimer *m_pacer = nullptr;
    QTimer *m_finishGuard = nullptr;
    QByteArray m_pending;
    QString m_lastText;
    bool m_started = false;
    bool m_finishing = false;
    bool m_restart = false;
    bool m_keepPending = false;

    int m_appId = 0;
    QString m_apiKey;
    int m_devPid = 15372;
};
