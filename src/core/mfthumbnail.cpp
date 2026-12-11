#include "mfthumbnail.h"

#include <QColor>
#include <cstring>
#include <QPainter>

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace pv {

namespace {

class MfRuntime
{
public:
    MfRuntime() : m_comOk(false), m_mfOk(false)
    {
        const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        m_comOk = SUCCEEDED(comHr);
        m_mfOk = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    }
    ~MfRuntime()
    {
        if (m_mfOk)
            MFShutdown();
        if (m_comOk)
            CoUninitialize();
    }
    bool ok() const { return m_mfOk; }

private:
    bool m_comOk;
    bool m_mfOk;
};

QSize fallbackSize(const QSize &maxSize)
{
    return maxSize.isValid() ? maxSize : QSize(256, 256);
}

QImage placeholderFrame(const QSize &size)
{
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    image.fill(QColor(30, 30, 32));
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    const int side = qMin(size.width(), size.height());
    QPolygonF triangle;
    const qreal cx = size.width() / 2.0;
    const qreal cy = size.height() / 2.0;
    const qreal r = side * 0.18;
    triangle << QPointF(cx - r * 0.7, cy - r)
             << QPointF(cx - r * 0.7, cy + r)
             << QPointF(cx + r, cy);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(235, 235, 240));
    painter.drawPolygon(triangle);
    painter.end();
    return image;
}

} // namespace

QImage decodeVideoFrame(const QString &path, const QSize &maxSize, QSize *fullSize,
                        qint64 positionMs)
{
    MfRuntime runtime;
    if (!runtime.ok())
        return placeholderFrame(fallbackSize(maxSize));

    ComPtr<IMFAttributes> attributes;
    if (FAILED(MFCreateAttributes(&attributes, 2)))
        return placeholderFrame(fallbackSize(maxSize));

    attributes->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
    attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);

    ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(reinterpret_cast<LPCWSTR>(path.utf16()),
                                           attributes.Get(), &reader))) {
        return placeholderFrame(fallbackSize(maxSize));
    }

    reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (FAILED(reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE)))
        return placeholderFrame(fallbackSize(maxSize));

    QSize nativeSize;
    ComPtr<IMFMediaType> nativeType;
    if (SUCCEEDED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0,
                                             &nativeType))) {
        UINT32 w = 0;
        UINT32 h = 0;
        if (SUCCEEDED(MFGetAttributeSize(nativeType.Get(), MF_MT_FRAME_SIZE, &w, &h))
            && w > 0 && h > 0) {
            nativeSize = QSize(static_cast<int>(w), static_cast<int>(h));
        }
    }
    if (fullSize)
        *fullSize = nativeSize;

    QSize target = nativeSize;
    if (maxSize.isValid()) {
        target = nativeSize.isValid()
            ? nativeSize.scaled(maxSize, Qt::KeepAspectRatio)
            : maxSize;
    }

    ComPtr<IMFMediaType> outputType;
    if (FAILED(MFCreateMediaType(&outputType)))
        return placeholderFrame(fallbackSize(maxSize));
    outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    outputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (target.isValid())
        MFSetAttributeSize(outputType.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(target.width()),
                           static_cast<UINT32>(target.height()));

    if (FAILED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr,
                                           outputType.Get()))) {
        // Some decoders refuse to scale: retry with the native frame size.
        outputType->DeleteItem(MF_MT_FRAME_SIZE);
        if (FAILED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr,
                                               outputType.Get()))) {
            return placeholderFrame(fallbackSize(maxSize));
        }
    }

    if (positionMs > 0) {
        PROPVARIANT position;
        PropVariantInit(&position);
        position.vt = VT_I8;
        position.hVal.QuadPart = positionMs * 10000;
        reader->SetCurrentPosition(GUID_NULL, position);
        PropVariantClear(&position);
    }

    QImage frame;
    for (int attempt = 0; attempt < 400 && frame.isNull(); ++attempt) {
        DWORD streamIndex = 0;
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;
        const HRESULT hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0,
                                              &streamIndex, &flags, &timestamp, &sample);
        if (FAILED(hr))
            break;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
            break;
        if (!sample)
            continue;

        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || !buffer)
            continue;

        BYTE *data = nullptr;
        DWORD maxLength = 0;
        DWORD currentLength = 0;
        if (FAILED(buffer->Lock(&data, &maxLength, &currentLength)) || !data)
            continue;

        ComPtr<IMFMediaType> currentType;
        UINT32 width = 0;
        UINT32 height = 0;
        if (SUCCEEDED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                                                  &currentType))
            && currentType) {
            MFGetAttributeSize(currentType.Get(), MF_MT_FRAME_SIZE, &width, &height);
        }

        if (width == 0 || height == 0) {
            buffer->Unlock();
            continue;
        }

        int stride = static_cast<int>(width) * 4;
        UINT32 declaredStride = 0;
        if (currentType
            && SUCCEEDED(currentType->GetUINT32(MF_MT_DEFAULT_STRIDE, &declaredStride))
            && declaredStride != 0) {
            stride = static_cast<int>(declaredStride);
        }

        frame = QImage(static_cast<int>(width), static_cast<int>(height),
                       QImage::Format_RGB32);
        const bool bottomUp = stride < 0;
        const int absoluteStride = qAbs(stride);
        const int bytesToCopy = qMin(static_cast<int>(width) * 4, absoluteStride);

        for (UINT32 row = 0; row < height; ++row) {
            const BYTE *sourceRow = data + static_cast<qsizetype>(row) * absoluteStride;
            const int destRow = bottomUp ? static_cast<int>(height - 1 - row) : static_cast<int>(row);
            memcpy(frame.scanLine(destRow), sourceRow, static_cast<size_t>(bytesToCopy));
        }

        buffer->Unlock();
    }

    if (frame.isNull())
        return placeholderFrame(fallbackSize(maxSize));

    if (maxSize.isValid()
        && (frame.width() > maxSize.width() || frame.height() > maxSize.height())) {
        frame = frame.scaled(maxSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    return frame;
}

QSize probeVideoSize(const QString &path)
{
    QSize size;
    probeVideo(path, &size, nullptr);
    return size;
}

void probeVideo(const QString &path, QSize *size, qint64 *durationMs)
{
    if (size)
        *size = {};
    if (durationMs)
        *durationMs = 0;

    MfRuntime runtime;
    if (!runtime.ok())
        return;

    ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(reinterpret_cast<LPCWSTR>(path.utf16()), nullptr,
                                           &reader))
        || !reader) {
        return;
    }

    if (durationMs) {
        PROPVARIANT duration;
        PropVariantInit(&duration);
        if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE,
                                                       MF_PD_DURATION, &duration))
            && duration.vt == VT_UI8) {
            // 100-nanosecond units.
            *durationMs = qint64(duration.uhVal.QuadPart / 10000);
        }
        PropVariantClear(&duration);
    }

    if (!size)
        return;

    ComPtr<IMFMediaType> type;
    if (FAILED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &type)))
        return;

    UINT32 w = 0;
    UINT32 h = 0;
    if (FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &w, &h)) || w == 0 || h == 0)
        return;

    QSize result(static_cast<int>(w), static_cast<int>(h));
    UINT32 parNum = 1;
    UINT32 parDen = 1;
    if (SUCCEEDED(MFGetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, &parNum, &parDen))
        && parNum > 0 && parDen > 0 && parNum != parDen) {
        result.setWidth(qMax(1, int(qint64(result.width()) * parNum / parDen)));
    }
    UINT32 rotation = 0;
    if (SUCCEEDED(type->GetUINT32(MF_MT_VIDEO_ROTATION, &rotation))
        && (rotation == 90 || rotation == 270)) {
        result.transpose();
    }
    *size = result;
}

qint64 probeVideoDurationMs(const QString &path)
{
    qint64 duration = 0;
    probeVideo(path, nullptr, &duration);
    return duration;
}

} // namespace pv
