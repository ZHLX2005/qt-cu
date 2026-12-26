#include "BaiduAsrClient.h"
#include "AudioRecorder.h"
#include "CuSelfTest.h"
#include "MainWindow.h"
#include "TtsClient.h"

#include <QApplication>
#include <QAudioDevice>
#include <QCoreApplication>
#include <QMediaDevices>
#include <QSettings>
#include <QTextStream>
#include <QTimer>

#include <cmath>

namespace {

// --selftest [秒数]：命令行自检麦克风 + 百度实时识别，打印识别结果后退出
int runSelfTest(int argc, char *argv[])
{
    QTextStream out(stdout);

    QSettings s(QCoreApplication::applicationDirPath() + QStringLiteral("/config.ini"),
                QSettings::IniFormat);
    const int appId = s.value(QStringLiteral("asr/appid"), 0).toInt();
    const QString apiKey = s.value(QStringLiteral("asr/apikey")).toString();
    const int devPid = s.value(QStringLiteral("asr/devpid"), 15372).toInt();

    out << "config: appid=" << appId << " key.len=" << apiKey.size() << " dev_pid=" << devPid << "\n";

    // --selftest-silent：不采集麦克风，直接验证「无音频时连接还能不能撑到 FINISH」
    bool silentMode = false;
    int seconds = 4;
    for (int i = 1; i < argc; ++i) {
        if (QString::fromLocal8Bit(argv[i]) == QLatin1String("--selftest-silent")) {
            silentMode = true;
            if (i + 1 < argc) {
                const int v = QString::fromLocal8Bit(argv[i + 1]).toInt();
                if (v > 0)
                    seconds = v;
            }
        }
        if (QString::fromLocal8Bit(argv[i]) == QLatin1String("--selftest") && i + 1 < argc)
            seconds = QString::fromLocal8Bit(argv[i + 1]).toInt();
    }
    if (seconds <= 0)
        seconds = 4;

    if (!silentMode) {
        const QAudioDevice dev = QMediaDevices::defaultAudioInput();
        if (dev.isNull()) {
            out << "[mic] no default input device\n";
            return 5;
        }
        const QAudioFormat pref = dev.preferredFormat();
        out << "[mic] " << dev.description() << " | preferred " << pref.sampleRate() << "Hz / "
            << pref.channelCount() << "ch / fmtCode " << int(pref.sampleFormat()) << "\n";
    }
    out.flush();

    auto *asr = new BaiduAsrClient;
    auto *rec = new AudioRecorder;

    asr->setAppId(appId);
    asr->setApiKey(apiKey);
    asr->setDevPid(devPid);

    int exitCode = 0;
    auto finishAll = [&](int code) {
        exitCode = code;
        QCoreApplication::quit();
    };

    QObject::connect(rec, &AudioRecorder::pcmChunk, asr, &BaiduAsrClient::feedAudio);
    qint64 recBytes = 0;
    int recChunks = 0;
    double sumSq = 0.0;
    qint64 sampleCount = 0;
    QObject::connect(rec, &AudioRecorder::pcmChunk, [&](const QByteArray &pcm) {
        recBytes += pcm.size();
        ++recChunks;
        const qint16 *s = reinterpret_cast<const qint16 *>(pcm.constData());
        const int n = pcm.size() / 2;
        for (int i = 0; i < n; ++i) {
            const double v = double(s[i]) / 32768.0;
            sumSq += v * v;
        }
        sampleCount += n;
        if (recChunks % 20 == 0) {
            const double rms = sampleCount > 0 ? std::sqrt(sumSq / double(sampleCount)) : 0.0;
            out << "[mic] chunks=" << recChunks << " bytes=" << recBytes
                << " rms=" << QString::number(rms, 'f', 4) << "\n";
            out.flush();
        }
    });
    QObject::connect(asr, &BaiduAsrClient::opened, [&]() {
        out << "[asr] connected\n";
        out.flush();
    });
    QObject::connect(asr, &BaiduAsrClient::partial, [&](const QString &t) {
        out << "[partial] " << t << "\n";
        out.flush();
    });
    QObject::connect(asr, &BaiduAsrClient::finalText, [&](const QString &t) {
        out << "[final] " << t << "\n";
        out.flush();
        finishAll(t.isEmpty() ? 1 : 0);
    });
    QObject::connect(asr, &BaiduAsrClient::failed, [&](const QString &e) {
        out << "[failed] " << e << "\n";
        out.flush();
        finishAll(3);
    });

    asr->start();
    QString err;
    if (!silentMode) {
        if (!rec->start(&err)) {
            out << "[record] " << err << "\n";
            return 4;
        }
        out << "[record] capturing " << seconds << "s, please speak...\n";
    } else {
        out << "[record] silent mode: no microphone, just keep the socket alive " << seconds << "s\n";
    }
    out.flush();

    QTimer::singleShot(seconds * 1000, [&]() {
        rec->stop();
        if (!silentMode)
            out << "[record] stopped after " << recChunks << " chunks / " << recBytes << " bytes, finishing...\n";
        else
            out << "[record] silent done, finishing...\n";
        out.flush();
        asr->finish();
    });
    QTimer::singleShot(seconds * 1000 + 20000, [&]() {
        out << "[timeout]\n";
        finishAll(9);
    });

    QCoreApplication::exec();
    return exitCode;
}

} // namespace

namespace {

// --tts-test "文本"：只验证朗读链路（音色/语速/百度合成是否可用），播完自动退出
int runTtsTest(const QStringList &args)
{
    QTextStream out(stdout);
    QSettings s(QCoreApplication::applicationDirPath() + QStringLiteral("/config.ini"),
                QSettings::IniFormat);

    auto *tts = new TtsClient;
    tts->setCredentials(s.value(QStringLiteral("asr/apikey")).toString(),
                        s.value(QStringLiteral("asr/secret")).toString());
    tts->setEngine(s.value(QStringLiteral("tts/engine"), QStringLiteral("baidu")).toString());
    tts->setVoice(s.value(QStringLiteral("tts/per"), 4).toInt());
    tts->setSpeed(s.value(QStringLiteral("tts/spd"), 8).toInt());

    QString text = QStringLiteral("你好，我是语音助手，现在说话会快一些。");
    const int idx = args.indexOf(QStringLiteral("--tts-test"));
    if (idx >= 0 && idx + 1 < args.size())
        text = args.at(idx + 1);

    out << "[tts] engine=" << tts->engine() << " per=" << tts->voice() << " spd=" << tts->speed()
        << " baiduReady=" << (tts->baiduReady() ? "yes" : "no") << "\n";
    out.flush();

    QObject::connect(tts, &TtsClient::started, [&]() {
        out << "[tts] started\n";
        out.flush();
    });
    QObject::connect(tts, &TtsClient::failed, [&](const QString &r) {
        out << "[tts] failed: " << r << "\n";
        out.flush();
    });
    QObject::connect(tts, &TtsClient::finished, [&]() {
        out << "[tts] finished\n";
        out.flush();
        QCoreApplication::exit(0);
    });
    QTimer::singleShot(200, tts, [tts, text]() { tts->speak(text); });
    QTimer::singleShot(60000, []() { QCoreApplication::exit(9); });
    return QCoreApplication::exec();
}

} // namespace

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("VoiceChat"));
    QApplication::setOrganizationName(QStringLiteral("VoiceChat"));
    QApplication::setApplicationVersion(QStringLiteral("2.0"));

    const QStringList args = QCoreApplication::arguments();
    if (args.contains(QStringLiteral("--cu-selftest")))
        return runComputerUseSelfTest(args);
    if (args.contains(QStringLiteral("--cu-net-selftest")))
        return runComputerUseNetSelfTest(args);
    if (args.contains(QStringLiteral("--cu-ui-selftest")))
        return runComputerUseUiSelfTest(args);
    if (args.contains(QStringLiteral("--cu-live-selftest")))
        return runComputerUseLiveSelfTest(args);
    if (args.contains(QStringLiteral("--tts-test")))
        return runTtsTest(args);
    if (args.contains(QStringLiteral("--selftest")) || args.contains(QStringLiteral("--selftest-silent")))
        return runSelfTest(argc, argv);

    MainWindow w;
    w.show();
    if (args.contains(QStringLiteral("--hud"))) {
        // 悬浮窗工作模式：启动即弹出置顶悬浮窗（语音对话 / 屏幕操作都在悬浮窗里），主窗口最小化待命
        w.showHud();
        w.showMinimized();
    }
    return app.exec();
}
