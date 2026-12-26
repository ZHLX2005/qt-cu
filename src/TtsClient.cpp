#include "TtsClient.h"

#include <QAudioOutput>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMediaPlayer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTextToSpeech>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#include <cstdio>

namespace {
bool debugOn()
{
    return qEnvironmentVariableIsSet("VOICECHAT_DEBUG");
}

void dbg(const char *tag, const QString &msg)
{
    if (!debugOn())
        return;
    fprintf(stderr, "[tts] %s %s\n", tag, msg.toUtf8().constData());
    fflush(stderr);
}
} // namespace

TtsClient::TtsClient(QObject *parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this))
    , m_player(new QMediaPlayer(this))
    , m_audio(new QAudioOutput(this))
    , m_local(new QTextToSpeech(this))
{
    m_player->setAudioOutput(m_audio);
    m_audio->setVolume(0.9);

    m_mp3Path = QDir::temp().filePath(QStringLiteral("voicechat_tts.mp3"));

    connect(m_player, &QMediaPlayer::mediaStatusChanged, this, [this](QMediaPlayer::MediaStatus st) {
        if (!m_speaking)
            return;
        if (st == QMediaPlayer::EndOfMedia || st == QMediaPlayer::InvalidMedia) {
            if (st == QMediaPlayer::EndOfMedia) {
                emitFinished();
            } else {
                playLocalFallback(QStringLiteral("音频无法播放，已切本机语音"));
            }
        }
    });
    connect(m_player, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error) {
        if (m_speaking)
            playLocalFallback(QStringLiteral("播放失败：%1").arg(m_player->errorString()));
    });

    // 本机 SAPI 兜底：语速也加快
    m_local->setRate(0.35);
    connect(m_local, &QTextToSpeech::stateChanged, this, [this](QTextToSpeech::State s) {
        if (!m_speaking || m_engine == QLatin1String("baidu"))
            return;
        if (s == QTextToSpeech::Ready)
            QTimer::singleShot(120, this, [this]() {
                if (m_speaking)
                    emitFinished();
            });
    });
}

TtsClient::~TtsClient() = default;

void TtsClient::setCredentials(const QString &apiKey, const QString &secretKey)
{
    if (m_apiKey != apiKey || m_secretKey != secretKey) {
        m_token.clear();
        m_tokenDeadline = 0;
    }
    m_apiKey = apiKey;
    m_secretKey = secretKey;
}

void TtsClient::setEngine(const QString &engine)
{
    m_engine = engine.compare(QLatin1String("local"), Qt::CaseInsensitive) == 0
                   ? QStringLiteral("local")
                   : QStringLiteral("baidu");
}

void TtsClient::setVoice(int per) { m_per = per; }
void TtsClient::setSpeed(int spd) { m_spd = qBound(0, spd, 15); }
void TtsClient::setPitch(int pit) { m_pit = pit; }
void TtsClient::setVolume(int vol) { m_vol = vol; }

bool TtsClient::baiduReady() const
{
    return m_engine == QLatin1String("baidu") && !m_apiKey.isEmpty() && !m_secretKey.isEmpty();
}

void TtsClient::beginSpeaking()
{
    m_speaking = true;
    m_finishedEmitted = false;
    emit started();
}

void TtsClient::emitFinished()
{
    if (m_finishedEmitted)
        return;
    m_finishedEmitted = true;
    m_speaking = false;
    dbg("finished", m_pendingText.left(24));
    emit finished();
}

void TtsClient::speak(const QString &text)
{
    const QString t = text.trimmed();
    if (t.isEmpty())
        return;

    stop();
    m_pendingText = t;

    if (baiduReady()) {
        beginSpeaking();
        if (m_token.isEmpty() || QDateTime::currentMSecsSinceEpoch() > m_tokenDeadline) {
            ensureToken();
            return;
        }
        requestTts();
        return;
    }

    // 没配 secret 或选了本地引擎：直接本机 SAPI
    beginSpeaking();
    m_engine = QStringLiteral("local");
    dbg("local", t.left(24));
    m_local->say(t);
}

void TtsClient::ensureToken()
{
    if (m_tokenBusy)
        return;
    m_tokenBusy = true;

    QUrl url(QStringLiteral("https://aip.baidubce.com/oauth/2.0/token"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("grant_type"), QStringLiteral("client_credentials"));
    q.addQueryItem(QStringLiteral("client_id"), m_apiKey);
    q.addQueryItem(QStringLiteral("client_secret"), m_secretKey);
    url.setQuery(q);

    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
    auto *reply = m_nam->post(req, QByteArray());
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        m_tokenBusy = false;
        reply->deleteLater();
        const QByteArray body = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            playLocalFallback(QStringLiteral("取百度合成 token 失败：%1").arg(reply->errorString()));
            return;
        }
        const QJsonObject obj = QJsonDocument::fromJson(body).object();
        const QString tok = obj.value(QStringLiteral("access_token")).toString();
        if (tok.isEmpty()) {
            playLocalFallback(QStringLiteral("百度合成鉴权失败：%1")
                                  .arg(QString::fromUtf8(body).left(120)));
            return;
        }
        m_token = tok;
        const int exp = obj.value(QStringLiteral("expires_in")).toInt(2592000);
        m_tokenDeadline = QDateTime::currentMSecsSinceEpoch() + qint64(exp - 600) * 1000;
        dbg("token", QStringLiteral("ok len=%1").arg(tok.size()));
        requestTts();
    });
}

void TtsClient::requestTts()
{
    if (m_ttsBusy)
        return;
    m_ttsBusy = true;

    QUrl url(QStringLiteral("https://tsn.baidu.com/text2audio"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("tex"), m_pendingText.left(1000));
    q.addQueryItem(QStringLiteral("tok"), m_token);
    q.addQueryItem(QStringLiteral("cuid"), QStringLiteral("voicechat-qt"));
    q.addQueryItem(QStringLiteral("ctp"), QStringLiteral("1"));
    q.addQueryItem(QStringLiteral("lan"), QStringLiteral("zh"));
    q.addQueryItem(QStringLiteral("spd"), QString::number(m_spd));
    q.addQueryItem(QStringLiteral("pit"), QString::number(m_pit));
    q.addQueryItem(QStringLiteral("vol"), QString::number(m_vol));
    q.addQueryItem(QStringLiteral("per"), QString::number(m_per));
    q.addQueryItem(QStringLiteral("aue"), QStringLiteral("3")); // mp3
    url.setQuery(q);

    auto *reply = m_nam->get(QNetworkRequest(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        m_ttsBusy = false;
        reply->deleteLater();
        const QByteArray body = reply->readAll();
        const QString ctype = reply->header(QNetworkRequest::ContentTypeHeader).toString();
        if (reply->error() != QNetworkReply::NoError) {
            playLocalFallback(QStringLiteral("百度合成请求失败：%1").arg(reply->errorString()));
            return;
        }
        if (!ctype.startsWith(QLatin1String("audio")) || body.size() < 1024) {
            const QJsonObject obj = QJsonDocument::fromJson(body).object();
            playLocalFallback(QStringLiteral("百度合成失败 err_no=%1 %2")
                                  .arg(obj.value(QStringLiteral("err_no")).toInt())
                                  .arg(obj.value(QStringLiteral("err_msg")).toString()));
            return;
        }
        dbg("mp3", QStringLiteral("per=%1 spd=%2 %3B").arg(m_per).arg(m_spd).arg(body.size()));
        startPlayback(body);
    });
}

void TtsClient::startPlayback(const QByteArray &mp3)
{
    QFile f(m_mp3Path);
    if (!f.open(QIODevice::WriteOnly)) {
        playLocalFallback(QStringLiteral("写临时音频失败"));
        return;
    }
    f.write(mp3);
    f.close();

    m_player->stop();
    m_player->setSource(QUrl());
    m_player->setSource(QUrl::fromLocalFile(m_mp3Path));
    m_player->play();
}

void TtsClient::playLocalFallback(const QString &reason)
{
    dbg("fallback", reason);
    emit failed(reason);
    if (!m_local || m_local->availableLocales().isEmpty()) {
        emitFinished();
        return;
    }
    m_engine = QStringLiteral("local");
    if (!m_speaking)
        beginSpeaking();
    m_local->say(m_pendingText);
}

void TtsClient::stop()
{
    if (m_player->playbackState() != QMediaPlayer::StoppedState)
        m_player->stop();
    if (m_local && m_local->state() != QTextToSpeech::Ready)
        m_local->stop();
    m_speaking = false;
    m_finishedEmitted = true;
}
