#pragma once

#include <QImage>
#include <QSize>
#include <QString>

namespace pv {

// Grabs a single frame from a video container through Media Foundation.
// Used to build grid thumbnails without instantiating a player in the UI.
QImage decodeVideoFrame(const QString &path, const QSize &maxSize, QSize *fullSize = nullptr,
                        qint64 positionMs = 1500);

// Reads the frame size of the first video stream without decoding, with the
// stream rotation applied. Returns an invalid size on failure.
QSize probeVideoSize(const QString &path);

// Reads the frame size and the duration (milliseconds, 0 when unknown) in one
// pass. Either pointer may be null.
void probeVideo(const QString &path, QSize *size, qint64 *durationMs);

// Duration in milliseconds, or 0 when the container cannot report it.
qint64 probeVideoDurationMs(const QString &path);

} // namespace pv
