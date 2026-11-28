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
};

float3 getSunTint() { return MoodSun.w > 0.001 ? MoodSun.rgb : DefaultSunTint; }
float getSunScale() { return MoodSun.w > 0.001 ? MoodSun.w : 1.0; }
float3 getFogColor() { return MoodSun.w > 0.001 ? MoodFog.rgb : DefaultFogColor; }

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

float sampleShadowCascade(float2 uv, float z, float2 texel, float radius, float uMin, float uMax, float2 svxy, int taps) {
    const float kGolden = 2.39996323;
    float baseAng = shadowIgn(svxy) * 6.2831853;
    float s = 0.0;
    float invTaps = 1.0 / (float)taps;
    [loop] for (int k = 0; k < taps; ++k) {
        float r = sqrt((k + 0.5) * invTaps) * radius;
        float a = k * kGolden + baseAng;
        float2 off = float2(cos(a), sin(a)) * r * texel;
        float2 su = float2(clamp(uv.x + off.x, uMin, uMax), saturate(uv.y + off.y));
        s += ShadowMap.SampleCmpLevelZero(ShadowSmp, su, z);
    }
    return s * invTaps;
}

float sampleSunShadow(float3 wpos, float3 n, float2 svxy) {
    if (LightMeta.y > 0.15) {
        // 2-cascade side-by-side shadow atlas (up to 8192x4096 on Ultra): left [0,0.5] near (22m), right [0.5,1] far (96m).
        // LightMeta.y encodes quality: 0.33 = Med (8-tap), 0.66 = High (12-tap), 1.0 = Ultra (16-tap).
        int taps = LightMeta.y > 0.85 ? 16 : (LightMeta.y > 0.50 ? 12 : 8);
        float nearRad = LightMeta.y > 0.85 ? 2.4 : 2.0;
        float farRad = LightMeta.y > 0.85 ? 2.1 : 1.75;
        float2 texel = LightMeta.zw;
        float4 lpN = mul(float4(wpos + n * 0.022, 1.0), LightViewProj);
        float edgeN = max(abs(lpN.x), abs(lpN.y));
        float shNear = 1.0;
        if (edgeN < 0.99 && lpN.z > 0.0 && lpN.z < 1.0) {
            float2 uvN = float2(lpN.x * 0.25 + 0.25, 0.5 - lpN.y * 0.5);
            shNear = sampleShadowCascade(uvN, lpN.z - 0.00018, texel, nearRad, 0.0005, 0.4995, svxy, taps);
            if (edgeN < 0.82) return shNear;
        }
        float4 lpF = mul(float4(wpos + n * 0.055, 1.0), LightViewProjFar);
        float shFar = 1.0;
        if (max(abs(lpF.x), abs(lpF.y)) < 0.99 && lpF.z > 0.0 && lpF.z < 1.0) {
            float2 uvF = float2(lpF.x * 0.25 + 0.75, 0.5 - lpF.y * 0.5);
            shFar = sampleShadowCascade(uvF, lpF.z - 0.00035, texel, farRad, 0.5005, 0.9995, svxy, taps);
        }
        if (edgeN < 0.99 && lpN.z > 0.0 && lpN.z < 1.0)
            return lerp(shNear, shFar, smoothstep(0.82, 0.98, edgeN));
        return shFar;
    }
    return 1.0;
}

float3 ambientCube(float3 n) {
    float3 n2 = n * n;
    return n2.x * (n.x >= 0.0 ? Amb[0].rgb : Amb[1].rgb) +
           n2.y * (n.y >= 0.0 ? Amb[2].rgb : Amb[3].rgb) +
           n2.z * (n.z >= 0.0 ? Amb[4].rgb : Amb[5].rgb);
}

float2 screenAo(float4 svpos) {
    if (Extra.w < 0.5) return float2(1.0, 1.0);
    float aw, ah;
    AoTex.GetDimensions(aw, ah);
    // Extra.w encodes AO target resolution: 2 = full-res (Ultra SSAO), 1 = half-res (High SSAO).
    float scale = Extra.w > 1.5 ? 1.0 : 0.5;
    return AoTex.SampleLevel(LmSmp, svpos.xy * scale / float2(aw, ah), 0).rg;
}

float3 applyFog(float3 c, float3 wpos) {
    float3 dv = wpos - CamPos.xyz;
    float d = length(dv);
    // Crisp foreground readability: gentle atmospheric depth starts cleanly beyond close combat ranges.
    float f = saturate((d - Fog.x) / max(1.0, Fog.y - Fog.x));
    float hAvg = max(0.0, 0.5 * (CamPos.y + wpos.y));
    float hMul = exp(-hAvg * 0.022);
    float fogAmt = (1.0 - exp(-f * 1.45 * hMul)) * 0.58;
    float3 viewDir = dv / max(d, 1e-4);
    float cosSun = saturate(dot(viewDir, SunDir.xyz));
    float sunAmt = pow(cosSun, 5.0) * 0.35 + pow(cosSun, 24.0) * 0.25;
    float3 baseFog = getFogColor();
    float3 fogCol = lerp(baseFog, getSunTint() * 1.02, saturate(sunAmt));
    return lerp(c, fogCol, fogAmt);
}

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
// Physically-motivated environment reflection: blends atmospheric sky/horizon/sun with local irradiance cube.
float3 sampleEnvSpec(float3 r, float rough) {
    float3 localAmb = ambientCube(r);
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
    if (MoodFog.w > 2.5) sky *= 0.22; // Night Ops: dark reflective night sky
    float3 envSharp = lerp(groundCol, sky, smoothstep(-0.08, 0.06, r.y));
    float3 envOutdoor = lerp(envSharp, localAmb, smoothstep(0.10, 0.78, rough));
    return lerp(localAmb * (0.75 + 0.35 * smoothstep(-0.1, 0.5, r.y)), envOutdoor, skyOpen);
}
float3 evalDynLights(float3 wpos, float3 n, float3 v, float3 diffCol, float3 f0, float rough) {
    float3 sum = float3(0, 0, 0);
    float ndv = max(dot(n, v), 1e-3);
    float a = max(rough * rough, 0.004);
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
        float3 F = fSchlick(f0, vdh);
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
                float spot = cone * cone * (3.0 - 2.0 * cone);
                float hotspot = pow(cone, 4.0) * 1.4 + 0.45 * spot;
                float win = saturate(1.0 - dr2 * dr2);
                float att = (win * win) / (1.0 + d2 * 0.22);
                float3 rad = SpotCol.rgb * (att * hotspot);
                float3 h = normalize(l + v);
                float ndh = saturate(dot(n, h));
                float vdh = saturate(dot(v, h));
                float3 F = fSchlick(f0, vdh);
                float3 kD = (1.0 - F) * diffCol;
                sum += rad * (kD + F * dGgx(ndh, a) * visSmith(ndl, ndv, a) * PI) * ndl;
            }
        }
    }
    return sum;
}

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
    float shadow = i.col.a * Fog.w * ss.y;
    if (SunDir.w > 0.5) shadow *= sampleSunShadow(i.wpos, n, i.pos.xy);
    float3 sun = getSunTint() * (Extra.z * getSunScale());
    float3 amb = ambientCube(n) * Mtl.w * ss.x;
    float3 lit = base * (amb * ao + sun * ndl * shadow);

    float3 h = normalize(l + v);
    float fres = pow(1.0 - saturate(dot(n, v)), 5.0);
    float specTerm = pow(saturate(dot(n, h)), Mtl.y) * (Mtl.y + 8.0) / 25.0;
    lit += sun * specTerm * Mtl.x * ndl * shadow;
    float3 r = reflect(-v, n);
    float approxRough = saturate(1.0 - sqrt(Mtl.y / 64.0) * 0.7);
    lit += sampleEnvSpec(r, approxRough) * Mtl.x * (0.25 + 0.75 * fres) * 0.5 * ao * ss.x;
    lit += amb * Mtl.z * fres * ao * 0.6;
    lit += evalDynLights(i.wpos, n, v, base, float3(0.04, 0.04, 0.04), approxRough) * ao;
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
float3 skyAt(float3 d, float time) {
    float3 s = normalize(SunDir.xyz);
    float y = d.y;
    float mood = MoodFog.w;
    float3 zen = float3(0.07, 0.22, 0.72);
    float3 hor = float3(0.70, 0.77, 0.85);
    float3 sunCol = float3(1.0, 0.90, 0.74);
    float discBoost = 45.0;
    if (mood > 0.5 && mood < 1.5) { // Golden Hour
        zen = float3(0.11, 0.16, 0.42);
        hor = float3(0.95, 0.56, 0.34);
        sunCol = float3(1.35, 0.68, 0.32);
        discBoost = 55.0;
    } else if (mood >= 1.5 && mood < 2.5) { // Overcast
        zen = float3(0.28, 0.34, 0.42);
        hor = float3(0.56, 0.61, 0.67);
        sunCol = float3(0.82, 0.86, 0.92);
        discBoost = 8.0;
    } else if (mood >= 2.5) { // Night Ops (starry sky + silver moon)
        zen = float3(0.008, 0.015, 0.042);
        hor = float3(0.045, 0.065, 0.125);
        sunCol = float3(0.68, 0.80, 1.15);
        discBoost = 16.0;
    }
    float3 col = lerp(hor, zen, pow(saturate(y), 0.5));
    float cosS = dot(d, s);
    float haze = exp(-max(y, 0.0) * 9.0);
    col += sunCol * (0.30 * pow(saturate(cosS), 6.0) + 0.9 * pow(saturate(cosS), 48.0)) * (0.5 + 0.5 * haze) * (mood >= 2.5 ? 0.35 : 1.0);
    col = lerp(col, hor * 1.05 + sunCol * 0.04, haze * 0.35);
    if (y < 0.0) col = lerp(col, mood >= 2.5 ? float3(0.02, 0.025, 0.04) : float3(0.58, 0.55, 0.50), saturate(-y * 4.0));
    // Stars in Night Ops sky above horizon.
    if (mood >= 2.5 && y > 0.04) {
        float2 stUv = floor(d.xz / (y + 0.15) * 140.0);
        float st = hash12(stUv);
        if (st > 0.994) col += float3(0.75, 0.82, 1.0) * ((st - 0.994) * 260.0 * smoothstep(0.04, 0.25, y));
    }
    // Sun / moon disc (HDR, so it blooms), darker toward its rim.
    float ang = acos(clamp(cosS, -1.0, 1.0));
    const float R = mood >= 2.5 ? 0.016 : 0.0105;
    float x = ang / R;
    if (x < 1.0) col += sunCol * discBoost * (0.45 + 0.55 * sqrt(saturate(1.0 - x * x))) * smoothstep(1.0, 0.94, x);
    // Clouds on a flat layer overhead, lit from the sun/moon side with a bright rim where they are thin.
    if (y > 0.0) {
        float2 uv = d.xz / (y + 0.12) * 0.9 + float2(time * 0.010, time * 0.004);
        float n = fbm(uv);
        n += (fbm(uv * 4.0 + 7.3) - 0.5) * 0.25 * smoothstep(Mtl.y - 0.1, Mtl.y + 0.2, n); // ragged edges
        float dens = smoothstep(Mtl.y, Mtl.y + 0.09, n);
        if (dens > 0.001) {
            float n2 = fbm(uv + s.xz * 0.12);
            float lightT = saturate(0.55 + (n - n2) * 6.0); // the side facing the sun is bright
            float3 cDark = mood >= 2.5 ? float3(0.025, 0.032, 0.055) : (mood > 0.5 && mood < 1.5 ? float3(0.32, 0.22, 0.26) : float3(0.46, 0.52, 0.62));
            float3 cLit  = mood >= 2.5 ? float3(0.11, 0.14, 0.22)    : (mood > 0.5 && mood < 1.5 ? float3(1.25, 0.78, 0.48) : float3(1.15, 1.10, 1.02));
            float3 cc = lerp(cDark, cLit, lightT);
            float core = saturate((n - Mtl.y) * 3.0);
            cc *= 1.0 - 0.35 * core * core; // thick cores are darker underneath
            cc += sunCol * pow(saturate(cosS), 5.0) * (mood >= 2.5 ? 0.18 : 0.68) * (1.0 - dens);
            col = lerp(col, cc, dens * smoothstep(0.0, 0.18, y) * 0.97);
        }
        // High-altitude wispy cirrus streaks for extra atmospheric sky depth.
        float2 cirrusUv = d.xz / (y + 0.28) * float2(0.45, 1.35) + float2(time * 0.004, -time * 0.002);
        float cirrus = smoothstep(0.56, 0.84, fbm(cirrusUv)) * smoothstep(0.04, 0.30, y);
        float3 cirrusCol = mood >= 2.5 ? float3(0.08, 0.10, 0.16)
                         : (mood > 0.5 && mood < 1.5 ? float3(1.18, 0.76, 0.54) : float3(0.95, 0.97, 1.02));
        col = lerp(col, cirrusCol, cirrus * 0.24);
    }
    return col;
}
float4 PSSky(PSIn i) : SV_TARGET {
    float3 d = normalize(i.wpos - CamPos.xyz);
    return float4(skyAt(d, Mtl.x) * Extra.y, 1.0);
}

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
    float3 v = normalize(CamPos.xyz - i.wpos);
    float3 l = SunDir.xyz;
    float ndl = saturate(dot(n, l));
    if (pbr) ndl *= saturate(dot(ng, l) * 4.0); // bumps on a face turned away from the sun stay in its shadow
    float2 ss = screenAo(i.pos);
    float shadow = lm.a * ss.y;
    if (SunDir.w > 0.5) shadow = min(shadow, sampleSunShadow(i.wpos, ng, i.pos.xy) * ss.y);
    float3 sun = getSunTint() * (Extra.z * getSunScale());
    float3 ind = lm.rgb * ss.x;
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
    float3 diffCol = albedo * (1.0 - metal);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metal);
    float3 h = normalize(l + v);
    float ndv = max(dot(n, v), 1e-3);
    float ndh = saturate(dot(n, h));
    float vdh = saturate(dot(v, h));
    float3 F = fSchlick(f0, vdh);
    float3 lit = diffCol * (ind * Mtl.w + sun * (1.0 - F) * ndl * shadow * sunAo);
    if (pbr) {
        float a = max(rEff * rEff, 0.0025);
        lit += sun * F * dGgx(ndh, a) * visSmith(ndl, ndv, a) * PI * ndl * shadow * aoTex;
        float2 ab = envBrdf(rEff, ndv);
        float3 r = reflect(-v, n);
        float3 env = lerp(ind, sampleEnvSpec(r, rEff), metal > 0.1 ? 0.85 : 0.45);
        lit += env * (f0 * ab.x + ab.y) * aoTex * ss.x;
    } else {
        float a = max(rEff * rEff, 0.04);
        lit += sun * F * dGgx(ndh, a) * visSmith(ndl, ndv, a) * PI * Mtl.x * 2.5 * ndl * shadow;
        float fres = pow(1.0 - ndv, 5.0);
        lit += ind * Mtl.x * (0.2 + 0.8 * fres) * 0.35;
    }
    lit += evalDynLights(i.wpos, n, v, diffCol, f0, rEff) * aoTex;
    lit += albedo * Extra.x;
    return float4(applyFog(lit, i.wpos), alpha);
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
    float rEff = roughAA(rough, ng);
    float3 v = normalize(CamPos.xyz - i.wpos);
    float3 l = SunDir.xyz;
    float ndl = saturate(dot(n, l)) * saturate(dot(ng, l) * 4.0 + 0.25);
    float2 ss = screenAo(i.pos);
    float shadow = i.light.a * ss.y;
    if (SunDir.w > 0.5) shadow = min(shadow, sampleSunShadow(i.wpos, ng, i.pos.xy) * ss.y);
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
    float3 lit = diffCol * (ind * Mtl.w + sun * (1.0 - F) * ndl * shadow * sunAo);
    lit += sun * F * dGgx(ndh, a) * visSmith(ndl, ndv, a) * PI * ndl * shadow * aoTex;
    float2 ab = envBrdf(rEff, ndv);
    float3 r = reflect(-v, n);
    float3 env = lerp(ind, sampleEnvSpec(r, rEff), drum ? 0.65 : 0.35);
    lit += env * (f0 * ab.x + ab.y) * aoTex * ss.x;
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
    ss = lerp(float2(1.0, 1.0), ss, float2(0.3, 0.5));
    float shadow = Fog.w * ss.y;
    if (SunDir.w > 0.5) shadow *= sampleSunShadow(i.wpos, ng, i.pos.xy);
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
        f0 = float3(0.028, 0.028, 0.028);
        float3 nR = normalize(lerp(n, ng, 0.70)), nG = normalize(lerp(n, ng, 0.40)), nB = normalize(lerp(n, ng, 0.25));
        float3 nl = float3(dot(nR, l), dot(nG, l), dot(nB, l));
        const float3 wrapW = float3(0.22, 0.15, 0.11);
        float3 wd = saturate((nl + wrapW) / (1.0 + wrapW));
        float3 sh3 = pow(saturate(shadow), float3(0.86, 0.96, 1.0));
        float3 ambD = ambientCube(normalize(lerp(n, ng, 0.5))) * Mtl.w;
        lit = diffCol * (sun * wd * sh3 + ambD * occl);
        float a1 = max(a, 0.09), a2 = max(a * 0.42, 0.03);
        float3 F = fSchlick(f0, vdh);
        float specD = 0.80 * dGgx(ndh, a1) * visSmith(ndl, ndv, a1) + 0.20 * dGgx(ndh, a2) * visSmith(ndl, ndv, a2);
        lit += sun * F * specD * PI * ndl * shadow * ao;
        float2 ab = envBrdf(rough, ndv);
        lit += sampleEnvSpec(r, rough) * Mtl.w * (f0 * ab.x + ab.y) * occl;
    } else if (kind == 1) {
        // Photorealistic woven tactical cloth: softened fold normal, wrap diffuse, Charlie microfiber grazing sheen,
        // and suppressed mirror specular so uniforms look like smooth real fabric instead of shiny plastic or hard clay.
        float3 nSoft = normalize(lerp(n, ng, 0.26 * clothMask));
        float ndlSoft = saturate(dot(nSoft, l));
        float wd = lerp(ndl, saturate((dot(nSoft, l) + 0.32) / 1.32), clothMask);
        float clothOccl = lerp(occl, lerp(1.0, max(ao, 0.32), 0.72) * ss.x, clothMask);
        float3 F = fSchlick(f0, vdh);
        lit = diffCol * (sun * (1.0 - F * (1.0 - clothMask)) * wd * shadow + ambientCube(nSoft) * Mtl.w * clothOccl);
        float sinH = sqrt(saturate(1.0 - ndh * ndh));
        const float invR = 1.0 / 0.55;
        float dC = (2.0 + invR) * pow(sinH, invR) / (2.0 * PI);
        float vN = 1.0 / (4.0 * (ndlSoft + ndv - ndlSoft * ndv) + 1e-4);
        float3 sheen = lerp(float3(0.07, 0.07, 0.07), sqrt(max(base, 1e-4)) * 0.82 + 0.10, 0.65) * ChTune.w * clothMask;
        float aC = lerp(a, max(a, 0.42), clothMask);
        float specMask = lerp(1.0, 0.18, clothMask);
        lit += sun * (sheen * dC * vN * 0.78 + F * dGgx(ndh, aC) * visSmith(ndl, ndv, aC) * specMask) * PI * ndlSoft * shadow * ao;
        float2 ab = envBrdf(lerp(rough, max(rough, 0.78), clothMask), ndv);
        float3 envC = lerp(sampleEnvSpec(r, rough), ambientCube(nSoft), clothMask);
        float grazeFuzz = pow(1.0 - ndv, 3.2);
        lit += envC * Mtl.w * ((f0 * ab.x + ab.y) * lerp(1.0, 0.28, clothMask) + sheen * 0.42 * grazeFuzz) * clothOccl;
    } else if (kind == 3) {
        float3 tg = tbn[1];
        tg = normalize(tg - n * dot(tg, n) + 1e-5);
        float3 t1 = normalize(tg + n * 0.12), t2 = normalize(tg - n * 0.10);
        float th1 = dot(t1, h), th2 = dot(t2, h);
        float s1 = pow(sqrt(saturate(1.0 - th1 * th1)), 90.0), s2 = pow(sqrt(saturate(1.0 - th2 * th2)), 24.0);
        float wd = saturate(0.35 + 0.65 * dot(n, l));
        lit = diffCol * (sun * wd * shadow + ambientCube(n) * Mtl.w * occl);
        float edge = smoothstep(-0.1, 0.3, dot(ng, l));
        lit += sun * (0.10 * s1 + 0.16 * s2 * sqrt(base)) * edge * shadow * ao;
        lit += sampleEnvSpec(r, 0.45) * Mtl.w * 0.04 * occl;
    } else {
        // Hard surfaces (robots, armor, metal props) and eyes: GGX + atmospheric specular IBL + smooth composite clearcoat.
        float3 F = fSchlick(f0, vdh);
        lit = diffCol * (sun * (1.0 - F) * ndl * shadow + ambientCube(n) * Mtl.w * occl);
        lit += sun * F * dGgx(ndh, a) * visSmith(ndl, ndv, a) * PI * ndl * shadow * ao;
        float2 ab = envBrdf(rough, ndv);
        lit += sampleEnvSpec(r, rough) * Mtl.w * (f0 * ab.x + ab.y) * occl * (kind == 4 ? 1.8 : 1.0);
        // Glossy non-metal plating (e.g. Patrol Bot's composite shell) gets a subtle protective clear coat.
        float glossCoat = (kind == 0) ? (1.0 - metal) * smoothstep(0.45, 0.18, rough) * 0.45 : 0.0;
        if (glossCoat > 0.01) {
            float fc = 0.04 + 0.96 * pow(1.0 - ndv, 5.0);
            lit += (sun * fc * dGgx(ndh, 0.012) * visSmith(ndl, ndv, 0.012) * PI * ndl * shadow +
                    sampleEnvSpec(r, 0.10) * Mtl.w * fc * occl) * glossCoat;
        }
    }
    lit += evalDynLights(i.wpos, n, v, diffCol, f0, rough) * ao;
    lit += base * Extra.x; // glowing parts (charging station panels, robot optics)
    return float4(applyFog(lit, i.wpos), alpha);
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
    if (bw.x > 0.002) c += bw.x * WrapTex.Sample(Smp, ps * k + o);
    if (bw.y > 0.002) c += bw.y * WrapTex.Sample(Smp, pt * k + o);
    if (bw.z > 0.002) c += bw.z * WrapTex.Sample(Smp, pe * k + o);
    return c;
}

float4 PSWeapon(PSIn i) : SV_TARGET {
    lensClip(i.pos.xy);
    float4 t = float4(1, 1, 1, 1);
    if (Fog.z > 0.5) t = Tex.Sample(Smp, i.uv);
    float3 s = saturate(t.rgb * Color.rgb);
    float alpha = Color.a * t.a;
    if (Surf.w > 0.0) clip(alpha - Surf.w);

    float3 v = normalize(CamPos.xyz - i.wpos);
    float3 ng = normalize(i.nrm);
    if (dot(ng, v) < 0.0) ng = -ng;
    float3 nt = float3(0.0, 0.0, 1.0);
    if (abs(ChMat.y) > 0.5) {
        nt = NormalTex.Sample(Smp, i.uv).xyz * 2.0 - 1.0;
        nt.y *= -ChMat.y;
        nt.xy *= ChTune.z;
        nt = normalize(nt);
    }
    float3x3 tbn = cotangentFrame(ng, i.wpos, i.uv);
    float3 n = normalize(mul(nt, tbn));
    float ao = 1.0, rough = ChTune.x, metal = ChTune.y;
    if (ChMat.z > 0.5) {
        float3 orm = RaoTex.Sample(Smp, i.uv).rgb;
        ao = orm.r;
        rough = orm.g;
        metal = orm.b;
    }

    float3 base = toLinear(s);
    float coat = 0.0;
    if (SkinMode.x > 0.5) {
        float lum = dot(s, float3(0.299, 0.587, 0.114));
        float mx = max(s.r, max(s.g, s.b)), mn = min(s.r, min(s.g, s.b));
        float paint = smoothstep(0.14, 0.22, mx > 0.06 ? (mx - mn) / mx : 0.0);
        float ref = max(lerp(Surf.y, Surf.z, paint), 0.02);
        float hi = max(0.42, ref * 2.6);
        float body = 1.0 - smoothstep(hi, hi + 0.18, lum); // bright steel and white markings keep their own look
        // Keep weapon normal/crevice shading and baked AO crisp through painted skins and vinyl wraps.
        float detail = clamp(pow(max(lum, 1e-3) / ref, 0.55), 0.45, 1.08) * lerp(0.72, 1.0, ao);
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
    float occl = lerp(1.0, ao, 0.85) * ss.x;
    float3 l = SunDir.xyz;
    float3 sun = getSunTint() * (Extra.z * getSunScale());
    // A normal-mapped bump can face the sun while the real surface under it faces away: no light leaks round the back.
    float back = smoothstep(-0.10, 0.12, dot(ng, l));
    float3 h = normalize(l + v);
    float ndl = saturate(dot(n, l)) * back;
    float ndv = max(dot(n, v), 1e-3);
    float ndh = saturate(dot(n, h));
    float vdh = saturate(dot(v, h));
    float reflOn = saturate(WrapC.y);
    float a = max(rough * rough, 0.002);
    float effMetal = metal * reflOn;
    float3 diffCol = base * (1.0 - effMetal);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), base, effMetal);
    float3 F = fSchlick(f0, vdh) * reflOn;
    float3 amb = ambientCube(n) * Mtl.w;
    float3 lit = diffCol * (sun * (1.0 - F) * ndl * shadow + amb * occl);
    if (reflOn > 0.001) {
        lit += sun * F * dGgx(ndh, a) * visSmith(ndl, ndv, a) * PI * ndl * shadow * lerp(1.0, ao, 0.65) * 0.72;
        float3 r = reflect(-v, n);
        float2 ab = envBrdf(rough, ndv);
        float3 env = lerp(sampleEnvSpec(r, rough), metalEnv(r), metal * (1.0 - rough) * 0.30);
        lit += env * Mtl.w * (f0 * ab.x + ab.y) * occl * reflOn * 0.42;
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
    }
    lit += evalDynLights(i.wpos, n, v, diffCol, f0 * reflOn, lerp(1.0, rough, reflOn)) * lerp(1.0, ao, 0.6);
    lit += amb * Mtl.z * pow(1.0 - ndv, 5.0) * occl * 0.15 * reflOn;
    return float4(applyFog(lit, i.wpos), alpha);
}
)" R"(
// ---- Level models (tools/mapbuild.cpp): their textures hold the lighting baked into the model, so the colour is the
// texture brought into the scene's range (Mtl.w), lamps and signs glowing above it (Extra.x), with the screen-space
// occlusion grounding the players and objects standing in it.
float4 PSBaked(PSIn i) : SV_TARGET {
    float4 t = Tex.Sample(Smp, i.uv);
    float a = t.a * Color.a;
    if (Surf.w > 0.0) clip(a - Surf.w);
    float3 c = toLinear(saturate(t.rgb * Color.rgb)) * Mtl.w * (1.0 + Extra.x);
    float2 ss = screenAo(i.pos);
    c *= lerp(1.0, ss.x * lerp(1.0, ss.y, 0.5), 0.85);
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
    float4 P4; // x sharpening, y shock chromatic aberration, z low-HP/suppression desat, w unused
    float4 P5; // x sunScreenU, y sunScreenV, z volumetric god-ray strength, w SSR reflection strength
    float4 P6; // x tanHalfFovX, y tanHalfFovY, z projM22, w projM32 (depth reconstruction for SSR)
    float4 P7; // x NVG blend (0..1), y moodId, z depthAvailable (0 or 1), w time
};
Texture2D Src : register(t0);
Texture2D Src2 : register(t1);
Texture2D Src3 : register(t2);
Texture2D<float> SceneDepth : register(t3);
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
float postIgn(float2 p) { return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715)))); }
float postLinZ(float d) { return P6.w / max(d - P6.z, 1e-5); }
float3 postViewPos(float2 uv, float z) {
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    return float3(ndc.x * P6.x * z, ndc.y * P6.y * z, z);
}
float4 PSTonemap(VO i) : SV_TARGET {
    float exposure = Src3.Sample(Lin, float2(0.5, 0.5)).r;
    float2 ts;
    Src.GetDimensions(ts.x, ts.y);
    float2 px = 1.0 / ts;
    float3 c0 = Src.Sample(Lin, i.uv).rgb;
    if (P4.y > 0.001) {
        // Impact / explosion shock: subtle radial chromatic aberration at screen edges.
        float2 off = (i.uv - 0.5) * (0.009 * P4.y);
        c0.r = Src.Sample(Lin, i.uv + off).r;
        c0.b = Src.Sample(Lin, i.uv - off).b;
    }
    // Screen-Space Reflections (SSR) on High/Ultra: fast 12-step view-space march for wet/horizontal/grazing surfaces.
    if (P5.w > 0.05 && P7.z > 0.5) {
        float dRaw = SceneDepth.SampleLevel(Lin, i.uv, 0);
        if (dRaw > 0.001 && dRaw < 0.9985) {
            float z0 = postLinZ(dRaw);
            if (z0 > 0.45 && z0 < 48.0) {
                float2 dts;
                SceneDepth.GetDimensions(dts.x, dts.y);
                float2 dpx = 1.0 / max(dts, float2(1.0, 1.0));
                float3 P = postViewPos(i.uv, z0);
                float3 Pr = postViewPos(i.uv + float2(dpx.x, 0), postLinZ(SceneDepth.SampleLevel(Lin, i.uv + float2(dpx.x, 0), 0)));
                float3 Pd = postViewPos(i.uv + float2(0, dpx.y), postLinZ(SceneDepth.SampleLevel(Lin, i.uv + float2(0, dpx.y), 0)));
                float3 N = normalize(cross(Pr - P, Pd - P));
                if (dot(N, P) > 0.0) N = -N;
                float3 V = normalize(-P);
                float ndv = saturate(dot(N, V));
                float fres = pow(1.0 - ndv, 4.0);
                // Restrict subtle SSR primarily to horizontal/ground surfaces so matte walls and characters stay grounded.
                float horizMask = saturate(N.y * 2.4 - 0.65);
                float glossyMask = saturate(fres * 1.15) * horizMask * smoothstep(42.0, 10.0, z0);
                if (glossyMask > 0.03) {
                    float3 R = reflect(-V, N);
                    if (R.z > -0.25) {
                        float jitter = postIgn(i.pos.xy);
                        float stepLen = lerp(0.28, 0.85, saturate(z0 / 28.0));
                        float3 hitCol = float3(0, 0, 0);
                        float hitW = 0.0;
                        [loop] for (int st = 1; st <= 12; ++st) {
                            float3 Q = P + R * (stepLen * (st - 0.5 + jitter));
                            if (Q.z < 0.1) break;
                            float2 qUv = float2(Q.x / (Q.z * P6.x) * 0.5 + 0.5, 0.5 - Q.y / (Q.z * P6.y) * 0.5);
                            if (qUv.x < 0.01 || qUv.x > 0.99 || qUv.y < 0.01 || qUv.y > 0.99) break;
                            float sz = postLinZ(SceneDepth.SampleLevel(Lin, qUv, 0));
                            float dz = Q.z - sz;
                            if (dz > 0.03 && dz < stepLen * 1.65 + 0.12) {
                                float edgeFade = saturate(min(min(qUv.x, 1.0 - qUv.x), min(qUv.y, 1.0 - qUv.y)) * 8.0);
                                hitCol = Src.SampleLevel(Lin, qUv, 0).rgb;
                                hitW = edgeFade * (1.0 - (float)st / 14.0);
                                break;
                            }
                        }
                        c0 += hitCol * (hitW * glossyMask * P5.w * 0.14);
                    }
                }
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
            c0 += rayCol * (rays * (1.0 / 8.5) * radialFall * radialFall * P5.z);
        }
    }
    if (P4.x > 0.001) {
        // Contrast-Adaptive Sharpening (CAS-style): clamps sharpening against local min/max to prevent edge halos.
        float3 n0 = Src.Sample(Lin, i.uv + float2(px.x, 0)).rgb;
        float3 n1 = Src.Sample(Lin, i.uv - float2(px.x, 0)).rgb;
        float3 n2 = Src.Sample(Lin, i.uv + float2(0, px.y)).rgb;
        float3 n3 = Src.Sample(Lin, i.uv - float2(0, px.y)).rgb;
        float3 mn = min(c0, min(min(n0, n1), min(n2, n3)));
        float3 mx = max(c0, max(max(n0, n1), max(n2, n3)));
        float3 nb = (n0 + n1 + n2 + n3) * 0.25;
        float3 amp = saturate(min(mn, max(0.0, 2.0 - mx)) / max(mx, 1e-4));
        c0 = max(c0 + (c0 - nb) * (P4.x * (0.45 + 0.55 * sqrt(amp))), 0.0);
    }
    // Through the ACOG the eye focuses through the scope: what lies outside its eyepiece - the housing and the world
    // round it - goes soft and darker.
    if (P3.w > 0.001) {
        float rr = length((i.uv - P3.xy) * ts) / ts.y;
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
    }
    float3 c = c0 * exposure;
    if (P0.z > 0.0005) c += Src2.Sample(Lin, i.uv).rgb * P0.z;
    // Filmic curve on luminance blended with per-channel ACES so highlights roll off naturally without plastic over-saturation.
    float L = max(luma(c), 1e-5);
    float3 hue = c * (aces(float3(L, L, L)).r / L);
    c = lerp(aces(c), saturate(hue), 0.38);
    float2 d = i.uv - 0.5;
    c *= 1.0 - P2.x * dot(d, d) * 1.6;
    // Grade: subtle shadow toe contrast, warmer highlights, cooler shadows, and low-HP/suppression peripheral desaturation.
    float lg = luma(c);
    c *= lerp(float3(0.965, 0.99, 1.045), float3(1.035, 1.005, 0.96), smoothstep(0.10, 0.72, lg));
    float sat = lerp(1.02, 0.42, saturate(P4.z * smoothstep(0.12, 0.65, length(d))));
    c = saturate(lerp(float3(lg, lg, lg), c, sat));
    // Tactical Night Vision Goggles (NVG): phosphor-green light amplification, subtle scanlines, and goggle edge mask.
    if (P7.x > 0.005) {
        float ampLum = saturate(pow(max(luma(c0 * exposure * 4.4 + Src2.Sample(Lin, i.uv).rgb * 0.45), 1e-4), 0.62));
        float scan = 0.94 + 0.06 * sin(i.uv.y * ts.y * 1.45 + P7.w * 20.0);
        float tube = 1.0 - smoothstep(0.42, 0.68, length(float2(d.x * 1.15, d.y * 1.05)));
        float3 nvgCol = float3(0.16, 1.0, 0.28) * (ampLum * scan * (0.18 + 0.82 * tube)) + float3(0.01, 0.05, 0.015) * tube;
        c = lerp(c, saturate(nvgCol), P7.x);
    }
    c = pow(max(c, 1e-6), 1.05); // grounded filmic shadow toe for natural contrast
    float3 outc = lerp(c * 12.92, 1.055 * pow(max(c, 1e-6), 1.0 / 2.4) - 0.055, step(0.0031308, c));
    // Fine animated film grain: breaks up banding in smooth gradients (stronger phosphor noise in NVG).
    float2 gp = i.uv * ts + frac(P2.w * 13.37) * 251.0;
    float3 g3 = frac(float3(gp.xyx) * 0.1031);
    g3 += dot(g3, g3.yzx + 33.33);
    float grain = frac((g3.x + g3.y) * g3.z) - 0.5;
    outc += grain * (0.010 + 0.012 * (1.0 - lg) + 0.035 * P7.x);
    return float4(outc, 1.0);
}
)";

// Particles & lit surface decals: directional-lit volumetric smoke with depth fade, plus normal/gloss-lit decals.
static const char* kParticleSrc = R"(
cbuffer PartCb : register(b0) {
    row_major float4x4 ViewProj;
    float4 Depth;  // x m22, y m32 (linearise depth prepass), z soft particles on, w sun intensity
    float4 SunDir; // xyz sun direction, w 0
    float4 AmbTop; // rgb sky/top ambient, w 0
    float4 AmbBot; // rgb ground/bottom ambient, w 0
    float4 CamPos; // xyz world camera position, w 0
    float4 DynPos; // xyz brightest nearby light (muzzle/explosion/fire/flashlight), w = 1/range
    float4 DynCol; // rgb HDR light color for volumetric smoke scattering
};
Texture2D Atlas : register(t0);
Texture2D<float> SceneDepth : register(t1);
SamplerState Smp : register(s0);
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
    float sceneZ = Depth.y / (d - Depth.x);
    return saturate((sceneZ - i.vz) / i.soft);
}
float4 PSPart(VO i) : SV_TARGET {
    float4 t = Atlas.Sample(Smp, i.uv);
    float3 base = pow(max(t.rgb, 0.0), 2.2) * i.col.rgb;
    float3 n = normalize(i.nrm);
    float3 l = normalize(SunDir.xyz);
    float3 v = normalize(CamPos.xyz - i.wpos);
    float3 sunCol = float3(1.12, 1.02, 0.86) * Depth.w;
    float3 amb = lerp(AmbBot.rgb, AmbTop.rgb, n.y * 0.5 + 0.5);
    float3 lin;
    if (i.soft < 0.0) {
        // Lit surface decal: direct sun diffuse + hemisphere ambient + wet glossy blood/metallic specular.
        float gloss = saturate(-i.soft - 0.01);
        float ndl = saturate(dot(n, l));
        float3 diff = base * (amb * 0.85 + sunCol * ndl * 0.72);
        float3 h = normalize(l + v);
        float ndh = saturate(dot(n, h));
        float fres = 0.04 + 0.96 * pow(1.0 - saturate(dot(n, v)), 5.0);
        float specPow = lerp(14.0, 140.0, gloss);
        float3 spec = (sunCol * pow(ndh, specPow) * (0.30 + 2.4 * gloss) * ndl + amb * fres * (0.55 + 0.45 * gloss)) * gloss;
        lin = diff + spec;
    } else {
        // Volumetric smoke / dust / mist: directional sun half-Lambert + forward scatter + nearby muzzle/fire/flashlight glow!
        float ndl = dot(n, l) * 0.5 + 0.5;
        float fwdScatter = pow(saturate(dot(-v, l)), 5.0) * 0.35;
        float3 dynGlow = float3(0, 0, 0);
        if (DynPos.w > 1e-4) {
            float3 dL = DynPos.xyz - i.wpos;
            float d2 = dot(dL, dL);
            float dr2 = d2 * DynPos.w * DynPos.w;
            if (dr2 < 1.0) {
                float win = saturate(1.0 - dr2 * dr2);
                dynGlow = DynCol.rgb * ((win * win) / (1.0 + d2 * 0.35)) * 0.55;
            }
        }
        float3 light = amb * 0.65 + sunCol * (0.28 + 0.52 * ndl + fwdScatter) + dynGlow;
        lin = base * lerp(float3(1, 1, 1), light, 0.76);
    }
    float3 dv = i.wpos - CamPos.xyz;
    float d = length(dv);
    float f = saturate((d - 45.0) / 195.0);
    float hMul = exp(-max(0.0, 0.5 * (CamPos.y + i.wpos.y)) * 0.018);
    float fogAmt = (1.0 - exp(-f * 1.35 * hMul)) * 0.62;
    float sunAmt = pow(saturate(dot(dv / max(d, 1e-4), l)), 6.0);
    float3 fogCol = lerp(float3(0.55, 0.65, 0.80), float3(1.12, 1.02, 0.86) * 0.95, sunAmt * 0.35);
    lin = lerp(lin, fogCol, fogAmt);
    return float4(lin, t.a * i.col.a * softFade(i));
}
float4 PSPartAdd(VO i) : SV_TARGET {
    float4 t = Atlas.Sample(Smp, i.uv);
    float a = t.a * i.col.a * softFade(i);
    return float4(pow(max(t.rgb, 0.0), 2.2) * i.col.rgb * a, 0.0);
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
    safeRelease(shadowSrv_);
    safeRelease(shadowDsv_);
    safeRelease(shadowTex_);
    shadowMapReady_ = false;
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
    lightingMood_ = std::clamp(s.lightingMood, 0, 3);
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
    return true;
}

void Renderer::releasePostTargets() {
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
    }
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
    make(17.0f, DWRITE_FONT_WEIGHT_NORMAL, &tfSmall_);
    make(21.0f, DWRITE_FONT_WEIGHT_NORMAL, &tfBody_);
    make(26.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, &tfMed_);
    make(38.0f, DWRITE_FONT_WEIGHT_BOLD, &tfLarge_);
    make(54.0f, DWRITE_FONT_WEIGHT_BOLD, &tfHuge_);
    make(96.0f, DWRITE_FONT_WEIGHT_BOLD, &tfTitle_);
}

void Renderer::releaseTextFormats() {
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
    for (Mesh* m : {&world_, &cube_, &sphere_, &sky_, &rbox_, &cyl_, &backdropQuad_, &cables_, &props_[0], &props_[1], &props_[2]}) {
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
    for (auto** p : {&psBright_, &psDown_, &psUp_, &psLum_, &psAdapt_, &psTone_, &psAo_, &psAoBlur_, &psSky_, &psPart_, &psPartAdd_}) safeRelease(*p);
    safeRelease(vsPart_);
    safeRelease(layoutPart_);
    safeRelease(partVb_);
    partVbCap_ = 0;
    safeRelease(partCb_);
    safeRelease(particleAtlas_);
    safeRelease(aoCb_);
    safeRelease(vsFull_);
    safeRelease(shadowSrv_);
    safeRelease(shadowDsv_);
    safeRelease(shadowTex_);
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
    const size_t partlen = std::strlen(kParticleSrc);

    // Compile or load all 23 shaders in parallel (D3DCompile is thread-safe; D3D11 device creation follows on main thread).
    enum Sh {
        ShVSMain, ShPSMain, ShVSSkin, ShPSChar, ShPSWeapon, ShPSBaked, ShPSSky,
        ShVSWorld, ShPSWorld, ShVSProp, ShPSProp,
        ShVSFull, ShPSBright, ShPSDown, ShPSUp, ShPSLum, ShPSAdapt, ShPSTonemap,
        ShPSAo, ShPSAoBlur,
        ShVSPart, ShPSPart, ShPSPartAdd
    };
    std::vector<ShaderJob> jobs = {
        {kShaderSrc, len, "us_shader", "VSMain", "vs_4_0"},
        {kShaderSrc, len, "us_shader", "PSMain", "ps_4_0"},
        {kShaderSrc, len, "us_shader", "VSSkin", "vs_4_0"},
        {kShaderSrc, len, "us_shader", "PSChar", "ps_4_0"},
        {kShaderSrc, len, "us_shader", "PSWeapon", "ps_4_0"},
        {kShaderSrc, len, "us_shader", "PSBaked", "ps_4_0"},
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
        dlbd.ByteWidth = sizeof(Mat4) + sizeof(float) * 4 * (1 + kMaxDynLights * 2 + 5);
        device_->CreateBuffer(&dlbd, nullptr, &lightCb_);
        if (makePS(ShPSWeapon, &psWeapon_)) {
            makePS(ShPSBaked, &psBaked_);
        } else {
            OutputDebugStringA("Vectorpoint: weapon skin shader failed to compile, guns keep their own finish\n");
        }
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
        D3D11_BUFFER_DESC ab0{};
        ab0.ByteWidth = 64;
        ab0.Usage = D3D11_USAGE_DYNAMIC;
        ab0.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ab0.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        device_->CreateBuffer(&ab0, nullptr, &aoCb_);
        D3D11_BUFFER_DESC pb{};
        pb.ByteWidth = 128;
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
}

// Bloom, eye adaptation and tone mapping from the HDR scene into the back buffer (the HUD is drawn after).
void Renderer::postProcess(float dt) {
    if (msaaColor_) ctx_->ResolveSubresource(hdrTex_, 0, msaaColor_, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
    nvgBlend_ += ((nvgOn_ ? 1.0f : 0.0f) - nvgBlend_) * (1.0f - std::exp(-std::min(dt, 0.05f) * 14.0f));
    ID3D11ShaderResourceView* nulls[4] = {nullptr, nullptr, nullptr, nullptr};
    ctx_->IASetInputLayout(nullptr);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(vsFull_, nullptr, 0);
    ctx_->RSSetState(rs_);
    ctx_->PSSetSamplers(0, 1, &linearClamp_);
    ctx_->PSSetConstantBuffers(0, 1, &postCb_);
    float bf[4] = {0, 0, 0, 0};
    ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
    ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
    {
        D3D11_MAPPED_SUBRESOURCE ms;
        if (SUCCEEDED(ctx_->Map(postCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
            float* p = static_cast<float*>(ms.pData);
            bool fixedExp = fixedExposure_ > 0.0f;
            const float fw = std::max(1.0f, float(sceneW_)), fh = std::max(1.0f, float(sceneH_));
            const float bloomStr = bloomQuality_ == 0 ? 0.0f : (bloomQuality_ == 1 ? 0.038f : 0.056f);
            const float bloomThresh = bloomQuality_ == 2 ? 1.28f : 1.38f;
            static constexpr float kSharpBase[4] = {0.0f, 0.20f, 0.42f, 0.68f};
            const float scaleSharp = (sharpenLevel_ == 0 && bloomQuality_ == 0 && effectsQuality_ == 0)
                                         ? 0.0f
                                         : std::max(0.0f, 0.8f * (1.0f - sceneScale_));
            const float sharpAmt = std::min(0.85f, kSharpBase[std::clamp(sharpenLevel_, 0, 3)] + scaleSharp);
            // Project sun direction to screen UV for volumetric god rays.
            Vec3 sunFar = camPos_ + sunDir_ * 200.0f;
            float sx = sunFar.x * viewProj_.m[0][0] + sunFar.y * viewProj_.m[1][0] + sunFar.z * viewProj_.m[2][0] + viewProj_.m[3][0];
            float sy = sunFar.x * viewProj_.m[0][1] + sunFar.y * viewProj_.m[1][1] + sunFar.z * viewProj_.m[2][1] + viewProj_.m[3][1];
            float sw = sunFar.x * viewProj_.m[0][3] + sunFar.y * viewProj_.m[1][3] + sunFar.z * viewProj_.m[2][3] + viewProj_.m[3][3];
            float sunU = 0.5f, sunV = 0.5f, godStr = 0.0f;
            if (sw > 0.1f && bloomQuality_ >= 1 && lightingMood_ <= 1) {
                sunU = (sx / sw) * 0.5f + 0.5f;
                sunV = 0.5f - (sy / sw) * 0.5f;
                Vec3 camFwd{camWorld_.m[2][0], camWorld_.m[2][1], camWorld_.m[2][2]};
                float facing = clampf((dot(normalize(camFwd), sunDir_) - 0.15f) / 0.85f, 0.0f, 1.0f);
                float baseRay = (lightingMood_ == 1 ? 0.48f : 0.28f) * (bloomQuality_ == 2 ? 1.0f : 0.65f);
                godStr = baseRay * facing;
            }
            const float ssrStr = (aoReady_ && effectsQuality_ >= 2) ? (effectsQuality_ >= 3 ? 0.85f : 0.52f) : 0.0f;
            const float tanX = 1.0f / std::max(0.1f, proj_.m[0][0]);
            const float tanY = 1.0f / std::max(0.1f, proj_.m[1][1]);
            const float minExp = fixedExp ? fixedExposure_ : (lightingMood_ == 3 ? 0.65f : 0.35f);
            const float maxExp = fixedExp ? fixedExposure_ : (lightingMood_ == 3 ? 4.8f : 3.2f);
            const float vals[32] = {bloomThresh, 0.5f, bloomStr, (adaptReset_ || fixedExp) ? 1000.0f : std::min(dt, 0.1f), // P0
                                    0.18f, minExp, maxExp, 8.0f,                                                           // P1
                                    bloomQuality_ == 2 ? 0.26f : 0.18f, 1.6f, 3.0f, grainSeed_,                            // P2
                                    lensPx_[0] / fw, lensPx_[1] / fh, lensPx_[2] / fh, lensOn_ ? lensBlur_ : 0.0f,         // P3
                                    sharpAmt, postShock_, lowHpDesat_, 0.0f,                                               // P4
                                    sunU, sunV, godStr, ssrStr,                                                            // P5
                                    tanX, tanY, proj_.m[2][2], proj_.m[3][2],                                              // P6
                                    nvgBlend_, static_cast<float>(lightingMood_), aoReady_ ? 1.0f : 0.0f, frameTime_};     // P7
            std::memcpy(p, vals, sizeof(vals));
            ctx_->Unmap(postCb_, 0);
            grainSeed_ = std::fmod(grainSeed_ + 0.6180339f, 1.0f);
        }
    }
    auto pass = [&](ID3D11RenderTargetView* rtv, int w, int h, ID3D11PixelShader* ps, std::initializer_list<ID3D11ShaderResourceView*> srvs) {
        ctx_->PSSetShaderResources(0, 4, nulls);
        ctx_->OMSetRenderTargets(1, &rtv, nullptr);
        D3D11_VIEWPORT vp{0, 0, float(w), float(h), 0, 1};
        ctx_->RSSetViewports(1, &vp);
        ID3D11ShaderResourceView* list[4] = {nullptr, nullptr, nullptr, nullptr};
        int i = 0;
        for (auto* s : srvs) list[i++] = s;
        ctx_->PSSetShaderResources(0, 4, list);
        ctx_->PSSetShader(ps, nullptr, 0);
        ctx_->Draw(3, 0);
    };
    // Average brightness -> exposure (adapting over time).
    pass(lumRtv_, 256, 256, psLum_, {hdrSrv_});
    ctx_->PSSetShaderResources(0, 4, nulls);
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
        pass(bloomRtv_[0], bloomW_[0], bloomH_[0], psBright_, {hdrSrv_, adaptSrv_[adaptCur_]});
        for (int i = 1; i < kBloomLevels; ++i) pass(bloomRtv_[i], bloomW_[i], bloomH_[i], psDown_, {bloomSrv_[i - 1]});
        ctx_->OMSetBlendState(bsAdd_, bf, 0xFFFFFFFF);
        for (int i = kBloomLevels - 2; i >= 0; --i) pass(bloomRtv_[i], bloomW_[i], bloomH_[i], psUp_, {bloomSrv_[i + 1]});
        ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
    }
    // Tone map + SSR + Volumetric Sun Shafts + NVG into the back buffer.
    pass(backRtv_, width_, height_, psTone_, {hdrSrv_, bloomSrv_[0], adaptSrv_[adaptCur_], aoReady_ ? aoDepthSrv_ : nullptr});
    ctx_->PSSetShaderResources(0, 4, nulls);
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);
    ctx_->OMSetDepthStencilState(dssDefault_, 0);
    ctx_->PSSetSamplers(0, 1, &sampler_);
    ctx_->PSSetConstantBuffers(0, 1, &cb_);
    ctx_->VSSetShader(vs_, nullptr, 0);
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
