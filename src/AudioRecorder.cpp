#include "AudioRecorder.h"

#include <QAudioDevice>
#include <QAudioSource>
#include <QMediaDevices>

#include <cmath>
#include <cstdio>
#include <vector>

AudioRecorder::AudioRecorder(QObject *parent)
    : QObject(parent)
{
}

AudioRecorder::~AudioRecorder()
{
    resetSource();
}

void AudioRecorder::resetSource()
{
    if (m_source) {
        m_source->stop();
        m_source->deleteLater();
        m_source = nullptr;
    }
    m_io = nullptr;
    m_frac = 0.0;
}

bool AudioRecorder::start(QString *error)
{
    resetSource();

    QAudioDevice dev = QMediaDevices::defaultAudioInput();
    const auto allInputs = QMediaDevices::audioInputs();
    if (qEnvironmentVariableIsSet("VOICECHAT_DEBUG")) {
        fprintf(stderr, "[mic] defaultNull=%d inputs=%d\n", dev.isNull() ? 1 : 0, int(allInputs.size()));
        for (const QAudioDevice &d : allInputs)
            fprintf(stderr, "[mic]   dev: %s (default=%d)\n", d.description().toUtf8().constData(), d.isDefault() ? 1 : 0);
        fflush(stderr);
    }
    if (dev.isNull()) {
        // 有时系统没给出「默认输入」，但设备列表里其实有可用麦克风
        if (!allInputs.isEmpty())
            dev = allInputs.first();
    }
    if (dev.isNull()) {
        if (error)
            *error = QStringLiteral("找不到麦克风设备（系统没有可用的录音设备）。");
        if (qEnvironmentVariableIsSet("VOICECHAT_DEBUG"))
            fprintf(stderr, "[mic] FAIL: no device after fallback\n");
        return false;
    }

    QAudioFormat fmt;
    fmt.setSampleRate(16000);
    fmt.setChannelCount(1);
    fmt.setSampleFormat(QAudioFormat::Int16);

    if (!dev.isFormatSupported(fmt)) {
        // 设备不支持 16k 单声道时，退回设备首选格式，内部再转 16k 单声道
        const QAudioFormat pref = dev.preferredFormat();
        QAudioFormat tryInt16 = pref;
        tryInt16.setSampleFormat(QAudioFormat::Int16);
        if (dev.isFormatSupported(tryInt16))
            fmt = tryInt16;
        else if (dev.isFormatSupported(pref))
            fmt = pref; // Float / Int32 等，转换时统一处理
        else if (dev.isFormatSupported(fmt)) {
            // 仍然是 16k 单声道
        } else {
            if (error)
                *error = QStringLiteral("麦克风没有可用的采集格式（首选：%1Hz / %2 声道 / 格式码 %3）。")
                             .arg(pref.sampleRate())
                             .arg(pref.channelCount())
                             .arg(int(pref.sampleFormat()));
            return false;
        }
    }

    m_format = fmt;
    m_source = new QAudioSource(dev, fmt, this);
    m_source->setBufferSize(16384);

    m_io = m_source->start();
    if (!m_io) {
        if (qEnvironmentVariableIsSet("VOICECHAT_DEBUG"))
            fprintf(stderr, "[mic] FAIL: QAudioSource::start error=%d\n", int(m_source->error()));
        if (error)
            *error = QStringLiteral("启动录音失败（错误码 %1）。").arg(int(m_source->error()));
        resetSource();
        return false;
    }
    if (qEnvironmentVariableIsSet("VOICECHAT_DEBUG")) {
        fprintf(stderr, "[mic] OK device=%s fmt=%dHz/%dch/%d\n", dev.description().toUtf8().constData(),
                fmt.sampleRate(), fmt.channelCount(), int(fmt.sampleFormat()));
    }

    connect(m_io, &QIODevice::readyRead, this, [this]() {
        if (!m_io)
            return;
        const QByteArray raw = m_io->readAll();
        if (raw.isEmpty())
            return;
        const QByteArray pcm = to16kMono(raw);
        if (!pcm.isEmpty())
            emit pcmChunk(pcm);
    });

    return true;
}

void AudioRecorder::stop()
{
    if (!m_source)
        return;
    if (m_io) {
        const QByteArray tail = m_io->readAll();
        if (!tail.isEmpty()) {
            const QByteArray pcm = to16kMono(tail);
            if (!pcm.isEmpty())
                emit pcmChunk(pcm);
        }
        m_io = nullptr;
    }
    resetSource();
}

QByteArray AudioRecorder::to16kMono(const QByteArray &raw)
{
    const int channels = qMax(1, m_format.channelCount());
    const int rate = qMax(8000, m_format.sampleRate());
    const QAudioFormat::SampleFormat sf = m_format.sampleFormat();

    int bytesPerSample = 2;
    if (sf == QAudioFormat::Int32 || sf == QAudioFormat::Float)
        bytesPerSample = 4;
    else if (sf == QAudioFormat::UInt8)
        bytesPerSample = 1;

    const int frameBytes = bytesPerSample * channels;
    const int frames = raw.size() / frameBytes;
    if (frames <= 0)
        return QByteArray();

    // 1) 各种采样格式统一成 [-1,1] 的 float 单声道
    std::vector<float> mono(static_cast<size_t>(frames));
    const char *base = raw.constData();
    const int32_t *si32 = reinterpret_cast<const int32_t *>(base);
    const float *sf32 = reinterpret_cast<const float *>(base);
    const int16_t *si16 = reinterpret_cast<const int16_t *>(base);
    const uint8_t *su8 = reinterpret_cast<const uint8_t *>(base);

    for (int i = 0; i < frames; ++i) {
        float sum = 0.f;
        for (int c = 0; c < channels; ++c) {
            const int idx = i * channels + c;
            switch (sf) {
            case QAudioFormat::Float:
                sum += sf32[idx];
                break;
            case QAudioFormat::Int32:
                sum += float(si32[idx]) / 2147483648.f;
                break;
            case QAudioFormat::UInt8:
                sum += (float(su8[idx]) - 128.f) / 128.f;
                break;
            case QAudioFormat::Int16:
            default:
                sum += float(si16[idx]) / 32768.f;
                break;
            }
        }
        mono[size_t(i)] = sum / float(channels);
    }

    // 2) 重采样到 16k（线性插值，跨块保留小数位置）
    std::vector<float> resampled;
    if (channels == 1 && rate == 16000) {
        resampled.swap(mono);
    } else {
        const double step = double(rate) / 16000.0;
        resampled.reserve(size_t(double(frames) / step) + 4);
        double pos = m_frac;
        while (pos < frames) {
            const int i0 = int(pos);
            const int i1 = qMin(i0 + 1, frames - 1);
            const float t = float(pos - i0);
            resampled.push_back(mono[size_t(i0)] * (1.f - t) + mono[size_t(i1)] * t);
            pos += step;
        }
        m_frac = pos - frames;
    }

    // 3) 输出 16bit little-endian PCM
    QByteArray out(int(resampled.size()) * 2, Qt::Uninitialized);
    qint16 *dst = reinterpret_cast<qint16 *>(out.data());
    for (size_t i = 0; i < resampled.size(); ++i) {
        const float v = qBound(-1.f, resampled[i], 1.f);
        dst[i] = qint16(std::lround(v * 32767.f));
    }
    return out;
}
