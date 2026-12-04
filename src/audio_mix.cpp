#include "audio_mix.h"
#include <windows.h> // FindFirstFileA for SoundBank::loadDirectory
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <xmmintrin.h>

namespace us {

static constexpr float kFs = static_cast<float>(kAudioRate);
static constexpr float kDt = 1.0f / kFs;

// ---------------------------------------------------------------------------------------------------------
// Filters and noise
// ---------------------------------------------------------------------------------------------------------

Biquad Biquad::bandpass(float fc, float q, float fs) {
    float w0 = kTwoPi * fc / fs, alpha = std::sin(w0) / (2.0f * q), c = std::cos(w0), a0 = 1.0f + alpha;
    Biquad f;
    f.b0 = alpha / a0;
    f.b1 = 0.0f;
    f.b2 = -alpha / a0;
    f.a1 = -2.0f * c / a0;
    f.a2 = (1.0f - alpha) / a0;
    return f;
}

Biquad Biquad::lowpass(float fc, float q, float fs) {
    float w0 = kTwoPi * fc / fs, alpha = std::sin(w0) / (2.0f * q), c = std::cos(w0), a0 = 1.0f + alpha;
    Biquad f;
    f.b0 = (1.0f - c) * 0.5f / a0;
    f.b1 = (1.0f - c) / a0;
    f.b2 = f.b0;
    f.a1 = -2.0f * c / a0;
    f.a2 = (1.0f - alpha) / a0;
    return f;
}

Biquad Biquad::highpass(float fc, float q, float fs) {
    float w0 = kTwoPi * fc / fs, alpha = std::sin(w0) / (2.0f * q), c = std::cos(w0), a0 = 1.0f + alpha;
    Biquad f;
    f.b0 = (1.0f + c) * 0.5f / a0;
    f.b1 = -(1.0f + c) / a0;
    f.b2 = f.b0;
    f.a1 = -2.0f * c / a0;
    f.a2 = (1.0f - alpha) / a0;
    return f;
}

// One-pole lowpass coefficient for cutoff fc.
static float onePoleA(float fc) {
    fc = clampf(fc, 10.0f, 20000.0f);
    return 1.0f - std::exp(-kTwoPi * fc / kFs);
}
// Cheaper approximation for per-sample sweeps.
static inline float onePoleFast(float fc) {
    float w = kTwoPi * fc / kFs;
    return w / (1.0f + w);
}

static inline float rngWhite(uint32_t& r) {
    r = r * 1664525u + 1013904223u;
    return (static_cast<float>((r >> 8) & 0xFFFF) / 32768.0f) - 1.0f;
}
static inline float rng01(uint32_t& r) {
    r = r * 1664525u + 1013904223u;
    return static_cast<float>((r >> 8) & 0xFFFF) / 65535.0f;
}
// Fast exp for x <= 0 (relative error ~1e-5) and sin (error ~2e-4): the synthesized voices evaluate several
// envelopes and partials per sample, and std::exp / std::sin made a full mix cost most of a CPU core.
static inline float fastExp(float x) {
    if (x < -80.0f) return 0.0f;
    float y = x * 1.44269504f;
    int i = static_cast<int>(y);
    if (static_cast<float>(i) > y) --i;
    float f = y - static_cast<float>(i);
    float p = 1.0f + f * (0.69314718f + f * (0.24022650f + f * (0.05550411f + f * (0.00961813f + f * 0.00133336f))));
    int e = i + 127;
    if (e <= 0) return 0.0f;
    uint32_t bits = static_cast<uint32_t>(e) << 23;
    float scale;
    std::memcpy(&scale, &bits, 4);
    return p * scale;
}
static inline float fastSin(float x) {
    float k = x * (1.0f / kTwoPi);
    k = static_cast<float>(static_cast<int>(k + (k >= 0.0f ? 0.5f : -0.5f)));
    x -= k * kTwoPi;
    if (x > kPi * 0.5f) x = kPi - x;
    else if (x < -kPi * 0.5f) x = -kPi - x;
    float x2 = x * x;
    return x * (1.0f + x2 * (-0.16666667f + x2 * (0.0083333310f + x2 * -0.00019840874f)));
}
static inline float bump(float tt, float atk, float dec) {
    return tt <= 0.0f ? 0.0f : (1.0f - fastExp(-tt / atk)) * fastExp(-tt / dec);
}
static inline float smooth01(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
// Three inharmonic partials of a struck plate or bar.
static inline float modal(float f, float decay, float t) {
    if (t <= 0.0f) return 0.0f;
    float atk = 1.0f - fastExp(-t / 0.0004f);
    return atk * (fastSin(kTwoPi * f * t) * fastExp(-t / decay) +
                  0.55f * fastSin(kTwoPi * f * 2.76f * t) * fastExp(-t / (decay * 0.6f)) +
                  0.30f * fastSin(kTwoPi * f * 5.40f * t) * fastExp(-t / (decay * 0.35f)));
}
// Grit grains (sand, debris, gear): sparse random impulses with a short decay.
static inline float grains(AudioVoice& v, float density, float white) {
    float r = rng01(v.rng);
    if (r < density) v.grain = std::min(1.6f, v.grain + 0.45f + 0.55f * rng01(v.rng));
    v.grain *= v.grainDecay;
    return v.crunch.process(white) * v.grain;
}

// ---------------------------------------------------------------------------------------------------------
// Synthesized voices
// ---------------------------------------------------------------------------------------------------------

static float synthNext(AudioVoice& v) {
    if (v.t < 0.0f) { // scheduled to start a moment later (second foot of a landing)
        v.t += kDt;
        return 0.0f;
    }
    if (v.t >= v.dur) return 0.0f;
    const float t = v.t;
    float progress = t / std::max(0.001f, v.dur);
    float env = (1.0f - progress);
    env = env * env;

    float white = rngWhite(v.rng);
    v.lpState += v.filterAlpha * (white - v.lpState);
    float osc = 0.0f; // tone, gunshot body, explosion, flashbang ring
    if (v.kind >= 1 && v.kind <= 4) osc = fastSin(kTwoPi * lerpf(v.freq0, v.freq1, progress) * t);

    float s = 0.0f;
    switch (v.kind) {
    case 0: s = v.lpState * env; break;
    case 1: s = osc * env; break;
    case 2: {
        // Gunshot: broadband muzzle transient, punchy low body, filtered noise crack, action noise.
        float bodyEnv = fastExp(-t * 36.0f);
        float crackEnv = fastExp(-t * 18.0f);
        float trans = white * fastExp(-t / 0.0016f);
        float mech = v.tap.process(white) * fastExp(-t / 0.012f);
        s = osc * bodyEnv * 0.65f + v.lpState * crackEnv * 0.9f + trans * 0.55f + mech * 0.45f;
        break;
    }
    case 3: {
        // Explosion with a deep rumble underneath.
        v.lp1 += 0.004f * (white - v.lp1);
        s = (osc * 0.55f + v.lpState * 0.85f) * env + v.lp1 * 12.0f * fastExp(-t * 2.2f);
        break;
    }
    case 4: {
        float fade = clampf(1.0f - progress, 0.0f, 1.0f);
        s = osc * fade * 0.65f;
        break;
    }
    case 5: {
        // Footstep. Smooth attacks everywhere (no clicks): the heel lands, then the ball of the foot.
        float heel = bump(t, 0.004f, v.heelDecay);
        float ball = bump(t - v.delay, 0.006f, v.ballDecay) * v.aux;
        float weight = heel + 0.8f * ball;
        float thud = v.body.process(white) * heel * v.freq0;
        float tapS = v.tap.process(white) * bump(t, 0.0025f, 0.014f) * v.freq0 * 0.55f;
        float r = rng01(v.rng);
        if (r < v.filterAlpha * weight) v.grain = std::min(1.6f, v.grain + 0.45f + 0.55f * rng01(v.rng));
        v.grain *= v.grainDecay;
        float grit = v.crunch.process(white) * v.grain * v.freq1;
        float roll = v.scuff.process(white) * ball * 0.9f;
        if (v.aux2 > 0.0f && r > 1.0f - 0.0009f * v.aux2 * weight) v.kit += 0.25f;
        v.kit *= 0.985f;
        float kitN = v.kitBand.process(white) * v.kit * 0.5f;
        s = thud + tapS + grit + roll + kitN;
        if (v.ringGain > 0.0f) { // metal floors and hollow crates ring under the boot
            float tb = t - v.delay;
            s += (modal(v.ringF, v.ringDecay, t) + modal(v.ringF * 1.06f, v.ringDecay, tb) * v.aux * 0.7f) * v.ringGain;
        }
        break;
    }
    case 6: {
        // A supersonic round passing close: the N-wave crack, a hiss, then the whizz falling in pitch.
        float n = t < 0.0007f ? (1.0f - 2.0f * t / 0.0007f) : 0.0f;
        float hiss = v.tap.process(white) * fastExp(-t / 0.004f);
        float wt = t - 0.002f;
        float wenv = (wt > 0.0f && wt < 0.17f) ? fastSin(kPi * wt / 0.17f) : 0.0f;
        wenv *= wenv;
        float fc = lerpf(v.freq0, v.freq1, clampf(wt / 0.17f, 0.0f, 1.0f));
        v.lp1 += onePoleFast(fc) * (white - v.lp1);
        v.lp2 += onePoleFast(fc * 0.45f) * (white - v.lp2);
        s = n * 0.9f + hiss * 0.8f + (v.lp1 - v.lp2) * wenv * 1.6f * v.aux;
        break;
    }
    case 7: {
        // Mechanical click: a metal part striking (rings), a lower body clack, optional second click and slide.
        float e1 = bump(t, 0.0003f, 0.0018f);
        float tb = t - v.delay;
        float e2 = (v.aux > 0.0f && tb > 0.0f) ? bump(tb, 0.0003f, 0.0018f) * v.aux : 0.0f;
        float ex = white * (e1 + e2);
        float r1 = v.tap.process(ex), r2 = v.crunch.process(ex), lo = v.body.process(ex);
        float slide = v.aux2 > 0.0f ? v.scuff.process(white) * bump(t, 0.010f, 0.030f) * v.aux2 : 0.0f;
        s = (r1 * 1.6f + r2 * 1.0f + lo * 1.3f + slide * 0.6f) * 2.5f;
        break;
    }
    case 8: {
        // Bullet impact, by surface.
        float e = white * bump(t, 0.0002f, v.heelDecay);
        switch (v.variant) {
        case SurfMetal: s = v.tap.process(e) * 1.5f + modal(v.ringF, v.ringDecay, t) * v.ringGain; break;
        case SurfWood:
            s = v.tap.process(e) * 2.0f + v.body.process(e) * 2.5f + modal(v.ringF, v.ringDecay, t) * v.ringGain;
            break;
        case SurfDirt:
            s = v.body.process(white) * bump(t, 0.001f, 0.03f) * 1.2f +
                grains(v, v.filterAlpha * fastExp(-t / 0.06f), white) * 1.4f;
            break;
        case SurfTile:
            s = v.tap.process(e) * 2.4f + modal(v.ringF, v.ringDecay, t) * v.ringGain +
                grains(v, v.filterAlpha * fastExp(-t / 0.05f), white) * 0.4f;
            break;
        case SurfFlesh:
            s = v.body.process(white) * bump(t, 0.0015f, 0.03f) * 1.6f +
                fastSin(kTwoPi * 110.0f * t) * bump(t, 0.002f, 0.04f) * 0.8f;
            break;
        default: // concrete / stone: a sharp crack, a dull body and falling debris
            s = v.tap.process(e) * 2.2f + v.body.process(white) * bump(t, 0.001f, 0.018f) * 0.8f +
                grains(v, v.filterAlpha * fastExp(-t / 0.07f), white) * 0.8f;
            break;
        }
        break;
    }
    case 9: {
        // A body hitting the floor: knees, then the torso, then gear settling.
        float th = bump(t, 0.003f, 0.05f) + bump(t - v.delay, 0.003f, 0.07f) * 1.3f;
        s = v.body.process(white) * th * 3.2f + fastSin(kTwoPi * 75.0f * t) * th * 0.4f;
        float window = (t > 0.03f && t < 0.45f) ? 1.0f : 0.0f;
        s += grains(v, 0.004f * window, white) * 0.5f;
        break;
    }
    case 10: {
        // Whoosh: a band of noise rising then falling (grenade throw, knife swing).
        float wenv = fastSin(kPi * progress);
        wenv = wenv * std::sqrt(std::max(0.0f, wenv));
        float sweep = progress < 0.5f ? progress * 2.0f : 2.0f - progress * 2.0f;
        float fc = lerpf(v.freq0, v.freq1, sweep);
        v.lp1 += onePoleFast(fc) * (white - v.lp1);
        v.lp2 += onePoleFast(fc * 0.4f) * (white - v.lp2);
        s = (v.lp1 - v.lp2) * wenv * 5.5f;
        break;
    }
    case 12: {
        // Electric motor: a buzzy tone (odd harmonics) gliding from freq0 to freq1, with arcing crackle.
        const float f = v.freq0 * std::pow(std::max(1.0f, v.freq1) / std::max(1.0f, v.freq0), progress);
        v.phase += f * kDt;
        v.phase -= std::floor(v.phase);
        const float ph = kTwoPi * v.phase;
        const float buzz = fastSin(ph) + 0.35f * fastSin(3.0f * ph) + 0.18f * fastSin(5.0f * ph) + 0.08f * fastSin(7.0f * ph);
        float win;
        if (v.variant == 0) win = fastSin(kPi * progress); // whir
        else if (v.variant == 1) win = clampf(std::min(progress, 1.0f - progress) * 4.0f, 0.0f, 1.0f); // hum
        else win = clampf(t / 0.02f, 0.0f, 1.0f) * std::pow(1.0f - progress, 1.6f); // power-down
        if (v.aux > 0.0f && rng01(v.rng) < v.aux * (1.0f - progress)) v.grain = 0.8f + 0.6f * rng01(v.rng);
        v.grain *= 0.93f;
        s = buzz * win * 0.5f + v.tap.process(white) * v.grain * 1.4f;
        break;
    }
    case 13: {
        // Metal parts clanking down: a few strikes, each a click and a ring, the later ones quieter, over a low thump.
        for (int k = 0; k < v.variant; ++k) {
            const float tk = t - v.delay * k * (1.0f + 0.35f * k);
            if (tk <= 0.0f) break;
            const float g = std::pow(0.62f, static_cast<float>(k));
            const float f = v.ringF * (1.0f + v.aux2 * ((k * 37 % 7) - 3) * 0.06f);
            s += (v.crunch.process(white * bump(tk, 0.0002f, 0.0025f)) * 1.8f + modal(f, v.ringDecay, tk) * 0.6f) * g;
        }
        s += v.body.process(white) * bump(t, 0.003f, 0.05f) * v.aux * 2.6f;
        break;
    }
    case 11: {
        // Distant report: a dull low boom, then echoes coming back off buildings.
        float e = bump(t, 0.004f, 0.09f) + 0.45f * bump(t - 0.13f, 0.01f, 0.12f) + 0.28f * bump(t - 0.29f, 0.015f, 0.16f) +
                  0.16f * bump(t - 0.50f, 0.02f, 0.20f);
        v.lp1 += onePoleFast(v.freq0) * (white - v.lp1);
        v.lp2 += onePoleFast(v.freq0 * 0.35f) * (v.lp1 - v.lp2);
        float thump = fastSin(kTwoPi * v.freq1 * t) * bump(t, 0.003f, 0.05f);
        s = (v.lp1 * 0.8f + v.lp2 * 2.6f) * e * 2.2f + thump * 0.5f;
        break;
    }
    case 14: {
        // Dynamic weather audio synthesis: 0 rain bed, 1 sandstorm wind howl, 2 rolling thunder, 3 wet puddle splash.
        if (v.variant == 0) {
            // Smooth Hann-tapered seamless overlapping rain shower + crisp stochastic raindrop ticks (muffled indoors).
            const float fade = clampf(std::min(t, v.dur - t) / 0.45f, 0.0f, 1.0f);
            const float win = fade * fade * (3.0f - 2.0f * fade);
            const float muf = clampf(v.aux, 0.0f, 1.0f);
            v.lp1 += onePoleFast(lerpf(6200.0f, 520.0f, muf)) * (white - v.lp1);
            v.lp2 += onePoleFast(lerpf(980.0f, 260.0f, muf)) * (v.lp1 - v.lp2);
            if (rng01(v.rng) < lerpf(0.014f, 0.003f, muf)) v.grain = 0.55f + 0.65f * rng01(v.rng);
            v.grain *= 0.90f;
            float drop = v.tap.process(white) * v.grain * lerpf(1.35f, 0.18f, muf);
            s = (v.lp1 * lerpf(0.58f, 0.22f, muf) + v.lp2 * 0.62f + drop) * win;
        } else if (v.variant == 1) {
            // Sandstorm howling wind gust + fine blowing grit hiss (muffled smoothly indoors).
            const float fade = clampf(std::min(t, v.dur - t) / 0.55f, 0.0f, 1.0f);
            const float win = fade * fade * (3.0f - 2.0f * fade);
            const float muf = clampf(v.aux, 0.0f, 1.0f);
            float gust = 0.62f + 0.38f * fastSin(kTwoPi * (progress * 1.5f + v.phase));
            v.lp1 += onePoleFast(lerpf(360.0f + 220.0f * gust, 160.0f, muf)) * (white - v.lp1);
            float howl = v.tap.process(white) * gust * lerpf(1.45f, 0.45f, muf);
            float grit = v.crunch.process(white) * (0.35f + 0.65f * gust) * lerpf(0.55f, 0.06f, muf);
            s = (v.lp1 * 1.45f + howl + grit) * win;
        } else if (v.variant == 2) {
            // Rolling stereo thunder: jagged initial sky crack followed by multi-peak sub-bass rolling echoes.
            const float crack = bump(t, 0.004f, 0.11f) + 0.52f * bump(t - 0.14f, 0.008f, 0.14f);
            const float roll = bump(t - 0.05f, 0.08f, 0.85f) + 0.68f * bump(t - 0.55f, 0.14f, 1.15f) +
                               0.42f * bump(t - 1.35f, 0.18f, 1.45f) + 0.22f * bump(t - 2.35f, 0.22f, 1.50f);
            const float muf = clampf(v.aux, 0.0f, 1.0f);
            v.lp1 += onePoleFast(lerpf(1150.0f, 340.0f, muf)) * (white - v.lp1);
            v.lp2 += onePoleFast(lerpf(95.0f, 68.0f, muf)) * (v.lp1 - v.lp2);
            float sub = fastSin(kTwoPi * (44.0f - 12.0f * progress) * t) * roll * 0.55f;
            s = (v.lp1 * crack * lerpf(1.65f, 0.45f, muf) + v.lp2 * roll * 4.2f + sub) * (1.0f - 0.35f * muf);
        } else {
            // Wet puddle footstep splash: crisp slapping water burst + tiny trailing water droplets.
            const float e = bump(t, 0.003f, 0.042f) + 0.35f * bump(t - 0.032f, 0.006f, 0.055f);
            if (rng01(v.rng) < 0.025f * (1.0f - progress)) v.grain = 0.65f + 0.5f * rng01(v.rng);
            v.grain *= 0.92f;
            s = (v.tap.process(white) * e * 1.4f + v.crunch.process(white) * (e * 0.9f + v.grain * 0.65f));
        }
        break;
    }
    case 15: {
        // AAA Tactical Combat Foley: Kevlar hit/shatter, kill confirm punch, outdoor urban slapback echo, suppressor, radio, flare.
        if (v.variant == 0) {
            // Kevlar armor absorb thud: tight damped low-mid body punch + stiff woven aramid crunch.
            const float th = fastSin(kTwoPi * lerpf(280.0f, 110.0f, progress) * t) * bump(t, 0.002f, 0.032f);
            const float cr = v.tap.process(white) * bump(t, 0.002f, 0.024f);
            s = th * 0.95f + cr * 1.15f;
        } else if (v.variant == 1) {
            // Ceramic ballistic plate shatter: unmistakable dual-stage brittle snap + crisp micro-shard cascade!
            const float snap = bump(t, 0.0015f, 0.022f) + 0.72f * bump(t - 0.026f, 0.002f, 0.038f);
            const float ring = fastSin(kTwoPi * 2950.0f * t) * bump(t, 0.001f, 0.028f) +
                               0.65f * fastSin(kTwoPi * 4420.0f * t) * bump(t - 0.020f, 0.0015f, 0.040f);
            if (rng01(v.rng) < 0.045f * (1.0f - progress)) v.grain = 0.75f + 0.45f * rng01(v.rng);
            v.grain *= 0.91f;
            s = v.tap.process(white) * (snap * 1.65f + v.grain * 0.95f) + v.crunch.process(white) * snap * 1.1f + ring * 0.48f;
        } else if (v.variant == 2) {
            // Kill-confirm tactile bass thump + crisp rising harmonic chime.
            const float punch = fastSin(kTwoPi * lerpf(135.0f, 52.0f, progress) * t) * bump(t, 0.002f, 0.048f);
            const float ch1 = fastSin(kTwoPi * 880.0f * t) * bump(t, 0.002f, 0.055f);
            const float ch2 = fastSin(kTwoPi * 1320.0f * t) * bump(t - 0.032f, 0.003f, 0.075f);
            s = punch * 0.90f + ch1 * 0.28f + ch2 * 0.34f;
        } else if (v.variant == 3) {
            // Outdoor urban gunfire slapback echo tail: staggered architectural canyon reflections fading smoothly.
            const float e = 0.65f * bump(t - 0.08f, 0.012f, 0.13f) + 0.48f * bump(t - 0.21f, 0.018f, 0.18f) +
                            0.28f * bump(t - 0.37f, 0.024f, 0.24f);
            v.lp1 += onePoleFast(lerpf(980.0f, 240.0f, progress)) * (white - v.lp1);
            v.lp2 += onePoleFast(220.0f) * (v.lp1 - v.lp2);
            s = (v.lp1 * 0.95f + v.lp2 * 2.15f) * e * 1.85f;
        } else if (v.variant == 4) {
            // Quick-attach suppressor metallic thread ratchet + positive locking detent click.
            const float r1 = bump(t, 0.0015f, 0.014f) + 0.85f * bump(t - 0.042f, 0.0015f, 0.014f) +
                             0.85f * bump(t - 0.084f, 0.0015f, 0.014f);
            const float lock = bump(t - 0.128f, 0.0015f, 0.028f);
            const float ping = fastSin(kTwoPi * 3650.0f * t) * lock * 0.55f + fastSin(kTwoPi * 1850.0f * t) * r1 * 0.35f;
            s = v.tap.process(white) * (r1 * 1.15f + lock * 1.45f) + ping;
        } else if (v.variant == 5) {
            // Military VHF tactical radio push-to-talk squelch burst + brief roger tone.
            const float sq = bump(t, 0.002f, 0.032f) + 0.72f * bump(t - 0.078f, 0.002f, 0.024f);
            const float beep = fastSin(kTwoPi * 1950.0f * t) * bump(t - 0.036f, 0.003f, 0.038f);
            s = v.tap.process(white) * sq * 1.1f + beep * 0.42f;
        } else if (v.variant == 6) {
            // Road flare striker scratch + bright magnesium hiss ignition!
            const float strike = bump(t, 0.003f, 0.036f);
            const float hiss = bump(t - 0.032f, 0.016f, 0.28f);
            if (rng01(v.rng) < 0.06f * hiss) v.grain = 0.6f + 0.5f * rng01(v.rng);
            v.grain *= 0.88f;
            s = v.tap.process(white) * (strike * 1.55f + hiss * 0.95f) + v.crunch.process(white) * (hiss * 0.72f + v.grain * 0.85f);
        } else {
            // Physical shell-casing surface bounce clink: modal dual-harmonic brass ping (concrete/metal/tile) or hollow
            // plastic hull / muted wood & dirt tap.
            const float hit1 = bump(t, 0.0008f, v.ringDecay);
            const float hit2 = 0.42f * bump(t - v.delay, 0.0009f, v.ringDecay * 0.75f);
            const float env = hit1 + hit2;
            const float m1 = fastSin(kTwoPi * v.freq0 * t);
            const float m2 = fastSin(kTwoPi * v.freq1 * t);
            const float clink = (m1 * 0.62f + m2 * 0.38f) * env * v.ringGain;
            const float imp = v.tap.process(white) * (bump(t, 0.0007f, 0.009f) + 0.38f * bump(t - v.delay, 0.0007f, 0.007f)) * v.aux;
            s = clink + imp;
        }
        break;
    }
    case 16: {
        // Realistic 3-phase glass shatter: plate crack + crystal modes (0), mid-air shard cascade (1), floor tinkle scatter (2).
        if (v.variant == 0) {
            // Explosive high-energy plate fracture snap + dense inharmonic crystal plate modes (1.9..9.4 kHz).
            const float snap = bump(t, 0.00018f, 0.0085f) + 0.58f * bump(t - 0.009f, 0.0003f, 0.016f);
            static constexpr float kModes[7] = {1.00f, 1.48f, 1.99f, 2.61f, 3.32f, 4.05f, 4.92f};
            static constexpr float kDec[7] = {0.068f, 0.056f, 0.048f, 0.042f, 0.036f, 0.030f, 0.025f};
            float modes = 0.0f;
            for (int m = 0; m < 7; ++m) {
                const float fm = v.freq0 * kModes[m];
                modes += modal(fm, kDec[m], t) * (0.28f - 0.022f * m);
            }
            const float grit = v.tap.process(white) * snap * 2.25f + v.crunch.process(white) * bump(t, 0.001f, 0.045f) * 1.35f;
            s = grit + modes * 1.15f;
        } else if (v.variant == 1) {
            // Mid-air cascading shard collisions: 7 staggered sharp crystal chimes & crackling collisions.
            static constexpr float kOff[7] = {0.000f, 0.022f, 0.051f, 0.088f, 0.132f, 0.186f, 0.252f};
            static constexpr float kMul[7] = {1.00f, 1.34f, 0.86f, 1.62f, 1.18f, 1.88f, 1.45f};
            for (int k = 0; k < 7; ++k) {
                const float tk = t - kOff[k];
                if (tk <= 0.0f) break;
                const float amp = (1.0f - 0.08f * k);
                const float f1 = v.freq0 * kMul[k];
                const float f2 = f1 * 1.63f;
                const float ping = (modal(f1, 0.026f, tk) * 0.65f + modal(f2, 0.018f, tk) * 0.35f);
                const float tick = v.crunch.process(white * bump(tk, 0.00015f, 0.0032f)) * 1.45f;
                s += (ping * 0.72f + tick) * amp;
            }
        } else {
            // Floor-landing glass shard tinkles & skitter: delicate high-frequency crystal drops settling on concrete/tile.
            static constexpr float kDrop[6] = {0.000f, 0.042f, 0.095f, 0.168f, 0.262f, 0.380f};
            static constexpr float kPitch[6] = {1.00f, 1.29f, 0.91f, 1.54f, 1.17f, 1.72f};
            for (int k = 0; k < 6; ++k) {
                const float tk = t - kDrop[k];
                if (tk <= 0.0f) break;
                const float amp = std::pow(0.80f, static_cast<float>(k));
                const float f1 = v.freq0 * kPitch[k];
                const float f2 = f1 * 1.47f;
                const float ting = modal(f1, 0.020f, tk) * 0.68f + modal(f2, 0.013f, tk) * 0.32f;
                const float click = v.tap.process(white * bump(tk, 0.00012f, 0.0022f)) * 0.95f;
                s += (ting * 0.62f + click) * amp;
            }
        }
        break;
    }
    default: break;
    }
    v.t += kDt;
    return s;
}

// An electric motor: variant 0 a whir, 1 a steady hum, 2 a power-down (see AudioVoice).
AudioVoice servoVoice(int variant, float dur, float f0, float f1, float crackle, uint32_t seed, float g) {
    AudioVoice v;
    v.kind = 12;
    v.variant = variant;
    v.dur = dur;
    v.freq0 = f0;
    v.freq1 = f1;
    v.aux = crackle;
    v.tap = Biquad::bandpass(3800.0f, 1.2f);
    v.rng = seed | 1u;
    v.gainL = v.gainR = g;
    return v;
}


// Metal clanking down: `hits` strikes `gap` apart ringing at `ring` Hz, over a low thump.
AudioVoice clankVoice(int hits, float gap, float ring, float decay, float thump, float spread, uint32_t seed, float g) {
    AudioVoice v;
    v.kind = 13;
    v.variant = hits;
    v.delay = gap;
    v.ringF = ring;
    v.ringDecay = decay;
    v.aux = thump;
    v.aux2 = spread;
    v.dur = gap * hits * (1.0f + 0.35f * hits) + decay * 4.0f + 0.05f;
    v.crunch = Biquad::bandpass(ring * 3.1f, 2.0f);
    v.body = Biquad::lowpass(150.0f, 0.8f);
    v.rng = seed | 1u;
    v.gainL = v.gainR = g;
    return v;
}


AudioVoice weatherVoice(int variant, float dur, float muffle, uint32_t seed, float g) {
    AudioVoice v;
    v.kind = 14;
    v.variant = variant;
    v.dur = dur;
    v.aux = clampf(muffle, 0.0f, 1.0f);
    v.rng = seed | 1u;
    v.phase = rng01(v.rng);
    if (variant == 0) {
        v.tap = Biquad::bandpass(2800.0f + 900.0f * rng01(v.rng), 1.4f);
    } else if (variant == 1) {
        v.tap = Biquad::bandpass(420.0f + 220.0f * rng01(v.rng), 3.4f);
        v.crunch = Biquad::bandpass(3600.0f + 1200.0f * rng01(v.rng), 1.1f);
    } else if (variant == 3) {
        v.tap = Biquad::bandpass(1350.0f + 450.0f * rng01(v.rng), 1.2f);
        v.crunch = Biquad::bandpass(4200.0f + 1400.0f * rng01(v.rng), 1.0f);
    }
    v.gainL = v.gainR = g;
    return v;
}


AudioVoice tacticalVoice(int variant, uint32_t seed, float g) {
    AudioVoice v;
    v.kind = 15;
    v.variant = variant;
    v.rng = seed | 1u;
    switch (variant) {
    case 0: // Kevlar armor absorb thud
        v.dur = 0.095f;
        v.tap = Biquad::bandpass(1050.0f, 1.3f);
        break;
    case 1: // Ceramic armor plate shatter
        v.dur = 0.22f;
        v.tap = Biquad::bandpass(3600.0f, 1.1f);
        v.crunch = Biquad::bandpass(5400.0f, 1.6f);
        break;
    case 2: // Kill-confirm bass punch + chime
        v.dur = 0.165f;
        break;
    case 3: // Outdoor urban gunfire slapback echo tail
        v.dur = 0.68f;
        break;
    case 4: // Suppressor metallic ratchet & detent
        v.dur = 0.19f;
        v.tap = Biquad::bandpass(2900.0f, 2.2f);
        break;
    case 5: // Military VHF radio squelch chirp
        v.dur = 0.13f;
        v.tap = Biquad::bandpass(2100.0f, 2.8f);
        break;
    default: // Road flare striker & magnesium hiss
        v.dur = 0.38f;
        v.tap = Biquad::bandpass(2400.0f, 1.0f);
        v.crunch = Biquad::bandpass(5200.0f, 0.9f);
        break;
    }
    v.gainL = v.gainR = g;
    return v;
}

AudioVoice shellClinkVoice(int surface, bool shotgun, uint32_t seed, float g) {
    AudioVoice v;
    v.kind = 15;
    v.variant = 7;
    v.rng = seed | 1u;
    const float j = 0.92f + 0.16f * rng01(v.rng);
    v.delay = 0.042f + 0.028f * rng01(v.rng);
    if (shotgun) {
        // Hollow polymer 12-gauge hull + subtle brass base tick.
        v.freq0 = (surface == SurfDirt ? 780.0f : 1680.0f) * j;
        v.freq1 = (surface == SurfDirt ? 1420.0f : 3120.0f) * j;
        v.ringDecay = surface == SurfDirt ? 0.012f : 0.022f;
        v.ringGain = surface == SurfDirt ? 0.28f : 0.58f;
        v.aux = surface == SurfDirt ? 0.45f : 0.95f;
        v.tap = Biquad::bandpass(surface == SurfDirt ? 900.0f : 2400.0f, 1.4f);
    } else if (surface == SurfMetal) {
        v.freq0 = 5950.0f * j;
        v.freq1 = 9180.0f * j;
        v.ringDecay = 0.046f;
        v.ringGain = 1.05f;
        v.aux = 0.85f;
        v.tap = Biquad::bandpass(4800.0f, 1.5f);
    } else if (surface == SurfTile) {
        v.freq0 = 6400.0f * j;
        v.freq1 = 9850.0f * j;
        v.ringDecay = 0.036f;
        v.ringGain = 0.95f;
        v.aux = 0.78f;
        v.tap = Biquad::bandpass(5200.0f, 1.6f);
    } else if (surface == SurfWood) {
        v.freq0 = 3100.0f * j;
        v.freq1 = 5250.0f * j;
        v.ringDecay = 0.019f;
        v.ringGain = 0.52f;
        v.aux = 0.88f;
        v.tap = Biquad::bandpass(2100.0f, 1.3f);
    } else if (surface == SurfDirt) {
        v.freq0 = 1350.0f * j;
        v.freq1 = 2400.0f * j;
        v.ringDecay = 0.011f;
        v.ringGain = 0.22f;
        v.aux = 0.65f;
        v.tap = Biquad::bandpass(1150.0f, 1.1f);
    } else { // SurfConcrete / Asphalt / Sandstone
        v.freq0 = 5250.0f * j;
        v.freq1 = 8150.0f * j;
        v.ringDecay = 0.032f;
        v.ringGain = 0.88f;
        v.aux = 0.82f;
        v.tap = Biquad::bandpass(4200.0f, 1.5f);
    }
    v.dur = v.delay + v.ringDecay * 4.5f + 0.02f;
    v.gainL = v.gainR = g;
    return v;
}

AudioVoice glassShatterVoice(int phase, uint32_t seed, float g) {
    AudioVoice v;
    v.kind = 16;
    v.variant = std::clamp(phase, 0, 2);
    v.rng = seed | 1u;
    const float j = 0.90f + 0.22f * rng01(v.rng);
    if (v.variant == 0) {
        v.dur = 0.28f;
        v.freq0 = 1880.0f * j;
        v.tap = Biquad::bandpass(4600.0f * j, 0.95f);
        v.crunch = Biquad::bandpass(7200.0f * j, 1.35f);
    } else if (v.variant == 1) {
        v.dur = 0.44f;
        v.freq0 = 3350.0f * j;
        v.crunch = Biquad::bandpass(6400.0f * j, 1.45f);
    } else {
        v.dur = 0.56f;
        v.freq0 = 4650.0f * j;
        v.tap = Biquad::bandpass(7600.0f * j, 1.75f);
    }
    v.gainL = v.gainR = g;
    return v;
}


// ---------------------------------------------------------------------------------------------------------
// WAV files and the sound bank
// ---------------------------------------------------------------------------------------------------------

static uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}
static uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

bool decodeWav(const std::vector<uint8_t>& b, SoundClip& out, std::string* err) {
    auto fail = [&](const char* m) {
        if (err) *err = m;
        return false;
    };
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WAVE", 4) != 0)
        return fail("not a RIFF/WAVE file");
    size_t p = 12;
    int fmtTag = 0, ch = 0, rate = 0, bits = 0;
    bool haveFmt = false;
    const uint8_t* data = nullptr;
    size_t dataLen = 0;
    while (p + 8 <= b.size()) {
        const uint8_t* c = b.data() + p;
        uint32_t len = rd32(c + 4);
        size_t body = p + 8;
        size_t avail = b.size() - body;
        size_t clen = std::min<size_t>(len, avail);
        if (std::memcmp(c, "fmt ", 4) == 0 && clen >= 16) {
            fmtTag = rd16(c + 8);
            ch = rd16(c + 10);
            rate = static_cast<int>(rd32(c + 12));
            bits = rd16(c + 22);
            if (fmtTag == 0xFFFE && clen >= 40) fmtTag = rd16(c + 8 + 24); // WAVE_FORMAT_EXTENSIBLE sub-format
            haveFmt = true;
        } else if (std::memcmp(c, "data", 4) == 0) {
            data = c + 8;
            dataLen = clen;
        }
        if (len > avail) break;
        p = body + len + (len & 1u);
    }
    if (!haveFmt) return fail("no fmt chunk");
    if (!data) return fail("no data chunk");
    if (ch < 1 || ch > 8 || rate < 4000 || rate > 192000) return fail("unsupported channel count or sample rate");
    if (fmtTag == 1) {
        if (bits != 8 && bits != 16 && bits != 24 && bits != 32) return fail("unsupported PCM bit depth");
    } else if (fmtTag == 3) {
        if (bits != 32) return fail("unsupported float bit depth");
    } else {
        return fail("unsupported (compressed) WAV format");
    }
    const int bps = bits / 8;
    const size_t frameBytes = static_cast<size_t>(bps) * ch;
    const size_t frames = dataLen / frameBytes;
    if (frames == 0) return fail("empty data chunk");
    auto sampleAt = [&](const uint8_t* s) -> float {
        if (fmtTag == 3) {
            float f;
            std::memcpy(&f, s, 4);
            return std::isfinite(f) ? clampf(f, -1.0f, 1.0f) : 0.0f;
        }
        switch (bits) {
        case 8: return (static_cast<int>(s[0]) - 128) / 128.0f;
        case 16: return static_cast<int16_t>(rd16(s)) / 32768.0f;
        case 24: {
            int32_t v = static_cast<int32_t>(s[0] | (s[1] << 8) | (s[2] << 16));
            if (v & 0x800000) v |= ~0xFFFFFF;
            return v / 8388608.0f;
        }
        default: return static_cast<int32_t>(rd32(s)) / 2147483648.0f;
        }
    };
    out.channels = ch >= 2 ? 2 : 1;
    out.rate = rate;
    out.data.resize(frames * out.channels);
    for (size_t f = 0; f < frames; ++f) {
        const uint8_t* fr = data + f * frameBytes;
        if (out.channels == 1) {
            out.data[f] = sampleAt(fr);
        } else {
            out.data[f * 2] = sampleAt(fr);
            out.data[f * 2 + 1] = sampleAt(fr + bps);
        }
    }
    return true;
}

bool loadWavFile(const std::string& path, SoundClip& out, std::string* err) {
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) {
        if (err) *err = "cannot open file";
        return false;
    }
    std::vector<uint8_t> bytes;
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (n > 0 && n < 64L * 1024 * 1024) {
        bytes.resize(static_cast<size_t>(n));
        if (std::fread(bytes.data(), 1, bytes.size(), f) != bytes.size()) bytes.clear();
    }
    std::fclose(f);
    if (bytes.empty()) {
        if (err) *err = "empty or unreadable file";
        return false;
    }
    return decodeWav(bytes, out, err);
}

int SoundBank::loadDirectory(const std::string& dirIn) {
    std::string dir = dirIn;
    if (!dir.empty() && dir.back() != '\\' && dir.back() != '/') dir += '\\';
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "*.wav").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int loaded = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::string file = fd.cFileName;
        SoundClip clip;
        std::string err;
        if (!loadWavFile(dir + file, clip, &err)) {
            std::string msg = "Vectorpoint: skipped sound " + file + ": " + err + "\n";
            OutputDebugStringA(msg.c_str());
            continue;
        }
        std::string name = file.substr(0, file.size() - 4);
        for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        // "name_01" / "name_2" are variations of "name".
        size_t us = name.find_last_of('_');
        if (us != std::string::npos && us > 0 && us + 1 < name.size()) {
            bool digits = true;
            for (size_t i = us + 1; i < name.size(); ++i) digits = digits && std::isdigit(static_cast<unsigned char>(name[i]));
            if (digits) name.resize(us);
        }
        clip.name = name;
        add(name, std::move(clip));
        ++loaded;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return loaded;
}

void SoundBank::add(const std::string& name, SoundClip clip) {
    groups_[name].clips.push_back(std::make_unique<SoundClip>(std::move(clip)));
}

bool SoundBank::has(const std::string& name) const {
    auto it = groups_.find(name);
    return it != groups_.end() && !it->second.clips.empty();
}

int SoundBank::variations(const std::string& name) const {
    auto it = groups_.find(name);
    return it == groups_.end() ? 0 : static_cast<int>(it->second.clips.size());
}

const SoundClip* SoundBank::pick(std::initializer_list<std::string> names, uint32_t& rng) {
    for (const std::string& n : names) {
        auto it = groups_.find(n);
        if (it == groups_.end() || it->second.clips.empty()) continue;
        Group& g = it->second;
        int count = static_cast<int>(g.clips.size());
        int i = 0;
        if (count > 1) {
            rng = rng * 1664525u + 1013904223u;
            if (g.last >= 0) {
                i = static_cast<int>((rng >> 8) % static_cast<uint32_t>(count - 1));
                if (i >= g.last) ++i;
            } else {
                i = static_cast<int>((rng >> 8) % static_cast<uint32_t>(count));
            }
        }
        g.last = i;
        return g.clips[i].get();
    }
    return nullptr;
}

std::vector<std::string> SoundBank::names() const {
    std::vector<std::string> out;
    for (const auto& kv : groups_) out.push_back(kv.first);
    std::sort(out.begin(), out.end());
    return out;
}

// ---------------------------------------------------------------------------------------------------------
// Reverb
// ---------------------------------------------------------------------------------------------------------

static const int kFdnLens[8] = {1031, 1153, 1259, 1381, 1499, 1621, 1747, 1873};
// Tail level: with `wet` 0.4 a short burst's first 250 ms of tail sits ~11 dB under the direct sound.
static constexpr float kOutGain = 2.0f;

Reverb::Reverb() {
    for (int i = 0; i < N; ++i) line_[i].assign(kFdnLens[i], 0.0f);
    pre_.assign(kAudioRate / 5, 0.0f);
    ap_[0].assign(225, 0.0f);
    ap_[1].assign(341, 0.0f);
    setParams(1.0f, 0.5f);
}

void Reverb::clear() {
    for (int i = 0; i < N; ++i) {
        std::fill(line_[i].begin(), line_[i].end(), 0.0f);
        lp_[i] = 0.0f;
    }
    std::fill(pre_.begin(), pre_.end(), 0.0f);
    for (auto& a : ap_) std::fill(a.begin(), a.end(), 0.0f);
}

void Reverb::setParams(float rt60, float damping) {
    rt60 = clampf(rt60, 0.1f, 6.0f);
    for (int i = 0; i < N; ++i) g_[i] = std::pow(10.0f, -3.0f * static_cast<float>(kFdnLens[i]) / (kFs * rt60));
    dampA_ = onePoleA(lerpf(11000.0f, 1600.0f, clampf(damping, 0.0f, 1.0f)));
}

void Reverb::process(float in, float early, float earlyDelay, float& outL, float& outR) {
    const int preSize = static_cast<int>(pre_.size());
    pre_[prePos_] = in;
    auto tap = [&](float sec) {
        int d = std::clamp(static_cast<int>(sec * kFs), 1, preSize - 1);
        int i = prePos_ - d;
        if (i < 0) i += preSize;
        return pre_[i];
    };
    float x = tap(earlyDelay);
    float eL = (tap(earlyDelay * 0.55f) * 0.9f + tap(earlyDelay * 1.15f) * 0.6f + tap(earlyDelay * 1.9f) * 0.35f) * early;
    float eR = (tap(earlyDelay * 0.70f) * 0.85f + tap(earlyDelay * 1.40f) * 0.55f + tap(earlyDelay * 2.3f) * 0.3f) * early;
    prePos_ = (prePos_ + 1) % preSize;

    // Two allpass diffusers smear the onset so the tail does not start with a flutter.
    for (int k = 0; k < 2; ++k) {
        float& cell = ap_[k][apPos_[k]];
        float y = cell - 0.6f * x;
        cell = x + 0.6f * y;
        x = y;
        apPos_[k] = (apPos_[k] + 1) % static_cast<int>(ap_[k].size());
    }

    float s[N];
    for (int i = 0; i < N; ++i) s[i] = line_[i][pos_[i]];
    float wl = s[0] + s[2] + s[4] + s[6];
    float wr = s[1] + s[3] + s[5] + s[7];
    for (int i = 0; i < N; ++i) {
        lp_[i] += dampA_ * (s[i] - lp_[i]);
        s[i] = lp_[i] * g_[i];
    }
    // Hadamard mixing (fast Walsh-Hadamard transform), normalised.
    for (int h = 1; h < N; h *= 2) {
        for (int i = 0; i < N; i += h * 2) {
            for (int j = i; j < i + h; ++j) {
                float a = s[j], b = s[j + h];
                s[j] = a + b;
                s[j + h] = a - b;
            }
        }
    }
    for (int i = 0; i < N; ++i) {
        line_[i][pos_[i]] = s[i] * 0.35355339f + x * ((i & 1) ? -0.5f : 0.5f);
        pos_[i] = (pos_[i] + 1) % static_cast<int>(line_[i].size());
    }
    outL = wl * kOutGain + eL;
    outR = wr * kOutGain + eR;
}

// ---------------------------------------------------------------------------------------------------------
// Mixer
// ---------------------------------------------------------------------------------------------------------

static const float kRearA = 1.0f - std::exp(-kTwoPi * 2500.0f / kFs);
static const float kShadowA = 1.0f - std::exp(-kTwoPi * 1500.0f / kFs);

AudioMixer::AudioMixer() { voices_.reserve(kMaxVoices + 32); }

void AudioMixer::play(const VoiceDesc& d) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (pending_.size() < 256) pending_.push_back(d);
}

void AudioMixer::cancelTag(int tag) {
    if (tag == 0) return;
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.erase(std::remove_if(pending_.begin(), pending_.end(), [&](const VoiceDesc& d) { return d.tag == tag; }),
                   pending_.end());
    cancelled_.push_back(tag);
}

void AudioMixer::setListener(const ListenerState& l) {
    std::lock_guard<std::mutex> lock(mutex_);
    listenerIn_ = l;
}

void AudioMixer::setEnvironment(const Environment& e) {
    std::lock_guard<std::mutex> lock(mutex_);
    envIn_ = e;
}

void AudioMixer::setDeafen(float amount, float seconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!deafNew_ || amount > deafIn_) {
        deafIn_ = clampf(amount, 0.0f, 1.0f);
        deafSecondsIn_ = std::max(0.1f, seconds);
        deafNew_ = true;
    }
}

void AudioMixer::setVolumes(float master, float effects, float ui, bool muted) {
    std::lock_guard<std::mutex> lock(mutex_);
    masterIn_ = clampf(master, 0.0f, 1.0f);
    fxIn_ = clampf(effects, 0.0f, 1.0f);
    uiIn_ = clampf(ui, 0.0f, 1.0f);
    mutedIn_ = muted;
}

void AudioMixer::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.clear();
    clearIn_ = true;
}

int AudioMixer::activeVoices() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return voiceCount_ + static_cast<int>(pending_.size());
}

AudioMixer::Targets AudioMixer::targetsFor(Voice& v, const ListenerState& l) const {
    Targets t{};
    t.hfL = t.hfR = t.rearHf = 1.0f;
    t.muffleA = 1.0f;
    t.muffle = false;
    float busSend = v.d.bus == AudioBus::Ui ? 0.0f : v.d.reverbSend;
    if (!v.d.spatial || !l.valid) {
        t.gL = v.d.panL;
        t.gR = v.d.panR;
        t.send = busSend;
        return t;
    }
    Vec3 d = v.d.pos - l.pos;
    float dist = length(d);
    Vec3 dir = dist > 1e-3f ? d / dist : Vec3{0.0f, 0.0f, 1.0f};
    float rx = std::cos(l.yaw), rz = -std::sin(l.yaw);
    float fx = std::sin(l.yaw), fz = std::cos(l.yaw);
    float lat = clampf(dir.x * rx + dir.z * rz, -1.0f, 1.0f);
    float front = dir.x * fx + dir.z * fz;
    lat *= clampf(dist / 0.7f, 0.0f, 1.0f); // inside the head everything is centred

    float o = clampf(v.d.occlusion, 0.0f, 1.0f);
    float ref = std::max(0.1f, v.d.refDist);
    float g = ref / std::max(ref, dist);
    float fade = 1.0f - smooth01(v.d.maxDist * 0.8f, v.d.maxDist, dist);
    float rear = clampf(-front, 0.0f, 1.0f);
    // CS2 multi-band wall transmission: material lowGain keeps muffled bass thump through concrete/wood.
    const float occGain = (o > 0.001f && v.d.occCutoffHz > 1.0f) ? clampf(v.d.occLowGain, 0.16f, 1.0f) : lerpf(1.0f, 0.3f, o);
    float gDir = g * fade * occGain * lerpf(1.0f, 0.86f, rear);
    // Level difference: never fully hard-panned, the far ear still hears it.
    t.gL = gDir * std::sqrt(0.5f * (1.0f - 0.78f * lat));
    t.gR = gDir * std::sqrt(0.5f * (1.0f + 0.78f * lat));
    // Time difference (Woodworth): up to ~0.65 ms, the far ear hears it later.
    float th = std::asin(lat);
    float itd = (0.0875f / 343.0f) * (th + std::sin(th)) * kFs;
    t.dL = itd > 0.0f ? itd : 0.0f;
    t.dR = itd < 0.0f ? -itd : 0.0f;
    // Head shadow: the far ear loses the highs.
    float sh = std::fabs(lat);
    t.hfL = lat > 0.0f ? lerpf(1.0f, 0.32f, sh) : 1.0f;
    t.hfR = lat < 0.0f ? lerpf(1.0f, 0.32f, sh) : 1.0f;
    // Behind you sounds duller than in front (the outer ear shades it).
    t.rearHf = lerpf(1.0f, 0.42f, rear);
    // Air absorption with distance, and material-aware wall lowpass cutoff in between.
    float fcAir = 20000.0f * std::exp(-dist / 55.0f);
    float fcOcc = (o > 0.001f) ? (v.d.occCutoffHz > 1.0f ? v.d.occCutoffHz : lerpf(16000.0f, 520.0f, std::pow(o, 0.6f))) : 20000.0f;
    float fc = std::min(fcAir, fcOcc);
    t.muffle = fc < 17500.0f;
    t.muffleA = onePoleA(fc);
    // The room's reflections fall off slower than the direct sound, so distant sounds are more reverberant.
    float gRev = std::sqrt(std::min(1.0f, ref / std::max(ref, dist))) * fade;
    t.send = busSend * (1.0f + 1.3f * clampf(dist / 35.0f, 0.0f, 1.0f)) * gRev * lerpf(1.0f, 0.7f, o);
    return t;
}

static inline float hermite(float xm1, float x0, float x1, float x2, float t) {
    float c = (x1 - xm1) * 0.5f;
    float v = x0 - x1;
    float w = c + v;
    float a = w + v + (x2 - x0) * 0.5f;
    float bNeg = w + a;
    return (((a * t) - bNeg) * t + c) * t + x0;
}

float AudioMixer::nextMono(Voice& v) {
    float s;
    if (v.d.clip) {
        const SoundClip& c = *v.d.clip;
        int n = c.frames();
        int i = static_cast<int>(v.cursor);
        if (i >= n - 1) {
            v.done = true;
            return 0.0f;
        }
        float fr = static_cast<float>(v.cursor - i);
        auto at = [&](int k) {
            k = std::clamp(k, 0, n - 1);
            return c.channels == 1 ? c.data[k] : 0.5f * (c.data[k * 2] + c.data[k * 2 + 1]);
        };
        s = hermite(at(i - 1), at(i), at(i + 1), at(i + 2), fr);
        v.cursor += static_cast<double>(c.rate) / kFs * v.d.pitch;
    } else {
        AudioVoice& a = v.d.synth;
        if (a.t >= a.dur) {
            v.done = true;
            return 0.0f;
        }
        s = synthNext(a) * 0.5f * (a.gainL + a.gainR);
    }
    return s * v.d.gain;
}

void AudioMixer::nextStereo(Voice& v, float& l, float& r) {
    if (v.d.clip) {
        const SoundClip& c = *v.d.clip;
        int n = c.frames();
        int i = static_cast<int>(v.cursor);
        if (i >= n - 1) {
            v.done = true;
            l = r = 0.0f;
            return;
        }
        float fr = static_cast<float>(v.cursor - i);
        auto at = [&](int k, int ch) {
            k = std::clamp(k, 0, n - 1);
            return c.channels == 1 ? c.data[k] : c.data[k * 2 + ch];
        };
        l = hermite(at(i - 1, 0), at(i, 0), at(i + 1, 0), at(i + 2, 0), fr);
        r = c.channels == 1 ? l : hermite(at(i - 1, 1), at(i, 1), at(i + 1, 1), at(i + 2, 1), fr);
        v.cursor += static_cast<double>(c.rate) / kFs * v.d.pitch;
    } else {
        AudioVoice& a = v.d.synth;
        if (a.t >= a.dur) {
            v.done = true;
            l = r = 0.0f;
            return;
        }
        float s = synthNext(a);
        l = s * a.gainL;
        r = s * a.gainR;
    }
    l *= v.d.gain;
    r *= v.d.gain;
}

void AudioMixer::render(float* out, int frames) {
    // Decaying filters and reverb lines reach denormal floats, which are many times slower to process:
    // flush them to zero while mixing (and restore the caller's setting afterwards).
    const unsigned int savedCsr = _mm_getcsr();
    _mm_setcsr(savedCsr | 0x8040u); // FTZ | DAZ
    renderBlock(out, frames);
    _mm_setcsr(savedCsr);
}

void AudioMixer::renderBlock(float* out, int frames) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (clearIn_) {
            voices_.clear();
            reverb_.clear();
            clearIn_ = false;
        }
        for (int tag : cancelled_) {
            for (Voice& v : voices_) {
                if (v.d.tag == tag && v.delayLeft > 0.0f) v.done = true;
            }
        }
        cancelled_.clear();
        for (const VoiceDesc& d : pending_) {
            Voice v;
            v.d = d;
            v.delayLeft = d.startDelay;
            if (d.duckTrigger > 0.01f) duckEnv_ = std::max(duckEnv_, clampf(d.duckTrigger, 0.0f, 1.0f));
            voices_.push_back(v);
        }
        pending_.clear();
        listener_ = listenerIn_;
        env_ = envIn_;
        if (deafNew_) {
            if (deafIn_ > deaf_) {
                deaf_ = deafIn_;
                deafRate_ = deafIn_ / deafSecondsIn_;
            }
            deafNew_ = false;
            deafIn_ = 0.0f;
        }
        master_ = masterIn_;
        fx_ = fxIn_;
        ui_ = uiIn_;
        muted_ = mutedIn_;
        voiceCount_ = static_cast<int>(voices_.size());
    }

    if (muted_ || master_ <= 0.0005f) {
        std::memset(out, 0, sizeof(float) * 2 * frames);
        voices_.clear();
        masterSmooth_ = 0.0f;
        return;
    }

    // Voice stealing: drop the least important, quietest voices when too many are playing.
    if (static_cast<int>(voices_.size()) > kMaxVoices) {
        auto level = [&](const Voice& v) {
            float g = v.d.gain;
            if (v.d.spatial && listener_.valid) {
                float dist = length(v.d.pos - listener_.pos);
                g *= v.d.refDist / std::max(v.d.refDist, dist) * lerpf(1.0f, 0.3f, v.d.occlusion);
            }
            return static_cast<float>(v.d.priority) * 10.0f + std::min(g, 9.0f);
        };
        while (static_cast<int>(voices_.size()) > kMaxVoices) {
            size_t worst = 0;
            float worstScore = 1e9f;
            for (size_t i = 0; i < voices_.size(); ++i) {
                float sc = level(voices_[i]);
                if (sc < worstScore) {
                    worstScore = sc;
                    worst = i;
                }
            }
            voices_.erase(voices_.begin() + static_cast<std::ptrdiff_t>(worst));
        }
    }

    // Room acoustics follow the listener smoothly (walking through a doorway blends, it does not jump).
    {
        float k = 1.0f - std::exp(-static_cast<float>(frames) / (kFs * 0.35f));
        if (!envInit_) {
            envSmooth_ = env_;
            envInit_ = true;
        }
        envSmooth_.reverbTime += (env_.reverbTime - envSmooth_.reverbTime) * k;
        envSmooth_.wet += (env_.wet - envSmooth_.wet) * k;
        envSmooth_.damping += (env_.damping - envSmooth_.damping) * k;
        envSmooth_.earlyDelay += (env_.earlyDelay - envSmooth_.earlyDelay) * k;
        envSmooth_.early += (env_.early - envSmooth_.early) * k;
        reverb_.setParams(envSmooth_.reverbTime, envSmooth_.damping);
    }

    // CS2 dynamic mixer ducking: explosions & close loud gunfire smoothly duck ambient/weather beds (380 ms release).
    const float duckDecay = std::exp(-static_cast<float>(frames) / (kFs * 0.38f));
    const float duckBedGain = lerpf(1.0f, 0.28f, std::max(duckEnv_, deaf_ * 0.85f));
    duckEnv_ *= duckDecay;

    const float kRel = 1.0f - std::exp(-1.0f / (kFs * 0.12f));
    constexpr int kSub = 64;
    float fxL[kSub], fxR[kSub], uiL[kSub], uiR[kSub], send[kSub];
    for (int base = 0; base < frames; base += kSub) {
        const int n = std::min(kSub, frames - base);
        std::fill(fxL, fxL + n, 0.0f);
        std::fill(fxR, fxR + n, 0.0f);
        std::fill(uiL, uiL + n, 0.0f);
        std::fill(uiR, uiR + n, 0.0f);
        std::fill(send, send + n, 0.0f);

        for (Voice& v : voices_) {
            if (v.done) continue;
            Targets tg = targetsFor(v, listener_);
            if (v.d.duckable) {
                tg.gL *= duckBedGain;
                tg.gR *= duckBedGain;
                tg.send *= duckBedGain;
            }
            if (!v.primed) {
                v.gL = tg.gL;
                v.gR = tg.gR;
                v.dL = tg.dL;
                v.dR = tg.dR;
                v.send = tg.send;
                v.primed = true;
            }
            const float inv = 1.0f / static_cast<float>(n);
            const float dgL = (tg.gL - v.gL) * inv, dgR = (tg.gR - v.gR) * inv;
            const float ddL = (tg.dL - v.dL) * inv, ddR = (tg.dR - v.dR) * inv;
            const float dsend = (tg.send - v.send) * inv;
            v.hfL = tg.hfL;
            v.hfR = tg.hfR;
            v.rearHf = tg.rearHf;
            v.muffle = tg.muffle;
            v.muffleA = tg.muffleA;
            float* oL = v.d.bus == AudioBus::Ui ? uiL : fxL;
            float* oR = v.d.bus == AudioBus::Ui ? uiR : fxR;
            const bool spatial = v.d.spatial && listener_.valid;

            for (int i = 0; i < n && !v.done; ++i) {
                if (v.delayLeft > 0.0f) {
                    v.delayLeft -= kDt;
                } else if (spatial) {
                    float x = nextMono(v);
                    if (v.muffle) {
                        v.lpA += v.muffleA * (x - v.lpA);
                        v.lpB += v.muffleA * (v.lpA - v.lpB);
                        x = v.lpB;
                    }
                    v.rearLp += kRearA * (x - v.rearLp);
                    x = v.rearLp + (x - v.rearLp) * v.rearHf;
                    send[i] += x * v.send;
                    v.hist[v.histPos] = x;
                    auto readDelayed = [&](float delay) {
                        float p = static_cast<float>(v.histPos) - delay + 64.0f; // >= 0, so truncation floors
                        int i0 = static_cast<int>(p);
                        float fr = p - static_cast<float>(i0);
                        float s0 = v.hist[i0 & 63], s1 = v.hist[(i0 + 1) & 63];
                        return s0 + (s1 - s0) * fr;
                    };
                    float yl = readDelayed(v.dL);
                    float yr = readDelayed(v.dR);
                    v.histPos = (v.histPos + 1) & 63;
                    v.shL += kShadowA * (yl - v.shL);
                    yl = v.shL + (yl - v.shL) * v.hfL;
                    v.shR += kShadowA * (yr - v.shR);
                    yr = v.shR + (yr - v.shR) * v.hfR;
                    oL[i] += yl * v.gL;
                    oR[i] += yr * v.gR;
                } else {
                    float l, r;
                    nextStereo(v, l, r);
                    send[i] += (l + r) * 0.5f * v.send;
                    oL[i] += l * v.gL;
                    oR[i] += r * v.gR;
                }
                v.gL += dgL;
                v.gR += dgR;
                v.dL += ddL;
                v.dR += ddR;
                v.send += dsend;
            }
            if (!v.done) {
                v.gL = tg.gL;
                v.gR = tg.gR;
                v.dL = tg.dL;
                v.dR = tg.dR;
                v.send = tg.send;
            }
        }
        voices_.erase(std::remove_if(voices_.begin(), voices_.end(), [](const Voice& v) { return v.done; }), voices_.end());

        // Deafness (flashbang, explosion close by) muffles the world but not the interface.
        deaf_ = std::max(0.0f, deaf_ - deafRate_ * static_cast<float>(n) * kDt);
        const float deafA = onePoleA(lerpf(18000.0f, 380.0f, deaf_));
        const float deafGain = lerpf(1.0f, 0.3f, deaf_);
        const float m0 = masterSmooth_;
        const float m1 = masterSmooth_ + (master_ - masterSmooth_) * 0.25f;
        masterSmooth_ = m1;

        for (int i = 0; i < n; ++i) {
            float rl, rr;
            reverb_.process(send[i], envSmooth_.early, envSmooth_.earlyDelay, rl, rr);
            float el = fxL[i] + rl * envSmooth_.wet;
            float er = fxR[i] + rr * envSmooth_.wet;
            if (deaf_ > 0.001f) {
                deafLpL_[0] += deafA * (el - deafLpL_[0]);
                deafLpL_[1] += deafA * (deafLpL_[0] - deafLpL_[1]);
                deafLpR_[0] += deafA * (er - deafLpR_[0]);
                deafLpR_[1] += deafA * (deafLpR_[0] - deafLpR_[1]);
                el = deafLpL_[1] * deafGain;
                er = deafLpR_[1] * deafGain;
            } else {
                deafLpL_[0] = deafLpL_[1] = el;
                deafLpR_[0] = deafLpR_[1] = er;
            }
            float m = m0 + (m1 - m0) * (static_cast<float>(i) / static_cast<float>(n));
            float L = (el * fx_ + uiL[i] * ui_) * m;
            float R = (er * fx_ + uiR[i] * ui_) * m;
            if (!std::isfinite(L) || !std::isfinite(R)) {
                L = R = 0.0f;
                reverb_.clear();
            }
            // Peak limiter: instant attack, 120 ms release, so loud moments get quieter instead of distorting.
            float peak = std::max(std::fabs(L), std::fabs(R));
            float target = peak > 0.9f ? 0.9f / peak : 1.0f;
            if (target < limEnv_) limEnv_ = target;
            else limEnv_ += (target - limEnv_) * kRel;
            L = clampf(L * limEnv_, -1.0f, 1.0f);
            R = clampf(R * limEnv_, -1.0f, 1.0f);
            out[(base + i) * 2] = L;
            out[(base + i) * 2 + 1] = R;
        }
    }
}

} // namespace us
