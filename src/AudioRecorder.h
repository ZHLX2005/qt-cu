#pragma once

#include <QAudioFormat>
#include <QByteArray>
#include <QObject>
#include <QString>

class QAudioSource;
class QIODevice;

// 麦克风采集：统一输出 16kHz / 16bit / 单声道 PCM，边采边推
// 若设备不支持 16k 单声道，会在内部做降采样与混单声道
class AudioRecorder : public QObject
{
    Q_OBJECT
public:
    explicit AudioRecorder(QObject *parent = nullptr);
    ~AudioRecorder() override;

    bool start(QString *error = nullptr);
    void stop();
    bool isRecording() const { return m_source != nullptr; }

    QAudioFormat format() const { return m_format; }

signals:
    void pcmChunk(const QByteArray &pcm);

private:
    void resetSource();
    QByteArray to16kMono(const QByteArray &raw);

    QAudioSource *m_source = nullptr;
    QIODevice *m_io = nullptr;
    QAudioFormat m_format;
    double m_frac = 0.0;
};
