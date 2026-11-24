// texbuild: turns the CC0 photo-scanned source textures in textures/source (from Poly Haven, see
// textures/CREDITS.txt) into the game's block-compressed material textures in textures/.
//
//   tools\build_textures.bat            (compiles this file and runs it from the project folder)
//   texbuild <sourceDir> <outDir> [--preview <dir>]
//
// Every material becomes three DDS files:
//   <name>_albedo.dds  BC1  colour as stored in the source (sRGB-like gamma); mips are filtered in linear light
//   <name>_normal.dds  BC5  tangent-space normal X/Y, DirectX convention (+Y points down the texture); Z is
//                           rebuilt in the shader
//   <name>_rao.dds     BC5  R = roughness, G = ambient occlusion (half resolution). The roughness mips also carry
//                           the normal variation that the normal mips average away, so distant bumpy surfaces turn
//                           rougher instead of sparkling.
// Two materials are assembled rather than copied: the crate face (a frame, horizontal boards and a diagonal brace
// cut from the plank scan, with bevels, contact shadowing and nails) and the ribbed door panel (the painted metal
// scan with pressed vertical ribs).
#include <windows.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace {

// ---------------------------------------------------------------------------------------------
// Images
// ---------------------------------------------------------------------------------------------

struct Img {
    int w = 0, h = 0, c = 4;
    std::vector<float> px;
    Img() = default;
    Img(int w_, int h_, int c_) : w(w_), h(h_), c(c_), px(static_cast<size_t>(w_) * h_ * c_, 0.0f) {}
    float* at(int x, int y) { return &px[(static_cast<size_t>(y) * w + x) * c]; }
    const float* at(int x, int y) const { return &px[(static_cast<size_t>(y) * w + x) * c]; }
};

IWICImagingFactory* gWic = nullptr;

void parallelFor(int n, const std::function<void(int)>& fn) {
    unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    std::atomic<int> next{0};
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < hw; ++t)
        pool.emplace_back([&] {
            for (int i = next++; i < n; i = next++) fn(i);
        });
    for (auto& t : pool) t.join();
}

bool loadImage(const std::wstring& path, Img& out) {
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    bool ok = false;
    if (SUCCEEDED(gWic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(gWic->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        UINT w = 0, h = 0;
        conv->GetSize(&w, &h);
        std::vector<uint8_t> raw(static_cast<size_t>(w) * h * 4);
        if (w > 0 && h > 0 && SUCCEEDED(conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(raw.size()), raw.data()))) {
            out = Img(static_cast<int>(w), static_cast<int>(h), 4);
            for (size_t i = 0; i < raw.size(); ++i) out.px[i] = raw[i] / 255.0f;
            ok = true;
        }
    }
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (dec) dec->Release();
    return ok;
}

bool savePng(const std::wstring& path, const Img& img) {
    std::vector<uint8_t> raw(static_cast<size_t>(img.w) * img.h * 4);
    for (int y = 0; y < img.h; ++y)
        for (int x = 0; x < img.w; ++x) {
            const float* p = img.at(x, y);
            uint8_t* q = &raw[(static_cast<size_t>(y) * img.w + x) * 4];
            for (int k = 0; k < 4; ++k) {
                int src = k == 3 ? 3 : 2 - k; // BGRA byte order
                float v = src < img.c ? p[src] : (src == 3 ? 1.0f : p[0]);
                q[k] = static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
            }
        }
    IWICStream* stream = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    bool ok = false;
    if (SUCCEEDED(gWic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(gWic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) && SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
        SUCCEEDED(frame->SetSize(img.w, img.h))) {
        WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
        if (SUCCEEDED(frame->SetPixelFormat(&fmt)) && fmt == GUID_WICPixelFormat32bppBGRA &&
            SUCCEEDED(frame->WritePixels(img.h, img.w * 4, static_cast<UINT>(raw.size()), raw.data())) && SUCCEEDED(frame->Commit()) &&
            SUCCEEDED(enc->Commit()))
            ok = true;
    }
    if (frame) frame->Release();
    if (enc) enc->Release();
    if (stream) stream->Release();
    return ok;
}

float toLin(float v) { return std::pow(std::max(v, 0.0f), 2.2f); }
float toGam(float v) { return std::pow(std::max(v, 0.0f), 1.0f / 2.2f); }
float smoothstep(float a, float b, float x) {
    float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

Img downsample2(const Img& s) {
    Img d(std::max(1, s.w / 2), std::max(1, s.h / 2), s.c);
    parallelFor(d.h, [&](int y) {
        for (int x = 0; x < d.w; ++x) {
            float* o = d.at(x, y);
            for (int k = 0; k < s.c; ++k) {
                int x0 = std::min(2 * x, s.w - 1), x1 = std::min(2 * x + 1, s.w - 1);
                int y0 = std::min(2 * y, s.h - 1), y1 = std::min(2 * y + 1, s.h - 1);
                o[k] = 0.25f * (s.at(x0, y0)[k] + s.at(x1, y0)[k] + s.at(x0, y1)[k] + s.at(x1, y1)[k]);
            }
        }
    });
    return d;
}

// Bilinear sample with wrap-around (the sources tile seamlessly), in pixel coordinates.
void sampleWrap(const Img& s, float fx, float fy, float* out) {
    fx -= 0.5f;
    fy -= 0.5f;
    float x0f = std::floor(fx), y0f = std::floor(fy);
    float tx = fx - x0f, ty = fy - y0f;
    int x0 = static_cast<int>(x0f) % s.w, y0 = static_cast<int>(y0f) % s.h;
    if (x0 < 0) x0 += s.w;
    if (y0 < 0) y0 += s.h;
    int x1 = (x0 + 1) % s.w, y1 = (y0 + 1) % s.h;
    for (int k = 0; k < s.c; ++k) {
        float a = s.at(x0, y0)[k] + (s.at(x1, y0)[k] - s.at(x0, y0)[k]) * tx;
        float b = s.at(x0, y1)[k] + (s.at(x1, y1)[k] - s.at(x0, y1)[k]) * tx;
        out[k] = a + (b - a) * ty;
    }
}

// Separable box blur (wrapping), applied `passes` times: approximately Gaussian.
Img blur1(const Img& s, int radius, int passes) {
    Img a = s, b = s;
    for (int p = 0; p < passes; ++p) {
        parallelFor(a.h, [&](int y) {
            for (int x = 0; x < a.w; ++x) {
                float acc = 0.0f;
                for (int k = -radius; k <= radius; ++k) acc += a.at(((x + k) % a.w + a.w) % a.w, y)[0];
                b.at(x, y)[0] = acc / (2 * radius + 1);
            }
        });
        parallelFor(a.h, [&](int y) {
            for (int x = 0; x < a.w; ++x) {
                float acc = 0.0f;
                for (int k = -radius; k <= radius; ++k) acc += b.at(x, ((y + k) % a.h + a.h) % a.h)[0];
                a.at(x, y)[0] = acc / (2 * radius + 1);
            }
        });
    }
    return a;
}

// ---------------------------------------------------------------------------------------------
// Block compression
// ---------------------------------------------------------------------------------------------

uint16_t pack565(const float c[3]) {
    int r = std::clamp(static_cast<int>(std::lround(c[0] * 31.0f)), 0, 31);
    int g = std::clamp(static_cast<int>(std::lround(c[1] * 63.0f)), 0, 63);
    int b = std::clamp(static_cast<int>(std::lround(c[2] * 31.0f)), 0, 31);
    return static_cast<uint16_t>((r << 11) | (g << 5) | b);
}

void unpack565(uint16_t v, float c[3]) {
    int r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
    c[0] = ((r << 3) | (r >> 2)) / 255.0f;
    c[1] = ((g << 2) | (g >> 4)) / 255.0f;
    c[2] = ((b << 3) | (b >> 2)) / 255.0f;
}

const float kErrW[3] = {0.299f, 0.587f, 0.114f};

// Chooses indices for endpoints (a, b), putting them in four-colour order (a > b). Returns the weighted error.
float bc1Eval(const float (*px)[3], uint16_t& a, uint16_t& b, uint8_t idx[16]) {
    if (a < b) std::swap(a, b);
    float pal[4][3];
    unpack565(a, pal[0]);
    unpack565(b, pal[1]);
    for (int k = 0; k < 3; ++k) {
        pal[2][k] = (2.0f * pal[0][k] + pal[1][k]) / 3.0f;
        pal[3][k] = (pal[0][k] + 2.0f * pal[1][k]) / 3.0f;
    }
    int count = (a == b) ? 1 : 4;
    float total = 0.0f;
    for (int i = 0; i < 16; ++i) {
        float best = 1e30f;
        int bi = 0;
        for (int j = 0; j < count; ++j) {
            float e = 0.0f;
            for (int k = 0; k < 3; ++k) {
                float d = px[i][k] - pal[j][k];
                e += d * d * kErrW[k];
            }
            if (e < best) {
                best = e;
                bi = j;
            }
        }
        idx[i] = static_cast<uint8_t>(bi);
        total += best;
    }
    return total;
}

void bc1Block(const float (*px)[3], uint8_t* out) {
    float mean[3] = {0, 0, 0}, lo[3] = {1, 1, 1}, hi[3] = {0, 0, 0};
    for (int i = 0; i < 16; ++i)
        for (int k = 0; k < 3; ++k) {
            mean[k] += px[i][k] / 16.0f;
            lo[k] = std::min(lo[k], px[i][k]);
            hi[k] = std::max(hi[k], px[i][k]);
        }
    float cov[3][3] = {};
    for (int i = 0; i < 16; ++i)
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) cov[r][c] += (px[i][r] - mean[r]) * (px[i][c] - mean[c]);
    float axis[3] = {hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]};
    for (int it = 0; it < 8; ++it) {
        float v[3];
        for (int r = 0; r < 3; ++r) v[r] = cov[r][0] * axis[0] + cov[r][1] * axis[1] + cov[r][2] * axis[2];
        float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (len < 1e-12f) break;
        for (int r = 0; r < 3; ++r) axis[r] = v[r] / len;
    }
    float alen = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    uint16_t a, b;
    uint8_t idx[16];
    if (alen < 1e-6f) {
        a = b = pack565(mean);
    } else {
        for (float& v : axis) v /= alen;
        float tmin = 1e30f, tmax = -1e30f;
        for (int i = 0; i < 16; ++i) {
            float t = (px[i][0] - mean[0]) * axis[0] + (px[i][1] - mean[1]) * axis[1] + (px[i][2] - mean[2]) * axis[2];
            tmin = std::min(tmin, t);
            tmax = std::max(tmax, t);
        }
        float e0[3], e1[3];
        for (int k = 0; k < 3; ++k) {
            e0[k] = mean[k] + axis[k] * tmax;
            e1[k] = mean[k] + axis[k] * tmin;
            float inset = (e0[k] - e1[k]) / 16.0f;
            e0[k] = std::clamp(e0[k] - inset, 0.0f, 1.0f);
            e1[k] = std::clamp(e1[k] + inset, 0.0f, 1.0f);
        }
        a = pack565(e0);
        b = pack565(e1);
    }
    float err = bc1Eval(px, a, b, idx);
    // Least-squares refinement of the endpoints for the chosen indices.
    for (int it = 0; it < 2 && a != b; ++it) {
        static const float w0[4] = {1.0f, 0.0f, 2.0f / 3.0f, 1.0f / 3.0f};
        float aa = 0, ab = 0, bb = 0, ax[3] = {0, 0, 0}, bx[3] = {0, 0, 0};
        for (int i = 0; i < 16; ++i) {
            float wa = w0[idx[i]], wb = 1.0f - wa;
            aa += wa * wa;
            ab += wa * wb;
            bb += wb * wb;
            for (int k = 0; k < 3; ++k) {
                ax[k] += wa * px[i][k];
                bx[k] += wb * px[i][k];
            }
        }
        float det = aa * bb - ab * ab;
        if (std::fabs(det) < 1e-8f) break;
        float c0[3], c1[3];
        for (int k = 0; k < 3; ++k) {
            c0[k] = std::clamp((ax[k] * bb - bx[k] * ab) / det, 0.0f, 1.0f);
            c1[k] = std::clamp((bx[k] * aa - ax[k] * ab) / det, 0.0f, 1.0f);
        }
        uint16_t na = pack565(c0), nb = pack565(c1);
        uint8_t nidx[16];
        float ne = bc1Eval(px, na, nb, nidx);
        if (ne >= err) break;
        err = ne;
        a = na;
        b = nb;
        std::memcpy(idx, nidx, 16);
    }
    uint32_t bits = 0;
    for (int i = 0; i < 16; ++i) bits |= static_cast<uint32_t>(idx[i]) << (2 * i);
    out[0] = static_cast<uint8_t>(a & 0xFF);
    out[1] = static_cast<uint8_t>(a >> 8);
    out[2] = static_cast<uint8_t>(b & 0xFF);
    out[3] = static_cast<uint8_t>(b >> 8);
    std::memcpy(out + 4, &bits, 4);
}

// One BC4 channel block (values 0..255): eight-value mode, with a small search around the extremes.
void bc4Block(const float v[16], uint8_t* out) {
    float lo = 255.0f, hi = 0.0f;
    for (int i = 0; i < 16; ++i) {
        lo = std::min(lo, v[i]);
        hi = std::max(hi, v[i]);
    }
    int r0 = std::clamp(static_cast<int>(std::lround(hi)), 0, 255);
    int r1 = std::clamp(static_cast<int>(std::lround(lo)), 0, 255);
    uint8_t bestIdx[16] = {};
    int b0 = r0, b1 = r1;
    if (r0 == r1) {
        // Flat block: in the r0 <= r1 mode index 0 is r0 exactly.
    } else {
        float bestErr = 1e30f;
        for (int d0 = 0; d0 <= 3; ++d0)
            for (int d1 = 0; d1 <= 3; ++d1) {
                int e0 = std::min(255, r0 + 1 - d0), e1 = std::max(0, r1 - 1 + d1);
                if (e0 <= e1) continue;
                float pal[8];
                pal[0] = static_cast<float>(e0);
                pal[1] = static_cast<float>(e1);
                for (int k = 2; k < 8; ++k) pal[k] = ((8 - k) * e0 + (k - 1) * e1) / 7.0f;
                float err = 0.0f;
                uint8_t idx[16];
                for (int i = 0; i < 16; ++i) {
                    float best = 1e30f;
                    int bi = 0;
                    for (int k = 0; k < 8; ++k) {
                        float d = v[i] - pal[k];
                        if (d * d < best) {
                            best = d * d;
                            bi = k;
                        }
                    }
                    idx[i] = static_cast<uint8_t>(bi);
                    err += best;
                }
                if (err < bestErr) {
                    bestErr = err;
                    b0 = e0;
                    b1 = e1;
                    std::memcpy(bestIdx, idx, 16);
                }
            }
    }
    out[0] = static_cast<uint8_t>(b0);
    out[1] = static_cast<uint8_t>(b1);
    uint64_t bits = 0;
    for (int i = 0; i < 16; ++i) bits |= static_cast<uint64_t>(bestIdx[i]) << (3 * i);
    for (int k = 0; k < 6; ++k) out[2 + k] = static_cast<uint8_t>(bits >> (8 * k));
}

// mode 0 = BC1 from channels 0..2 (0..1), mode 1 = BC5 from channels 0..1 (0..1).
std::vector<uint8_t> compress(const Img& img, int mode) {
    int bw = std::max(1, (img.w + 3) / 4), bh = std::max(1, (img.h + 3) / 4);
    int blockBytes = mode == 0 ? 8 : 16;
    std::vector<uint8_t> data(static_cast<size_t>(bw) * bh * blockBytes);
    parallelFor(bh, [&](int by) {
        for (int bx = 0; bx < bw; ++bx) {
            float px[16][3];
            for (int i = 0; i < 16; ++i) {
                int x = std::min(bx * 4 + (i & 3), img.w - 1), y = std::min(by * 4 + (i >> 2), img.h - 1);
                const float* p = img.at(x, y);
                for (int k = 0; k < 3; ++k) px[i][k] = std::clamp(k < img.c ? p[k] : 0.0f, 0.0f, 1.0f);
            }
            uint8_t* out = &data[(static_cast<size_t>(by) * bw + bx) * blockBytes];
            if (mode == 0) {
                bc1Block(px, out);
            } else {
                float ch[16];
                for (int c = 0; c < 2; ++c) {
                    for (int i = 0; i < 16; ++i) ch[i] = px[i][c] * 255.0f;
                    bc4Block(ch, out + 8 * c);
                }
            }
        }
    });
    return data;
}

bool writeDds(const std::wstring& path, int w, int h, const char* fourcc, const std::vector<std::vector<uint8_t>>& levels) {
    uint32_t hdr[31] = {};
    hdr[0] = 124;
    hdr[1] = 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | 0x80000; // caps, height, width, pixelformat, mipcount, linearsize
    hdr[2] = static_cast<uint32_t>(h);
    hdr[3] = static_cast<uint32_t>(w);
    hdr[4] = static_cast<uint32_t>(levels[0].size());
    hdr[6] = static_cast<uint32_t>(levels.size());
    hdr[18] = 32;  // pixel format size
    hdr[19] = 0x4; // DDPF_FOURCC
    std::memcpy(&hdr[20], fourcc, 4);
    hdr[26] = 0x1000 | 0x8 | 0x400000; // texture, complex, mipmap
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return false;
    std::fwrite("DDS ", 1, 4, f);
    std::fwrite(hdr, 4, 31, f);
    for (const auto& l : levels) std::fwrite(l.data(), 1, l.size(), f);
    std::fclose(f);
    return true;
}

// ---------------------------------------------------------------------------------------------
// Material maps
// ---------------------------------------------------------------------------------------------

struct Maps {
    Img albedo; // RGB, gamma-encoded like the source
    Img normal; // XYZ unit vectors, DirectX convention
    Img rough;  // 1 channel
    Img ao;     // 1 channel
};

Img channel(const Img& s, int k) {
    Img d(s.w, s.h, 1);
    for (size_t i = 0; i < d.px.size(); ++i) d.px[i] = s.px[i * s.c + k];
    return d;
}

bool loadSet(const std::wstring& dir, const std::wstring& name, Maps& m) {
    Img diff, nor, arm;
    if (!loadImage(dir + name + L"_diff_2k.jpg", diff) || !loadImage(dir + name + L"_nor_dx_2k.jpg", nor) ||
        !loadImage(dir + name + L"_arm_2k.jpg", arm)) {
        std::fwprintf(stderr, L"missing source files for %s\n", name.c_str());
        return false;
    }
    m.albedo = Img(diff.w, diff.h, 3);
    for (size_t i = 0; i < static_cast<size_t>(diff.w) * diff.h; ++i)
        for (int k = 0; k < 3; ++k) m.albedo.px[i * 3 + k] = diff.px[i * 4 + k];
    m.normal = Img(nor.w, nor.h, 3);
    for (size_t i = 0; i < static_cast<size_t>(nor.w) * nor.h; ++i) {
        float x = nor.px[i * 4] * 2.0f - 1.0f, y = nor.px[i * 4 + 1] * 2.0f - 1.0f, z = nor.px[i * 4 + 2] * 2.0f - 1.0f;
        float l = std::sqrt(x * x + y * y + z * z);
        if (l < 1e-5f) {
            x = y = 0.0f;
            z = l = 1.0f;
        }
        m.normal.px[i * 3] = x / l;
        m.normal.px[i * 3 + 1] = y / l;
        m.normal.px[i * 3 + 2] = z / l;
    }
    m.ao = channel(arm, 0);
    m.rough = channel(arm, 1);
    return true;
}

void normalizeTo(float* n) {
    float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (l < 1e-6f) {
        n[0] = n[1] = 0.0f;
        n[2] = 1.0f;
        return;
    }
    n[0] /= l;
    n[1] /= l;
    n[2] /= l;
}

// "Whiteout" blend of a detail normal onto a base normal.
void blendNormals(const float* base, const float* detail, float* out) {
    out[0] = base[0] + detail[0];
    out[1] = base[1] + detail[1];
    out[2] = base[2] * detail[2];
    normalizeTo(out);
}

// Normals of a height field (heights in output pixels), DirectX orientation: +Y down the image.
Img heightNormals(const Img& H) {
    Img n(H.w, H.h, 3);
    parallelFor(H.h, [&](int y) {
        for (int x = 0; x < H.w; ++x) {
            int xl = (x + H.w - 1) % H.w, xr = (x + 1) % H.w, yu = (y + H.h - 1) % H.h, yd = (y + 1) % H.h;
            float gx = std::clamp(0.5f * (H.at(xr, y)[0] - H.at(xl, y)[0]), -2.5f, 2.5f);
            float gy = std::clamp(0.5f * (H.at(x, yd)[0] - H.at(x, yu)[0]), -2.5f, 2.5f);
            float* o = n.at(x, y);
            o[0] = -gx;
            o[1] = -gy;
            o[2] = 1.0f;
            normalizeTo(o);
        }
    });
    return n;
}

// A stretch of one source plank free of end joints: rows [y0, y1), starting at x0 for len pixels (wrapping).
struct Plank {
    float y0, y1, x0, len;
};

// Finds dips in a profile (gaps between planks or joints along one): local minima well below the local average.
std::vector<int> findDips(const std::vector<float>& prof, int window, float threshold, int minSep) {
    int n = static_cast<int>(prof.size());
    std::vector<float> dip(n);
    for (int i = 0; i < n; ++i) {
        float acc = 0.0f;
        for (int k = -window; k <= window; ++k) acc += prof[((i + k) % n + n) % n];
        dip[i] = acc / (2 * window + 1) - prof[i];
    }
    std::vector<int> out;
    std::vector<int> order(n);
    for (int i = 0; i < n; ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](int a, int b) { return dip[a] > dip[b]; });
    for (int i : order) {
        if (dip[i] < threshold) break;
        bool tooClose = false;
        for (int j : out) {
            int d = std::abs(i - j);
            d = std::min(d, n - d);
            if (d < minSep) tooClose = true;
        }
        if (!tooClose) out.push_back(i);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<Plank> findPlanks(const Maps& src) {
    const Img& ao = src.ao;
    std::vector<float> rows(ao.h, 0.0f);
    for (int y = 0; y < ao.h; ++y) {
        float acc = 0.0f;
        for (int x = 0; x < ao.w; ++x) acc += ao.at(x, y)[0];
        rows[y] = acc / ao.w;
    }
    std::vector<int> gaps = findDips(rows, 30, 0.04f, 60);
    std::vector<Plank> planks;
    for (size_t g = 0; g < gaps.size(); ++g) {
        int y0 = gaps[g], y1 = (g + 1 < gaps.size()) ? gaps[g + 1] : gaps[0] + ao.h;
        if (y1 - y0 < 70 || y1 - y0 > 180) continue;
        // Butt joints along this plank: a vertical edge running through the whole band. Wood grain runs along the
        // plank, so the across-grain colour gradient and the sideways tilt of the normals both spike at a joint.
        int b0 = y0 + 10, b1 = y1 - 10;
        std::vector<float> cols(ao.w, 0.0f);
        for (int x = 0; x < ao.w; ++x) {
            float acc = 0.0f;
            for (int y = b0; y < b1; ++y) {
                int yy = y % ao.h;
                auto lum = [&](int xx) {
                    const float* c = src.albedo.at((xx + ao.w) % ao.w, yy);
                    return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2];
                };
                acc += std::fabs(lum(x + 2) - lum(x - 2)) + 0.5f * std::fabs(src.normal.at(x, yy)[0]) + (1.0f - ao.at(x, yy)[0]);
            }
            cols[x] = -acc / std::max(1, b1 - b0); // negated so joints are dips
        }
        // Robust threshold: knots and nail holes are rare, so the median deviation describes plain grain.
        std::vector<float> dev(ao.w);
        for (int x = 0; x < ao.w; ++x) {
            float acc = 0.0f;
            for (int k = -25; k <= 25; ++k) acc += cols[((x + k) % ao.w + ao.w) % ao.w];
            dev[x] = std::fabs(acc / 51.0f - cols[x]);
        }
        std::vector<float> sorted = dev;
        std::nth_element(sorted.begin(), sorted.begin() + ao.w / 2, sorted.end());
        float mad = std::max(1e-4f, sorted[ao.w / 2]);
        std::vector<int> joints = findDips(cols, 25, 20.0f * mad, 80);
        Plank p{static_cast<float>(y0 + 9), static_cast<float>(y1 - 9), 0.0f, static_cast<float>(ao.w)};
        if (!joints.empty()) {
            float best = -1.0f;
            for (size_t j = 0; j < joints.size(); ++j) {
                int a = joints[j], b = (j + 1 < joints.size()) ? joints[j + 1] : joints[0] + ao.w;
                if (b - a > best) {
                    best = static_cast<float>(b - a);
                    p.x0 = static_cast<float>(a + 12);
                    p.len = static_cast<float>(b - a - 24);
                }
            }
        }
        planks.push_back(p);
    }
    return planks;
}

float hashf(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return (x & 0xFFFFFF) / float(0x1000000);
}

// The crate face: one ~1.1 m panel. A plank frame, horizontal boards and a diagonal brace, all cut from single
// joint-free planks of the scan, with rounded edges, contact shadows in the corners and nails at the joints.
bool buildCrate(const Maps& src, Maps& out) {
    std::vector<Plank> planks = findPlanks(src);
    std::printf("  crate: %zu planks found in the scan\n", planks.size());
    if (planks.size() < 6) return false;
    std::sort(planks.begin(), planks.end(), [](const Plank& a, const Plank& b) { return a.len > b.len; });
    for (const Plank& p : planks) std::printf("    plank rows %4.0f-%4.0f  clear length %4.0f\n", p.y0, p.y1, p.len);

    const int N = 2048;
    const float srcPerOut = (2048.0f / 1.87f) / (N / 1.1f); // scan pixels per output pixel at true scale
    const float F = 186.0f;                                  // frame board width (one plank, ~10 cm)
    const float inner0 = F, inner1 = N - F;
    const int rows = 9;
    const float rowH = (inner1 - inner0) / rows;
    const float braceW = F * 0.95f;
    const float D = 34.0f; // raised board thickness (2 cm) in output pixels

    struct Board {
        float ox, oy, ax, ay, bx, by; // origin, along-grain axis, across axis (output pixels / unit vectors)
        float len, wid;
        float x0, y0, x1, y1;         // bounding rectangle (rect boards)
        bool raised, brace;
        int plank;
        float tint[3];
    };
    std::vector<Board> boards;
    auto add = [&](float x0, float y0, float x1, float y1, bool vertical, bool raised) {
        Board b{};
        b.x0 = x0;
        b.y0 = y0;
        b.x1 = x1;
        b.y1 = y1;
        b.ox = x0;
        b.oy = y0;
        if (vertical) {
            b.ax = 0;
            b.ay = 1;
            b.bx = 1;
            b.by = 0;
            b.len = y1 - y0;
            b.wid = x1 - x0;
        } else {
            b.ax = 1;
            b.ay = 0;
            b.bx = 0;
            b.by = 1;
            b.len = x1 - x0;
            b.wid = y1 - y0;
        }
        b.raised = raised;
        boards.push_back(b);
    };
    add(0, 0, F, N, true, true);           // left frame
    add(N - F, 0, N, N, true, true);       // right frame
    add(F, 0, N - F, F, false, true);      // top frame
    add(F, N - F, N - F, N, false, true);  // bottom frame
    {
        Board b{};
        const float s = 0.70710678f;
        b.ax = s;
        b.ay = -s;
        b.bx = s;
        b.by = s;
        b.ox = inner0 - b.bx * braceW * 0.5f;
        b.oy = inner1 - b.by * braceW * 0.5f;
        b.len = (inner1 - inner0) * 1.41421356f;
        b.wid = braceW;
        b.raised = true;
        b.brace = true;
        boards.push_back(b);
    }
    for (int r = 0; r < rows; ++r) add(inner0, inner0 + r * rowH, inner1, inner0 + (r + 1) * rowH, false, false);
    for (size_t i = 0; i < boards.size(); ++i) {
        Board& b = boards[i];
        b.plank = static_cast<int>((i * 5 + 3) % planks.size());
        float v = 0.86f + 0.24f * hashf(static_cast<uint32_t>(i) * 977u + 11u);
        float warm = 0.97f + 0.06f * hashf(static_cast<uint32_t>(i) * 131u + 7u);
        b.tint[0] = v * warm;
        b.tint[1] = v;
        b.tint[2] = v * (2.0f - warm) * 0.98f;
    }

    auto boardAt = [&](float x, float y, float& a, float& bb, float& edge) -> int {
        for (int i = 0; i < static_cast<int>(boards.size()); ++i) {
            const Board& b = boards[i];
            if (b.brace) {
                if (x < inner0 || x > inner1 || y < inner0 || y > inner1) continue;
                float aa = (x - b.ox) * b.ax + (y - b.oy) * b.ay;
                float cc = (x - b.ox) * b.bx + (y - b.oy) * b.by;
                if (cc < 0.0f || cc > b.wid) continue;
                a = aa;
                bb = cc;
                edge = std::min(cc, b.wid - cc);
                return i;
            }
            if (x < b.x0 || x >= b.x1 || y < b.y0 || y >= b.y1) continue;
            a = (x - b.ox) * b.ax + (y - b.oy) * b.ay;
            bb = (x - b.ox) * b.bx + (y - b.oy) * b.by;
            edge = std::min(std::min(x - b.x0, b.x1 - x), std::min(y - b.y0, b.y1 - y));
            return i;
        }
        return -1;
    };

    out.albedo = Img(N, N, 3);
    out.normal = Img(N, N, 3);
    out.rough = Img(N, N, 1);
    out.ao = Img(N, N, 1);
    Img H(N, N, 1);
    Img srcN(N, N, 3);
    parallelFor(N, [&](int y) {
        for (int x = 0; x < N; ++x) {
            float fx = x + 0.5f, fy = y + 0.5f, a = 0, b = 0, edge = 0;
            int bi = boardAt(fx, fy, a, b, edge);
            if (bi < 0) bi = 4 + rows; // unreachable in practice; falls back to the last row
            const Board& bd = boards[bi];
            const Plank& p = planks[bd.plank];
            float sAlong = std::min(srcPerOut, p.len * 0.97f / bd.len);
            float sx = p.x0 + a * sAlong;
            float sy = p.y0 + (std::clamp(b, 0.0f, bd.wid) / bd.wid) * (p.y1 - p.y0);
            float c[3], n[3], r[1], o[1];
            sampleWrap(src.albedo, sx, sy, c);
            sampleWrap(src.normal, sx, sy, n);
            sampleWrap(src.rough, sx, sy, r);
            sampleWrap(src.ao, sx, sy, o);
            float* oc = out.albedo.at(x, y);
            for (int k = 0; k < 3; ++k) oc[k] = toGam(toLin(c[k]) * bd.tint[k]);
            float* on = srcN.at(x, y);
            on[0] = n[0] * bd.ax + n[1] * bd.bx;
            on[1] = n[0] * bd.ay + n[1] * bd.by;
            on[2] = n[2];
            normalizeTo(on);
            out.rough.at(x, y)[0] = r[0];
            out.ao.at(x, y)[0] = o[0];
            // Height: raised boards with quarter-round edges; the face boards get a small chamfer so their seams read.
            float rad = bd.raised ? 10.0f : 6.0f;
            float t = std::min(edge / rad, 1.0f);
            float prof = std::sqrt(std::max(0.0f, 1.0f - (1.0f - t) * (1.0f - t)));
            H.at(x, y)[0] = (bd.raised ? D - rad : -rad) + rad * prof;
        }
    });

    // Nails: frame corners and the brace ends.
    struct Nail {
        float x, y;
    };
    std::vector<Nail> nails;
    const float m = F * 0.5f;
    for (float yy : {m, N * 0.5f, N - m}) {
        nails.push_back({m, yy});
        nails.push_back({N - m, yy});
    }
    for (float xx : {F + F * 0.55f, N - F - F * 0.55f}) {
        nails.push_back({xx, m});
        nails.push_back({xx, N - m});
    }
    nails.push_back({inner0 + F * 0.75f, inner1 - F * 0.75f});
    nails.push_back({inner1 - F * 0.75f, inner0 + F * 0.75f});
    const float nr = 9.0f;
    for (const Nail& nl : nails) {
        for (int y = static_cast<int>(nl.y - nr * 2.5f); y <= static_cast<int>(nl.y + nr * 2.5f); ++y)
            for (int x = static_cast<int>(nl.x - nr * 2.5f); x <= static_cast<int>(nl.x + nr * 2.5f); ++x) {
                if (x < 0 || y < 0 || x >= N || y >= N) continue;
                float d = std::hypot(x + 0.5f - nl.x, y + 0.5f - nl.y);
                float* c = out.albedo.at(x, y);
                if (d < nr) {
                    float shade = 0.75f + 0.25f * (1.0f - d / nr);
                    c[0] = 0.20f * shade;
                    c[1] = 0.18f * shade;
                    c[2] = 0.16f * shade;
                    out.rough.at(x, y)[0] = 0.45f;
                    H.at(x, y)[0] += 5.0f * std::sqrt(1.0f - (d / nr) * (d / nr));
                } else if (d < nr * 2.5f) {
                    float k = 0.80f + 0.20f * (d - nr) / (nr * 1.5f); // rust bleeding into the wood
                    c[0] *= k * 1.02f;
                    c[1] *= k * 0.97f;
                    c[2] *= k * 0.92f;
                }
            }
    }

    // Contact shadowing: anything lower than its surroundings (the face boards beside the frame, seams) darkens.
    Img Hb = blur1(H, 18, 3);
    Img hn = heightNormals(H);
    parallelFor(N, [&](int y) {
        for (int x = 0; x < N; ++x) {
            float cav = std::clamp((Hb.at(x, y)[0] - H.at(x, y)[0]) / D, 0.0f, 1.0f);
            out.ao.at(x, y)[0] *= 1.0f - 0.6f * std::sqrt(cav);
            blendNormals(srcN.at(x, y), hn.at(x, y), out.normal.at(x, y));
        }
    });
    return true;
}

// The door panel: the painted-metal scan at true scale (it covers 1 m, the panel 2 m) with pressed vertical ribs,
// grime in the rib channels and the paint worn lighter on the rib edges.
bool buildDoor(const Maps& src, Maps& out) {
    Maps half;
    half.albedo = downsample2(src.albedo);
    half.normal = downsample2(src.normal);
    half.rough = downsample2(src.rough);
    half.ao = downsample2(src.ao);
    const int N = half.albedo.w * 2;
    out.albedo = Img(N, N, 3);
    out.normal = Img(N, N, 3);
    out.rough = Img(N, N, 1);
    out.ao = Img(N, N, 1);
    Img H(N, N, 1);
    const float period = N / 8.0f, D = 16.0f;
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            float p = std::fmod(x + 0.5f, period) / period;
            H.at(x, y)[0] = D * smoothstep(0.16f, 0.27f, p) * (1.0f - smoothstep(0.73f, 0.84f, p));
        }
    Img hn = heightNormals(H);
    Img Hb = blur1(H, 14, 3);
    const int hw = half.albedo.w;
    parallelFor(N, [&](int y) {
        for (int x = 0; x < N; ++x) {
            // The right half is a different part of the sheet (the join hides in a rib channel), so the two
            // halves don't repeat side by side.
            int sx = x % hw, sy = y % hw;
            if (x >= hw) {
                sx = (sx + hw / 3) % hw;
                sy = (sy + hw / 2) % hw;
            }
            const float* c = half.albedo.at(sx, sy);
            float n[3] = {half.normal.at(sx, sy)[0], half.normal.at(sx, sy)[1], half.normal.at(sx, sy)[2]};
            normalizeTo(n);
            const float* hnp = hn.at(x, y);
            float slope = std::sqrt(hnp[0] * hnp[0] + hnp[1] * hnp[1]);
            float wear = std::clamp(slope * 2.0f, 0.0f, 1.0f) * (0.5f + 0.5f * hashf(static_cast<uint32_t>(y / 3) * 7919u + x / 40));
            float cav = std::clamp((Hb.at(x, y)[0] - H.at(x, y)[0]) / D, 0.0f, 1.0f);
            float* oc = out.albedo.at(x, y);
            for (int k = 0; k < 3; ++k) {
                float lin = toLin(c[k]);
                lin = lin + (toLin(0.42f) - lin) * 0.25f * wear; // worn paint edge
                lin *= 1.0f - 0.35f * cav;                     // grime in the channels
                oc[k] = toGam(lin);
            }
            blendNormals(n, hnp, out.normal.at(x, y));
            out.rough.at(x, y)[0] = std::clamp(half.rough.at(sx, sy)[0] + 0.12f * cav - 0.08f * wear, 0.05f, 1.0f);
            out.ao.at(x, y)[0] = half.ao.at(sx, sy)[0] * (1.0f - 0.45f * std::sqrt(cav));
        }
    });
    return true;
}

// ---------------------------------------------------------------------------------------------
// Output
// ---------------------------------------------------------------------------------------------

bool writeMaterial(const std::wstring& outDir, const std::wstring& name, const Maps& m, const float* gain, const std::wstring& previewDir) {
    // Albedo: mips filtered in linear light, then re-encoded.
    Img lin(m.albedo.w, m.albedo.h, 3);
    double mean[3] = {0, 0, 0};
    for (size_t i = 0; i < lin.px.size(); ++i) {
        lin.px[i] = std::min(1.0f, toLin(m.albedo.px[i]) * gain[i % 3]);
        mean[i % 3] += lin.px[i];
    }
    for (double& v : mean) v /= static_cast<double>(lin.w) * lin.h;
    double rmean = 0, aomean = 0;
    for (float v : m.rough.px) rmean += v;
    for (float v : m.ao.px) aomean += v;
    rmean /= m.rough.px.size();
    aomean /= m.ao.px.size();
    std::wprintf(L"  %-10s linear albedo %.3f %.3f %.3f  roughness %.2f  ao %.2f\n", name.c_str(), mean[0], mean[1], mean[2],
                 rmean, aomean);

    std::vector<std::vector<uint8_t>> levels;
    Img cur = lin;
    while (true) {
        Img enc(cur.w, cur.h, 3);
        for (size_t i = 0; i < enc.px.size(); ++i) enc.px[i] = toGam(cur.px[i]);
        levels.push_back(compress(enc, 0));
        if (!previewDir.empty() && levels.size() == 1) savePng(previewDir + name + L"_albedo.png", enc);
        if (cur.w == 1 && cur.h == 1) break;
        cur = downsample2(cur);
    }
    if (!writeDds(outDir + name + L"_albedo.dds", lin.w, lin.h, "DXT1", levels)) return false;

    // Normals: average the unit vectors down the chain; the shortening of the average is the lost bumpiness.
    std::vector<Img> chain{m.normal};
    while (chain.back().w > 1) chain.push_back(downsample2(chain.back()));
    levels.clear();
    for (const Img& lvl : chain) {
        Img enc(lvl.w, lvl.h, 2);
        for (int i = 0; i < lvl.w * lvl.h; ++i) {
            float n[3] = {lvl.px[i * 3], lvl.px[i * 3 + 1], lvl.px[i * 3 + 2]};
            normalizeTo(n);
            enc.px[i * 2] = n[0] * 0.5f + 0.5f;
            enc.px[i * 2 + 1] = n[1] * 0.5f + 0.5f;
        }
        levels.push_back(compress(enc, 1));
    }
    if (!writeDds(outDir + name + L"_normal.dds", m.normal.w, m.normal.h, "ATI2", levels)) return false;

    // Roughness + AO at half resolution; level k lines up with normal level k + 1.
    Img rao(m.rough.w, m.rough.h, 2);
    for (int i = 0; i < rao.w * rao.h; ++i) {
        rao.px[i * 2] = m.rough.px[i];
        rao.px[i * 2 + 1] = m.ao.px[i];
    }
    rao = downsample2(rao);
    levels.clear();
    for (size_t k = 0; ; ++k) {
        const Img& nl = chain[std::min(k + 1, chain.size() - 1)];
        Img enc = rao;
        for (int i = 0; i < enc.w * enc.h; ++i) {
            int x = i % enc.w, y = i / enc.w;
            const float* n = nl.at(std::min(x, nl.w - 1), std::min(y, nl.h - 1));
            float len = std::min(0.9999f, std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]));
            float kappa = (3.0f * len - len * len * len) / (1.0f - len * len);
            float r = enc.px[i * 2];
            float a2 = r * r * r * r + 1.0f / kappa; // alpha^2 (alpha = roughness^2) plus the normal spread
            enc.px[i * 2] = std::min(1.0f, std::sqrt(std::sqrt(a2)));
        }
        levels.push_back(compress(enc, 1));
        if (enc.w == 1 && enc.h == 1) break;
        rao = downsample2(rao);
    }
    return writeDds(outDir + name + L"_rao.dds", m.rough.w / 2, m.rough.h / 2, "ATI2", levels);
}


constexpr float kPi = 3.14159265358979f;
constexpr float kTwoPi = 6.28318530717959f;

// Tileable value noise: lattice of `period` cells across the image, coordinates in cells.
float pnoise(float x, float y, int periodX, int periodY, uint32_t seed) {
    int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
    float fx = x - ix, fy = y - iy;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    auto h = [&](int a, int b) {
        a = ((a % periodX) + periodX) % periodX;
        b = ((b % periodY) + periodY) % periodY;
        return hashf(static_cast<uint32_t>(a) * 73856093u ^ static_cast<uint32_t>(b) * 19349663u ^ seed * 83492791u);
    };
    float a = h(ix, iy) + (h(ix + 1, iy) - h(ix, iy)) * fx;
    float b = h(ix, iy + 1) + (h(ix + 1, iy + 1) - h(ix, iy + 1)) * fx;
    return a + (b - a) * fy;
}

float smooth01(float e0, float e1, float x) {
    float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Oil drum paint: the scan's green paint becomes neutral grey of the same brightness (the game paints each drum its
// own colour), its rust stays as scanned. The AO channel carries "paint life" instead of occlusion: how long the paint
// holds out as a drum rusts (low next to existing rust and along drips), 0 where the scan already shows rust.
bool buildDrumPaint(const Maps& src, Maps& out) {
    const int W = src.albedo.w, H = src.albedo.h;
    Img mask(W, H, 1);
    double paintLum = 0.0, paintN = 0.0;
    for (int i = 0; i < W * H; ++i) {
        const float* c = &src.albedo.px[i * 3];
        float m = smooth01(0.012f, 0.040f, c[1] - c[0]); // the paint runs a steady ~14/255 greener than red; rust is not
        mask.px[i] = m;
        float lum = 0.2126f * toLin(c[0]) + 0.7152f * toLin(c[1]) + 0.0722f * toLin(c[2]);
        paintLum += lum * m;
        paintN += m;
    }
    float k = paintN > 0.0 ? 0.20f / static_cast<float>(paintLum / paintN) : 1.0f;
    Img rustAmt(W, H, 1);
    for (int i = 0; i < W * H; ++i) rustAmt.px[i] = 1.0f - mask.px[i];
    Img nearRust = blur1(rustAmt, 22, 3);
    out = src;
    double lifeSum = 0.0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            int i = y * W + x;
            float fx = x / float(W), fy = y / float(H);
            float n = 0.55f * pnoise(fx * 6, fy * 6, 6, 6, 11u) + 0.30f * pnoise(fx * 17, fy * 17, 17, 17, 12u) + 0.15f * pnoise(fx * 53, fy * 53, 53, 53, 13u);
            float drip = pnoise(fx * 46, fy * 3, 46, 3, 14u); // streaks running down the drum
            float v = std::clamp(0.62f * n + 0.38f * drip - std::min(1.0f, nearRust.px[i] * 3.0f) * 0.55f, 0.0f, 1.0f);
            float life = mask.px[i] * (0.28f + 0.72f * v);
            out.ao.px[i] = life;
            lifeSum += life;
            const float* c = &src.albedo.px[i * 3];
            float lin[3] = {toLin(c[0]), toLin(c[1]), toLin(c[2])};
            float g = std::min(1.0f, (0.2126f * lin[0] + 0.7152f * lin[1] + 0.0722f * lin[2]) * k);
            for (int ch = 0; ch < 3; ++ch) out.albedo.px[i * 3 + ch] = toGam(lin[ch] + (g - lin[ch]) * mask.px[i]);
        }
    std::printf("  drum: paint covers %.0f%% of the scan, mean paint life %.2f\n", 100.0 * paintN / (W * H), lifeSum / (W * H));
    return true;
}

// Pallet boards: 8 joint-free boards from the scan (raw pallet planks), one above the other, each stretched along
// its clear length to fill the width, with rounded long edges. The game cuts every pallet board from one strip.
bool buildBoards(const Maps& src, Maps& out) {
    std::vector<Plank> planks = findPlanks(src);
    std::sort(planks.begin(), planks.end(), [](const Plank& a, const Plank& b) { return a.len > b.len; });
    std::printf("  boards: %zu planks found, longest clear runs:", planks.size());
    if (planks.empty()) return false;
    const int W = 2048, SH = 128, strips = 8, H = SH * strips;
    out.albedo = Img(W, H, 3);
    out.normal = Img(W, H, 3);
    out.rough = Img(W, H, 1);
    out.ao = Img(W, H, 1);
    for (int k = 0; k < strips; ++k) {
        const Plank& p = planks[k % planks.size()];
        bool flip = k >= static_cast<int>(planks.size()); // reuse a plank backwards if the scan runs short
        std::printf(" %.0f", p.len);
        parallelFor(SH, [&](int yy) {
            for (int x = 0; x < W; ++x) {
                float t = (x + 0.5f) / W;
                if (flip) t = 1.0f - t;
                float sx = p.x0 + t * p.len, sy = p.y0 + (yy + 0.5f) / SH * (p.y1 - p.y0);
                float c[3], n[3], r[1], a[1];
                sampleWrap(src.albedo, sx, sy, c);
                sampleWrap(src.normal, sx, sy, n);
                sampleWrap(src.rough, sx, sy, r);
                sampleWrap(src.ao, sx, sy, a);
                if (flip) n[0] = -n[0];
                // Rounded long edges: the normal tips towards the edge and the corner darkens.
                float e = std::min(yy + 0.5f, SH - yy - 0.5f) / 7.0f;
                if (e < 1.0f) {
                    float tilt = (1.0f - e) * (1.0f - e) * 0.9f * (yy < SH / 2 ? -1.0f : 1.0f);
                    float base[3] = {0.0f, tilt, 1.0f};
                    normalizeTo(base);
                    float o[3];
                    blendNormals(base, n, o);
                    n[0] = o[0];
                    n[1] = o[1];
                    n[2] = o[2];
                    a[0] *= 0.62f + 0.38f * e;
                }
                int y = k * SH + yy;
                for (int ch = 0; ch < 3; ++ch) {
                    out.albedo.at(x, y)[ch] = c[ch];
                    out.normal.at(x, y)[ch] = n[ch];
                }
                normalizeTo(out.normal.at(x, y));
                out.rough.at(x, y)[0] = r[0];
                out.ao.at(x, y)[0] = a[0];
            }
        });
    }
    std::printf("\n");
    return true;
}

// Sandbag cloth: a coarse plain weave (jute-like), generated. 96 threads each way per tile, each thread passing over
// and under the crossing ones, with uneven thickness, fibres, twist and stains. Tiles seamlessly.
bool buildBurlap(Maps& out) {
    const int N = 1024, T = 96;
    out.albedo = Img(N, N, 3);
    out.normal = Img(N, N, 3);
    out.rough = Img(N, N, 1);
    out.ao = Img(N, N, 1);
    Img height(N, N, 1);
    Img bright(N, N, 1);
    auto thread = [&](int idx, uint32_t salt) { return hashf(static_cast<uint32_t>((idx % T + T) % T) * 2654435761u ^ salt); };
    parallelFor(N, [&](int y) {
        for (int x = 0; x < N; ++x) {
            float u = (x + 0.5f) / N * T, v = (y + 0.5f) / N * T;
            float best = -0.65f, shade = 0.75f;
            // Warp threads run along v, weft threads along u.
            for (int dir = 0; dir < 2; ++dir) {
                float across = dir == 0 ? u : v, along = dir == 0 ? v : u;
                int base = static_cast<int>(std::floor(across));
                for (int c = base - 1; c <= base + 1; ++c) {
                    uint32_t salt = dir == 0 ? 0x1111u : 0x2222u;
                    int cw = (c % T + T) % T;
                    int k = 1 + static_cast<int>(thread(cw, salt ^ 0x33u) * 3.0f);
                    float wob = 0.09f * std::sin(kTwoPi * (along / T * k + thread(cw, salt ^ 0x44u)));
                    float centre = c + 0.5f + wob;
                    float halfW = 0.38f + 0.09f * thread(cw, salt ^ 0x55u);
                    float d = across - centre;
                    if (std::fabs(d) >= halfW) continue;
                    float prof = std::sqrt(1.0f - (d / halfW) * (d / halfW));
                    // Over and under: warp c is on top at weft crossings where (c + crossing) is even.
                    float wave = std::cos(kPi * (along - 0.5f) + kPi * c) * (dir == 0 ? 1.0f : -1.0f);
                    float fib = pnoise(d * 9.0f + cw * 3.7f, along * 2.0f, 4096, T * 2, salt + 7u) - 0.5f;
                    float twist = 0.035f * std::sin(kTwoPi * (along * 2.0f + d * 1.6f));
                    float h = 0.24f * wave + 0.36f * prof + 0.08f * fib + twist;
                    if (h > best) {
                        best = h;
                        shade = (0.86f + 0.24f * thread(cw, salt ^ 0x66u)) * (0.92f + 0.16f * (fib + 0.5f));
                    }
                }
            }
            height.at(x, y)[0] = best;
            bright.at(x, y)[0] = shade;
        }
    });
    parallelFor(N, [&](int y) {
        for (int x = 0; x < N; ++x) {
            float fx = x / float(N), fy = y / float(N);
            float h = height.at(x, y)[0];
            float blot = 0.6f * pnoise(fx * 3, fy * 3, 3, 3, 91u) + 0.4f * pnoise(fx * 9, fy * 9, 9, 9, 92u);
            float stain = 0.45f * smooth01(0.66f, 0.90f, pnoise(fx * 7, fy * 7, 7, 7, 93u)); // faint water marks
            float gap = smooth01(-0.62f, 0.15f, h);
            float b = bright.at(x, y)[0] * (0.93f + 0.14f * blot) * (1.0f - 0.15f * stain) * (0.55f + 0.45f * gap);
            const float jute[3] = {0.73f, 0.63f, 0.46f};
            const float stainCol[3] = {0.60f, 0.50f, 0.36f};
            for (int ch = 0; ch < 3; ++ch) {
                float c = jute[ch] + (stainCol[ch] - jute[ch]) * stain;
                out.albedo.at(x, y)[ch] = std::min(1.0f, toGam(toLin(c) * b));
            }
            out.ao.at(x, y)[0] = 0.5f + 0.5f * gap;
            out.rough.at(x, y)[0] = 0.82f + 0.12f * pnoise(fx * 40, fy * 40, 40, 40, 94u);
            height.at(x, y)[0] = h * 3.2f; // in pixels for the normals
        }
    });
    out.normal = heightNormals(height);
    return true;
}

// Road marking paint (lane lines): a flat, slightly worn white with fine grit and faint mottling; the material's
// gain colours it (white or yellow lines).
bool buildPaint(Maps& out) {
    const int N = 512;
    out.albedo = Img(N, N, 3);
    out.normal = Img(N, N, 3);
    out.rough = Img(N, N, 1);
    out.ao = Img(N, N, 1);
    Img height(N, N, 1);
    parallelFor(N, [&](int y) {
        for (int x = 0; x < N; ++x) {
            const float fx = (x + 0.5f) / N, fy = (y + 0.5f) / N;
            const float mottle = pnoise(fx * 6, fy * 6, 6, 6, 501u) * 0.6f + pnoise(fx * 24, fy * 24, 24, 24, 502u) * 0.4f;
            const float grit = hashf(static_cast<uint32_t>(y * N + x) * 2654435761u ^ 0x5151u);
            // Worn patches where the asphalt shows through a little.
            const float wear = smooth01(0.80f, 0.95f, pnoise(fx * 28, fy * 28, 28, 28, 503u));
            const float v = (0.86f + 0.08f * mottle - 0.05f * grit) * (1.0f - 0.25f * wear);
            for (int k = 0; k < 3; ++k) out.albedo.at(x, y)[k] = v;
            out.rough.at(x, y)[0] = 0.55f + 0.2f * mottle + 0.2f * wear;
            out.ao.at(x, y)[0] = 1.0f - 0.15f * wear;
            height.at(x, y)[0] = (grit * 0.6f + mottle) * 0.8f - wear * 1.5f;
        }
    });
    out.normal = heightNormals(height);
    return true;
}

struct MatDef {
    const wchar_t* name;
    const wchar_t* source; // nullptr: generated
    float gain[3];         // linear colour gains: brings each scan into the map's palette and exposure
    int kind;              // 0 copy, 1 crate face, 2 ribbed door, 3 drum paint, 4 pallet boards, 5 burlap, 6 road paint
};

const MatDef kMaterials[] = {
    {L"sandstone", L"sandstone_blocks_08", {1.15f, 1.12f, 1.10f}, 0},
    {L"concrete", L"concrete_wall_008", {1.10f, 1.12f, 1.20f}, 0},
    {L"crate", L"raw_plank_wall", {0.95f, 0.95f, 0.95f}, 1},
    {L"metal", L"green_metal_rust", {1.40f, 1.40f, 1.40f}, 2},
    {L"trim", L"dark_wooden_planks", {1.00f, 1.00f, 1.00f}, 0},
    {L"tile", L"floor_tiles_04", {0.90f, 0.90f, 0.92f}, 0},
    {L"ground", L"gravelly_sand", {1.36f, 1.58f, 1.90f}, 0},
    // Town materials (the editor's roads, sidewalks, buildings, yards and rail beds), in the game's Tex order
    {L"asphalt", L"asphalt_02", {1.00f, 1.00f, 1.00f}, 0},
    {L"sidewalk", L"concrete_pavement", {1.00f, 1.00f, 1.00f}, 0},
    {L"brick", L"red_brick_03", {1.00f, 1.00f, 1.00f}, 0},
    {L"plaster", L"beige_wall_001", {1.00f, 1.00f, 1.00f}, 0},
    {L"roof", L"grey_roof_tiles_02", {1.00f, 1.00f, 1.00f}, 0},
    {L"grass", L"leafy_grass", {0.78f, 1.22f, 0.62f}, 0},
    {L"gravel", L"gravel_stones", {1.90f, 1.85f, 1.75f}, 0},
    {L"linewhite", nullptr, {1.00f, 1.00f, 1.00f}, 6},
    {L"lineyellow", nullptr, {1.05f, 0.72f, 0.16f}, 6},
    // Props
    {L"drum", L"green_metal_rust", {1.0f, 1.0f, 1.0f}, 3},
    {L"boards", L"raw_plank_wall", {0.95f, 0.95f, 0.95f}, 4},
    {L"burlap", nullptr, {1.0f, 1.0f, 1.0f}, 5},
};

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        std::fwprintf(stderr, L"usage: texbuild <sourceDir> <outDir> [--preview <dir>] [--only <name>]\n");
        return 1;
    }
    std::wstring srcDir = argv[1], outDir = argv[2], previewDir, only;
    for (int i = 3; i + 1 < argc; ++i) {
        if (std::wstring(argv[i]) == L"--preview") previewDir = argv[++i];
        else if (std::wstring(argv[i]) == L"--only") only = argv[++i];
    }
    auto slash = [](std::wstring& d) {
        if (!d.empty() && d.back() != L'\\' && d.back() != L'/') d += L'\\';
    };
    slash(srcDir);
    slash(outDir);
    slash(previewDir);
    CreateDirectoryW(outDir.c_str(), nullptr);
    if (!previewDir.empty()) CreateDirectoryW(previewDir.c_str(), nullptr);
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&gWic)))) {
        std::fwprintf(stderr, L"WIC unavailable\n");
        return 1;
    }
    int failures = 0;
    for (const MatDef& def : kMaterials) {
        if (!only.empty() && only != def.name) continue;
        DWORD t0 = GetTickCount();
        Maps src, built;
        if (def.source && !loadSet(srcDir, def.source, src)) {
            ++failures;
            continue;
        }
        const Maps* use = &src;
        if (def.kind == 3) {
            buildDrumPaint(src, built);
            use = &built;
        } else if (def.kind == 4) {
            if (!buildBoards(src, built)) {
                ++failures;
                continue;
            }
            use = &built;
        } else if (def.kind == 5) {
            buildBurlap(built);
            use = &built;
        } else if (def.kind == 6) {
            buildPaint(built);
            use = &built;
        } else if (def.kind == 1) {
            if (!buildCrate(src, built)) {
                std::fwprintf(stderr, L"crate assembly failed (plank detection)\n");
                ++failures;
                continue;
            }
            use = &built;
        } else if (def.kind == 2) {
            buildDoor(src, built);
            use = &built;
        }
        if (!writeMaterial(outDir, def.name, *use, def.gain, previewDir)) {
            std::fwprintf(stderr, L"failed to write %s\n", def.name);
            ++failures;
            continue;
        }
        if (!previewDir.empty()) {
            // A lit preview: albedo x AO x a low light from the upper left, to judge the relief.
            const Maps& m = *use;
            Img lit(m.albedo.w, m.albedo.h, 3);
            const float L[3] = {-0.55f, -0.45f, 0.70f};
            for (int i = 0; i < lit.w * lit.h; ++i) {
                const float* n = &m.normal.px[i * 3];
                float ndl = std::max(0.0f, n[0] * L[0] + n[1] * L[1] + n[2] * L[2]);
                float ao = m.ao.px[i];
                for (int k = 0; k < 3; ++k) lit.px[i * 3 + k] = toGam(toLin(m.albedo.px[i * 3 + k]) * def.gain[k] * ao * (0.25f + 1.1f * ndl));
            }
            savePng(previewDir + def.name + L"_lit.png", lit);
        }
        std::wprintf(L"  %-10s done in %.1f s\n", def.name, (GetTickCount() - t0) / 1000.0);
    }
    gWic->Release();
    CoUninitialize();
    std::wprintf(failures ? L"texbuild: %d failure(s)\n" : L"texbuild: all materials written\n", failures);
    return failures ? 1 : 0;
}
