#pragma once

#include <QByteArray>
#include <QObject>

// 轻量能量 VAD：输入 16kHz/16bit/单声道 PCM，输出「开始说话 / 说完」事件。
// 用自适应噪声底 + 拖尾(hangover)判断，够用且不引入第三方模型。
class VoiceActivityDetector : public QObject
{
    Q_OBJECT
public:
    explicit VoiceActivityDetector(QObject *parent = nullptr);

    void setSilenceMs(int ms) { m_silenceMs = ms; }
    void setMinSpeechMs(int ms) { m_minSpeechMs = ms; }
    // 播报时把门限抬高，避免自己的 TTS 声音触发打断
    void setThresholdScale(double scale) { m_thresholdScale = scale; }

    bool active() const { return m_active; }
    double lastRms() const { return m_lastRms; }

    void reset();

public slots:
    void feed(const QByteArray &pcm);

signals:
    void speechStarted();
    void speechEnded();

private:
    int m_silenceMs = 700;      // 连续静音多久算说完
    int m_minSpeechMs = 180;    // 至少说多久才算真的开口
    double m_thresholdScale = 1.0;

    double m_noiseFloor = 0.002;
    double m_lastRms = 0.0;
    bool m_active = false;
    int m_speechAccumMs = 0;
    int m_silenceAccumMs = 0;
};
