#pragma once

#include <QObject>
#include <QString>

class QAudioOutput;
class QMediaPlayer;
class QNetworkAccessManager;
class QTextToSpeech;

// 朗读客户端：
//  引擎 baidu = 百度语音合成 REST（音色可选度小美/度小鹿/度逍遥…，spd 可调更快）
//  引擎 local = 本机 SAPI（QTextToSpeech），语速也做加快
// 百度合成失败时自动回退到本机 SAPI，保证"还能说话"。
class TtsClient : public QObject
{
    Q_OBJECT
public:
    explicit TtsClient(QObject *parent = nullptr);
    ~TtsClient() override;

    void setCredentials(const QString &apiKey, const QString &secretKey);
    void setEngine(const QString &engine);   // baidu / local
    void setVoice(int per);                  // 0 度小美 / 4 度小鹿 / 1 度逍遥 / 3 度丫丫 / 5 度小娇 / 5118 度小鹿plus
    void setSpeed(int spd);                  // 0-15，默认 8（越大越快）
    void setPitch(int pit);
    void setVolume(int vol);

    QString engine() const { return m_engine; }
    int voice() const { return m_per; }
    int speed() const { return m_spd; }
    bool baiduReady() const;

    bool isSpeaking() const { return m_speaking; }
    void speak(const QString &text);
    void stop();

signals:
    void started();
    void finished();
    void failed(const QString &reason);

private:
    void ensureToken();
    void requestTts();
    void startPlayback(const QByteArray &mp3);
    void playLocalFallback(const QString &reason);
    void beginSpeaking();
    void emitFinished();

    QNetworkAccessManager *m_nam = nullptr;
    QMediaPlayer *m_player = nullptr;
    QAudioOutput *m_audio = nullptr;
    QTextToSpeech *m_local = nullptr;

    QString m_apiKey;
    QString m_secretKey;
    QString m_engine = QStringLiteral("baidu");
    int m_per = 4;
    int m_spd = 8;
    int m_pit = 5;
    int m_vol = 7;

    QString m_token;
    qint64 m_tokenDeadline = 0;   // msecsSinceEpoch
    QString m_pendingText;
    QString m_mp3Path;
    bool m_speaking = false;
    bool m_finishedEmitted = true;
    bool m_tokenBusy = false;
    bool m_ttsBusy = false;
};
