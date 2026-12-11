#include "wicdecoder.h"

#include <QTransform>

#include <wincodec.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace pv {

namespace {

class ComInit
{
public:
    ComInit() : m_ok(false)
    {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        m_ok = SUCCEEDED(hr);
    }
    ~ComInit()
    {
        if (m_ok)
            CoUninitialize();
    }

private:
    bool m_ok;
};

QTransform transformForOrientation(int orientation)
{
    QTransform t;
    switch (orientation) {
    case 2: t.scale(-1, 1); break;
    case 3: t.rotate(180); break;
    case 4: t.scale(1, -1); break;
    case 5: t.rotate(90); t.scale(-1, 1); break;
    case 6: t.rotate(90); break;
    case 7: t.rotate(270); t.scale(-1, 1); break;
    case 8: t.rotate(270); break;
    default: break;
    }
    return t;
}

int readOrientation(IWICBitmapFrameDecode *frame)
{
    ComPtr<IWICMetadataQueryReader> reader;
    if (FAILED(frame->GetMetadataQueryReader(&reader)) || !reader)
        return 1;

    static const wchar_t *paths[] = {
        L"/app1/ifd/{ushort=274}",
        L"/ifd/{ushort=274}",
        L"/{ushort=274}"
    };

    for (const wchar_t *path : paths) {
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(reader->GetMetadataByName(path, &value))) {
            int orientation = 1;
            if (value.vt == VT_UI2)
                orientation = value.uiVal;
            else if (value.vt == VT_UI4)
                orientation = static_cast<int>(value.ulVal);
            PropVariantClear(&value);
            if (orientation >= 1 && orientation <= 8)
                return orientation;
        } else {
            PropVariantClear(&value);
        }
    }
    return 1;
}

} // namespace

WicDecodeResult decodeWithWic(const QString &path, const QSize &maxSize)
{
    WicDecodeResult result;

    ComInit comInit;

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory)))
        || !factory) {
        return result;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(
            reinterpret_cast<LPCWSTR>(path.utf16()), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnDemand, &decoder))
        || !decoder) {
        return result;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame)
        return result;

    UINT width = 0;
    UINT height = 0;
    if (FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0)
        return result;

    result.fullSize = QSize(static_cast<int>(width), static_cast<int>(height));

    QSize target(width, height);
    if (maxSize.isValid() && (width > maxSize.width() || height > maxSize.height()))
        target = result.fullSize.scaled(maxSize, Qt::KeepAspectRatio);

    ComPtr<IWICBitmapSource> source = frame;
    if (target != result.fullSize) {
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(factory->CreateBitmapScaler(&scaler))
            && SUCCEEDED(scaler->Initialize(frame.Get(), static_cast<UINT>(target.width()),
                                            static_cast<UINT>(target.height()),
                                            WICBitmapInterpolationModeFant))) {
            source = scaler;
        }
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter))
        || FAILED(converter->Initialize(source.Get(), GUID_WICPixelFormat32bppPBGRA,
                                        WICBitmapDitherTypeNone, nullptr, 0.0,
                                        WICBitmapPaletteTypeCustom))) {
        return result;
    }

    const int outWidth = target.width();
    const int outHeight = target.height();
    QImage image(outWidth, outHeight, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull())
        return result;

    const UINT stride = static_cast<UINT>(outWidth * 4);
    const HRESULT hr = converter->CopyPixels(nullptr, stride, stride * outHeight, image.bits());
    if (FAILED(hr))
        return result;

    const int orientation = readOrientation(frame.Get());
    if (orientation != 1) {
        const QTransform transform = transformForOrientation(orientation);
        if (!transform.isIdentity())
            image = image.transformed(transform, Qt::SmoothTransformation);
        if (orientation >= 5)
            result.fullSize.transpose();
    }

    result.image = image;
    return result;
}

QSize probeSizeWithWic(const QString &path)
{
    ComInit comInit;

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory)))
        || !factory) {
        return {};
    }

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(
            reinterpret_cast<LPCWSTR>(path.utf16()), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnDemand, &decoder))
        || !decoder) {
        return {};
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame)
        return {};

    UINT width = 0;
    UINT height = 0;
    if (FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0)
        return {};

    QSize size(static_cast<int>(width), static_cast<int>(height));
    if (readOrientation(frame.Get()) >= 5)
        size.transpose();
    return size;
}

} // namespace pv
