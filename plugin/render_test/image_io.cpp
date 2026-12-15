#include "image_io.hpp"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cstdio>
#include <utility>
#include <vector>

namespace scene3d::render_test {

namespace {

using Microsoft::WRL::ComPtr;

std::wstring hr_text(const wchar_t* what, HRESULT hr) {
    wchar_t buf[96];
    std::swprintf(buf, std::size(buf), L"%ls (0x%08lX)", what, static_cast<unsigned long>(hr));
    return buf;
}

ComPtr<IWICImagingFactory> factory(std::wstring& error) {
    ComPtr<IWICImagingFactory> f;
    const HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    if (FAILED(hr)) error = hr_text(L"WIC を作れません", hr);
    return f;
}

}  // namespace

bool read_png(const std::wstring& path, Image& out, std::wstring& error) {
    const ComPtr<IWICImagingFactory> f = factory(error);
    if (!f) return false;
    ComPtr<IWICBitmapDecoder> decoder;
    HRESULT hr = f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr)) {
        error = hr_text(L"読めません", hr);
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, &frame);
    ComPtr<IWICFormatConverter> conv;
    if (SUCCEEDED(hr)) hr = f->CreateFormatConverter(&conv);
    // PNG の符号器・復号器が必ず扱える 24bppBGR (B, G, R の並び) で読み、RGB に並べ替える
    if (SUCCEEDED(hr)) {
        hr = conv->Initialize(frame.Get(), GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0.0,
                              WICBitmapPaletteTypeCustom);
    }
    UINT w = 0, h = 0;
    if (SUCCEEDED(hr)) hr = conv->GetSize(&w, &h);
    if (FAILED(hr)) {
        error = hr_text(L"画像を変換できません", hr);
        return false;
    }
    out.width = static_cast<int>(w);
    out.height = static_cast<int>(h);
    out.rgb.assign(static_cast<std::size_t>(w) * h * 3, 0);
    hr = conv->CopyPixels(nullptr, w * 3, static_cast<UINT>(out.rgb.size()), out.rgb.data());
    if (FAILED(hr)) {
        error = hr_text(L"画素を読めません", hr);
        return false;
    }
    for (std::size_t i = 0; i + 2 < out.rgb.size(); i += 3) std::swap(out.rgb[i], out.rgb[i + 2]);
    return true;
}

bool write_png(const std::wstring& path, const Image& image, std::wstring& error) {
    const ComPtr<IWICImagingFactory> f = factory(error);
    if (!f) return false;
    ComPtr<IWICStream> stream;
    HRESULT hr = f->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    ComPtr<IWICBitmapEncoder> encoder;
    if (SUCCEEDED(hr)) hr = f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    ComPtr<IWICBitmapFrameEncode> frame;
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, nullptr);
    if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
    if (SUCCEEDED(hr)) hr = frame->SetSize(static_cast<UINT>(image.width), static_cast<UINT>(image.height));
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
    if (SUCCEEDED(hr) && format != GUID_WICPixelFormat24bppBGR) {
        error = L"PNG の画素形式が 24 ビットになりません";
        return false;
    }
    std::vector<BYTE> bgr(image.rgb.begin(), image.rgb.end());
    for (std::size_t i = 0; i + 2 < bgr.size(); i += 3) std::swap(bgr[i], bgr[i + 2]);
    if (SUCCEEDED(hr)) {
        hr = frame->WritePixels(static_cast<UINT>(image.height), static_cast<UINT>(image.width) * 3,
                                static_cast<UINT>(bgr.size()), bgr.data());
    }
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    if (FAILED(hr)) {
        error = hr_text(L"書けません", hr);
        return false;
    }
    return true;
}

}  // namespace scene3d::render_test
