#include "bc.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

#include "toolkit.h"

namespace tk {

namespace {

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

// Principal-axis endpoints, then two least-squares refinements (four-colour mode only).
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

// One 8-value alpha block (BC3's alpha, BC4), values 0..255, with a small search around the extremes.
void alphaBlock(const float v[16], uint8_t* out) {
    float lo = 255.0f, hi = 0.0f;
    for (int i = 0; i < 16; ++i) {
        lo = std::min(lo, v[i]);
        hi = std::max(hi, v[i]);
    }
    int r0 = std::clamp(static_cast<int>(std::lround(hi)), 0, 255);
    int r1 = std::clamp(static_cast<int>(std::lround(lo)), 0, 255);
    uint8_t bestIdx[16] = {};
    int b0 = r0, b1 = r1;
    if (r0 != r1) {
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

float toLin(float v) { return std::pow(v, 2.2f); }
float toGam(float v) { return std::pow(std::max(v, 0.0f), 1.0f / 2.2f); }

}  // namespace

std::vector<uint8_t> compressBC(const Image& img, bool alpha) {
    const int bw = std::max(1, (img.w + 3) / 4), bh = std::max(1, (img.h + 3) / 4);
    const int blockBytes = alpha ? 16 : 8;
    std::vector<uint8_t> data(static_cast<size_t>(bw) * bh * blockBytes);
    const unsigned threads = std::max(1u, std::thread::hardware_concurrency());
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; ++t)
        pool.emplace_back([&, t] {
            for (int by = static_cast<int>(t); by < bh; by += static_cast<int>(threads))
                for (int bx = 0; bx < bw; ++bx) {
                    float px[16][3], a[16];
                    for (int i = 0; i < 16; ++i) {
                        const int x = std::min(bx * 4 + (i & 3), img.w - 1), y = std::min(by * 4 + (i >> 2), img.h - 1);
                        const uint8_t* p = img.at(x, y);
                        for (int k = 0; k < 3; ++k) px[i][k] = p[k] / 255.0f;
                        a[i] = p[3];
                    }
                    uint8_t* out = &data[(static_cast<size_t>(by) * bw + bx) * blockBytes];
                    if (alpha) {
                        alphaBlock(a, out);
                        bc1Block(px, out + 8);
                    } else {
                        bc1Block(px, out);
                    }
                }
        });
    for (auto& th : pool) th.join();
    return data;
}

Image halfSize(const Image& s) {
    Image d;
    d.w = std::max(1, s.w / 2);
    d.h = std::max(1, s.h / 2);
    d.px.resize(static_cast<size_t>(d.w) * d.h * 4);
    for (int y = 0; y < d.h; ++y)
        for (int x = 0; x < d.w; ++x) {
            float c[4] = {0, 0, 0, 0};
            for (int k = 0; k < 4; ++k) {
                const uint8_t* p = s.at(std::min(x * 2 + (k & 1), s.w - 1), std::min(y * 2 + (k >> 1), s.h - 1));
                for (int ch = 0; ch < 3; ++ch) c[ch] += toLin(p[ch] / 255.0f) * 0.25f;
                c[3] += p[3] * 0.25f;
            }
            uint8_t* o = d.at(x, y);
            for (int ch = 0; ch < 3; ++ch) o[ch] = static_cast<uint8_t>(std::clamp(std::lround(toGam(c[ch]) * 255.0f), 0L, 255L));
            o[3] = static_cast<uint8_t>(std::clamp(std::lround(c[3]), 0L, 255L));
        }
    return d;
}

void writeCompressedDds(const std::string& path, Image img, bool alpha) {
    // Block-compressed textures need sizes in multiples of 4.
    const int w4 = std::max(4, (img.w + 3) / 4 * 4), h4 = std::max(4, (img.h + 3) / 4 * 4);
    if (w4 != img.w || h4 != img.h) img = resizeBox(img, w4, h4);
    std::vector<std::vector<uint8_t>> levels;
    Image cur = img;
    while (true) {
        levels.push_back(compressBC(cur, alpha));
        if (cur.w <= 4 && cur.h <= 4) break;
        cur = halfSize(cur);
        if (cur.w < 4 || cur.h < 4) break;
    }
    uint32_t hdr[31] = {};
    hdr[0] = 124;
    hdr[1] = 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | 0x80000;  // caps, height, width, pixelformat, mipcount, linearsize
    hdr[2] = static_cast<uint32_t>(img.h);
    hdr[3] = static_cast<uint32_t>(img.w);
    hdr[4] = static_cast<uint32_t>(levels[0].size());
    hdr[6] = static_cast<uint32_t>(levels.size());
    hdr[18] = 32;   // pixel format size
    hdr[19] = 0x4;  // DDPF_FOURCC
    std::memcpy(&hdr[20], alpha ? "DXT5" : "DXT1", 4);
    hdr[26] = 0x1000 | 0x8 | 0x400000;  // texture, complex, mipmap
    Bytes out;
    out.raw("DDS ", 4);
    out.raw(hdr, sizeof(hdr));
    for (const auto& l : levels) out.raw(l.data(), l.size());
    writeBytes(u8path(path), out.b);
}

}  // namespace tk
