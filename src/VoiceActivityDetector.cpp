#include "VoiceActivityDetector.h"

#include <QtGlobal>

#include <cmath>

VoiceActivityDetector::VoiceActivityDetector(QObject *parent)
    : QObject(parent)
{
}

void VoiceActivityDetector::reset()
{
    m_active = false;
    m_speechAccumMs = 0;
    m_silenceAccumMs = 0;
    m_lastRms = 0.0;
}

void VoiceActivityDetector::feed(const QByteArray &pcm)
{
    const int samples = pcm.size() / 2;
    if (samples <= 0)
        return;

    const qint16 *s = reinterpret_cast<const qint16 *>(pcm.constData());
    double sumSq = 0.0;
    for (int i = 0; i < samples; ++i) {
        const double v = double(s[i]) / 32768.0;
        sumSq += v * v;
    }
    const double rms = std::sqrt(sumSq / double(samples));
    m_lastRms = rms;

    // 16k/16bit/单声道：每毫秒 16 个采样
    const int durMs = samples / 16;

    const double threshold = qMax(m_noiseFloor * 3.0, 0.006) * m_thresholdScale;
    const bool loud = rms > threshold;

    if (loud) {
        m_speechAccumMs += durMs;
        m_silenceAccumMs = 0;
        if (!m_active && m_speechAccumMs >= m_minSpeechMs) {
            m_active = true;
            emit speechStarted();
        }
    } else {
        if (!m_active) {
            m_speechAccumMs = 0;
            // 只有在安静时更新噪声底，避免把人声算进去
            m_noiseFloor = m_noiseFloor * 0.95 + rms * 0.05;
            m_noiseFloor = qBound(0.0005, m_noiseFloor, 0.05);
        } else {
            m_silenceAccumMs += durMs;
            if (m_silenceAccumMs >= m_silenceMs) {
                m_active = false;
                m_speechAccumMs = 0;
                m_silenceAccumMs = 0;
                emit speechEnded();
            }
        }
    }
}
