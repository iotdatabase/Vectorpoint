// sndbuild: the game's ambient loops (sounds\amb_*.wav, see sounds/CREDITS.txt). Three are cut from CC0 recordings
// from OpenGameArt (traffic, birds, wind), two are synthesized here (a train going by on its rails, a street lamp's
// electrical hum). Every loop is mono 44.1 kHz 16-bit, its end crossfaded into its start so it repeats without a seam,
// and levelled to a quiet ambience (the game sets each one's volume on top).
//
//   build\tools\sndbuild.exe --src <folder with traffic.ogg, outdoor.ogg, wind.wav>
#include <cmath>
#include <cstdint>
#include <vector>

#include "common/toolkit.h"

#pragma warning(push, 0)
#define STB_VORBIS_NO_PUSHDATA_API
#include "stb/stb_vorbis.c"
#pragma warning(pop)

using namespace tk;

namespace {

constexpr int kRate = 44100;

struct Mono {
    std::vector<float> s;
    int rate = kRate;
};

Mono decodeOgg(const fs::path& p) {
    int ch = 0, rate = 0;
    short* data = nullptr;
    const int frames = stb_vorbis_decode_filename(pathStr(p).c_str(), &ch, &rate, &data);
    if (frames <= 0 || !data) fail("could not decode %s", pathStr(p).c_str());
    Mono m;
    m.rate = rate;
    m.s.resize(frames);
    for (int i = 0; i < frames; ++i) {
        float v = 0;
        for (int c = 0; c < ch; ++c) v += data[i * ch + c] / 32768.0f;
        m.s[i] = v / ch;
    }
    free(data);
    return m;
}

// RIFF WAVE, PCM 16 / 24-bit or 32-bit float.
Mono decodeWav(const fs::path& p) {
    const std::vector<uint8_t> b = readBytes(p);
    if (b.size() < 44 || std::memcmp(b.data(), "RIFF", 4) || std::memcmp(b.data() + 8, "WAVE", 4)) fail("%s is not a WAV file", pathStr(p).c_str());
    int fmt = 0, ch = 0, rate = 0, bits = 0;
    size_t off = 12;
    Mono m;
    while (off + 8 <= b.size()) {
        uint32_t len;
        std::memcpy(&len, b.data() + off + 4, 4);
        const uint8_t* c = b.data() + off + 8;
        if (!std::memcmp(b.data() + off, "fmt ", 4)) {
            fmt = c[0] | (c[1] << 8);
            ch = c[2] | (c[3] << 8);
            std::memcpy(&rate, c + 4, 4);
            bits = c[14] | (c[15] << 8);
            if (fmt == 0xFFFE && len >= 26) fmt = c[24] | (c[25] << 8);
        } else if (!std::memcmp(b.data() + off, "data", 4)) {
            const int bps = bits / 8;
            const size_t n = std::min<size_t>(len, b.size() - off - 8) / (bps * ch);
            m.rate = rate;
            m.s.resize(n);
            for (size_t i = 0; i < n; ++i) {
                float v = 0;
                for (int k = 0; k < ch; ++k) {
                    const uint8_t* q = c + (i * ch + k) * bps;
                    if (fmt == 3 && bits == 32) {
                        float f;
                        std::memcpy(&f, q, 4);
                        v += f;
                    } else if (bits == 16) {
                        v += (int16_t)(q[0] | (q[1] << 8)) / 32768.0f;
                    } else if (bits == 24) {
                        v += ((int32_t)((q[0] << 8) | (q[1] << 16) | (q[2] << 24)) >> 8) / 8388608.0f;
                    }
                }
                m.s[i] = v / ch;
            }
            return m;
        }
        off += 8 + len + (len & 1);
    }
    fail("%s has no audio data", pathStr(p).c_str());
}

std::vector<float> resample(const Mono& m) {
    if (m.rate == kRate) return m.s;
    const double step = (double)m.rate / kRate;
    std::vector<float> out((size_t)(m.s.size() / step));
    for (size_t i = 0; i < out.size(); ++i) {
        const double x = i * step;
        const size_t a = (size_t)x;
        const double f = x - a;
        out[i] = (float)(m.s[a] * (1 - f) + m.s[std::min(a + 1, m.s.size() - 1)] * f);
    }
    return out;
}

// `seconds` long from `start`, the following `fade` seconds blended into its beginning (seamless when repeated).
std::vector<float> loop(const std::vector<float>& s, double start, double seconds, double fade) {
    const size_t a = (size_t)(start * kRate), n = (size_t)(seconds * kRate), f = (size_t)(fade * kRate);
    if (a + n + f > s.size()) fail("recording too short for a %.0f s loop from %.0f s", seconds, start);
    std::vector<float> out(s.begin() + a, s.begin() + a + n);
    for (size_t i = 0; i < f; ++i) {
        const float t = (float)i / f, w = std::sin(t * 1.5707963f); // equal-power
        out[i] = out[i] * w + s[a + n + i] * std::cos(t * 1.5707963f);
    }
    return out;
}

// Removes the DC offset and levels the loop to `rmsDb`, with the peaks kept under -1 dB.
void level(std::vector<float>& s, double rmsDb) {
    double mean = 0;
    for (float v : s) mean += v;
    mean /= s.size();
    double e = 0, peak = 0;
    for (float& v : s) {
        v -= (float)mean;
        e += v * v;
        peak = std::max(peak, (double)std::fabs(v));
    }
    const double rms = std::sqrt(e / s.size());
    double g = std::pow(10.0, rmsDb / 20.0) / std::max(1e-9, rms);
    g = std::min(g, 0.891 / std::max(1e-9, peak));
    for (float& v : s) v = (float)(v * g);
}

void writeWav(const fs::path& p, const std::vector<float>& s) {
    Bytes b;
    const uint32_t dataBytes = (uint32_t)(s.size() * 2);
    b.raw("RIFF", 4);
    b.u32(36 + dataBytes);
    b.raw("WAVEfmt ", 8);
    b.u32(16);
    b.u16(1);
    b.u16(1);
    b.u32(kRate);
    b.u32(kRate * 2);
    b.u16(2);
    b.u16(16);
    b.raw("data", 4);
    b.u32(dataBytes);
    for (float v : s) b.u16((uint16_t)(int16_t)std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f));
    writeBytes(p, b.b);
    std::printf("  %-14s %5.1f s\n", pathStr(p.filename()).c_str(), s.size() / (double)kRate);
}

struct Rng {
    uint32_t x = 0x9E3779B9u;
    float next() {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        return (x >> 8) / 8388608.0f - 1.0f;
    }
};

// A freight train rolling by at a steady walking-pace distance: low rumble, wheel flats clacking over the rail joints
// in pairs (each bogie), a faint flange squeal. 16 s, a whole number of clack cycles so it loops.
std::vector<float> synthTrain() {
    const double T = 16.0;
    const size_t n = (size_t)(T * kRate);
    std::vector<float> s(n);
    Rng r;
    double lp1 = 0, lp2 = 0, brown = 0, sq = 0;
    const double cycle = 1.0; // a car's two bogies over a joint every second
    for (size_t i = 0; i < n; ++i) {
        const double t = (double)i / kRate;
        brown = brown * 0.995 + r.next() * 0.05;
        lp1 += (brown - lp1) * 0.02;
        lp2 += (lp1 - lp2) * 0.02;
        double v = lp2 * 6.0 + lp1 * 1.5;
        v *= 1.0 + 0.25 * std::sin(t * 2 * kPi / T * 4.0); // the cars' sway
        const double ph = std::fmod(t, cycle);
        for (double hit : {0.0, 0.13, 0.52, 0.65}) { // clack-clack ... clack-clack
            const double d = ph - hit;
            if (d >= 0 && d < 0.09) v += std::exp(-d * 60.0) * (0.55 * std::sin(d * 2 * kPi * 180.0) + 0.35 * r.next());
        }
        sq += (r.next() - sq) * 0.3;
        v += 0.015 * std::sin(t * 2 * kPi * 2350.0 + 3 * std::sin(t * 1.3)) * (0.6 + 0.4 * std::sin(t * 0.7));
        s[i] = (float)v;
    }
    return s;
}

// A sodium street lamp's ballast: 100 Hz mains hum with its harmonics and a slow waver. 4 s (whole cycles).
std::vector<float> synthHum() {
    const size_t n = (size_t)(4.0 * kRate);
    std::vector<float> s(n);
    Rng r;
    for (size_t i = 0; i < n; ++i) {
        const double t = (double)i / kRate;
        double v = 0.6 * std::sin(2 * kPi * 100 * t) + 0.3 * std::sin(2 * kPi * 200 * t) + 0.15 * std::sin(2 * kPi * 300 * t) +
                   0.08 * std::sin(2 * kPi * 400 * t + 0.4);
        v *= 0.85 + 0.15 * std::sin(2 * kPi * 0.5 * t);
        v += 0.02 * r.next();
        s[i] = (float)v;
    }
    return s;
}

}  // namespace

int main(int argc, char** argv) {
    const char* src = argValue(argc, argv, "--src");
    if (!src) fail("usage: sndbuild --src <folder with traffic.ogg, outdoor.ogg, wind.wav>");
    const fs::path out = projectRoot() / "sounds";
    const fs::path in(src);
    {
        std::vector<float> s = resample(decodeOgg(in / "traffic.ogg"));
        std::vector<float> l = loop(s, 1.0, std::min(24.0, s.size() / (double)kRate - 3.5), 1.5);
        level(l, -22.0);
        writeWav(out / "amb_traffic.wav", l);
    }
    {
        std::vector<float> s = resample(decodeOgg(in / "outdoor.ogg"));
        const double len = s.size() / (double)kRate;
        std::vector<float> l = loop(s, 0.0, std::min(30.0, len - 1.6), 1.5);
        level(l, -24.0);
        writeWav(out / "amb_birds.wav", l);
    }
    {
        std::vector<float> s = resample(decodeWav(in / "wind.wav"));
        std::vector<float> l = loop(s, 5.0, 24.0, 2.0);
        level(l, -24.0);
        writeWav(out / "amb_wind.wav", l);
    }
    {
        std::vector<float> l = synthTrain();
        level(l, -18.0);
        writeWav(out / "amb_train.wav", l);
    }
    {
        std::vector<float> l = synthHum();
        level(l, -26.0);
        writeWav(out / "amb_hum.wav", l);
    }
    std::printf("sndbuild: ambient loops written to %s\n", pathStr(out).c_str());
    return 0;
}
