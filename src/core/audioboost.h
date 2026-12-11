#pragma once

#include <QAudioFormat>
#include <QObject>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

class QAudioBuffer;
class QAudioSink;
class QAudioBufferOutput;
class QIODevice;
class QMediaDevices;
class QMediaPlayer;

namespace pv {

// Software volume boost for video playback above 100%.
//
// QAudioOutput clamps its volume to 1.0, which is exactly the system volume, so
// anything louder has to be done on the decoded samples. The media player keeps
// its own audio sink running at volume 0 (that sink paces decoding and keeps
// audio and video in sync) while QAudioBufferOutput hands us the decoded PCM.
// We apply the gain, clip, and render it through a second QAudioSink on the
// same device, which is clocked by the same hardware and therefore stays in
// sync with the player's own stream.
class AudioBoostOutput : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    // The media player whose audio should be boosted.
    Q_PROPERTY(QObject *player READ player WRITE setPlayer NOTIFY playerChanged)
    // Linear gain; 1.0 leaves the signal untouched.
    Q_PROPERTY(qreal gain READ gain WRITE setGain NOTIFY gainChanged)
    // Boost only while the player actually needs it (>100% and not muted).
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    // False once a boost sink could not be started, so callers can fall back to
    // the player's own audio output instead of ending up silent.
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    // PCM bytes handed to the boost sink; 0 means nothing is being rendered.
    Q_PROPERTY(qint64 renderedBytes READ renderedBytes NOTIFY renderedBytesChanged)

public:
    explicit AudioBoostOutput(QObject *parent = nullptr);
    ~AudioBoostOutput() override;

    QObject *player() const;
    void setPlayer(QObject *player);

    qreal gain() const;
    void setGain(qreal gain);

    bool active() const;
    void setActive(bool active);

    bool available() const;
    qint64 renderedBytes() const;

    // Applies gain to one decoded buffer, clipping to the sample format range.
    // Returns the PCM bytes to render, or an empty array for formats that we
    // cannot amplify.
    static QByteArray amplify(const QAudioBuffer &buffer, qreal gain);

signals:
    void playerChanged();
    void gainChanged();
    void activeChanged();
    void availableChanged();
    void renderedBytesChanged();

private:
    void handleBuffer(const QAudioBuffer &buffer);
    bool startSink(const QAudioFormat &format);
    void stopSink();
    void flushQueue();
    void armWatchdog();
    void setAvailable(bool available);

    QMediaPlayer *m_player = nullptr;
    QMediaDevices *m_devices = nullptr;
    QAudioBufferOutput *m_bufferOutput = nullptr;
    QAudioSink *m_sink = nullptr;
    QIODevice *m_sinkDevice = nullptr;
    QAudioFormat m_format;
    QByteArray m_queue;
    QTimer m_flushTimer;
    QTimer m_watchdog;
    qreal m_gain = 1.0;
    bool m_active = false;
    bool m_available = true;
    qint64 m_renderedBytes = 0;
};

} // namespace pv
