#include "renderer.h"
#include "level.h"
#include <d3dcompiler.h>
#include <wincodec.h>
#include <dxgi1_2.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <thread>

namespace us {

template <typename T>
static void safeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

static const char* kShaderSrc = R"(
cbuffer DrawCb : register(b0) {
    row_major float4x4 World;
    row_major float4x4 ViewProj;
    row_major float4x4 NormalMat;
    row_major float4x4 LightViewProj;
    float4 Color;
    float4 CamPos;   // w = unlit
    float4 Fog;      // x start, y end, z textured, w static shadow factor
    float4 SunDir;   // w = sample the dynamic shadow map
    float4 Mtl;      // x specular, y gloss, z rim, w ambient scale
    float4 Amb[6];   // ambient cube from the light probes: +X -X +Y -Y +Z -Z (linear)
    float4 Extra;    // x emissive strength, y unlit brightness, z sun intensity
    float4 Surf;     // world: x material maps bound, y ground variation, z normal strength
};
Texture2D Tex : register(t0);
SamplerState Smp : register(s0);
Texture2D<float> ShadowMap : register(t1);
SamplerComparisonState ShadowSmp : register(s1);
Texture2D<float> SpotShadowMap : register(t12);
Texture2D Lightmap : register(t2);
SamplerState LmSmp : register(s2);
Texture2D AoTex : register(t3); // screen-space ambient occlusion (r) and sun contact shadow (g)
Texture2D NormalTex : register(t4); // world material: tangent-space normal XY (DirectX orientation)
Texture2D RaoTex : register(t5);    // world material: roughness (r), ambient occlusion (g)

static const float3 DefaultSunTint = float3(1.0, 0.92, 0.80);
static const float3 DefaultFogColor = float3(0.62, 0.68, 0.78);
static const float PI = 3.14159265;

// 2-cascade shadow far matrix, dynamic local point lights, tactical weapon flashlight spotlight, and lighting mood.
cbuffer LightCb : register(b5) {
    row_major float4x4 LightViewProjFar;
    float4 LightMeta; // x numDynLights, y nearCascadeHalfU (0.5 when 2-cascade active, 0 legacy), z 1/shadowW, w 1/shadowH
    float4 DynPos[16]; // xyz world pos, w = 1 / max(range, 0.01)
    float4 DynCol[16]; // rgb linear HDR color * intensity
    float4 SpotPos;    // xyz tactical flashlight origin, w = 1/range (0 when off)
    float4 SpotDir;    // xyz unit forward dir, w = cos(outerCone)
    float4 SpotCol;    // rgb HDR beam color, w = 1 / max(cos(inner) - cos(outer), 1e-3)
    float4 MoodSun;    // rgb dynamic sun/moon tint, w = sun intensity scale (0 = default daylight)
    float4 MoodFog;    // rgb dynamic fog color, w = mood id (0 day, 1 golden, 2 overcast, 3 night)
    float4 Weather;    // x mode (0 Clear, 1 Rain & Puddles, 2 Sandstorm, 3 Mist), y wetness (0..1), z time (s), w cloudShadow (0..1)
    row_major float4x4 SpotViewProj; // real-time perspective shadow projection for the active tactical flashlight
    float4 SpotShadowMeta;           // x spotShadowActive (0/1), y 1/spotShadowSize, z heightFogBaseY, w heightFogBoost (0 on toon)
    float4 AoCapsules[12];           // xyz standing character feet pos, w capsule radius (aoproxy_splat contact AO)
    float4 SmokeClouds[6];           // xyz active volumetric smoke center, w radius * fade (soft smoke ground shadow)
    float4 ProxyMeta;                // x numAoCapsules, y numSmokeClouds, z 0, w 0
};

float3 getSunTint() { return MoodSun.w > 0.001 ? MoodSun.rgb : DefaultSunTint; }
float getSunScale() { return MoodSun.w > 0.001 ? MoodSun.w : 1.0; }
float3 getFogColor() { return MoodSun.w > 0.001 ? MoodFog.rgb : DefaultFogColor; }

float hash12(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}
float vnoise(float2 p) {
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(hash12(i), hash12(i + float2(1, 0)), u.x), lerp(hash12(i + float2(0, 1)), hash12(i + float2(1, 1)), u.x), u.y);
}
float fbm(float2 p) {
    float s = 0.0, a = 0.5;
    [unroll] for (int k = 0; k < 5; ++k) {
        s += a * vnoise(p);
        p = mul(float2x2(1.6, 1.2, -1.2, 1.6), p);
        a *= 0.5;
    }
    return s;
}

// Moving ground-projected volumetric cloud shadows aligned with SunDir and sky cloud drift.
float cloudShadowAt(float3 wpos) {
    if (Weather.w <= 0.001) return 1.0;
    float2 p = wpos.xz - SunDir.xz * (wpos.y / max(SunDir.y, 0.24));
    float2 uv = p * 0.015 + float2(Weather.z * 0.022, Weather.z * 0.009);
    float c = vnoise(uv) * 0.62 + vnoise(uv * 2.35 + 5.7) * 0.38;
    float shade = smoothstep(0.44, 0.78, c);
    return lerp(1.0, 1.0 - Weather.w, shade);
}

// CS2-style Character Capsule Contact AO (aoproxy_splat) + Volumetric Smoke Soft Ground Shadows.
void evalProxyAoAndSmoke(float3 wpos, float3 n, out float capAo, out float smokeSh) {
    capAo = 1.0;
    smokeSh = 1.0;
    int nCaps = min(12, (int)(ProxyMeta.x + 0.5));
    [loop] for (int c = 0; c < nCaps; ++c) {
        float3 feet = AoCapsules[c].xyz;
        float rad = AoCapsules[c].w;
        float dy = wpos.y - feet.y;
        if (dy > -0.25 && dy < 1.70) {
            float2 dxz = wpos.xz - feet.xz;
            float r2 = dot(dxz, dxz);
            float maxR = rad * 2.15;
            if (r2 < maxR * maxR) {
                float d = sqrt(max(r2, 1e-5));
                // Ground contact splat beneath boots/knees (strongest on upward-facing floor surfaces).
                float floorW = smoothstep(-0.08, 0.55, n.y) * smoothstep(0.45, -0.02, dy) * smoothstep(-0.24, -0.01, dy);
                float bootOcc = (1.0 - smoothstep(rad * 0.18, rad * 1.45, d)) * floorW * 0.42;
                // Subtle torso/shoulder wall-proximity ambient bounce occlusion.
                float wallW = (1.0 - abs(n.y)) * smoothstep(-0.05, 0.20, dy) * smoothstep(1.68, 1.15, dy);
                float sideOcc = (1.0 - smoothstep(rad * 0.55, maxR, d)) * wallW * 0.18;
                capAo = min(capAo, 1.0 - max(bootOcc, sideOcc));
            }
        }
    }
    int nSm = min(6, (int)(ProxyMeta.y + 0.5));
    if (nSm > 0 && SunDir.y > 0.08) {
        float3 sd = normalize(SunDir.xyz);
        [loop] for (int s = 0; s < nSm; ++s) {
            float3 sc = SmokeClouds[s].xyz;
            float sr = SmokeClouds[s].w;
            float3 toS = sc - wpos;
            float along = dot(toS, sd);
            if (along > -sr * 0.45 && along < 36.0) {
                float3 perp = toS - sd * along;
                float d2 = dot(perp, perp);
                float outer = sr * 1.28;
                if (d2 < outer * outer) {
                    float d = sqrt(max(d2, 1e-5));
                    float mask = (1.0 - smoothstep(sr * 0.25, outer, d)) * smoothstep(-sr * 0.45, sr * 0.35, along);
                    smokeSh *= lerp(1.0, 0.42, mask);
                }
            }
        }
    }
}

// Animated concentric raindrop ripples across standing water puddles (two staggered Voronoi ring layers).
float2 rainRippleLayer(float2 uv, float time, float seed) {
    float2 g = floor(uv);
    float2 f = frac(uv);
    float h = hash12(g + seed);
    float t = frac(time * 0.85 + h);
    float2 center = float2(hash12(g + seed + 13.7), hash12(g + seed + 41.3)) * 0.64 + 0.18;
    float2 d = f - center;
    float dist = length(d);
    float radius = t * 0.46;
    float band = exp(-abs(dist - radius) * 28.0);
    float wave = sin((dist - radius) * 52.0) * band * (1.0 - t) * smoothstep(0.0, 0.08, t);
    return (d / max(dist, 0.015)) * wave;
}
float2 rainRipples(float2 xz, float time) {
    return rainRippleLayer(xz * 1.65, time, 1.3) * 0.55 +
           rainRippleLayer(xz * 2.55 + 7.1, time * 1.18, 29.4) * 0.45;
}

// Physical rain wetness, porous albedo darkening, vertical runoff streaks, standing puddles + ripples, and sandstorm dust.
void applyWeatherSurface(float3 wpos, float3 ng, float skyOpen, inout float3 albedo, inout float3 n, inout float rough, out float puddleMask) {
    puddleMask = 0.0;
    float wMode = Weather.x;
    if (wMode < 0.5) return;
    if (wMode < 1.5 && Weather.y > 0.01) {
        // Rain & Puddles: porous absorption darkening + glossy rain-slicked walls + mirror puddles with live ripples.
        float wet = Weather.y * skyOpen;
        if (wet > 0.01) {
            float horiz = smoothstep(0.92, 0.985, ng.y);
            if (horiz > 0.01) {
                float pN = vnoise(wpos.xz * 0.21 + 4.3) * 0.65 + vnoise(wpos.xz * 0.65 + 17.9) * 0.35;
                puddleMask = smoothstep(0.49, 0.65, pN) * wet * horiz;
                albedo *= lerp(1.0, 0.44, wet * 0.72 + puddleMask * 0.28);
                rough = lerp(rough, min(rough, 0.28), wet * 0.78);
                rough = lerp(rough, 0.028, puddleMask);
                if (puddleMask > 0.02) {
                    float2 rip = rainRipples(wpos.xz, Weather.z);
                    float3 waterN = normalize(float3(rip.x * 0.24, 1.0, rip.y * 0.24));
                    n = normalize(lerp(n, waterN, puddleMask * 0.94));
                }
            } else {
                float along = abs(ng.z) > 0.5 ? wpos.x : wpos.z;
                float run = smoothstep(0.36, 0.78, vnoise(float2(along * 4.2, wpos.y * 0.32 + Weather.z * 0.22)));
                float wWall = wet * (0.48 + 0.52 * run);
                albedo *= lerp(1.0, 0.66, wWall);
                rough = lerp(rough, min(rough, 0.22), wWall * 0.82);
            }
        }
    } else if (wMode < 2.5) {
        // Sandstorm: subtle wind-blown desert dust coating upward-facing outdoor surfaces.
        float dust = smoothstep(0.42, 0.85, ng.y) * skyOpen * 0.22;
        albedo = lerp(albedo, float3(0.46, 0.34, 0.21), dust);
        rough = lerp(rough, 0.95, dust);
    } else if (Weather.y > 0.01) {
        // Mist: light morning dew sheen on outdoor horizontal & exposed surfaces (no puddles).
        float dew = Weather.y * skyOpen;
        albedo *= lerp(1.0, 0.88, dew);
        rough = lerp(rough, min(rough, 0.36), dew * 0.55);
    }
}

// Textures and colours are authored in sRGB; all lighting happens in linear HDR and is tone mapped later.
float3 toLinear(float3 c) { return pow(max(c, 0.0), 2.2); }

// Aiming through a scope built into the gun (the ACOG): the weapon draws nothing inside its eyepiece, where the zoomed
// world shows through. x, y centre and z radius in pixels, w on (unbound: all zero, off).
cbuffer LensCb : register(b4) {
    float4 LensClip;
};
void lensClip(float2 px) {
    if (LensClip.w > 0.5 && distance(px, LensClip.xy) < LensClip.z) discard;
}

struct VSIn {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv : TEXCOORD0;
    float4 col : COLOR0;
};
struct PSIn {
    float4 pos : SV_POSITION;
    float3 wpos : TEXCOORD1;
    float3 nrm : NORMAL;
    float2 uv : TEXCOORD0;
    float4 col : COLOR0;
    float vis : TEXCOORD2; // skinned characters: share of the vertex on visible bones (first-person arms)
};

PSIn VSMain(VSIn i) {
    PSIn o;
    float4 w = mul(float4(i.pos, 1.0), World);
    o.wpos = w.xyz;
    o.pos = mul(w, ViewProj);
    o.nrm = mul(float4(i.nrm, 0.0), NormalMat).xyz;
    o.uv = i.uv;
    o.col = i.col;
    o.vis = 1.0;
    return o;
}

// Screen-space Interleaved Gradient Noise (Jimenez 2014) for banding-free rotated Vogel-disk PCF shadows.
float shadowIgn(float2 p) {
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

// True Percentage-Closer Soft Shadows (PCSS): blocker search estimates caster-to-receiver distance so contact
// shadows stay razor-sharp right at boots, wheels, and curbs while tall walls and trees cast soft daylight penumbras.
float sampleShadowCascade(float2 uv, float z, float2 texel, float searchRad, float penumbraScale, float maxRad,
                          float uMin, float uMax, float2 svxy, int taps) {
    const float kGolden = 2.39996323;
    float baseAng = shadowIgn(svxy) * 6.2831853;
    float radius = searchRad * 0.45;
    if (taps >= 12) {
        // 8-tap rotated Vogel-disk blocker search on raw depth SRV.
        float blockerSum = 0.0;
        float blockerCnt = 0.0;
        [unroll] for (int b = 0; b < 8; ++b) {
            float rb = sqrt((b + 0.5) * 0.125) * searchRad;
            float ab = b * kGolden + baseAng;
            float2 off = float2(cos(ab), sin(ab)) * rb * texel;
            float2 su = float2(clamp(uv.x + off.x, uMin, uMax), saturate(uv.y + off.y));
            float d = ShadowMap.SampleLevel(LmSmp, su, 0);
            if (d < z) {
                blockerSum += d;
                blockerCnt += 1.0;
            }
        }
        if (blockerCnt < 0.5) return 1.0; // fully sunlit fast early-out
        float avgBlocker = blockerSum / blockerCnt;
        float dist = max(z - avgBlocker, 0.0);
        radius = clamp(1.10 + dist * penumbraScale, 1.10, maxRad);
    }
    float s = 0.0;
    float invTaps = 1.0 / (float)taps;
    [loop] for (int k = 0; k < taps; ++k) {
        float r = sqrt((k + 0.5) * invTaps) * radius;
        float a = k * kGolden + baseAng + 0.7854;
        float2 off = float2(cos(a), sin(a)) * r * texel;
        float2 su = float2(clamp(uv.x + off.x, uMin, uMax), saturate(uv.y + off.y));
        s += ShadowMap.SampleCmpLevelZero(ShadowSmp, su, z);
    }
    return s * invTaps;
}

float sampleSunShadow(float3 wpos, float3 n, float2 svxy) {
    if (LightMeta.y > 0.15) {
        // 2-cascade side-by-side shadow atlas (up to 8192x4096 on Ultra): left [0,0.5] near (24m), right [0,1] far (112m).
        // LightMeta.y encodes quality: 0.33 = Med (8-tap PCF), 0.66 = High (12-tap PCSS), 1.0 = Ultra (16-tap PCSS).
        int taps = LightMeta.y > 0.85 ? 16 : (LightMeta.y > 0.50 ? 12 : 8);
        float nearSearch = LightMeta.y > 0.85 ? 7.5 : 5.5;
        float farSearch = LightMeta.y > 0.85 ? 4.8 : 3.6;
        float nearMax = LightMeta.y > 0.85 ? 10.5 : 7.5;
        float farMax = LightMeta.y > 0.85 ? 6.0 : 4.5;
        float2 texel = LightMeta.zw;
        float4 lpN = mul(float4(wpos + n * 0.022, 1.0), LightViewProj);
        float edgeN = max(abs(lpN.x), abs(lpN.y));
        float shNear = 1.0;
        if (edgeN < 0.99 && lpN.z > 0.0 && lpN.z < 1.0) {
            float2 uvN = float2(lpN.x * 0.25 + 0.25, 0.5 - lpN.y * 0.5);
            shNear = sampleShadowCascade(uvN, lpN.z - 0.00018, texel, nearSearch, 240.0, nearMax, 0.0005, 0.4995, svxy, taps);
            if (edgeN < 0.82) return shNear;
        }
        float4 lpF = mul(float4(wpos + n * 0.055, 1.0), LightViewProjFar);
        float shFar = 1.0;
        if (max(abs(lpF.x), abs(lpF.y)) < 0.99 && lpF.z > 0.0 && lpF.z < 1.0) {
            float2 uvF = float2(lpF.x * 0.25 + 0.75, 0.5 - lpF.y * 0.5);
            shFar = sampleShadowCascade(uvF, lpF.z - 0.00035, texel, farSearch, 110.0, farMax, 0.5005, 0.9995, svxy, taps);
        }
        if (edgeN < 0.99 && lpN.z > 0.0 && lpN.z < 1.0)
            return lerp(shNear, shFar, smoothstep(0.82, 0.98, edgeN));
        return shFar;
    }
    return 1.0;
}

float3 ambientCube(float3 n) {
    float3 n2 = n * n;
    float3 c = n2.x * (n.x >= 0.0 ? Amb[0].rgb : Amb[1].rgb) +
               n2.y * (n.y >= 0.0 ? Amb[2].rgb : Amb[3].rgb) +
               n2.z * (n.z >= 0.0 ? Amb[4].rgb : Amb[5].rgb);
    float skySync = ProxyMeta.z > 0.01 ? ProxyMeta.z : 1.0;
    float upW = smoothstep(-0.25, 0.75, n.y);
    c *= lerp(1.0, skySync, 0.45 + 0.55 * upW);
    if (ProxyMeta.w > 0.005) c += float3(0.16, 0.22, 0.38) * (ProxyMeta.w * (0.30 + 0.70 * upW));
    return c;
}

float2 screenAo(float4 svpos) {
    if (Extra.w < 0.5) return float2(1.0, 1.0);
    float aw, ah;
    AoTex.GetDimensions(aw, ah);
    // Extra.w encodes AO target resolution: 2 = full-res (Ultra SSAO), 1 = half-res (High SSAO).
    float scale = Extra.w > 1.5 ? 1.0 : 0.5;
    return AoTex.SampleLevel(LmSmp, svpos.xy * scale / float2(aw, ah), 0).rg;
}

)" R"(
float3 applyFogEx(float3 c, float3 wpos, float fogScale) {
    float3 dv = wpos - CamPos.xyz;
    float d = length(dv);
    float wMode = Weather.x;
    float3 viewDir = dv / max(d, 1e-4);
    float cosSun = saturate(dot(viewDir, SunDir.xyz));
    // Physically-based exponential height-stratified fog + Rayleigh/Mie aerial perspective + dynamic light air-glow.
    float fStart = Fog.x, fEnd = Fog.y;
    float dens = 1.12, maxAmt = 0.46, hDecay = 0.032;
    if (wMode > 0.5 && wMode < 1.5) { // Rain & Puddles: moody cool rain squall mist
        fStart = min(fStart, 16.0);
        fEnd = min(fEnd, 130.0);
        dens = 1.52;
        maxAmt = 0.64;
        hDecay = 0.045;
    } else if (wMode >= 1.5 && wMode < 2.5) { // Sandstorm: dense wind-whipped golden ochre dust haze
        fStart = 8.0;
        fEnd = 74.0;
        float gust = 0.84 + 0.32 * vnoise(wpos.xz * 0.048 - float2(Weather.z * 0.36, Weather.z * 0.14));
        dens = 2.10 * gust;
        maxAmt = 0.85;
        hDecay = 0.025;
    } else if (wMode >= 2.5) { // Mist: low-altitude valley fog hugging the ground while tall architecture rises above
        fStart = 6.0;
        fEnd = 78.0;
        dens = 2.35;
        maxAmt = 0.84;
        hDecay = 0.22;
    }
    dens *= fogScale;
    maxAmt *= lerp(0.55, 1.0, fogScale);
    float fogAmt = 0.0;
    if (SpotShadowMeta.w > 0.01) {
        // Analytical ray-integrated exponential height fog (CryEngine/UE4 closed-form integral along Y).
        float baseY = SpotShadowMeta.z;
        float y0 = max(-2.0, CamPos.y - baseY);
        float y1 = max(-2.0, wpos.y - baseY);
        float dy = y1 - y0;
        float falloff = max(0.015, hDecay * (MoodFog.w >= 2.5 ? 1.45 : 1.0));
        float hInt = abs(dy) > 0.02 ? (exp(-falloff * y0) - exp(-falloff * y1)) / (falloff * dy) : exp(-falloff * y0);
        // Subtle mid-range aerial perspective starting softly at 12 m in clear/golden daylight.
        float effStart = (wMode < 0.5) ? min(fStart, 14.0) : fStart;
        float distF = saturate((d - effStart) / max(1.0, fEnd - effStart));
        float opticalDepth = distF * dens * clamp(hInt, 0.08, 1.85) * SpotShadowMeta.w;
        fogAmt = (1.0 - exp(-opticalDepth)) * maxAmt;
    } else {
        float f = saturate((d - fStart) / max(1.0, fEnd - fStart));
        float hAvg = max(0.0, (wMode >= 2.5) ? (wpos.y - 0.4) : (0.5 * (CamPos.y + wpos.y)));
        fogAmt = (1.0 - exp(-f * dens * exp(-hAvg * hDecay))) * maxAmt;
    }
    float mie = pow(cosSun, 6.0) * 0.28 + pow(cosSun, 32.0) * 0.26;
    float3 baseFog = getFogColor() * lerp(float3(0.90, 0.94, 1.06), float3(1.04, 0.98, 0.90), saturate(cosSun));
    if (wMode > 0.5 && wMode < 1.5) {
        float nightK = MoodFog.w >= 2.5 ? 0.16 : 1.0;
        baseFog = lerp(baseFog, float3(0.30, 0.36, 0.45) * nightK, 0.68);
        mie *= 0.28;
    } else if (wMode >= 1.5 && wMode < 2.5) {
        float nightK = MoodFog.w >= 2.5 ? 0.18 : 1.0;
        baseFog = float3(0.76, 0.56, 0.34) * nightK;
        mie *= 0.92;
    } else if (wMode >= 2.5) {
        float nightK = MoodFog.w >= 2.5 ? 0.15 : 1.0;
        baseFog = lerp(baseFog, float3(0.56, 0.62, 0.69) * nightK, 0.72);
        mie *= 0.42;
    }
    float3 fogCol = lerp(baseFog, getSunTint() * 0.96, saturate(mie));
    float3 outC = lerp(c, fogCol, fogAmt);

    // Real-time analytical 3D volumetric air-glow in-scattering tightly localized around the top 4 dynamic lights
    // (streetlamps, road flares, fires), clamped by scene depth d so walls and characters occlude halos cleanly.
    if (SpotShadowMeta.w > 0.01 && (MoodFog.w >= 1.5 || wMode > 0.5) && d > 0.8) {
        int lCnt = min((int)(LightMeta.x + 0.5), 4);
        float scatterStr = (MoodFog.w >= 2.5 ? 0.0026 : 0.0012) * (wMode >= 2.5 ? 1.65 : (wMode > 0.5 ? 1.35 : 1.0));
        [loop] for (int k = 0; k < lCnt; ++k) {
            float3 toL = DynPos[k].xyz - CamPos.xyz;
            float tC = clamp(dot(toL, viewDir), 0.0, d);
            float3 pClosest = CamPos.xyz + viewDir * tC;
            float3 delta = pClosest - DynPos[k].xyz;
            float perp2 = dot(delta, delta);
            // Tight Gaussian-Lorentzian halo (~4.5m max radius) so distant buildings & skylines stay crisp and dark.
            if (perp2 > 22.0) continue;
            float rHalo = min(5.5, 0.45 / max(DynPos[k].w, 1e-4));
            if (perp2 >= rHalo * rHalo) continue;
            float chord = sqrt(max(rHalo * rHalo - perp2, 0.0));
            float t0 = max(0.0, tC - chord);
            float t1 = min(d, tC + chord);
            float pathLen = max(0.0, t1 - t0);
            float radial = exp(-perp2 * 0.42) * saturate(1.0 - perp2 / (rHalo * rHalo));
            float glow = (pathLen / (1.0 + perp2 * 1.8)) * radial * scatterStr;
            outC += min(DynCol[k].rgb * glow, float3(0.16, 0.16, 0.16));
        }
    }
    return outC;
}
float3 applyFog(float3 c, float3 wpos) { return applyFogEx(c, wpos, 1.0); }

// Shared PBR BRDF, geometric specular AA, atmospheric specular IBL, and dynamic point lights.
float dGgx(float ndh, float a) {
    float a2 = a * a;
    float d = ndh * ndh * (a2 - 1.0) + 1.0;
    return a2 / (PI * d * d + 1e-7);
}
// Height-correlated Smith-GGX visibility G / (4 n.l n.v) (Heitz 2014).
float visSmith(float ndl, float ndv, float a) {
    float a2 = a * a;
    float ggxV = ndl * sqrt(ndv * ndv * (1.0 - a2) + a2);
    float ggxL = ndv * sqrt(ndl * ndl * (1.0 - a2) + a2);
    return 0.5 / max(ggxV + ggxL, 1e-5);
}
float3 fSchlick(float3 f0, float vdh) { return f0 + (1.0 - f0) * pow(1.0 - vdh, 5.0); }
// Geometric specular antialiasing (Kaplanyan / Toksvig screen-space normal variance clamp).
float roughAA(float rough, float3 ng) {
    float3 dndx = ddx(ng), dndy = ddy(ng);
    float variance = dot(dndx, dndx) + dot(dndy, dndy);
    float kernelRough2 = min(2.0 * variance, 0.18);
    return sqrt(saturate(rough * rough + kernelRough2));
}
// Split-sum environment BRDF, analytic fit (Karis).
float2 envBrdf(float rough, float ndv) {
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = rough * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * ndv)) * r.x + r.y;
    return float2(-1.04, 1.04) * a004 + r.zw;
}
// Turquin (2019) GGX multi-scattering energy conservation: restores bounce energy lost on rough metals & alloys.
float3 ggxMultiScat(float3 f0, float2 ab) {
    float ess = max(ab.x + ab.y, 0.06);
    return 1.0 + f0 * (1.0 / ess - 1.0);
}
// Lagarde cavity micro-shadowing: suppresses unnatural direct sun specular glints inside deep AO crevices.
float microShadow(float ao, float ndl) {
    float aperture = 2.0 * ao * ao;
    return saturate(ndl + aperture - 1.0);
}
// Physically-motivated, lightmap-normalized environment reflection (CS2 r_csgo_cubemap_normalization):
// blends atmospheric sky/horizon/sun with local irradiance cube and normalizes reflection gain indoors so metals never glow in dark rooms.
float3 sampleEnvSpec(float3 r, float rough) {
    float3 localAmb = ambientCube(r);
    float locLum = dot(localAmb, float3(0.2126, 0.7152, 0.0722));
    float skyOpen = saturate(dot(Amb[2].rgb, float3(0.2126, 0.7152, 0.0722)) * 1.45);
    float3 skyHor = float3(0.58, 0.66, 0.78);
    float3 skyZen = float3(0.08, 0.22, 0.64);
    float3 groundCol = localAmb * 0.35 + float3(0.05, 0.045, 0.04);
    float3 sky = lerp(skyHor, skyZen, pow(saturate(r.y), 0.55));
    float horizonGlow = exp(-abs(r.y) * 9.0) * (0.35 + 0.35 * (1.0 - rough));
    sky += skyHor * horizonGlow;
    float sunPow = lerp(220.0, 6.0, rough * rough);
    float sunSpec = pow(saturate(dot(r, SunDir.xyz)), sunPow) * lerp(2.2, 0.15, rough) * getSunScale();
    sky += getSunTint() * sunSpec * smoothstep(-0.05, 0.08, r.y);
    if (Weather.x > 0.5 && Weather.x < 1.5) sky = lerp(sky, float3(0.18, 0.22, 0.28) * (1.0 + 0.40 * smoothstep(0.0, 0.45, r.y)), 0.82);
    else if (Weather.x >= 1.5 && Weather.x < 2.5) sky = lerp(sky, float3(0.68, 0.50, 0.30), 0.75);
    if (MoodFog.w > 2.5) sky *= 0.22; // Night Ops: dark reflective night sky
    float3 envSharp = lerp(groundCol, sky, smoothstep(-0.08, 0.06, r.y));
    float3 envOutdoor = lerp(envSharp, localAmb, smoothstep(0.10, 0.78, rough));
    float envLum = max(dot(envOutdoor, float3(0.2126, 0.7152, 0.0722)), 0.04);
    float normGain = clamp(locLum / max(envLum * 0.52, 0.04), 0.16, 1.35);
    float3 envNorm = envOutdoor * lerp(normGain, 1.0, skyOpen * 0.65);
    return lerp(localAmb * (0.75 + 0.35 * smoothstep(-0.1, 0.5, r.y)), envNorm, skyOpen);
}
float3 evalDynLights(float3 wpos, float3 n, float3 v, float3 diffCol, float3 f0, float rough) {
    float3 sum = float3(0, 0, 0);
    float ndv = max(dot(n, v), 1e-3);
    float a = max(rough * rough, 0.004);
    // When f0 is zero (matte / reflections disabled), suppress Fresnel/GGX completely so grazing angles stay reflection-free.
    float specMask = step(1e-4, max(f0.r, max(f0.g, f0.b)));
    int count = (int)(LightMeta.x + 0.5);
    [loop] for (int k = 0; k < count && k < 16; ++k) {
        float3 L = DynPos[k].xyz - wpos;
        float d2 = dot(L, L);
        float invR = DynPos[k].w;
        float dr2 = d2 * invR * invR;
        if (dr2 >= 1.0) continue;
        float d = sqrt(max(d2, 1e-5));
        float3 l = L / d;
        float ndl = saturate(dot(n, l));
        if (ndl <= 0.0) continue;
        float win = saturate(1.0 - dr2 * dr2);
        float att = (win * win) / (1.0 + d2);
        float3 rad = DynCol[k].rgb * att;
        float3 h = normalize(l + v);
        float ndh = saturate(dot(n, h));
        float vdh = saturate(dot(v, h));
        float3 F = fSchlick(f0, vdh) * specMask;
        float3 kD = (1.0 - F) * diffCol;
        sum += rad * (kD + F * dGgx(ndh, a) * visSmith(ndl, ndv, a) * PI) * ndl;
    }
    // Tactical weapon flashlight spotlight cone (inner hotspot + smooth outer spill + full GGX specular).
    if (SpotPos.w > 1e-4) {
        float3 L = SpotPos.xyz - wpos;
        float d2 = dot(L, L);
        float dr2 = d2 * SpotPos.w * SpotPos.w;
        if (dr2 < 1.0) {
            float d = sqrt(max(d2, 1e-4));
            float3 l = L / d;
            float ndl = saturate(dot(n, l));
            float cosAng = dot(-l, SpotDir.xyz);
            float cone = saturate((cosAng - SpotDir.w) * SpotCol.w);
            if (ndl > 0.0 && cone > 0.0) {
                float spotVis = 1.0;
                if (SpotShadowMeta.x > 0.5) {
                    // Real-time 9-tap PCF perspective shadow map for the tactical flashlight: zero wall bleed!
                    float4 sp = mul(float4(wpos + n * 0.032, 1.0), SpotViewProj);
                    if (sp.w > 0.05) {
                        float3 ndc = sp.xyz / sp.w;
                        if (abs(ndc.x) < 0.99 && abs(ndc.y) < 0.99 && ndc.z > 0.0 && ndc.z < 1.0) {
                            float2 suv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
                            float sz = ndc.z - 0.00055;
                            float tx = SpotShadowMeta.y * 1.45;
                            float shS = 0.0;
                            [unroll] for (int oy = -1; oy <= 1; ++oy) {
                                [unroll] for (int ox = -1; ox <= 1; ++ox) {
                                    shS += SpotShadowMap.SampleCmpLevelZero(ShadowSmp, saturate(suv + float2(ox, oy) * tx), sz);
                                }
                            }
                            spotVis = shS * (1.0 / 9.0);
                        }
                    }
                }
                if (spotVis > 0.002) {
                    float spot = cone * cone * (3.0 - 2.0 * cone);
                    float hotspot = pow(cone, 4.0) * 1.15 + 0.45 * spot;
                    float win = saturate(1.0 - dr2 * dr2);
                    float nearClear = smoothstep(0.45, 0.95, d);
                    float att = (win * win * nearClear) / (1.0 + d2 * 0.22);
                    float3 rad = SpotCol.rgb * (att * hotspot * spotVis);
                    float3 h = normalize(l + v);
                    float ndh = saturate(dot(n, h));
                    float vdh = saturate(dot(v, h));
                    float3 F = fSchlick(f0, vdh) * specMask;
                    float3 kD = (1.0 - F) * diffCol;
                    sum += rad * (kD + F * dGgx(ndh, a) * visSmith(ndl, ndv, a) * PI) * ndl;
                }
            }
        }
    }
    return sum;
}

)" R"(
float4 PSMain(PSIn i) : SV_TARGET {
    lensClip(i.pos.xy);
    float4 t = float4(1, 1, 1, 1);
    if (Fog.z > 0.5) t = Tex.Sample(Smp, i.uv);
    float3 base = toLinear(Color.rgb * t.rgb);
    float alpha = Color.a * t.a;
    if (Surf.w > 0.0) clip(alpha - Surf.w); // cut-out cards (hair, lashes, the clear cornea) write no depth where empty
    float3 ao = i.col.rgb;
    if (CamPos.w > 0.5) return float4(base * toLinear(ao) * Extra.y, alpha);

    float3 n = normalize(i.nrm);
    float3 v = normalize(CamPos.xyz - i.wpos);
    if (dot(n, v) < 0.0) n = -n;
    float3 l = SunDir.xyz;
    float ndl = saturate(dot(n, l));
    float2 ss = screenAo(i.pos);
    float capAo, smokeSh;
    evalProxyAoAndSmoke(i.wpos, n, capAo, smokeSh);
    float shadow = i.col.a * Fog.w * ss.y;
    if (SunDir.w > 0.5) shadow *= sampleSunShadow(i.wpos, n, i.pos.xy);
    shadow *= cloudShadowAt(i.wpos) * smokeSh;
    float3 sun = getSunTint() * (Extra.z * getSunScale());
    float3 amb = ambientCube(n) * Mtl.w * ss.x * capAo;
    float3 lit = base * (amb * ao + sun * ndl * shadow);

    float3 h = normalize(l + v);
    float fres = pow(1.0 - saturate(dot(n, v)), 5.0);
    float specTerm = pow(saturate(dot(n, h)), Mtl.y) * (Mtl.y + 8.0) / 25.0;
    lit += sun * specTerm * Mtl.x * ndl * shadow;
    float3 r = reflect(-v, n);
    float approxRough = saturate(1.0 - sqrt(Mtl.y / 64.0) * 0.7);
    lit += sampleEnvSpec(r, approxRough) * Mtl.x * (0.25 + 0.75 * fres) * 0.5 * ao * ss.x;
    lit += amb * Mtl.z * fres * ao * 0.6;
    float3 dynF0 = Mtl.x > 1e-4 ? float3(0.04, 0.04, 0.04) : float3(0.0, 0.0, 0.0);
    lit += evalDynLights(i.wpos, n, v, base, dynF0, approxRough) * ao;
    lit += base * Extra.x; // glowing parts (a charging station's screen and lights)
    return float4(applyFog(lit, i.wpos), alpha);
}

)" R"(
// ---- Weapon finishes (the Weapons page, src/skins.h): the parts of a gun that take a finish (tools/wpnbuild.cpp) get its
// colour, pattern or image wrap with the texture's own shading - wear, edges, recesses, print - kept as brightness
// detail around the texture's typical luminance on the model (Surf.y for plain black / grey texels, Surf.z for painted
// ones, as tools/wpnbuild.cpp measured them), so a black receiver, a tan stock and a two-tone worn handguard show one
// finish. Bare steel and white markings (much brighter than that) stay as they are. Patterns are 3D noise in the gun's
// own space (metres), so they wrap the gun without seams; image wraps are laid on by box projection in that space.
cbuffer SkinCb : register(b3) {
    row_major float4x4 InvWorld; // world -> weapon space
    float4 SkinMode;   // x 0 factory, 1 solid, 2 camo, 3 digital, 4 tiger, 5 metal, 6 image wrap; y cells per metre,
                       // z metal, w the finish's roughness
    float4 SkinC0;
    float4 SkinC1;
    float4 SkinC2;
    float4 SkinC3;
    float4 WrapA;      // image wrap: x metres per picture width, y picture aspect (w / h), z turn (radians), w wear 0..1
    float4 WrapB;      // x, y shift (picture widths / heights), z, w the gun's middle along the bore and in height
    float4 WrapC;      // x clear coat 0..1, y gun light reflection multiplier (0 = off / matte, 1 = on), z wrap brightness (0.2..1.5)
};
Texture2D WrapTex : register(t7); // the wrap's picture (sRGB, mip-mapped, repeats)
float hash31(float3 p) {
    p = frac(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return frac((p.x + p.y) * p.z);
}
Texture3D NoiseTex : register(t8); // hash31 of each lattice point, 64^3, repeating
float vnoise3(float3 p) {
    // Smoothstep-weighted value noise from one filtered read: placing the sample at i + u(f) makes the hardware's
    // trilinear weights the smoothstep ones.
    float3 i = floor(p);
    float3 f = frac(p);
    float3 u = f * f * (3.0 - 2.0 * f);
    return NoiseTex.SampleLevel(Smp, (i + u + 0.5) / 64.0, 0).r;
}
float fbm3(float3 p) {
    float s = 0.0, a = 0.5;
    [unroll] for (int k = 0; k < 4; ++k) {
        s += a * vnoise3(p);
        p = p * 2.03 + 11.7;
        a *= 0.5;
    }
    return s / 0.9375;
}
float3 skinPattern(float3 q) {
    float mode = SkinMode.x;
    float3 p = q * SkinMode.y;
    if (mode < 1.5 || mode > 4.5) return SkinC0.rgb; // solid paint, polished metal
    if (mode > 3.5) { // tiger stripes: narrow wavy dark bands slanting across the gun, a darker fringe on each
        float s = sin(p.z * 4.0 + p.y * 2.2 + (fbm3(p * 0.6) - 0.5) * 9.0 + (fbm3(p * 2.1 + 5.3) - 0.5) * 2.0);
        return s > 0.72 ? SkinC1.rgb : (s > 0.58 ? SkinC2.rgb : SkinC0.rgb);
    }
    if (mode > 2.5) p = floor(p * 3.0) / 3.0; // digital camo: square pixels
    float3 c = SkinC0.rgb;
    if (fbm3(p) > 0.54) c = SkinC1.rgb;
    if (fbm3(p + 23.1) > 0.57) c = SkinC2.rgb;
    if (fbm3(p * 1.7 + 47.3) > 0.62) c = SkinC3.rgb;
    return c;
}
// Polished metal mirrors its surroundings: a bright sky over a dark ground with a soft light strip at the horizon is
// what makes chrome and gold read as metal rather than glossy paint.
float3 metalEnv(float3 r) {
    float hor = smoothstep(-0.03, 0.10, r.y);
    float strip = exp(-abs(r.y - 0.14) * 16.0);
    float top = smoothstep(0.55, 0.95, r.y);
    return ambientCube(r) * (0.06 + 1.2 * hor + 2.2 * strip + 0.8 * top);
}

// ---- Sky: atmospheric gradient, forward-scattering glow and horizon haze, a limb-darkened sun disc and drifting
// procedural clouds. Drawn on the sky sphere; Mtl.x = time in seconds, Mtl.y = cloud coverage threshold.
float3 skyAt(float3 d, float time) {
    float3 s = normalize(SunDir.xyz);
    float y = d.y;
    float mood = MoodFog.w;
    float wMode = Weather.x;
    float3 zen = float3(0.055, 0.20, 0.68);
    float3 mid = float3(0.24, 0.48, 0.84);
    float3 hor = float3(0.66, 0.75, 0.86);
    float3 sunCol = float3(1.02, 0.91, 0.74);
    float discBoost = 45.0;
    if (mood > 0.5 && mood < 1.5) { // Golden Hour: deep cobalt-twilight zenith, warm amber-apricot horizon
        zen = float3(0.06, 0.13, 0.38);
        mid = float3(0.28, 0.32, 0.54);
        hor = float3(0.88, 0.52, 0.32);
        sunCol = float3(1.32, 0.68, 0.32);
        discBoost = 52.0;
    } else if (mood >= 1.5 && mood < 2.5) { // Overcast
        zen = float3(0.24, 0.31, 0.40);
        mid = float3(0.38, 0.44, 0.52);
        hor = float3(0.54, 0.60, 0.66);
        sunCol = float3(0.82, 0.86, 0.92);
        discBoost = 8.0;
    } else if (mood >= 2.5) { // Night Ops (starry sky + silver moon)
        zen = float3(0.006, 0.012, 0.036);
        mid = float3(0.018, 0.030, 0.068);
        hor = float3(0.042, 0.060, 0.115);
        sunCol = float3(0.68, 0.80, 1.15);
        discBoost = 16.0;
    }
    // Dynamic Weather atmospheric sky overrides (Rain storm deck, Sandstorm amber haze, Mist horizon).
    float cloudCov = Mtl.y;
    if (wMode > 0.5 && wMode < 1.5) { // Rain & Puddles: brooding slate-navy storm clouds
        float nk = mood >= 2.5 ? 0.14 : 1.0;
        zen = lerp(zen, float3(0.11, 0.15, 0.22) * nk, 0.82);
        mid = lerp(mid, float3(0.20, 0.25, 0.32) * nk, 0.84);
        hor = lerp(hor, float3(0.34, 0.39, 0.46) * nk, 0.86);
        discBoost *= 0.12;
        cloudCov = min(cloudCov, 0.28);
    } else if (wMode >= 1.5 && wMode < 2.5) { // Sandstorm: dusty warm golden-amber storm sky
        float nk = mood >= 2.5 ? 0.16 : 1.0;
        zen = lerp(zen, float3(0.36, 0.28, 0.20) * nk, 0.72);
        mid = lerp(mid, float3(0.60, 0.44, 0.27) * nk, 0.82);
        hor = lerp(hor, float3(0.78, 0.58, 0.35) * nk, 0.92);
        discBoost *= 0.25;
        cloudCov = min(cloudCov, 0.42);
    } else if (wMode >= 2.5) { // Mist: soft silver misty horizon
        float nk = mood >= 2.5 ? 0.15 : 1.0;
        hor = lerp(hor, float3(0.60, 0.65, 0.71) * nk, 0.78);
        mid = lerp(mid, float3(0.42, 0.48, 0.56) * nk, 0.52);
        discBoost *= 0.45;
        cloudCov = min(cloudCov, 0.44);
    }
    float elev = saturate(y);
    float3 col = lerp(hor, mid, smoothstep(0.0, 0.26, elev));
    col = lerp(col, zen, pow(smoothstep(0.14, 1.0, elev), 0.72));
    float cosS = dot(d, s);
    float haze = exp(-max(y, 0.0) * 10.5);
    col += sunCol * (0.24 * pow(saturate(cosS), 6.0) + 0.85 * pow(saturate(cosS), 56.0)) * (0.45 + 0.55 * haze) * (mood >= 2.5 ? 0.35 : (wMode > 0.5 && wMode < 1.5 ? 0.22 : 1.0));
    col = lerp(col, hor * 0.98 + sunCol * 0.05, haze * (wMode >= 1.5 ? 0.65 : 0.28));
    if (y < 0.0) col = lerp(col, mood >= 2.5 ? float3(0.018, 0.022, 0.035) : float3(0.42, 0.40, 0.38), saturate(-y * 4.5));
    // Stars in Night Ops sky above horizon (occluded by storm clouds/sandstorm).
    if (mood >= 2.5 && y > 0.04 && wMode < 0.5) {
        float2 stUv = floor(d.xz / (y + 0.15) * 140.0);
        float st = hash12(stUv);
        if (st > 0.994) col += float3(0.75, 0.82, 1.0) * ((st - 0.994) * 260.0 * smoothstep(0.04, 0.25, y));
    }
    // Sun / moon disc (HDR, so it blooms), darker toward its rim.
    float ang = acos(clamp(cosS, -1.0, 1.0));
    const float R = mood >= 2.5 ? 0.016 : 0.0105;
    float x = ang / R;
    if (x < 1.0) col += sunCol * discBoost * (0.45 + 0.55 * sqrt(saturate(1.0 - x * x))) * smoothstep(1.0, 0.94, x);
    // Volumetric-shaded multi-octave cumulus clouds with Beer-Powder self-shadowing and Mie silver lining.
    if (y > 0.0) {
        float driftMul = (wMode >= 1.5 && wMode < 2.5) ? 2.4 : (wMode > 0.5 && wMode < 1.5 ? 1.8 : 1.0);
        float2 uv = d.xz / (y + 0.14) * 0.85 + float2(time * 0.008 * driftMul, time * 0.0035 * driftMul);
        float baseN = fbm(uv);
        float detailN = fbm(uv * 3.7 + 7.3) * 0.65 + fbm(uv * 8.4 - 3.1) * 0.35;
        float n = baseN + (detailN - 0.5) * 0.30 * smoothstep(cloudCov - 0.12, cloudCov + 0.22, baseN);
        float dens = smoothstep(cloudCov, cloudCov + 0.12, n);
        if (dens > 0.001) {
            // 2-step directional march toward the sun for realistic cloud self-shadowing & puffy volume.
            float nSun1 = fbm(uv + s.xz * 0.065);
            float nSun2 = fbm(uv + s.xz * 0.16);
            float optDepth = saturate((nSun1 - cloudCov) * 2.2) * 0.55 + saturate((nSun2 - cloudCov) * 2.2) * 0.45;
            float beer = exp(-optDepth * 1.9);
            float powder = 1.0 - exp(-dens * 3.8);
            float lightT = saturate(lerp(0.18, 1.0, beer * (0.45 + 0.75 * powder)));
            float3 cDark = mood >= 2.5 ? float3(0.020, 0.028, 0.050) : (mood > 0.5 && mood < 1.5 ? float3(0.24, 0.19, 0.26) : float3(0.36, 0.44, 0.56));
            float3 cLit  = mood >= 2.5 ? float3(0.10, 0.13, 0.21)    : (mood > 0.5 && mood < 1.5 ? float3(1.18, 0.72, 0.44) : float3(1.08, 1.05, 0.99));
            if (wMode > 0.5 && wMode < 1.5) { // dark rain-heavy storm bellies
                float nk = mood >= 2.5 ? 0.14 : 1.0;
                cDark = float3(0.10, 0.13, 0.18) * nk;
                cLit  = float3(0.36, 0.41, 0.48) * nk;
            } else if (wMode >= 1.5 && wMode < 2.5) { // amber dust clouds
                float nk = mood >= 2.5 ? 0.16 : 1.0;
                cDark = float3(0.42, 0.30, 0.18) * nk;
                cLit  = float3(0.84, 0.64, 0.40) * nk;
            }
            float3 cc = lerp(cDark, cLit, lightT);
            // Mie forward-scattering silver lining along thin cloud rims facing the sun.
            float silver = pow(saturate(cosS), 8.0) * (1.0 - dens * 0.72) * (0.35 + 0.65 * beer);
            cc += sunCol * silver * (mood >= 2.5 ? 0.18 : (wMode > 0.5 && wMode < 1.5 ? 0.32 : 0.78));
            col = lerp(col, cc, dens * smoothstep(0.0, 0.16, y) * 0.96);
        }
        // High-altitude wispy cirrus streaks for atmospheric sky depth.
        float2 cirrusUv = d.xz / (y + 0.28) * float2(0.45, 1.35) + float2(time * 0.004, -time * 0.002);
        float cirrus = smoothstep(0.56, 0.84, fbm(cirrusUv)) * smoothstep(0.04, 0.30, y);
        float3 cirrusCol = mood >= 2.5 ? float3(0.08, 0.10, 0.16)
                         : (mood > 0.5 && mood < 1.5 ? float3(1.10, 0.72, 0.52) : float3(0.92, 0.95, 1.00));
        col = lerp(col, cirrusCol, cirrus * 0.22);
        // Storm lightning flash: illuminates storm cloud bellies & sheet-glow along the strike azimuth (Mtl.z = flash, Mtl.w = azimuth).
        if (Mtl.z > 0.005) {
            float3 boltDir = normalize(float3(sin(Mtl.w), 0.34, cos(Mtl.w)));
            float angL = saturate(dot(d, boltDir));
            float sheet = pow(angL, 5.0) * 1.45 + pow(angL, 28.0) * 3.8;
            float cloudGlow = smoothstep(0.02, 0.28, y) * (0.28 + 0.72 * sheet);
            col += float3(0.76, 0.88, 1.25) * (Mtl.z * cloudGlow * (mood >= 2.5 ? 2.6 : 1.55));
        }
    }
    return col;
}
float4 PSSky(PSIn i) : SV_TARGET {
    float3 d = normalize(i.wpos - CamPos.xyz);
    return float4(skyAt(d, Mtl.x) * Extra.y, 1.0);
}

)" R"(
// ---- Static world: albedo x baked lightmap (indirect + point lights, sun visibility in alpha) + per-pixel sun.
struct VSWIn {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv : TEXCOORD0;
    float2 luv : TEXCOORD1;
    float4 col : COLOR0;
    float2 gr : TEXCOORD2; // weathering: height above the floor at the face's foot, depth below its top
};
struct PSWIn {
    float4 pos : SV_POSITION;
    float3 wpos : TEXCOORD1;
    float3 nrm : NORMAL;
    float2 uv : TEXCOORD0;
    float2 luv : TEXCOORD2;
    float4 col : COLOR0;
    float2 gr : TEXCOORD3;
};

PSWIn VSWorld(VSWIn i) {
    PSWIn o;
    o.wpos = i.pos;
    o.pos = mul(float4(i.pos, 1.0), ViewProj);
    o.nrm = i.nrm;
    o.uv = i.uv;
    o.luv = i.luv;
    o.col = i.col;
    o.gr = i.gr;
    return o;
}

// Tangent frame of the world's box-projected texture coordinates (the same axes texUv uses to build the mesh).
void worldTangents(float3 n, out float3 T, out float3 B) {
    if (abs(n.y) > 0.5) {
        T = float3(1, 0, 0);
        B = float3(0, 0, 1);
    } else if (abs(n.x) > 0.5) {
        T = float3(0, 0, n.x > 0.0 ? 1.0 : -1.0);
        B = float3(0, -1, 0);
    } else {
        T = float3(n.z < 0.0 ? 1.0 : -1.0, 0, 0);
        B = float3(0, -1, 0);
    }
    T = normalize(T - n * dot(n, T));
    B = normalize(B - n * dot(n, B) - T * dot(T, B));
}

float lum3(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

float4 PSWorld(PSWIn i) : SV_TARGET {
    float4 t = Tex.Sample(Smp, i.uv);
    float3 ng = normalize(i.nrm);
    if (Surf.y > 0.5) {
        // Open ground: a second read of the same texture, rotated and rescaled, blended in by low-frequency noise,
        // plus a broad brightness drift, so the repeats never line up into a visible grid.
        float2 uv2 = float2(i.uv.x * 0.80 - i.uv.y * 0.36, i.uv.x * 0.36 + i.uv.y * 0.80) * 0.43 + 0.37;
        float3 t2 = Tex.Sample(Smp, uv2).rgb;
        float m = smoothstep(0.30, 0.70, vnoise(i.wpos.xz * 0.09) * 0.65 + vnoise(i.wpos.xz * 0.27) * 0.35);
        t.rgb = lerp(t.rgb, t2, m * 0.6);
        t.rgb *= lerp(0.86, 1.10, vnoise(i.wpos.xz * 0.031 + 17.0));
    }
    float3 albedo = toLinear(Color.rgb * t.rgb * i.col.rgb);
    float alpha = Color.a * t.a;
    float4 lm = Lightmap.Sample(LmSmp, i.luv);
    bool pbr = Surf.x > 0.5;
    float3 n = ng;
    float rough = 1.0, aoTex = 1.0;
    if (pbr) {
        float2 nxy = (NormalTex.Sample(Smp, i.uv).rg * 2.0 - 1.0) * (Surf.z * 1.18);
        float nz = sqrt(saturate(1.0 - dot(nxy, nxy)));
        float3 T, B;
        worldTangents(ng, T, B);
        n = normalize(T * nxy.x + B * nxy.y + ng * nz);
        float2 rao = RaoTex.Sample(Smp, i.uv).rg;
        rough = clamp(rao.r, 0.05, 1.0);
        // Deepen fine material crevice occlusion so brick mortar, concrete pores, and stone joints read crisply.
        aoTex = pow(saturate(rao.g), 1.32);

        // World-space macro variation across all architecture & pavements to eliminate sterile texture tiling.
        float2 macroCoord = abs(ng.y) > 0.6 ? i.wpos.xz : float2(abs(ng.z) > 0.5 ? i.wpos.x : i.wpos.z, i.wpos.y);
        float macroN = vnoise(macroCoord * 0.14 + 3.7) * 0.65 + vnoise(macroCoord * 0.42 + 11.3) * 0.35;
        albedo *= lerp(0.91, 1.08, macroN);
        rough = clamp(rough + (macroN - 0.5) * 0.14, 0.06, 0.98);

        // Subtle worn/damp specular sheen patches on outdoor horizontal ground, roads, and sidewalks.
        [branch] if (ng.y > 0.85) {
            float sheen = smoothstep(0.48, 0.78, vnoise(i.wpos.xz * 0.16 + 29.1));
            rough = lerp(rough, max(0.18, rough * 0.68), sheen * 0.55);
        }

        // Weathering on walls, crates and doors: sand and dust kicked up against their foot (taking on the
        // ground's colour, with a ragged upper edge), dark grime right at the ground line, and streaks washed down
        // from the tops of tall walls.
        // Only the bottom and top bands pay for the noise (most wall pixels skip both branches).
        float along = abs(ng.z) > 0.5 ? i.wpos.x : i.wpos.z;
        [branch] if (i.gr.x < 0.9) {
            float edge = 0.32 + 0.30 * vnoise(float2(along * 0.85, 3.1)) + 0.14 * vnoise(float2(along * 3.7, 7.3));
            float dust = 1.0 - smoothstep(edge * 0.35, edge, i.gr.x);
            float speck = 0.85 + 0.3 * vnoise(float2(along, i.wpos.y) * 11.0);
            albedo = lerp(albedo, float3(0.40, 0.27, 0.15) * speck, dust * 0.58);
            // Ground contact occlusion crease grounds buildings firmly into the floor.
            albedo *= lerp(0.64, 1.0, smoothstep(0.0, 0.13, i.gr.x));
            rough = lerp(rough, 1.0, dust * 0.8);
        }
        [branch] if (i.gr.y < 1.9) {
            float st = vnoise(float2(along * 3.1, i.gr.y * 0.3)) * 0.7 + vnoise(float2(along * 9.0, i.gr.y * 0.8)) * 0.3;
            float streak = (1.0 - smoothstep(0.0, 1.9, i.gr.y)) * smoothstep(0.42, 0.82, st);
            albedo *= 1.0 - 0.32 * streak;
            // Subtle top-lip sun-bleached edge highlight sharpens architectural silhouettes against the sky.
            albedo *= lerp(1.07, 1.0, smoothstep(0.0, 0.14, i.gr.y));
        }
    }
    float puddleMask = 0.0;
    if (Weather.x > 0.5) {
        float skyOpenW = smoothstep(0.10, 0.28, lum3(lm.rgb));
        applyWeatherSurface(i.wpos, ng, skyOpenW, albedo, n, rough, puddleMask);
    }
    float3 v = normalize(CamPos.xyz - i.wpos);
    float3 l = SunDir.xyz;
    float ndl = saturate(dot(n, l));
    if (pbr) ndl *= saturate(dot(ng, l) * 4.0); // bumps on a face turned away from the sun stay in its shadow
    float2 ss = screenAo(i.pos);
    float capAo, smokeSh;
    evalProxyAoAndSmoke(i.wpos, ng, capAo, smokeSh);
    float shadow = lm.a * ss.y;
    if (SunDir.w > 0.5) shadow = min(shadow, sampleSunShadow(i.wpos, ng, i.pos.xy) * ss.y);
    shadow *= cloudShadowAt(i.wpos) * smokeSh;
    float3 sun = getSunTint() * (Extra.z * getSunScale());
    float3 ind = lm.rgb * ss.x * capAo;
    float sunAo = 1.0;
    if (pbr) {
        // The lightmap holds the light reaching the flat face. Tilt it with the bumps using the probes' ambient
        // cube (brighter where a bump faces the open sky) and let the scan's crevices block part of it.
        float flatAmb = lum3(ambientCube(ng));
        float ratio = flatAmb > 1e-3 ? clamp(lum3(ambientCube(n)) / flatAmb, 0.6, 1.4) : 1.0;
        ind *= ratio * aoTex;
        sunAo = lerp(1.0, aoTex, 0.4);
    }
    float metal = saturate(Surf.w);
    float rEff = pbr ? roughAA(rough, ng) : saturate(1.0 - sqrt(Mtl.y / 64.0) * 0.7);
    if (puddleMask > 0.01) rEff = lerp(rEff, 0.028, puddleMask);
    float3 diffCol = albedo * (1.0 - metal);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metal);
    if (puddleMask > 0.01) f0 = lerp(f0, float3(0.020, 0.020, 0.020), puddleMask);
    float3 h = normalize(l + v);
    float ndv = max(dot(n, v), 1e-3);
    float ndh = saturate(dot(n, h));
    float vdh = saturate(dot(v, h));
    float3 F = fSchlick(f0, vdh);
    float3 lit = diffCol * (ind * Mtl.w + sun * (1.0 - F) * ndl * shadow * sunAo);
    if (pbr) {
        float a = max(rEff * rEff, 0.0012);
        float2 ab = envBrdf(rEff, ndv);
        float3 ms = ggxMultiScat(f0, ab);
        float cav = microShadow(aoTex, ndl);
        lit += sun * F * ms * dGgx(ndh, a) * visSmith(ndl, ndv, a) * PI * ndl * shadow * cav;
        float3 r = reflect(-v, n);
        float envMix = max(metal > 0.1 ? 0.85 : 0.45, puddleMask * 0.94);
        float3 env = lerp(ind, sampleEnvSpec(r, rEff), envMix);
        lit += env * (f0 * ab.x + ab.y) * ms * lerp(aoTex * ss.x, 1.0, puddleMask * 0.55) * (1.0 + puddleMask * 0.22);
    } else {
        float a = max(rEff * rEff, 0.04);
        lit += sun * F * dGgx(ndh, a) * visSmith(ndl, ndv, a) * PI * Mtl.x * 2.5 * ndl * shadow;
        float fres = pow(1.0 - ndv, 5.0);
        lit += ind * Mtl.x * (0.2 + 0.8 * fres) * 0.35;
    }
    lit += evalDynLights(i.wpos, n, v, diffCol, f0, rEff) * aoTex;
    lit += albedo * Extra.x;
    // Encode surface glossiness + rain puddles into HDR alpha > 1.0 for roughness-gated SSR (matte walls stay 1.0).
    float surfGloss = smoothstep(0.42, 0.10, rEff) * (0.42 + 0.58 * metal);
    float outAlpha = (alpha < 0.98) ? alpha : (1.0 + max(puddleMask, surfGloss * 0.55));
    return float4(applyFog(lit, i.wpos), outAlpha);
}

)" R"(
// ---- Props (oil drums, pallets, sandbags): per-vertex baked light (indirect rgb, sun visibility a) from the level's
// bake, material maps with real tangents, the sun per pixel. Surf.x = maps bound, Surf.y = 0 drum / 1 wood / 2 cloth.
struct VSPIn {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float4 tan : TANGENT;
    float2 uv : TEXCOORD0;
    float4 tint : COLOR0;  // albedo multiplier, a = drum paint colour
    float4 light : COLOR1; // indirect light, a = sun visibility
    float2 ex : TEXCOORD1; // x = drum rust, y = the prop's own occlusion
};
struct PSPIn {
    float4 pos : SV_POSITION;
    float3 wpos : TEXCOORD1;
    float3 nrm : NORMAL;
    float4 tan : TANGENT;
    float2 uv : TEXCOORD0;
    float4 tint : COLOR0;
    float4 light : COLOR1;
    float2 ex : TEXCOORD2;
};
PSPIn VSProp(VSPIn i) {
    PSPIn o;
    o.wpos = i.pos;
    o.pos = mul(float4(i.pos, 1.0), ViewProj);
    o.nrm = i.nrm;
    o.tan = i.tan;
    o.uv = i.uv;
    o.tint = i.tint;
    o.light = i.light;
    o.ex = i.ex;
    return o;
}
float3 drumPaint(float k) {
    if (k < 0.5) return float3(0.060, 0.070, 0.033); // olive drab
    if (k < 1.5) return float3(0.016, 0.058, 0.170); // blue
    if (k < 2.5) return float3(0.220, 0.028, 0.019); // red
    if (k < 3.5) return float3(0.400, 0.255, 0.018); // yellow
    if (k < 4.5) return float3(0.021, 0.021, 0.023); // black
    return float3(0.058, 0.066, 0.032);              // olive, rusted through
}
float4 PSProp(PSPIn i) : SV_TARGET {
    float4 t = Tex.Sample(Smp, i.uv);
    float3 ng = normalize(i.nrm);
    float3 n = ng;
    float rough = 0.85, aoTex = 1.0, life = 1.0;
    bool drum = Surf.y < 0.5;
    if (Surf.x > 0.5) {
        float2 nxy = (NormalTex.Sample(Smp, i.uv).rg * 2.0 - 1.0) * Surf.z;
        float nz = sqrt(saturate(1.0 - dot(nxy, nxy)));
        float3 T = normalize(i.tan.xyz - ng * dot(ng, i.tan.xyz));
        float3 B = cross(ng, T) * (i.tan.w < 0.0 ? -1.0 : 1.0);
        n = normalize(T * nxy.x + B * nxy.y + ng * nz);
        float2 rao = RaoTex.Sample(Smp, i.uv).rg;
        rough = clamp(rao.r, 0.05, 1.0);
        if (drum) life = rao.g; else aoTex = rao.g;
    }
    float3 albedo = toLinear(t.rgb);
    float metal = 0.0;
    if (drum) {
        // The texture's paint is neutral grey: each drum gets its own colour, and rust eats through where the paint
        // is weakest (the rust amount comes per vertex: more near the rims and the ground, a lot on old drums).
        float g = lum3(albedo);
        float paintOn = smoothstep(i.ex.x - 0.03, i.ex.x + 0.08, life);
        float3 painted = drumPaint(i.tint.a) * (g / 0.20);
        float3 rusted = g * float3(1.30, 0.62, 0.26) * (0.75 + 0.5 * vnoise(i.uv * 41.0));
        float wasPaint = saturate(life * 6.0); // 0 where the scan itself shows rust
        albedo = lerp(albedo, lerp(rusted, painted, paintOn), wasPaint);
        rough = lerp(0.88, clamp(rough, 0.28, 0.62), paintOn * wasPaint);
        metal = paintOn * wasPaint * 0.35;
    }
    albedo *= i.tint.rgb;
    float propPuddle = 0.0;
    if (Weather.x > 0.5) {
        float skyOpenP = smoothstep(0.10, 0.28, lum3(i.light.rgb));
        applyWeatherSurface(i.wpos, ng, skyOpenP, albedo, n, rough, propPuddle);
    }
    float rEff = roughAA(rough, ng);
    float3 v = normalize(CamPos.xyz - i.wpos);
    float3 l = SunDir.xyz;
    float ndl = saturate(dot(n, l)) * saturate(dot(ng, l) * 4.0 + 0.25);
    float2 ss = screenAo(i.pos);
    float shadow = i.light.a * ss.y;
    if (SunDir.w > 0.5) shadow = min(shadow, sampleSunShadow(i.wpos, ng, i.pos.xy) * ss.y);
    shadow *= cloudShadowAt(i.wpos);
    float3 sun = getSunTint() * (Extra.z * getSunScale());
    float flatAmb = lum3(ambientCube(ng));
    float ratio = flatAmb > 1e-3 ? clamp(lum3(ambientCube(n)) / flatAmb, 0.6, 1.4) : 1.0;
    float3 ind = i.light.rgb * ss.x * ratio * aoTex;
    float sunAo = lerp(1.0, i.ex.y, 0.45) * lerp(1.0, aoTex, 0.4);
    float3 diffCol = albedo * (1.0 - metal);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metal);
    float3 h = normalize(l + v);
    float ndv = max(dot(n, v), 1e-3);
    float ndh = saturate(dot(n, h));
    float vdh = saturate(dot(v, h));
    float3 F = fSchlick(f0, vdh);
    float a = max(rEff * rEff, 0.0025);
    float2 ab = envBrdf(rEff, ndv);
    float3 ms = ggxMultiScat(f0, ab);
    float cav = microShadow(aoTex, ndl);
    float3 lit = diffCol * (ind * Mtl.w + sun * (1.0 - F) * ndl * shadow * sunAo);
    lit += sun * F * ms * dGgx(ndh, a) * visSmith(ndl, ndv, a) * PI * ndl * shadow * cav;
    float3 r = reflect(-v, n);
    float3 env = lerp(ind, sampleEnvSpec(r, rEff), drum ? 0.65 : 0.35);
    lit += env * (f0 * ab.x + ab.y) * ms * aoTex * ss.x;
    lit += evalDynLights(i.wpos, n, v, diffCol, f0, rEff) * aoTex;
    return float4(applyFog(lit, i.wpos), 1.0);
}

)" R"(
cbuffer Bones : register(b1) {
    row_major float4x4 Bone[128];
};
// Character surface (per part) and which bones are drawn.
cbuffer CharCb : register(b2) {
    float4 ChMat;  // x kind: 0 hard, 1 cloth, 2 skin, 3 hair, 4 eye; y normal map: +1 green up, -1 green down, 0 none;
                   // z 1 = ORM map (AO r, roughness g, metal b), 2 = AO only; w skin pore detail strength
    float4 ChTune; // x roughness and y metalness without a map, z normal map strength, w sheen strength (cloth)
    float4 BoneVis[32];
};
Texture2D DetailTex : register(t6); // tiling skin pore detail, tangent-space normal (green up)

struct VSSkinIn {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv : TEXCOORD0;
    uint4 ji : BLENDINDICES;
    float4 w : BLENDWEIGHT;
};
float boneVis(uint j) { return BoneVis[j >> 2][j & 3]; }

// Dual-Quaternion Skinning (DQS) helpers for row-vector rigid bone matrices (p' = mul(float4(p,1), M)).
// Converts an orthonormal row-vector 3x3 rotation R (transposed column-vector convention) to unit quaternion (x,y,z,w).
float4 mat3ToQuatRow(float3 r0, float3 r1, float3 r2) {
    float tr = r0.x + r1.y + r2.z;
    float4 q;
    if (tr > 0.0) {
        float s = sqrt(tr + 1.0) * 2.0;
        q = float4((r1.z - r2.y) / s, (r2.x - r0.z) / s, (r0.y - r1.x) / s, 0.25 * s);
    } else if (r0.x > r1.y && r0.x > r2.z) {
        float s = sqrt(max(1.0 + r0.x - r1.y - r2.z, 1e-8)) * 2.0;
        q = float4(0.25 * s, (r0.y + r1.x) / s, (r0.z + r2.x) / s, (r1.z - r2.y) / s);
    } else if (r1.y > r2.z) {
        float s = sqrt(max(1.0 + r1.y - r0.x - r2.z, 1e-8)) * 2.0;
        q = float4((r0.y + r1.x) / s, 0.25 * s, (r1.z + r2.y) / s, (r2.x - r0.z) / s);
    } else {
        float s = sqrt(max(1.0 + r2.z - r0.x - r1.y, 1e-8)) * 2.0;
        q = float4((r0.z + r2.x) / s, (r1.z + r2.y) / s, 0.25 * s, (r0.y - r1.x) / s);
    }
    return normalize(q);
}
void boneToDq(float4x4 m, out float4 qr, out float4 qd, out bool rigid) {
    float3 r0 = m[0].xyz, r1 = m[1].xyz, r2 = m[2].xyz;
    float det = dot(cross(r0, r1), r2);
    float s0 = dot(r0, r0), s1 = dot(r1, r1), s2 = dot(r2, r2);
    rigid = abs(det - 1.0) < 0.08 && abs(s0 - 1.0) < 0.08 && abs(s1 - 1.0) < 0.08 && abs(s2 - 1.0) < 0.08;
    qr = mat3ToQuatRow(r0, r1, r2);
    float3 t = m[3].xyz;
    qd = float4(
         0.5 * ( t.x * qr.w + t.y * qr.z - t.z * qr.y),
         0.5 * (-t.x * qr.z + t.y * qr.w + t.z * qr.x),
         0.5 * ( t.x * qr.y - t.y * qr.x + t.z * qr.w),
        -0.5 * ( t.x * qr.x + t.y * qr.y + t.z * qr.z));
}
float3 quatRotate(float4 q, float3 v) {
    return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

PSIn VSSkin(VSSkinIn i) {
    float4 qr0, qd0, qr1, qd1, qr2, qd2, qr3, qd3;
    bool rig0, rig1, rig2, rig3;
    boneToDq(Bone[i.ji.x], qr0, qd0, rig0);
    boneToDq(Bone[i.ji.y], qr1, qd1, rig1);
    boneToDq(Bone[i.ji.z], qr2, qd2, rig2);
    boneToDq(Bone[i.ji.w], qr3, qd3, rig3);

    bool allRigid = (i.w.x <= 1e-4 || rig0) && (i.w.y <= 1e-4 || rig1) && (i.w.z <= 1e-4 || rig2) && (i.w.w <= 1e-4 || rig3);
    VSIn v;
    if (allRigid) {
        // Pick the heaviest active bone as the reference hemisphere for shortest-path antipodality alignment.
        float4 refQ = qr0;
        if (i.w.y > i.w.x && i.w.y >= i.w.z && i.w.y >= i.w.w) refQ = qr1;
        else if (i.w.z > i.w.x && i.w.z > i.w.y && i.w.z >= i.w.w) refQ = qr2;
        else if (i.w.w > i.w.x && i.w.w > i.w.y && i.w.w > i.w.z) refQ = qr3;
        float s0 = dot(qr0, refQ) < 0.0 ? -i.w.x : i.w.x;
        float s1 = dot(qr1, refQ) < 0.0 ? -i.w.y : i.w.y;
        float s2 = dot(qr2, refQ) < 0.0 ? -i.w.z : i.w.z;
        float s3 = dot(qr3, refQ) < 0.0 ? -i.w.w : i.w.w;
        float4 qr = qr0 * s0 + qr1 * s1 + qr2 * s2 + qr3 * s3;
        float4 qd = qd0 * s0 + qd1 * s1 + qd2 * s2 + qd3 * s3;
        float invL = rsqrt(max(dot(qr, qr), 1e-12));
        qr *= invL;
        qd *= invL;
        float3 t = 2.0 * (qr.w * qd.xyz - qd.w * qr.xyz + cross(qr.xyz, qd.xyz));
        v.pos = quatRotate(qr, i.pos) + t;
        v.nrm = quatRotate(qr, i.nrm);
    } else {
        float4x4 s = Bone[i.ji.x] * i.w.x + Bone[i.ji.y] * i.w.y + Bone[i.ji.z] * i.w.z + Bone[i.ji.w] * i.w.w;
        v.pos = mul(float4(i.pos, 1.0), s).xyz;
        v.nrm = mul(float4(i.nrm, 0.0), s).xyz;
    }
    v.uv = i.uv;
    v.col = float4(1, 1, 1, 1);
    PSIn o = VSMain(v);
    o.vis = boneVis(i.ji.x) * i.w.x + boneVis(i.ji.y) * i.w.y + boneVis(i.ji.z) * i.w.z + boneVis(i.ji.w) * i.w.w;
    return o;
}

// Tangent frame from screen-space derivatives (no tangents needed in the vertex data; mirrored UVs work).
// Rows: direction of increasing u, direction of increasing v, normal.
float3x3 cotangentFrame(float3 N, float3 p, float2 uv) {
    float3 dp1 = ddx(p), dp2 = ddy(p);
    float2 duv1 = ddx(uv), duv2 = ddy(uv);
    float3 dp2perp = cross(dp2, N);
    float3 dp1perp = cross(N, dp1);
    float3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    float3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    float invmax = rsqrt(max(max(dot(T, T), dot(B, B)), 1e-24));
    return float3x3(T * invmax, B * invmax, N);
}
float3 blendDetail(float3 n1, float3 n2) { return normalize(float3(n1.xy + n2.xy, n1.z * n2.z)); }
)" R"(
float4 PSChar(PSIn i) : SV_TARGET {
    clip(i.vis - 0.5);
    lensClip(i.pos.xy); // the support hand ahead of the ACOG must not show through its eyepiece
    float4 t = Tex.Sample(Smp, i.uv);
    float3 base = toLinear(Color.rgb * t.rgb);
    float alpha = Color.a * t.a;
    if (Surf.w > 0.0) clip(alpha - Surf.w);
    int kind = (int)(ChMat.x + 0.5);

    float3 v = normalize(CamPos.xyz - i.wpos);
    float3 ng = normalize(i.nrm);
    if (dot(ng, v) < 0.0) ng = -ng;
    float3x3 tbn = cotangentFrame(ng, i.wpos, i.uv);
    float3 nt = float3(0.0, 0.0, 1.0);
    if (abs(ChMat.y) > 0.5) {
        if (kind == 1) {
            // 4-tap sub-texel smooth normal filter for Cloth: eliminates blocky texel stair-stepping on uniforms.
            float2 nts;
            NormalTex.GetDimensions(nts.x, nts.y);
            float2 dpx = 0.70 / max(nts, float2(64.0, 64.0));
            float3 s0 = NormalTex.Sample(Smp, i.uv + float2( dpx.x,  dpx.y * 0.5)).xyz;
            float3 s1 = NormalTex.Sample(Smp, i.uv + float2(-dpx.x, -dpx.y * 0.5)).xyz;
            float3 s2 = NormalTex.Sample(Smp, i.uv + float2(-dpx.x * 0.5,  dpx.y)).xyz;
            float3 s3 = NormalTex.Sample(Smp, i.uv + float2( dpx.x * 0.5, -dpx.y)).xyz;
            nt = (s0 + s1 + s2 + s3) * 0.5 - 1.0;
        } else {
            nt = NormalTex.Sample(Smp, i.uv).xyz * 2.0 - 1.0;
        }
        nt.y *= -ChMat.y;
        nt.xy *= ChTune.z;
        nt = normalize(nt);
    }
    if (ChMat.w > 0.0) {
        float3 d = DetailTex.Sample(Smp, i.uv * 41.0).xyz * 2.0 - 1.0;
        d.y = -d.y;
        d.xy *= ChMat.w;
        nt = blendDetail(nt, d);
    }

    float ao = 1.0, rough = ChTune.x, metal = ChTune.y;
    if (ChMat.z > 1.5) {
        ao = RaoTex.Sample(Smp, i.uv).r;
    } else if (ChMat.z > 0.5) {
        float3 orm = RaoTex.Sample(Smp, i.uv).rgb;
        ao = orm.r;
        rough = orm.g;
        metal = orm.b;
    }
    ao = lerp(1.0, ao, 0.8);
    rough = roughAA(clamp(rough, 0.05, 1.0), ng);

    // Distance-antialiased procedural ripstop/twill micro-weave for Cloth uniforms (crisp close-up, zero shimmer far).
    float clothMask = 0.0;
    if (kind == 1) {
        clothMask = (1.0 - smoothstep(0.42, 0.68, metal)) * smoothstep(0.22, 0.42, rough);
        // Zero out noisy ORM metallic bleed on woven fabric while keeping genuine metal buckles/hardware (> 0.48) intact.
        metal = lerp(metal, 0.0, clothMask);
        // Keep tactical uniform cloth in a physically matte ripstop/cotton roughness band (0.78..0.94) — never glossy plastic.
        rough = lerp(rough, clamp(0.78 + (rough - 0.30) * 0.24, 0.78, 0.94), clothMask);
        float2 wuv = i.uv * 240.0;
        float2 fw = fwidth(wuv);
        float weaveFade = saturate(1.0 - max(fw.x, fw.y) * 0.48) * clothMask;
        if (weaveFade > 0.01) {
            float wx = sin(wuv.x * 6.2831853);
            float wy = sin(wuv.y * 6.2831853);
            float twill = sin((wuv.x + wuv.y) * 3.1415927);
            float3 wn = normalize(float3((wx * 0.65 + twill * 0.35) * 0.14 * weaveFade,
                                         (wy * 0.65 + twill * 0.35) * 0.14 * weaveFade, 1.0));
            nt = blendDetail(nt, wn);
            base *= 1.0 + (wx * wy * 0.025 + twill * 0.015) * weaveFade;
        }
    }
    float3 n = normalize(mul(nt, tbn));

    float2 ss = screenAo(i.pos);
    ss = lerp(float2(1.0, 1.0), ss, float2(0.58, 0.68));
    float shadow = Fog.w * ss.y;
    if (SunDir.w > 0.5) shadow *= sampleSunShadow(i.wpos, ng, i.pos.xy);
    shadow *= cloudShadowAt(i.wpos);
    if (Weather.x > 0.5 && Weather.x < 1.5 && Weather.y > 0.01) {
        float wChar = Weather.y * saturate(dot(Amb[2].rgb, float3(0.2126, 0.7152, 0.0722)) * 2.2) * smoothstep(-0.2, 0.5, ng.y);
        base *= lerp(1.0, 0.78, wChar * (kind == 1 ? 0.85 : 0.45));
        rough = lerp(rough, min(rough, kind == 1 ? 0.58 : 0.22), wChar * 0.70);
    }
    float occl = ao * ss.x;
    float3 l = SunDir.xyz;
    float3 sun = getSunTint() * (Extra.z * getSunScale());
    float3 h = normalize(l + v);
    float ndl = saturate(dot(n, l));
    float ndv = max(dot(n, v), 1e-3);
    float ndh = saturate(dot(n, h));
    float vdh = saturate(dot(v, h));
    float3 r = reflect(-v, n);
    float a = max(rough * rough, 0.0025);
    float3 diffCol = base * (1.0 - metal);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), base, metal);
    float3 lit;

    if (kind == 2) {
        // Photorealistic skin: multi-scattered RGB normal wrap, terminator-only warm subsurface scatter (zero red shadow tint),
        // translucent backlit rim (ears/nose), skin-cavity warmth, and dual-lobe epidermal lipid specular.
        f0 = float3(0.028, 0.028, 0.028);
        float3 nR = normalize(lerp(n, ng, 0.72)), nG = normalize(lerp(n, ng, 0.42)), nB = normalize(lerp(n, ng, 0.24));
        float3 nl = float3(dot(nR, l), dot(nG, l), dot(nB, l));
        const float3 wrapW = float3(0.24, 0.15, 0.10);
        float3 wd = saturate((nl + wrapW) / (1.0 + wrapW));
        // Subtle warm hemoglobin scatter strictly along the direct sun terminator & backlit thin edges.
        float ngdl = dot(ng, l);
        float termBand = smoothstep(-0.24, 0.06, ngdl) * (1.0 - smoothstep(0.08, 0.46, ngdl));
        float3 sssTerm = float3(0.14, 0.032, 0.012) * termBand * shadow;
        float backScatter = pow(saturate(dot(v, normalize(-l + ng * 0.45))), 3.2) * pow(1.0 - ndv, 1.8) * shadow;
        float3 sssBack = float3(0.22, 0.055, 0.022) * backScatter * ao;
        float3 sh3 = pow(saturate(shadow), float3(0.84, 0.95, 1.0));
        float3 skinOccl = pow(max(occl, 1e-3), float3(0.86, 0.97, 1.04));
        float3 ambD = ambientCube(normalize(lerp(n, ng, 0.52))) * Mtl.w;
        lit = diffCol * (sun * (wd * sh3 + sssTerm) + ambD * skinOccl) + diffCol * sun * sssBack;
        float a1 = max(a, 0.095), a2 = max(a * 0.36, 0.022);
        float3 F = fSchlick(f0, vdh);
        float oilRim = lerp(0.18, 0.30, pow(1.0 - ndv, 2.6));
        float specD = (1.0 - oilRim) * dGgx(ndh, a1) * visSmith(ndl, ndv, a1) + oilRim * dGgx(ndh, a2) * visSmith(ndl, ndv, a2);
        float specOccl = saturate(pow(ndv + occl, exp2(-16.0 * rough - 1.0)) - 1.0 + occl);
        lit += sun * F * specD * PI * ndl * shadow * ao;
        float2 ab = envBrdf(rough, ndv);
        lit += sampleEnvSpec(r, rough) * Mtl.w * (f0 * ab.x + ab.y) * specOccl;
    } else if (kind == 1) {
        // Photorealistic woven tactical cloth: softened fold normal, wrap diffuse, Charlie microfiber grazing sheen,
        // sunlight rim-nap along creases/shoulders, and suppressed mirror specular so uniforms look like real NYCO ripstop.
        float3 nSoft = normalize(lerp(n, ng, 0.24 * clothMask));
        float ndlSoft = saturate(dot(nSoft, l));
        float wd = lerp(ndl, saturate((dot(nSoft, l) + 0.32) / 1.32), clothMask);
        float clothAo = pow(max(ao, 0.24), 1.12);
        float clothOccl = lerp(occl, lerp(1.0, clothAo, 0.78) * ss.x, clothMask);
        float3 F = fSchlick(f0, vdh);
        lit = diffCol * (sun * (1.0 - F * (1.0 - clothMask)) * wd * shadow + ambientCube(nSoft) * Mtl.w * clothOccl);
        float sinH = sqrt(saturate(1.0 - ndh * ndh));
        const float invR = 1.0 / 0.55;
        float dC = (2.0 + invR) * pow(sinH, invR) / (2.0 * PI);
        float vN = 1.0 / (4.0 * (ndlSoft + ndv - ndlSoft * ndv) + 1e-4);
        float3 sheen = lerp(float3(0.07, 0.07, 0.07), sqrt(max(base, 1e-4)) * 0.84 + 0.10, 0.68) * ChTune.w * clothMask;
        float aC = lerp(a, max(a, 0.42), clothMask);
        float specMask = lerp(1.0, 0.16, clothMask);
        float sunNap = pow(1.0 - ndv, 3.6) * smoothstep(-0.15, 0.40, dot(ng, l)) * shadow * clothMask;
        lit += sun * (sheen * (dC * vN * 0.82 + sunNap * 0.16) + F * dGgx(ndh, aC) * visSmith(ndl, ndv, aC) * specMask) * PI * ndlSoft * shadow * ao;
        float2 ab = envBrdf(lerp(rough, max(rough, 0.78), clothMask), ndv);
        float3 envC = lerp(sampleEnvSpec(r, rough), ambientCube(nSoft), clothMask);
        float grazeFuzz = pow(1.0 - ndv, 3.2);
        lit += envC * Mtl.w * ((f0 * ab.x + ab.y) * lerp(1.0, 0.24, clothMask) + sheen * 0.44 * grazeFuzz) * clothOccl;
    } else if (kind == 3) {
        float3 tg = tbn[1];
        tg = normalize(tg - n * dot(tg, n) + 1e-5);
        float3 t1 = normalize(tg + n * 0.12), t2 = normalize(tg - n * 0.10);
        float th1 = dot(t1, h), th2 = dot(t2, h);
        float s1 = pow(sqrt(saturate(1.0 - th1 * th1)), 96.0), s2 = pow(sqrt(saturate(1.0 - th2 * th2)), 26.0);
        float wd = saturate(0.35 + 0.65 * dot(n, l));
        lit = diffCol * (sun * wd * shadow + ambientCube(n) * Mtl.w * occl);
        float edge = smoothstep(-0.12, 0.30, dot(ng, l));
        float hairRim = pow(1.0 - ndv, 3.4) * edge * shadow;
        lit += sun * (0.11 * s1 + 0.18 * s2 * sqrt(max(base, 1e-4)) + 0.20 * hairRim * sqrt(max(base, 0.02))) * edge * shadow * ao;
        lit += sampleEnvSpec(r, 0.42) * Mtl.w * 0.045 * occl;
    } else {
        // Hard surfaces (tactical armor, helmets, goggles, metal buckles, robots) and wet corneal eyes.
        float3 F = fSchlick(f0, vdh);
        float2 ab = envBrdf(rough, ndv);
        float3 ms = ggxMultiScat(f0, ab);
        float specOccl = saturate(pow(ndv + occl, exp2(-16.0 * rough - 1.0)) - 1.0 + occl);
        float3 eyeDiff = (kind == 4) ? diffCol * lerp(0.80, 1.0, ndv) : diffCol;
        lit = eyeDiff * (sun * (1.0 - F) * ndl * shadow + ambientCube(n) * Mtl.w * occl);
        lit += sun * F * ms * dGgx(ndh, a) * visSmith(ndl, ndv, a) * PI * ndl * shadow * microShadow(ao, ndl);
        lit += sampleEnvSpec(r, rough) * Mtl.w * (f0 * ab.x + ab.y) * ms * specOccl * (kind == 4 ? 1.85 : 1.0);
        if (kind == 4) {
            // Wet corneal catchlight & sharp sky glint so character eyes read alive up close.
            float3 fEye = fSchlick(float3(0.032, 0.032, 0.032), vdh);
            lit += sun * fEye * dGgx(ndh, 0.0028) * visSmith(ndl, ndv, 0.0028) * PI * ndl * shadow * 1.4;
            lit += sampleEnvSpec(r, 0.035) * Mtl.w * fEye * 2.1 * occl;
        }
        // Glossy non-metal armor / helmet shell / tactical visor gets a protective clear coat.
        float glossCoat = (kind == 0) ? (1.0 - metal) * smoothstep(0.52, 0.16, rough) * 0.48 : 0.0;
        if (glossCoat > 0.01) {
            float fc = 0.04 + 0.96 * pow(1.0 - ndv, 5.0);
            lit += (sun * fc * dGgx(ndh, 0.012) * visSmith(ndl, ndv, 0.012) * PI * ndl * shadow +
                    sampleEnvSpec(r, 0.10) * Mtl.w * fc * specOccl) * glossCoat;
        }
    }
    lit += evalDynLights(i.wpos, n, v, diffCol, f0, rough) * ao;
    lit += base * Extra.x; // glowing parts (charging station panels, robot optics)
    // CS2 Boost Player Contrast (r_player_visibility_*): toggleable in Graphics Settings (Surf.x > 0.5).
    // Applies distance-scaled silhouette rim, deep-shadow lift, and 0.45x reduced fog density on live 3P combatants!
    bool boostPlayerVis = (Extra.w > 0.5 && Surf.x > 0.5);
    if (boostPlayerVis) {
        float camDist = length(CamPos.xyz - i.wpos);
        float visW = smoothstep(3.5, 14.0, camDist) * (1.0 - smoothstep(55.0, 95.0, camDist));
        float rimF = pow(1.0 - ndv, 2.6) * (0.35 + 0.65 * smoothstep(-0.2, 0.5, ng.y));
        float3 envLift = max(ambientCube(ng), float3(0.08, 0.09, 0.11)) * Mtl.w;
        float lumLit = dot(lit, float3(0.2126, 0.7152, 0.0722));
        float darkLift = (1.0 - smoothstep(0.04, 0.24, lumLit)) * 0.22;
        lit += (envLift * (0.28 * rimF + darkLift) + diffCol * (0.14 * rimF)) * visW;
    }
    // Tag first-person viewmodel arms (Extra.w == 0, opaque) with HDR alpha = 0 so TAA/SSR/volumetrics never ghost onto them.
    float outAlpha = (Extra.w < 0.5 && alpha > 0.99) ? 0.0 : alpha;
    return float4(applyFogEx(lit, i.wpos, boostPlayerVis ? 0.45 : 1.0), outAlpha);
}
)" R"(
// ---- Weapons (PSWeapon): every part of a converted gun (tools/wpnbuild.cpp) is lit as metal / roughness PBR with its own
// tangent-space normal map and occlusion / roughness / metal map (CharCb: ChMat.y normal map sign, 0 none; ChMat.z 1 =
// ORM map; ChTune x / y roughness and metal without a map, z normal strength). SkinMode.x says what the finish parts
// wear (SkinCb above). A finish keeps the surface's relief: the normal map bends its light, the texture's grime and
// wear stay as shading, and with wear chips and scuffs on edges and raised spots let the factory surface show through.
// An image wrap is a printed film: its picture under an optional clear coat (a second, sharp specular layer) that
// smooths the micro relief the way lacquer does.

// The wrap's picture on the gun: three projections in gun space (the sides along the bore, the top and bottom, the
// ends), blended by how the surface faces. Both sides read the right way round (the left side is not a mirror image):
// in the game's weapon space +X is the gun's right, so from the right the picture runs from the stock to the muzzle.
float4 wrapPicture(float3 q, float3 qn) {
    float3 bw = pow(abs(qn), 6.0);
    bw /= max(bw.x + bw.y + bw.z, 1e-5);
    float3 d = q - float3(0.0, WrapB.w, WrapB.z);
    float2 k = float2(1.0, WrapA.y) / max(WrapA.x, 1e-3);
    float cr = cos(WrapA.z), sr = sin(WrapA.z);
    float2 ps = float2(qn.x > 0.0 ? d.z : -d.z, -d.y);
    float2 pt = float2(d.z, qn.y > 0.0 ? d.x : -d.x);
    float2 pe = float2(qn.z > 0.0 ? -d.x : d.x, -d.y);
    ps = float2(ps.x * cr - ps.y * sr, ps.x * sr + ps.y * cr);
    pt = float2(pt.x * cr - pt.y * sr, pt.x * sr + pt.y * cr);
    pe = float2(pe.x * cr - pe.y * sr, pe.x * sr + pe.y * cr);
    float2 o = float2(0.5, 0.5) - WrapB.xy;
    float4 c = float4(0, 0, 0, 0);
    if (bw.x > 0.002) c += bw.x * WrapTex.SampleBias(Smp, ps * k + o, -0.55);
    if (bw.y > 0.002) c += bw.y * WrapTex.SampleBias(Smp, pt * k + o, -0.55);
    if (bw.z > 0.002) c += bw.z * WrapTex.SampleBias(Smp, pe * k + o, -0.55);
    return c;
}

float4 PSWeapon(PSIn i) : SV_TARGET {
    lensClip(i.pos.xy);
    float3 toCam = CamPos.xyz - i.wpos;
    float camDist = length(toCam);
    float3 v = toCam / max(camDist, 1e-4);
    // Smooth near-field detail weight: 1.0 on 1P viewmodels & Loadout turntable, fading cleanly on distant 3P guns.
    float closeW = smoothstep(3.2, 0.9, camDist);
    float reflOn = saturate(WrapC.y);
    float matteOn = 1.0 - reflOn;
    float2 uvDx = ddx(i.uv) * 0.65;
    float2 uvDy = ddy(i.uv) * 0.65;

    float4 t = float4(1, 1, 1, 1);
    if (Fog.z > 0.5) {
        t = Tex.SampleBias(Smp, i.uv, -0.65);
        // Subtle texture-space micro-contrast keeps markings, rails, stippling, and bolt cuts tack-sharp up close.
        float3 tNb = 0.25 * (Tex.SampleBias(Smp, i.uv + uvDx, -0.20).rgb + Tex.SampleBias(Smp, i.uv - uvDx, -0.20).rgb +
                             Tex.SampleBias(Smp, i.uv + uvDy, -0.20).rgb + Tex.SampleBias(Smp, i.uv - uvDy, -0.20).rgb);
        float3 hiFreq = clamp(t.rgb - tNb, -0.22, 0.22);
        t.rgb = saturate(t.rgb + hiFreq * (0.55 * closeW));
    }
    float3 s = saturate(t.rgb * Color.rgb);
    float alpha = Color.a * t.a;
    if (Surf.w > 0.0) clip(alpha - Surf.w);

    float3 ng = normalize(i.nrm);
    if (dot(ng, v) < 0.0) ng = -ng;
    float3 nt = float3(0.0, 0.0, 1.0);
    if (abs(ChMat.y) > 0.5) {
        nt = NormalTex.SampleBias(Smp, i.uv, -0.55).xyz * 2.0 - 1.0;
        nt.y *= -ChMat.y;
        // Boost normal-map relief in reflection-free matte mode so fine grooves, pins, and knurling read crisply.
        nt.xy *= ChTune.z * lerp(1.12, 1.42, matteOn);
        nt = normalize(nt);
    }
    float3x3 tbn = cotangentFrame(ng, i.wpos, i.uv);
    float3 n = normalize(mul(nt, tbn));
    float ao = 1.0, rough = ChTune.x, metal = ChTune.y;
    if (ChMat.z > 0.5) {
        float3 orm = RaoTex.SampleBias(Smp, i.uv, -0.50).rgb;
        ao = orm.r;
        rough = orm.g;
        metal = orm.b;
    }
    float aoCrisp = pow(saturate(ao), lerp(1.10, 1.38, matteOn));

    float3 base = toLinear(s);
    float coat = 0.0;
    if (SkinMode.x > 0.5) {
        float lum = dot(s, float3(0.299, 0.587, 0.114));
        float mx = max(s.r, max(s.g, s.b)), mn = min(s.r, min(s.g, s.b));
        float paint = smoothstep(0.14, 0.22, mx > 0.06 ? (mx - mn) / mx : 0.0);
        float ref = max(lerp(Surf.y, Surf.z, paint), 0.02);
        float hi = max(0.42, ref * 2.6);
        float body = 1.0 - smoothstep(hi, hi + 0.18, lum); // bright steel and white markings keep their own look
        // Keep weapon normal/crevice shading and baked AO razor-sharp through painted skins and vinyl wraps.
        float detail = clamp(pow(max(lum, 1e-3) / ref, 0.55), 0.42, 1.08) * lerp(0.56, 1.0, aoCrisp);
        float3 q = mul(float4(i.wpos, 1.0), InvWorld).xyz;
        float3 fin;
        if (SkinMode.x > 5.5) {
            float3 qn = normalize(mul(float4(ng, 0.0), InvWorld).xyz);
            float4 w = wrapPicture(q, qn);
            // Clamp bright vinyl paint albedo into a physical dielectric range so sunlight does not wash out details.
            fin = min((w.rgb / max(w.a, 1e-3)) * WrapC.z, float3(0.78, 0.78, 0.78));
            body *= saturate(w.a); // see-through parts of the picture show the factory finish
        } else {
            fin = skinPattern(q);
        }
        if (WrapA.w > 0.001) {
            float edge = saturate((1.0 - nt.z) * 6.0);
            float chips = fbm3(q * 160.0) * 0.55 + fbm3(q * 41.0 + 3.7) * 0.45;
            float worn = smoothstep(0.97, 1.02, chips + edge * (0.15 + 0.55 * WrapA.w) + WrapA.w * 0.42 - 0.12);
            body *= 1.0 - worn;
        }
        base = toLinear(lerp(s, saturate(fin * detail), body));
        float wrapRough = SkinMode.x > 5.5 ? max(SkinMode.w, 0.36) : SkinMode.w;
        rough = lerp(rough, clamp(wrapRough + (rough - 0.5) * 0.35, 0.08, 1.0), body);
        metal = lerp(metal, SkinMode.z, body);
        coat = WrapC.x * body;
    }
    rough = roughAA(clamp(rough, 0.045, 1.0), ng);
    metal = saturate(metal);

    float2 ss = screenAo(i.pos);
    float shadow = i.col.a * Fog.w * ss.y;
    if (SunDir.w > 0.5) shadow *= sampleSunShadow(i.wpos, ng, i.pos.xy);
    float occl = lerp(1.0, aoCrisp, lerp(0.85, 0.94, matteOn)) * ss.x;
    float3 l = SunDir.xyz;
    float3 sun = getSunTint() * (Extra.z * getSunScale());
    // A normal-mapped bump can face the sun while the real surface under it faces away: no light leaks round the back.
    float back = smoothstep(-0.10, 0.12, dot(ng, l));
    float3 h = normalize(l + v);
    float ndl = saturate(dot(n, l)) * back;
    float ndv = max(dot(n, v), 1e-3);
    float ndh = saturate(dot(n, h));
    float vdh = saturate(dot(v, h));
    float a = max(rough * rough, 0.002);
    float effMetal = metal * reflOn;
    float3 diffCol = base * (1.0 - effMetal);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), base, effMetal);
    float3 F = fSchlick(f0, vdh) * reflOn;
    float3 amb = ambientCube(n) * Mtl.w;
    float3 lit;
    if (reflOn > 0.001) {
        float2 ab = envBrdf(rough, ndv);
        float3 ms = ggxMultiScat(f0, ab);
        lit = diffCol * (sun * (1.0 - F) * ndl * shadow + amb * occl);
        lit += sun * F * ms * dGgx(ndh, a) * visSmith(ndl, ndv, a) * PI * ndl * shadow * lerp(1.0, microShadow(ao, ndl), 0.65) * 0.72;
        float3 r = reflect(-v, n);
        float3 env = lerp(sampleEnvSpec(r, rough), metalEnv(r), metal * (1.0 - rough) * 0.30);
        lit += env * Mtl.w * (f0 * ab.x + ab.y) * ms * occl * reflOn * 0.42;
        if (coat > 0.001) {
            // Subtle satin protective coat that preserves 82% of the gun's normal-map micro-detail.
            float3 nc = normalize(lerp(n, ng, 0.18));
            float3 hc = normalize(l + v);
            float ndlc = saturate(dot(nc, l)) * back, ndvc = max(dot(nc, v), 1e-3), ndhc = saturate(dot(nc, hc));
            float fc = 0.03 + 0.97 * pow(1.0 - ndvc, 5.0);
            const float ac = 0.030;
            float3 rc = reflect(-v, nc);
            float3 envc = sampleEnvSpec(rc, 0.22) * 0.45;
            float3 layer = sun * fc * dGgx(ndhc, ac) * visSmith(ndlc, ndvc, ac) * PI * ndlc * shadow * 0.65 + envc * Mtl.w * fc * occl;
            float coatAmt = coat * 0.28 * reflOn;
            lit = lit * (1.0 - coatAmt * fc) + coatAmt * layer;
        }
        lit += evalDynLights(i.wpos, n, v, diffCol, f0 * reflOn, rough) * lerp(1.0, ao, 0.6);
        lit += amb * Mtl.z * pow(1.0 - ndv, 5.0) * occl * 0.15 * reflOn;
    } else {
        // Ultra-crisp, 100% reflection-free matte weapon shading:
        // Zero specular, zero environment sheen, zero clear coat, zero Fresnel rim, zero dynamic-light glare.
        // 1) Dark metallic/anodized parts (authored very dark for specular IBL) get a subtle matte charcoal-gunmetal
        //    diffuse floor so black optics, mounts, rails, and slides never crush into flat black silhouettes.
        float lumB = dot(diffCol, float3(0.2126, 0.7152, 0.0722));
        float darkLift = lerp(0.020, 0.052, metal) * smoothstep(0.11, 0.0, lumB);
        float3 matteBase = diffCol + float3(darkLift * 0.96, darkLift * 0.98, darkLift * 1.04);

        // 2) View-independent normal & geometric curvature edge definition sharpens machined chamfers, turrets,
        //    screws, knurling, and rail notches cleanly without any specular reflection.
        float geomEdge = saturate(length(fwidth(ng)) * 0.42);
        float nrmEdge = saturate((1.0 - nt.z) * 2.1);
        float edgeDef = (nrmEdge * 0.22 + geomEdge * 0.26) * aoCrisp * closeW;
        float3 crispDiff = matteBase * (1.0 + edgeDef);

        // 3) Multi-directional matte studio/sky sculpting (pure Lambertian diffuse — zero shine) separates every
        //    angled face, cylinder, and recessed rail even on shadowed sides of black firearms.
        float3 fillA = normalize(float3(-0.35, 0.80, 0.48));
        float3 fillB = normalize(float3(0.55, 0.45, -0.70));
        float sculpt = lerp(0.58, 1.24, saturate(n.y * 0.5 + 0.5)) *
                       lerp(0.76, 1.20, saturate(dot(n, fillA) * 0.5 + 0.5)) *
                       lerp(0.88, 1.12, saturate(dot(n, fillB) * 0.5 + 0.5));
        float sunSoft = (ndl / (1.0 + 0.24 * ndl)) * 0.76;
        float3 diffuseSun = sun * sunSoft * shadow;
        // Soft shadow-side diffuse fill ensures dark receiver/optic details stay readable in shade without glare.
        float3 camUpDir = normalize(v + float3(0.0, 0.55, 0.0));
        float3 shadowFill = (amb + float3(0.06, 0.064, 0.070)) *
                            (0.22 * (1.0 - saturate(ndl * shadow)) * (0.45 + 0.55 * saturate(dot(n, camUpDir))));
        lit = crispDiff * (diffuseSun + amb * sculpt * occl + shadowFill * occl);
        lit += evalDynLights(i.wpos, n, v, crispDiff, float3(0.0, 0.0, 0.0), 1.0) * lerp(1.0, aoCrisp, 0.72);
    }
    // Tag opaque weapon pixels with HDR alpha = 0 so post-process SSR and sun-shaft haze never bleed onto guns.
    float outAlpha = ChMat.x > 0.5 ? 0.0 : alpha;
    return float4(applyFog(lit, i.wpos), outAlpha);
}
)" R"(
// ---- Imported 3D Level Models: full architectural PBR + GPU foliage wind + POM ground impressions + height-driven puddles.
cbuffer LevelCb : register(b6) {
    float4 L0; // x normalY (+1/-1, 0 = synthesize from albedo), y ormKind (0 none, 1 ORM, 2 AO, 3 ORMH with height in A), z roughFactor, w metalFactor
    float4 L1; // x normalStrength, y hasProbeVol (0/1), z moodId (0..3), w realismFx (0/1)
    float4 L2; // xyz probeOrigin, w windAmp (GPU foliage wind sway amplitude)
    float4 L3; // xyz probeInvStep (1/cell, 1/stepY, 1/cell), w 0
    float4 L4; // xyz probeInvDim (1/pnx, 1/pny, 1/pnz), w 0
    float4 L5; // x pomDepth, y puddleLevel, z subsurface, w microDetail
};
Texture3D ProbeR : register(t9);
Texture3D ProbeG : register(t10);
Texture3D ProbeB : register(t11);

// Hierarchical GPU wind vertex shader for trees, pine boughs, ferns, and tall grass (color, depth, and shadow passes stay synced).
// Vertex color: r = trunk/stem flex (0 at roots -> 1 at treetop), g = outer branch/leaf flutter weight, b = per-tree phase seed.
PSIn VSLevelWind(VSIn i) {
    PSIn o;
    float4 w = mul(float4(i.pos, 1.0), World);
    float amp = L2.w;
    if (amp > 0.0005) {
        float t = Weather.z;
        float stormMul = (Weather.x > 0.5 && Weather.x < 1.5) ? (1.0 + 0.55 * Weather.y) : 1.0;
        float trunkW = saturate(i.col.r);
        float leafW = saturate(i.col.g);
        float phase = i.col.b * 6.2831853;
        float2 windDir = float2(0.841, 0.541);
        float2 crossDir = float2(-0.541, 0.841);
        float proj = dot(w.xz, windDir);
        // Traveling world-space gust wave + primary trunk bend (quadratic so roots stay bolted into the soil)
        float gust = 0.58 + 0.42 * sin(proj * 0.13 - t * 1.08 + phase * 0.35);
        float bend = (sin(t * 0.92 + phase + proj * 0.08) * 0.52 + 0.48 * gust) * amp * stormMul * trunkW * trunkW;
        // Secondary branch turbulence + high-frequency leaf/needle flutter
        float sway = sin(t * 1.88 + phase * 1.7 + w.y * 0.68) * (amp * 0.34 * stormMul) * leafW;
        float3 flut = float3(cos(t * 3.45 + w.x * 3.1 + w.z * 2.7),
                             sin(t * 4.25 + w.y * 3.9 + phase) * 0.50,
                             sin(t * 3.80 + w.z * 3.2 - w.x * 1.9)) * (amp * 0.14 * stormMul) * leafW;
        w.xz += windDir * bend + crossDir * sway;
        w.xyz += flut;
    }
    o.wpos = w.xyz;
    o.pos = mul(w, ViewProj);
    o.nrm = mul(float4(i.nrm, 0.0), NormalMat).xyz;
    o.uv = i.uv;
    o.col = i.col;
    o.vis = 1.0;
    return o;
}

void PSCutoutDepth(PSIn i) {
    float a = Tex.Sample(Smp, i.uv).a * Color.a;
    clip(a - 0.5);
}

float3 sampleProbeVol(float3 wpos, float3 ng, float3 n) {
    if (L1.y < 0.5) return ambientCube(n);
    float3 p = wpos + ng * 0.45;
    float3 uvw = ((p - L2.xyz) * L3.xyz + 0.5) * L4.xyz;
    float4 shR = ProbeR.SampleLevel(LmSmp, uvw, 0);
    float4 shG = ProbeG.SampleLevel(LmSmp, uvw, 0);
    float4 shB = ProbeB.SampleLevel(LmSmp, uvw, 0);
    float4 b = float4(1.0, n.x, n.y, n.z);
    float3 avg = max(float3(shR.x, shG.x, shB.x), 0.015);
    float3 irr = max(float3(dot(shR, b), dot(shG, b), dot(shB, b)), avg * 0.16);
    if (L1.z > 0.5 && L1.z < 1.5) irr *= float3(1.12, 0.90, 0.72);
    else if (L1.z >= 1.5 && L1.z < 2.5) irr *= float3(0.78, 0.84, 0.92);
    else if (L1.z >= 2.5) irr *= float3(0.24, 0.29, 0.42);
    return irr;
}

float3 synthAlbedoNormal(float2 uv, float3 tRgb, float camDist, out float microCav) {
    float2 texSz;
    Tex.GetDimensions(texSz.x, texSz.y);
    float valid = smoothstep(2.0, 16.0, min(texSz.x, texSz.y));
    float fade = smoothstep(44.0, 4.0, camDist) * valid;
    microCav = 1.0;
    if (fade <= 0.005) return float3(0.0, 0.0, 1.0);
    float2 duv = 1.0 / max(texSz, float2(64.0, 64.0));
    float lC = dot(tRgb, float3(0.299, 0.587, 0.114));
    float lR = dot(Tex.Sample(Smp, uv + float2(duv.x, 0.0)).rgb, float3(0.299, 0.587, 0.114));
    float lL = dot(Tex.Sample(Smp, uv - float2(duv.x, 0.0)).rgb, float3(0.299, 0.587, 0.114));
    float lU = dot(Tex.Sample(Smp, uv + float2(0.0, duv.y)).rgb, float3(0.299, 0.587, 0.114));
    float lD = dot(Tex.Sample(Smp, uv - float2(0.0, duv.y)).rgb, float3(0.299, 0.587, 0.114));
    float gx = clamp((lL - lR) * 2.5, -0.58, 0.58);
    float gy = clamp((lD - lU) * 2.5, -0.58, 0.58);
    float avg = 0.25 * (lR + lL + lU + lD);
    microCav = saturate(1.0 + (lC - avg) * (2.2 * fade));
    return normalize(float3(gx * fade, gy * fade, 1.0));
}

float3 sampleLevelEnvSpec(float3 r, float rough, float3 localAmb) {
    float locLum = dot(localAmb, float3(0.2126, 0.7152, 0.0722));
    float skyOpen = saturate(locLum * 1.65);
    float3 skyHor = float3(0.58, 0.66, 0.78);
    float3 skyZen = float3(0.08, 0.22, 0.64);
    float3 groundCol = localAmb * 0.38 + float3(0.04, 0.036, 0.032);
    float3 sky = lerp(skyHor, skyZen, pow(saturate(r.y), 0.55));
    float horizonGlow = exp(-abs(r.y) * 9.0) * (0.35 + 0.35 * (1.0 - rough));
    sky += skyHor * horizonGlow;
    float sunPow = lerp(220.0, 6.0, rough * rough);
    float sunSpec = pow(saturate(dot(r, SunDir.xyz)), sunPow) * lerp(2.0, 0.14, rough) * getSunScale();
    sky += getSunTint() * sunSpec * smoothstep(-0.05, 0.08, r.y);
    if (Weather.x > 0.5 && Weather.x < 1.5) sky = lerp(sky, float3(0.18, 0.22, 0.28) * (1.0 + 0.40 * smoothstep(0.0, 0.45, r.y)), 0.82);
    else if (Weather.x >= 1.5 && Weather.x < 2.5) sky = lerp(sky, float3(0.68, 0.50, 0.30), 0.75);
    if (MoodFog.w > 2.5) sky *= 0.22;
    float3 envSharp = lerp(groundCol, sky, smoothstep(-0.08, 0.06, r.y));
    float3 envOutdoor = lerp(envSharp, localAmb, smoothstep(0.10, 0.78, rough));
    float envLum = max(dot(envOutdoor, float3(0.2126, 0.7152, 0.0722)), 0.04);
    float normGain = clamp(locLum / max(envLum * 0.52, 0.04), 0.16, 1.35);
    float3 envNorm = envOutdoor * lerp(normGain, 1.0, skyOpen * 0.65);
    return lerp(localAmb * (0.75 + 0.35 * smoothstep(-0.1, 0.5, r.y)), envNorm, skyOpen);
}

)" R"(
float4 PSLevelPbr(PSIn i) : SV_TARGET {
    float3 vVec = CamPos.xyz - i.wpos;
    float camDist = length(vVec);
    float3 v = vVec / max(camDist, 1e-4);
    float3 ng = normalize(i.nrm);
    if (dot(ng, v) < 0.0) ng = -ng;
    float2 uv = i.uv;
    float2 ddxUv = ddx(uv);
    float2 ddyUv = ddy(uv);
    float3x3 tbn = cotangentFrame(ng, i.wpos, uv);

    // Steep Parallax Occlusion Mapping (POM) + self-shadowing from Quixel 2K Displacement stored in RaoTex.a (ormKind == 3).
    float surfHeight = 0.5;
    float pomShadow = 1.0;
    const bool hasHeight = L0.y > 2.5;
    if (hasHeight) {
        if (L5.x > 0.0005 && camDist < 34.0) {
            float pomFade = smoothstep(34.0, 14.0, camDist);
            float3 vTan = float3(dot(v, tbn[0]), dot(v, tbn[1]), dot(v, tbn[2]));
            float vz = max(abs(vTan.z), 0.30);
            float2 maxOff = -(vTan.xy / vz) * (L5.x * pomFade);
            const float nLayers = lerp(14.0, 8.0, saturate(abs(vTan.z)));
            float layerStep = 1.0 / nLayers;
            float2 dUv = maxOff * layerStep;
            float curDepth = 0.0;
            float2 curUv = uv;
            float h = RaoTex.SampleGrad(Smp, curUv, ddxUv, ddyUv).a;
            float prevH = h;
            [loop] for (int st = 0; st < 14; ++st) {
                if (curDepth >= 1.0 - h || (float)st >= nLayers) break;
                prevH = h;
                curUv += dUv;
                curDepth += layerStep;
                h = RaoTex.SampleGrad(Smp, curUv, ddxUv, ddyUv).a;
            }
            float afterD = (1.0 - h) - curDepth;
            float beforeD = (1.0 - prevH) - (curDepth - layerStep);
            float wInterp = saturate(afterD / min(afterD - beforeD, -1e-4));
            uv = lerp(curUv, curUv - dUv, wInterp);
            surfHeight = saturate(lerp(h, prevH, wInterp));

            // 4-step sun-direction POM micro self-shadowing inside deep tire ruts, gravel crevices, and cracks
            if (camDist < 22.0 && pomFade > 0.05) {
                float3 lTan = float3(dot(SunDir.xyz, tbn[0]), dot(SunDir.xyz, tbn[1]), dot(SunDir.xyz, tbn[2]));
                if (lTan.z > 0.14) {
                    float2 lOff = (lTan.xy / max(lTan.z, 0.25)) * (L5.x * pomFade * 0.85);
                    float occ = 0.0;
                    [unroll] for (int k = 1; k <= 4; ++k) {
                        float fracK = (float)k * 0.25;
                        float sh = RaoTex.SampleGrad(Smp, uv + lOff * fracK, ddxUv, ddyUv).a;
                        float rayH = surfHeight + fracK * (1.0 - surfHeight);
                        occ = max(occ, saturate((sh - rayH) * 5.2));
                    }
                    pomShadow = lerp(1.0, 1.0 - occ * 0.62, smoothstep(22.0, 9.0, camDist));
                }
            }
        } else {
            surfHeight = RaoTex.SampleGrad(Smp, uv, ddxUv, ddyUv).a;
        }
    }

    float4 t = hasHeight ? Tex.SampleGrad(Smp, uv, ddxUv, ddyUv) : Tex.Sample(Smp, uv);
    float alpha = Color.a * t.a;
    if (Surf.w > 0.0) clip(alpha - Surf.w);

    float microCav = 1.0;
    float3 nt;
    if (abs(L0.x) > 0.5) {
        nt = (hasHeight ? NormalTex.SampleGrad(Smp, uv, ddxUv, ddyUv).xyz : NormalTex.Sample(Smp, uv).xyz) * 2.0 - 1.0;
        nt.y *= -L0.x;
        nt.xy *= (L1.x * 1.12);
        nt = normalize(nt);
    } else {
        nt = synthAlbedoNormal(uv, t.rgb, camDist, microCav);
    }
    // Dual-scale close-range micro-detail normal & roughness breakup (keeps Quixel ground & concrete razor-sharp inches away).
    if (L5.w > 0.01 && camDist < 15.0) {
        float mf = smoothstep(15.0, 2.5, camDist) * L5.w;
        float2 mUv = uv * 5.5;
        float n0 = vnoise(mUv * 12.0);
        float nx = vnoise(mUv * 12.0 + float2(0.35, 0.0)) - n0;
        float ny = vnoise(mUv * 12.0 + float2(0.0, 0.35)) - n0;
        nt = normalize(nt + float3(nx, ny, 0.0) * (1.45 * mf));
    }
    float3 n = normalize(mul(nt, tbn));

    float3 albedo = toLinear(Color.rgb * t.rgb);
    float aoTex = 1.0, rough = clamp(L0.z, 0.06, 0.98), metal = saturate(L0.w);
    if (L0.y > 1.5 && L0.y < 2.5) {
        aoTex = pow(saturate(RaoTex.Sample(Smp, uv).r), 1.30);
    } else if (L0.y > 0.5) {
        float3 orm = hasHeight ? RaoTex.SampleGrad(Smp, uv, ddxUv, ddyUv).rgb : RaoTex.Sample(Smp, uv).rgb;
        aoTex = pow(saturate(orm.r), 1.32);
        rough = clamp(orm.g * lerp(0.84, 1.0, L0.z), 0.06, 0.96);
        metal = max(orm.b, L0.w);
    } else {
        aoTex = lerp(0.84, 1.0, microCav);
        rough = clamp(rough + (1.0 - microCav) * 0.14 - 0.04, 0.08, 0.96);
    }
    // Sculpted ground crevice darkening (vertex color G) on terrain surfaces using POM or height-driven puddles.
    if (L5.x > 0.0005 || L5.y > 0.0005) {
        aoTex *= lerp(0.58, 1.0, saturate(i.col.g));
    }

    // World-space macro weathering breakup + worn ground specular sheen (matching PSWorld architectural realism).
    float2 macroCoord = abs(ng.y) > 0.6 ? i.wpos.xz : float2(abs(ng.z) > 0.5 ? i.wpos.x : i.wpos.z, i.wpos.y);
    float macroN = vnoise(macroCoord * 0.14 + 3.7) * 0.65 + vnoise(macroCoord * 0.42 + 11.3) * 0.35;
    albedo *= lerp(0.92, 1.07, macroN);
    rough = clamp(rough + (macroN - 0.5) * 0.13, 0.06, 0.97);
    [branch] if (ng.y > 0.82 && metal < 0.25 && L5.y <= 0.001) {
        float sheen = smoothstep(0.46, 0.78, vnoise(i.wpos.xz * 0.16 + 29.1));
        rough = lerp(rough, max(0.20, rough * 0.68), sheen * 0.52);
    }

    float puddleMask = 0.0;
    // Height-driven realistic puddle pooling inside recessed Quixel mud tire tracks & gravel basins (RoadCraft-style!).
    if (L5.y > 0.001 && ng.y > 0.45) {
        float horizW = smoothstep(0.45, 0.85, ng.y);
        float wetZone = saturate(i.col.r);
        float rainExtra = (Weather.x > 0.5 && Weather.x < 1.5) ? Weather.y * 0.24 : 0.0;
        float puddleNoise = vnoise(i.wpos.xz * 0.22 + 4.1) * 0.65 + vnoise(i.wpos.xz * 0.62 + 11.8) * 0.35;
        float waterLevel = saturate(L5.y * wetZone * (0.72 + 0.52 * puddleNoise) + rainExtra);
        // Glossy darkened damp-mud rim immediately surrounding recessed puddles
        float dampRim = smoothstep(waterLevel + 0.24, waterLevel - 0.02, surfHeight) * wetZone * horizW;
        albedo *= lerp(1.0, 0.40, dampRim * 0.78);
        rough = lerp(rough, min(rough, 0.20), dampRim * 0.78);
        // Mirror-smooth standing water pooling cleanly in the deepest tire-track troughs (surfHeight < waterLevel)
        float rutPuddle = smoothstep(waterLevel + 0.035, waterLevel - 0.055, surfHeight) * saturate(wetZone * 1.45) * horizW;
        if (rutPuddle > 0.01) {
            float2 wRip = float2(sin(i.wpos.x * 8.5 + Weather.z * 2.1 + i.wpos.z * 3.4),
                                 cos(i.wpos.z * 7.8 - Weather.z * 1.9 + i.wpos.x * 2.9)) * 0.008;
            if (Weather.x > 0.5 && Weather.x < 1.5 && Weather.y > 0.05) {
                wRip += rainRipples(i.wpos.xz, Weather.z) * (0.14 * Weather.y);
            }
            float3 waterN = normalize(float3(wRip.x, 1.0, wRip.y));
            n = normalize(lerp(n, waterN, rutPuddle * 0.96));
            albedo = lerp(albedo, albedo * float3(0.42, 0.46, 0.44), rutPuddle * 0.65);
            rough = lerp(rough, 0.022, rutPuddle);
            puddleMask = max(puddleMask, rutPuddle);
        }
    }
    if (Weather.x > 0.5) {
        float moodInv = L1.z >= 2.5 ? 4.0 : 1.0;
        float skyLum = dot(sampleProbeVol(i.wpos, ng, float3(0.0, 1.0, 0.0)), float3(0.2126, 0.7152, 0.0722)) * moodInv;
        float skyOpenL = smoothstep(0.08, 0.26, skyLum);
        if (L5.z > 0.01) {
            // Foliage (pine needles, ferns, grass): rain darkens leaves slightly & adds soft dew sheen, NEVER flat sky-mirror puddles!
            float wetLeaf = Weather.y * skyOpenL * (Weather.x < 1.5 ? 1.0 : 0.0);
            albedo *= lerp(1.0, 0.76, wetLeaf);
            rough = lerp(rough, min(rough, 0.42), wetLeaf * 0.55);
        } else if (L5.y > 0.001) {
            // Surfaces with height-driven Quixel puddles: keep puddles strictly in recessed tracks/valleys (avoid flooding crests!).
            float wetRain = Weather.y * skyOpenL * (Weather.x < 1.5 ? 1.0 : 0.0);
            albedo *= lerp(1.0, 0.62, wetRain * 0.60);
            rough = lerp(rough, min(rough, 0.34), wetRain * 0.58);
        } else {
            float wPuddle = 0.0;
            applyWeatherSurface(i.wpos, ng, skyOpenL, albedo, n, rough, wPuddle);
            puddleMask = max(puddleMask, wPuddle);
        }
    }
    rough = roughAA(rough, ng);
    if (puddleMask > 0.01) rough = lerp(rough, 0.022, puddleMask);

    float2 ss = screenAo(i.pos);
    float capAo, smokeSh;
    evalProxyAoAndSmoke(i.wpos, ng, capAo, smokeSh);
    float shadow = Fog.w * ss.y * lerp(pomShadow, 1.0, puddleMask * 0.85);
    if (SunDir.w > 0.5) shadow *= sampleSunShadow(i.wpos, ng, i.pos.xy);
    shadow *= cloudShadowAt(i.wpos) * smokeSh;

    float3 l = SunDir.xyz;
    float3 sun = getSunTint() * (Extra.z * getSunScale());
    float ndl = saturate(dot(n, l)) * saturate(dot(ng, l) * 4.0);
    float ndv = max(dot(n, v), 1e-3);
    float3 h = normalize(l + v);
    float ndh = saturate(dot(n, h));
    float vdh = saturate(dot(v, h));
    float3 r = reflect(-v, n);
    float a = max(rough * rough, 0.0012);

    // Per-pixel 3D volumetric SH-L1 irradiance probe sampling + full architectural SSAO, crevice AO, capsule AO & sky sync.
    float3 ind = sampleProbeVol(i.wpos, ng, n) * Mtl.w;
    float skySyncL = ProxyMeta.z > 0.01 ? ProxyMeta.z : 1.0;
    float upL = smoothstep(-0.25, 0.75, n.y);
    ind *= lerp(1.0, skySyncL, 0.42 + 0.58 * upL);
    if (ProxyMeta.w > 0.005) ind += float3(0.16, 0.22, 0.38) * (ProxyMeta.w * (0.28 + 0.72 * upL));
    float occl = aoTex * ss.x * capAo;
    float sunAo = lerp(1.0, aoTex, 0.42);
    ind *= lerp(0.84, 1.0, shadow);

    float3 diffCol = albedo * (1.0 - metal);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metal);
    if (puddleMask > 0.01) f0 = lerp(f0, float3(0.020, 0.020, 0.020), puddleMask);
    float3 F = fSchlick(f0, vdh);
    float2 ab = envBrdf(rough, ndv);
    float3 ms = ggxMultiScat(f0, ab);
    float cav = microShadow(aoTex, ndl);
    float3 lit = diffCol * (ind * occl + sun * (1.0 - F) * ndl * shadow * sunAo);
    lit += sun * F * ms * dGgx(ndh, a) * visSmith(ndl, ndv, a) * PI * ndl * shadow * cav;

    // Backlit foliage subsurface translucency (warm sunlight glowing naturally through pine needles, ferns, and tall grass).
    if (L5.z > 0.01) {
        float backView = pow(saturate(dot(-l, v)), 2.6);
        float wrap = saturate((dot(n, -l) + 0.55) / 1.55);
        lit += sun * albedo * float3(0.85, 1.18, 0.42) * ((0.28 * wrap + 0.72 * backView) * L5.z) * (0.35 + 0.65 * shadow);
    }

    float specOccl = saturate(pow(max(ndv + occl, 1e-4), exp2(-16.0 * rough - 1.0)) - 1.0 + occl);
    float3 envRef = sampleLevelEnvSpec(r, rough, ind);
    lit += envRef * (f0 * ab.x + ab.y) * ms * lerp(specOccl, 1.0, puddleMask * 0.65) * (1.0 + puddleMask * 0.45);

    // Glossy window glass, glazed tile, or polished architectural trim gets crisp protective Fresnel clearcoat,
    // plus CS2-style 3-Layer Parallax Interior Mapping (csgo_simple_3layer_parallax) on vertical building windows!
    float glassCoat = (1.0 - metal) * smoothstep(0.42, 0.14, rough) * 0.55;
    if (glassCoat > 0.01) {
        float fc = 0.04 + 0.96 * pow(1.0 - ndv, 5.0);
        // Vertical glossy low-albedo facade glass -> procedural 3-layer 3D interior room (blinds, furniture, back wall/ceiling).
        float winMask = smoothstep(0.28, 0.06, abs(ng.y)) * smoothstep(0.14, 0.34, glassCoat) *
                        smoothstep(0.36, 0.14, lum3(albedo)) * step(L5.z, 0.01) * step(L5.y, 0.001) *
                        smoothstep(1.2, 3.0, i.wpos.y);
        [branch] if (winMask > 0.02) {
            float3 wT, wB;
            worldTangents(ng, wT, wB);
            float2 roomScale = float2(1.0 / 3.0, 1.0 / 3.2);
            float2 wCoord = float2(dot(i.wpos, wT), dot(i.wpos, wB)) * roomScale;
            float2 cellId = floor(wCoord);
            float2 cellUv = frac(wCoord);
            float seed = hash12(cellId + floor(dot(i.wpos, ng) * 0.35) * 19.3);
            float seed2 = hash12(cellId * 2.13 + 7.1);
            // View ray in virtual room tangent space (pointing into the building along -ng).
            float3 vIn = float3(-dot(v, wT), -dot(v, wB), max(dot(v, ng), 0.12));
            float2 slope = vIn.xy / vIn.z;
            // Layer 1 (z = 0.16): venetian blinds / curtains near glass pane.
            float2 uv1 = cellUv + slope * 0.16;
            float blindDrop = lerp(0.18, 0.72, seed2);
            float inBlind = step(uv1.y, blindDrop) * step(0.32, seed);
            float slat = 0.72 + 0.28 * sin(uv1.y * 85.0);
            // Layer 2 (z = 0.46): mid-room architectural partition / office desk silhouette.
            float2 uv2 = cellUv + slope * 0.46;
            float midObj = step(0.62, uv2.y) * smoothstep(0.12, 0.18, abs(uv2.x - (0.30 + seed * 0.40)));
            // Layer 3 (box intersection, depth = 0.85): back wall, ceiling light fixture, side walls, floor.
            float3 rPos = float3(cellUv * 2.0 - 1.0, 0.0);
            float3 rDir = float3(vIn.xy * 2.0, vIn.z / 0.85);
            float3 tMax = (sign(rDir) - rPos) / (rDir + 1e-5 * (abs(rDir) < 1e-5));
            float tHit = min(min(tMax.x > 0.0 ? tMax.x : 1e4, tMax.y > 0.0 ? tMax.y : 1e4), tMax.z > 0.0 ? tMax.z : 1e4);
            float3 hitP = rPos + rDir * min(tHit, 4.0);
            // Classify interior box hit: ceiling (-y), floor (+y), back wall (+z), side walls (+/-x).
            float3 wallCol = lerp(float3(0.32, 0.30, 0.27), float3(0.24, 0.28, 0.33), seed2);
            if (hitP.y < -0.94) {
                float lamp = step(abs(hitP.x), 0.42) * step(abs(hitP.z - 0.50), 0.24);
                wallCol = lerp(float3(0.38, 0.38, 0.40), float3(1.55, 1.38, 1.12), lamp);
            } else if (hitP.y > 0.94) {
                wallCol = float3(0.12, 0.11, 0.10);
            } else if (hitP.z > 0.94) {
                float poster = step(abs(hitP.x - (seed - 0.5) * 0.6), 0.26) * step(abs(hitP.y + 0.1), 0.32);
                wallCol = lerp(wallCol * 0.82, float3(0.45, 0.36, 0.28), poster * 0.55);
            } else {
                wallCol *= 0.65;
            }
            wallCol *= lerp(1.0, 0.45, midObj * 0.65);
            wallCol = lerp(wallCol, float3(0.36, 0.34, 0.31) * slat, inBlind * 0.78);
            // Subtle warm/cool interior lighting probability boosted dramatically in Golden Hour & Night Ops.
            float moodLitProb = MoodFog.w > 2.5 ? 0.58 : (MoodFog.w > 0.5 ? 0.34 : 0.22);
            float isLit = step(1.0 - moodLitProb, seed);
            float3 lampTint = lerp(float3(1.08, 0.86, 0.58), float3(0.84, 0.94, 1.12), step(0.72, seed2));
            float roomGain = isLit > 0.5 ? (MoodFog.w > 2.5 ? 0.68 : 0.34) : (MoodFog.w > 2.5 ? 0.04 : 0.14);
            float3 interior = wallCol * lampTint * roomGain;
            lit += interior * ((1.0 - fc) * winMask * 0.85);
        }
        lit += (sun * fc * dGgx(ndh, 0.010) * visSmith(ndl, ndv, 0.010) * PI * ndl * shadow +
                envRef * fc * specOccl * 1.15) * glassCoat;
    }

    lit += evalDynLights(i.wpos, n, v, diffCol, f0, rough) * aoTex;
    lit += albedo * (Extra.x * (MoodFog.w > 2.5 ? 1.85 : 1.0));
    // Encode standing puddles & glossy surfaces in HDR alpha > 1.0 for exact roughness-gated per-pixel SSR!
    float surfGloss = smoothstep(0.42, 0.10, rough) * (0.42 + 0.58 * metal);
    float outAlpha = (Surf.w > 0.0 && Surf.w < 0.1) ? alpha : (1.0 + max(puddleMask, surfGloss * 0.55));
    return float4(applyFog(lit, i.wpos), outAlpha);
}
)" R"(
// ---- Level models (tools/mapbuild.cpp): their textures hold the lighting baked into the model, so the colour is the
// texture brought into the scene's range (Mtl.w), lamps and signs glowing above it (Extra.x), with the screen-space
// occlusion grounding the players and objects standing in it, plus real/synthesized micro-normals and dynamic lights.
float4 PSBaked(PSIn i) : SV_TARGET {
    float4 t = Tex.Sample(Smp, i.uv);
    float a = t.a * Color.a;
    if (Surf.w > 0.0) clip(a - Surf.w);
    if (Surf.x > 0.5) {
        // Crisp 2-tone comic-book cel shading (clean-lines high-key sunlight + cool periwinkle-lavender shadows).
        float3 n = normalize(i.nrm);
        float3 v = normalize(CamPos.xyz - i.wpos);
        if (Surf.y > 0.5) {
            // Inverted-hull silhouette ink outline: discard front-facing outer shell, keep inner back-facing rim!
            clip(dot(n, v) - 0.02);
            return float4(0.008, 0.010, 0.017, a);
        }
        float3 baseLin = toLinear(saturate(t.rgb * Color.rgb));
        float lum = dot(baseLin, float3(0.299, 0.587, 0.114));
        if (lum < 0.014 && Extra.x < 0.05) {
            // Pure comic-book black ink trims & mullions stay jet-ink black with zero blue wash.
            return float4(baseLin * 0.40, a);
        }
        float3 l = SunDir.xyz;
        float ndl = dot(n, l);
        float sunVis = (SunDir.w > 0.5) ? sampleSunShadow(i.wpos, n, i.pos.xy) : 1.0;
        // Evenly lit indoor comic-book mall: bright overhead skylight + recessed ceiling illumination across EVERY wing,
        // with clean 2-tone architectural form shading and a gentle cool comic shadow accent (never dark indoor rooms!).
        float keyNdl = dot(n, normalize(float3(0.36, 0.86, 0.34)));
        float formStep = smoothstep(-0.18, 0.08, keyNdl);
        float upFill = saturate(n.y * 0.5 + 0.5);
        float3 fillTint = lerp(float3(0.68, 0.71, 0.84), float3(0.76, 0.79, 0.89), upFill);
        float3 litTint = float3(0.95, 0.93, 0.89);
        float3 baseShade = lerp(fillTint, litTint, formStep);
        float3 castCol = lerp(float3(0.86, 0.89, 0.98), float3(1.0, 1.0, 1.0), sunVis);
        float3 shade = (a < 0.96) ? float3(0.82, 0.88, 0.96) : (baseShade * castCol);
        float rim = smoothstep(0.76, 0.88, 1.0 - saturate(dot(n, v))) * formStep * 0.04;
        float3 cc = baseLin * shade * Mtl.w + baseLin * (rim + Extra.x * 0.06);
        float2 ss2 = screenAo(i.pos);
        float aoStep = lerp(0.88, 1.0, smoothstep(0.32, 0.70, ss2.x));
        cc *= (a < 0.96) ? 1.0 : aoStep;
        return float4(applyFog(cc, i.wpos), a);
    }
    float3 baseLin = toLinear(saturate(t.rgb * Color.rgb));
    float3 c = baseLin * Mtl.w * (1.0 + Extra.x);
    float2 ss = screenAo(i.pos);
    float3 vVec = CamPos.xyz - i.wpos;
    float camD = length(vVec);
    float3 vb = vVec / max(camD, 1e-4);
    float3 ng = normalize(i.nrm);
    if (dot(ng, vb) < 0.0) ng = -ng;
    float3x3 tbn = cotangentFrame(ng, i.wpos, i.uv);

    float microCav = 1.0;
    float3 nt;
    if (abs(L0.x) > 0.5) {
        nt = NormalTex.Sample(Smp, i.uv).xyz * 2.0 - 1.0;
        nt.y *= -L0.x;
        nt.xy *= L1.x;
        nt = normalize(nt);
    } else {
        nt = synthAlbedoNormal(i.uv, t.rgb, camD, microCav);
    }
    float3 nb = normalize(mul(nt, tbn));

    float aoTex = 1.0, rough = clamp(L0.z, 0.12, 0.96), metal = saturate(L0.w);
    if (L0.y > 1.5) {
        aoTex = pow(saturate(RaoTex.Sample(Smp, i.uv).r), 1.25);
    } else if (L0.y > 0.5) {
        float3 orm = RaoTex.Sample(Smp, i.uv).rgb;
        aoTex = pow(saturate(orm.r), 1.25);
        rough = clamp(orm.g * lerp(0.86, 1.0, L0.z), 0.10, 0.96);
        metal = max(orm.b, L0.w);
    } else {
        aoTex = lerp(0.88, 1.0, microCav);
        rough = clamp(rough + (1.0 - microCav) * 0.12, 0.14, 0.96);
    }
    rough = roughAA(rough, ng);

    // Subtle tangent-normal overhead relief & grazing sheen preserves authored baked mood while adding tactile depth.
    float capAo, smokeSh;
    evalProxyAoAndSmoke(i.wpos, ng, capAo, smokeSh);
    float reliefShade = lerp(0.92, 1.08, saturate(dot(nb, normalize(ng + float3(0.0, 0.45, 0.0))) * 0.5 + 0.5));
    c *= reliefShade * aoTex * capAo * lerp(1.0, smokeSh, 0.65);
    float fres = pow(1.0 - saturate(dot(nb, vb)), 4.0) * (1.0 - rough * 0.72) * 0.095 * ss.x;
    c += lerp(c * 0.45, float3(0.62, 0.64, 0.68) * Mtl.w, 0.40) * fres;
    c *= lerp(1.0, pow(saturate(ss.x), 1.20) * lerp(1.0, ss.y, 0.62), 0.94);

    // Full dynamic combat lighting (muzzle flashes, explosions, flashbangs, Night Ops flashlight) on baked maps!
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), baseLin, metal);
    c += evalDynLights(i.wpos, nb, vb, baseLin * (1.0 - metal), f0, rough) * aoTex;
    return float4(applyFog(c, i.wpos), a);
}
)";

// Post-processing: bloom, eye adaptation, volumetric sun shafts, screen-space reflections, NVG, and filmic tone mapping.
static const char* kPostSrc = R"(
cbuffer PostCb : register(b0) {
    float4 P0; // x bloom threshold, y knee, z bloom strength, w dt
    float4 P1; // x exposure key, y min exposure, z max exposure, w luminance mip
    float4 P2; // x vignette, y adaptation up rate, z adaptation down rate, w grain seed
    float4 P3; // aiming through the ACOG: x, y eyepiece centre (uv), z its radius (screen heights), w blur outside it
    float4 P4; // x sharpening, y shock chromatic aberration, z low-HP/suppression desat, w mode (0 std, 1 realism SSGI+AgX, 2 comic pencil-art)
    float4 P5; // x sunScreenU, y sunScreenV, z volumetric god-ray strength, w SSR reflection strength
    float4 P6; // x tanHalfFovX, y tanHalfFovY, z projM22, w projM32 (depth reconstruction for SSR)
    float4 P7; // x NVG blend (0..1), y moodId, z depthAvailable (0 or 1), w time
    float4 P8; // xyz tactical flashlight origin (view space), w volumetric beam strength (0 when off)
    float4 P9; // xyz tactical flashlight unit dir (view space), w cos(outerCone)
    float4 P10; // x outdoor rain-on-lens (0..1), y lightning flash (0..1), z ADS DOF (0..1), w anamorphic glint
    float4 P11; // x flashbang peak whiteout (0..1), y burned-in retinal afterimage blend (0..1), z flashTexValid (0/1), w pipBlend (0..1)
};
Texture2D Src : register(t0);
Texture2D Src2 : register(t1);
Texture2D Src3 : register(t2);
Texture2D<float> SceneDepth : register(t3);
Texture2D GiTex : register(t4);
Texture2D SsrTex : register(t5);
Texture2D FlashTex : register(t6);
Texture2D PipTex : register(t7);
SamplerState Lin : register(s0);

struct VO {
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
};
VO VSFull(uint id : SV_VertexID) {
    VO o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.uv = uv;
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}
float luma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

float3 box4(float2 uv) {
    float2 ts;
    Src.GetDimensions(ts.x, ts.y);
    ts = 1.0 / ts;
    return (Src.Sample(Lin, uv + ts * float2(-1, -1)).rgb + Src.Sample(Lin, uv + ts * float2(1, -1)).rgb +
            Src.Sample(Lin, uv + ts * float2(-1, 1)).rgb + Src.Sample(Lin, uv + ts * float2(1, 1)).rgb) * 0.25;
}

float3 karisBox4(float2 uv) {
    float2 ts;
    Src.GetDimensions(ts.x, ts.y);
    ts = 1.0 / ts;
    float3 a = Src.Sample(Lin, uv + ts * float2(-1, -1)).rgb;
    float3 b = Src.Sample(Lin, uv + ts * float2(1, -1)).rgb;
    float3 c = Src.Sample(Lin, uv + ts * float2(-1, 1)).rgb;
    float3 d = Src.Sample(Lin, uv + ts * float2(1, 1)).rgb;
    float wa = 1.0 / (1.0 + luma(a));
    float wb = 1.0 / (1.0 + luma(b));
    float wc = 1.0 / (1.0 + luma(c));
    float wd = 1.0 / (1.0 + luma(d));
    return (a * wa + b * wb + c * wc + d * wd) / max(wa + wb + wc + wd, 1e-4);
}

// Half-resolution bright pass on the exposed image with Karis firefly suppression and a soft knee.
float4 PSBright(VO i) : SV_TARGET {
    float exposure = Src2.Sample(Lin, float2(0.5, 0.5)).r;
    float3 c = karisBox4(i.uv) * exposure;
    float br = max(c.r, max(c.g, c.b));
    float soft = clamp(br - P0.x + P0.y, 0.0, 2.0 * P0.y);
    soft = soft * soft / (4.0 * P0.y + 1e-4);
    float k = max(soft, br - P0.x) / max(br, 1e-4);
    return float4(min(c * k, 40.0), 1.0);
}
float4 PSDown(VO i) : SV_TARGET { return float4(karisBox4(i.uv), 1.0); }
// Tent upsample of the smaller level, added onto the larger one.
float4 PSUp(VO i) : SV_TARGET {
    float2 ts;
    Src.GetDimensions(ts.x, ts.y);
    ts = 1.0 / ts;
    float3 c = Src.Sample(Lin, i.uv).rgb * 4.0;
    c += (Src.Sample(Lin, i.uv + float2(ts.x, 0)).rgb + Src.Sample(Lin, i.uv - float2(ts.x, 0)).rgb +
          Src.Sample(Lin, i.uv + float2(0, ts.y)).rgb + Src.Sample(Lin, i.uv - float2(0, ts.y)).rgb) * 2.0;
    c += Src.Sample(Lin, i.uv + ts).rgb + Src.Sample(Lin, i.uv - ts).rgb + Src.Sample(Lin, i.uv + float2(ts.x, -ts.y)).rgb +
         Src.Sample(Lin, i.uv + float2(-ts.x, ts.y)).rgb;
    return float4(c / 16.0, 1.0);
}
// Log luminance for the average scene brightness (the mip chain averages it).
float4 PSLum(VO i) : SV_TARGET {
    float l = luma(box4(i.uv));
    return float4(log(max(l, 1e-3)), 0, 0, 1);
}
// Eye adaptation: exposure drifts toward key / average luminance (opening up slower than it closes).
float4 PSAdapt(VO i) : SV_TARGET {
    float avg = exp(Src.SampleLevel(Lin, float2(0.5, 0.5), P1.w).r);
    float target = clamp(P1.x / max(avg, 1e-3), P1.y, P1.z);
    float prev = Src2.Sample(Lin, float2(0.5, 0.5)).r;
    float rate = target > prev ? P2.y : P2.z;
    float e = prev <= 0.0 ? target : lerp(prev, target, 1.0 - exp(-P0.w * rate));
    return float4(e, 0, 0, 1);
}
float3 aces(float3 x) { return saturate(x * (2.51 * x + 0.03) / (x * (2.43 * x + 0.59) + 0.14)); }
// AgX Filmic Tone Mapping (Troy Sobotka / Blender 4.2 cinema standard): rolls off intense sunlit yellows/oranges
// cleanly toward photographic white without plastic ACES neon clipping, returning linear display [0..1].
float3 agxContrastApprox(float3 x) {
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return + 15.5     * x4 * x2
           - 40.14    * x4 * x
           + 31.96    * x4
           - 6.868    * x2 * x
           + 0.4298   * x2
           + 0.1191   * x
           - 0.00232;
}
float3 agxTonemap(float3 val) {
    const float3x3 agxMat = float3x3(
        0.842479062253094,  0.0784335999999992, 0.0792237451477643,
        0.0423282422610123, 0.878468636469772,  0.0791661274605434,
        0.0423756549057051, 0.0784336,          0.879142973793104);
    const float3x3 agxMatInv = float3x3(
         1.19687900512017,   -0.0980208811401368, -0.0990297440797205,
        -0.0528968517574562,  1.15190312990417,   -0.0989611768448433,
        -0.0529716355144438, -0.0980434501171241,  1.15107367264116);
    const float minEv = -12.47393;
    const float maxEv = 4.026069;
    // Slight exposure calibration (+12%) so AgX mid-gray matches ACES framing brightness naturally.
    val = max(val * 1.12, 1e-6);
    val = mul(agxMat, val);
    val = clamp(log2(max(val, 1e-6)), minEv, maxEv);
    val = (val - minEv) / (maxEv - minEv);
    val = saturate(agxContrastApprox(val));
    // Subtle Punchy cinema look: rich shadow weight and natural saturation without harsh primaries.
    float lum = dot(val, float3(0.2126, 0.7152, 0.0722));
    val = pow(max(val, 1e-6), 1.14);
    val = saturate(lum + (val - lum) * 1.14);
    val = saturate(mul(agxMatInv, val));
    return pow(max(val, 1e-6), 2.2);
}
float postIgn(float2 p) { return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715)))); }
float postLinZ(float d) { return (-P6.w) / max(P6.z - d, 1e-6); }
float postDepthRaw(float2 uv, float2 dts) {
    int2 p = clamp(int2(uv * dts), int2(0, 0), int2(dts) - 1);
    return SceneDepth.Load(int3(p, 0));
}
float3 postViewPos(float2 uv, float z) {
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    return float3(ndc.x * P6.x * z, ndc.y * P6.y * z, z);
}
)" R"(
float4 PSTonemap(VO i) : SV_TARGET {
    float exposure = Src3.Sample(Lin, float2(0.5, 0.5)).r;
    float2 ts;
    Src.GetDimensions(ts.x, ts.y);
    float2 px = 1.0 / ts;
    float4 c4 = Src.Sample(Lin, i.uv);
    float3 c0 = c4.rgb;
    float worldMask = saturate(c4.a); // 1.0 on world/sky, 0.0 on opaque weapons (prevents SSR/sun-shaft bleed on guns)
    if (P4.y > 0.001) {
        // Impact / explosion shock: subtle radial chromatic aberration at screen edges.
        float2 off = (i.uv - 0.5) * (0.009 * P4.y);
        c0.r = Src.Sample(Lin, i.uv + off).r;
        c0.b = Src.Sample(Lin, i.uv - off).b;
    }
    // Subtle peripheral outdoor rain-on-lens micro-droplets sliding along screen edges (central sightline stays 100% clear).
    if (P10.x > 0.01 && P4.w < 1.5) {
        float2 dEdge = i.uv - 0.5;
        float edgeMask = smoothstep(0.24, 0.48, length(dEdge)) * P10.x;
        if (edgeMask > 0.01) {
            float2 aspect = float2(ts.x / max(ts.y, 1.0), 1.0);
            float2 gridUv = i.uv * aspect * float2(11.0, 7.5);
            float colId = floor(gridUv.x);
            float colSeed = frac(sin(colId * 127.1 + 31.7) * 43758.5453);
            float slideY = gridUv.y - P7.w * (0.48 + 0.36 * colSeed) - colSeed * 9.0;
            float2 cell = float2(colId, floor(slideY));
            float2 f = frac(float2(gridUv.x, slideY)) - 0.5;
            float cellHash = frac(sin(dot(cell, float2(127.1, 311.7))) * 43758.5453);
            if (cellHash > 0.42) {
                float2 ctr = float2((frac(cellHash * 17.3) - 0.5) * 0.45, (frac(cellHash * 31.7) - 0.5) * 0.40);
                float2 df = (f - ctr) * float2(1.0, 0.72);
                float r2 = dot(df, df);
                float rad = 0.06 + 0.06 * frac(cellHash * 53.1);
                if (r2 < rad * rad) {
                    float drop = smoothstep(rad * rad, 0.0, r2);
                    float2 refrUv = saturate(i.uv - df * (0.045 * drop * edgeMask));
                    float3 refr = Src.Sample(Lin, refrUv).rgb;
                    float rim = smoothstep(0.25, 0.85, saturate(-df.y / max(rad, 1e-3))) * drop * edgeMask;
                    c0 = lerp(c0, refr * 1.06 + float3(0.05, 0.06, 0.08) * rim, drop * edgeMask * 0.78);
                }
            }
        }
    }
    // Dedicated half-resolution temporally-accumulated Screen-Space Reflections (SSR) composite (1 fetch, zero full-res march).
    if (P5.w > 0.05 && P7.z > 0.5 && worldMask > 0.02) {
        float rainWet = saturate(P5.w - 1.0);
        float localPuddle = saturate(c4.a - 1.0);
        float effWet = max(rainWet, localPuddle);
        float ssrGain = min(P5.w, 1.0);
        float4 ssr = SsrTex.Sample(Lin, i.uv);
        if (ssr.a > 0.002) {
            float ssrMix = lerp(0.11 * ssrGain, 0.58 * (0.45 + 0.55 * effWet), effWet);
            if (effWet > 0.01) {
                float refFrac = saturate(ssr.a * lerp(ssrMix * 0.80, 0.92, localPuddle)) * worldMask;
                c0 = lerp(c0, ssr.rgb, refFrac);
            } else {
                c0 += ssr.rgb * (ssr.a * ssrMix * worldMask);
            }
        }
    }
    // Volumetric Sun Shafts (God Rays): radial depth-occluded atmospheric scattering streaming past architecture.
    if (P5.z > 0.005 && P7.z > 0.5) {
        float2 toSun = P5.xy - i.uv;
        float distSun = length(toSun);
        float radialFall = saturate(1.0 - distSun * 0.82);
        if (radialFall > 0.01) {
            float jit = postIgn(i.pos.yx + 31.0);
            float2 stepUv = toSun * (1.0 / 12.0) * min(1.0, 0.75 / max(distSun, 0.001));
            float2 curUv = i.uv + stepUv * jit;
            float rays = 0.0;
            float decay = 1.0;
            [loop] for (int k = 0; k < 12; ++k) {
                float2 clamped = saturate(curUv);
                float d = SceneDepth.SampleLevel(Lin, clamped, 0);
                rays += step(0.9988, d) * decay;
                decay *= 0.88;
                curUv += stepUv;
            }
            float3 rayCol = (P7.y > 0.5 && P7.y < 1.5) ? float3(1.35, 0.72, 0.36) : float3(1.05, 0.96, 0.82);
            c0 += rayCol * (rays * (1.0 / 8.5) * radialFall * radialFall * P5.z * lerp(0.12, 1.0, worldMask));
        }
    }
    // Volumetric Tactical Flashlight Beam: depth-occluded 3D cone raymarch with drifting atmospheric dust turbulence.
    if (P8.w > 0.001 && P7.z > 0.5 && worldMask > 0.02) {
        float3 vDir = normalize(postViewPos(i.uv, 1.0));
        if (dot(vDir, P9.xyz) > P9.w - 0.14) {
            float2 dtsF;
            SceneDepth.GetDimensions(dtsF.x, dtsF.y);
            float dF = postDepthRaw(i.uv, dtsF);
            float sceneZ = (dF >= 0.9985) ? 24.0 : min(postLinZ(dF), 24.0);
            float maxT = min(sceneZ / max(vDir.z, 0.25), 22.0);
            float minT = 0.95;
            if (maxT > minT) {
                float jitF = postIgn(i.pos.xy + frac(P7.w * 7.3) * 19.0);
                float stepT = (maxT - minT) * (1.0 / 8.0);
                float beamSum = 0.0;
                float tCur = minT + stepT * jitF;
                [loop] for (int fk = 0; fk < 8; ++fk) {
                    float3 Q = vDir * tCur;
                    float3 toQ = Q - P8.xyz;
                    float qDist = length(toQ);
                    float cosA = dot(toQ / max(qDist, 0.01), P9.xyz);
                    float outerC = smoothstep(P9.w, 0.990, cosA);
                    if (outerC > 0.001) {
                        float innerC = smoothstep(0.955, 0.996, cosA);
                        float radial = outerC * outerC * 0.48 + innerC * innerC * 0.52;
                        float w1 = sin(Q.x * 2.2 + P7.w * 0.65) * cos(Q.y * 2.4 - P7.w * 0.42 + Q.z * 1.1);
                        float dust = 0.80 + 0.24 * w1;
                        float atten = 1.0 / (1.0 + qDist * qDist * 0.18);
                        float nearFade = smoothstep(0.95, 2.4, qDist);
                        float farFade = smoothstep(22.0, 9.5, qDist);
                        beamSum += radial * dust * atten * nearFade * farFade * stepT;
                    }
                    tCur += stepT;
                }
                float3 beamCol = float3(1.04, 0.97, 0.84) * (beamSum * P8.w * 0.042 / max(exposure, 0.85) * worldMask);
                c0 += beamCol;
            }
        }
    }
    bool realismOn = (P4.w > 0.1 && P4.w < 1.5);
    // Screen-Space Global Illumination (SSGI) composite: adds denoised real-time multi-bounce indirect color bleed
    // and subtle crevice sky-occlusion onto world geometry & characters (never sky or first-person guns).
    if (realismOn && P7.z > 0.5 && worldMask > 0.02) {
        float2 dtsGi;
        SceneDepth.GetDimensions(dtsGi.x, dtsGi.y);
        float dGi = postDepthRaw(i.uv, dtsGi);
        if (dGi > 0.001 && dGi < 0.9985) {
            float4 gi = GiTex.Sample(Lin, i.uv);
            float lumC0 = max(luma(c0), 1e-4);
            // Energy-conserving diffuse reflectance proxy: shaded walls & pavements absorb colored bounce light proportionally.
            float3 tintProxy = clamp(c0 / (lumC0 + 0.12), 0.22, 1.38);
            float3 reflProxy = lerp(float3(0.46, 0.46, 0.46), tintProxy * 0.56, 0.56);
            // Multi-bounce indirect ambient occlusion grounds corners, boots, wheels, and doorways softly.
            float giOccl = lerp(0.84, 1.0, saturate(gi.a));
            c0 = c0 * lerp(1.0, giOccl, worldMask) + gi.rgb * reflProxy * (0.95 * P4.w * worldMask);
        }
    }
    float weaponMask = 1.0 - worldMask;
    // FXAA 3.11 perceptual luma edge anti-aliasing right before CAS sharpening: eliminates sub-pixel foliage,
    // chain-link fence, and thin architectural edge crawl cleanly without blurring flat textures.
    if (P4.w < 1.5 && worldMask > 0.5) {
        float3 cNW = Src.Sample(Lin, i.uv + float2(-px.x, -px.y)).rgb;
        float3 cNE = Src.Sample(Lin, i.uv + float2( px.x, -px.y)).rgb;
        float3 cSW = Src.Sample(Lin, i.uv + float2(-px.x,  px.y)).rgb;
        float3 cSE = Src.Sample(Lin, i.uv + float2( px.x,  px.y)).rgb;
        float lM  = sqrt(max(luma(c0),  0.0));
        float lNW = sqrt(max(luma(cNW), 0.0));
        float lNE = sqrt(max(luma(cNE), 0.0));
        float lSW = sqrt(max(luma(cSW), 0.0));
        float lSE = sqrt(max(luma(cSE), 0.0));
        float lMin = min(lM, min(min(lNW, lNE), min(lSW, lSE)));
        float lMax = max(lM, max(max(lNW, lNE), max(lSW, lSE)));
        float lRange = lMax - lMin;
        if (lRange > max(0.045, lMax * 0.14)) {
            float2 dir;
            dir.x = -((lNW + lNE) - (lSW + lSE));
            dir.y =  ((lNW + lSW) - (lNE + lSE));
            float dirReduce = max((lNW + lNE + lSW + lSE) * 0.03125, 0.0078125);
            float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
            dir = clamp(dir * rcpDirMin, -4.0, 4.0) * px;
            float3 rgbA = 0.5 * (Src.Sample(Lin, i.uv + dir * (1.0 / 3.0 - 0.5)).rgb +
                                 Src.Sample(Lin, i.uv + dir * (2.0 / 3.0 - 0.5)).rgb);
            float3 rgbB = rgbA * 0.5 + 0.25 * (Src.Sample(Lin, i.uv + dir * -0.5).rgb +
                                               Src.Sample(Lin, i.uv + dir *  0.5).rgb);
            float lB = sqrt(max(luma(rgbB), 0.0));
            c0 = lerp(c0, (lB < lMin || lB > lMax) ? rgbA : rgbB, 0.72);
        }
    }
    // Photographic local-contrast clarity (wide micro-contrast clamped to prevent edge halos) when Realism FX is active.
    if (realismOn) {
        float2 wOff = px * 2.5;
        float3 wBlur = (Src.Sample(Lin, i.uv + float2( wOff.x,  wOff.y)).rgb +
                        Src.Sample(Lin, i.uv + float2(-wOff.x,  wOff.y)).rgb +
                        Src.Sample(Lin, i.uv + float2( wOff.x, -wOff.y)).rgb +
                        Src.Sample(Lin, i.uv + float2(-wOff.x, -wOff.y)).rgb) * 0.25;
        float3 detailDelta = clamp(c0 - wBlur, -0.14 * max(luma(c0), 0.08), 0.14 * max(luma(c0), 0.08));
        c0 = max(c0 + detailDelta * (0.18 * worldMask + 0.08 * weaponMask), 0.0);
    }
    float sharpAmt = clamp(max(P4.x, 0.38 * weaponMask) + 0.18 * weaponMask * step(0.001, P4.x), 0.0, 0.85);
    if (sharpAmt > 0.001) {
        // Contrast-Adaptive Sharpening (CAS-style): clamps sharpening against local min/max to prevent edge halos.
        float3 n0 = Src.Sample(Lin, i.uv + float2(px.x, 0)).rgb;
        float3 n1 = Src.Sample(Lin, i.uv - float2(px.x, 0)).rgb;
        float3 n2 = Src.Sample(Lin, i.uv + float2(0, px.y)).rgb;
        float3 n3 = Src.Sample(Lin, i.uv - float2(0, px.y)).rgb;
        float3 mn = min(c0, min(min(n0, n1), min(n2, n3)));
        float3 mx = max(c0, max(max(n0, n1), max(n2, n3)));
        float3 nb = (n0 + n1 + n2 + n3) * 0.25;
        float3 amp = saturate(min(mn, max(0.0, 2.0 - mx)) / max(mx, 1e-4));
        c0 = max(c0 + (c0 - nb) * (sharpAmt * (0.45 + 0.55 * sqrt(amp))), 0.0);
    }
    // Through the ACOG / magnified optic the eye focuses through the scope: with PiP scopes enabled (P11.w > 0),
    // the eyepiece composites the independent zoomed secondary lens pass while peripheral vision stays unzoomed!
    if (P3.w > 0.001) {
        float rr = length((i.uv - P3.xy) * ts) / ts.y;
        if (P11.w > 0.01 && rr < P3.z * 1.03) {
            float2 lUv = (i.uv - P3.xy) * float2(ts.x / ts.y, 1.0) / max(P3.z, 1e-4);
            float r2 = dot(lUv, lUv);
            float distort = 1.0 + 0.055 * r2;
            float2 pipUv = saturate(float2(0.5, 0.5) + lUv * (0.46 * distort) * float2(ts.y / ts.x, 1.0));
            float3 pipCol = PipTex.Sample(Lin, pipUv).rgb * float3(0.985, 1.015, 1.005);
            float rimDark = 1.0 - smoothstep(0.78, 1.02, sqrt(r2)) * 0.48;
            float inMask = (1.0 - smoothstep(P3.z * 0.96, P3.z * 1.02, rr)) * P11.w;
            c0 = lerp(c0, pipCol * rimDark, inMask);
        }
        float outside = smoothstep(P3.z, P3.z * 1.05 + 0.004, rr) * P3.w;
        if (outside > 0.001) {
            float jit = frac(sin(dot(i.uv * ts, float2(12.9898, 78.233))) * 43758.5453) * 6.2832;
            float rad = ts.y / 900.0 * 11.0;
            float3 bl = float3(0, 0, 0);
            [unroll] for (int k = 0; k < 16; ++k) {
                float a = jit + k * 2.39996;
                float d = sqrt((k + 0.5) / 16.0) * rad;
                bl += Src.Sample(Lin, i.uv + float2(cos(a), sin(a)) * d * px).rgb;
            }
            c0 = lerp(c0, bl * (0.6 / 16.0), outside);
        }
    } else if (P10.z > 0.01 && P4.w < 1.5) {
        // Subtle cinematic ADS Depth-of-Field: soft peripheral optical focus while keeping optic & sightline 100% sharp.
        float dofRing = smoothstep(0.20, 0.48, length(i.uv - 0.5)) * P10.z;
        if (dofRing > 0.005) {
            float rad = ts.y / 900.0 * (3.2 * dofRing);
            float3 bl = c0;
            [unroll] for (int dk = 0; dk < 6; ++dk) {
                float a = dk * 1.0471975 + 0.35;
                bl += Src.Sample(Lin, saturate(i.uv + float2(cos(a), sin(a)) * rad * px)).rgb;
            }
            c0 = lerp(c0, bl * (1.0 / 7.0), dofRing * 0.72);
        }
    }
    float3 c = c0 * exposure;
    if (P0.z > 0.0005) {
        c += Src2.Sample(Lin, i.uv).rgb * P0.z;
        // Subtle horizontal anamorphic cinema lens glint on intense HDR highlights (muzzle flashes, streetlamps, low sun).
        if (P10.w > 0.005 && P4.w < 1.5) {
            float3 aStreak = Src2.Sample(Lin, saturate(i.uv + float2(0.032, 0.0))).rgb * 0.32 +
                             Src2.Sample(Lin, saturate(i.uv - float2(0.032, 0.0))).rgb * 0.32 +
                             Src2.Sample(Lin, saturate(i.uv + float2(0.072, 0.0))).rgb * 0.18 +
                             Src2.Sample(Lin, saturate(i.uv - float2(0.072, 0.0))).rgb * 0.18;
            float hiMask = smoothstep(0.65, 2.2, luma(aStreak));
            c += aStreak * float3(0.76, 0.90, 1.24) * (P0.z * P10.w * hiMask * 2.2);
        }
    }
    if (realismOn) {
        c = agxTonemap(c);
    } else {
        // Filmic curve on luminance blended with per-channel ACES so highlights roll off naturally without plastic over-saturation.
        float L = max(luma(c), 1e-5);
        float3 hue = c * (aces(float3(L, L, L)).r / L);
        c = lerp(aces(c), saturate(hue), 0.38);
    }
)" R"(
    if (P4.w > 1.5) {
        // Comic Mall Pencil Art mode: pure achromatic graphite pencil sketch on fine white drawing paper (zero color).
        // 1) Multi-channel Sobel on perceptually compressed exposed colors captures ALL ink outlines, sign lettering,
        //    tile grout, wood grain, clothing seams, and facial features BEFORE stripping color.
        float2 pOff = px * 1.15;
        float3 s00 = sqrt(saturate(Src.Sample(Lin, i.uv + float2(-pOff.x, -pOff.y)).rgb * exposure));
        float3 s10 = sqrt(saturate(Src.Sample(Lin, i.uv + float2( 0.0,    -pOff.y)).rgb * exposure));
        float3 s20 = sqrt(saturate(Src.Sample(Lin, i.uv + float2( pOff.x, -pOff.y)).rgb * exposure));
        float3 s01 = sqrt(saturate(Src.Sample(Lin, i.uv + float2(-pOff.x,  0.0   )).rgb * exposure));
        float3 s21 = sqrt(saturate(Src.Sample(Lin, i.uv + float2( pOff.x,  0.0   )).rgb * exposure));
        float3 s02 = sqrt(saturate(Src.Sample(Lin, i.uv + float2(-pOff.x,  pOff.y)).rgb * exposure));
        float3 s12 = sqrt(saturate(Src.Sample(Lin, i.uv + float2( 0.0,     pOff.y)).rgb * exposure));
        float3 s22 = sqrt(saturate(Src.Sample(Lin, i.uv + float2( pOff.x,  pOff.y)).rgb * exposure));
        float3 gx = (s20 + 2.0 * s21 + s22) - (s00 + 2.0 * s01 + s02);
        float3 gy = (s02 + 2.0 * s12 + s22) - (s00 + 2.0 * s10 + s20);
        float colGrad = sqrt(dot(gx, gx) + dot(gy, gy));
        float colEdge = smoothstep(0.11, 0.44, colGrad);

        // 2) Log-depth silhouette edges outline characters, weapons, props, and architectural depth breaks crisply.
        float depthEdge = 0.0;
        if (P7.z > 0.5) {
            float2 dts;
            SceneDepth.GetDimensions(dts.x, dts.y);
            float2 dpx = 1.0 / max(dts, float2(1.0, 1.0));
            float zc = log(max(postLinZ(postDepthRaw(i.uv, dts)), 0.08));
            float zl = log(max(postLinZ(postDepthRaw(i.uv + float2(-dpx.x, 0.0), dts)), 0.08));
            float zr = log(max(postLinZ(postDepthRaw(i.uv + float2( dpx.x, 0.0), dts)), 0.08));
            float zu = log(max(postLinZ(postDepthRaw(i.uv + float2(0.0, -dpx.y), dts)), 0.08));
            float zd = log(max(postLinZ(postDepthRaw(i.uv + float2(0.0,  dpx.y), dts)), 0.08));
            float dz = abs(4.0 * zc - zl - zr - zu - zd);
            depthEdge = smoothstep(0.075, 0.22, dz);
        }

        // 3) Static screen-space cold-press paper tooth (rock-steady with zero animated flicker).
        float2 pix = i.uv * ts;
        float pHash1 = frac(sin(dot(floor(pix * 0.5), float2(127.1, 311.7))) * 43758.5453);
        float pHash2 = frac(sin(dot(floor(pix * 0.25), float2(269.5, 183.3))) * 43758.5453);
        float paperTooth = (pHash1 * 0.6 + pHash2 * 0.4) - 0.5;

        // 4) High-key sketchbook tone mapping: bright clean white paper with rich dark graphite accents.
        float tone = saturate(pow(max(luma(c), 1e-5), 1.0 / 2.2));
        float sketchTone = smoothstep(0.04, 0.88, tone);
        float paperVal = lerp(0.24, 0.96, pow(sketchTone, 0.72));

        // 5) Hand-drawn diagonal graphite pencil hatching & cross-hatching in midtones and shadows.
        float wobble1 = sin((pix.x - pix.y) * 0.045) * 1.1;
        float wobble2 = sin((pix.x + pix.y) * 0.052 + 1.7) * 1.1;
        float h1Coord = (pix.x * 0.7071 + pix.y * 0.7071 + wobble1) * 1.15;
        float h2Coord = (pix.x * 0.7431 - pix.y * 0.6691 + wobble2) * 0.95;
        float stroke1 = smoothstep(0.22, 0.85, abs(sin(h1Coord)) + paperTooth * 0.28);
        float stroke2 = smoothstep(0.26, 0.88, abs(sin(h2Coord)) + paperTooth * 0.28);
        float h1Mask = smoothstep(0.74, 0.34, tone);
        float h2Mask = smoothstep(0.46, 0.16, tone);
        float hatched = paperVal;
        hatched = lerp(hatched, hatched * (0.72 + 0.28 * stroke1), h1Mask * 0.78);
        hatched = lerp(hatched, hatched * (0.66 + 0.34 * stroke2), h2Mask * 0.72);
        float darkInk = 1.0 - smoothstep(0.03, 0.14, tone);
        hatched = lerp(hatched, 0.09, darkInk * 0.92);

        // 6) Crisp 2B/4B graphite contour lines over the hatched drawing paper — strictly R == G == B (no color!).
        float contour = saturate(max(colEdge * 1.15, depthEdge * 0.95));
        float pencilLine = contour * (0.84 + 0.24 * paperTooth);
        float finalG = saturate(lerp(hatched, 0.10, saturate(pencilLine * 0.88)) + paperTooth * 0.026);
        return float4(finalG, finalG, finalG, 1.0);
    }
    float2 d = i.uv - 0.5;
    c *= 1.0 - P2.x * dot(d, d) * 1.6;
    // Grade: subtle shadow toe contrast, warmer highlights, cooler shadows, and low-HP/suppression peripheral desaturation.
    float lg = luma(c);
    if (realismOn) {
        // Clean photographic cinema grade (AgX already carries natural shadow toe & highlight roll-off).
        c *= lerp(float3(0.975, 0.992, 1.028), float3(1.020, 1.004, 0.982), smoothstep(0.08, 0.76, lg));
    } else {
        c *= lerp(float3(0.965, 0.99, 1.045), float3(1.035, 1.005, 0.96), smoothstep(0.10, 0.72, lg));
    }
    float sat = lerp(realismOn ? 1.04 : 1.02, 0.42, saturate(P4.z * smoothstep(0.12, 0.65, length(d))));
    c = saturate(lerp(float3(lg, lg, lg), c, sat));
    // Tactical Night Vision Goggles (NVG): phosphor-green light amplification, subtle scanlines, and goggle edge mask.
    if (P7.x > 0.005) {
        float ampLum = saturate(pow(max(luma(c0 * exposure * 4.4 + Src2.Sample(Lin, i.uv).rgb * 0.45), 1e-4), 0.62));
        float scan = 0.94 + 0.06 * sin(i.uv.y * ts.y * 1.45 + P7.w * 20.0);
        float tube = 1.0 - smoothstep(0.42, 0.68, length(float2(d.x * 1.15, d.y * 1.05)));
        float3 nvgCol = float3(0.16, 1.0, 0.28) * (ampLum * scan * (0.18 + 0.82 * tube)) + float3(0.01, 0.05, 0.015) * tube;
        c = lerp(c, saturate(nvgCol), P7.x);
    }
    // CS2-style Burned-In Flashbang Afterimage (csgo_flashbang_overlay): peak blinding whiteout transitioning smoothly
    // through a softened, high-key retinal ghost of the exact detonation frame back into live gameplay!
    if (P11.x > 0.002 || P11.y > 0.002) {
        float3 ghost = c;
        if (P11.z > 0.5) {
            float2 fOff = px * (3.5 + 8.5 * P11.y);
            float3 fRaw = (FlashTex.Sample(Lin, i.uv).rgb * 2.0 +
                           FlashTex.Sample(Lin, saturate(i.uv + float2( fOff.x,  fOff.y))).rgb +
                           FlashTex.Sample(Lin, saturate(i.uv + float2(-fOff.x,  fOff.y))).rgb +
                           FlashTex.Sample(Lin, saturate(i.uv + float2( fOff.x, -fOff.y))).rgb +
                           FlashTex.Sample(Lin, saturate(i.uv + float2(-fOff.x, -fOff.y))).rgb) * (1.0 / 6.0);
            float3 fTone = saturate(aces(fRaw * exposure * 1.35));
            float fLum = luma(fTone);
            ghost = saturate(lerp(float3(fLum, fLum, fLum), fTone, 0.34) * 1.16 + float3(0.16, 0.15, 0.13));
        }
        c = lerp(c, ghost, saturate(P11.y * 0.86));
        c = lerp(c, float3(1.0, 0.996, 0.986), saturate(P11.x));
    }
    c = pow(max(c, 1e-6), realismOn ? 1.02 : 1.05); // grounded filmic shadow toe for natural contrast
    float3 outc = lerp(c * 12.92, 1.055 * pow(max(c, 1e-6), 1.0 / 2.4) - 0.055, step(0.0031308, c));
    // Triangular-PDF Interleaved Gradient Noise (blue-noise spectrum dithering): eliminates 8-bit sky/smoke banding cleanly.
    float2 dPos = i.pos.xy + frac(P2.w * 17.31) * 59.0;
    float triDither = (postIgn(dPos) + postIgn(dPos + float2(37.0, 17.0)) - 1.0);
    float ditherAmp = (1.5 / 255.0) + 0.005 * (1.0 - lg) + 0.030 * P7.x;
    outc = saturate(outc + triDither * ditherAmp);
    return float4(outc, 1.0);
}
)";

// Particles & lit surface decals: multi-light directional volumetric smoke with depth fade, plus normal/gloss-lit decals.
static const char* kParticleSrc = R"(
cbuffer PartCb : register(b0) {
    row_major float4x4 ViewProj;
    float4 Depth;  // x m22, y m32 (linearise depth prepass), z soft particles on, w sun intensity
    float4 SunDir; // xyz sun direction, w 0
    float4 AmbTop; // rgb sky/top ambient, w 0
    float4 AmbBot; // rgb ground/bottom ambient, w 0
    float4 CamPos; // xyz world camera position, w 0
    float4 DynPos; // xyz fallback light, w = 1/range
    float4 DynCol; // rgb fallback HDR light color
};
cbuffer LightCb : register(b5) {
    row_major float4x4 LightViewProjFar;
    float4 LightMeta; // x numDynLights, y shadowQuality, z 1/shadowW, w 1/shadowH
    float4 DynPosArr[16];
    float4 DynColArr[16];
    float4 SpotPos;
    float4 SpotDir;
    float4 SpotCol;
    float4 MoodSun;
    float4 MoodFog;
    float4 Weather;
    row_major float4x4 SpotViewProj;
    float4 SpotShadowMeta;
    float4 AoCapsules[12];
    float4 SmokeClouds[6];
    float4 ProxyMeta;
};
Texture2D Atlas : register(t0);
Texture2D<float> SceneDepth : register(t1);
Texture2D<float> ShadowMap : register(t2);
SamplerState Smp : register(s0);
SamplerComparisonState ShadowSmp : register(s1);
struct VI {
    float3 pos : POSITION;
    float2 uv : TEXCOORD0;
    float4 col : COLOR0;
    float soft : TEXCOORD1;
    float3 nrm : NORMAL;
};
struct VO {
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
    float4 col : COLOR0;
    float soft : TEXCOORD1;
    float vz : TEXCOORD2;
    float3 wpos : TEXCOORD3;
    float3 nrm : TEXCOORD4;
};
VO VSPart(VI i) {
    VO o;
    o.pos = mul(float4(i.pos, 1.0), ViewProj);
    o.vz = o.pos.w;
    o.uv = i.uv;
    o.col = i.col;
    o.soft = i.soft;
    o.wpos = i.pos;
    o.nrm = i.nrm;
    return o;
}
float softFade(VO i) {
    if (Depth.z < 0.5 || i.soft <= 0.0) return 1.0;
    int2 dp = Depth.z > 1.5 ? int2(i.pos.xy) : (int2(i.pos.xy) / 2); // full-res on Ultra SSAO, half-res on High
    float d = SceneDepth.Load(int3(dp, 0));
    if (d >= 0.99999) return 1.0;
    float sceneZ = (-Depth.y) / max(Depth.x - d, 1e-6);
    return saturate((sceneZ - i.vz) / i.soft);
}
float samplePartShadow(float3 wpos, float bias) {
    if (LightMeta.y <= 0.15) return 1.0;
    float4 lpF = mul(float4(wpos, 1.0), LightViewProjFar);
    if (max(abs(lpF.x), abs(lpF.y)) >= 0.99 || lpF.z <= 0.0 || lpF.z >= 1.0) return 1.0;
    float2 uvF = float2(lpF.x * 0.25 + 0.75, 0.5 - lpF.y * 0.5);
    float2 tx = LightMeta.zw * 1.85;
    float z = lpF.z - bias;
    float s = 0.0;
    s += ShadowMap.SampleCmpLevelZero(ShadowSmp, float2(clamp(uvF.x - tx.x, 0.5005, 0.9995), saturate(uvF.y - tx.y)), z);
    s += ShadowMap.SampleCmpLevelZero(ShadowSmp, float2(clamp(uvF.x + tx.x, 0.5005, 0.9995), saturate(uvF.y - tx.y)), z);
    s += ShadowMap.SampleCmpLevelZero(ShadowSmp, float2(clamp(uvF.x - tx.x, 0.5005, 0.9995), saturate(uvF.y + tx.y)), z);
    s += ShadowMap.SampleCmpLevelZero(ShadowSmp, float2(clamp(uvF.x + tx.x, 0.5005, 0.9995), saturate(uvF.y + tx.y)), z);
    return s * 0.25;
}
float4 PSPart(VO i) : SV_TARGET {
    float4 t = Atlas.Sample(Smp, i.uv);
    float3 base = pow(max(t.rgb, 0.0), 2.2) * i.col.rgb;
    float3 n = normalize(i.nrm);
    float3 l = normalize(SunDir.xyz);
    float3 v = normalize(CamPos.xyz - i.wpos);
    float sunScale = MoodSun.w > 0.001 ? MoodSun.w : 1.0;
    float3 sunTint = MoodSun.w > 0.001 ? MoodSun.rgb : float3(1.12, 1.02, 0.86);
    float3 sunCol = sunTint * (Depth.w * sunScale);
    float ambScale = (MoodFog.w > 2.5) ? 0.16 : ((MoodFog.w > 1.5) ? 0.72 : 1.0);
    float3 amb = lerp(AmbBot.rgb, AmbTop.rgb, n.y * 0.5 + 0.5) * ambScale;
    int nLights = min(16, (int)(LightMeta.x + 0.5));
    float3 lin;
    if (i.soft < 0.0) {
        // CS2-style Normal-Mapped Relief Decals (generate_decal_normals): derive 3D crater / wet-splatter relief normal
        // from atlas height/alpha gradients + cotangent basis, plus sun shadow receiving!
        float gloss = saturate(-i.soft - 0.01);
        float2 dpx = float2(1.0 / 256.0, 1.0 / 256.0);
        float4 tR = Atlas.Sample(Smp, i.uv + float2(dpx.x, 0.0));
        float4 tL = Atlas.Sample(Smp, i.uv - float2(dpx.x, 0.0));
        float4 tU = Atlas.Sample(Smp, i.uv + float2(0.0, dpx.y));
        float4 tD = Atlas.Sample(Smp, i.uv - float2(0.0, dpx.y));
        float hR = tR.a * (0.45 + 0.55 * dot(tR.rgb, float3(0.3, 0.6, 0.1)));
        float hL = tL.a * (0.45 + 0.55 * dot(tL.rgb, float3(0.3, 0.6, 0.1)));
        float hU = tU.a * (0.45 + 0.55 * dot(tU.rgb, float3(0.3, 0.6, 0.1)));
        float hD = tD.a * (0.45 + 0.55 * dot(tD.rgb, float3(0.3, 0.6, 0.1)));
        float3 dp1 = ddx(i.wpos), dp2 = ddy(i.wpos);
        float2 duv1 = ddx(i.uv), duv2 = ddy(i.uv);
        float3 T = cross(dp2, n) * duv1.x + cross(n, dp1) * duv2.x;
        float3 B = cross(dp2, n) * duv1.y + cross(n, dp1) * duv2.y;
        float invM = rsqrt(max(max(dot(T, T), dot(B, B)), 1e-18));
        T *= invM;
        B *= invM;
        float reliefSign = gloss > 0.30 ? -1.45 : 1.75; // raised meniscus on wet blood, recessed crater rim on bullet holes
        n = normalize(n + (T * (hR - hL) + B * (hU - hD)) * reliefSign);
        float decalSunVis = samplePartShadow(i.wpos + n * 0.04, 0.00045);
        float ndl = saturate(dot(n, l)) * decalSunVis;
        float3 diff = base * (amb * 0.85 + sunCol * ndl * 0.72);
        float3 h = normalize(l + v);
        float ndh = saturate(dot(n, h));
        float fres = 0.04 + 0.96 * pow(1.0 - saturate(dot(n, v)), 5.0);
        float specPow = lerp(14.0, 140.0, gloss);
        float3 spec = (sunCol * pow(ndh, specPow) * (0.30 + 2.4 * gloss) * ndl + amb * fres * (0.55 + 0.45 * gloss)) * gloss;
        [loop] for (int k = 0; k < nLights; ++k) {
            float3 dL = DynPosArr[k].xyz - i.wpos;
            float d2 = dot(dL, dL);
            float invR = DynPosArr[k].w;
            float dr2 = d2 * invR * invR;
            if (dr2 < 1.0) {
                float dist = sqrt(max(d2, 1e-4));
                float3 ld = dL / dist;
                float dndl = saturate(dot(n, ld));
                if (dndl > 0.001) {
                    float win = saturate(1.0 - dr2 * dr2);
                    float3 rad = DynColArr[k].rgb * ((win * win) / (1.0 + d2 * 0.40));
                    diff += base * rad * (dndl * 0.65);
                    float3 dh = normalize(ld + v);
                    spec += rad * (pow(saturate(dot(n, dh)), specPow) * (0.28 + 1.8 * gloss) * dndl * gloss);
                }
            }
        }
        if (SpotPos.w > 1e-4) {
            float3 sL = SpotPos.xyz - i.wpos;
            float d2 = dot(sL, sL);
            float dr2 = d2 * SpotPos.w * SpotPos.w;
            if (dr2 < 1.0) {
                float dist = sqrt(max(d2, 1e-4));
                float3 ld = sL / dist;
                float cone = saturate((dot(-ld, SpotDir.xyz) - SpotDir.w) * SpotCol.w);
                float sndl = saturate(dot(n, ld));
                if (cone > 0.001 && sndl > 0.001) {
                    float win = saturate(1.0 - dr2 * dr2);
                    float3 rad = SpotCol.rgb * (cone * cone * win * win / (1.0 + d2 * 0.14));
                    diff += base * rad * (sndl * 0.62);
                    float3 sh = normalize(ld + v);
                    spec += rad * (pow(saturate(dot(n, sh)), specPow) * (0.30 + 2.0 * gloss) * sndl * gloss);
                }
            }
        }
        lin = diff + spec;
    } else {
        // Volumetric smoke / dust / mist: CS2-style sun-shadow receiving (deferred_particle_shadows) +
        // directional sun + all 16 simultaneous dynamic lights + tactical flashlight beam!
        float smokeSunSh = lerp(0.18, 1.0, samplePartShadow(i.wpos + l * 0.25, 0.00055));
        float ndl = dot(n, l) * 0.5 + 0.5;
        float fwdScatter = pow(saturate(dot(-v, l)), 5.0) * 0.38 * smokeSunSh;
        float3 dynGlow = float3(0, 0, 0);
        [loop] for (int k = 0; k < nLights; ++k) {
            float3 dL = DynPosArr[k].xyz - i.wpos;
            float d2 = dot(dL, dL);
            float invR = DynPosArr[k].w;
            float dr2 = d2 * invR * invR;
            if (dr2 < 1.0) {
                float dist = sqrt(max(d2, 1e-4));
                float3 ld = dL / dist;
                float win = saturate(1.0 - dr2 * dr2);
                float phase = 0.50 + 0.35 * saturate(dot(n, ld) * 0.5 + 0.5) + 0.38 * pow(saturate(dot(-v, ld)), 2.5);
                dynGlow += DynColArr[k].rgb * ((win * win) / (1.0 + d2 * 0.32)) * (0.48 * phase);
            }
        }
        if (nLights == 0 && DynPos.w > 1e-4) {
            float3 dL = DynPos.xyz - i.wpos;
            float d2 = dot(dL, dL);
            float dr2 = d2 * DynPos.w * DynPos.w;
            if (dr2 < 1.0) {
                float win = saturate(1.0 - dr2 * dr2);
                dynGlow += DynCol.rgb * ((win * win) / (1.0 + d2 * 0.35)) * 0.55;
            }
        }
        if (SpotPos.w > 1e-4) {
            float3 sL = SpotPos.xyz - i.wpos;
            float d2 = dot(sL, sL);
            float dr2 = d2 * SpotPos.w * SpotPos.w;
            if (dr2 < 1.0) {
                float dist = sqrt(max(d2, 1e-4));
                float3 ld = sL / dist;
                float cone = saturate((dot(-ld, SpotDir.xyz) - SpotDir.w) * SpotCol.w);
                if (cone > 0.001) {
                    float win = saturate(1.0 - dr2 * dr2);
                    float phase = 0.65 + 0.45 * saturate(dot(n, ld) * 0.5 + 0.5);
                    dynGlow += SpotCol.rgb * (cone * cone * win * win / (1.0 + d2 * 0.16)) * (0.42 * phase);
                }
            }
        }
        float3 light = amb * 0.68 + sunCol * ((0.26 + 0.52 * ndl) * smokeSunSh + fwdScatter) + dynGlow;
        lin = base * lerp(float3(1, 1, 1), light, 0.84);
    }
    float3 dv = i.wpos - CamPos.xyz;
    float d = length(dv);
    float f = saturate((d - 45.0) / 195.0);
    float hMul = exp(-max(0.0, 0.5 * (CamPos.y + i.wpos.y)) * 0.018);
    float fogAmt = (1.0 - exp(-f * 1.35 * hMul)) * 0.62;
    float sunAmt = pow(saturate(dot(dv / max(d, 1e-4), l)), 6.0);
    float3 baseFog = MoodSun.w > 0.001 ? MoodFog.rgb : float3(0.55, 0.65, 0.80);
    float3 fogCol = lerp(baseFog, sunTint * (0.95 * sunScale), sunAmt * 0.32);
    lin = lerp(lin, fogCol, fogAmt);
    return float4(lin, t.a * i.col.a * softFade(i));
}
float4 PSPartAdd(VO i) : SV_TARGET {
    float4 t = Atlas.Sample(Smp, i.uv);
    float a = t.a * i.col.a * softFade(i);
    return float4(pow(max(t.rgb, 0.0), 2.2) * i.col.rgb * a, saturate(a * 0.90));
}
)";

// Screen-space ambient occlusion (scalable AO with a spiral of samples) and sun contact shadows (a short ray march
// toward the sun through the depth buffer), both from the depth-only prepass, then a depth-aware blur.
static const char* kAoSrc = R"(
cbuffer AoCb : register(b0) {
    float4 A0; // x tan(fovX/2), y tan(fovY/2), z proj m22, w proj m32
    float4 A1; // x width, y height, z far plane, w AO radius (m)
    float4 A2; // xyz sun direction (view space), w AO intensity
    float4 A3; // x contact shadow length (m), y contact strength, zw blur direction (pixels)
};
Texture2D<float> Depth : register(t0);
Texture2D AoIn : register(t1);

struct VO {
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
};

float linZ(float d) { return A0.w / (d - A0.z); }
float depthAt(int2 p) {
    p = clamp(p, int2(0, 0), int2(A1.xy) - 1);
    return linZ(Depth.Load(int3(p, 0)));
}
float3 viewPos(float2 pix, float z) {
    float2 ndc = float2(pix.x / A1.x * 2.0 - 1.0, 1.0 - pix.y / A1.y * 2.0);
    return float3(ndc.x * A0.x * z, ndc.y * A0.y * z, z);
}
float2 toPixel(float3 p) {
    float2 ndc = float2(p.x / (p.z * A0.x), p.y / (p.z * A0.y));
    return float2((ndc.x * 0.5 + 0.5) * A1.x, (0.5 - ndc.y * 0.5) * A1.y);
}
float3 pointAt(int2 p) { return viewPos(float2(p) + 0.5, depthAt(p)); }
float ign(float2 p) { return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715)))); }

float4 PSAo(VO i) : SV_TARGET {
    int2 pix = int2(i.pos.xy);
    float z = depthAt(pix);
    if (z > A1.z * 0.98) return float4(1, 1, 0, 1); // sky
    float3 P = viewPos(float2(pix) + 0.5, z);
    // Normal from the depth buffer, taking the neighbour on the same surface on each axis.
    float3 pr = pointAt(pix + int2(1, 0)), pl = pointAt(pix - int2(1, 0));
    float3 pd = pointAt(pix + int2(0, 1)), pu = pointAt(pix - int2(0, 1));
    float3 dx = abs(pr.z - z) < abs(z - pl.z) ? pr - P : P - pl;
    float3 dy = abs(pd.z - z) < abs(z - pu.z) ? pd - P : P - pu;
    float3 N = normalize(cross(dx, dy));
    if (dot(N, P) > 0.0) N = -N;

    float noise = ign(i.pos.xy);
    // Ambient occlusion: 12 samples (High) or 24 samples (Ultra full-res HBAO, A3.z > 0.5).
    bool ultraAo = A3.z > 0.5;
    float r = A1.w, r2 = r * r;
    float discPx = min(r * A1.y * 0.5 / (A0.y * z), ultraAo ? 140.0 : 90.0);
    float ao = 1.0;
    if (discPx > 1.0) {
        float sum = 0.0;
        int kSamples = ultraAo ? 24 : 12;
        [loop] for (int s = 0; s < kSamples; ++s) {
            float a = (s + 0.5) / (float)kSamples;
            float ang = a * 6.2831853 * (ultraAo ? 11.0 : 7.0) + noise * 6.2831853;
            float2 off = float2(cos(ang), sin(ang)) * max(a * discPx, 1.0);
            float3 Q = pointAt(int2(i.pos.xy + off));
            float3 v = Q - P;
            float vv = dot(v, v);
            float vn = dot(v, N);
            float f = max(r2 - vv, 0.0);
            sum += f * f * f * max((vn - 0.012 * z - 0.01) / (0.01 + vv), 0.0);
        }
        sum /= r2 * r2 * r2;
        ao = max(0.0, 1.0 - sum * A2.w * (5.0 / (float)kSamples));
        ao = lerp(ao, 1.0, saturate((z - (ultraAo ? 65.0 : 45.0)) / 25.0)); // fade out in the distance
    }

    // Contact shadow: march toward the sun; anything in front of the ray (but not far in front) blocks it.
    float contact = 1.0;
    float3 L = A2.xyz;
    float maxContactZ = ultraAo ? 60.0 : 40.0;
    if (dot(N, L) > 0.03 && z < maxContactZ) {
        int kSteps = ultraAo ? 20 : 14;
        float len = A3.x * (1.0 + z * 0.02);
        float stepLen = len / (float)kSteps;
        float3 start = P + N * (0.006 + z * 0.0015);
        float jitter = ign(i.pos.yx + 17.0);
        float occ = 0.0;
        [loop] for (int st = 0; st < kSteps; ++st) {
            float3 X = start + L * (stepLen * (st + jitter));
            if (X.z < 0.06) break;
            float2 sp = toPixel(X);
            if (sp.x < 0.0 || sp.y < 0.0 || sp.x >= A1.x || sp.y >= A1.y) break;
            float sz = depthAt(int2(sp));
            float dz = X.z - sz;
            float bias = 0.015 + X.z * 0.004;
            if (dz > bias && dz < 0.3 + X.z * 0.01) {
                occ = 1.0 - (st + jitter) / (float)kSteps * 0.4; // farther blockers give a slightly lighter shadow
                break;
            }
        }
        float fade = saturate((maxContactZ - z) / 14.0);
        contact = 1.0 - occ * fade * A3.y;
    }
    return float4(ao, contact, 0, 1);
}

// Separable blur that only mixes pixels at a similar depth (keeps edges sharp).
float4 PSAoBlur(VO i) : SV_TARGET {
    int2 pix = int2(i.pos.xy);
    float z0 = depthAt(pix);
    float2 c = AoIn.Load(int3(pix, 0)).rg;
    if (z0 > A1.z * 0.98) return float4(1, 1, 0, 1);
    static const float kW[5] = {1.0, 0.85, 0.6, 0.35, 0.16};
    float2 sum = c;
    float wsum = 1.0;
    float tol = 0.03 * z0 + 0.04;
    int2 dir = int2(A3.zw);
    [unroll] for (int k = 1; k <= 4; ++k) {
        [unroll] for (int sgn = -1; sgn <= 1; sgn += 2) {
            int2 q = clamp(pix + dir * (k * sgn), int2(0, 0), int2(A1.xy) - 1);
            float w = kW[k] * saturate(1.0 - abs(depthAt(q) - z0) / tol);
            sum += AoIn.Load(int3(q, 0)).rg * w;
            wsum += w;
        }
    }
    return float4(sum / wsum, 0, 1);
}
)";

// Real-time half-resolution Temporal Reprojection Pipeline:
// 1) PSMotion: camera motion vectors (UV velocity + expected prev depth) + half-res linear depth history (MRT).
// 2) PSGi + PSGiTemporal + PSGiBlur: temporally rotated 6-ray long-reach SSGI with variance-clamped accumulation & denoiser.
// 3) PSSsr + PSSsrTemporal: dedicated half-res 16-step binary-refined SSR with variance-clamped temporal accumulation.
static const char* kGiSrc = R"(
cbuffer GiCb : register(b0) {
    float4 G0; // x tanHalfFovX, y tanHalfFovY, z projM22, w projM32
    float4 G1; // x giW, y giH, z blurDirX, w blurDirY (or historyValid 0/1 in temporal passes)
    float4 G2; // x ssrStr, y framePhase (0..1 golden ratio), z rainWet (0..1), w framePhase2 (R2)
    row_major float4x4 CurViewToPrevClip;
};
Texture2D Src : register(t0);
Texture2D<float> SceneDepth : register(t1);
Texture2D HistTex : register(t2);
Texture2D MotionTex : register(t3);
Texture2D<float> PrevDepth : register(t4);
SamplerState Lin : register(s0);

struct VO {
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
};

struct MotionOut {
    float4 motion : SV_TARGET0; // rg = UV velocity (curUv - prevUv), b = expected prev linear Z, a = valid surface (0/1)
    float  depth  : SV_TARGET1; // current half-res linear Z (0 on sky)
};

float giLinZ(float d) { return (-G0.w) / max(G0.z - d, 1e-6); }
int2 giDepthPx(float2 uv, float2 dts) {
    return clamp(int2(uv * dts + 1e-3), int2(0, 0), max(int2(dts) - 1, int2(0, 0)));
}
float giDepthRaw(float2 uv, float2 dts) {
    return SceneDepth.Load(int3(giDepthPx(uv, dts), 0));
}
float3 giViewPos(float2 uv, float z) {
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    return float3(ndc.x * G0.x * z, ndc.y * G0.y * z, z);
}
float3 giViewPosPx(int2 p, float2 invDts, float z) {
    return giViewPos((float2(p) + 0.5) * invDts, z);
}
float giIgn(float2 p) { return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715)))); }

float3 giNormalAt(int2 p0, float2 dts, float z0, out float3 outP) {
    int2 maxP = max(int2(dts) - 1, int2(2, 2));
    int2 pc = clamp(p0, int2(1, 1), maxP - 1);
    float2 invDts = 1.0 / max(dts, float2(1.0, 1.0));
    float zc = (pc.x == p0.x && pc.y == p0.y) ? z0 : giLinZ(SceneDepth.Load(int3(pc, 0)));
    float3 Pc = giViewPosPx(pc, invDts, zc);
    outP = (pc.x == p0.x && pc.y == p0.y) ? Pc : giViewPosPx(p0, invDts, z0);
    float zl = giLinZ(SceneDepth.Load(int3(pc + int2(-1, 0), 0)));
    float zr = giLinZ(SceneDepth.Load(int3(pc + int2( 1, 0), 0)));
    float zu = giLinZ(SceneDepth.Load(int3(pc + int2( 0,-1), 0)));
    float zd = giLinZ(SceneDepth.Load(int3(pc + int2( 0, 1), 0)));
    float3 Pl = giViewPosPx(pc + int2(-1, 0), invDts, zl);
    float3 Pr = giViewPosPx(pc + int2( 1, 0), invDts, zr);
    float3 Pu = giViewPosPx(pc + int2( 0,-1), invDts, zu);
    float3 Pd = giViewPosPx(pc + int2( 0, 1), invDts, zd);
    float3 dx = abs(zr - zc) < abs(zc - zl) ? (Pr - Pc) : (Pc - Pl);
    float3 dy = abs(zd - zc) < abs(zc - zu) ? (Pd - Pc) : (Pc - Pu);
    float3 cr = cross(dx, dy);
    float len2 = dot(cr, cr);
    float3 N = len2 > 1e-12 ? cr * rsqrt(len2) : float3(0.0, 1.0, 0.0);
    if (dot(N, Pc) > 0.0) N = -N;
    return N;
}

MotionOut PSMotion(VO i) {
    MotionOut o;
    float2 dts;
    SceneDepth.GetDimensions(dts.x, dts.y);
    int2 p0 = giDepthPx(i.uv, dts);
    float dRaw = SceneDepth.Load(int3(p0, 0));
    if (dRaw <= 0.0005 || dRaw >= 0.9985) {
        o.motion = float4(0.0, 0.0, 0.0, 0.0);
        o.depth = 0.0;
        return o;
    }
    float z0 = giLinZ(dRaw);
    float2 uv0 = (float2(p0) + 0.5) / max(dts, float2(1.0, 1.0));
    float3 P = giViewPos(uv0, z0);
    float4 prevClip = mul(float4(P, 1.0), CurViewToPrevClip);
    float2 vel = float2(0.0, 0.0);
    float prevZ = z0;
    if (prevClip.w > 0.05) {
        float2 prevNdc = prevClip.xy / prevClip.w;
        float2 prevUv = float2(prevNdc.x * 0.5 + 0.5, 0.5 - prevNdc.y * 0.5);
        vel = uv0 - prevUv;
        prevZ = prevClip.w;
    }
    o.motion = float4(vel, prevZ, 1.0);
    o.depth = z0;
    return o;
}

float4 PSGi(VO i) : SV_TARGET {
    float2 dts;
    SceneDepth.GetDimensions(dts.x, dts.y);
    int2 p0 = giDepthPx(i.uv, dts);
    float dRaw = SceneDepth.Load(int3(p0, 0));
    if (dRaw <= 0.0005 || dRaw >= 0.9985) return float4(0.0, 0.0, 0.0, 1.0);
    float z0 = giLinZ(dRaw);
    if (z0 > 95.0) return float4(0.0, 0.0, 0.0, 1.0);
    float3 P;
    float3 N = giNormalAt(p0, dts, z0, P);
    float3 P0 = P + N * (0.04 + z0 * 0.004);

    // Tangent basis around view-space surface normal N.
    float3 upRef = abs(N.z) < 0.92 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
    float3 T = normalize(cross(upRef, N));
    float3 B = cross(N, T);

    // Spatiotemporal R2 + Golden-Ratio phase rotation: 6 rays/frame x 7 long steps accumulates ~54 unique rays over ~0.1s!
    float noise = frac(giIgn(i.pos.xy) + G2.y);
    float stepJit = frac(giIgn(i.pos.yx + 17.3) + G2.w);
    float3 bounce = float3(0.0, 0.0, 0.0);
    float occ = 0.0;
    const float kGolden = 2.39996323;
    const int kRays = 6;
    [loop] for (int r = 0; r < kRays; ++r) {
        float u1 = (r + 0.5 + (noise - 0.5) * 0.72) / (float)kRays;
        float phi = r * kGolden + noise * 6.2831853;
        float sinT = sqrt(saturate(u1));
        float cosT = sqrt(saturate(1.0 - u1));
        float3 dir = normalize(T * (cos(phi) * sinT) + B * (sin(phi) * sinT) + N * max(cosT, 0.15));
        float stepD = 0.26;
        [loop] for (int st = 0; st < 7; ++st) {
            float marchD = stepD * (0.65 + 0.70 * frac(stepJit + r * 0.37 + st * 0.23));
            float3 Q = P0 + dir * marchD;
            stepD *= 1.88;
            if (Q.z < 0.12) break;
            float2 qUv = float2(Q.x / (Q.z * G0.x) * 0.5 + 0.5, 0.5 - Q.y / (Q.z * G0.y) * 0.5);
            if (qUv.x < 0.015 || qUv.x > 0.985 || qUv.y < 0.015 || qUv.y > 0.985) break;
            float sd = giDepthRaw(qUv, dts);
            if (sd >= 0.9985) continue;
            float sz = giLinZ(sd);
            float dz = Q.z - sz;
            float thick = max(0.35, marchD * 0.52);
            if (dz > 0.035 && dz < thick) {
                float4 hc = Src.SampleLevel(Lin, qUv, 0);
                // Ignore weapon-tagged pixels (alpha == 0) so first-person guns never inject light into walls.
                if (hc.a > 0.05) {
                    float hLum = dot(hc.rgb, float3(0.2126, 0.7152, 0.0722));
                    float3 rad = hc.rgb / (1.0 + hLum * 0.45); // soft firefly clamp
                    float edgeF = saturate(min(min(qUv.x, 1.0 - qUv.x), min(qUv.y, 1.0 - qUv.y)) * 10.0);
                    float distF = 1.0 / (1.0 + marchD * 0.20);
                    bounce += rad * (edgeF * distF);
                    occ += saturate(1.0 - marchD * 0.18) * edgeF;
                }
                break;
            }
        }
    }
    float distFade = smoothstep(88.0, 28.0, z0);
    return float4(bounce * (distFade / (float)kRays), saturate(1.0 - (occ / (float)kRays) * 0.65 * distFade));
}

float4 PSGiTemporal(VO i) : SV_TARGET {
    float4 cur = Src.SampleLevel(Lin, i.uv, 0);
    float4 mot = MotionTex.SampleLevel(Lin, i.uv, 0);
    if (G1.w < 0.5 || mot.a < 0.5) return cur;
    float2 prevUv = i.uv - mot.rg;
    if (prevUv.x < 0.002 || prevUv.x > 0.998 || prevUv.y < 0.002 || prevUv.y > 0.998) return cur;

    int2 prevPx = clamp(int2(prevUv * G1.xy), int2(0, 0), int2(G1.xy) - 1);
    float prevZ = PrevDepth.Load(int3(prevPx, 0));
    float relErr = abs(prevZ - mot.b) / max(mot.b, 0.5);
    if (prevZ <= 0.05 || relErr > 0.09) return cur;

    // 3x3 neighborhood mean + variance AABB clamping prevents trailing on moving soldiers & muzzle flashes.
    float2 px = 1.0 / max(G1.xy, float2(1.0, 1.0));
    float4 m1 = float4(0, 0, 0, 0);
    float4 m2 = float4(0, 0, 0, 0);
    [unroll] for (int dy = -1; dy <= 1; ++dy) {
        [unroll] for (int dx = -1; dx <= 1; ++dx) {
            float4 s = Src.SampleLevel(Lin, saturate(i.uv + float2(dx, dy) * px), 0);
            m1 += s;
            m2 += s * s;
        }
    }
    m1 *= (1.0 / 9.0);
    float4 sigma = sqrt(max(m2 * (1.0 / 9.0) - m1 * m1, 0.0));
    float4 hist = HistTex.SampleLevel(Lin, prevUv, 0);
    hist = clamp(hist, m1 - sigma * 1.75, m1 + sigma * 1.75);

    float speed = length(mot.rg * G1.xy);
    float disocc = saturate((relErr - 0.03) / 0.06);
    float alpha = saturate(lerp(0.11, 0.36, saturate(speed * 0.06)) + disocc * 0.55);
    return lerp(hist, cur, alpha);
}

float4 PSGiBlur(VO i) : SV_TARGET {
    float2 dts;
    SceneDepth.GetDimensions(dts.x, dts.y);
    float d0 = giDepthRaw(i.uv, dts);
    if (d0 <= 0.0005 || d0 >= 0.9985) return float4(0.0, 0.0, 0.0, 1.0);
    float z0 = giLinZ(d0);
    float2 stepUv = G1.zw * (1.50 / max(G1.xy, float2(1.0, 1.0)));
    static const float kW[5] = {1.0, 0.88, 0.64, 0.38, 0.18};
    float4 sum = Src.SampleLevel(Lin, i.uv, 0);
    float wsum = 1.0;
    float tol = max(0.08, z0 * 0.055);
    [unroll] for (int k = 1; k <= 4; ++k) {
        [unroll] for (int sgn = -1; sgn <= 1; sgn += 2) {
            float2 qUv = saturate(i.uv + stepUv * (float)(k * sgn));
            float zq = giLinZ(giDepthRaw(qUv, dts));
            float w = kW[k] * exp(-abs(zq - z0) / tol);
            sum += Src.SampleLevel(Lin, qUv, 0) * w;
            wsum += w;
        }
    }
    return sum / max(wsum, 1e-4);
}
)" R"(
float4 PSSsr(VO i) : SV_TARGET {
    float2 dts;
    SceneDepth.GetDimensions(dts.x, dts.y);
    int2 p0 = giDepthPx(i.uv, dts);
    float dRaw = SceneDepth.Load(int3(p0, 0));
    if (dRaw <= 0.001 || dRaw >= 0.9985) return float4(0.0, 0.0, 0.0, 0.0);
    float4 cSrc = Src.SampleLevel(Lin, i.uv, 0);
    if (cSrc.a <= 0.05) return float4(0.0, 0.0, 0.0, 0.0); // never reflect on first-person weapons
    float localGloss = saturate(cSrc.a - 1.0);
    // Roughness-gated SSR: dry matte masonry/asphalt/dirt (localGloss == 0) never receives fake glossy sheen!
    if (G2.z < 0.02 && localGloss < 0.04) return float4(0.0, 0.0, 0.0, 0.0);
    float rainWet = max(G2.z, localGloss);
    float z0 = giLinZ(dRaw);
    float maxZ = lerp(52.0, 74.0, rainWet);
    if (z0 <= 0.45 || z0 >= maxZ) return float4(0.0, 0.0, 0.0, 0.0);

    float3 P;
    float3 N = giNormalAt(p0, dts, z0, P);
    float3 V = normalize(-P);
    float ndv = saturate(dot(N, V));
    float fres = lerp(pow(1.0 - ndv, 4.5), 0.22 + 0.78 * pow(1.0 - ndv, 2.4), rainWet);
    float horizMask = saturate(N.y * 2.4 - 0.65);
    float glossyMask = saturate(fres * lerp(1.10, 1.60, rainWet)) * horizMask *
                       lerp(smoothstep(0.04, 0.45, localGloss), 1.0, saturate(G2.z * 2.0)) *
                       smoothstep(lerp(46.0, 70.0, rainWet), 6.0, z0);
    if (glossyMask <= 0.025) return float4(0.0, 0.0, 0.0, 0.0);

    float3 R = reflect(-V, N);
    if (R.z <= -0.25) return float4(0.0, 0.0, 0.0, 0.0);
    float3 P0 = P + N * (0.04 + z0 * 0.0045);
    float jitter = frac(giIgn(i.pos.xy) + G2.y);
    float stepD = lerp(0.18, 0.42, saturate(z0 / 24.0));
    float3 hitCol = float3(0.0, 0.0, 0.0);
    float hitW = 0.0;
    float curT = stepD * jitter;
    float prevT = 0.0;
    [loop] for (int st = 1; st <= 20; ++st) {
        curT += stepD;
        float3 Q = P0 + R * curT;
        if (Q.z < 0.12) break;
        float2 qUv = float2(Q.x / (Q.z * G0.x) * 0.5 + 0.5, 0.5 - Q.y / (Q.z * G0.y) * 0.5);
        if (qUv.x < 0.008 || qUv.x > 0.992 || qUv.y < 0.008 || qUv.y > 0.992) break;
        float sd = giDepthRaw(qUv, dts);
        if (sd < 0.9985) {
            float sz = giLinZ(sd);
            float dz = Q.z - sz;
            float bias = 0.045 + curT * 0.012;
            float thick = max(0.65, stepD * 3.8);
            if (dz > bias && dz < thick) {
                // 4-step binary refinement locks reflection crisply onto walls, curbs, and arches with zero step bands.
                float lo = prevT, hi = curT;
                float2 bestUv = qUv;
                [unroll] for (int b = 0; b < 4; ++b) {
                    float mid = 0.5 * (lo + hi);
                    float3 Qm = P0 + R * mid;
                    float2 mUv = float2(Qm.x / (Qm.z * G0.x) * 0.5 + 0.5, 0.5 - Qm.y / (Qm.z * G0.y) * 0.5);
                    float sm = giLinZ(giDepthRaw(mUv, dts));
                    if (Qm.z - sm > 0.025) {
                        hi = mid;
                        bestUv = mUv;
                    } else {
                        lo = mid;
                    }
                }
                float4 hc = Src.SampleLevel(Lin, bestUv, 0);
                if (hc.a > 0.05) {
                    float edgeFade = saturate(min(min(bestUv.x, 1.0 - bestUv.x), min(bestUv.y, 1.0 - bestUv.y)) * 9.0);
                    hitCol = hc.rgb;
                    hitW = edgeFade * (1.0 - (float)st / 23.0);
                }
                break;
            }
        }
        prevT = curT;
        stepD *= 1.14;
    }
    return float4(hitCol, hitW * glossyMask);
}

float4 PSSsrTemporal(VO i) : SV_TARGET {
    float2 px = 1.0 / max(G1.xy, float2(1.0, 1.0));
    float4 cur = Src.SampleLevel(Lin, i.uv, 0);
    float4 mot = MotionTex.SampleLevel(Lin, i.uv, 0);
    if (mot.a < 0.5) return float4(0.0, 0.0, 0.0, 0.0);

    // Lightweight depth-aware 5-tap pre-filter smooths single-frame jitter before temporal accumulation.
    float2 dts;
    SceneDepth.GetDimensions(dts.x, dts.y);
    float z0 = giLinZ(giDepthRaw(i.uv, dts));
    float tol = max(0.08, z0 * 0.045);
    float4 flt = cur;
    float wsum = 1.0;
    float4 m1 = cur;
    float4 m2 = cur * cur;
    static const float2 kOff[4] = {float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1)};
    [unroll] for (int k = 0; k < 4; ++k) {
        float2 qUv = saturate(i.uv + kOff[k] * px);
        float4 s = Src.SampleLevel(Lin, qUv, 0);
        float zq = giLinZ(giDepthRaw(qUv, dts));
        float w = 0.65 * exp(-abs(zq - z0) / tol);
        flt += s * w;
        wsum += w;
        m1 += s;
        m2 += s * s;
    }
    flt /= max(wsum, 1e-4);
    if (G1.w < 0.5) return flt;

    float2 prevUv = i.uv - mot.rg;
    if (prevUv.x < 0.002 || prevUv.x > 0.998 || prevUv.y < 0.002 || prevUv.y > 0.998) return flt;
    int2 prevPx = clamp(int2(prevUv * G1.xy), int2(0, 0), int2(G1.xy) - 1);
    float prevZ = PrevDepth.Load(int3(prevPx, 0));
    float relErr = abs(prevZ - mot.b) / max(mot.b, 0.5);
    if (prevZ <= 0.05 || relErr > 0.08) return flt;

    m1 *= 0.2;
    float4 sigma = sqrt(max(m2 * 0.2 - m1 * m1, 0.0));
    float4 hist = HistTex.SampleLevel(Lin, prevUv, 0);
    hist = clamp(hist, m1 - sigma * 1.55, m1 + sigma * 1.55);

    float speed = length(mot.rg * G1.xy);
    float disocc = saturate((relErr - 0.025) / 0.055);
    float alpha = saturate(lerp(0.14, 0.42, saturate(speed * 0.07)) + disocc * 0.55);
    return lerp(hist, flt, alpha);
}

// Full-res Halton-jittered Temporal Anti-Aliasing (TAA) with Karis tone-weighted 3x3 YCoCg variance AABB clamping.
float3 taaToYCoCg(float3 c) {
    return float3(0.25 * c.r + 0.5 * c.g + 0.25 * c.b, 0.5 * c.r - 0.5 * c.b, -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);
}
float3 taaFromYCoCg(float3 y) {
    return float3(y.x + y.y - y.z, y.x + y.z, y.x - y.y - y.z);
}
float3 taaTonemap(float3 c) { return c / (1.0 + max(c.r, max(c.g, c.b))); }
float3 taaUntonemap(float3 c) { return c / max(1.0 - max(c.r, max(c.g, c.b)), 1e-3); }

float4 PSTaa(VO i) : SV_TARGET {
    float4 cur = Src.SampleLevel(Lin, i.uv, 0);
    // Bypass first-person weapon pixels (alpha == 0) completely so optics, irons, and swaying rifles never ghost!
    if (G1.w < 0.5 || cur.a < 0.05) return cur;
    float4 mot = MotionTex.SampleLevel(Lin, i.uv, 0);
    if (mot.a < 0.5) return cur;
    float2 prevUv = i.uv - mot.rg;
    if (prevUv.x < 0.001 || prevUv.x > 0.999 || prevUv.y < 0.001 || prevUv.y > 0.999) return cur;

    float2 prevDim;
    PrevDepth.GetDimensions(prevDim.x, prevDim.y);
    int2 prevPx = clamp(int2(prevUv * prevDim), int2(0, 0), max(int2(prevDim) - 1, int2(0, 0)));
    float prevZ = PrevDepth.Load(int3(prevPx, 0));
    float relErr = abs(prevZ - mot.b) / max(mot.b, 0.5);
    if (prevZ <= 0.05 || relErr > 0.10) return cur;

    float2 px = 1.0 / max(G1.xy, float2(1.0, 1.0));
    float3 m1 = float3(0, 0, 0);
    float3 m2 = float3(0, 0, 0);
    [unroll] for (int dy = -1; dy <= 1; ++dy) {
        [unroll] for (int dx = -1; dx <= 1; ++dx) {
            float3 s = taaToYCoCg(taaTonemap(max(Src.SampleLevel(Lin, saturate(i.uv + float2(dx, dy) * px), 0).rgb, 0.0)));
            m1 += s;
            m2 += s * s;
        }
    }
    m1 *= (1.0 / 9.0);
    float3 sigma = sqrt(max(m2 * (1.0 / 9.0) - m1 * m1, 0.0));
    float3 histRgb = max(HistTex.SampleLevel(Lin, prevUv, 0).rgb, 0.0);
    float3 histY = clamp(taaToYCoCg(taaTonemap(histRgb)), m1 - sigma * 1.25, m1 + sigma * 1.25);
    float3 curY = taaToYCoCg(taaTonemap(max(cur.rgb, 0.0)));

    float speed = length(mot.rg * G1.xy);
    float disocc = saturate((relErr - 0.03) / 0.07);
    float alpha = saturate(lerp(0.10, 0.34, saturate(speed * 0.09)) + disocc * 0.55);
    float3 res = max(taaUntonemap(saturate(taaFromYCoCg(lerp(histY, curY, alpha)))), 0.0);
    return float4(res, cur.a);
}
)";


Renderer::Renderer() = default;
Renderer::~Renderer() { shutdown(); }

bool Renderer::init(HWND hwnd, int width, int height) {
    hwnd_ = hwnd;
    width_ = std::max(64, width);
    height_ = std::max(64, height);
    uiScale_ = height_ / 1080.0f;
    sunDir_ = normalize(Vec3{-0.38f, 0.80f, -0.46f});

    if (!createDevice(hwnd)) return false;

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2dFactory_))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(&dwFactory_)))) {
        return false;
    }
    createTextFormats();
    if (!createTargets()) return false;
    const ULONGLONG tPipe = GetTickCount64();
    if (!createPipeline()) return false;
    const ULONGLONG tTex = GetTickCount64();
    createTextures();
    createParticleResources();
    const ULONGLONG tMod = GetTickCount64();
    models_.load(device_, ctx_);
    const ULONGLONG tEnd = GetTickCount64();
    char msg[160];
    std::snprintf(msg, sizeof(msg), "Vectorpoint renderer init: shaders %.2f s, textures %.2f s, models %.2f s\n",
                  (tTex - tPipe) / 1000.0, (tMod - tTex) / 1000.0, (tEnd - tMod) / 1000.0);
    OutputDebugStringA(msg);
    return true;
}

bool Renderer::createDevice(HWND hwnd) {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 3,
                                   D3D11_SDK_VERSION, &device_, &got, &ctx_);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, 3, D3D11_SDK_VERSION,
                               &device_, &got, &ctx_);
    }
    if (FAILED(hr)) return false;

    IDXGIDevice* dxgiDevice = nullptr;
    IDXGIAdapter* adapter = nullptr;
    IDXGIFactory* factory = nullptr;
    device_->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDevice));
    {
        IDXGIDevice1* dxgiDevice1 = nullptr;
        if (SUCCEEDED(device_->QueryInterface(__uuidof(IDXGIDevice1), reinterpret_cast<void**>(&dxgiDevice1))) && dxgiDevice1) {
            dxgiDevice1->SetMaximumFrameLatency(1); // avoid 3-frame GPU queueing stutter on laptop GPUs
            dxgiDevice1->Release();
        }
    }
    dxgiDevice->GetAdapter(&adapter);
    if (adapter) {
        DXGI_ADAPTER_DESC desc{};
        if (SUCCEEDED(adapter->GetDesc(&desc))) {
            char name[128]{};
            WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name) - 1, nullptr, nullptr);
            gpuName_ = name;
            gpuVramMb_ = static_cast<int>(desc.DedicatedVideoMemory / (1024ull * 1024ull));
        }
    }
    adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory));

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferDesc.Width = width_;
    sd.BufferDesc.Height = height_;
    sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.Windowed = TRUE;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    hr = factory->CreateSwapChain(device_, &sd, &swapChain_);
    flipModel_ = SUCCEEDED(hr);
    if (FAILED(hr)) {
        sd.BufferCount = 1;
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        hr = factory->CreateSwapChain(device_, &sd, &swapChain_);
    }
    factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    safeRelease(factory);
    safeRelease(adapter);
    safeRelease(dxgiDevice);
    if (FAILED(hr)) return false;

    maxMsaa_ = 1;
    for (UINT samples : {8u, 4u, 2u}) {
        UINT q = 0;
        if (SUCCEEDED(device_->CheckMultisampleQualityLevels(DXGI_FORMAT_R16G16B16A16_FLOAT, samples, &q)) && q > 0) {
            maxMsaa_ = samples;
            break;
        }
    }
#pragma warning(suppress : 4996)
    const char* msaaEnv = std::getenv("US_MSAA"); // dev: cap the scene's multisampling (1 = off)
    const UINT msaaCap = msaaEnv ? static_cast<UINT>(std::max(1, std::atoi(msaaEnv))) : std::min(4u, maxMsaa_);
    msaaSamples_ = 1;
    for (UINT samples : {8u, 4u, 2u}) {
        if (samples > msaaCap) continue;
        UINT q = 0;
        if (SUCCEEDED(device_->CheckMultisampleQualityLevels(DXGI_FORMAT_R16G16B16A16_FLOAT, samples, &q)) && q > 0) {
            msaaSamples_ = samples;
            msaaQuality_ = 0;
            break;
        }
    }
    return true;
}

bool Renderer::createTargets() {
    if (FAILED(swapChain_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer_)))) {
        return false;
    }
    device_->CreateRenderTargetView(backBuffer_, nullptr, &backRtv_);

    sceneW_ = std::max(16, static_cast<int>(std::lround(width_ * sceneScale_)));
    sceneH_ = std::max(16, static_cast<int>(std::lround(height_ * sceneScale_)));
    if (!createSceneTargets()) return false;

    IDXGISurface* surface = nullptr;
    backBuffer_->QueryInterface(__uuidof(IDXGISurface), reinterpret_cast<void**>(&surface));
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    HRESULT hr = d2dFactory_->CreateDxgiSurfaceRenderTarget(surface, &props, &d2dRt_);
    safeRelease(surface);
    if (FAILED(hr)) return false;
    d2dRt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    d2dRt_->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush_);
    if (!createPostTargets()) return false;

    ID2D1GradientStopCollection* stops = nullptr;
    D2D1_GRADIENT_STOP gs[3] = {{0.0f, D2D1::ColorF(0.6f, 0.0f, 0.0f, 0.0f)},
                                {0.6f, D2D1::ColorF(0.6f, 0.0f, 0.0f, 0.0f)},
                                {1.0f, D2D1::ColorF(0.6f, 0.0f, 0.0f, 0.8f)}};
    d2dRt_->CreateGradientStopCollection(gs, 3, &stops);
    if (stops) {
        float rx = width_ * 0.62f;
        float ry = height_ * 0.62f;
        d2dRt_->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(D2D1::Point2F(width_ * 0.5f, height_ * 0.5f), D2D1::Point2F(0, 0), rx, ry),
            stops, &vignette_);
        safeRelease(stops);
    }
    return true;
}

bool Renderer::createSceneTargets() {
    if (msaaSamples_ > 1) {
        D3D11_TEXTURE2D_DESC cd{};
        cd.Width = sceneW_;
        cd.Height = sceneH_;
        cd.MipLevels = 1;
        cd.ArraySize = 1;
        cd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; // HDR scene colour (multisampled)
        cd.SampleDesc.Count = msaaSamples_;
        cd.SampleDesc.Quality = msaaQuality_;
        cd.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device_->CreateTexture2D(&cd, nullptr, &msaaColor_))) return false;
        device_->CreateRenderTargetView(msaaColor_, nullptr, &msaaRtv_);
    }

    D3D11_TEXTURE2D_DESC dd{};
    dd.Width = sceneW_;
    dd.Height = sceneH_;
    dd.MipLevels = 1;
    dd.ArraySize = 1;
    dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    dd.SampleDesc.Count = msaaSamples_;
    dd.SampleDesc.Quality = msaaSamples_ > 1 ? msaaQuality_ : 0;
    dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (FAILED(device_->CreateTexture2D(&dd, nullptr, &depthTex_))) return false;
    device_->CreateDepthStencilView(depthTex_, nullptr, &dsv_);
    return true;
}

void Renderer::applySceneScale(float scale) {
    scale = std::clamp(scale, 0.4f, 1.5f); // up to 150% SSAA supersampling on high-end GPUs
    if (std::fabs(scale - sceneScale_) < 0.001f || !device_) return;
    sceneScale_ = scale;
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);
    ID3D11ShaderResourceView* nulls[8] = {};
    ctx_->PSSetShaderResources(0, 8, nulls);
    releasePostTargets();
    safeRelease(dsv_);
    safeRelease(depthTex_);
    safeRelease(msaaRtv_);
    safeRelease(msaaColor_);
    sceneW_ = std::max(16, static_cast<int>(std::lround(width_ * sceneScale_)));
    sceneH_ = std::max(16, static_cast<int>(std::lround(height_ * sceneScale_)));
    createSceneTargets();
    createPostTargets();
    adaptReset_ = true; // the exposure textures were remade: take the current exposure at once
}

bool Renderer::createShadowMapTargets(int size) {
    if (!device_) return false;
    ID3D11ShaderResourceView* nullSrv = nullptr;
    ctx_->PSSetShaderResources(1, 1, &nullSrv);
    ctx_->PSSetShaderResources(12, 1, &nullSrv);
    safeRelease(shadowSrv_);
    safeRelease(shadowDsv_);
    safeRelease(shadowTex_);
    safeRelease(spotShadowSrv_);
    safeRelease(spotShadowDsv_);
    safeRelease(spotShadowTex_);
    shadowMapReady_ = false;
    spotShadowReady_ = false;
    shadowSize_ = size;
    if (size <= 0) return true;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(size * 2);
    td.Height = static_cast<UINT>(size);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32_TYPELESS;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    if (SUCCEEDED(device_->CreateTexture2D(&td, nullptr, &shadowTex_))) {
        D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
        dd.Format = DXGI_FORMAT_D32_FLOAT;
        dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        device_->CreateDepthStencilView(shadowTex_, &dd, &shadowDsv_);
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_R32_FLOAT;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MipLevels = 1;
        device_->CreateShaderResourceView(shadowTex_, &sd, &shadowSrv_);
    }
    // Dedicated real-time perspective shadow map for the tactical weapon flashlight (up to 1024x1024).
    spotShadowSize_ = size >= 1024 ? 1024 : 512;
    D3D11_TEXTURE2D_DESC std = td;
    std.Width = static_cast<UINT>(spotShadowSize_);
    std.Height = static_cast<UINT>(spotShadowSize_);
    if (SUCCEEDED(device_->CreateTexture2D(&std, nullptr, &spotShadowTex_))) {
        D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
        dd.Format = DXGI_FORMAT_D32_FLOAT;
        dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        device_->CreateDepthStencilView(spotShadowTex_, &dd, &spotShadowDsv_);
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_R32_FLOAT;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MipLevels = 1;
        device_->CreateShaderResourceView(spotShadowTex_, &sd, &spotShadowSrv_);
    }
    shadowMapReady_ = shadowDsv_ && shadowSrv_ && shadowSampler_ && rsShadow_;
    return shadowMapReady_;
}

void Renderer::rebuildSampler(int aniso) {
    if (!device_) return;
    aniso = std::clamp(aniso, 1, 16);
    if (aniso == anisoLevel_ && sampler_) return;
    anisoLevel_ = aniso;
    safeRelease(sampler_);
    D3D11_SAMPLER_DESC smp{};
    smp.Filter = aniso > 1 ? D3D11_FILTER_ANISOTROPIC : D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    smp.MaxAnisotropy = static_cast<UINT>(aniso);
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    device_->CreateSamplerState(&smp, &sampler_);
}

void Renderer::applyGraphicsSettings(const UiSettings& s) {
    if (!device_) return;
    shadowQuality_ = std::clamp(s.shadowQuality, 0, 3);
    ssaoQuality_ = s.ssao ? std::clamp(s.ssaoQuality, 1, 2) : 0;
    bloomQuality_ = std::clamp(s.bloomQuality, 0, 2);
    sharpenLevel_ = std::clamp(s.sharpen, 0, 3);
    effectsQuality_ = std::clamp(s.effectsQuality, 0, 3);
    lightingMood_ = std::clamp(mapMoodOverride_ >= 0 ? mapMoodOverride_ : s.lightingMood, 0, 3);
    weatherMode_ = std::clamp(mapWeatherOverride_ >= 0 ? mapWeatherOverride_ : s.weather, 0, 3);
    if (lightingMood_ == 1) sunDir_ = normalize(Vec3{-0.68f, 0.34f, -0.65f});       // Golden Hour: dramatic low sun
    else if (lightingMood_ == 2) sunDir_ = normalize(Vec3{-0.25f, 0.88f, -0.40f});  // Overcast: diffused high sky
    else if (lightingMood_ == 3) sunDir_ = normalize(Vec3{0.42f, 0.66f, 0.62f});    // Night Ops: crisp silver moon
    else sunDir_ = normalize(Vec3{-0.38f, 0.80f, -0.46f});                          // Daylight

    // 1. Dynamic 2-cascade shadow atlas (0 = off, 1 = 2048x1024, 2 = 4096x2048, 3 = 8192x4096 Ultra!)
    static constexpr int kSizes[4] = {0, 1024, 2048, 4096};
    const int wantShadow = kSizes[shadowQuality_];
    if (wantShadow != shadowSize_) createShadowMapTargets(wantShadow);

    // 2. Anisotropic texture filtering (1x / 4x / 8x / 16x)
    rebuildSampler(s.anisotropy);

    // 3. MSAA sample count (1 / 2 / 4 / 8x, clamped to GPU hardware capability)
    UINT wantMsaa = 1;
    UINT req = static_cast<UINT>(std::clamp(s.msaa, 1, 8));
    for (UINT cand : {8u, 4u, 2u}) {
        if (cand > req || cand > maxMsaa_) continue;
        UINT q = 0;
        if (SUCCEEDED(device_->CheckMultisampleQualityLevels(DXGI_FORMAT_R16G16B16A16_FLOAT, cand, &q)) && q > 0) {
            wantMsaa = cand;
            break;
        }
    }
    const bool wantFullAo = ssaoQuality_ >= 2;
    if (wantMsaa != msaaSamples_ || wantFullAo != aoFullRes_) {
        msaaSamples_ = wantMsaa;
        msaaQuality_ = 0;
        aoFullRes_ = wantFullAo;
        ctx_->OMSetRenderTargets(0, nullptr, nullptr);
        ID3D11ShaderResourceView* nulls[8] = {};
        ctx_->PSSetShaderResources(0, 8, nulls);
        releasePostTargets();
        safeRelease(dsv_);
        safeRelease(depthTex_);
        safeRelease(msaaRtv_);
        safeRelease(msaaColor_);
        createSceneTargets();
        createPostTargets();
        adaptReset_ = true;
    }
}

// Automatic resolution: the GPU's frame time (timestamps, averaged over half a second) against a budget a little under
// a 60 Hz frame. Over it for a second: one step down; enough room for the next step up for three seconds: one step up.
void Renderer::updateAutoScale(double gpuMs, double frameSec) {
    static const float kSteps[] = {1.0f, 0.9f, 0.8f, 0.7f, 0.6f, 0.5f};
    int step = 0;
    for (int k = 0; k < 6; ++k)
        if (std::fabs(kSteps[k] - autoScale_) < 0.01f) step = k;
    if (vsync_) {
        // Frame interval from one present to the next; a 60 Hz frame that took over 20 ms missed its refresh.
        LARGE_INTEGER now, fq;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&fq);
        const double interval = autoLastFrame_ ? double(now.QuadPart - autoLastFrame_) / double(fq.QuadPart) : 0.0;
        autoLastFrame_ = now.QuadPart;
        if (interval <= 0.0 || interval > 0.5) return; // the first frame, or a stall (loading)
        ++autoFrames_;
        if (interval > 0.0205) ++autoMissed_;
        autoClock_ += interval;
        autoCooldown_ = std::max(0.0, autoCooldown_ - interval);
        if (autoClock_ < 0.5) return;
        const double missRate = double(autoMissed_) / std::max(1, autoFrames_);
        autoFrames_ = autoMissed_ = 0;
        autoClock_ = 0.0;
        if (autoCooldown_ > 0.0) return; // the resolution just changed (remaking the targets costs a frame)
        if (autoProbing_ >= 0.0) autoProbing_ += 0.5;
        if (missRate > 0.15) {
            autoClean_ = 0.0;
            if (++autoDown_ >= (autoProbing_ >= 0.0 ? 1 : 2) && step < 5) {
                if (autoProbing_ >= 0.0) autoProbeWait_ = std::min(60.0, autoProbeWait_ * 2.0); // the try failed
                autoProbing_ = -1.0;
                autoScale_ = kSteps[step + 1];
                autoDown_ = 0;
                autoCooldown_ = 1.0;
            }
            return;
        }
        autoDown_ = 0;
        if (missRate < 0.03) autoClean_ += 0.5;
        if (autoProbing_ >= 3.0) { // the step up held
            autoProbing_ = -1.0;
            autoProbeWait_ = 6.0;
        }
        if (autoProbing_ < 0.0 && autoClean_ >= autoProbeWait_ && step > 0) {
            autoScale_ = kSteps[step - 1];
            autoClean_ = 0.0;
            autoProbing_ = 0.0;
            autoCooldown_ = 1.0;
        }
        return;
    }
    autoLastFrame_ = 0;
    autoGpuSum_ += gpuMs;
    ++autoGpuCount_;
    autoClock_ += frameSec;
    autoCooldown_ = std::max(0.0, autoCooldown_ - frameSec);
    if (autoClock_ < 0.5) return;
    const double avg = autoGpuSum_ / std::max(1, autoGpuCount_);
    autoGpuSum_ = 0.0;
    autoGpuCount_ = 0;
    autoClock_ = 0.0;
    int cur = 0;
    for (int k = 0; k < 6; ++k)
        if (std::fabs(kSteps[k] - autoScale_) < 0.01f) cur = k;
    const double budget = 14.0;
    const float up = cur > 0 ? kSteps[cur - 1] : 1.0f;
    const double ratio = double(up) * up / (double(autoScale_) * autoScale_);
    if (avg > budget * 1.08) {
        ++autoDown_;
        autoUp_ = 0;
    } else if (cur > 0 && avg * ratio < budget * 0.88) {
        ++autoUp_;
        autoDown_ = 0;
    } else {
        autoDown_ = autoUp_ = 0;
    }
    if (autoCooldown_ > 0.0) return;
    if (autoDown_ >= 2 && cur < 5) {
        autoScale_ = kSteps[cur + 1];
        autoDown_ = 0;
        autoCooldown_ = 1.5;
    } else if (autoUp_ >= 6) {
        autoScale_ = up;
        autoUp_ = 0;
        autoCooldown_ = 3.0;
    }
}

bool Renderer::createPostTargets() {
    auto make = [&](int w, int h, DXGI_FORMAT fmt, UINT mips, bool genMips, ID3D11Texture2D** tex, ID3D11RenderTargetView** rtv,
                    ID3D11ShaderResourceView** srv) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = std::max(1, w);
        td.Height = std::max(1, h);
        td.MipLevels = mips;
        td.ArraySize = 1;
        td.Format = fmt;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        td.MiscFlags = genMips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
        if (FAILED(device_->CreateTexture2D(&td, nullptr, tex))) return false;
        D3D11_RENDER_TARGET_VIEW_DESC rd{};
        rd.Format = fmt;
        rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        device_->CreateRenderTargetView(*tex, &rd, rtv);
        device_->CreateShaderResourceView(*tex, nullptr, srv);
        return *rtv && *srv;
    };
    const DXGI_FORMAT hdr = DXGI_FORMAT_R16G16B16A16_FLOAT;
    if (!make(sceneW_, sceneH_, hdr, 1, false, &hdrTex_, &hdrRtv_, &hdrSrv_)) return false;
    make(sceneW_, sceneH_, hdr, 1, false, &flashTex_, &flashRtv_, &flashSrv_);
    flashTexValid_ = false;
    // Picture-in-Picture optical scope secondary HDR color + depth target (half-res, fast single-sampled).
    {
        pipW_ = std::max(256, (sceneW_ + 1) / 2);
        pipH_ = std::max(144, (sceneH_ + 1) / 2);
        make(pipW_, pipH_, hdr, 1, false, &pipTex_, &pipRtv_, &pipSrv_);
        D3D11_TEXTURE2D_DESC pd{};
        pd.Width = pipW_;
        pd.Height = pipH_;
        pd.MipLevels = 1;
        pd.ArraySize = 1;
        pd.Format = DXGI_FORMAT_D32_FLOAT;
        pd.SampleDesc.Count = 1;
        pd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (SUCCEEDED(device_->CreateTexture2D(&pd, nullptr, &pipDepthTex_))) {
            device_->CreateDepthStencilView(pipDepthTex_, nullptr, &pipDsv_);
        }
        pipReady_ = false;
    }
    for (int i = 0; i < kBloomLevels; ++i) {
        bloomW_[i] = std::max(1, sceneW_ >> (i + 1));
        bloomH_[i] = std::max(1, sceneH_ >> (i + 1));
        if (!make(bloomW_[i], bloomH_[i], hdr, 1, false, &bloomTex_[i], &bloomRtv_[i], &bloomSrv_[i])) return false;
    }
    if (!make(256, 256, DXGI_FORMAT_R16_FLOAT, 0, true, &lumTex_, &lumRtv_, &lumSrv_)) return false;
    for (int i = 0; i < 2; ++i)
        if (!make(1, 1, DXGI_FORMAT_R16_FLOAT, 1, false, &adaptTex_[i], &adaptRtv_[i], &adaptSrv_[i])) return false;
    adaptReset_ = true;
    // Screen-space AO: a sampleable single-sampled depth buffer and two occlusion targets (ping-pong for the blur).
    // Optional: without them the effect is simply off.
    {
        aoW_ = aoFullRes_ ? std::max(1, sceneW_) : std::max(1, (sceneW_ + 1) / 2);
        aoH_ = aoFullRes_ ? std::max(1, sceneH_) : std::max(1, (sceneH_ + 1) / 2);
        D3D11_TEXTURE2D_DESC td{};
        td.Width = aoW_;
        td.Height = aoH_;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32_TYPELESS;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        if (SUCCEEDED(device_->CreateTexture2D(&td, nullptr, &aoDepthTex_))) {
            D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
            dd.Format = DXGI_FORMAT_D32_FLOAT;
            dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
            device_->CreateDepthStencilView(aoDepthTex_, &dd, &aoDsv_);
            D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = DXGI_FORMAT_R32_FLOAT;
            sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            sd.Texture2D.MipLevels = 1;
            device_->CreateShaderResourceView(aoDepthTex_, &sd, &aoDepthSrv_);
        }
        for (int i = 0; i < 2; ++i) make(aoW_, aoH_, DXGI_FORMAT_R8G8_UNORM, 1, false, &aoTex_[i], &aoRtv_[i], &aoSrv_[i]);
    }
    // Half-resolution Temporal Reprojection targets: motion vectors, linear depth history, SSGI & SSR ping-pong histories.
    {
        giW_ = std::max(1, (sceneW_ + 1) / 2);
        giH_ = std::max(1, (sceneH_ + 1) / 2);
        make(giW_, giH_, hdr, 1, false, &motionTex_, &motionRtv_, &motionSrv_);
        make(giW_, giH_, hdr, 1, false, &ssrTex_, &ssrRtv_, &ssrSrv_);
        for (int i = 0; i < 2; ++i) {
            make(giW_, giH_, hdr, 1, false, &giTex_[i], &giRtv_[i], &giSrv_[i]);
            make(giW_, giH_, hdr, 1, false, &giHistTex_[i], &giHistRtv_[i], &giHistSrv_[i]);
            make(giW_, giH_, hdr, 1, false, &ssrHistTex_[i], &ssrHistRtv_[i], &ssrHistSrv_[i]);
            make(giW_, giH_, DXGI_FORMAT_R32_FLOAT, 1, false, &depthHistTex_[i], &depthHistRtv_[i], &depthHistSrv_[i]);
            make(sceneW_, sceneH_, hdr, 1, false, &taaTex_[i], &taaRtv_[i], &taaSrv_[i]);
        }
        temporalValid_ = false;
        temporalCur_ = 0;
    }
    return true;
}

void Renderer::releasePostTargets() {
    safeRelease(pipDsv_);
    safeRelease(pipDepthTex_);
    safeRelease(pipSrv_);
    safeRelease(pipRtv_);
    safeRelease(pipTex_);
    pipReady_ = false;
    safeRelease(flashSrv_);
    safeRelease(flashRtv_);
    safeRelease(flashTex_);
    flashTexValid_ = false;
    safeRelease(hdrSrv_);
    safeRelease(hdrRtv_);
    safeRelease(hdrTex_);
    for (int i = 0; i < kBloomLevels; ++i) {
        safeRelease(bloomSrv_[i]);
        safeRelease(bloomRtv_[i]);
        safeRelease(bloomTex_[i]);
    }
    safeRelease(lumSrv_);
    safeRelease(lumRtv_);
    safeRelease(lumTex_);
    for (int i = 0; i < 2; ++i) {
        safeRelease(adaptSrv_[i]);
        safeRelease(adaptRtv_[i]);
        safeRelease(adaptTex_[i]);
        safeRelease(aoSrv_[i]);
        safeRelease(aoRtv_[i]);
        safeRelease(aoTex_[i]);
        safeRelease(giSrv_[i]);
        safeRelease(giRtv_[i]);
        safeRelease(giTex_[i]);
        safeRelease(giHistSrv_[i]);
        safeRelease(giHistRtv_[i]);
        safeRelease(giHistTex_[i]);
        safeRelease(ssrHistSrv_[i]);
        safeRelease(ssrHistRtv_[i]);
        safeRelease(ssrHistTex_[i]);
        safeRelease(depthHistSrv_[i]);
        safeRelease(depthHistRtv_[i]);
        safeRelease(depthHistTex_[i]);
        safeRelease(taaSrv_[i]);
        safeRelease(taaRtv_[i]);
        safeRelease(taaTex_[i]);
    }
    safeRelease(ssrSrv_);
    safeRelease(ssrRtv_);
    safeRelease(ssrTex_);
    safeRelease(motionSrv_);
    safeRelease(motionRtv_);
    safeRelease(motionTex_);
    temporalValid_ = false;
    safeRelease(aoDepthSrv_);
    safeRelease(aoDsv_);
    safeRelease(aoDepthTex_);
    aoReady_ = false;
}

void Renderer::releaseTargets() {
    releasePostTargets();
    safeRelease(vignette_);
    safeRelease(brush_);
    for (WrapGpu& g : wrapGpu_) safeRelease(g.bmp);
    safeRelease(wrapEditGpu_.bmp);
    clearPropThumbs();
    safeRelease(d2dRt_);
    safeRelease(dsv_);
    safeRelease(depthTex_);
    safeRelease(msaaRtv_);
    safeRelease(msaaColor_);
    safeRelease(backRtv_);
    safeRelease(backBuffer_);
}

void Renderer::resize(int width, int height) {
    if (!swapChain_ || width < 16 || height < 16) return;
    if (width == width_ && height == height_) return;
    width_ = width;
    height_ = height;
    uiScale_ = height_ / 1080.0f;
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);
    releaseTargets();
    ctx_->Flush();
    swapChain_->ResizeBuffers(0, width_, height_, DXGI_FORMAT_UNKNOWN, 0);
    releaseTextFormats();
    createTextFormats();
    createTargets();
}

void Renderer::createTextFormats() {
    auto make = [&](float size, DWRITE_FONT_WEIGHT weight, IDWriteTextFormat** out) {
        dwFactory_->CreateTextFormat(L"Bahnschrift", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                     DWRITE_FONT_STRETCH_NORMAL, std::max(8.0f, size * uiScale_), L"en-us", out);
        if (*out) (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    };
    make(11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, &tfTiny_);
    make(17.0f, DWRITE_FONT_WEIGHT_NORMAL, &tfSmall_);
    make(21.0f, DWRITE_FONT_WEIGHT_NORMAL, &tfBody_);
    make(26.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, &tfMed_);
    make(38.0f, DWRITE_FONT_WEIGHT_BOLD, &tfLarge_);
    make(54.0f, DWRITE_FONT_WEIGHT_BOLD, &tfHuge_);
    make(96.0f, DWRITE_FONT_WEIGHT_BOLD, &tfTitle_);
}

void Renderer::releaseTextFormats() {
    safeRelease(tfTiny_);
    safeRelease(tfSmall_);
    safeRelease(tfBody_);
    safeRelease(tfMed_);
    safeRelease(tfLarge_);
    safeRelease(tfHuge_);
    safeRelease(tfTitle_);
}

void Renderer::shutdown() {
    if (!device_) return;
    if (ctx_) ctx_->ClearState();
    models_.release();
    for (auto& t : textures_) safeRelease(t);
    for (int i = 0; i < kPbrMats; ++i) {
        safeRelease(matNormal_[i]);
        safeRelease(matRao_[i]);
        matPbr_[i] = false;
    }
    for (Mesh* m : {&world_, &cube_, &glassShard_[0], &glassShard_[1], &glassShard_[2], &glassShard_[3], &sphere_, &sky_, &rbox_,
                    &cyl_, &beamCone_, &backdropQuad_, &cables_, &props_[0], &props_[1], &props_[2]}) {
        safeRelease(m->vb);
        safeRelease(m->ib);
    }
    safeRelease(menuBg_.srv);
    menuBg_ = {};
    menuBgTried_ = false;
    menuBgLoadedPath_.clear();
    menuBgLoadedBlur_ = -1;
    clearPropThumbs();
    menuBgTried_ = false;
    for (int k = 0; k < kPropMaterials; ++k) {
        safeRelease(propAlbedo_[k]);
        safeRelease(propNormal_[k]);
        safeRelease(propRao_[k]);
    }
    safeRelease(layoutProp_);
    safeRelease(vsProp_);
    safeRelease(psProp_);
    safeRelease(lightmapSrv_);
    safeRelease(lightmapTex_);
    safeRelease(linearClamp_);
    safeRelease(layoutWorld_);
    safeRelease(vsWorld_);
    safeRelease(psWorld_);
    safeRelease(postCb_);
    safeRelease(bsAdd_);
    safeRelease(bsPremul_);
    safeRelease(vsLevelWind_);
    for (auto** p : {&psBright_, &psDown_, &psUp_, &psLum_, &psAdapt_, &psTone_, &psAo_, &psAoBlur_, &psMotion_, &psGi_, &psGiTemporal_, &psGiBlur_, &psSsr_, &psSsrTemporal_, &psTaa_, &psSky_, &psPart_, &psPartAdd_, &psLevelPbr_, &psCutoutDepth_}) safeRelease(*p);
    safeRelease(giCb_);
    safeRelease(levelCb_);
    for (int i = 0; i < 3; ++i) {
        safeRelease(probeSrv_[i]);
        safeRelease(probeTex_[i]);
    }
    hasProbeVol_ = false;
    safeRelease(vsPart_);
    safeRelease(layoutPart_);
    safeRelease(partVb_);
    partVbCap_ = 0;
    safeRelease(partCb_);
    safeRelease(particleAtlas_);
    safeRelease(fireFlipSrv_);
    safeRelease(aoCb_);
    safeRelease(vsFull_);
    safeRelease(shadowSrv_);
    safeRelease(shadowDsv_);
    safeRelease(shadowTex_);
    safeRelease(spotShadowSrv_);
    safeRelease(spotShadowDsv_);
    safeRelease(spotShadowTex_);
    safeRelease(noiseSrv_);
    safeRelease(noiseTex_);
    safeRelease(shadowSampler_);
    safeRelease(rsShadow_);
    releaseTargets();
    releaseTextFormats();
    safeRelease(dwFactory_);
    safeRelease(roundStroke_);
    safeRelease(d2dFactory_);
    safeRelease(bsAlpha_);
    safeRelease(bsOpaque_);
    safeRelease(dssNoWrite_);
    safeRelease(dssDefault_);
    safeRelease(rs_);
    safeRelease(sampler_);
    safeRelease(cb_);
    safeRelease(boneCb_);
    safeRelease(psChar_);
    safeRelease(charCb_);
    safeRelease(psWeapon_);
    safeRelease(psBaked_);
    ModelLibrary::releaseLevelModel(levelModel_);
    levelModelPath_.clear();
    ModelLibrary::releaseLevelModel(stationParts_);
    ModelLibrary::releaseLevelModel(stationWreckParts_);
    stationLoadTried_ = false;
    for (auto& parts : propModelParts_) ModelLibrary::releaseLevelModel(parts);
    propModelParts_.clear();
    propModelTried_.clear();
    ModelLibrary::releaseLevelModel(dogParts_);
    dogOne_.clear();
    dogLoadTried_ = false;
    safeRelease(skinCb_);
    for (WrapGpu& g : wrapGpu_) {
        safeRelease(g.img.srv);
        safeRelease(g.bmp);
    }
    safeRelease(wrapEditGpu_.img.srv);
    safeRelease(wrapEditGpu_.bmp);
    safeRelease(lensCb_);
    safeRelease(lightCb_);
    safeRelease(skinDetail_);
    safeRelease(layoutSkin_);
    safeRelease(vsSkin_);
    safeRelease(layout_);
    safeRelease(ps_);
    safeRelease(vs_);
    safeRelease(swapChain_);
    safeRelease(ctx_);
    safeRelease(device_);
}

namespace {

struct ShaderJob {
    const char* src = nullptr;
    size_t len = 0;
    const char* name = nullptr;
    const char* entry = nullptr;
    const char* target = nullptr;
    std::vector<uint8_t> bytecode;
    std::string error;
    bool ok = false;
    bool fromCache = false;
};

static uint64_t shaderCacheHash(const ShaderJob& j) {
    uint64_t h = 14695981039346656037ull;
    auto mix = [&](const void* data, size_t n) {
        const auto* p = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < n; ++i) {
            h ^= p[i];
            h *= 1099511628211ull;
        }
    };
    const char tag[] = "us_dxbc_v1";
    mix(tag, sizeof(tag));
    mix(j.target, std::strlen(j.target) + 1);
    mix(j.entry, std::strlen(j.entry) + 1);
    mix(j.src, j.len);
    return h;
}

static std::string ensureShaderCacheDir() {
    std::string dir = levelsDirectory() + "cache\\";
    CreateDirectoryA(dir.c_str(), nullptr);
    dir += "shaders\\";
    CreateDirectoryA(dir.c_str(), nullptr);
    return dir;
}

static void runShaderJobs(std::vector<ShaderJob>& jobs) {
    const std::string cacheDir = ensureShaderCacheDir();
    std::atomic<size_t> next{0};
    const size_t hw = std::thread::hardware_concurrency();
    const size_t workers = std::min(jobs.size(), std::max<size_t>(2, hw ? hw : 4));

    auto worker = [&]() {
        while (true) {
            const size_t idx = next.fetch_add(1);
            if (idx >= jobs.size()) break;
            ShaderJob& j = jobs[idx];
            char hex[32];
            std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(shaderCacheHash(j)));
            const std::string path = cacheDir + j.entry + "_" + hex + ".dxbc";

            // Try binary DXBC disk cache first (sub-millisecond load on warm startup).
            {
                std::ifstream in(path, std::ios::binary | std::ios::ate);
                if (in) {
                    const std::streamoff sz = in.tellg();
                    if (sz > 16 && sz < 16 * 1024 * 1024) {
                        j.bytecode.resize(static_cast<size_t>(sz));
                        in.seekg(0, std::ios::beg);
                        if (in.read(reinterpret_cast<char*>(j.bytecode.data()), sz)) {
                            j.ok = true;
                            j.fromCache = true;
                            continue;
                        }
                        j.bytecode.clear();
                    }
                }
            }

            ID3DBlob* blob = nullptr;
            ID3DBlob* err = nullptr;
            if (SUCCEEDED(D3DCompile(j.src, j.len, j.name, nullptr, nullptr, j.entry, j.target, 0, 0, &blob, &err)) && blob) {
                const auto* bytes = static_cast<const uint8_t*>(blob->GetBufferPointer());
                j.bytecode.assign(bytes, bytes + blob->GetBufferSize());
                j.ok = true;
                // Write atomically so concurrent runs never read a half-written cache file.
                const std::string tmp = path + ".tmp";
                std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
                if (out && out.write(reinterpret_cast<const char*>(j.bytecode.data()), static_cast<std::streamsize>(j.bytecode.size()))) {
                    out.close();
                    MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
                } else {
                    DeleteFileA(tmp.c_str());
                }
            } else if (err) {
                j.error.assign(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize());
            }
            safeRelease(blob);
            safeRelease(err);
        }
    };

    std::vector<std::thread> threads;
    threads.reserve(workers > 0 ? workers - 1 : 0);
    for (size_t t = 1; t < workers; ++t) threads.emplace_back(worker);
    worker();
    for (std::thread& t : threads) t.join();
}

} // namespace

bool Renderer::createPipeline() {
    const ULONGLONG t0 = GetTickCount64();
    const size_t len = std::strlen(kShaderSrc);
    const size_t plen = std::strlen(kPostSrc);
    const size_t aolen = std::strlen(kAoSrc);
    const size_t gilen = std::strlen(kGiSrc);
    const size_t partlen = std::strlen(kParticleSrc);

    // Compile or load all 31 shaders in parallel (D3DCompile is thread-safe; D3D11 device creation follows on main thread).
    enum Sh {
        ShVSMain, ShPSMain, ShVSSkin, ShPSChar, ShPSWeapon, ShPSBaked, ShVSLevelWind, ShPSLevelPbr, ShPSCutoutDepth, ShPSSky,
        ShVSWorld, ShPSWorld, ShVSProp, ShPSProp,
        ShVSFull, ShPSBright, ShPSDown, ShPSUp, ShPSLum, ShPSAdapt, ShPSTonemap,
        ShPSAo, ShPSAoBlur, ShPSMotion, ShPSGi, ShPSGiTemporal, ShPSGiBlur, ShPSSsr, ShPSSsrTemporal, ShPSTaa,
        ShVSPart, ShPSPart, ShPSPartAdd
    };
    std::vector<ShaderJob> jobs = {
        {kShaderSrc, len, "us_shader", "VSMain", "vs_4_0"},
        {kShaderSrc, len, "us_shader", "PSMain", "ps_4_0"},
        {kShaderSrc, len, "us_shader", "VSSkin", "vs_4_0"},
        {kShaderSrc, len, "us_shader", "PSChar", "ps_4_0"},
        {kShaderSrc, len, "us_shader", "PSWeapon", "ps_4_0"},
        {kShaderSrc, len, "us_shader", "PSBaked", "ps_4_0"},
        {kShaderSrc, len, "us_shader", "VSLevelWind", "vs_4_0"},
        {kShaderSrc, len, "us_shader", "PSLevelPbr", "ps_4_0"},
        {kShaderSrc, len, "us_shader", "PSCutoutDepth", "ps_4_0"},
        {kShaderSrc, len, "us_shader", "PSSky", "ps_4_0"},
        {kShaderSrc, len, "us_shader", "VSWorld", "vs_4_0"},
        {kShaderSrc, len, "us_shader", "PSWorld", "ps_4_0"},
        {kShaderSrc, len, "us_shader", "VSProp", "vs_4_0"},
        {kShaderSrc, len, "us_shader", "PSProp", "ps_4_0"},
        {kPostSrc, plen, "us_post", "VSFull", "vs_4_0"},
        {kPostSrc, plen, "us_post", "PSBright", "ps_4_0"},
        {kPostSrc, plen, "us_post", "PSDown", "ps_4_0"},
        {kPostSrc, plen, "us_post", "PSUp", "ps_4_0"},
        {kPostSrc, plen, "us_post", "PSLum", "ps_4_0"},
        {kPostSrc, plen, "us_post", "PSAdapt", "ps_4_0"},
        {kPostSrc, plen, "us_post", "PSTonemap", "ps_4_0"},
        {kAoSrc, aolen, "us_ao", "PSAo", "ps_4_0"},
        {kAoSrc, aolen, "us_ao", "PSAoBlur", "ps_4_0"},
        {kGiSrc, gilen, "us_gi", "PSMotion", "ps_4_0"},
        {kGiSrc, gilen, "us_gi", "PSGi", "ps_4_0"},
        {kGiSrc, gilen, "us_gi", "PSGiTemporal", "ps_4_0"},
        {kGiSrc, gilen, "us_gi", "PSGiBlur", "ps_4_0"},
        {kGiSrc, gilen, "us_gi", "PSSsr", "ps_4_0"},
        {kGiSrc, gilen, "us_gi", "PSSsrTemporal", "ps_4_0"},
        {kGiSrc, gilen, "us_gi", "PSTaa", "ps_4_0"},
        {kParticleSrc, partlen, "us_part", "VSPart", "vs_4_0"},
        {kParticleSrc, partlen, "us_part", "PSPart", "ps_4_0"},
        {kParticleSrc, partlen, "us_part", "PSPartAdd", "ps_4_0"},
    };
    runShaderJobs(jobs);

    int cachedCount = 0, compiledCount = 0;
    for (const ShaderJob& j : jobs) {
        if (!j.error.empty()) OutputDebugStringA(j.error.c_str());
        if (j.ok) {
            if (j.fromCache) ++cachedCount;
            else ++compiledCount;
        }
    }
    {
        char msg[140];
        std::snprintf(msg, sizeof(msg), "Vectorpoint shaders: %d cached, %d compiled (%.2f s)\n",
                      cachedCount, compiledCount, (GetTickCount64() - t0) / 1000.0);
        OutputDebugStringA(msg);
    }

    auto makeVS = [&](int id, ID3D11VertexShader** out) {
        const ShaderJob& j = jobs[id];
        if (!j.ok) return false;
        return SUCCEEDED(device_->CreateVertexShader(j.bytecode.data(), j.bytecode.size(), nullptr, out));
    };
    auto makePS = [&](int id, ID3D11PixelShader** out) {
        const ShaderJob& j = jobs[id];
        if (!j.ok) return false;
        return SUCCEEDED(device_->CreatePixelShader(j.bytecode.data(), j.bytecode.size(), nullptr, out));
    };

    if (!makeVS(ShVSMain, &vs_) || !makePS(ShPSMain, &ps_)) return false;
    D3D11_INPUT_ELEMENT_DESC ied[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    device_->CreateInputLayout(ied, 4, jobs[ShVSMain].bytecode.data(), jobs[ShVSMain].bytecode.size(), &layout_);

    if (!makeVS(ShVSSkin, &vsSkin_)) return false;
    D3D11_INPUT_ELEMENT_DESC skinIed[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"BLENDINDICES", 0, DXGI_FORMAT_R8G8B8A8_UINT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    device_->CreateInputLayout(skinIed, 5, jobs[ShVSSkin].bytecode.data(), jobs[ShVSSkin].bytecode.size(), &layoutSkin_);
    D3D11_BUFFER_DESC boneBd{};
    boneBd.ByteWidth = sizeof(Mat4) * kMaxSkinBones;
    boneBd.Usage = D3D11_USAGE_DYNAMIC;
    boneBd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    boneBd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    device_->CreateBuffer(&boneBd, nullptr, &boneCb_);
    {
        D3D11_BUFFER_DESC cbd{};
        cbd.ByteWidth = sizeof(float) * 4 * (2 + kMaxSkinBones / 4);
        cbd.Usage = D3D11_USAGE_DYNAMIC;
        cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        device_->CreateBuffer(&cbd, nullptr, &charCb_);
        if (!makePS(ShPSChar, &psChar_))
            OutputDebugStringA("Vectorpoint: character shader failed to compile, using the plain one\n");
    }

    // Weapon skins (optional: guns keep their own finish if it fails to build).
    {
        D3D11_BUFFER_DESC sbd{};
        sbd.ByteWidth = sizeof(float) * 4 * 12;
        sbd.Usage = D3D11_USAGE_DYNAMIC;
        sbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        sbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        device_->CreateBuffer(&sbd, nullptr, &skinCb_);
        D3D11_BUFFER_DESC lbd = sbd;
        lbd.ByteWidth = sizeof(float) * 4;
        device_->CreateBuffer(&lbd, nullptr, &lensCb_);
        D3D11_BUFFER_DESC dlbd = sbd;
        dlbd.ByteWidth = sizeof(Mat4) * 2 + sizeof(float) * 4 * (1 + kMaxDynLights * 2 + 7 + 12 + 6 + 1);
        device_->CreateBuffer(&dlbd, nullptr, &lightCb_);
        if (makePS(ShPSWeapon, &psWeapon_)) {
            makePS(ShPSBaked, &psBaked_);
        } else {
            OutputDebugStringA("Vectorpoint: weapon skin shader failed to compile, guns keep their own finish\n");
        }
        makeVS(ShVSLevelWind, &vsLevelWind_);
        makePS(ShPSLevelPbr, &psLevelPbr_);
        makePS(ShPSCutoutDepth, &psCutoutDepth_);
        D3D11_BUFFER_DESC lvbd = sbd;
        lvbd.ByteWidth = sizeof(float) * 4 * 6;
        device_->CreateBuffer(&lvbd, nullptr, &levelCb_);
    }

    // Sky shader (optional: the old vertex-coloured dome is used if it fails to build).
    makePS(ShPSSky, &psSky_);

    // Static world shader (lightmapped).
    {
        if (!makeVS(ShVSWorld, &vsWorld_) || !makePS(ShPSWorld, &psWorld_)) return false;
        D3D11_INPUT_ELEMENT_DESC wied[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT, 0, 56, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        device_->CreateInputLayout(wied, 6, jobs[ShVSWorld].bytecode.data(), jobs[ShVSWorld].bytecode.size(), &layoutWorld_);
    }

    // Prop shader (optional: props are skipped if it fails to build).
    if (makeVS(ShVSProp, &vsProp_) && makePS(ShPSProp, &psProp_)) {
        D3D11_INPUT_ELEMENT_DESC pied[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TANGENT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 64, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 80, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        device_->CreateInputLayout(pied, 7, jobs[ShVSProp].bytecode.data(), jobs[ShVSProp].bytecode.size(), &layoutProp_);
    }

    // Particle shaders (compiled in the same parallel batch; texture atlas created in createParticleResources).
    if (jobs[ShVSPart].ok && jobs[ShPSPart].ok && jobs[ShPSPartAdd].ok &&
        makeVS(ShVSPart, &vsPart_) && makePS(ShPSPart, &psPart_) && makePS(ShPSPartAdd, &psPartAdd_)) {
        D3D11_INPUT_ELEMENT_DESC partIed[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        device_->CreateInputLayout(partIed, 5, jobs[ShVSPart].bytecode.data(), jobs[ShVSPart].bytecode.size(), &layoutPart_);
    }

    // Post-processing and screen-space AO shaders.
    {
        if (!makeVS(ShVSFull, &vsFull_)) return false;
        if (!makePS(ShPSBright, &psBright_) || !makePS(ShPSDown, &psDown_) || !makePS(ShPSUp, &psUp_) ||
            !makePS(ShPSLum, &psLum_) || !makePS(ShPSAdapt, &psAdapt_) || !makePS(ShPSTonemap, &psTone_))
            return false;
        makePS(ShPSAo, &psAo_);
        makePS(ShPSAoBlur, &psAoBlur_);
        makePS(ShPSMotion, &psMotion_);
        makePS(ShPSGi, &psGi_);
        makePS(ShPSGiTemporal, &psGiTemporal_);
        makePS(ShPSGiBlur, &psGiBlur_);
        makePS(ShPSSsr, &psSsr_);
        makePS(ShPSSsrTemporal, &psSsrTemporal_);
        makePS(ShPSTaa, &psTaa_);
        D3D11_BUFFER_DESC ab0{};
        ab0.ByteWidth = 64;
        ab0.Usage = D3D11_USAGE_DYNAMIC;
        ab0.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ab0.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        device_->CreateBuffer(&ab0, nullptr, &aoCb_);
        D3D11_BUFFER_DESC gb0{};
        gb0.ByteWidth = 112;
        gb0.Usage = D3D11_USAGE_DYNAMIC;
        gb0.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        gb0.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        device_->CreateBuffer(&gb0, nullptr, &giCb_);
        D3D11_BUFFER_DESC pb{};
        pb.ByteWidth = 192;
        pb.Usage = D3D11_USAGE_DYNAMIC;
        pb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        pb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        device_->CreateBuffer(&pb, nullptr, &postCb_);
        D3D11_SAMPLER_DESC lc{};
        lc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        lc.AddressU = lc.AddressV = lc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        lc.MaxLOD = D3D11_FLOAT32_MAX;
        device_->CreateSamplerState(&lc, &linearClamp_);
        D3D11_BLEND_DESC ab{};
        ab.RenderTarget[0].BlendEnable = TRUE;
        ab.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        ab.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
        ab.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        ab.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        ab.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        ab.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        ab.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        device_->CreateBlendState(&ab, &bsAdd_);
        D3D11_BLEND_DESC pmBlend = ab;
        pmBlend.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        pmBlend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        pmBlend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        pmBlend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        device_->CreateBlendState(&pmBlend, &bsPremul_);
    }

    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(DrawCb);
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    device_->CreateBuffer(&bd, nullptr, &cb_);

    D3D11_SAMPLER_DESC smp{};
    smp.Filter = D3D11_FILTER_ANISOTROPIC;
    smp.MaxAnisotropy = 16;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    device_->CreateSamplerState(&smp, &sampler_);

    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    rd.MultisampleEnable = TRUE;
    rd.AntialiasedLineEnable = FALSE;
    device_->CreateRasterizerState(&rd, &rs_);

    D3D11_DEPTH_STENCIL_DESC ds{};
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    device_->CreateDepthStencilState(&ds, &dssDefault_);
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    device_->CreateDepthStencilState(&ds, &dssNoWrite_);

    D3D11_BLEND_DESC bdsc{};
    bdsc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    device_->CreateBlendState(&bdsc, &bsOpaque_);
    bdsc.RenderTarget[0].BlendEnable = TRUE;
    bdsc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bdsc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bdsc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bdsc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bdsc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bdsc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    device_->CreateBlendState(&bdsc, &bsAlpha_);

    // Unit cube centred at the origin (-0.5..0.5) and unit sphere.
    {
        std::vector<Vertex> v;
        std::vector<uint32_t> idx;
        const float n[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (int f = 0; f < 6; ++f) {
            Vec3 N{n[f][0], n[f][1], n[f][2]};
            Vec3 U = std::fabs(N.y) > 0.5f ? Vec3{1, 0, 0} : normalize(cross(Vec3{0, 1, 0}, N));
            Vec3 V = cross(N, U);
            uint32_t base = static_cast<uint32_t>(v.size());
            for (int k = 0; k < 4; ++k) {
                float a = (k == 1 || k == 2) ? 0.5f : -0.5f;
                float b = (k >= 2) ? 0.5f : -0.5f;
                Vec3 p = N * 0.5f + U * a + V * b;
                v.push_back({p.x, p.y, p.z, N.x, N.y, N.z, a + 0.5f, 0.5f - b, 1, 1, 1, 1});
            }
            idx.insert(idx.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
        cube_ = buildMesh(v, idx);
    }
    // Four distinct sharp irregular 3D polygonal glass shard prisms (flat faces + crisp edge bevels for tumbling specular glints).
    {
        auto makeShardPrism = [&](const std::vector<Vec2>& pts) {
            std::vector<Vertex> v;
            std::vector<uint32_t> idx;
            const size_t n = pts.size();
            const float hy = 0.5f;
            // Top face (+Y)
            uint32_t topBase = static_cast<uint32_t>(v.size());
            for (const Vec2& p : pts) v.push_back({p.x, hy, p.z, 0, 1, 0, p.x + 0.5f, p.z + 0.5f, 1, 1, 1, 1});
            for (size_t i = 1; i + 1 < n; ++i) idx.insert(idx.end(), {topBase, static_cast<uint32_t>(topBase + i), static_cast<uint32_t>(topBase + i + 1)});
            // Bottom face (-Y)
            uint32_t botBase = static_cast<uint32_t>(v.size());
            for (const Vec2& p : pts) v.push_back({p.x, -hy, p.z, 0, -1, 0, p.x + 0.5f, p.z + 0.5f, 1, 1, 1, 1});
            for (size_t i = 1; i + 1 < n; ++i) idx.insert(idx.end(), {botBase, static_cast<uint32_t>(botBase + i + 1), static_cast<uint32_t>(botBase + i)});
            // Sharp fractured side edges (outward normals catch bright icy glints when tumbling!)
            for (size_t i = 0; i < n; ++i) {
                const Vec2& a = pts[i];
                const Vec2& b = pts[(i + 1) % n];
                Vec2 e{b.x - a.x, b.z - a.z};
                float el = std::hypot(e.x, e.z);
                Vec3 sn = el > 1e-5f ? Vec3{-e.z / el, 0.0f, e.x / el} : Vec3{1, 0, 0};
                uint32_t sb = static_cast<uint32_t>(v.size());
                v.push_back({a.x, -hy, a.z, sn.x, sn.y, sn.z, 0, 0, 1, 1, 1, 1});
                v.push_back({b.x, -hy, b.z, sn.x, sn.y, sn.z, 1, 0, 1, 1, 1, 1});
                v.push_back({b.x, hy, b.z, sn.x, sn.y, sn.z, 1, 1, 1, 1, 1, 1});
                v.push_back({a.x, hy, a.z, sn.x, sn.y, sn.z, 0, 1, 1, 1, 1, 1});
                idx.insert(idx.end(), {sb, sb + 1, sb + 2, sb, sb + 2, sb + 3});
            }
            return buildMesh(v, idx);
        };
        glassShard_[0] = makeShardPrism({{-0.48f, -0.34f}, {-0.08f, 0.52f}, {0.50f, -0.10f}});
        glassShard_[1] = makeShardPrism({{-0.46f, -0.26f}, {-0.18f, 0.48f}, {0.48f, 0.22f}, {0.34f, -0.44f}});
        glassShard_[2] = makeShardPrism({{-0.50f, -0.20f}, {-0.30f, 0.38f}, {0.26f, 0.48f}, {0.52f, -0.08f}, {0.14f, -0.48f}});
        glassShard_[3] = makeShardPrism({{-0.54f, -0.14f}, {-0.24f, 0.24f}, {0.54f, 0.02f}});
    }
    auto makeSphere = [&](int seg, int rings, bool sky) {
        std::vector<Vertex> v;
        std::vector<uint32_t> idx;
        for (int r = 0; r <= rings; ++r) {
            float phi = kPi * r / rings;
            for (int s = 0; s <= seg; ++s) {
                float th = kTwoPi * s / seg;
                Vec3 p{std::sin(phi) * std::cos(th), std::cos(phi), std::sin(phi) * std::sin(th)};
                float cr = 1, cg = 1, cb = 1;
                if (sky) {
                    float t = clampf(p.y * 1.6f, 0.0f, 1.0f);
                    cr = lerpf(0.86f, 0.40f, t);
                    cg = lerpf(0.86f, 0.60f, t);
                    cb = lerpf(0.84f, 0.88f, t);
                }
                v.push_back({p.x, p.y, p.z, p.x, p.y, p.z, 0, 0, cr, cg, cb, 1});
            }
        }
        for (int r = 0; r < rings; ++r) {
            for (int s = 0; s < seg; ++s) {
                uint32_t a = r * (seg + 1) + s;
                uint32_t b = a + seg + 1;
                idx.insert(idx.end(), {a, b, a + 1, a + 1, b, b + 1});
            }
        }
        return buildMesh(v, idx);
    };
    sphere_ = makeSphere(18, 12, false);
    sky_ = makeSphere(32, 16, true);

    // Rounded box: a subdivided cube whose corners are pulled onto spheres of radius kR.
    {
        const int N = 6;
        const float kR = 0.16f;
        std::vector<Vertex> v;
        std::vector<uint32_t> idx;
        const float n[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (int f = 0; f < 6; ++f) {
            Vec3 FN{n[f][0], n[f][1], n[f][2]};
            Vec3 U = std::fabs(FN.y) > 0.5f ? Vec3{1, 0, 0} : normalize(cross(Vec3{0, 1, 0}, FN));
            Vec3 V = cross(FN, U);
            uint32_t base = static_cast<uint32_t>(v.size());
            for (int j = 0; j <= N; ++j) {
                for (int i = 0; i <= N; ++i) {
                    // Cluster samples toward the edges so the bevel is smooth.
                    auto warp = [](float t) {
                        float s = t * 2.0f - 1.0f;
                        return 0.5f * (std::fabs(s) < 1e-6f ? 0.0f : (s > 0 ? 1.0f : -1.0f) * std::pow(std::fabs(s), 0.55f));
                    };
                    float a = warp(i / float(N));
                    float b = warp(j / float(N));
                    Vec3 p = FN * 0.5f + U * a + V * b;
                    Vec3 inner{clampf(p.x, -0.5f + kR, 0.5f - kR), clampf(p.y, -0.5f + kR, 0.5f - kR), clampf(p.z, -0.5f + kR, 0.5f - kR)};
                    Vec3 d = p - inner;
                    Vec3 nn = length(d) > 1e-5f ? normalize(d) : FN;
                    Vec3 q = inner + nn * kR;
                    v.push_back({q.x, q.y, q.z, nn.x, nn.y, nn.z, a + 0.5f, 0.5f - b, 1, 1, 1, 1});
                }
            }
            for (int j = 0; j < N; ++j) {
                for (int i = 0; i < N; ++i) {
                    uint32_t a0 = base + j * (N + 1) + i;
                    uint32_t a1 = a0 + 1;
                    uint32_t b0 = a0 + (N + 1);
                    uint32_t b1 = b0 + 1;
                    idx.insert(idx.end(), {a0, a1, b1, a0, b1, b0});
                }
            }
        }
        rbox_ = buildMesh(v, idx);
    }
    // Cylinder along Z with flat caps.
    {
        const int S = 20;
        std::vector<Vertex> v;
        std::vector<uint32_t> idx;
        for (int s = 0; s <= S; ++s) {
            float th = kTwoPi * s / S;
            float cx = std::cos(th), cy = std::sin(th);
            for (int e = 0; e < 2; ++e) {
                float z = e ? 0.5f : -0.5f;
                v.push_back({cx * 0.5f, cy * 0.5f, z, cx, cy, 0, s / float(S), float(e), 1, 1, 1, 1});
            }
        }
        for (int s = 0; s < S; ++s) {
            uint32_t a = s * 2, b = a + 2;
            idx.insert(idx.end(), {a, b, a + 1, a + 1, b, b + 1});
        }
        for (int e = 0; e < 2; ++e) {
            float z = e ? 0.5f : -0.5f;
            float nz = e ? 1.0f : -1.0f;
            uint32_t c = static_cast<uint32_t>(v.size());
            v.push_back({0, 0, z, 0, 0, nz, 0.5f, 0.5f, 1, 1, 1, 1});
            for (int s = 0; s <= S; ++s) {
                float th = kTwoPi * s / S;
                v.push_back({std::cos(th) * 0.5f, std::sin(th) * 0.5f, z, 0, 0, nz, 0.5f, 0.5f, 1, 1, 1, 1});
            }
            for (int s = 0; s < S; ++s) idx.insert(idx.end(), {c, c + 1 + s, c + 2 + s});
        }
        cyl_ = buildMesh(v, idx);
    }
    // Open-ended tapered volumetric beam cone along +Z (z=0..1, r=0.045..1.0) with smooth inverse-power longitudinal fade.
    {
        std::vector<Vertex> v;
        std::vector<uint32_t> idx;
        constexpr int S = 18;
        constexpr int R = 4;
        for (int r = 0; r <= R; ++r) {
            const float t = static_cast<float>(r) / static_cast<float>(R);
            const float rad = 0.045f + (1.0f - 0.045f) * t;
            // Smooth inverse-power falloff in sRGB so toLinear() in PSMain produces airy volumetric haze fading to 0.
            const float fade = std::pow(1.0f - t, 1.55f) * (r == 0 ? 0.55f : 1.0f);
            for (int s = 0; s <= S; ++s) {
                const float th = kTwoPi * s / S;
                const float cx = std::cos(th), cy = std::sin(th);
                v.push_back({cx * rad, cy * rad, t, cx, cy, 0.0f, s / float(S), t, fade, fade, fade, 1.0f});
            }
        }
        const uint32_t rowStride = S + 1;
        for (int r = 0; r < R; ++r) {
            for (int s = 0; s < S; ++s) {
                const uint32_t a = static_cast<uint32_t>(r) * rowStride + s;
                const uint32_t b = a + rowStride;
                idx.insert(idx.end(), {a, b, a + 1, a + 1, b, b + 1});
            }
        }
        beamCone_ = buildMesh(v, idx);
    }
    // Camera-facing unit quad for full-screen blurred battlefield backdrop (menu, operators, loadout).
    {
        std::vector<Vertex> v = {
            {-0.5f,  0.5f, 0.0f, 0, 0, -1, 0.0f, 0.0f, 1, 1, 1, 1},
            { 0.5f,  0.5f, 0.0f, 0, 0, -1, 1.0f, 0.0f, 1, 1, 1, 1},
            { 0.5f, -0.5f, 0.0f, 0, 0, -1, 1.0f, 1.0f, 1, 1, 1, 1},
            {-0.5f, -0.5f, 0.0f, 0, 0, -1, 0.0f, 1.0f, 1, 1, 1, 1},
        };
        std::vector<uint32_t> idx = {0, 1, 2, 0, 2, 3};
        backdropQuad_ = buildMesh(v, idx);
    }

    // Sun shadow map (dynamic 2-cascade side-by-side atlas: up to 8192x4096 on Ultra)
    {
        D3D11_SAMPLER_DESC cs{};
        cs.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        cs.AddressU = cs.AddressV = cs.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
        cs.BorderColor[0] = cs.BorderColor[1] = cs.BorderColor[2] = cs.BorderColor[3] = 1.0f;
        cs.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
        cs.MaxLOD = D3D11_FLOAT32_MAX;
        device_->CreateSamplerState(&cs, &shadowSampler_);
        D3D11_RASTERIZER_DESC sr{};
        sr.FillMode = D3D11_FILL_SOLID;
        sr.CullMode = D3D11_CULL_NONE;
        sr.DepthClipEnable = TRUE;
        sr.DepthBias = 110;
        sr.SlopeScaledDepthBias = 1.6f;
        device_->CreateRasterizerState(&sr, &rsShadow_);
        createShadowMapTargets(shadowSize_);
    }

    // Value-noise lattice for the weapon finish shader (the same hash31 as the HLSL that used to compute it).
    {
        const int N = 64;
        std::vector<uint8_t> vol(static_cast<size_t>(N) * N * N);
        auto fract = [](float x) { return x - std::floor(x); };
        for (int z = 0; z < N; ++z)
            for (int y = 0; y < N; ++y)
                for (int x = 0; x < N; ++x) {
                    float px = fract(x * 0.1031f), py = fract(y * 0.1031f), pz = fract(z * 0.1031f);
                    float d = px * (pz + 31.32f) + py * (py + 31.32f) + pz * (px + 31.32f);
                    px += d;
                    py += d;
                    pz += d;
                    float h = fract((px + py) * pz);
                    vol[(static_cast<size_t>(z) * N + y) * N + x] = static_cast<uint8_t>(std::lround(h * 255.0f));
                }
        D3D11_TEXTURE3D_DESC nd{};
        nd.Width = nd.Height = nd.Depth = N;
        nd.MipLevels = 1;
        nd.Format = DXGI_FORMAT_R8_UNORM;
        nd.Usage = D3D11_USAGE_IMMUTABLE;
        nd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{vol.data(), static_cast<UINT>(N), static_cast<UINT>(N * N)};
        if (SUCCEEDED(device_->CreateTexture3D(&nd, &init, &noiseTex_))) device_->CreateShaderResourceView(noiseTex_, nullptr, &noiseSrv_);
    }
    return vs_ && ps_ && layout_ && cb_;
}

Renderer::Mesh Renderer::buildMesh(const std::vector<Vertex>& v, const std::vector<uint32_t>& idx) {
    Mesh m;
    if (v.empty() || idx.empty()) return m;
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = static_cast<UINT>(v.size() * sizeof(Vertex));
    bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA sd{v.data()};
    device_->CreateBuffer(&bd, &sd, &m.vb);
    bd.ByteWidth = static_cast<UINT>(idx.size() * sizeof(uint32_t));
    bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    sd.pSysMem = idx.data();
    device_->CreateBuffer(&bd, &sd, &m.ib);
    m.indexCount = static_cast<uint32_t>(idx.size());
    return m;
}

// ---------------------------------------------------------------------------------------------
// Procedural textures
// ---------------------------------------------------------------------------------------------

static float hash2(int x, int y, int seed) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u +
                 static_cast<uint32_t>(seed) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (h & 0xFFFFFF) / 16777215.0f;
}

static float valueNoise(float x, float y, int period, int seed) {
    int x0 = static_cast<int>(std::floor(x));
    int y0 = static_cast<int>(std::floor(y));
    float fx = x - x0, fy = y - y0;
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    auto h = [&](int ix, int iy) { return hash2(((ix % period) + period) % period, ((iy % period) + period) % period, seed); };
    float a = lerpf(h(x0, y0), h(x0 + 1, y0), fx);
    float b = lerpf(h(x0, y0 + 1), h(x0 + 1, y0 + 1), fx);
    return lerpf(a, b, fy);
}

static float fbm(float u, float v, int seed) {
    float sum = 0, amp = 0.5f;
    int period = 8;
    for (int o = 0; o < 5; ++o) {
        sum += amp * valueNoise(u * period, v * period, period, seed + o * 17);
        amp *= 0.5f;
        period *= 2;
    }
    return sum;
}

// Effects atlas (2 x 2 tiles of 256): smoke puff, fire, soft glow, blood splat - all procedural.
static float fxHash(int x, int y, int s) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + static_cast<uint32_t>(s) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<float>((h ^ (h >> 16)) & 0xFFFFFF) / 16777215.0f;
}
static float fxNoise(float x, float y, int s) {
    int xi = static_cast<int>(std::floor(x)), yi = static_cast<int>(std::floor(y));
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    float a = fxHash(xi, yi, s), b = fxHash(xi + 1, yi, s), c = fxHash(xi, yi + 1, s), d = fxHash(xi + 1, yi + 1, s);
    return (a + (b - a) * fx) * (1 - fy) + (c + (d - c) * fx) * fy;
}
static float fxFbm(float x, float y, int s) {
    float v = 0, a = 0.5f;
    for (int o = 0; o < 5; ++o) {
        v += a * fxNoise(x, y, s + o * 17);
        x *= 2.03f;
        y *= 2.03f;
        a *= 0.5f;
    }
    return v;
}

void Renderer::createParticleResources() {
    const int T = 256, N = 512;
    std::vector<uint32_t> px(N * N, 0);
    auto put = [&](int tile, int x, int y, float r, float g, float b, float a) {
        auto c = [](float v) { return static_cast<uint32_t>(clampf(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
        int ox = (tile & 1) * T, oy = (tile >> 1) * T;
        px[(oy + y) * N + ox + x] = c(r) | (c(g) << 8) | (c(b) << 16) | (c(a) << 24);
    };
    for (int y = 0; y < T; ++y) {
        for (int x = 0; x < T; ++x) {
            float u = (x + 0.5f) / T * 2.0f - 1.0f, v = (y + 0.5f) / T * 2.0f - 1.0f;
            float r = std::sqrt(u * u + v * v);
            // Smoke puff: a soft noisy blob, lit from the top left.
            {
                float n = fxFbm(u * 2.2f + 3.0f, v * 2.2f + 7.0f, 11);
                float a = clampf(1.0f - r, 0.0f, 1.0f);
                a = a * a * (3 - 2 * a);
                a *= clampf((n - r * 0.55f) * 2.4f + 0.35f, 0.0f, 1.0f);
                float shade = clampf(0.78f + (n - 0.5f) * 0.5f - (u + v) * 0.12f, 0.45f, 1.0f);
                put(TileSmoke, x, y, shade, shade, shade, a);
            }
            // Fire: hot core, flame tongues; the colour is in the texture, alpha is the intensity.
            {
                float n = fxFbm(u * 3.0f + 1.7f, v * 3.0f - 4.1f, 23);
                float core = clampf(1.0f - r * 1.15f, 0.0f, 1.0f);
                float i = clampf(core * core * 1.4f + (n - 0.45f) * 1.2f * core, 0.0f, 1.0f);
                float hot = i * i;
                put(TileFire, x, y, 1.0f, 0.55f + 0.45f * hot, 0.18f + 0.8f * hot * hot, i);
            }
            // Glow: smooth radial falloff (sparks, flashes).
            {
                float a = std::exp(-r * r * 5.5f) * clampf((1.0f - r) * 4.0f, 0.0f, 1.0f);
                put(TileGlow, x, y, 1.0f, 1.0f, 1.0f, a);
            }
            // Blood: realistic organic arterial splatter with radial streaks and fine satellite droplets.
            {
                float n = fxFbm(u * 3.8f + 9.0f, v * 3.8f + 2.0f, 37);
                float ang0 = std::atan2(v, u);
                float lobes = 0.14f * std::sin(ang0 * 5.0f + 0.8f) + 0.09f * std::cos(ang0 * 9.0f - 1.4f);
                float body = clampf((0.54f + lobes - r + (n - 0.5f) * 0.48f) * 7.5f, 0.0f, 1.0f);
                float drops = 0.0f;
                for (int k = 0; k < 14; ++k) {
                    float ang = fxHash(k, 1, 91) * 6.2831853f;
                    float dist = 0.42f + 0.48f * fxHash(k, 2, 91);
                    float ca = std::cos(ang), sa = std::sin(ang);
                    float du = u - ca * dist, dv = v - sa * dist;
                    // Elongate droplets slightly outward from splatter center for authentic impact streaks.
                    float along = du * ca + dv * sa;
                    float perp = -du * sa + dv * ca;
                    float stretch = 1.0f + 1.4f * fxHash(k, 4, 91);
                    float d = std::sqrt((along / stretch) * (along / stretch) + perp * perp);
                    float rr = 0.028f + 0.055f * fxHash(k, 3, 91);
                    drops = std::max(drops, clampf((rr - d) * 46.0f, 0.0f, 1.0f));
                }
                float a = std::max(body, drops);
                // Slightly darker pooled center, vivid crimson rim.
                float shade = clampf(0.62f + 0.30f * r + 0.18f * n, 0.52f, 1.0f);
                put(TileBlood, x, y, shade, shade * 0.92f, shade * 0.92f, a);
            }
        }
    }
    int mips = 0;
    for (int s = N; s >= 1; s >>= 1) ++mips;
    std::vector<std::vector<uint32_t>> levels;
    levels.push_back(px);
    for (int s = N / 2; s >= 1; s /= 2) {
        const auto& prev = levels.back();
        int ps = s * 2;
        std::vector<uint32_t> cur(s * s);
        for (int y = 0; y < s; ++y)
            for (int x = 0; x < s; ++x) {
                uint32_t acc[4] = {0, 0, 0, 0};
                for (int k = 0; k < 4; ++k) {
                    uint32_t c = prev[(y * 2 + (k >> 1)) * ps + x * 2 + (k & 1)];
                    for (int ch = 0; ch < 4; ++ch) acc[ch] += (c >> (ch * 8)) & 0xFF;
                }
                cur[y * s + x] = (acc[0] / 4) | ((acc[1] / 4) << 8) | ((acc[2] / 4) << 16) | ((acc[3] / 4) << 24);
            }
        levels.push_back(std::move(cur));
    }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = N;
    td.MipLevels = mips;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::vector<D3D11_SUBRESOURCE_DATA> init(mips);
    for (int m = 0; m < mips; ++m) {
        init[m].pSysMem = levels[m].data();
        init[m].SysMemPitch = (N >> m) * 4;
    }
    ID3D11Texture2D* tex = nullptr;
    if (SUCCEEDED(device_->CreateTexture2D(&td, init.data(), &tex))) {
        device_->CreateShaderResourceView(tex, nullptr, &particleAtlas_);
        tex->Release();
    }

    // Load 4x4 Blender Cycles volumetric fire flipbook (textures/fire_flipbook.png).
    {
        LoadedImage fireImg;
        if (loadImageFile(device_, "textures\\fire_flipbook.png", 2048, 0, fireImg) ||
            loadImageFile(device_, "..\\textures\\fire_flipbook.png", 2048, 0, fireImg)) {
            fireFlipSrv_ = fireImg.srv;
        }
    }

    // Particle shaders are compiled/cached in createPipeline().
    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = 176;
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    device_->CreateBuffer(&cbd, nullptr, &partCb_);
}

void Renderer::createTextures() {
    const int N = 256;
    auto uploadSrv = [&](ID3D11ShaderResourceView** dst, std::vector<uint32_t>& px, int size) {
        int mips = 0;
        for (int s = size; s >= 1; s >>= 1) ++mips;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = size;
        td.MipLevels = mips;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        std::vector<std::vector<uint32_t>> levels;
        levels.push_back(px);
        for (int s = size / 2; s >= 1; s /= 2) {
            const auto& prev = levels.back();
            int ps = s * 2;
            std::vector<uint32_t> cur(s * s);
            for (int y = 0; y < s; ++y) {
                for (int x = 0; x < s; ++x) {
                    uint32_t acc[4] = {0, 0, 0, 0};
                    for (int k = 0; k < 4; ++k) {
                        uint32_t c = prev[(y * 2 + (k >> 1)) * ps + x * 2 + (k & 1)];
                        for (int ch = 0; ch < 4; ++ch) acc[ch] += (c >> (ch * 8)) & 0xFF;
                    }
                    cur[y * s + x] = (acc[0] / 4) | ((acc[1] / 4) << 8) | ((acc[2] / 4) << 16) | ((acc[3] / 4) << 24);
                }
            }
            levels.push_back(std::move(cur));
        }
        std::vector<D3D11_SUBRESOURCE_DATA> init(mips);
        for (int m = 0; m < mips; ++m) {
            init[m].pSysMem = levels[m].data();
            init[m].SysMemPitch = (size >> m) * 4;
        }
        ID3D11Texture2D* tex = nullptr;
        if (SUCCEEDED(device_->CreateTexture2D(&td, init.data(), &tex))) {
            device_->CreateShaderResourceView(tex, nullptr, dst);
            tex->Release();
        }
    };
    auto upload = [&](int slot, std::vector<uint32_t>& px, int size) { uploadSrv(&textures_[slot], px, size); };
    auto pack = [](float r, float g, float b, float a = 1.0f) {
        auto c = [](float v) { return static_cast<uint32_t>(clampf(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
        return c(r) | (c(g) << 8) | (c(b) << 16) | (c(a) << 24);
    };

    // Skin pore detail (tiles, tangent-space normal, green up): a pit roughly every 8 texels, jittered and varied in
    // size, over two sets of fine crossing furrows and a little grain. Tiled ~41 times across a character's UVs that
    // is about a millimetre between pores; mip maps fade it to flat with distance.
    {
        const int S = 256, C = 32;
        std::vector<float> h(S * S, 0.0f);
        auto hsh = [](uint32_t x, uint32_t y, uint32_t s) {
            uint32_t v = x * 374761393u + y * 668265263u + s * 2246822519u;
            v = (v ^ (v >> 13)) * 1274126177u;
            return ((v ^ (v >> 16)) & 0xFFFFu) / 65535.0f;
        };
        const float cell = static_cast<float>(S) / C;
        for (int cy = 0; cy < C; ++cy)
            for (int cx = 0; cx < C; ++cx) {
                float px0 = (cx + 0.15f + 0.7f * hsh(cx, cy, 1)) * cell, py0 = (cy + 0.15f + 0.7f * hsh(cx, cy, 2)) * cell;
                float r = 0.9f + 1.0f * hsh(cx, cy, 3), depth = 0.5f + 0.5f * hsh(cx, cy, 4);
                for (int dy = -5; dy <= 5; ++dy)
                    for (int dx = -5; dx <= 5; ++dx) {
                        int x = static_cast<int>(std::floor(px0)) + dx, y = static_cast<int>(std::floor(py0)) + dy;
                        float ddx = x + 0.5f - px0, ddy = y + 0.5f - py0;
                        float w = std::exp(-(ddx * ddx + ddy * ddy) / (r * r));
                        h[((y + S) % S) * S + ((x + S) % S)] -= depth * w;
                    }
            }
        for (int y = 0; y < S; ++y)
            for (int x = 0; x < S; ++x) {
                float u = x / float(S), v = y / float(S);
                float f1 = std::sin((u * 18.0f + v * 13.0f) * kTwoPi + 3.0f * fbm(u * 2.0f, v * 2.0f, 21)); // whole cycles: tiles
                float f2 = std::sin((u * 11.0f - v * 15.0f) * kTwoPi + 3.0f * fbm(u * 2.0f, v * 2.0f, 22));
                h[y * S + x] += 0.10f * (f1 * f1 + f2 * f2) - 0.18f * fbm(u * 16.0f, v * 16.0f, 23);
            }
        std::vector<uint32_t> sp(S * S);
        const float k = 0.55f;
        for (int y = 0; y < S; ++y)
            for (int x = 0; x < S; ++x) {
                float gx = h[y * S + (x + 1) % S] - h[y * S + (x + S - 1) % S];
                float gy = h[((y + 1) % S) * S + x] - h[((y + S - 1) % S) * S + x];
                Vec3 n = normalize(Vec3{-gx * k, gy * k, 1.0f}); // +y = up in the image
                sp[y * S + x] = pack(0.5f + 0.5f * n.x, 0.5f + 0.5f * n.y, 0.5f + 0.5f * n.z);
            }
        uploadSrv(&skinDetail_, sp, S);
    }

    std::vector<uint32_t> px(N * N);
    // Sandstone plaster blocks
    for (int y = 0; y < N; ++y) {
        for (int x = 0; x < N; ++x) {
            float u = x / float(N), v = y / float(N);
            float n = fbm(u, v, 11);
            int row = y / 64;
            int bx = (x + (row % 2) * 48) % 96;
            int by = y % 64;
            float mortar = (bx < 3 || by < 3) ? 0.78f : 1.0f;
            float stain = 0.92f + 0.12f * fbm(u * 0.5f, v * 0.5f + 0.3f, 5);
            float k = (0.82f + 0.30f * n) * mortar * stain;
            px[y * N + x] = pack(0.84f * k, 0.72f * k, 0.53f * k);
        }
    }
    upload(TexSandstone, px, N);
    // Concrete
    for (int y = 0; y < N; ++y) {
        for (int x = 0; x < N; ++x) {
            float u = x / float(N), v = y / float(N);
            float n = fbm(u, v, 23);
            float seam = (x % 128 < 2 || y % 128 < 2) ? 0.80f : 1.0f;
            float k = (0.80f + 0.32f * n) * seam;
            px[y * N + x] = pack(0.64f * k, 0.63f * k, 0.60f * k);
        }
    }
    upload(TexConcrete, px, N);
    // Wooden crate
    for (int y = 0; y < N; ++y) {
        for (int x = 0; x < N; ++x) {
            float u = x / float(N), v = y / float(N);
            float grain = 0.85f + 0.15f * std::sin(v * 90.0f + fbm(u, v, 31) * 8.0f);
            float plank = ((y / 32) % 2) ? 0.95f : 1.03f;
            float gap = (y % 32 < 2) ? 0.6f : 1.0f;
            bool frame = x < 22 || x > N - 23 || y < 22 || y > N - 23;
            bool brace = std::abs(x - y) < 14 || std::abs(x - (N - y)) < 14;
            float k = grain * plank * gap * (0.9f + 0.2f * fbm(u, v, 37));
            if (frame || brace) {
                k = (0.72f + 0.12f * fbm(u, v, 41)) * (frame ? 1.0f : 0.95f);
                if (x < 3 || x > N - 4 || y < 3 || y > N - 4) k *= 0.6f;
            }
            px[y * N + x] = pack(0.62f * k, 0.45f * k, 0.27f * k);
        }
    }
    upload(TexCrate, px, N);
    // Painted metal with ribs
    for (int y = 0; y < N; ++y) {
        for (int x = 0; x < N; ++x) {
            float u = x / float(N), v = y / float(N);
            float rib = 0.88f + 0.14f * std::cos(x / float(N) * kTwoPi * 8.0f);
            float wear = fbm(u, v, 53);
            float rust = clampf((fbm(u * 0.7f, v * 0.7f, 59) - 0.58f) * 4.0f, 0.0f, 1.0f);
            float k = rib * (0.85f + 0.25f * wear);
            float r = lerpf(0.28f, 0.48f, rust) * k;
            float g = lerpf(0.44f, 0.30f, rust) * k;
            float b = lerpf(0.48f, 0.20f, rust) * k;
            px[y * N + x] = pack(r, g, b);
        }
    }
    upload(TexMetal, px, N);
    // Dark trim wood
    for (int y = 0; y < N; ++y) {
        for (int x = 0; x < N; ++x) {
            float u = x / float(N), v = y / float(N);
            float k = 0.8f + 0.25f * fbm(u * 2.0f, v * 0.5f, 61) + 0.08f * std::sin(u * 120.0f);
            px[y * N + x] = pack(0.33f * k, 0.25f * k, 0.18f * k);
        }
    }
    upload(TexTrim, px, N);
    // Floor tiles
    for (int y = 0; y < N; ++y) {
        for (int x = 0; x < N; ++x) {
            float u = x / float(N), v = y / float(N);
            bool grout = (x % 64 < 2) || (y % 64 < 2);
            float k = grout ? 0.6f : (0.85f + 0.2f * fbm(u, v, 71));
            px[y * N + x] = pack(0.74f * k, 0.62f * k, 0.48f * k);
        }
    }
    upload(TexTile, px, N);
    // Sandy ground
    for (int y = 0; y < N; ++y) {
        for (int x = 0; x < N; ++x) {
            float u = x / float(N), v = y / float(N);
            float n = fbm(u, v, 83);
            float pebble = hash2(x / 3, y / 3, 89) > 0.985f ? 0.78f : 1.0f;
            float flag = fbm(u * 0.5f, v * 0.5f, 97);
            bool slab = flag > 0.55f;
            float k = (0.80f + 0.30f * n) * pebble;
            if (slab && ((x % 64) < 2 || (y % 64) < 2)) k *= 0.8f;
            px[y * N + x] = pack(0.80f * k, 0.70f * k, 0.53f * k);
        }
    }
    upload(TexGround, px, N);

    // Bombsite letters painted on the floor (drawn with GDI into a DIB, used as alpha).
    for (int s = 0; s < 2; ++s) {
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = N;
        bi.bmiHeader.biHeight = -N;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HDC dc = CreateCompatibleDC(nullptr);
        HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HGDIOBJ oldBmp = SelectObject(dc, bmp);
        std::memset(bits, 0, N * N * 4);
        HPEN pen = CreatePen(PS_SOLID, 10, RGB(255, 255, 255));
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Ellipse(dc, 12, 12, N - 12, N - 12);
        HFONT font = CreateFontW(200, 0, 0, 0, FW_BLACK, FALSE, FALSE, FALSE, ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Arial");
        HGDIOBJ oldFont = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        RECT rc{0, 0, N, N};
        DrawTextW(dc, s == 0 ? L"A" : L"B", 1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        GdiFlush();
        const uint32_t* src = static_cast<const uint32_t*>(bits);
        for (int i = 0; i < N * N; ++i) {
            float a = (src[i] & 0xFF) / 255.0f;
            float u = (i % N) / float(N), v = (i / N) / float(N);
            a *= 0.55f + 0.35f * fbm(u, v, 101 + s);
            px[i] = pack(0.78f, 0.22f, 0.12f, a * 0.85f);
        }
        SelectObject(dc, oldFont);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBmp);
        DeleteObject(font);
        DeleteObject(pen);
        DeleteObject(bmp);
        DeleteDC(dc);
        upload(s == 0 ? TexSiteA : TexSiteB, px, N);
    }

    // ---- Prototype "dev" materials (Source test-room look). 512 px covers 2 m: a strong line every 2 m, finer
    // lines every 0.5 m, and on the orange walls a "WALL 128.128" measurement label in the corner. Flat colours
    // with only a whisper of noise so real textures can replace them later.
    {
        const int D = 512;
        std::vector<uint32_t> dp(D * D);
        // Text stamped as alpha: rendered with GDI into a DIB once per label.
        auto textMask = [&](const wchar_t* line1, const wchar_t* line2, int px1, int px2) {
            std::vector<float> mask(D * D, 0.0f);
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi.bmiHeader.biWidth = D;
            bi.bmiHeader.biHeight = -D;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            void* bits = nullptr;
            HDC dc = CreateCompatibleDC(nullptr);
            HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            HGDIOBJ oldBmp = SelectObject(dc, bmp);
            std::memset(bits, 0, D * D * 4);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(255, 255, 255));
            HFONT f1 = CreateFontW(px1, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                                   CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Arial");
            HFONT f2 = CreateFontW(px2, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                                   CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Arial");
            HGDIOBJ oldFont = SelectObject(dc, f1);
            TextOutW(dc, 14, 12, line1, lstrlenW(line1));
            SelectObject(dc, f2);
            TextOutW(dc, 12, 12 + px1, line2, lstrlenW(line2));
            GdiFlush();
            const uint32_t* src = static_cast<const uint32_t*>(bits);
            for (int i = 0; i < D * D; ++i) mask[i] = (src[i] & 0xFF) / 255.0f;
            SelectObject(dc, oldFont);
            SelectObject(dc, oldBmp);
            DeleteObject(f1);
            DeleteObject(f2);
            DeleteObject(bmp);
            DeleteDC(dc);
            return mask;
        };
        auto lineCover = [&](int c, int every, float halfWidth) {
            int m = c % every;
            float d = static_cast<float>(std::min(m, every - m));
            return clampf(halfWidth + 0.5f - d, 0.0f, 1.0f);
        };
        auto devGrid = [&](float r, float g, float b, float lr, float lg, float lb, float majorA, float minorA,
                           float noiseAmp, const std::vector<float>* label, float labelA, int seed) {
            for (int y = 0; y < D; ++y) {
                for (int x = 0; x < D; ++x) {
                    float u = x / float(D), v = y / float(D);
                    float n = 1.0f + noiseAmp * (fbm(u * 2.0f, v * 2.0f, seed) - 0.5f);
                    float major = std::max(lineCover(x, D, 1.4f), lineCover(y, D, 1.4f)) * majorA;
                    float minor = std::max(lineCover(x, D / 4, 0.55f), lineCover(y, D / 4, 0.55f)) * minorA;
                    float a = std::max(major, minor);
                    if (label) a = std::max(a, (*label)[y * D + x] * labelA);
                    dp[y * D + x] = pack(lerpf(r * n, lr, a), lerpf(g * n, lg, a), lerpf(b * n, lb, a));
                }
            }
        };
        std::vector<float> wallLabel = textMask(L"WALL", L"128.128", 22, 30);
        devGrid(0.46f, 0.47f, 0.49f, 0.92f, 0.93f, 0.95f, 0.85f, 0.35f, 0.05f, &wallLabel, 0.90f, 201);
        upload(TexDevOrange, dp, D);
        devGrid(0.55f, 0.56f, 0.57f, 0.90f, 0.91f, 0.92f, 0.75f, 0.45f, 0.05f, nullptr, 0.0f, 203);
        upload(TexDevGrey, dp, D);
        // Floor: dark grey 0.5 m tiles with lighter grout, a slightly stronger line every 2 m.
        for (int y = 0; y < D; ++y) {
            for (int x = 0; x < D; ++x) {
                float u = x / float(D), v = y / float(D);
                float tile = 0.97f + 0.06f * hash2(x / (D / 4), y / (D / 4), 205);
                float n = tile * (1.0f + 0.05f * (fbm(u * 3.0f, v * 3.0f, 207) - 0.5f));
                float grout = std::max(lineCover(x, D / 4, 1.2f), lineCover(y, D / 4, 1.2f));
                float major = std::max(lineCover(x, D, 1.8f), lineCover(y, D, 1.8f));
                float a = std::max(grout * 0.55f, major * 0.75f);
                dp[y * D + x] = pack(lerpf(0.31f * n, 0.47f, a), lerpf(0.32f * n, 0.48f, a), lerpf(0.33f * n, 0.49f, a));
            }
        }
        upload(TexDevFloor, dp, D);
        devGrid(0.17f, 0.165f, 0.16f, 0.30f, 0.29f, 0.28f, 0.8f, 0.45f, 0.06f, nullptr, 0.0f, 209);
        upload(TexDevDark, dp, D);
        devGrid(0.88f, 0.88f, 0.87f, 0.62f, 0.63f, 0.64f, 0.7f, 0.35f, 0.03f, nullptr, 0.0f, 211);
        upload(TexDevWhite, dp, D);
        // Wood beams: warm brown with long grain along U.
        for (int y = 0; y < D; ++y) {
            for (int x = 0; x < D; ++x) {
                float u = x / float(D), v = y / float(D);
                float grain = 0.86f + 0.14f * std::sin(v * 140.0f + fbm(u * 1.5f, v * 6.0f, 213) * 9.0f);
                float k = grain * (0.9f + 0.2f * fbm(u * 2.0f, v * 2.0f, 215));
                dp[y * D + x] = pack(0.40f * k, 0.25f * k, 0.14f * k);
            }
        }
        upload(TexDevWood, dp, D);
        // Metal: grey brushed panel with a thin seam every 1 m.
        for (int y = 0; y < D; ++y) {
            for (int x = 0; x < D; ++x) {
                float u = x / float(D), v = y / float(D);
                float brushed = 0.94f + 0.08f * fbm(u * 0.4f, v * 24.0f, 217);
                float seam = std::max(lineCover(x, D / 2, 0.8f), lineCover(y, D / 2, 0.8f));
                float k = brushed * (1.0f - 0.35f * seam);
                dp[y * D + x] = pack(0.36f * k, 0.37f * k, 0.39f * k);
            }
        }
        upload(TexDevMetal, dp, D);
        // Light panel: warm white diffuser with a thin grey frame every 2 m (it glows in the world shader).
        for (int y = 0; y < D; ++y) {
            for (int x = 0; x < D; ++x) {
                float frame = std::max(lineCover(x, D, 6.0f), lineCover(y, D, 6.0f));
                float k = 1.0f - 0.45f * frame;
                dp[y * D + x] = pack(0.98f * k, 0.96f * k, 0.90f * k);
            }
        }
        upload(TexDevLight, dp, D);
    }

    std::vector<uint32_t> white(16, 0xFFFFFFFFu);
    upload(TexWhite, white, 4);
    // The town set only exists as scans (textures/*.dds): flat stand-in colours until those load.
    {
        const float flat[][3] = {{0.30f, 0.30f, 0.31f}, {0.62f, 0.58f, 0.52f}, {0.58f, 0.31f, 0.25f},
                                 {0.76f, 0.69f, 0.58f}, {0.45f, 0.47f, 0.48f}, {0.42f, 0.55f, 0.25f},
                                 {0.46f, 0.45f, 0.43f}, {0.95f, 0.95f, 0.95f}, {0.95f, 0.76f, 0.22f}};
        for (int k = 0; k < 9; ++k) {
            std::vector<uint32_t> c(16, pack(flat[k][0], flat[k][1], flat[k][2]));
            upload(TexAsphalt + k, c, 4);
        }
    }

    loadMaterialTextures();
}

// ---------------------------------------------------------------------------------------------
// Photo-scanned world materials
// ---------------------------------------------------------------------------------------------

static std::string texturesDirectory() {
    auto isDir = [](const std::string& p) {
        DWORD a = GetFileAttributesA(p.c_str());
        return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
    };
    if (isDir("textures")) return "textures\\";
    char exe[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string dir = n ? std::string(exe, exe + n) : std::string();
    size_t s = dir.find_last_of("\\/");
    if (s != std::string::npos) dir.resize(s);
    if (isDir(dir + "\\..\\textures")) return dir + "\\..\\textures\\";
    if (isDir(dir + "\\textures")) return dir + "\\textures\\";
    return "textures\\";
}

// Loads a block-compressed DDS written by tools/texbuild: BC1 ("DXT1"), BC4 ("ATI1"/"BC4U"), BC5 ("ATI2"/"BC5U").
static ID3D11ShaderResourceView* loadDds(ID3D11Device* dev, const std::string& path) {
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) return nullptr;
    std::vector<uint8_t> data;
    std::fseek(f, 0, SEEK_END);
    long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size > 128) {
        data.resize(static_cast<size_t>(size));
        if (std::fread(data.data(), 1, data.size(), f) != data.size()) data.clear();
    }
    std::fclose(f);
    if (data.size() < 128 || std::memcmp(data.data(), "DDS ", 4) != 0) return nullptr;
    uint32_t hdr[31];
    std::memcpy(hdr, data.data() + 4, sizeof(hdr));
    int h = static_cast<int>(hdr[2]), w = static_cast<int>(hdr[3]);
    int mips = std::max(1, static_cast<int>(hdr[6]));
    const char* cc = reinterpret_cast<const char*>(&hdr[20]);
    DXGI_FORMAT fmt;
    int blockBytes;
    if (std::memcmp(cc, "DXT1", 4) == 0) {
        fmt = DXGI_FORMAT_BC1_UNORM;
        blockBytes = 8;
    } else if (std::memcmp(cc, "ATI2", 4) == 0 || std::memcmp(cc, "BC5U", 4) == 0) {
        fmt = DXGI_FORMAT_BC5_UNORM;
        blockBytes = 16;
    } else if (std::memcmp(cc, "ATI1", 4) == 0 || std::memcmp(cc, "BC4U", 4) == 0) {
        fmt = DXGI_FORMAT_BC4_UNORM;
        blockBytes = 8;
    } else {
        return nullptr;
    }
    if (w < 4 || h < 4 || w > 16384 || h > 16384 || (w & 3) || (h & 3) || mips > 15) return nullptr;
    std::vector<D3D11_SUBRESOURCE_DATA> init(mips);
    size_t off = 128;
    for (int m = 0; m < mips; ++m) {
        int mw = std::max(1, w >> m), mh = std::max(1, h >> m);
        size_t pitch = static_cast<size_t>(std::max(1, (mw + 3) / 4)) * blockBytes;
        size_t bytes = pitch * std::max(1, (mh + 3) / 4);
        if (off + bytes > data.size()) return nullptr;
        init[m].pSysMem = data.data() + off;
        init[m].SysMemPitch = static_cast<UINT>(pitch);
        off += bytes;
    }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = mips;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    if (SUCCEEDED(dev->CreateTexture2D(&td, init.data(), &tex))) {
        dev->CreateShaderResourceView(tex, nullptr, &srv);
        tex->Release();
    }
    return srv;
}

void Renderer::loadMaterialTextures() {
    // Same order as the Tex enum.
    static const char* kNames[kPbrMats] = {"sandstone", "concrete", "crate",  "metal", "trim",   "tile",      "ground",    "asphalt",
                                           "sidewalk",  "brick",    "plaster", "roof", "grass", "gravel", "linewhite", "lineyellow"};
    std::string dir = texturesDirectory();
    int loaded = 0;
    for (int i = 0; i < kPbrMats; ++i) {
        std::string base = dir + kNames[i];
        ID3D11ShaderResourceView* alb = loadDds(device_, base + "_albedo.dds");
        ID3D11ShaderResourceView* nrm = loadDds(device_, base + "_normal.dds");
        ID3D11ShaderResourceView* rao = loadDds(device_, base + "_rao.dds");
        if (alb && nrm && rao) {
            safeRelease(textures_[i]);
            textures_[i] = alb;
            matNormal_[i] = nrm;
            matRao_[i] = rao;
            matPbr_[i] = true;
            ++loaded;
        } else {
            safeRelease(alb);
            safeRelease(nrm);
            safeRelease(rao);
        }
    }
    // Prop materials: drum paint, pallet boards, sandbag cloth (same order as PropMaterial).
    static const char* kPropNames[kPropMaterials] = {"drum", "boards", "burlap"};
    int propsLoaded = 0;
    for (int k = 0; k < kPropMaterials; ++k) {
        std::string base = dir + kPropNames[k];
        safeRelease(propAlbedo_[k]);
        safeRelease(propNormal_[k]);
        safeRelease(propRao_[k]);
        propAlbedo_[k] = loadDds(device_, base + "_albedo.dds");
        propNormal_[k] = loadDds(device_, base + "_normal.dds");
        propRao_[k] = loadDds(device_, base + "_rao.dds");
        if (propAlbedo_[k] && propNormal_[k] && propRao_[k]) ++propsLoaded;
    }
    char msg[200];
    std::snprintf(msg, sizeof(msg), "Vectorpoint textures: %d of %d photo-scanned world materials and %d of %d prop materials loaded from %s\n", loaded,
                  kPbrMats, propsLoaded, kPropMaterials, dir.c_str());
    OutputDebugStringA(msg);
}

// ---------------------------------------------------------------------------------------------
// Static world mesh with baked sun shadows and ambient occlusion
// ---------------------------------------------------------------------------------------------

static int texForMat(SurfaceMat m) {
    switch (m) {
    case SurfaceMat::Sandstone: return 0;  // TexSandstone
    case SurfaceMat::Concrete: return 1;   // TexConcrete
    case SurfaceMat::WoodCrate: return 2;  // TexCrate
    case SurfaceMat::MetalDoor: return 3;  // TexMetal
    case SurfaceMat::DarkTrim: return 4;   // TexTrim
    case SurfaceMat::FloorTile: return 5;  // TexTile
    case SurfaceMat::SandGround: return 6; // TexGround
    case SurfaceMat::Asphalt: return 7;
    case SurfaceMat::Sidewalk: return 8;
    case SurfaceMat::Brick: return 9;
    case SurfaceMat::Plaster: return 10;
    case SurfaceMat::Roof: return 11;
    case SurfaceMat::Grass: return 12;
    case SurfaceMat::Gravel: return 13;
    case SurfaceMat::LineWhite: return 14;
    case SurfaceMat::LineYellow: return 15;
    case SurfaceMat::DevOrange: return 16;
    case SurfaceMat::DevGrey: return 17;
    case SurfaceMat::DevFloor: return 18;
    case SurfaceMat::DevDark: return 19;
    case SurfaceMat::DevWhite: return 20;
    case SurfaceMat::DevWood: return 21;
    case SurfaceMat::DevMetal: return 22;
    case SurfaceMat::DevLight: return 23;
    default: return 0;
    }
}

static bool isDevMat(SurfaceMat m) { return m >= SurfaceMat::DevOrange && m < SurfaceMat::Count; }

void Renderer::captureIfRequested() {
    if (shotPath_.empty() || !backBuffer_) return;
    D3D11_TEXTURE2D_DESC td{};
    backBuffer_->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    td.MiscFlags = 0;
    td.SampleDesc.Count = 1;
    td.SampleDesc.Quality = 0;
    ID3D11Texture2D* staging = nullptr;
    if (FAILED(device_->CreateTexture2D(&td, nullptr, &staging))) return;
    ctx_->CopyResource(staging, backBuffer_);
    D3D11_MAPPED_SUBRESOURCE ms{};
    if (SUCCEEDED(ctx_->Map(staging, 0, D3D11_MAP_READ, 0, &ms))) {
        HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        IWICImagingFactory* wic = nullptr;
        IWICStream* stream = nullptr;
        IWICBitmapEncoder* enc = nullptr;
        IWICBitmapFrameEncode* frame = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
            SUCCEEDED(wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(shotPath_.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
            SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) &&
            SUCCEEDED(frame->Initialize(nullptr))) {
            frame->SetSize(td.Width, td.Height);
            WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
            frame->SetPixelFormat(&fmt);
            // Force opaque alpha so viewers don't show the frame see-through.
            std::vector<uint8_t> rows(static_cast<size_t>(td.Width) * 4 * td.Height);
            for (UINT y = 0; y < td.Height; ++y) {
                std::memcpy(&rows[static_cast<size_t>(y) * td.Width * 4], static_cast<const uint8_t*>(ms.pData) + y * ms.RowPitch, td.Width * 4);
                for (UINT x = 0; x < td.Width; ++x) rows[(static_cast<size_t>(y) * td.Width + x) * 4 + 3] = 255;
            }
            frame->WritePixels(td.Height, td.Width * 4, static_cast<UINT>(rows.size()), rows.data());
            frame->Commit();
            enc->Commit();
            shotDone_ = true;
        }
        if (frame) frame->Release();
        if (enc) enc->Release();
        if (stream) stream->Release();
        if (wic) wic->Release();
        if (SUCCEEDED(com)) CoUninitialize();
        ctx_->Unmap(staging, 0);
    }
    staging->Release();
    shotPath_.clear();
}

void Renderer::rebuildWorld(bool bake, bool fast, LoadProgressFn progress) {
    if (world_.vb) world_.vb->Release();
    if (world_.ib) world_.ib->Release();
    world_ = Mesh{};
    worldBatches_.clear();
    buildWorld(bake, fast, std::move(progress));
}

void Renderer::buildWorld(bool bake, bool fast, LoadProgressFn progress) {
    auto report = [&](float f, const char* s) {
        if (progress) progress(clampf(f, 0.0f, 1.0f), s);
    };
    // The renderer and the baker see the level dressed (detail.h); the game collides with the level itself.
    const GameMap& simMap = getGameMap();
    report(0.02f, "Preparing map geometry...");
    // A level drawn from its model gets no dressing (its model has its own doors, fittings and lights).
    LevelDetail detail;
    if (simMap.visualModel.empty()) detail = buildLevelDetail(simMap);
    else detail.visual = simMap;
    if (simMap.visualModel != levelModelPath_) {
        levelModelPath_ = simMap.visualModel;
        const ULONGLONG t0 = GetTickCount64();
        LoadProgressFn modelProg;
        if (progress) modelProg = [&](float f, const char* s) { report(0.05f + 0.67f * clampf(f, 0.0f, 1.0f), s); };
        const bool ok = models_.loadLevelModel(levelModelPath_, levelModel_, false, modelProg);
        if (levelModelPath_.empty()) ModelLibrary::releaseLevelModel(levelModel_);
        char msg[256];
        std::snprintf(msg, sizeof(msg), "Vectorpoint level model: %s %s (%zu parts, %.2f s)\n", levelModelPath_.c_str(),
                      ok ? "loaded" : (levelModelPath_.empty() ? "none" : "MISSING"), levelModel_.size(),
                      (GetTickCount64() - t0) / 1000.0);
        OutputDebugStringA(msg);
    }
    const GameMap& map = detail.visual;
    detailBoxes_ = detail.addedBoxes;
    {
        char msg[200];
        std::snprintf(msg, sizeof(msg), "Vectorpoint detail: %d doorway frames, %d windows, %d doors, %zu cables (%zu boxes)\n", detail.doorways,
                      detail.windows, detail.doors, detail.cables.size(), detail.addedBoxes.size());
        OutputDebugStringA(msg);
    }
    if (bake) {
        report(0.75f, simMap.visualModel.empty() ? "Baking map lighting & shadows..." : "Computing ambient light probes...");
        BakeSettings bs;
        bs.sunDir = sunDir_;
        if (!simMap.visualModel.empty()) {
            // Model-rendered levels (e.g. imported VPK maps) only need ambient light probes for characters/weapons,
            // not high-res lightmaps on thousands of invisible inModel collision brushes.
            bs.texelsPerMeter = 1.0f;
            bs.gatherRays = 12;
            bs.bounceRays = 4;
            bs.sunSamples = 2;
            bs.probeRays = 16;
        } else if (fast) { // editor preview: coarser and fewer rays, still with bounce light
            bs.texelsPerMeter = 2.5f;
            bs.gatherRays = 24;
            bs.bounceRays = 8;
            bs.sunSamples = 2;
            bs.probeRays = 12;
        }
        bool cached = false;
        bake_ = bakeLightingCached(map, bs, levelsDirectory() + "cache\\", &cached);
        char msg[200];
        std::snprintf(msg, sizeof(msg), "Vectorpoint: %s %s lighting %dx%d (%.2f s, %lld rays)\n", cached ? "loaded cached" : "baked",
                      map.name.c_str(), bake_.atlasW, bake_.atlasH, bake_.seconds, bake_.rays);
        OutputDebugStringA(msg);
    } else {
        bake_ = flatLighting(map);
    }
    report(0.88f, "Uploading lightmaps and world geometry...");

    // Lightmap texture: half floats, no mips (they would blend neighbouring faces in the atlas).
    safeRelease(lightmapSrv_);
    safeRelease(lightmapTex_);
    {
        auto toHalf = [](float f) -> uint16_t {
            uint32_t x;
            std::memcpy(&x, &f, 4);
            uint32_t sign = (x >> 16) & 0x8000;
            int exp = static_cast<int>((x >> 23) & 0xFF) - 127 + 15;
            uint32_t mant = x & 0x7FFFFF;
            if (exp <= 0) return static_cast<uint16_t>(sign);
            if (exp >= 31) return static_cast<uint16_t>(sign | 0x7BFF);
            return static_cast<uint16_t>(sign | (exp << 10) | (mant >> 13));
        };
        std::vector<uint16_t> half(bake_.texels.size());
        for (size_t i = 0; i < half.size(); ++i) half[i] = toHalf(std::max(0.0f, bake_.texels[i]));
        D3D11_TEXTURE2D_DESC td{};
        td.Width = bake_.atlasW;
        td.Height = bake_.atlasH;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd{half.data(), static_cast<UINT>(bake_.atlasW * 8), 0};
        if (SUCCEEDED(device_->CreateTexture2D(&td, &sd, &lightmapTex_))) device_->CreateShaderResourceView(lightmapTex_, nullptr, &lightmapSrv_);

        // Upload 3D SH-L1 irradiance probe volume (ProbeR/G/B) from LightBake::probes for per-pixel imported map lighting.
        for (int i = 0; i < 3; ++i) {
            safeRelease(probeSrv_[i]);
            safeRelease(probeTex_[i]);
        }
        hasProbeVol_ = false;
        if (bake_.baked && bake_.pnx > 0 && bake_.pny > 0 && bake_.pnz > 0 &&
            bake_.probes.size() >= static_cast<size_t>(bake_.pnx) * bake_.pny * bake_.pnz * 6) {
            const size_t vox = static_cast<size_t>(bake_.pnx) * bake_.pny * bake_.pnz;
            std::vector<uint16_t> vol[3];
            for (int c = 0; c < 3; ++c) vol[c].resize(vox * 4);
            for (size_t i = 0; i < vox; ++i) {
                const Vec3* p6 = &bake_.probes[i * 6];
                auto pack = [&](int ch, float px, float nx, float py, float ny, float pz, float nz) {
                    const float l0 = (px + nx + py + ny + pz + nz) * (1.0f / 6.0f);
                    const float lx = (px - nx) * 0.5f;
                    const float ly = (py - ny) * 0.5f;
                    const float lz = (pz - nz) * 0.5f;
                    vol[ch][i * 4 + 0] = toHalf(std::max(0.0f, l0));
                    vol[ch][i * 4 + 1] = toHalf(lx);
                    vol[ch][i * 4 + 2] = toHalf(ly);
                    vol[ch][i * 4 + 3] = toHalf(lz);
                };
                pack(0, p6[0].x, p6[1].x, p6[2].x, p6[3].x, p6[4].x, p6[5].x);
                pack(1, p6[0].y, p6[1].y, p6[2].y, p6[3].y, p6[4].y, p6[5].y);
                pack(2, p6[0].z, p6[1].z, p6[2].z, p6[3].z, p6[4].z, p6[5].z);
            }
            D3D11_TEXTURE3D_DESC d3{};
            d3.Width = static_cast<UINT>(bake_.pnx);
            d3.Height = static_cast<UINT>(bake_.pny);
            d3.Depth = static_cast<UINT>(bake_.pnz);
            d3.MipLevels = 1;
            d3.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            d3.Usage = D3D11_USAGE_IMMUTABLE;
            d3.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            bool okVol = true;
            for (int c = 0; c < 3; ++c) {
                D3D11_SUBRESOURCE_DATA sd3{vol[c].data(), static_cast<UINT>(bake_.pnx * 8),
                                           static_cast<UINT>(bake_.pnx * bake_.pny * 8)};
                if (FAILED(device_->CreateTexture3D(&d3, &sd3, &probeTex_[c])) ||
                    FAILED(device_->CreateShaderResourceView(probeTex_[c], nullptr, &probeSrv_[c]))) {
                    okVol = false;
                }
            }
            if (okVol) {
                probeOrigin_ = bake_.probeOrigin;
                probeInvStep_ = {1.0f / std::max(0.01f, bake_.probeCell), 1.0f / std::max(0.01f, bake_.probeStepY),
                                 1.0f / std::max(0.01f, bake_.probeCell)};
                probeInvDim_ = {1.0f / static_cast<float>(bake_.pnx), 1.0f / static_cast<float>(bake_.pny),
                                1.0f / static_cast<float>(bake_.pnz)};
                hasProbeVol_ = true;
            }
        }
    }

    // Geometry: one polygon per baked face, with world-space texture coordinates and lightmap coordinates.
    // [1]: faces the level's model draws (kept for the editor's boxes view), [0]: everything else.
    std::vector<WorldVertex> verts[2][TexCount];
    std::vector<uint32_t> inds[2][TexCount];
    const float AW = static_cast<float>(bake_.atlasW), AH = static_cast<float>(bake_.atlasH);
    auto luvOf = [&](const BakeFace& f, const Vec3& p, float& lu, float& lv) {
        Vec3 d = p - f.p0;
        float su = clampf(dot(d, f.u) / std::max(1e-6f, dot(f.u, f.u)), 0.0f, 1.0f);
        float sv = clampf(dot(d, f.v) / std::max(1e-6f, dot(f.v, f.v)), 0.0f, 1.0f);
        lu = (f.x + su * f.w) / AW;
        lv = (f.y + sv * f.h) / AH;
    };
    auto texUv = [](const Vec3& p, const Vec3& N, float uvScale, float& u, float& v) {
        if (std::fabs(N.y) > 0.5f) {
            u = p.x / uvScale;
            v = p.z / uvScale;
        } else if (std::fabs(N.x) > 0.5f) {
            // U runs to the viewer's right on every wall face, so texture text never reads mirrored.
            u = (N.x > 0.0f ? p.z : -p.z) / uvScale;
            v = -p.y / uvScale;
        } else {
            u = (N.z < 0.0f ? p.x : -p.x) / uvScale;
            v = -p.y / uvScale;
        }
    };
    // Photo-scanned materials repeat at their real-world size (metres per repeat). Crates fit whole ~1.1 m crate
    // panels to each face instead, aligned to its edges, so every face shows complete frames.
    auto tilingFor = [&](SurfaceMat m, float fallback) {
        int t = texForMat(m);
        if (t >= kPbrMats || !matPbr_[t]) return fallback;
        switch (m) {
        case SurfaceMat::Sandstone: return 3.0f;
        case SurfaceMat::Concrete: return 2.7f;
        case SurfaceMat::MetalDoor: return 2.0f;
        case SurfaceMat::DarkTrim: return 2.0f;
        case SurfaceMat::FloorTile: return 3.0f;
        case SurfaceMat::SandGround: return 2.5f;
        case SurfaceMat::Asphalt: return 4.0f;
        case SurfaceMat::Sidewalk: return 2.4f;
        case SurfaceMat::Brick: return 1.6f;
        case SurfaceMat::Plaster: return 3.0f;
        case SurfaceMat::Roof: return 2.5f;
        case SurfaceMat::Grass: return 3.0f;
        case SurfaceMat::Gravel: return 2.0f;
        case SurfaceMat::LineWhite:
        case SurfaceMat::LineYellow: return 1.5f;
        default: return fallback;
        }
    };
    for (const BakeFace& f : bake_.faces) {
        if (f.mat == SurfaceMat::Glass) continue; // drawn dynamically in translucent pass so shattered panes vanish
        if (f.boxIndex >= 0 && static_cast<size_t>(f.boxIndex) < simMap.boxes.size()) {
            const MapBox& sb = simMap.boxes[f.boxIndex];
            if (isDestructibleCrateBox(sb) || (sb.mat == SurfaceMat::DevLight && !sb.inModel && sb.prop == 0)) continue;
        }
        int tex = texForMat(f.mat);
        auto& vv = verts[f.inModel ? 1 : 0][tex];
        auto& ii = inds[f.inModel ? 1 : 0][tex];
        uint32_t base = static_cast<uint32_t>(vv.size());
        const float uvs = tilingFor(f.mat, f.uvScale);
        // Weathering inputs for vertical faces: is the face's foot on a floor, and is it tall enough for streaks?
        float faceBase = std::min(std::min(f.poly[0].y, f.poly[1].y), std::min(f.poly[2].y, f.poly[3].y));
        float faceTop = std::max(std::max(f.poly[0].y, f.poly[1].y), std::max(f.poly[2].y, f.poly[3].y));
        Vec3 frontOf = (f.poly[0] + f.poly[1] + f.poly[2] + f.poly[3]) * 0.25f + f.n * 0.3f;
        const bool weathered = std::fabs(f.n.y) < 0.3f && !isDevMat(f.mat);
        const bool footOnFloor = weathered && std::fabs(sampleTerrainY(simMap, frontOf.x, frontOf.z) - faceBase) < 0.08f;
        const bool tallFace = weathered && faceTop - faceBase > 2.0f;
        const bool cratePanels = f.mat == SurfaceMat::WoodCrate && matPbr_[TexCrate];
        float cu0 = 1e30f, cu1 = -1e30f, cv0 = 1e30f, cv1 = -1e30f;
        if (cratePanels) {
            for (int k = 0; k < 4; ++k) {
                float uu, vv2;
                texUv(f.poly[k], f.n, 1.0f, uu, vv2);
                cu0 = std::min(cu0, uu);
                cu1 = std::max(cu1, uu);
                cv0 = std::min(cv0, vv2);
                cv1 = std::max(cv1, vv2);
            }
        }
        for (int k = 0; k < 4; ++k) {
            const Vec3& p = f.poly[k];
            WorldVertex w{};
            w.px = p.x;
            w.py = p.y;
            w.pz = p.z;
            w.nx = f.n.x;
            w.ny = f.n.y;
            w.nz = f.n.z;
            texUv(p, f.n, uvs, w.u, w.v);
            if (cratePanels) {
                float uu, vv2;
                texUv(p, f.n, 1.0f, uu, vv2);
                float fw = std::max(cu1 - cu0, 1e-4f), fh = std::max(cv1 - cv0, 1e-4f);
                w.u = (uu - cu0) / fw * std::max(1.0f, std::round(fw / 1.1f));
                w.v = (vv2 - cv0) / fh * std::max(1.0f, std::round(fh / 1.1f));
            }
            luvOf(f, p, w.lu, w.lv);
            w.hb = footOnFloor ? p.y - faceBase : 50.0f;
            w.ht = tallFace ? faceTop - p.y : 50.0f;
            w.r = f.tint.x;
            w.g = f.tint.y;
            w.b = f.tint.z;
            w.a = 1.0f;
            vv.push_back(w);
        }
        ii.insert(ii.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }

    // Bombsite decals, lit by the lightmap of the floor they lie on.
    for (int s = 0; s < 2; ++s) {
        const BombSite& site = map.sites[s];
        if (site.radius <= 0.1f) continue;
        const BakeFace* floor = bake_.faces.empty() ? nullptr : &bake_.faces[0];
        for (const BakeFace& f : bake_.faces) {
            if (f.n.y < 0.9f || std::fabs(f.p0.y - site.y) > 0.06f) continue;
            if (site.x < f.p0.x || site.x > f.p0.x + f.u.x || site.z < f.p0.z || site.z > f.p0.z + f.v.z) continue;
            floor = &f;
        }
        int tex = s == 0 ? TexSiteA : TexSiteB;
        float half = 2.6f, y = site.y + 0.02f;
        float x0 = site.x - half, z0 = site.z - half - 2.5f;
        const int set = map.visualModel.empty() ? 0 : 1; // a level drawn from a model shows no site decals
        auto& vv = verts[set][tex];
        auto& ii = inds[set][tex];
        uint32_t base = static_cast<uint32_t>(vv.size());
        const float uv[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
        const Vec3 corners[4] = {{x0, y, z0}, {x0 + 2 * half, y, z0}, {x0 + 2 * half, y, z0 + 2 * half}, {x0, y, z0 + 2 * half}};
        for (int k = 0; k < 4; ++k) {
            WorldVertex w{};
            w.px = corners[k].x;
            w.py = corners[k].y;
            w.pz = corners[k].z;
            w.ny = 1.0f;
            w.u = uv[k][0];
            w.v = uv[k][1];
            if (floor) luvOf(*floor, corners[k], w.lu, w.lv);
            w.r = w.g = w.b = w.a = 1.0f;
            w.hb = w.ht = 50.0f;
            vv.push_back(w);
        }
        ii.insert(ii.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }

    std::vector<WorldVertex> allV;
    std::vector<uint32_t> allI;
    worldBatches_.clear();
    for (int set = 0; set < 2; ++set)
        for (int t = 0; t < TexCount; ++t) {
            if (inds[set][t].empty()) continue;
            WorldBatch wb;
            wb.startIndex = static_cast<uint32_t>(allI.size());
            wb.indexCount = static_cast<uint32_t>(inds[set][t].size());
            wb.baseVertex = static_cast<int>(allV.size());
            wb.tex = t;
            wb.alpha = (t == TexSiteA || t == TexSiteB);
            wb.emissive = t == TexDevLight;
            wb.inModel = set == 1;
            worldBatches_.push_back(wb);
            allV.insert(allV.end(), verts[set][t].begin(), verts[set][t].end());
            allI.insert(allI.end(), inds[set][t].begin(), inds[set][t].end());
        }
    Mesh m;
    if (!allV.empty()) {
        D3D11_BUFFER_DESC vb{};
        vb.ByteWidth = static_cast<UINT>(allV.size() * sizeof(WorldVertex));
        vb.Usage = D3D11_USAGE_IMMUTABLE;
        vb.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA vd{allV.data(), 0, 0};
        device_->CreateBuffer(&vb, &vd, &m.vb);
        D3D11_BUFFER_DESC ib{};
        ib.ByteWidth = static_cast<UINT>(allI.size() * sizeof(uint32_t));
        ib.Usage = D3D11_USAGE_IMMUTABLE;
        ib.BindFlags = D3D11_BIND_INDEX_BUFFER;
        D3D11_SUBRESOURCE_DATA id{allI.data(), 0, 0};
        device_->CreateBuffer(&ib, &id, &m.ib);
        m.indexCount = static_cast<uint32_t>(allI.size());
    }
    world_ = m;

    // Cables: thin six-sided tubes along each hanging curve, all in one mesh.
    safeRelease(cables_.vb);
    safeRelease(cables_.ib);
    cables_ = Mesh{};
    {
        std::vector<Vertex> cv;
        std::vector<uint32_t> ci;
        const int sides = 6;
        for (const DetailCable& c : detail.cables) {
            std::vector<Vec3> pts = cablePoints(c, 24);
            for (size_t k = 0; k < pts.size(); ++k) {
                Vec3 t = normalize(pts[std::min(k + 1, pts.size() - 1)] - pts[k > 0 ? k - 1 : 0]);
                Vec3 side = normalize(cross(t, Vec3{0.0f, 1.0f, 0.0f}));
                Vec3 up = cross(side, t);
                uint32_t ring = static_cast<uint32_t>(cv.size());
                for (int s = 0; s < sides; ++s) {
                    float a = s * kTwoPi / sides;
                    Vec3 nrm = side * std::cos(a) + up * std::sin(a);
                    Vec3 p = pts[k] + nrm * c.radius;
                    cv.push_back({p.x, p.y, p.z, nrm.x, nrm.y, nrm.z, float(s) / sides, float(k), 1.0f, 1.0f, 1.0f, 1.0f});
                }
                if (k == 0) continue;
                uint32_t prev = ring - sides;
                for (int s = 0; s < sides; ++s) {
                    uint32_t s1 = (s + 1) % sides;
                    ci.insert(ci.end(), {prev + s, ring + s, ring + s1, prev + s, ring + s1, prev + s1});
                }
            }
        }
        if (!ci.empty()) cables_ = buildMesh(cv, ci);
    }

    // Props: detailed meshes, lit per vertex from the bake (sky, bounce, sun visibility past the level).
    for (Mesh& pm : props_) {
        safeRelease(pm.vb);
        safeRelease(pm.ib);
        pm = Mesh{};
    }
    for (DynamicDrumMesh& dm : dynamicDrums_) {
        for (Mesh& m2 : dm.meshes) {
            safeRelease(m2.vb);
            safeRelease(m2.ib);
            m2 = Mesh{};
        }
    }
    dynamicDrums_.clear();
    if (!simMap.props.empty()) {
        auto t0 = std::chrono::steady_clock::now();
        PropMeshes pm = buildPropMeshes(simMap, false);
        std::vector<Vec3> P, N;
        std::vector<uint16_t> owner;
        P.reserve(pm.vertexCount());
        N.reserve(pm.vertexCount());
        owner.reserve(pm.vertexCount());
        for (const auto& vs : pm.verts)
            for (const PropVertex& v : vs) {
                P.push_back(v.pos);
                N.push_back(v.nrm);
                owner.push_back(v.prop);
            }
        double meshSecs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::vector<float> light;
        lightPoints(map, bake_, sunDir_, P, N, owner, fast ? 12 : 40, light); // the editor re-lights after every change
        size_t at = 0;
        for (int k = 0; k < kPropMaterials; ++k) {
            std::vector<PropGpuVertex> gv;
            gv.reserve(pm.verts[k].size());
            for (const PropVertex& v : pm.verts[k]) {
                const float* L = &light[at++ * 4];
                gv.push_back({v.pos.x, v.pos.y, v.pos.z, v.nrm.x, v.nrm.y, v.nrm.z, v.tan.x, v.tan.y, v.tan.z, v.tanSign, v.u, v.v, v.tint.x, v.tint.y,
                              v.tint.z, v.paint, L[0] * v.ao, L[1] * v.ao, L[2] * v.ao, L[3], v.rust, v.ao});
            }
            if (gv.empty() || pm.inds[k].empty()) continue;
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = static_cast<UINT>(gv.size() * sizeof(PropGpuVertex));
            bd.Usage = D3D11_USAGE_IMMUTABLE;
            bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            D3D11_SUBRESOURCE_DATA sd{gv.data(), 0, 0};
            device_->CreateBuffer(&bd, &sd, &props_[k].vb);
            bd.ByteWidth = static_cast<UINT>(pm.inds[k].size() * sizeof(uint32_t));
            bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
            sd.pSysMem = pm.inds[k].data();
            device_->CreateBuffer(&bd, &sd, &props_[k].ib);
            props_[k].indexCount = static_cast<uint32_t>(pm.inds[k].size());
        }
        // Individual dynamic drum meshes (drawn with runtime tipping/sliding transforms from GameState::drums).
        // Batch every drum's lighting query into a single lightPoints() call to avoid per-drum threadpool overhead.
        struct PendingDrum {
            int propIdx;
            Vec3 basePos;
            float yaw;
            PropMeshes dm;
        };
        std::vector<PendingDrum> pendingDrums;
        std::vector<Vec3> allDrumP, allDrumN;
        std::vector<uint16_t> allDrumO;
        for (size_t i = 0; i < simMap.props.size() && i < prop::kMaxProps; ++i) {
            const MapProp& pr = simMap.props[i];
            if (pr.type != PropType::Drum) continue;
            uint16_t pid = static_cast<uint16_t>(i + 1);
            PropMeshes dm = buildSingleDrumMesh(pr, pid);
            for (const auto& vs : dm.verts)
                for (const PropVertex& v : vs) {
                    allDrumP.push_back(v.pos + Vec3{pr.x, pr.y, pr.z});
                    allDrumN.push_back(v.nrm);
                    allDrumO.push_back(pid);
                }
            pendingDrums.push_back({static_cast<int>(i), {pr.x, pr.y, pr.z}, pr.yaw, std::move(dm)});
        }
        if (!pendingDrums.empty()) {
            std::vector<float> allDrumL;
            lightPoints(map, bake_, sunDir_, allDrumP, allDrumN, allDrumO, fast ? 4 : 8, allDrumL);
            size_t dat = 0;
            for (PendingDrum& pd : pendingDrums) {
                DynamicDrumMesh out;
                out.propIdx = pd.propIdx;
                out.basePos = pd.basePos;
                out.yaw = pd.yaw;
                for (int k = 0; k < kPropMaterials; ++k) {
                    std::vector<PropGpuVertex> gv;
                    gv.reserve(pd.dm.verts[k].size());
                    for (const PropVertex& v : pd.dm.verts[k]) {
                        const float* L = &allDrumL[dat++ * 4];
                        gv.push_back({v.pos.x, v.pos.y, v.pos.z, v.nrm.x, v.nrm.y, v.nrm.z, v.tan.x, v.tan.y, v.tan.z, v.tanSign, v.u, v.v, v.tint.x,
                                      v.tint.y, v.tint.z, v.paint, L[0] * v.ao, L[1] * v.ao, L[2] * v.ao, L[3], v.rust, v.ao});
                    }
                    if (gv.empty() || pd.dm.inds[k].empty()) continue;
                    D3D11_BUFFER_DESC bd{};
                    bd.ByteWidth = static_cast<UINT>(gv.size() * sizeof(PropGpuVertex));
                    bd.Usage = D3D11_USAGE_IMMUTABLE;
                    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                    D3D11_SUBRESOURCE_DATA sd{gv.data(), 0, 0};
                    device_->CreateBuffer(&bd, &sd, &out.meshes[k].vb);
                    bd.ByteWidth = static_cast<UINT>(pd.dm.inds[k].size() * sizeof(uint32_t));
                    bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
                    sd.pSysMem = pd.dm.inds[k].data();
                    device_->CreateBuffer(&bd, &sd, &out.meshes[k].ib);
                    out.meshes[k].indexCount = static_cast<uint32_t>(pd.dm.inds[k].size());
                }
                dynamicDrums_.push_back(out);
            }
        }
        double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        char msg[200];
        std::snprintf(msg, sizeof(msg), "Vectorpoint props: %zu props, %zu vertices, %zu triangles, built in %.2f s, lit in %.2f s\n", simMap.props.size(),
                      pm.vertexCount(), pm.triangleCount(), meshSecs, secs - meshSecs);
        OutputDebugStringA(msg);
    }
    adaptReset_ = true;
    temporalValid_ = false;
    settledShells_.clear();
    glassShards_.clear();
    settledShards_.clear();
    flashBlind_ = 0.0f;
    flashAfterimage_ = 0.0f;
    flashPrevBlind_ = 0.0f;
    flashCapturePending_ = false;
    flashTexValid_ = false;
    scopeMoveBlur_ = 0.0f;
    scopeSwayX_ = 0.0f;
    scopeSwayY_ = 0.0f;
    matchReplayOpen_ = false;
    matchReplayTime_ = 0.0f;
    pipReady_ = false;
}

// Bloom, eye adaptation, temporal reprojection (motion vectors + SSGI + SSR), and tone mapping into the back buffer.
void Renderer::postProcess(float dt) {
    if (msaaColor_) ctx_->ResolveSubresource(hdrTex_, 0, msaaColor_, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
    if (flashCapturePending_ && flashTex_ && hdrTex_) {
        ctx_->CopyResource(flashTex_, hdrTex_);
        flashCapturePending_ = false;
        flashTexValid_ = true;
    }
    nvgBlend_ += ((nvgOn_ ? 1.0f : 0.0f) - nvgBlend_) * (1.0f - std::exp(-std::min(dt, 0.05f) * 14.0f));
    ID3D11ShaderResourceView* nulls[8] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
    ctx_->IASetInputLayout(nullptr);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(vsFull_, nullptr, 0);
    ctx_->RSSetState(rs_);
    ctx_->PSSetSamplers(0, 1, &linearClamp_);
    ctx_->PSSetConstantBuffers(0, 1, &postCb_);
    float bf[4] = {0, 0, 0, 0};
    ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
    ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
    const bool isToonMap = !levelModel_.empty() && levelModel_[0].toon;
    const bool runRealism = !isToonMap && realismWorld_ && realismFx_;
    bool hasLevelPuddles = false;
    for (const ModelPart& mp : levelModel_)
        if (mp.puddleLevel > 0.01f) { hasLevelPuddles = true; break; }
    float ssrStr = (!isToonMap && aoReady_ && effectsQuality_ >= 2) ? (effectsQuality_ >= 3 ? 0.85f : 0.52f) : 0.0f;
    if (!isToonMap && aoReady_ && hasLevelPuddles && effectsQuality_ >= 1) ssrStr = std::max(ssrStr, 0.90f);
    if (!isToonMap && aoReady_ && weatherMode_ == 1 && effectsQuality_ >= 1) {
        ssrStr = 1.0f + (effectsQuality_ >= 3 ? 0.95f : (effectsQuality_ >= 2 ? 0.78f : 0.55f));
    }
    const bool runGi = runRealism && aoReady_ && psGi_ && psGiBlur_ && giCb_ && giRtv_[0] && giRtv_[1] && giSrv_[0] && giSrv_[1];
    const bool runSsr = (ssrStr > 0.05f) && aoReady_ && psSsr_ && psSsrTemporal_ && giCb_ && ssrRtv_ && ssrSrv_ && ssrHistRtv_[0] && ssrHistRtv_[1];
    const bool runTaa = runRealism && aoReady_ && psTaa_ && giCb_ && taaRtv_[0] && taaRtv_[1] && taaSrv_[0] && taaSrv_[1] &&
                        psMotion_ && motionRtv_ && motionSrv_ && depthHistRtv_[0] && depthHistRtv_[1];
    const bool runMotion = (runGi || runSsr || runTaa) && psMotion_ && motionRtv_ && motionSrv_ && depthHistRtv_[0] && depthHistRtv_[1];
    const float tanX = 1.0f / std::max(0.1f, unjitProj_.m[0][0]);
    const float tanY = 1.0f / std::max(0.1f, unjitProj_.m[1][1]);
    {
        D3D11_MAPPED_SUBRESOURCE ms;
        if (SUCCEEDED(ctx_->Map(postCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
            float* p = static_cast<float*>(ms.pData);
            bool fixedExp = fixedExposure_ > 0.0f || isToonMap;
            const float effFixedExp = fixedExposure_ > 0.0f ? fixedExposure_ : 0.90f;
            const float fw = std::max(1.0f, float(sceneW_)), fh = std::max(1.0f, float(sceneH_));
            const float bloomStr = (bloomQuality_ == 0 || isToonMap) ? 0.0f : (bloomQuality_ == 1 ? 0.034f : 0.048f);
            const float bloomThresh = bloomQuality_ == 2 ? 1.32f : 1.42f;
            static constexpr float kSharpBase[4] = {0.0f, 0.20f, 0.42f, 0.68f};
            const float scaleSharp = (sharpenLevel_ == 0 && bloomQuality_ == 0 && effectsQuality_ == 0)
                                         ? 0.0f
                                         : std::max(0.0f, 0.8f * (1.0f - sceneScale_));
            float sharpAmt = std::min(0.85f, kSharpBase[std::clamp(sharpenLevel_, 0, 3)] + scaleSharp);
            if (runTaa) sharpAmt = std::max(sharpAmt, 0.18f);
            // Project sun direction to screen UV for volumetric god rays (refined subtlety in Realism mode).
            Vec3 sunFar = camPos_ + sunDir_ * 200.0f;
            float sx = sunFar.x * unjitViewProj_.m[0][0] + sunFar.y * unjitViewProj_.m[1][0] + sunFar.z * unjitViewProj_.m[2][0] + unjitViewProj_.m[3][0];
            float sy = sunFar.x * unjitViewProj_.m[0][1] + sunFar.y * unjitViewProj_.m[1][1] + sunFar.z * unjitViewProj_.m[2][1] + unjitViewProj_.m[3][1];
            float sw = sunFar.x * unjitViewProj_.m[0][3] + sunFar.y * unjitViewProj_.m[1][3] + sunFar.z * unjitViewProj_.m[2][3] + unjitViewProj_.m[3][3];
            float sunU = 0.5f, sunV = 0.5f, godStr = 0.0f;
            if (!isToonMap && sw > 0.1f && bloomQuality_ >= 1 && lightingMood_ <= 1) {
                sunU = (sx / sw) * 0.5f + 0.5f;
                sunV = 0.5f - (sy / sw) * 0.5f;
                Vec3 camFwd{camWorld_.m[2][0], camWorld_.m[2][1], camWorld_.m[2][2]};
                float facing = clampf((dot(normalize(camFwd), sunDir_) - 0.15f) / 0.85f, 0.0f, 1.0f);
                float baseRay = (lightingMood_ == 1 ? (runRealism ? 0.26f : 0.48f) : (runRealism ? 0.18f : 0.28f)) *
                                (bloomQuality_ == 2 ? 1.0f : 0.65f);
                if (weatherMode_ == 1) baseRay *= 0.16f;
                else if (weatherMode_ == 2) baseRay *= 1.28f;
                godStr = baseRay * facing;
            }
            const float minExp = fixedExp ? effFixedExp : (lightingMood_ == 3 ? 0.65f : 0.35f);
            const float maxExp = fixedExp ? effFixedExp : (lightingMood_ == 3 ? 4.8f : 3.2f);
            const float vignetteStr = isToonMap ? 0.10f : (runRealism ? 0.16f : (bloomQuality_ == 2 ? 0.26f : 0.18f));
            const float postMode = (isToonMap && pencilActive_) ? 2.0f : (runRealism ? 1.0f : 0.0f);
            Vec3 spotPosV{}, spotDirV{0.0f, 0.0f, 1.0f};
            float spotBeamStr = 0.0f;
            const float spotCosOut = std::cos(24.5f * kPi / 180.0f);
            if (spotActive_ && !isToonMap && aoReady_ && effectsQuality_ >= 1) {
                spotPosV = {spotPos_.x * view_.m[0][0] + spotPos_.y * view_.m[1][0] + spotPos_.z * view_.m[2][0] + view_.m[3][0],
                            spotPos_.x * view_.m[0][1] + spotPos_.y * view_.m[1][1] + spotPos_.z * view_.m[2][1] + view_.m[3][1],
                            spotPos_.x * view_.m[0][2] + spotPos_.y * view_.m[1][2] + spotPos_.z * view_.m[2][2] + view_.m[3][2]};
                spotDirV = normalize(Vec3{spotDir_.x * view_.m[0][0] + spotDir_.y * view_.m[1][0] + spotDir_.z * view_.m[2][0],
                                          spotDir_.x * view_.m[0][1] + spotDir_.y * view_.m[1][1] + spotDir_.z * view_.m[2][1],
                                          spotDir_.x * view_.m[0][2] + spotDir_.y * view_.m[1][2] + spotDir_.z * view_.m[2][2]});
                float baseBeam = lightingMood_ == 3 ? 0.58f : (lightingMood_ == 2 ? 0.26f : 0.14f);
                if (weatherMode_ == 1) baseBeam *= 1.35f;
                else if (weatherMode_ == 2) baseBeam *= 1.60f;
                else if (weatherMode_ == 3) baseBeam *= 1.75f;
                spotBeamStr = baseBeam;
            }
            const float rainLens = (!isToonMap && weatherMode_ == 1 && effectsQuality_ >= 1) ? outdoorRainExposure_ : 0.0f;
            const float adsDof = (!isToonMap && !lensOn_ && runRealism && scopeBlend_ > 0.05f) ? (scopeBlend_ * 0.65f) : 0.0f;
            const float anamorphic = (!isToonMap && runRealism && bloomQuality_ >= 1) ? 0.22f : 0.0f;
            const float flashWhite = clampf((flashBlind_ - 0.55f) / 1.05f, 0.0f, 1.0f);
            const float flashGhost = clampf(flashAfterimage_, 0.0f, 1.0f);
            const float vals[48] = {bloomThresh, 0.5f, bloomStr, (adaptReset_ || fixedExp) ? 1000.0f : std::min(dt, 0.1f), // P0
                                    0.18f, minExp, maxExp, 8.0f,                                                           // P1
                                    vignetteStr, 1.6f, 3.0f, grainSeed_,                                                   // P2
                                    lensPx_[0] / fw, lensPx_[1] / fh, lensPx_[2] / fh, lensOn_ ? lensBlur_ : 0.0f,         // P3
                                    sharpAmt, postShock_, lowHpDesat_, postMode,                                           // P4
                                    sunU, sunV, godStr, runSsr ? ssrStr : 0.0f,                                            // P5
                                    tanX, tanY, unjitProj_.m[2][2], unjitProj_.m[3][2],                                    // P6
                                    nvgBlend_, static_cast<float>(lightingMood_), aoReady_ ? 1.0f : 0.0f, frameTime_,      // P7
                                    spotPosV.x, spotPosV.y, spotPosV.z, spotBeamStr,                                       // P8
                                    spotDirV.x, spotDirV.y, spotDirV.z, spotCosOut,                                        // P9
                                    rainLens, lightningFlash_, adsDof, anamorphic,                                         // P10
                                    flashWhite, flashGhost, (flashTexValid_ && flashSrv_) ? 1.0f : 0.0f,                   // P11.xyz
                                    (pipReady_ && pipSrv_) ? lensBlur_ : 0.0f};                                            // P11.w
            std::memcpy(p, vals, sizeof(vals));
            ctx_->Unmap(postCb_, 0);
            grainSeed_ = std::fmod(grainSeed_ + 0.6180339f, 1.0f);
        }
    }
    auto pass = [&](ID3D11RenderTargetView* rtv, int w, int h, ID3D11PixelShader* ps, std::initializer_list<ID3D11ShaderResourceView*> srvs) {
        ctx_->PSSetShaderResources(0, 8, nulls);
        ctx_->OMSetRenderTargets(1, &rtv, nullptr);
        D3D11_VIEWPORT vp{0, 0, float(w), float(h), 0, 1};
        ctx_->RSSetViewports(1, &vp);
        ID3D11ShaderResourceView* list[8] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
        int i = 0;
        for (auto* s : srvs) list[i++] = s;
        ctx_->PSSetShaderResources(0, 8, list);
        ctx_->PSSetShader(ps, nullptr, 0);
        ctx_->Draw(3, 0);
    };
    // Half-resolution Camera Motion Vectors + Temporal-Accumulated SSGI, Temporal SSR, and Full-Res Halton TAA.
    int tCur = temporalCur_;
    int tPrev = tCur ^ 1;
    bool ssrReady = false;
    bool taaReady = false;
    if (runGi || runSsr || runTaa) {
        // Reset history cleanly on camera teleport / respawn / map switch / menu return.
        if (adaptReset_ || lengthSq(camPos_ - prevCamPos_) > 30.0f) temporalValid_ = false;
        // Analytical orthonormal rigid inverse of view_ (zero matrix-inversion drift): invView * prevViewProj_ (unjittered!).
        Mat4 invView = Mat4::identity();
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) invView.m[r][c] = view_.m[c][r];
        for (int j = 0; j < 3; ++j) {
            invView.m[3][j] = -(view_.m[3][0] * view_.m[j][0] + view_.m[3][1] * view_.m[j][1] + view_.m[3][2] * view_.m[j][2]);
        }
        const Mat4 curViewToPrevClip = temporalValid_ ? (invView * prevViewProj_) : unjitProj_;
        const float phase1 = std::fmod(static_cast<float>(temporalFrame_) * 0.61803398875f, 1.0f);
        const float phase2 = std::fmod(static_cast<float>(temporalFrame_) * 0.75487766625f, 1.0f);
        const float rainWet = std::clamp(ssrStr - 1.0f, 0.0f, 1.0f);

        auto uploadGi = [&](float g1z, float g1w, float dimW = 0.0f, float dimH = 0.0f) {
            D3D11_MAPPED_SUBRESOURCE gms;
            if (FAILED(ctx_->Map(giCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &gms))) return;
            struct GiCbData {
                float g0[4];
                float g1[4];
                float g2[4];
                Mat4 curViewToPrevClip;
            };
            GiCbData gd{};
            gd.g0[0] = tanX; gd.g0[1] = tanY; gd.g0[2] = unjitProj_.m[2][2]; gd.g0[3] = unjitProj_.m[3][2];
            gd.g1[0] = dimW > 0.5f ? dimW : float(giW_); gd.g1[1] = dimH > 0.5f ? dimH : float(giH_); gd.g1[2] = g1z; gd.g1[3] = g1w;
            gd.g2[0] = ssrStr; gd.g2[1] = phase1; gd.g2[2] = rainWet; gd.g2[3] = phase2;
            gd.curViewToPrevClip = curViewToPrevClip;
            std::memcpy(gms.pData, &gd, sizeof(gd));
            ctx_->Unmap(giCb_, 0);
        };

        ctx_->PSSetConstantBuffers(0, 1, &giCb_);
        // 1) Camera Motion Vectors + Half-Res Linear Depth History (single MRT pass).
        if (runMotion) {
            uploadGi(0.0f, temporalValid_ ? 1.0f : 0.0f);
            ctx_->PSSetShaderResources(0, 6, nulls);
            ID3D11RenderTargetView* mrts[2] = {motionRtv_, depthHistRtv_[tCur]};
            ctx_->OMSetRenderTargets(2, mrts, nullptr);
            D3D11_VIEWPORT vp{0, 0, float(giW_), float(giH_), 0, 1};
            ctx_->RSSetViewports(1, &vp);
            ID3D11ShaderResourceView* msrvs[2] = {nullptr, aoDepthSrv_};
            ctx_->PSSetShaderResources(0, 2, msrvs);
            ctx_->PSSetShader(psMotion_, nullptr, 0);
            ctx_->Draw(3, 0);
            ID3D11RenderTargetView* nullRtvs[2] = {nullptr, nullptr};
            ctx_->OMSetRenderTargets(2, nullRtvs, nullptr);
        }
        // 2) Temporal-Accumulated Multi-Bounce SSGI + 2-Pass Cross-Bilateral Denoiser.
        if (runGi) {
            uploadGi(0.0f, temporalValid_ ? 1.0f : 0.0f);
            pass(giRtv_[0], giW_, giH_, psGi_, {hdrSrv_, aoDepthSrv_});
            ID3D11ShaderResourceView* giFilteredIn = giSrv_[0];
            if (runMotion && psGiTemporal_ && giHistRtv_[tCur] && giHistSrv_[tPrev]) {
                pass(giHistRtv_[tCur], giW_, giH_, psGiTemporal_, {giSrv_[0], aoDepthSrv_, giHistSrv_[tPrev], motionSrv_, depthHistSrv_[tPrev]});
                giFilteredIn = giHistSrv_[tCur];
            }
            uploadGi(1.0f, 0.0f);
            pass(giRtv_[1], giW_, giH_, psGiBlur_, {giFilteredIn, aoDepthSrv_});
            uploadGi(0.0f, 1.0f);
            pass(giRtv_[0], giW_, giH_, psGiBlur_, {giSrv_[1], aoDepthSrv_});
        }
        // 3) Dedicated Half-Res 16-Step Binary-Refined Temporal SSR.
        if (runSsr) {
            uploadGi(0.0f, (runMotion && temporalValid_) ? 1.0f : 0.0f);
            pass(ssrRtv_, giW_, giH_, psSsr_, {hdrSrv_, aoDepthSrv_});
            if (runMotion) {
                pass(ssrHistRtv_[tCur], giW_, giH_, psSsrTemporal_, {ssrSrv_, aoDepthSrv_, ssrHistSrv_[tPrev], motionSrv_, depthHistSrv_[tPrev]});
                ssrReady = true;
            }
        }
        // 4) Full-Res Halton-Jittered Temporal Anti-Aliasing (TAA) with YCoCg variance AABB clamping.
        if (runTaa) {
            uploadGi(0.0f, temporalValid_ ? 1.0f : 0.0f, float(sceneW_), float(sceneH_));
            pass(taaRtv_[tCur], sceneW_, sceneH_, psTaa_, {hdrSrv_, aoDepthSrv_, taaSrv_[tPrev], motionSrv_, depthHistSrv_[tPrev]});
            taaReady = true;
        }
        ctx_->PSSetConstantBuffers(0, 1, &postCb_);
        prevViewProj_ = unjitViewProj_;
        prevCamPos_ = camPos_;
        temporalValid_ = runMotion;
        temporalCur_ = tPrev;
        ++temporalFrame_;
    } else {
        temporalValid_ = false;
    }
    ID3D11ShaderResourceView* sceneHdr = taaReady ? taaSrv_[tCur] : hdrSrv_;
    // Average brightness -> exposure (adapting over time).
    pass(lumRtv_, 256, 256, psLum_, {sceneHdr});
    ctx_->PSSetShaderResources(0, 6, nulls);
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);
    ctx_->GenerateMips(lumSrv_);
    int next = adaptCur_ ^ 1;
    if (adaptReset_) {
        float zero[4] = {0, 0, 0, 0};
        ctx_->ClearRenderTargetView(adaptRtv_[adaptCur_], zero);
    }
    pass(adaptRtv_[next], 1, 1, psAdapt_, {lumSrv_, adaptSrv_[adaptCur_]});
    adaptCur_ = next;
    adaptReset_ = false;
    // Bloom: bright pass at half resolution, blur down a mip chain, then add it back up (skipped entirely on Low).
    if (bloomQuality_ > 0) {
        pass(bloomRtv_[0], bloomW_[0], bloomH_[0], psBright_, {sceneHdr, adaptSrv_[adaptCur_]});
        for (int i = 1; i < kBloomLevels; ++i) pass(bloomRtv_[i], bloomW_[i], bloomH_[i], psDown_, {bloomSrv_[i - 1]});
        ctx_->OMSetBlendState(bsAdd_, bf, 0xFFFFFFFF);
        for (int i = kBloomLevels - 2; i >= 0; --i) pass(bloomRtv_[i], bloomW_[i], bloomH_[i], psUp_, {bloomSrv_[i + 1]});
        ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
    }
    // Tone map + Temporal SSGI + Temporal SSR + TAA + ADS DOF + Anamorphic Glint + AgX Filmic + NVG + Flashbang Afterimage + PiP Scope.
    pass(backRtv_, width_, height_, psTone_,
         {sceneHdr, bloomSrv_[0], adaptSrv_[adaptCur_], aoReady_ ? aoDepthSrv_ : nullptr, runGi ? giSrv_[0] : nullptr,
          ssrReady ? ssrHistSrv_[tCur] : (runSsr ? ssrSrv_ : nullptr),
          (flashTexValid_ && flashSrv_) ? flashSrv_ : nullptr,
          (pipReady_ && pipSrv_) ? pipSrv_ : nullptr});
    ctx_->PSSetShaderResources(0, 8, nulls);
    pipReady_ = false;
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);
    ctx_->OMSetDepthStencilState(dssDefault_, 0);
    ctx_->PSSetSamplers(0, 1, &sampler_);
    ctx_->PSSetConstantBuffers(0, 1, &cb_);
    ctx_->VSSetShader(vs_, nullptr, 0);
    pencilActive_ = false;
    realismWorld_ = false;
}

void Renderer::renderScreenSpaceAo(const std::function<void()>& drawOpaque) {
    aoReady_ = false;
    ID3D11ShaderResourceView* nulls[2] = {nullptr, nullptr};
    ctx_->PSSetShaderResources(3, 1, nulls);
    if (!aoEnabled_ || !aoDsv_ || !aoRtv_[0] || !aoRtv_[1] || !psAo_ || !psAoBlur_ || !aoCb_ || !vsFull_) return;

    // 1. Depth of the opaque scene (single-sampled, no pixel shader), at half resolution.
    D3D11_VIEWPORT vp{0, 0, float(aoW_), float(aoH_), 0, 1};
    ctx_->OMSetRenderTargets(0, nullptr, aoDsv_);
    ctx_->ClearDepthStencilView(aoDsv_, D3D11_CLEAR_DEPTH, 1.0f, 0);
    ctx_->RSSetViewports(1, &vp);
    ctx_->RSSetState(rs_);
    ctx_->OMSetDepthStencilState(dssDefault_, 0);
    ctx_->IASetInputLayout(layout_);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(vs_, nullptr, 0);
    ctx_->PSSetShader(nullptr, nullptr, 0);
    bool savedShadow = useShadowMap_;
    useShadowMap_ = false;
    depthOnly_ = true;
    drawOpaque();
    depthOnly_ = false;
    alphaDraws_.clear();
    useShadowMap_ = savedShadow;
    profMark("aodepth");

    // 2. Occlusion + contact shadows, then a horizontal and a vertical depth-aware blur.
    Vec3 sv{sunDir_.x * view_.m[0][0] + sunDir_.y * view_.m[1][0] + sunDir_.z * view_.m[2][0],
            sunDir_.x * view_.m[0][1] + sunDir_.y * view_.m[1][1] + sunDir_.z * view_.m[2][1],
            sunDir_.x * view_.m[0][2] + sunDir_.y * view_.m[1][2] + sunDir_.z * view_.m[2][2]};
    sv = normalize(sv);
    float zf = proj_.m[3][2] / (1.0f - proj_.m[2][2]);
    auto upload = [&](float dirX, float dirY) {
        D3D11_MAPPED_SUBRESOURCE ms;
        if (FAILED(ctx_->Map(aoCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return;
        const bool ultraAo = ssaoQuality_ >= 2;
        const float vals[16] = {1.0f / proj_.m[0][0], 1.0f / proj_.m[1][1], proj_.m[2][2], proj_.m[3][2],
                                float(aoW_), float(aoH_), zf, ultraAo ? 0.68f : 0.55f,        // AO radius (m)
                                sv.x, sv.y, sv.z, ultraAo ? 1.15f : 1.0f,                     // sun (view space), AO intensity
                                ultraAo ? 0.55f : 0.42f, ultraAo ? 0.92f : 0.85f, dirX, dirY}; // contact length, strength, mode/blur dir
        std::memcpy(ms.pData, vals, sizeof(vals));
        ctx_->Unmap(aoCb_, 0);
    };
    ctx_->IASetInputLayout(nullptr);
    ctx_->VSSetShader(vsFull_, nullptr, 0);
    ctx_->PSSetConstantBuffers(0, 1, &aoCb_);
    ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
    float bf[4] = {0, 0, 0, 0};
    ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
    auto pass = [&](ID3D11RenderTargetView* rtv, ID3D11PixelShader* ps, ID3D11ShaderResourceView* input) {
        ctx_->PSSetShaderResources(0, 2, nulls);
        ctx_->OMSetRenderTargets(1, &rtv, nullptr);
        ID3D11ShaderResourceView* list[2] = {aoDepthSrv_, input};
        ctx_->PSSetShaderResources(0, 2, list);
        ctx_->PSSetShader(ps, nullptr, 0);
        ctx_->Draw(3, 0);
    };
    upload(ssaoQuality_ >= 2 ? 1.0f : 0.0f, 0.0f);
    pass(aoRtv_[0], psAo_, nullptr);
    upload(1.0f, 0.0f);
    pass(aoRtv_[1], psAoBlur_, aoSrv_[0]);
    upload(0.0f, 1.0f);
    pass(aoRtv_[0], psAoBlur_, aoSrv_[1]);

    ctx_->PSSetShaderResources(0, 2, nulls);
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);
    ctx_->OMSetDepthStencilState(dssDefault_, 0);
    ctx_->PSSetConstantBuffers(0, 1, &cb_);
    ctx_->IASetInputLayout(layout_);
    ctx_->VSSetShader(vs_, nullptr, 0);
    ctx_->PSSetShader(ps_, nullptr, 0);
    aoReady_ = true;
}

void Renderer::clearPropThumbs() {
    for (auto& kv : propThumbs_) safeRelease(kv.second.bmp);
    propThumbs_.clear();
}

void Renderer::clearAssetCache() {
    clearPropThumbs();
    for (auto& parts : propModelParts_) ModelLibrary::releaseLevelModel(parts);
    propModelParts_.clear();
    propModelTried_.clear();
}

ID2D1Bitmap* Renderer::propThumb(const std::string& key) {
    if (!d2dRt_ || !device_ || key.empty()) return nullptr;
    auto it = propThumbs_.find(key);
    if (it != propThumbs_.end()) return it->second.bmp;
    if (propThumbsLoadedThisFrame_ >= 6) return nullptr; // load lazily across frames so UI never hitches
    ++propThumbsLoadedThisFrame_;
    PropThumbCache& entry = propThumbs_[key];
    entry.tried = true;
    const std::string rel = "models\\props\\thumbs\\" + key + ".png";
    LoadedImage img;
    if (!loadImageFile(device_, rel, 192, 192, img) &&
        !loadImageFile(device_, "..\\" + rel, 192, 192, img)) {
        return nullptr;
    }
    if (img.srv) img.srv->Release();
    if (!img.thumb.empty() && img.tw > 0 && img.th > 0) {
        D2D1_BITMAP_PROPERTIES props =
            D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_R8G8B8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        // Premultiply alpha for crisp Direct2D compositing
        std::vector<uint8_t> pm = img.thumb;
        for (size_t i = 0; i + 3 < pm.size(); i += 4) {
            const uint32_t a = pm[i + 3];
            pm[i + 0] = static_cast<uint8_t>((pm[i + 0] * a + 127) / 255);
            pm[i + 1] = static_cast<uint8_t>((pm[i + 1] * a + 127) / 255);
            pm[i + 2] = static_cast<uint8_t>((pm[i + 2] * a + 127) / 255);
        }
        d2dRt_->CreateBitmap(D2D1::SizeU(img.tw, img.th), pm.data(), img.tw * 4, props, &entry.bmp);
    }
    return entry.bmp;
}

float Renderer::dynamicShadow(const Vec3& p) const {
    static const std::vector<PlayerHitbox> kNoPlayers;
    RayHit h = raycastWorld(getGameMap(), p, sunDir_, 160.0f, kNoPlayers, -1);
    return h.hit ? 0.0f : 1.0f;
}

} // namespace us
