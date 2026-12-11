#include "audioboost.h"

#include <QAudioBuffer>
#include <QAudioBufferOutput>
#include <QAudioDevice>
#include <QAudioSink>
#include <QMediaDevices>
#include <QMediaPlayer>
#include <QtMath>

namespace pv {

namespace {
// Length of the second sink's ring buffer. Short enough that the boosted
// stream stays in sync with the picture, long enough to ride out the bursty
// delivery of decoded buffers.
constexpr qint64 kSinkBufferMs = 100;
constexpr qint64 kMaxQueuedMs = 400;
} // namespace

AudioBoostOutput::AudioBoostOutput(QObject *parent)
    : QObject(parent)
{
    m_flushTimer.setTimerType(Qt::PreciseTimer);
    m_flushTimer.setInterval(5);
    connect(&m_flushTimer, &QTimer::timeout, this, &AudioBoostOutput::flushQueue);
    // If no decoded audio shows up shortly after playback starts, the boost
    // cannot work for this stream; report it so the caller plays normally
    // instead of ending up silent.
    m_watchdog.setSingleShot(true);
    m_watchdog.setInterval(700);
    connect(&m_watchdog, &QTimer::timeout, this, [this] {
        if (m_active)
            setAvailable(false);
    });
    // A device change may make boosting possible again after a failure.
    m_devices = new QMediaDevices(this);
    connect(m_devices, &QMediaDevices::audioOutputsChanged, this,
            [this] { setAvailable(true); });
}

AudioBoostOutput::~AudioBoostOutput()
{
    stopSink();
    if (m_player)
        m_player->setAudioBufferOutput(nullptr);
}

QObject *AudioBoostOutput::player() const
{
    return m_player;
}

void AudioBoostOutput::setPlayer(QObject *player)
{
    auto *mediaPlayer = qobject_cast<QMediaPlayer *>(player);
    if (m_player == mediaPlayer)
        return;
    if (m_player)
        m_player->setAudioBufferOutput(nullptr);
    delete m_bufferOutput;
    m_bufferOutput = nullptr;
    m_player = mediaPlayer;
    stopSink();
    setAvailable(true);
    if (m_player) {
        m_bufferOutput = new QAudioBufferOutput(this);
        connect(m_bufferOutput, &QAudioBufferOutput::audioBufferReceived, this,
                &AudioBoostOutput::handleBuffer);
        m_player->setAudioBufferOutput(m_bufferOutput);
        // Every new stream gets a fresh chance to boost.
        connect(m_player, &QMediaPlayer::sourceChanged, this, [this] { setAvailable(true); });
        connect(m_player, &QMediaPlayer::playbackStateChanged, this,
                [this](QMediaPlayer::PlaybackState state) {
                    if (state == QMediaPlayer::PlayingState && m_active) {
                        setAvailable(true);
                        armWatchdog();
                    } else {
                        m_watchdog.stop();
                    }
                });
    }
    emit playerChanged();
}

qreal AudioBoostOutput::gain() const
{
    return m_gain;
}

void AudioBoostOutput::setGain(qreal gain)
{
    gain = qBound(1.0, gain, 4.0);
    if (qFuzzyCompare(m_gain, gain))
        return;
    m_gain = gain;
    emit gainChanged();
}

bool AudioBoostOutput::active() const
{
    return m_active;
}

void AudioBoostOutput::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    if (!active) {
        m_watchdog.stop();
        stopSink();
    } else {
        setAvailable(true);
        armWatchdog();
    }
    emit activeChanged();
}

bool AudioBoostOutput::available() const
{
    return m_available;
}

qint64 AudioBoostOutput::renderedBytes() const
{
    return m_renderedBytes;
}

void AudioBoostOutput::setAvailable(bool available)
{
    if (m_available == available)
        return;
    m_available = available;
    emit availableChanged();
}

QByteArray AudioBoostOutput::amplify(const QAudioBuffer &buffer, qreal gain)
{
    const QAudioFormat format = buffer.format();
    const qsizetype samples = buffer.frameCount() * format.channelCount();
    if (samples <= 0)
        return {};

    if (format.sampleFormat() == QAudioFormat::Float) {
        QByteArray out(int(samples * qsizetype(sizeof(float))), Qt::Uninitialized);
        const float *source = buffer.constData<float>();
        auto *target = reinterpret_cast<float *>(out.data());
        for (qsizetype i = 0; i < samples; ++i)
            target[i] = float(qBound(-1.0, double(source[i]) * gain, 1.0));
        return out;
    }
    if (format.sampleFormat() == QAudioFormat::Int16) {
        QByteArray out(int(samples * qsizetype(sizeof(qint16))), Qt::Uninitialized);
        const qint16 *source = buffer.constData<qint16>();
        auto *target = reinterpret_cast<qint16 *>(out.data());
        for (qsizetype i = 0; i < samples; ++i)
            target[i] = qint16(qBound(-32768.0, double(source[i]) * gain, 32767.0));
        return out;
    }
    return {};
}

void AudioBoostOutput::handleBuffer(const QAudioBuffer &buffer)
{
    if (!m_active || m_gain <= 1.0 || !m_available || buffer.byteCount() == 0)
        return;
    m_watchdog.stop();
    if (!m_sink || buffer.format() != m_format) {
        if (!startSink(buffer.format()))
            return;
    }
    m_queue.append(amplify(buffer, m_gain));
    const qint64 maxQueue = m_format.bytesForDuration(kMaxQueuedMs * 1000);
    if (maxQueue > 0 && m_queue.size() > maxQueue)
        m_queue.remove(0, int(m_queue.size() - maxQueue));
    flushQueue();
}

void AudioBoostOutput::armWatchdog()
{
    if (m_player && m_player->playbackState() == QMediaPlayer::PlayingState)
        m_watchdog.start();
}

bool AudioBoostOutput::startSink(const QAudioFormat &format)
{
    stopSink();
    const QAudioDevice device = QMediaDevices::defaultAudioOutput();
    if (device.isNull()) {
        setAvailable(false);
        return false;
    }
    m_sink = new QAudioSink(device, format, this);
    const qint64 bufferBytes = format.bytesForDuration(kSinkBufferMs * 1000);
    if (bufferBytes > 0)
        m_sink->setBufferSize(int(bufferBytes));
    m_sinkDevice = m_sink->start();
    if (!m_sinkDevice || m_sink->error() != QAudio::NoError) {
        stopSink();
        setAvailable(false);
        return false;
    }
    m_format = format;
    m_flushTimer.start();
    return true;
}

void AudioBoostOutput::stopSink()
{
    m_flushTimer.stop();
    m_queue.clear();
    m_sinkDevice = nullptr;
    if (m_sink) {
        m_sink->stop();
        m_sink->deleteLater();
        m_sink = nullptr;
    }
    m_format = QAudioFormat();
}

void AudioBoostOutput::flushQueue()
{
    if (!m_sink || !m_sinkDevice || m_queue.isEmpty())
        return;
    if (m_sink->error() != QAudio::NoError) {
        // The device went away (unplugged headphones, format change, ...): fall
        // back to the player's own output rather than staying silent.
        stopSink();
        setAvailable(false);
        return;
    }
    const qint64 written = m_sinkDevice->write(m_queue);
    if (written > 0) {
        m_queue.remove(0, int(written));
        m_renderedBytes += written;
        emit renderedBytesChanged();
    }
}

} // namespace pv
