// 离线回放测试：把 16k/16bit/单声道 WAV 按实时节奏喂给 BaiduAsrClient，
// 验证 Qt QWebSocket 与百度实时识别协议是否贯通。
#include "BaiduAsrClient.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QTextStream>
#include <QTimer>

static QByteArray loadWavPcm(const QString &path, int *rate, int *channels, int *bits)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const QByteArray all = f.readAll();
    if (all.size() < 12 || !all.startsWith("RIFF"))
        return {};

    int pos = 12;
    while (pos + 8 <= all.size()) {
        const QByteArray id = all.mid(pos, 4);
        const quint32 size = *reinterpret_cast<const quint32 *>(all.constData() + pos + 4);
        const int body = pos + 8;
        if (id == "fmt " && body + 16 <= all.size()) {
            const quint16 ch = *reinterpret_cast<const quint16 *>(all.constData() + body + 2);
            const quint32 sr = *reinterpret_cast<const quint32 *>(all.constData() + body + 4);
            const quint16 b = *reinterpret_cast<const quint16 *>(all.constData() + body + 14);
            if (channels) *channels = ch;
            if (rate) *rate = int(sr);
            if (bits) *bits = b;
        } else if (id == "data") {
            const int len = qMin<int>(int(size), all.size() - body);
            return all.mid(body, len);
        }
        pos = body + int(size) + (int(size) & 1);
    }
    return {};
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTextStream out(stdout);

    if (argc < 4) {
        out << "usage: AsrProbe <wav> <appid> <apikey>\n";
        return 2;
    }

    int rate = 0, ch = 0, bits = 0;
    const QByteArray pcm = loadWavPcm(QString::fromLocal8Bit(argv[1]), &rate, &ch, &bits);
    out << "wav: " << pcm.size() << " bytes, rate=" << rate << " ch=" << ch << " bits=" << bits << "\n";
    if (pcm.isEmpty()) {
        out << "empty audio\n";
        return 3;
    }
    if (rate != 16000 || ch != 1 || bits != 16) {
        out << "need 16000Hz/16bit/mono pcm\n";
        return 4;
    }

    BaiduAsrClient asr;
    asr.setAppId(QString::fromLocal8Bit(argv[2]).toInt());
    asr.setApiKey(QString::fromLocal8Bit(argv[3]));
    asr.setDevPid(15372);

    int offset = 0;
    QTimer feeder;
    feeder.setInterval(160);

    QObject::connect(&asr, &BaiduAsrClient::opened, [&]() {
        out << "[open] connected, start feeding\n";
        out.flush();
        feeder.start();
    });
    QObject::connect(&feeder, &QTimer::timeout, [&]() {
        if (offset >= pcm.size()) {
            feeder.stop();
            out << "[feed] audio done, sending FINISH\n";
            out.flush();
            asr.finish();
            return;
        }
        const int n = qMin(5120, pcm.size() - offset);
        asr.feedAudio(pcm.mid(offset, n));
        offset += n;
    });
    QObject::connect(&asr, &BaiduAsrClient::partial, [&](const QString &t) {
        out << "[partial] " << t << "\n";
        out.flush();
    });
    QObject::connect(&asr, &BaiduAsrClient::finalText, [&](const QString &t) {
        out << "[final] " << t << "\n";
        out.flush();
        QTimer::singleShot(300, &app, [&]() { app.exit(t.isEmpty() ? 1 : 0); });
    });
    QObject::connect(&asr, &BaiduAsrClient::failed, [&](const QString &e) {
        out << "[failed] " << e << "\n";
        out.flush();
    });
    QObject::connect(&asr, &BaiduAsrClient::closed, [&]() {
        out << "[closed]\n";
        out.flush();
        QTimer::singleShot(500, &app, [&]() { app.quit(); });
    });

    QTimer::singleShot(0, &asr, [&]() { asr.start(); });
    QTimer::singleShot(40000, &app, [&]() {
        out << "[timeout]\n";
        app.exit(9);
    });

    return app.exec();
}
