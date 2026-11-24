#include "image.h"

#include <cmath>
#include <filesystem>

#define WIN32_LEAN_AND_MEAN
#include <wincodec.h>
#include <windows.h>

#include "toolkit.h"

namespace tk {

namespace {

IWICImagingFactory* factory() {
    static IWICImagingFactory* f = nullptr;
    if (!f) {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))))
            fail("cannot start Windows Imaging Component");
    }
    return f;
}

template <class T> struct Com {
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T** operator&() { return &p; }
    T* operator->() { return p; }
    operator T*() { return p; }
};

std::wstring wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

bool decode(IWICBitmapDecoder* dec, Image& out) {
    Com<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame))) return false;
    UINT w = 0, h = 0;
    frame->GetSize(&w, &h);
    Com<IWICFormatConverter> conv;
    if (FAILED(factory()->CreateFormatConverter(&conv))) return false;
    if (FAILED(conv->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return false;
    out.w = (int)w;
    out.h = (int)h;
    out.px.resize((size_t)w * h * 4);
    return SUCCEEDED(conv->CopyPixels(nullptr, w * 4, (UINT)out.px.size(), out.px.data()));
}

}  // namespace

Image loadImage(const std::string& path, bool optional) {
    Image img;
    Com<IWICBitmapDecoder> dec;
    if (FAILED(factory()->CreateDecoderFromFilename(wide(path).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) ||
        !decode(dec, img)) {
        if (optional) return Image{};
        fail("cannot read image %s", path.c_str());
    }
    return img;
}

bool imageReadable(const std::string& path) { return !loadImage(path, true).empty(); }

Image loadImageMemory(const void* data, size_t size, const char* what) {
    Image img;
    Com<IWICStream> stream;
    Com<IWICBitmapDecoder> dec;
    if (FAILED(factory()->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory((BYTE*)data, (DWORD)size)) ||
        FAILED(factory()->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &dec)) || !decode(dec, img))
        fail("cannot decode %s", what);
    return img;
}

void savePng(const std::string& path, const Image& img, int channels) {
    std::filesystem::path p = u8path(path);
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path());
    Com<IWICStream> stream;
    Com<IWICBitmapEncoder> enc;
    Com<IWICBitmapFrameEncode> frame;
    Com<IPropertyBag2> props;
    if (FAILED(factory()->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(wide(path).c_str(), GENERIC_WRITE)) ||
        FAILED(factory()->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) || FAILED(enc->Initialize(stream, WICBitmapEncoderNoCache)) ||
        FAILED(enc->CreateNewFrame(&frame, &props)) || FAILED(frame->Initialize(props)))
        fail("cannot write %s", path.c_str());
    frame->SetSize((UINT)img.w, (UINT)img.h);
    const WICPixelFormatGUID want = channels == 3 ? GUID_WICPixelFormat24bppRGB : GUID_WICPixelFormat32bppRGBA;
    WICPixelFormatGUID fmt = want;
    frame->SetPixelFormat(&fmt);  // the encoder may pick its own order (BGR / BGRA)
    const bool bgr = fmt == GUID_WICPixelFormat24bppBGR || fmt == GUID_WICPixelFormat32bppBGRA;
    if (!bgr && fmt != want) fail("PNG encoder refused the pixel format for %s", path.c_str());
    const int ch = channels == 3 ? 3 : 4;
    std::vector<uint8_t> rows((size_t)img.w * img.h * ch);
    for (size_t i = 0, n = (size_t)img.w * img.h; i < n; ++i) {
        const uint8_t* p = &img.px[i * 4];
        uint8_t* o = &rows[i * ch];
        o[0] = bgr ? p[2] : p[0];
        o[1] = p[1];
        o[2] = bgr ? p[0] : p[2];
        if (ch == 4) o[3] = p[3];
    }
    const uint8_t* src = rows.data();
    const UINT stride = (UINT)img.w * ch;
    if (FAILED(frame->WritePixels((UINT)img.h, stride, stride * (UINT)img.h, (BYTE*)src)) || FAILED(frame->Commit()) || FAILED(enc->Commit()))
        fail("cannot encode %s", path.c_str());
}

// One axis of the box filter exactly as Blender scales a byte image down (its scaledownx / scaledowny): a running
// float sum with a step of (size - 0.01) / new size, rounded back to bytes after each axis; columns run bottom up
// (Blender's rows start at the bottom of the image).
static Image boxAxis(const Image& src, int n, bool alongX) {
    const int len = alongX ? src.w : src.h;
    if (n >= len) return src;
    Image out;
    out.w = alongX ? n : src.w;
    out.h = alongX ? src.h : n;
    out.px.resize((size_t)out.w * out.h * 4);
    const float add = ((float)len - 0.01f) / (float)n, inv = 1.0f / add;
    const int lines = alongX ? src.h : src.w;
    for (int l = 0; l < lines; ++l) {
        // Texel k along the line (bottom up for columns).
        auto in = [&](int k) { k = std::min(k, len - 1); return alongX ? src.at(k, l) : src.at(l, src.h - 1 - k); };
        auto outp = [&](int k) { return alongX ? out.at(k, l) : out.at(l, out.h - 1 - k); };
        float val[4] = {0, 0, 0, 0}, nval[4];
        float sample = 0.0f;
        int p = 0;
        for (int x = 0; x < n; ++x) {
            for (int c = 0; c < 4; ++c) nval[c] = -val[c] * sample;
            sample += add;
            while (sample >= 1.0f) {
                sample -= 1.0f;
                const uint8_t* q = in(p++);
                for (int c = 0; c < 4; ++c) nval[c] += q[c];
            }
            const uint8_t* q = in(p++);
            for (int c = 0; c < 4; ++c) {
                val[c] = q[c];
                nval[c] += sample * val[c];
            }
            uint8_t* o = outp(x);
            for (int c = 0; c < 4; ++c) o[c] = (uint8_t)std::clamp((int)std::floor(nval[c] * inv + 0.5f), 0, 255);
            sample -= 1.0f;
        }
    }
    return out;
}

Image resizeBox(const Image& src, int w, int h) {
    if (w == src.w && h == src.h) return src;
    if (w <= src.w && h <= src.h) return boxAxis(boxAxis(src, w, true), h, false);
    // Enlarging (not needed by the tools so far): area-weighted sampling.
    Image out;
    out.w = w;
    out.h = h;
    out.px.resize((size_t)w * h * 4);
    const double sx = (double)src.w / w, sy = (double)src.h / h;
    for (int y = 0; y < h; ++y) {
        const double y0 = y * sy, y1 = (y + 1) * sy;
        for (int x = 0; x < w; ++x) {
            const double x0 = x * sx, x1 = (x + 1) * sx;
            double sum[4] = {0, 0, 0, 0}, area = 0;
            for (int yy = (int)std::floor(y0); yy < (int)std::ceil(y1) && yy < src.h; ++yy) {
                const double wy = std::min(y1, yy + 1.0) - std::max(y0, (double)yy);
                if (wy <= 0) continue;
                for (int xx = (int)std::floor(x0); xx < (int)std::ceil(x1) && xx < src.w; ++xx) {
                    const double wx = std::min(x1, xx + 1.0) - std::max(x0, (double)xx);
                    if (wx <= 0) continue;
                    const uint8_t* p = src.at(xx, yy);
                    for (int c = 0; c < 4; ++c) sum[c] += p[c] * wx * wy;
                    area += wx * wy;
                }
            }
            uint8_t* o = out.at(x, y);
            for (int c = 0; c < 4; ++c) o[c] = (uint8_t)std::clamp((int)std::lround(sum[c] / std::max(area, 1e-12)), 0, 255);
        }
    }
    return out;
}

Image resizeNearest(const Image& src, int w, int h) {
    if (w == src.w && h == src.h) return src;
    Image out;
    out.w = w;
    out.h = h;
    out.px.resize((size_t)w * h * 4);
    for (int y = 0; y < h; ++y) {
        const int yy = (int)((long long)y * src.h / h);
        for (int x = 0; x < w; ++x) {
            const int xx = (int)((long long)x * src.w / w);
            std::memcpy(out.at(x, y), src.at(xx, yy), 4);
        }
    }
    return out;
}

}  // namespace tk
