// MinGW-w64 only declares the Vista+ APIs (GetTickCount64) when _WIN32_WINNT >= 0x0600.
// tools/native/build_plugin.ps1 already passes -D_WIN32_WINNT=0x0601; keep standalone
// g++ syntax checks (g++ -fsyntax-only -std=c++17 -fpermissive -Wall) identical to the build.
#if defined(__MINGW32__) && !defined(_WIN32_WINNT)
#define _WIN32_WINNT 0x0601
#endif

#include "yamato_renderer.h"
#include "config.h"
#include "engine_types.h"
#include "yamato_combat.h"
#include "yamato_hud_dmc5.h"
#include "yamato_style_ui.h"
#include "yamato_progression.h"
#include "yamato_upgrade_ui.h"
#include "yamato_jce_vfx.h"
#include "yamato_portal_vfx.h"

#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

constexpr float PI_F  = 3.1415926535f;
constexpr float TAU_F = 6.2831853071f;

struct Vertex2D {
    float x, y;
    float r, g, b, a;
};

struct Vertex3D {
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
};

struct ColorVertex3D {
    float px, py, pz;
    float r, g, b, a;
};

struct TexVertex3D {
    float px, py, pz;
    float u, v;
    float r, g, b, a;
};

enum VfxTexSlot : int {
    VFX_CRYSTAL_0001     = 0,  // 8x2 razor crystal shard needles (RGB + A)
    VFX_SMOKE_0002       = 1,  // 8x8 swirling void-rift smoke flipbook (A)
    VFX_PL0300_FRACTAL   = 2,  // Boss Vergil dual-channel fractal turbulence (RG noise)
    VFX_VECTOR_DIST      = 3,  // Capcom radial distortion vector field (RG dir, A torus mask)
    VFX_LIGHT_RING_0009  = 4,  // Capcom razor-sharp tapered 270-deg slash ring (A)
    VFX_LIGHT_LENS_0042  = 5,  // Capcom swept curved multi-streak slash crescent (A)
    VFX_LIGHT_LENS_0025  = 6,  // Capcom dual-arc rainbow prism dispersion halo (RGB + A)
    VFX_LIGHT_GLINT_0005 = 7,  // Capcom jagged radial starburst flare (A)
    VFX_LIGHT_LENS_0002  = 8,  // Capcom 360-deg radial rainbow diffraction comb ring (RGB + A)
    VFX_CRYSTAL_0000     = 9,  // 8x4 faceted crystal/glass confetti chips (RGB + A)
    VFX_GLASS_0000       = 10, // Capcom radial & spiderweb glass fracture crack map (RGB + A)
    VFX_ELECTRICAL_0001  = 11, // 8x8 crackling lightning arc flipbook (RGB + A)
    VFX_GLASS_DEBRIS_ALB = 12, // Capcom 3D fractured glass shard albedo (RGBA)
    VFX_LOCKON_NOISE     = 13, // Capcom UI/MasterMaterial/tex/Noise_ALP seamless cloud/vein noise
    // Slots 14..21 are the DMC5 original UI / DT atlases (see YfxUiSlot in yamato_hud_dmc5.h):
    // 14 = Red Orb, 15 = Purple Orb, 16..21 = DT gauge layers. Slots 22..24 are the legacy JCE
    // textures (VFX_JCE_* below), slot 25 is the Blue Orb (YFX_UI_BLUE_ORB), and slots 26..28
    // are the DMC5 Stylish Rank UI atlases (words, 3D frame, liquid-flame fill). They are loaded
    // into the dynamic g_vfxAllSRVs table and reached through YfxTextureTable; g_vfxTexSRV[]
    // keeps the legacy alias table and now covers slots 0..28 as well.
    VFX_TEX_COUNT        = 29
};
// JCE tail slots stay on their legacy indices (22..24) so a pre-Blue-Orb 25-slot .bin resolves
// them 100% identically; the Blue Orb is appended at slot 25 (absent in that old .bin).
constexpr int VFX_JCE_WATER_CAUSTICS = 22; // YFX1 slot 22: tex_capcom_water_caustics_0000_ALPG
constexpr int VFX_JCE_MAGIC_CIRCLE   = 23; // YFX1 slot 23: tex_03_magic_001_0001_ALPG
constexpr int VFX_JCE_GLASS_NRM      = 24; // YFX1 slot 24: mesh_capcom_debris_glass00_00_01_NRM
constexpr int VFX_BASE_TEX_COUNT = 10;
constexpr int MAX_DEBRIS_MESHES  = 8;

struct alignas(16) BladeCBData {
    float worldRow0[4];
    float worldRow1[4];
    float worldRow2[4];
    float worldRow3[4];
    float viewProj[16];
    float camPosAndAlpha[4]; // xyz = camPos, w = alpha
    float tintAndGlow[4];    // rgb = tint, w = glow
    float fxParams0[4];      // x = timeSec, y = passMode (0=body, 1=outer bloom halo), z = hasSceneDepth, w = rtvIsSrgb
    float screenParams[4];   // x = 1/W, y = 1/H, z = bladeSeed, w = hullExpand (m)
};

struct alignas(16) World3DCBData {
    float viewProj[16];
};

struct alignas(16) JcSphereCBData {
    float viewProj[16];
    float centerRadius[4]; // xyz = world center, w = current radius
    float camPosTime[4];   // xyz = camPos, w = animTime u (0..1)
    float camRight[4];     // xyz = camRight, w = seed
    float camUp[4];        // xyz = camUp, w = tier (0=JC, 1=JJC12, 2=JJC3, 3=Void)
    float params0[4];      // x = refractStr, y = chromaSpread, z = darkCoreWeight, w = implosionFactor
    float params1[4];      // x = rimGlowWeight, y = singularityRimGleam, z = emeraldTint, w = alphaFade
    float params2[4];      // x = crackAlpha, y = microPrismShift, z = maxVoidCap, w = earlyVolGlowWeight
    float screenSize[4];   // x = 1/W, y = 1/H, z = W/H, w = rtvIsSrgb
};

struct alignas(16) GlassShardCBData {
    float worldMtx[16];
    float viewProj[16];
    float camPosAlpha[4]; // xyz = camPos, w = alpha
    float tintParams[4];  // rgb = edge tint, w = refractionStrength
    float screenSize[4];  // x = 1/W, y = 1/H, z = W/H, w = rtvIsSrgb
};

struct alignas(16) Tex3DCBData {
    float viewProj[16];
    float modeParams[4];   // x = mode (0..6), y = rtvIsSrgb, z = auxParam, w = unused
};

struct alignas(16) LockOnRingCBData {
    float rectNdc[4];      // x = centerNdcX, y = centerNdcY, z = halfW_ndc, w = halfH_ndc
    float params0[4];      // x = hpRatio (0..1), y = radius (0.35..0.44), z = noiseMul (1..8), w = alpha (0..1)
    float params1[4];      // x = timeSec, y = hitPulse (0..1), z = rtvIsSrgb (0/1), w = hasNoiseTex (0/1)
    float params2[4];      // x = invQuadPx (1/quadPx for AA), y = hueShift, z = bloomGain, w = unused
};

constexpr size_t MAX_2D_VERTS   = 32768;
constexpr size_t MAX_3D_LINE_V  = 98304;
constexpr size_t MAX_TEX3D_V    = 49152;

const char* const kShader2DSrc = R"(
struct VS_IN {
    float2 pos : POSITION;
    float4 col : COLOR0;
};
struct PS_IN {
    float4 pos : SV_POSITION;
    float4 col : COLOR0;
};
PS_IN VS_2D(VS_IN i) {
    PS_IN o;
    o.pos = float4(i.pos.x, i.pos.y, 0.0f, 1.0f);
    o.col = i.col;
    return o;
}
float4 PS_2D(PS_IN i) : SV_TARGET {
    return i.col;
}
)";

// DMC5 Authentic Procedural Lock-On Ring (UI/Mesh/ui1008/Enemy_HP_Target.mdf2 + Enemy_HP_Target_V2.mmtr)
// Renders virtual 3D hemisphere distance shells + dual-layer polar Noise_ALP scroll +
// clockwise tapered double-needle crescent depletion + tip flare + DL1 post-FX outer cyan bloom.
const char* const kShaderLockOnRingSrc = R"(
cbuffer CBLockOnRing : register(b0) {
    float4 uRectNdc; // x=cx, y=cy, z=halfW, w=halfH (NDC)
    float4 uParams0; // x=hpRatio, y=radius, z=noiseMul, w=alpha
    float4 uParams1; // x=timeSec, y=hitPulse, z=rtvIsSrgb, w=hasNoiseTex
    float4 uParams2; // x=invQuadPx, y=hueShift, z=bloomGain, w=unused
};
struct PS_IN {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};
PS_IN VS_LockOnRing(uint id : SV_VertexID) {
    static const float2 kUV[6] = {
        float2(0.0f, 0.0f), float2(1.0f, 0.0f), float2(1.0f, 1.0f),
        float2(0.0f, 0.0f), float2(1.0f, 1.0f), float2(0.0f, 1.0f)
    };
    float2 uv = kUV[id];
    PS_IN o;
    float ndcX = uRectNdc.x + (uv.x * 2.0f - 1.0f) * uRectNdc.z;
    float ndcY = uRectNdc.y + (1.0f - uv.y * 2.0f) * uRectNdc.w;
    o.pos = float4(ndcX, ndcY, 0.0f, 1.0f);
    o.uv  = uv;
    return o;
}
Texture2D texNoise : register(t0);
SamplerState sampWrap : register(s0);

float SmoothStepAny(float e0, float e1, float x) {
    float d = e1 - e0;
    float safeD = (abs(d) < 1e-5f) ? ((d >= 0.0f) ? 1e-5f : -1e-5f) : d;
    float t = saturate((x - e0) / safeD);
    return t * t * (3.0f - 2.0f * t);
}

float3 HsvToRgb(float3 hsv) {
    float3 k = frac(hsv.xxx + float3(0.0f, 0.6666667f, 0.3333333f));
    float3 p = saturate(abs(k * 2.0f - 1.0f) * 3.0f - 1.0f);
    return lerp(float3(1.0f, 1.0f, 1.0f), p, hsv.y) * hsv.z;
}

float Hash21(float2 p) {
    p = frac(p * float2(123.34f, 456.21f));
    p += dot(p, p + 45.32f);
    return frac(p.x * p.y);
}

float ValueNoise2D(float2 p) {
    float2 i = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0f - 2.0f * f);
    float a = Hash21(i);
    float b = Hash21(i + float2(1.0f, 0.0f));
    float c = Hash21(i + float2(0.0f, 1.0f));
    float d = Hash21(i + float2(1.0f, 1.0f));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

float FallbackRidgedNoise(float2 uv) {
    float2 p = uv * 6.0f;
    float n0 = 1.0f - abs(ValueNoise2D(p) * 2.0f - 1.0f);
    float n1 = 1.0f - abs(ValueNoise2D(p * 2.03f + 3.17f) * 2.0f - 1.0f);
    return saturate((n0 * 0.65f + n1 * 0.35f) * 0.68f);
}

float4 PS_LockOnRing(PS_IN i) : SV_TARGET {
    float2 p  = i.uv - 0.5f;
    float  r2 = dot(p, p);
    float  r  = sqrt(r2);
    float2 pSafe = (r2 < 1e-8f) ? float2(0.0f, -1e-4f) : p;

    // 1. Exact Capcom clockwise angular emptyMask (0=remaining HP arc, 1=depleted gap)
    float hp = saturate(uParams0.x);
    float ang   = atan2(pSafe.x, pSafe.y) + 3.14159265f;
    float angCW = 1.0f - ang * 0.15915494f;
    float taper  = 0.15f;
    float startO = -0.27f;
    float endO   = lerp(-0.71f, 0.355f, hp);

    float tS = frac(angCW + startO) - 0.5f;
    float mS = SmoothStepAny(0.51f - taper, 0.51f, abs(tS) * 2.0f);
    float tE = frac(angCW + endO) - 0.5f;
    float mE = SmoothStepAny(0.50f - taper, 0.50f, abs(tE) * 2.0f);
    float arcM  = (endO >= startO) ? min(mS, mE) : max(mS, mE);
    float seamA = 1.0f - frac(angCW + taper * 0.5f);
    float emptyMask = saturate(step(hp - taper, seamA) * arcM);
    if (hp <= 0.002f) emptyMask = 1.0f;

    // 2. Dual-layer polar scrolling noise on virtual hemisphere (Noise_ALP.tex)
    float R = uParams0.y;
    float noiseMul = uParams0.z;
    float zHemi = clamp(sqrt(max(R * R - r2, 0.0f)), 1e-4f, 1.0f);
    float angN  = atan2(2.0f * pSafe.x, 2.0f * pSafe.y) * 0.15915494f + 0.5f;
    float tMs   = uParams1.x * 1000.0f;
    float t1    = frac(tMs / -28615.95312f);
    float t2    = frac(tMs / -28660.0f);
    float t3    = frac(tMs / -12615.95312f);

    float2 uvN1 = float2(zHemi * 1.57f + t3 + 0.5f, angN + t2);
    float2 uvN2 = float2(zHemi * 1.54f + t2,        angN * 2.0f + t1);
    float n1 = 0.0f, n2 = 0.0f;
    if (uParams1.w > 0.5f) {
        n1 = texNoise.SampleLevel(sampWrap, uvN1, 0.0f).r;
        n2 = texNoise.SampleLevel(sampWrap, uvN2, 0.0f).r;
    } else {
        n1 = FallbackRidgedNoise(uvN1);
        n2 = FallbackRidgedNoise(uvN2);
    }
    float nSum = n1 + n2;

    // 3. Virtual 3D hemisphere distance shells (razor outer edge + soft inward vapor + crescent taper)
    float R_eff   = (R - 0.01f) + nSum * 0.01f;
    float pxW     = max(0.0025f, 1.35f * uParams2.x);
    float insideS = SmoothStepAny(R_eff + pxW, R_eff - pxW * 0.45f, r);
    float zRaw    = sqrt(max(R_eff * R_eff - r2, 0.0f));
    float zClamp  = clamp(zRaw, 1e-4f, 1.0f);

    float nAmpIn  = (1.0f - emptyMask) * 0.10f * noiseMul;
    float nAmpOut = -0.03f * noiseMul;
    float3 imDir  = float3(0.0f, -0.01f, 0.5f);

    float dIn  = length(float3(p, zClamp + nSum * nAmpIn)  - imDir);
    float dOut = length(float3(p, zRaw   + nSum * nAmpOut) - imDir);

    float posA = lerp(0.47f, 0.49f, hp) + nSum * nAmpIn;
    float smA  = lerp(0.20f, 0.18f, hp) + nSum * nAmpIn;
    float mA   = SmoothStepAny(posA - smA, posA + smA, dIn);

    float posBBase = lerp(0.40f, 0.45f, hp);
    float posB     = lerp(posBBase, 0.70f, emptyMask) + nSum * nAmpIn;
    float smB      = 0.11f + nSum * nAmpIn;
    float mB       = SmoothStepAny(posB - smB, posB + smB, dIn);
    float mIn      = min(mA, mB);

    float posOut = 0.57f + nSum * nAmpOut;
    float smOut  = -0.08f - nSum * nAmpOut;
    float mOut   = insideS * SmoothStepAny(posOut - smOut, posOut + smOut, dOut);

    float shape = min(mIn, mOut);

    // 4. Capcom HSV ice-cyan palette + tapered tip flare + DL1 post-FX outer cyan bloom
    float tInOut   = pow(max(SmoothStepAny(0.25f, 0.65f, mIn), 1e-6f), 2.2f);
    float tN       = SmoothStepAny(0.12f, 0.68f, nSum);
    float hueShift = uParams2.y;

    float3 colIn  = HsvToRgb(float3(0.50f + hueShift + tN * 0.05f, 0.80f + tN * 0.20f, 1.0f + tN));
    float3 colOut = HsvToRgb(float3(0.50f + hueShift + tN * 0.01f, 0.70f + tN * 0.25f, 2.0f + tN));
    float3 col    = lerp(colIn, colOut, tInOut);

    float tipGlow = abs(frac(emptyMask + 0.5f) - 0.5f) * 2.0f;
    float3 colTip = HsvToRgb(float3(0.43f + hueShift + tN * 0.10f, 0.50f + tN * 0.50f, 1.0f + tN * 0.50f)) * 2.6f;
    col = lerp(col, colTip, tipGlow);

    float hitP    = saturate(uParams1.y);
    float rimBand = exp(-pow((r - R_eff) / 0.0085f, 2.0f)) * SmoothStepAny(0.08f, 0.52f, shape);

    // Tight arc-following outer cyan bloom (hugs needle tips cleanly + quad-border safe fade)
    float arcVis      = SmoothStepAny(0.66f, 0.14f, emptyMask) * saturate(1.0f / max(noiseMul * 0.55f, 1.0f));
    float quadSafe    = SmoothStepAny(0.50f, 0.455f, r);
    float drOut       = max(r - R_eff, 0.0f);
    float outerBloom  = exp(-pow(drOut / 0.024f, 2.0f)) * SmoothStepAny(R_eff - 0.020f, R_eff + 0.002f, r) * arcVis * quadSafe;
    float innerBloom  = exp(-pow((R_eff - r) / 0.022f, 2.0f)) * insideS * SmoothStepAny(0.05f, 0.45f, mIn) * arcVis;

    float corePow   = pow(max(shape, 1e-6f), 1.85f);
    float intensity = lerp(1.15f, 0.90f, hp) * (1.0f + hitP * 0.75f);

    float3 rimTint   = float3(0.78f + 0.22f * hitP, 0.97f + 0.03f * hitP, 1.00f);
    float3 bloomTint = HsvToRgb(float3(0.515f + hueShift, 0.90f, 1.0f));
    float3 em = (col * corePow * 0.68f +
                 rimTint * rimBand +
                 bloomTint * (outerBloom * 0.40f + innerBloom * 0.20f) * uParams2.z) * intensity;

    // Smooth highlight roll-off + impact white lift
    em = em / (1.0f + em * 0.32f);
    em += float3(0.45f, 0.48f, 0.50f) * (hitP * corePow);

    float alphaMul  = saturate(uParams0.w);
    float alphaBody = saturate(lerp(0.36f, 0.32f, hp) * corePow + rimBand * 0.48f + outerBloom * 0.07f) * alphaMul;
    float3 preRgb   = saturate(em * alphaMul);

    // Output linear premultiplied RGBA on sRGB backbuffer (DL1 fmt=29), or sRGB-encoded on UNORM backbuffer
    if (uParams1.z <= 0.5f) {
        preRgb = pow(max(preRgb, 0.0f), 1.0f / 2.2f);
    }
    return float4(preRgb, alphaBody);
}
)";

const char* const kShaderBlade3DSrc = R"(
cbuffer CBBlade : register(b0) {
    row_major float4x4 uWorld;
    row_major float4x4 uViewProj;
    float4 uCamAndAlpha;
    float4 uTintAndGlow;
    float4 uFxParams0;    // x=timeSec, y=passMode, z=hasSceneDepth, w=rtvIsSrgb
    float4 uScreenParams; // x=1/W, y=1/H, z=bladeSeed, w=hullExpand
};
struct VS_IN {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv  : TEXCOORD0;
};
struct PS_IN {
    float4 pos   : SV_POSITION;
    float3 wpos  : TEXCOORD0;
    float3 wnrm  : TEXCOORD1;
    float2 uv    : TEXCOORD2;
    float3 lpos  : TEXCOORD3;
};
PS_IN VS_Blade(VS_IN i) {
    PS_IN o;
    float3 nLoc = normalize(i.nrm);
    float3 pLoc = i.pos + nLoc * uScreenParams.w;
    float4 wp = mul(float4(pLoc, 1.0f), uWorld);
    float3 wn = normalize(mul(float4(nLoc, 0.0f), uWorld).xyz);
    o.pos  = mul(uViewProj, wp);
    o.wpos = wp.xyz;
    o.wnrm = wn;
    o.uv   = i.uv;
    o.lpos = i.pos;
    return o;
}
Texture2D texAstral     : register(t0);
Texture2D texSceneDepth : register(t1);
Texture2D texNoise      : register(t2);
SamplerState sampWrap   : register(s0);
SamplerState sampClamp  : register(s1);
float3 BladeToOutSpace(float3 c) {
    return (uFxParams0.w > 0.5f) ? pow(max(c, 0.0f), 2.2f) : c;
}
float4 PS_Blade(PS_IN i) : SV_TARGET {
    float3 N = normalize(i.wnrm);
    float3 toCam = uCamAndAlpha.xyz - i.wpos;
    float dist = max(0.05f, length(toCam));
    float3 V = toCam / dist;
    float ndv = saturate(abs(dot(N, V)));
    float fres = pow(1.0f - ndv, 2.35f);

    float t = uFxParams0.x;
    float seed = uScreenParams.z;
    float4 msk = texAstral.Sample(sampWrap, i.uv);

    // Dual-layer flowing ethereal energy along the blade shaft (Z in [-0.218, +0.867])
    float bladeZ = saturate((i.lpos.z + 0.22f) / 1.09f);
    float2 nUv1 = float2(i.uv.x * 1.6f + seed * 0.37f, bladeZ * 2.4f - t * 2.15f + seed * 0.19f);
    float2 nUv2 = float2(i.uv.x * 2.8f - t * 0.55f - seed * 0.23f, bladeZ * 3.8f - t * 1.35f);
    float n1 = texNoise.Sample(sampWrap, nUv1).r;
    float n2 = texNoise.Sample(sampWrap, nUv2).r;
    float energyFlow = saturate(n1 * 0.62f + n2 * 0.38f);
    float energyRidge = smoothstep(0.32f, 0.88f, energyFlow);

    // Center fuller/spine hot core + tip accent
    float spineCore = exp(-pow(abs(i.lpos.x) / 0.022f, 1.8f)) * smoothstep(0.08f, 0.30f, bladeZ);
    float tipAccent = smoothstep(0.55f, 0.98f, bladeZ);
    float texDetail = max(msk.r, msk.g);

    // Soft-Depth scene intersection contact glow (meters-scale approx via dz / (1 - z_ndc) * dist)
    float contactGlow = 0.0f;
    float softEdge = 1.0f;
    if (uFxParams0.z > 0.5f) {
        float2 suv = clamp(i.pos.xy * uScreenParams.xy, float2(0.001f, 0.001f), float2(0.999f, 0.999f));
        float dScene = texSceneDepth.SampleLevel(sampClamp, suv, 0.0f).r;
        float dz = max(0.0f, dScene - i.pos.z);
        float approxWorldDz = (dz / max(1e-5f, 1.0f - i.pos.z)) * dist;
        contactGlow = pow(saturate(1.0f - approxWorldDz / 0.15f), 2.1f);
        softEdge = smoothstep(0.0f, 0.022f, approxWorldDz);
    }

    // Distance atmospheric integration so far blades blend into Harran haze instead of floating neon
    float distAtten = lerp(1.0f, 0.60f, saturate((dist - 9.0f) / 36.0f));
    float glow = uTintAndGlow.w * distAtten;

    // Pass 1: Soft outer Additive bloom halo (replaces missing engine post-process bloom & softens silhouette)
    if (uFxParams0.y > 0.5f) {
        float rimFeather = pow(ndv, 1.55f);
        float haloMask = rimFeather * (0.48f + 0.52f * energyFlow) * (0.72f + 0.28f * tipAccent);
        float3 haloCol = lerp(float3(0.08f, 0.52f, 1.00f), float3(0.56f, 0.93f, 1.00f), energyRidge * 0.55f + contactGlow * 0.45f);
        float haloStrength = (haloMask * 0.34f + contactGlow * rimFeather * 0.52f) * glow * uCamAndAlpha.w;
        return float4(BladeToOutSpace(haloCol * haloStrength), 1.0f);
    }

    // Pass 0: Translucent ethereal crystal-energy blade body
    float3 cDeep = float3(0.03f, 0.24f, 0.68f);
    float3 cMid  = uTintAndGlow.rgb;
    float3 cRim  = float3(0.76f, 0.96f, 1.00f);
    float3 cHot  = float3(0.94f, 0.99f, 1.00f);

    float bodyMix = saturate(0.26f + 0.44f * texDetail + 0.36f * energyRidge);
    float3 rgb = lerp(cDeep, cMid, bodyMix);
    rgb += cRim * (fres * (0.78f + 0.40f * energyFlow));
    rgb += cHot * (spineCore * (0.42f + 0.38f * energyRidge) + contactGlow * 0.95f);
    rgb *= glow;

    // More translucent interior, crisp glowing edges & contact seam -> reads as summoned energy, not solid plastic
    float alpha = (0.24f + 0.30f * texDetail + 0.18f * spineCore + 0.46f * fres + 0.38f * contactGlow) * uCamAndAlpha.w;
    alpha *= lerp(0.55f, 1.0f, softEdge);
    alpha = saturate(alpha);
    return float4(BladeToOutSpace(rgb), alpha);
}
)";

const char* const kShaderColor3DSrc = R"(
cbuffer CBWorld : register(b0) {
    row_major float4x4 uViewProj;
};
struct VS_IN {
    float3 pos : POSITION;
    float4 col : COLOR0;
};
struct PS_IN {
    float4 pos : SV_POSITION;
    float4 col : COLOR0;
};
PS_IN VS_Col3D(VS_IN i) {
    PS_IN o;
    o.pos = mul(uViewProj, float4(i.pos, 1.0f));
    o.col = i.col;
    return o;
}
float4 PS_Col3D(PS_IN i) : SV_TARGET {
    return i.col;
}
)";

// Composite & Probe captured Game G-Buffer + 1P Viewmodel Depth Snapshots (handles Standard-Z & auto Reversed-Z)
const char* const kShaderDepthCompSrc = R"(
struct VS_OUT {
    float4 pos : SV_POSITION;
};
VS_OUT VS_CompDepth(uint id : SV_VertexID) {
    VS_OUT o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return o;
}
cbuffer CBDepthComp : register(b0) {
    float4 uSlotEnable; // xyzw = enable slot 0..3
    float4 uSlotInvert; // xyzw = invert (1.0 - d) for Reversed-Z slot 0..3
    float4 uScreenWH;   // x = width, y = height, zw = unused
};
Texture2D<float4> texSnap0 : register(t0);
Texture2D<float4> texSnap1 : register(t1);
Texture2D<float4> texSnap2 : register(t2);
Texture2D<float4> texSnap3 : register(t3);
float NormDepth(float rawD, float inv) {
    return (inv > 0.5f) ? (1.0f - rawD) : rawD;
}
float PS_CompDepth(VS_OUT i) : SV_DEPTH {
    int2 px = int2(i.pos.xy);
    float d = 1.0f;
    if (uSlotEnable.x > 0.5f) d = min(d, NormDepth(texSnap0.Load(int3(px, 0)).r, uSlotInvert.x));
    if (uSlotEnable.y > 0.5f) d = min(d, NormDepth(texSnap1.Load(int3(px, 0)).r, uSlotInvert.y));
    if (uSlotEnable.z > 0.5f) d = min(d, NormDepth(texSnap2.Load(int3(px, 0)).r, uSlotInvert.z));
    if (uSlotEnable.w > 0.5f) d = min(d, NormDepth(texSnap3.Load(int3(px, 0)).r, uSlotInvert.w));
    return saturate(d);
}
float4 PS_ProbeDepth(VS_OUT i) : SV_TARGET {
    float2 norm = saturate(i.pos.xy / float2(16.0f, 9.0f));
    int2 maxPx = max(int2(0, 0), int2(uScreenWH.xy) - 1);
    int2 px = clamp(int2(norm * uScreenWH.xy), int2(0, 0), maxPx);
    float4 outD = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (uSlotEnable.x > 0.5f) outD.x = texSnap0.Load(int3(px, 0)).r;
    if (uSlotEnable.y > 0.5f) outD.y = texSnap1.Load(int3(px, 0)).r;
    if (uSlotEnable.z > 0.5f) outD.z = texSnap2.Load(int3(px, 0)).r;
    if (uSlotEnable.w > 0.5f) outD.w = texSnap3.Load(int3(px, 0)).r;
    return outD;
}
float4 PS_ProbeComposited(VS_OUT i) : SV_TARGET {
    float2 norm = saturate(i.pos.xy / float2(16.0f, 9.0f));
    int2 maxPx = max(int2(0, 0), int2(uScreenWH.xy) - 1);
    int2 px = clamp(int2(norm * uScreenWH.xy), int2(0, 0), maxPx);
    float dc = texSnap0.Load(int3(px, 0)).r;
    return float4(dc, dc, dc, 1.0f);
}
)";

const char* const kShaderDepthCompMSSrc = R"(
struct VS_OUT {
    float4 pos : SV_POSITION;
};
cbuffer CBDepthComp : register(b0) {
    float4 uSlotEnable;
    float4 uSlotInvert;
    float4 uScreenWH;
};
Texture2DMS<float4> texSnapMS0 : register(t0);
Texture2DMS<float4> texSnapMS1 : register(t1);
Texture2DMS<float4> texSnapMS2 : register(t2);
Texture2DMS<float4> texSnapMS3 : register(t3);
float NormDepthMS(float rawD, float inv) {
    return (inv > 0.5f) ? (1.0f - rawD) : rawD;
}
float PS_CompDepthMS(VS_OUT i) : SV_DEPTH {
    int2 px = int2(i.pos.xy);
    float d = 1.0f;
    if (uSlotEnable.x > 0.5f) d = min(d, NormDepthMS(texSnapMS0.Load(px, 0).r, uSlotInvert.x));
    if (uSlotEnable.y > 0.5f) d = min(d, NormDepthMS(texSnapMS1.Load(px, 0).r, uSlotInvert.y));
    if (uSlotEnable.z > 0.5f) d = min(d, NormDepthMS(texSnapMS2.Load(px, 0).r, uSlotInvert.z));
    if (uSlotEnable.w > 0.5f) d = min(d, NormDepthMS(texSnapMS3.Load(px, 0).r, uSlotInvert.w));
    return saturate(d);
}
float4 PS_ProbeDepthMS(VS_OUT i) : SV_TARGET {
    float2 norm = saturate(i.pos.xy / float2(16.0f, 9.0f));
    int2 maxPx = max(int2(0, 0), int2(uScreenWH.xy) - 1);
    int2 px = clamp(int2(norm * uScreenWH.xy), int2(0, 0), maxPx);
    float4 outD = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (uSlotEnable.x > 0.5f) outD.x = texSnapMS0.Load(px, 0).r;
    if (uSlotEnable.y > 0.5f) outD.y = texSnapMS1.Load(px, 0).r;
    if (uSlotEnable.z > 0.5f) outD.z = texSnapMS2.Load(px, 0).r;
    if (uSlotEnable.w > 0.5f) outD.w = texSnapMS3.Load(px, 0).r;
    return outD;
}
)";

// DMC5 Real-Time BackBuffer GrabPass Convex-Lens Refraction + Depth-Safe + Glass Fracture Shader
const char* const kShaderJcSphereSrc = R"(
cbuffer CBJcSphere : register(b0) {
    row_major float4x4 uViewProj;
    float4 uCenterRadius;
    float4 uCamPosTime;
    float4 uCamRight;
    float4 uCamUp;
    float4 uParams0;   // x=refractStr, y=chromaSpread, z=darkCore, w=implosion
    float4 uParams1;   // x=rimGlow,    y=singularityRim, z=emeraldTint, w=alphaFade
    float4 uParams2;   // x=crackAlpha, y=microPrism,     z=maxVoidCap,  w=volGlow
    float4 uScreenSize;// x=1/W, y=1/H, z=W/H, w=rtvIsSrgb (1 or 0)
};
struct VS_IN {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv  : TEXCOORD0;
};
struct PS_IN {
    float4 pos  : SV_POSITION;
    float3 wpos : TEXCOORD0;
    float3 wnrm : TEXCOORD1;
    float2 uv   : TEXCOORD2;
};
PS_IN VS_JcSphere(VS_IN i) {
    PS_IN o;
    float3 wp = uCenterRadius.xyz + i.pos * uCenterRadius.w;
    o.pos  = mul(uViewProj, float4(wp, 1.0f));
    o.wpos = wp;
    o.wnrm = normalize(i.nrm);
    o.uv   = i.uv;
    return o;
}
Texture2D texScene      : register(t0);
Texture2D texFractal    : register(t1);
Texture2D texVectorDist : register(t2);
Texture2D texSceneDepth : register(t3);
Texture2D texGlassCrack : register(t4);
SamplerState sampClamp  : register(s0);
SamplerState sampWrap   : register(s1);
float3 MaybeToLin(float3 c) {
    return (uScreenSize.w > 0.5f) ? pow(max(c, 0.0f), 2.2f) : c;
}
float2 SafeRefractUV(float2 suv, float2 offs, float sphereZ) {
    // Wide continuous foreground depth attenuation: protects 1P hands/close obstacles while never snapping across world sofa/roof edges!
    float2 res1 = clamp(suv - offs, float2(0.002f, 0.002f), float2(0.998f, 0.998f));
    float d1 = texSceneDepth.SampleLevel(sampClamp, res1, 0.0f).r;
    float w1 = smoothstep(sphereZ - 0.024f, sphereZ - 0.004f, d1);
    float2 res2 = clamp(suv - offs * w1, float2(0.002f, 0.002f), float2(0.998f, 0.998f));
    float d2 = texSceneDepth.SampleLevel(sampClamp, res2, 0.0f).r;
    float w2 = smoothstep(sphereZ - 0.022f, sphereZ - 0.003f, d2);
    return clamp(suv - offs * min(w1, w2), float2(0.002f, 0.002f), float2(0.998f, 0.998f));
}
float4 PS_JcSphere(PS_IN i) : SV_TARGET {
    float3 N = normalize(i.wnrm);
    float3 V = normalize(uCamPosTime.xyz - i.wpos);
    float ndv = dot(N, V);
    clip(ndv - 0.005f);

    float2 nScr = float2(dot(N, uCamRight.xyz), -dot(N, uCamUp.xyz));
    float rDisk = saturate(length(nScr));
    float2 uvDisk = nScr * 0.5f + 0.5f;

    float4 vDist = texVectorDist.SampleLevel(sampClamp, uvDisk, 0.0f);
    float2 vVec = vDist.rg * 2.0f - 1.0f;
    float tAnim = uCamPosTime.w;
    float impl = uParams0.w;
    float seed = uCamRight.w;
    float tier = uCamUp.w;

    float ang = atan2(nScr.y, nScr.x);
    float swirl = 1.25f + impl * 3.9f;
    float2 fuv1 = float2(ang * 0.31831f + tAnim * 0.45f + rDisk * swirl * 0.38f + seed * 0.17f,
                         rDisk * 1.40f + tAnim * (0.40f + impl * 1.45f));
    float2 fuv2 = float2(ang * 0.63662f - tAnim * 0.40f - rDisk * swirl * 0.25f + seed * 0.31f,
                         rDisk * 2.10f - tAnim * (0.48f + impl * 1.05f));
    float2 frac1 = texFractal.SampleLevel(sampWrap, fuv1, 0.0f).rg;
    float2 frac2 = texFractal.SampleLevel(sampWrap, fuv2, 0.0f).rg;
    float turb = frac1.r * 0.58f + frac2.g * 0.42f;
    float2 turbDir = (frac1 - 0.5f) * 0.65f + (frac2 - 0.5f) * 0.35f;

    // Dual-layer cross-angled radial spiderweb glass fracture (holeMask masks central <0.10 bullet-hole spot!)
    float2 cWarp = turbDir * (0.032f + 0.016f * impl);
    float cRot1 = seed * 0.73f;
    float cs1 = cos(cRot1), sn1 = sin(cRot1);
    float2 p1 = nScr * 0.94f + cWarp + float2(sin(seed * 1.13f), cos(seed * 2.07f)) * 0.07f;
    float2 cUv1 = float2(p1.x * cs1 - p1.y * sn1, p1.x * sn1 + p1.y * cs1) * 0.46f + 0.5f;
    float hole1 = smoothstep(0.10f, 0.22f, length(cUv1 - 0.5f));
    float4 crackS1 = texGlassCrack.SampleLevel(sampClamp, cUv1, 0.0f);
    float crk1 = smoothstep(0.18f, 0.72f, crackS1.a) * hole1;

    float cRot2 = cRot1 + 1.18f;
    float cs2 = cos(cRot2), sn2 = sin(cRot2);
    float2 p2 = nScr * 1.08f - cWarp * 0.85f + float2(cos(seed * 1.71f), -sin(seed * 1.39f)) * 0.09f;
    float2 cUv2 = float2(p2.x * cs2 - p2.y * sn2, p2.x * sn2 + p2.y * cs2) * 0.44f + 0.5f;
    float hole2 = smoothstep(0.10f, 0.22f, length(cUv2 - 0.5f));
    float4 crackS2 = texGlassCrack.SampleLevel(sampClamp, cUv2, 0.0f);
    float crk2 = smoothstep(0.18f, 0.72f, crackS2.a) * hole2;

    float grazeCrack = 0.36f + 0.64f * pow(1.0f - saturate(ndv), 1.35f);
    float crackMask = saturate(max(crk1, crk2 * 0.82f) + crk1 * crk2 * 0.32f) * uParams2.x * grazeCrack;

    // Smooth analytical convex glass-lens refraction + border & center-crosshair attenuation
    float2 radialDir = nScr * 0.92f + float2(vVec.x, -vVec.y) * 0.08f;
    float lensBell = (0.36f + 0.52f * (1.0f - ndv * 0.55f)) * smoothstep(0.0f, 0.36f, ndv);
    float turbAmp = (tier < 0.5f) ? (0.09f + 0.44f * impl) : (0.12f + 0.50f * impl);
    float2 disp = (radialDir * lensBell + turbDir * turbAmp) * uParams0.x;
    disp += (radialDir * 0.020f + turbDir * 0.011f) * crackMask * (uParams0.x / 0.032f);
    disp.x /= max(0.5f, uScreenSize.z);

    float2 suv = i.pos.xy * uScreenSize.xy;
    float2 border = min(suv, 1.0f - suv);
    float borderFade = smoothstep(0.008f, 0.095f, min(border.x, border.y));
    float dstScrCtr = length((suv - 0.5f) / uScreenSize.xy);
    float dstRefrCtr = length((suv - disp * borderFade - 0.5f) / uScreenSize.xy);
    float minHudDist = min(dstScrCtr, dstRefrCtr);
    float hudSafe = smoothstep(8.0f, 26.0f, minHudDist);
    float chromaHud = smoothstep(12.0f, 36.0f, minHudDist);
    disp *= borderFade * lerp(0.15f, 1.0f, hudSafe);

    float fres = pow(1.0f - saturate(ndv), 2.5f);
    float chroma = uParams0.y * (0.28f + 0.85f * fres) * chromaHud;
    float sphereZ = i.pos.z;

    float2 uvR = SafeRefractUV(suv, disp * (1.0f + chroma), sphereZ);
    float2 uvG = SafeRefractUV(suv, disp,                    sphereZ);
    float2 uvB = SafeRefractUV(suv, disp * (1.0f - chroma), sphereZ);

    float3 col = float3(
        texScene.SampleLevel(sampClamp, uvR, 0.0f).r,
        texScene.SampleLevel(sampClamp, uvG, 0.0f).g,
        texScene.SampleLevel(sampClamp, uvB, 0.0f).b
    );

    // Asymmetric dual-sided grazing Fresnel cold-crystal highlight along diagonal cut axis (no grey rim or soap-bubble rainbow!)
    float2 dirDisk = nScr / max(0.001f, rDisk);
    float axisAng = seed * 0.051f - 0.62f;
    float2 cutAxis = float2(cos(axisAng), sin(axisAng));
    float dualFlank = pow(abs(dot(dirDisk, cutAxis)), 1.55f);
    float rimFres = pow(1.0f - saturate(ndv), 3.4f) * smoothstep(0.0f, 0.28f, ndv) * (1.0f - 0.55f * impl);
    float asymRim = rimFres * (0.16f + 0.84f * dualFlank) * (0.80f + 0.38f * turb);
    float prismShift = dot(dirDisk, float2(-cutAxis.y, cutAxis.x));
    float3 coldCrystal = saturate(float3(0.56f, 0.92f, 1.00f) + float3(0.22f, -0.04f, -0.14f) * prismShift * uParams2.y);
    col += MaybeToLin(coldCrystal) * (asymRim * uParams1.x * 1.45f);

    // Early-to-mid phase (u = 0.00..0.52): translucent saturated ice-cyan inner shell volume (clear core, zero white blowout!)
    if (uParams2.w > 0.001f) {
        float volCore  = exp(-rDisk * rDisk * 3.6f);
        float volShell = smoothstep(0.14f, 0.78f, rDisk) * smoothstep(0.99f, 0.56f, rDisk) * (0.86f + 0.28f * turb);
        float volBase  = smoothstep(0.96f, 0.08f, rDisk) * (0.84f + 0.30f * turb);
        float3 volSrgb = lerp(float3(0.10f, 0.72f, 1.00f), float3(0.24f, 0.78f, 1.00f), saturate(volCore));
        col += MaybeToLin(volSrgb) * (uParams2.w * (volBase * 0.42f + volShell * 0.72f + volCore * 0.16f));
    }

    // Crisp high-contrast ice-crystal fracture refraction ridges (zero central bullet-hole paint!)
    col *= (1.0f - crackMask * 0.28f);
    col += MaybeToLin(float3(0.76f, 0.96f, 1.00f)) * (crackMask * 0.62f);

    // Late collapse phase (u = 0.54..1.00): wide organic funnel indigo-black singularity + electric cyan rift rim
    if (uParams0.z > 0.001f) {
        float tendril = (frac1.r - 0.5f) * 0.18f + (frac2.g - 0.5f) * 0.12f;
        float singOuter = lerp(0.78f, 0.44f, impl);
        float singInner = lerp(0.08f, 0.02f, impl);
        float rMod = rDisk + tendril * (0.68f + 0.58f * impl);
        float coreMask = smoothstep(singOuter, singInner, rMod);
        float swirlWisp = smoothstep(0.34f, 0.82f, turb) * smoothstep(0.84f, 0.12f, rDisk) * 0.36f;
        float absorb = saturate((coreMask * 0.94f + swirlWisp) * uParams0.z);

        col *= lerp(float3(1.0f, 1.0f, 1.0f), float3(0.03f, 0.09f, 0.20f), absorb * 0.96f);
        float voidAmt = min(uParams2.z, absorb * uParams2.z * (0.76f + 0.24f * turb));
        float3 voidSrgb = lerp(float3(0.005f, 0.016f, 0.044f), float3(0.006f, 0.028f, 0.060f), uParams1.z);
        col = lerp(col, MaybeToLin(voidSrgb), voidAmt);

        float riftEdge = saturate(coreMask * (1.0f - coreMask) * 4.0f) * (0.60f + 0.70f * turb);
        col += MaybeToLin(float3(0.24f, 0.90f, 1.00f)) * (riftEdge * uParams1.y * 1.45f);
    }

    // Wide organic feathered outer dissolution (baseEdgeSoft 0.38/0.42 -> 0.72 on collapse, zero compass-hard disc border!)
    float baseEdgeSoft = (tier < 0.5f) ? 0.38f : 0.42f;
    float edgeSoft = lerp(baseEdgeSoft, 0.72f, impl);
    float ndvWarp = ndv - (0.07f + 0.34f * impl) * (1.0f - turb * 0.85f);
    float edgeAlpha = smoothstep(0.008f, edgeSoft, ndvWarp);
    return float4(col, saturate(edgeAlpha * uParams1.w));
}
)";

// DMC5 Real Capcom-Textured 3D & 2D VFX Quad Shader (sRGB-correct linear output + 6 dedicated DMC5 modes)
const char* const kShaderTex3DSrc = R"(
cbuffer CBTex3D : register(b0) {
    row_major float4x4 uViewProj;
    float4 uModeParams; // x=mode (0..5), y=rtvIsSrgb (1 or 0), z=auxParam, w=unused
};
struct VS_IN {
    float3 pos : POSITION;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};
struct PS_IN {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};
PS_IN VS_Tex3D(VS_IN i) {
    PS_IN o;
    o.pos = mul(uViewProj, float4(i.pos, 1.0f));
    o.uv  = i.uv;
    o.col = i.col;
    return o;
}
Texture2D texVfx : register(t0);
SamplerState sampLin : register(s0);
float3 ToLin(float3 c) {
    return (uModeParams.y > 0.5f) ? pow(max(c, 0.0f), 2.2f) : c;
}
float4 PS_Tex3D(PS_IN i) : SV_TARGET {
    float4 s = texVfx.Sample(sampLin, i.uv);
    float mode = uModeParams.x;
    float3 cLin = ToLin(i.col.rgb);

    if (mode < 0.5f) {
        // Mode 0: Crisp Capcom _ALPG mask (aux <= 0.5: light_glint_0005; aux > 0.5: high-sharpness electrical_0001)
        if (uModeParams.z > 0.5f) {
            float glow = pow(saturate((s.a - 0.16f) / 0.84f), 2.35f);
            float core = smoothstep(0.50f, 0.90f, s.a);
            float3 rgb = cLin * (glow * 1.15f) + float3(1.0f, 1.0f, 1.0f) * (core * 2.45f);
            float a = saturate(max(glow * 0.82f, core)) * i.col.a;
            return float4(rgb, a);
        }
        float a = pow(saturate(s.a), 1.20f) * i.col.a;
        return float4(cLin * 1.30f, a);
    } else if (mode < 1.5f) {
        // Mode 1: High-brilliance cold diamond micro-crystal slivers (white-hot core + crisp frost sheen)
        float spec = max(s.r, max(s.g, s.b));
        float3 rgb = lerp(cLin, float3(1.0f, 1.0f, 1.0f), saturate(spec * 0.72f)) * (1.65f + 1.45f * spec);
        float a = saturate(pow(saturate(s.a), 0.85f) * i.col.a);
        return float4(rgb, a);
    } else if (mode < 2.5f) {
        // Mode 2: Diffraction Halo (aux == 0: light_lens_0025; aux > 0: light_lens_0002 vivid gold-cyan micro-iridescent comb)
        float rUV = length(i.uv - 0.5f) * 2.0f;
        float3 sLin = ToLin(s.rgb);
        float lum = max(s.r, max(s.g, s.b));
        if (uModeParams.z > 0.01f) {
            float ringFalloff = (1.0f - smoothstep(0.76f, 0.99f, rUV)) * smoothstep(0.26f, 0.44f, rUV);
            float3 coolTarget = ToLin(float3(0.84f, 0.96f, 1.00f)) * lum;
            float3 softIri = lerp(sLin, coolTarget, saturate(uModeParams.z));
            float mask = smoothstep(0.04f, 0.64f, max(s.a, lum));
            float a = saturate(mask * ringFalloff * i.col.a);
            return float4(softIri * cLin * 1.85f, a);
        }
        float softFalloff = 1.0f - smoothstep(0.75f, 1.00f, rUV);
        float3 rgb = lerp(sLin, float3(1.0f, 1.0f, 1.0f), 0.12f) * cLin * 1.75f;
        float a = saturate(max(s.a, lum * 0.7f) * softFalloff * i.col.a);
        return float4(rgb, a);
    } else if (mode < 3.5f) {
        // Mode 3: Deep indigo-ink negative-space orbital tear arcs & abyssal rift vortex wisps
        float sa = (uModeParams.z > 0.5f) ? saturate(s.a * 1.24f) : saturate(s.a);
        float a = saturate(pow(sa, 1.08f) * i.col.a);
        return float4(cLin, a);
    } else if (mode < 4.5f) {
        // Mode 4: Swept multi-streak wind-slash crescent (light_lens_0042, bright white-cyan streamlines)
        float aNorm = pow(saturate(s.a * 1.12f), 1.25f);
        float ridge = pow(aNorm, 2.00f);
        float3 rgb = lerp(cLin, float3(1.0f, 1.0f, 1.0f), saturate(ridge * 0.82f)) * (1.35f + 1.15f * ridge);
        float a = saturate(aNorm * i.col.a);
        return float4(rgb, a);
    } else if (mode < 5.5f) {
        // Mode 5: Capcom 270-deg Orbital Slash Ring (aux < 0: wide neon Bloom sub-layer; aux > 0: 4-band saturated prism + blinding white core!)
        if (uModeParams.z < 0.0f) {
            float aBloom = pow(saturate(s.a * 1.22f), 0.85f);
            return float4(cLin * 1.75f, saturate(aBloom * i.col.a));
        }
        float2 d = i.uv - 0.5f;
        float sp = max(0.010f, uModeParams.z);
        float aWarm  = saturate(texVfx.SampleLevel(sampLin, 0.5f + d * (1.0f - 1.15f * sp), 0.0f).a * 1.22f);
        float aGreen = saturate(texVfx.SampleLevel(sampLin, 0.5f + d * (1.0f - 0.35f * sp), 0.0f).a * 1.22f);
        float aMid   = saturate(s.a * 1.24f);
        float aCyan  = saturate(texVfx.SampleLevel(sampLin, 0.5f + d * (1.0f + 0.40f * sp), 0.0f).a * 1.22f);
        float aInd   = saturate(texVfx.SampleLevel(sampLin, 0.5f + d * (1.0f + 1.15f * sp), 0.0f).a * 1.22f);

        float flankSuppress = 1.0f - smoothstep(0.62f, 0.95f, aMid) * 0.55f;
        float3 prism =
            ToLin(float3(1.00f, 0.34f, 0.08f)) * (aWarm  * 2.10f * flankSuppress) +
            ToLin(float3(0.34f, 1.00f, 0.54f)) * (aGreen * 1.85f * flankSuppress) +
            ToLin(float3(0.08f, 0.88f, 1.00f)) * (aCyan  * 2.15f) +
            ToLin(float3(0.26f, 0.40f, 1.00f)) * (aInd   * 2.35f) +
            float3(1.00f, 1.00f, 1.00f)        * (pow(aMid, 2.20f) * 2.55f);
        float aEnv = max(aMid, max(max(aWarm, aGreen), max(aCyan, aInd)));
        float aTot = saturate(aEnv * i.col.a);
        return float4(prism * cLin, aTot);
    } else {
        // Mode 6: Borderless hollow-core / toroidal HDR atmospheric Bloom halo (translucent center, rich outer corona, zero quad border!)
        float2 d = (i.uv - 0.5f) * 2.0f;
        float rUV = length(d);
        float auxAbs = abs(uModeParams.z);
        float centerFloor = (uModeParams.z < 0.0f) ? 0.0f : 0.20f;
        float centerDip = lerp(centerFloor, 1.0f, smoothstep(0.08f, 0.54f, rUV));
        float outerEx = max(0.0f, rUV - 0.46f);
        float outerBell = exp(-outerEx * outerEx * 5.20f) * smoothstep(1.00f, 0.62f, rUV);
        float2 wispUv = i.uv * 0.125f + float2(frac(auxAbs), floor(auxAbs) * 0.125f);
        float wisp = 0.82f + 0.36f * texVfx.SampleLevel(sampLin, wispUv, 0.0f).a;
        float a = saturate(centerDip * outerBell * wisp * i.col.a);
        return float4(cLin * 1.40f, a);
    }
}
)";

// 3D Tumbling Fractured Glass Debris Shader (jce_glass_debris_s0..s7 with foreground-safe scene refraction)
const char* const kShaderGlassShardSrc = R"(
cbuffer CBGlassShard : register(b0) {
    row_major float4x4 uWorld;
    row_major float4x4 uViewProj;
    float4 uCamPosAlpha; // xyz=camPos, w=alpha
    float4 uTintParams;  // rgb=edgeTint, w=refractStr
    float4 uScreenSize;  // x=1/W, y=1/H, z=W/H, w=rtvIsSrgb
};
struct VS_IN {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv  : TEXCOORD0;
};
struct PS_IN {
    float4 pos  : SV_POSITION;
    float3 wpos : TEXCOORD0;
    float3 wnrm : TEXCOORD1;
    float2 uv   : TEXCOORD2;
};
PS_IN VS_Shard(VS_IN i) {
    PS_IN o;
    float4 wp = mul(float4(i.pos, 1.0f), uWorld);
    o.pos  = mul(uViewProj, wp);
    o.wpos = wp.xyz;
    o.wnrm = normalize(mul(float4(i.nrm, 0.0f), uWorld).xyz);
    o.uv   = i.uv;
    return o;
}
Texture2D texScene      : register(t0);
Texture2D texSceneDepth : register(t1);
Texture2D texDebrisAlb  : register(t2);
SamplerState sampClamp  : register(s0);
SamplerState sampWrap   : register(s1);
float3 MaybeToLinShard(float3 c) {
    return (uScreenSize.w > 0.5f) ? pow(max(c, 0.0f), 2.2f) : c;
}
float4 PS_Shard(PS_IN i) : SV_TARGET {
    float3 N = normalize(i.wnrm);
    float3 V = normalize(uCamPosAlpha.xyz - i.wpos);
    float ndv = saturate(abs(dot(N, V)));
    float fres = pow(1.0f - ndv, 2.2f);

    float2 suv = i.pos.xy * uScreenSize.xy;
    float2 nOff = float2(N.x + N.z * 0.5f, -N.y) * uTintParams.w;
    nOff.x /= max(0.5f, uScreenSize.z);
    float2 ruv = clamp(suv - nOff, float2(0.002f, 0.002f), float2(0.998f, 0.998f));
    float d = texSceneDepth.SampleLevel(sampClamp, ruv, 0.0f).r;
    if (d < i.pos.z - 0.00025f) ruv = suv;

    float3 refr = texScene.SampleLevel(sampClamp, ruv, 0.0f).rgb;
    float3 alb = MaybeToLinShard(texDebrisAlb.Sample(sampWrap, i.uv).rgb);
    float3 L1 = normalize(float3(0.45f, 0.80f, 0.35f));
    float3 L2 = normalize(float3(-0.52f, 0.54f, -0.66f));
    float3 H1 = normalize(L1 + V);
    float3 H2 = normalize(L2 + V);
    float keyDot  = max(saturate(dot(N, H1)), saturate(dot(-N, H1)));
    float fillDot = max(saturate(dot(N, H2)), saturate(dot(-N, H2)));
    float spec = pow(keyDot, 64.0f) * 2.20f + pow(fillDot, 48.0f) * 0.75f;
    float fresRim = pow(1.0f - ndv, 2.8f);

    // High-translucency cold-crystal refractive prism: preserves 76%..90% scene brightness + strong ice-blue Fresnel edge (1.15)
    float3 iceTint = MaybeToLinShard(float3(0.76f, 0.92f, 1.00f)) * float3(1.00f, 1.00f, 1.04f);
    float facetMod = 0.92f + 0.16f * max(alb.r, max(alb.g, alb.b));
    float3 col = refr * lerp(0.76f, 0.90f, ndv) * iceTint * facetMod;
    col += MaybeToLinShard(uTintParams.rgb) * (fresRim * 1.15f);
    col += MaybeToLinShard(float3(0.95f, 0.99f, 1.00f)) * (spec * 1.15f);

    float baseAlpha = lerp(0.54f, 0.79f, fres) + 0.12f * saturate(spec * 0.45f);
    float a = saturate(min(0.84f, baseAlpha) * uCamPosAlpha.w);
    return float4(col, a);
}
)";

// Minimal 5x7 font for F9 optional tuning panel & status toasts (NEVER used for combat damage numbers!)
struct Glyph5x7 { char ch; uint8_t rows[7]; };
const uint8_t* LookupGlyph(char c) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    static const Glyph5x7 kFont[] = {
        {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00}},
        {'0', {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}}, {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
        {'2', {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}}, {'3', {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}},
        {'4', {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}}, {'5', {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
        {'6', {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}}, {'7', {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
        {'8', {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}}, {'9', {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
        {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}}, {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
        {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}}, {'D', {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}},
        {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}}, {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
        {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}}, {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
        {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}}, {'J', {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}},
        {'K', {0x11,0x12,0x14,0x18,0x14,0x12,0x11}}, {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
        {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}}, {'N', {0x11,0x11,0x19,0x15,0x13,0x11,0x11}},
        {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
        {'Q', {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}}, {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
        {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}}, {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
        {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
        {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}}, {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
        {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}}, {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
        {'.', {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}}, {':', {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}},
        {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}}, {'+', {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
        {'/', {0x01,0x02,0x02,0x04,0x08,0x08,0x10}}, {'(', {0x02,0x04,0x08,0x08,0x08,0x04,0x02}},
        {')', {0x08,0x04,0x02,0x02,0x02,0x04,0x08}}, {'[', {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}},
        {']', {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}}, {'%', {0x18,0x19,0x02,0x04,0x08,0x13,0x03}},
        {'#', {0x0A,0x1F,0x0A,0x0A,0x1F,0x0A,0x00}}, {'=', {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}},
    };
    for (const auto& g : kFont) {
        if (g.ch == c) return g.rows;
    }
    return kFont[0].rows;
}

using FnPresent                = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using FnResizeBuffers          = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using FnD3DCompile             = HRESULT (WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*,
                                                   LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
using FnDrawIndexed            = void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
using FnDraw                   = void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
using FnDrawIndexedInstanced   = void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
using FnDrawInstanced          = void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
using FnOMSetRenderTargets     = void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*);
using FnClearDepthStencilView  = void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11DepthStencilView*, UINT, FLOAT, UINT8);

void**          g_swapVtbl    = nullptr;
FnPresent       g_origPresent = nullptr;
FnResizeBuffers g_origResize  = nullptr;
FnD3DCompile    g_fnCompile   = nullptr;
bool            g_vtableHooked= false;

void**                    g_ctxVtbl              = nullptr;
FnDrawIndexed             g_origDrawIndexed      = nullptr;
FnDraw                    g_origDraw             = nullptr;
FnDrawIndexedInstanced    g_origDrawIdxInst      = nullptr;
FnDrawInstanced           g_origDrawInst         = nullptr;
FnOMSetRenderTargets      g_origOMSetRT          = nullptr;
FnClearDepthStencilView   g_origClearDSV         = nullptr;
bool                      g_ctxVtableHooked      = false;

ID3D11Device*             g_dev          = nullptr;
ID3D11DeviceContext*      g_ctx          = nullptr;
ID3D11Texture2D*          g_bbTex        = nullptr;
ID3D11RenderTargetView*   g_rtv          = nullptr;
ID3D11Texture2D*          g_depthTex     = nullptr;
ID3D11DepthStencilView*   g_dsv          = nullptr;

// Real scene depth capture & world+1P depth composite + diagnostic probe
constexpr int MAX_DEPTH_SNAPS = 4;
enum DepthSlotClass {
    DEPTH_CLS_EMPTY_ZERO = 0,
    DEPTH_CLS_EMPTY_ONE  = 1,
    DEPTH_CLS_UI_FLAT    = 2,
    DEPTH_CLS_STD_Z      = 3,
    DEPTH_CLS_REV_Z      = 4,
    DEPTH_CLS_UNKNOWN    = 5
};
struct DepthSnapMeta {
    ID3D11Resource* srcRes     = nullptr;
    UINT            numViews   = 0;
    UINT            drawCount  = 0;
    float           clearDepth = -1.0f;
    uint32_t        clearSeq   = 0;
    DXGI_FORMAT     srcFmt     = DXGI_FORMAT_UNKNOWN;
    UINT            samples    = 1;
};
struct DsvClearTrack {
    ID3D11DepthStencilView* dsv      = nullptr;
    float                   depth    = -1.0f;
    uint32_t                clearSeq = 0;
};
struct DepthCompCBData {
    float slotEnable[4];
    float slotInvert[4];
    float screenWH[4];
};

ID3D11Texture2D*          g_depthSnapTex[MAX_DEPTH_SNAPS]    = {};
ID3D11ShaderResourceView* g_depthSnapSRV[MAX_DEPTH_SNAPS]    = {};
DXGI_FORMAT               g_depthSnapFmt[MAX_DEPTH_SNAPS]    = {};
UINT                      g_depthSnapSamples[MAX_DEPTH_SNAPS]= {1, 1, 1, 1};
bool                      g_hasDepthSnap[MAX_DEPTH_SNAPS]    = {};
DepthSnapMeta             g_depthSnapMeta[MAX_DEPTH_SNAPS]   = {};

DsvClearTrack             g_dsvClearRing[16]   = {};
int                       g_dsvClearRingNext   = 0;
uint32_t                  g_globalClearSeq     = 1;

ID3D11Texture2D*          g_depthFallbackTex   = nullptr;
ID3D11DepthStencilView*   g_depthFallbackDSV   = nullptr;
DXGI_FORMAT               g_depthFallbackFmt   = DXGI_FORMAT_UNKNOWN;
UINT                      g_depthFallbackSmp   = 1;
bool                      g_hasDepthFallback   = false;
ID3D11Texture2D*          g_sceneDepthTex      = nullptr;
ID3D11ShaderResourceView* g_sceneDepthSRV      = nullptr;
ID3D11Texture2D*          g_workingDepthTex    = nullptr;
ID3D11DepthStencilView*   g_workingDSV         = nullptr;
ID3D11Texture2D*          g_fallbackDepthTex   = nullptr;
ID3D11ShaderResourceView* g_fallbackDepthSRV   = nullptr;
ID3D11Texture2D*          g_depthProbeTex      = nullptr;
ID3D11RenderTargetView*   g_depthProbeRTV      = nullptr;
ID3D11Texture2D*          g_depthProbeStageTex = nullptr;
ID3D11VertexShader*       g_vsDepthComp        = nullptr;
ID3D11PixelShader*        g_psDepthComp        = nullptr;
ID3D11PixelShader*        g_psDepthCompMS      = nullptr;
ID3D11PixelShader*        g_psDepthProbe       = nullptr;
ID3D11PixelShader*        g_psDepthProbeMS     = nullptr;
ID3D11PixelShader*        g_psProbeComposited  = nullptr;
ID3D11Buffer*             g_cbDepthComp        = nullptr;
ID3D11DepthStencilState*  g_dssAlwaysDepthWrite= nullptr;

ID3D11DepthStencilView*   g_lastSceneDSV       = nullptr;
ID3D11Resource*           g_gbufDepthRes       = nullptr;
UINT                      g_lastBoundNumViews  = 0;
UINT                      g_dsvDrawCount       = 0;
bool                      g_lastWasBackBuffer  = false;
// A backbuffer bind can precede the G-buffer. Only the current binding
// determines whether we may track scene draws, never an earlier bind.
struct DepthFrameTrace {
    UINT binds = 0, backBuffers = 0, candidates = 0, attempts = 0;
    UINT width = 0, height = 0, format = 0;
    UINT transitions = 0;
};
DepthFrameTrace g_depthTrace{};
// Lifetime counters survive Present, skipped overlay frames and ResizeBuffers.
// Keep other contexts out of the per-frame state (including deferred contexts).
struct DepthAudit {
    std::atomic<unsigned> other{0};
    unsigned own = 0, external = 0, clears = 0, resets = 0, frames = 0;
};
DepthAudit g_depthAudit;
bool                      g_dsvDrawnSinceClear = false;
bool                      g_inOurRender        = false;
bool                      g_hasCompositedDepth = false;
bool                      g_loggedDepthCapture = false;

bool                      g_depthProfileValid  = false;
bool                      g_depthSlotUse[MAX_DEPTH_SNAPS]    = {};
bool                      g_depthSlotInvert[MAX_DEPTH_SNAPS] = {};
uint64_t                  g_lastDepthSig       = 0;
bool                      g_loggedGameplayDiag = false;
bool                      g_loggedSphereDiag   = false;
uint32_t                  g_probeCooldownFrames= 0;

// 2D pipeline
ID3D11VertexShader*       g_vs2D         = nullptr;
ID3D11PixelShader*        g_ps2D         = nullptr;
ID3D11InputLayout*        g_il2D         = nullptr;
ID3D11Buffer*             g_vb2D         = nullptr;

// 3D Mirage Blade pipeline (wp08_001)
ID3D11VertexShader*       g_vsBlade      = nullptr;
ID3D11PixelShader*        g_psBlade      = nullptr;
ID3D11InputLayout*        g_ilBlade      = nullptr;
ID3D11Buffer*             g_vbBladeMesh  = nullptr;
ID3D11Buffer*             g_ibBladeMesh  = nullptr;
ID3D11Buffer*             g_cbBlade      = nullptr;
ID3D11ShaderResourceView* g_srvBladeTex  = nullptr;
ID3D11SamplerState*       g_sampLinear   = nullptr;
UINT                      g_bladeIdxCnt  = 0;
bool                      g_bladeGpuReady= false;

// 3D Rift Sphere & Wake Ribbon pipeline
ID3D11VertexShader*       g_vsCol3D      = nullptr;
ID3D11PixelShader*        g_psCol3D      = nullptr;
ID3D11InputLayout*        g_ilCol3D      = nullptr;
ID3D11Buffer*             g_vbCol3D      = nullptr;
ID3D11Buffer*             g_cbCol3D      = nullptr;

// DMC5 BackBuffer GrabPass Refraction Sphere & 3D Glass Debris & Capcom-Textured VFX
ID3D11Texture2D*          g_sceneCopyTex = nullptr;
ID3D11ShaderResourceView* g_sceneCopySRV = nullptr;
ID3D11Texture2D*          g_beforeDomain = nullptr;
ID3D11ShaderResourceView* g_beforeDomainSRV = nullptr;
DXGI_FORMAT               g_bbFormat     = DXGI_FORMAT_R8G8B8A8_UNORM;
UINT                      g_bbSampleCnt  = 1;
bool                      g_rtvIsSrgb    = false;

ID3D11VertexShader*       g_vsJcSphere   = nullptr;
ID3D11PixelShader*        g_psJcSphere   = nullptr;
ID3D11Buffer*             g_cbJcSphere   = nullptr;
ID3D11Buffer*             g_vbJcSphere   = nullptr;
ID3D11Buffer*             g_ibJcSphere   = nullptr;
UINT                      g_jcSphereIdx  = 0;

ID3D11VertexShader*       g_vsShard      = nullptr;
ID3D11PixelShader*        g_psShard      = nullptr;
ID3D11Buffer*             g_cbShard      = nullptr;
ID3D11Buffer*             g_vbDebris[MAX_DEBRIS_MESHES]     = {};
ID3D11Buffer*             g_ibDebris[MAX_DEBRIS_MESHES]     = {};
UINT                      g_debrisIdxCnt[MAX_DEBRIS_MESHES] = {};
bool                      g_debrisReady  = false;

ID3D11VertexShader*       g_vsTex3D      = nullptr;
ID3D11PixelShader*        g_psTex3D      = nullptr;
ID3D11InputLayout*        g_ilTex3D      = nullptr;
ID3D11Buffer*             g_vbTex3D      = nullptr;
ID3D11Buffer*             g_cbTex3D      = nullptr;
ID3D11SamplerState*       g_sampClamp    = nullptr;
ID3D11ShaderResourceView* g_vfxTexSRV[VFX_TEX_COUNT] = {}; // Non-owning aliases for slots 0..25
std::vector<ID3D11ShaderResourceView*> g_vfxAllSRVs;       // Owning dynamic table for all YFX1 textures (0..N-1, incl. 14+ UI/DT)
std::vector<uint32_t>     g_vfxAllW;
std::vector<uint32_t>     g_vfxAllH;
bool                      g_vfxGpuReady  = false;

// Shared DX11 2D UI + Crisp CJK/English Typography renderer (DT Gauge + Orb HUD + DMC5 Upgrade UI)
YamatoHudDmc5::Ui2DRenderer g_ui2D;
LARGE_INTEGER             g_qpcFreq      = {};
LARGE_INTEGER             g_lastFrameQpc = {};
float                     g_hudAnimTimeSec = 0.0f;

// DMC5 ui1008 Procedural Lock-On Ring pipeline
ID3D11VertexShader*       g_vsLockOnRing = nullptr;
ID3D11PixelShader*        g_psLockOnRing = nullptr;
ID3D11Buffer*             g_cbLockOnRing = nullptr;

// Judgement Cut End (JCE, v0.4.0) 3D Domain + Fullscreen Voronoi Shatter pipelines
ID3D11Buffer*             g_vbJcePipe    = nullptr;
ID3D11Buffer*             g_ibJcePipe    = nullptr;
UINT                      g_jcePipeIdx   = 0;
ID3D11Buffer*             g_vbJceElec[2] = {};
ID3D11Buffer*             g_ibJceElec[2] = {};
UINT                      g_jceElecIdx[2]= {};

struct Tex3DBatch {
    int   texSlot;
    int   mode;
    bool  additive;
    float auxParam;
    std::vector<TexVertex3D> verts;
};

// Render states
ID3D11BlendState*         g_blendAlpha   = nullptr;
ID3D11BlendState*         g_blendAdd     = nullptr;
ID3D11BlendState*         g_blendPremul  = nullptr;
ID3D11RasterizerState*    g_rsNoCull     = nullptr;
ID3D11DepthStencilState*  g_dssNoDepth   = nullptr;
ID3D11DepthStencilState*  g_dss3DReadWrite = nullptr;
ID3D11DepthStencilState*  g_dss3DReadOnly  = nullptr;

float g_screenW = 1920.0f;
float g_screenH = 1080.0f;
bool  g_menuOpen = false;
bool  g_menuKeyWasDown = false;
int   g_menuRow = 0;
bool  g_upWas = false, g_dnWas = false, g_ltWas = false, g_rtWas = false;

std::vector<Vertex2D>      g_verts2D;
std::vector<ColorVertex3D> g_verts3DAlpha;
std::vector<ColorVertex3D> g_verts3DAdd;
std::vector<Tex3DBatch>    g_vfx3DBatches;
std::vector<Tex3DBatch>    g_vfx2DBatches;

template <typename T>
void SafeRelease(T*& p) {
    if (p) { p->Release(); p = nullptr; }
}

FnD3DCompile ResolveD3DCompile() {
    if (g_fnCompile) return g_fnCompile;
    const char* dlls[] = {"d3dcompiler_47.dll", "d3dcompiler_46.dll", "d3dcompiler_43.dll", "d3dcompiler_42.dll"};
    for (const char* name : dlls) {
        HMODULE h = GetModuleHandleA(name);
        if (!h) h = LoadLibraryA(name);
        if (h) {
            auto fn = reinterpret_cast<FnD3DCompile>(reinterpret_cast<void*>(GetProcAddress(h, "D3DCompile")));
            if (fn) { g_fnCompile = fn; return fn; }
        }
    }
    return nullptr;
}

void ResetFrameDepthTracking() {
    ++g_depthAudit.resets;
    for (int i = 0; i < MAX_DEPTH_SNAPS; ++i) {
        g_hasDepthSnap[i] = false;
        g_depthSnapMeta[i] = DepthSnapMeta{};
    }
    g_hasDepthFallback   = false;
    g_hasCompositedDepth = false;
    g_dsvDrawnSinceClear = false;
    g_dsvDrawCount       = 0;
    g_lastWasBackBuffer  = false;
    g_depthTrace = {};
    g_lastBoundNumViews  = 0;
    SafeRelease(g_lastSceneDSV);
    SafeRelease(g_gbufDepthRes);
}

void ReleaseJcAudit();
void ReleaseRenderTargets() {
    ReleaseJcAudit();
    ResetFrameDepthTracking();
    g_depthProfileValid   = false;
    g_loggedSphereDiag    = false;
    g_lastDepthSig        = 0;
    g_probeCooldownFrames = 0;
    SafeRelease(g_rtv);
    SafeRelease(g_bbTex);
    SafeRelease(g_dsv);
    SafeRelease(g_depthTex);
    SafeRelease(g_sceneCopySRV);
    SafeRelease(g_sceneCopyTex);
    SafeRelease(g_beforeDomainSRV);
    SafeRelease(g_beforeDomain);
    for (int i = 0; i < MAX_DEPTH_SNAPS; ++i) {
        SafeRelease(g_depthSnapSRV[i]);
        SafeRelease(g_depthSnapTex[i]);
        g_depthSnapFmt[i]     = DXGI_FORMAT_UNKNOWN;
        g_depthSnapSamples[i] = 1;
        g_depthSlotUse[i]     = false;
        g_depthSlotInvert[i]  = false;
    }
    SafeRelease(g_depthFallbackDSV);
    SafeRelease(g_depthFallbackTex);
    g_depthFallbackFmt = DXGI_FORMAT_UNKNOWN;
    g_depthFallbackSmp = 1;
    SafeRelease(g_sceneDepthSRV);
    SafeRelease(g_sceneDepthTex);
    SafeRelease(g_workingDSV);
    SafeRelease(g_workingDepthTex);
}

void UninstallDeviceContextHooks();

void ReleaseAllResources() {
    UninstallDeviceContextHooks();
    ReleaseRenderTargets();
    SafeRelease(g_fallbackDepthSRV); SafeRelease(g_fallbackDepthTex);
    SafeRelease(g_depthProbeStageTex); SafeRelease(g_depthProbeRTV); SafeRelease(g_depthProbeTex);
    SafeRelease(g_vsDepthComp); SafeRelease(g_psDepthComp); SafeRelease(g_psDepthCompMS);
    SafeRelease(g_psDepthProbe); SafeRelease(g_psDepthProbeMS); SafeRelease(g_psProbeComposited);
    SafeRelease(g_cbDepthComp); SafeRelease(g_dssAlwaysDepthWrite);
    SafeRelease(g_vs2D); SafeRelease(g_ps2D); SafeRelease(g_il2D); SafeRelease(g_vb2D);
    SafeRelease(g_vsBlade); SafeRelease(g_psBlade); SafeRelease(g_ilBlade);
    SafeRelease(g_vbBladeMesh); SafeRelease(g_ibBladeMesh); SafeRelease(g_cbBlade);
    SafeRelease(g_srvBladeTex); SafeRelease(g_sampLinear); SafeRelease(g_sampClamp);
    SafeRelease(g_vsCol3D); SafeRelease(g_psCol3D); SafeRelease(g_ilCol3D);
    SafeRelease(g_vbCol3D); SafeRelease(g_cbCol3D);
    SafeRelease(g_vsJcSphere); SafeRelease(g_psJcSphere); SafeRelease(g_cbJcSphere);
    SafeRelease(g_vbJcSphere); SafeRelease(g_ibJcSphere);
    SafeRelease(g_vsShard); SafeRelease(g_psShard); SafeRelease(g_cbShard);
    for (int i = 0; i < MAX_DEBRIS_MESHES; ++i) {
        SafeRelease(g_vbDebris[i]);
        SafeRelease(g_ibDebris[i]);
        g_debrisIdxCnt[i] = 0;
    }
    SafeRelease(g_vsTex3D); SafeRelease(g_psTex3D); SafeRelease(g_ilTex3D);
    SafeRelease(g_vbTex3D); SafeRelease(g_cbTex3D);
    SafeRelease(g_vsLockOnRing); SafeRelease(g_psLockOnRing); SafeRelease(g_cbLockOnRing);
    YamatoJceVfx::Shutdown();
    YamatoPortalVfx::Shutdown();
    SafeRelease(g_vbJcePipe); SafeRelease(g_ibJcePipe); g_jcePipeIdx = 0;
    for (int i = 0; i < 2; ++i) {
        SafeRelease(g_vbJceElec[i]); SafeRelease(g_ibJceElec[i]); g_jceElecIdx[i] = 0;
    }
    YamatoUpgradeUI::UnbindWindow();
    YamatoHudDmc5::ResetOrbHudState();
    g_ui2D.Shutdown();
    for (auto*& srv : g_vfxAllSRVs) SafeRelease(srv);
    g_vfxAllSRVs.clear();
    g_vfxAllW.clear();
    g_vfxAllH.clear();
    for (int i = 0; i < VFX_TEX_COUNT; ++i) g_vfxTexSRV[i] = nullptr;
    SafeRelease(g_blendAlpha); SafeRelease(g_blendAdd); SafeRelease(g_blendPremul);
    SafeRelease(g_rsNoCull); SafeRelease(g_dssNoDepth);
    SafeRelease(g_dss3DReadWrite); SafeRelease(g_dss3DReadOnly);
    SafeRelease(g_ctx); SafeRelease(g_dev);
    g_bladeGpuReady = false;
    g_vfxGpuReady   = false;
    g_debrisReady   = false;
    g_jcSphereIdx   = 0;
}

bool ResolveDepthFormats(DXGI_FORMAT srcFmt, DXGI_FORMAT& typelessFmt, DXGI_FORMAT& srvFmt, DXGI_FORMAT& dsvFmt) {
    switch (srcFmt) {
        case DXGI_FORMAT_R24G8_TYPELESS:
        case DXGI_FORMAT_D24_UNORM_S8_UINT:
        case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
            typelessFmt = DXGI_FORMAT_R24G8_TYPELESS;
            srvFmt      = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
            dsvFmt      = DXGI_FORMAT_D24_UNORM_S8_UINT;
            return true;
        case DXGI_FORMAT_R32G8X24_TYPELESS:
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
        case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
            typelessFmt = DXGI_FORMAT_R32G8X24_TYPELESS;
            srvFmt      = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
            dsvFmt      = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
            return true;
        case DXGI_FORMAT_R32_TYPELESS:
        case DXGI_FORMAT_D32_FLOAT:
            typelessFmt = DXGI_FORMAT_R32_TYPELESS;
            srvFmt      = DXGI_FORMAT_R32_FLOAT;
            dsvFmt      = DXGI_FORMAT_D32_FLOAT;
            return true;
        case DXGI_FORMAT_R16_TYPELESS:
        case DXGI_FORMAT_D16_UNORM:
            typelessFmt = DXGI_FORMAT_R16_TYPELESS;
            srvFmt      = DXGI_FORMAT_R16_UNORM;
            dsvFmt      = DXGI_FORMAT_D16_UNORM;
            return true;
        default:
            return false;
    }
}

bool IsBackBufferRTV(ID3D11RenderTargetView* rtv) {
    if (!rtv || !g_bbTex) return false;
    ID3D11Resource* res = nullptr;
    rtv->GetResource(&res);
    bool same = (res == g_bbTex);
    SafeRelease(res);
    return same;
}

bool IsFullScreenSceneDepth(ID3D11DepthStencilView* pDSV, ID3D11Texture2D** outTex, D3D11_TEXTURE2D_DESC& outDesc) {
    if (!pDSV || !g_dev) return false;
    ID3D11Resource* res = nullptr;
    pDSV->GetResource(&res);
    if (!res) return false;
    bool isOurs = (res == g_depthTex || res == g_workingDepthTex || res == g_sceneDepthTex ||
                   res == g_depthFallbackTex || res == g_depthProbeTex);
    for (int i = 0; i < MAX_DEPTH_SNAPS && !isOurs; ++i) {
        if (res == g_depthSnapTex[i]) isOurs = true;
    }
    bool ok = false;
    if (!isOurs) {
        ID3D11Texture2D* tex = nullptr;
        if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex) {
            tex->GetDesc(&outDesc);
            if (outDesc.Width == static_cast<UINT>(g_screenW) &&
                outDesc.Height == static_cast<UINT>(g_screenH) &&
                outDesc.ArraySize == 1) {
                if (outTex) {
                    *outTex = tex;
                    ok = true;
                } else {
                    tex->Release();
                    ok = true;
                }
            } else {
                tex->Release();
            }
        }
    }
    res->Release();
    return ok;
}

void RecordDsvClear(ID3D11DepthStencilView* pDSV, float depth) {
    if (!pDSV) return;
    uint32_t seq = ++g_globalClearSeq;
    for (int i = 0; i < 16; ++i) {
        if (g_dsvClearRing[i].dsv == pDSV) {
            g_dsvClearRing[i].depth    = depth;
            g_dsvClearRing[i].clearSeq = seq;
            return;
        }
    }
    g_dsvClearRing[g_dsvClearRingNext] = {pDSV, depth, seq};
    g_dsvClearRingNext = (g_dsvClearRingNext + 1) & 15;
}

void LookupDsvClear(ID3D11DepthStencilView* pDSV, float& outDepth, uint32_t& outSeq) {
    outDepth = -1.0f;
    outSeq   = 0;
    if (!pDSV) return;
    for (int i = 0; i < 16; ++i) {
        if (g_dsvClearRing[i].dsv == pDSV) {
            outDepth = g_dsvClearRing[i].depth;
            outSeq   = g_dsvClearRing[i].clearSeq;
            return;
        }
    }
}

// Takes one reference from the caller. A texture observed at Present may
// no longer have a bound DSV, so its clear direction must be probed.
void CopyDepthCandidate(ID3D11Texture2D* srcTex, const D3D11_TEXTURE2D_DESC& sDesc,
                        ID3D11DepthStencilView* pDSV, UINT numViews, UINT drawCount) {
    DXGI_FORMAT typelessFmt = DXGI_FORMAT_UNKNOWN, srvFmt = DXGI_FORMAT_UNKNOWN, dsvFmt = DXGI_FORMAT_UNKNOWN;
    if (!ResolveDepthFormats(sDesc.Format, typelessFmt, srvFmt, dsvFmt)) {
        srcTex->Release();
        return;
    }

    float clearD = -1.0f;
    uint32_t clearSeq = 0;
    if (pDSV) LookupDsvClear(pDSV, clearD, clearSeq);
    ID3D11Resource* srcRes = static_cast<ID3D11Resource*>(srcTex);

    int slot = -1;
    // Draw/Clear callbacks may be absent. Preserve an early scene pass and
    // a later forward pass even if both reuse the very same depth texture.
    // Slots 0/1 are reserved for MRT, 2/3 for other full resolution passes.
    // Only the sampled depth grid can qualify a slot for compositing.
    const bool transition = pDSV && drawCount == 0;
    if (transition) {
        const int first = numViews >= 2 ? 0 : 2;
        slot = g_hasDepthSnap[first] ? first + 1 : first;
        if (g_hasDepthSnap[slot] || sDesc.SampleDesc.Count != g_bbSampleCnt ||
            sDesc.MipLevels != 1) {
            srcTex->Release();
            return;
        }
        ++g_depthTrace.transitions;
    }
    // Reuse existing slot if the same underlying resource wasn't cleared between passes (e.g. GBuffer -> 1P forward)
    for (int i = 0; !transition && i < MAX_DEPTH_SNAPS; ++i) {
        if (g_hasDepthSnap[i] && g_depthSnapMeta[i].srcRes == srcRes && g_depthSnapMeta[i].clearSeq == clearSeq) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        if (numViews >= 2 && !g_hasDepthSnap[0]) {
            slot = 0;
        } else {
            for (int i = (numViews >= 2 ? 0 : 1); i < MAX_DEPTH_SNAPS; ++i) {
                if (!g_hasDepthSnap[i]) { slot = i; break; }
            }
            if (slot < 0 && !g_hasDepthSnap[0]) slot = 0;
        }
    }
    if (slot < 0) {
        // All 4 slots filled: only replace a trivial <=2-draw auxiliary slot if this pass drew substantial geometry
        if (drawCount >= 8) {
            for (int i = 1; i < MAX_DEPTH_SNAPS; ++i) {
                if (g_depthSnapMeta[i].drawCount <= 2) { slot = i; break; }
            }
        }
        if (slot < 0) {
            srcTex->Release();
            return;
        }
    }

    if (!g_depthSnapTex[slot] || g_depthSnapFmt[slot] != typelessFmt || g_depthSnapSamples[slot] != sDesc.SampleDesc.Count) {
        SafeRelease(g_depthSnapSRV[slot]);
        SafeRelease(g_depthSnapTex[slot]);
        D3D11_TEXTURE2D_DESC cd{};
        cd.Width      = sDesc.Width;
        cd.Height     = sDesc.Height;
        cd.MipLevels  = 1;
        cd.ArraySize  = 1;
        cd.Format     = typelessFmt;
        cd.SampleDesc = sDesc.SampleDesc;
        cd.Usage      = D3D11_USAGE_DEFAULT;
        cd.BindFlags  = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        if (SUCCEEDED(g_dev->CreateTexture2D(&cd, nullptr, &g_depthSnapTex[slot])) && g_depthSnapTex[slot]) {
            D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = srvFmt;
            if (sDesc.SampleDesc.Count > 1) {
                sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
            } else {
                sd.ViewDimension             = D3D11_SRV_DIMENSION_TEXTURE2D;
                sd.Texture2D.MostDetailedMip = 0;
                sd.Texture2D.MipLevels       = 1;
            }
            if (SUCCEEDED(g_dev->CreateShaderResourceView(g_depthSnapTex[slot], &sd, &g_depthSnapSRV[slot]))) {
                g_depthSnapFmt[slot]     = typelessFmt;
                g_depthSnapSamples[slot] = sDesc.SampleDesc.Count;
            } else {
                SafeRelease(g_depthSnapTex[slot]);
            }
        }
    }

    if (g_depthSnapTex[slot] && g_depthSnapSRV[slot]) {
        g_ctx->CopyResource(g_depthSnapTex[slot], srcTex);
        g_hasDepthSnap[slot] = true;
        g_depthSnapMeta[slot].srcRes     = srcRes;
        g_depthSnapMeta[slot].numViews   = numViews;
        g_depthSnapMeta[slot].drawCount  = (g_depthSnapMeta[slot].srcRes == srcRes && g_depthSnapMeta[slot].clearSeq == clearSeq)
                                           ? (g_depthSnapMeta[slot].drawCount + drawCount) : drawCount;
        g_depthSnapMeta[slot].clearDepth = clearD;
        g_depthSnapMeta[slot].clearSeq   = clearSeq;
        g_depthSnapMeta[slot].srcFmt     = sDesc.Format;
        g_depthSnapMeta[slot].samples    = sDesc.SampleDesc.Count;
    } else if (pDSV && !transition && sDesc.SampleDesc.Count == g_bbSampleCnt && !g_hasDepthFallback) {
        if (!g_depthFallbackTex || g_depthFallbackFmt != sDesc.Format || g_depthFallbackSmp != sDesc.SampleDesc.Count) {
            SafeRelease(g_depthFallbackDSV);
            SafeRelease(g_depthFallbackTex);
            D3D11_TEXTURE2D_DESC fd{};
            fd.Width      = sDesc.Width;
            fd.Height     = sDesc.Height;
            fd.MipLevels  = 1;
            fd.ArraySize  = 1;
            fd.Format     = sDesc.Format;
            fd.SampleDesc = sDesc.SampleDesc;
            fd.Usage      = D3D11_USAGE_DEFAULT;
            fd.BindFlags  = D3D11_BIND_DEPTH_STENCIL;
            if (SUCCEEDED(g_dev->CreateTexture2D(&fd, nullptr, &g_depthFallbackTex)) && g_depthFallbackTex) {
                D3D11_DEPTH_STENCIL_VIEW_DESC dsvd{};
                dsvd.Format        = dsvFmt;
                dsvd.ViewDimension = (sDesc.SampleDesc.Count > 1) ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
                if (SUCCEEDED(g_dev->CreateDepthStencilView(g_depthFallbackTex, &dsvd, &g_depthFallbackDSV))) {
                    g_depthFallbackFmt = sDesc.Format;
                    g_depthFallbackSmp = sDesc.SampleDesc.Count;
                } else {
                    SafeRelease(g_depthFallbackTex);
                }
            }
        }
        if (g_depthFallbackTex && g_depthFallbackDSV) {
            g_ctx->CopyResource(g_depthFallbackTex, srcTex);
            g_hasDepthFallback = true;
        }
    }

    if (!g_loggedDepthCapture && (g_hasDepthSnap[slot] || g_hasDepthFallback)) {
        g_loggedDepthCapture = true;
        LogMsg("DX11 SceneDepth captured slot=%d: %ux%u srcFmt=%u typeless=%u msaa=%u srv=%d nViews=%u draws=%u clr=%.2f",
               slot, sDesc.Width, sDesc.Height, static_cast<unsigned>(sDesc.Format),
               static_cast<unsigned>(typelessFmt), sDesc.SampleDesc.Count,
               g_depthSnapSRV[slot] ? 1 : 0, numViews, drawCount, clearD);
    }
    srcTex->Release();
}

void CaptureDepthSnapshot(ID3D11DepthStencilView* pDSV, UINT numViews, UINT drawCount) {
    if (!g_dev || !g_ctx || !pDSV) return;
    ++g_depthTrace.attempts;
    ID3D11Texture2D* src = nullptr;
    D3D11_TEXTURE2D_DESC desc{};
    if (IsFullScreenSceneDepth(pDSV, &src, desc) && src)
        CopyDepthCandidate(src, desc, pDSV, numViews, drawCount);
}

// Inspect only resources bound by the game this frame. Never retain an
// unbound candidate across frames or treat a colour target as scene depth.
void ReadPresentDepth(bool report) {
    for (bool captured : g_hasDepthSnap) if (captured) return;
    ID3D11DepthStencilView* dsv = nullptr;
    g_ctx->OMGetRenderTargets(0, nullptr, &dsv);
    unsigned bound = 0, depth = 0, matches = 0;
    ID3D11Texture2D* seen[MAX_DEPTH_SNAPS]{};
    auto inspect = [&](ID3D11View* view) {
        if (!view) return;
        ++bound;
        ID3D11Resource* res = nullptr;
        view->GetResource(&res);
        if (!res) return;
        ID3D11Texture2D* tex = nullptr;
        res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex));
        res->Release();
        if (!tex) return;
        D3D11_TEXTURE2D_DESC td{};
        tex->GetDesc(&td);
        bool candidate = (td.BindFlags & D3D11_BIND_DEPTH_STENCIL) != 0;
        if (candidate) ++depth;
        candidate = candidate && td.Width == UINT(g_screenW) && td.Height == UINT(g_screenH) &&
                    td.ArraySize == 1 && td.MipLevels == 1 && td.SampleDesc.Count == g_bbSampleCnt &&
                    tex != g_depthTex && tex != g_workingDepthTex && tex != g_depthFallbackTex &&
                    tex != g_sceneDepthTex && matches < MAX_DEPTH_SNAPS;
        for (int k = 0; k < MAX_DEPTH_SNAPS; ++k)
            if (tex == seen[k] || tex == g_depthSnapTex[k]) candidate = false;
        if (!candidate) { tex->Release(); return; }
        seen[matches++] = tex;
        ++g_depthTrace.attempts;
        CopyDepthCandidate(tex, td, nullptr, 0, 0);
    };
    inspect(dsv);
    const bool hasDSV = dsv != nullptr;
    SafeRelease(dsv);
    for (int stage = 0; stage < 3; ++stage) {
        constexpr UINT count = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
        ID3D11ShaderResourceView* views[count]{};
        if (stage == 0) g_ctx->PSGetShaderResources(0, count, views);
        if (stage == 1) g_ctx->CSGetShaderResources(0, count, views);
        if (stage == 2) g_ctx->VSGetShaderResources(0, count, views);
        for (auto& view : views) {
            inspect(view);
            SafeRelease(view);
        }
    }
    if (report) LogMsg("DepthPresent frame=%u dsv=%d bound=%u depth=%u matches=%u",
                       g_depthAudit.frames, int(hasDSV), bound, depth, matches);
}

// DL1 1.55, rd3d11_x64_rwdi: the frame keeps its DSV references until
// submission returns. Read only completed lists and the part preceding the
// current Present. Never keep a borrowed engine view in the next frame.
namespace SubmittedDepth {
struct Command {
    int32_t stride;
    uint32_t kind;
};
struct Binding {
    Command header;
    UINT targets;
    UINT padding;
    ID3D11DepthStencilView* depth;
};
struct List {
    const Command* begin;
    uintptr_t unused[2];
    const Command* cursor;
};
struct Batch {
    const List* lists[1024];
    UINT count;
};
static_assert(offsetof(Binding, depth) == 16 && offsetof(Batch, count) == 0x2000);

bool Readable(const void* address, size_t bytes) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!address || !VirtualQuery(address, &mbi, sizeof(mbi)) ||
        mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
    const size_t offset = uintptr_t(address) - uintptr_t(mbi.BaseAddress);
    return offset < mbi.RegionSize && bytes <= mbi.RegionSize - offset;
}

const uint8_t* Renderer() {
    const auto base = reinterpret_cast<const uint8_t*>(GetModuleHandleW(L"rd3d11_x64_rwdi.dll"));
    if (!base) return nullptr;
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->FileHeader.TimeDateStamp != 0x6A4A8E1Eu || nt->OptionalHeader.SizeOfImage != 0x487000 ||
        nt->OptionalHeader.CheckSum != 0x84ade) return nullptr;
    return base;
}

struct Candidate {
    ID3D11DepthStencilView* view;
    UINT targets, binds;
    float clear;
};

void Collect(const uint8_t* base, bool report) {
    if (!base || !g_dsv || !g_ctx || !g_dev) return;
    const bool sameContext = *reinterpret_cast<ID3D11DeviceContext* const*>(base+0x7bc68) == g_ctx;
    const Batch* batch = nullptr;
    UINT end = 0;
    // The producer writes the opposite batch. Only the consumer's cursor
    // can be at Present (dispatch case 48) on the current render thread.
    const UINT producer = *reinterpret_cast<const UINT*>(base+0x480130) & 1u;
    for (UINT index = 0; sameContext && index < 2 && !batch; ++index) {
        const UINT b = producer ^ (1u-index);
        auto q = reinterpret_cast<const Batch*>(base+0x7bf40+b*0x2020f8);
        const UINT count = q->count;
        if (count > 1024) continue;
        for (UINT k=count; k>0; --k) {
            auto list = q->lists[k-1];
            if (!Readable(list,sizeof(List))) continue;
            auto cursor = list->cursor;
            if (Readable(cursor,sizeof(Command)) && cursor->kind == 48) {
                batch = q;
                end = k;
                break;
            }
        }
    }
    Candidate candidates[32]{};
    UINT used = 0, commands = 0, bindings = 0, rejected = 0;
    for (UINT k=0; k<end && commands<131072; ++k) {
        auto list = batch->lists[k];
        if (!Readable(list,sizeof(List))) continue;
        uintptr_t ptr = uintptr_t(list->begin), tail = uintptr_t(list->cursor);
        if (tail <= ptr || tail-ptr > 16*1024*1024 ||
            !Readable(list->begin,tail-ptr)) continue;
        while (tail-ptr >= sizeof(Command) && commands < 131072) {
            const auto& cmd = *reinterpret_cast<const Command*>(ptr);
            if (cmd.stride < int(sizeof(Command)) || size_t(cmd.stride) > tail-ptr ||
                cmd.kind == 0 || cmd.kind > 51) break;
            ++commands;
            const auto start = ptr;
            ptr += cmd.stride;
            if (cmd.kind != 12 && cmd.kind != 9) continue;
            if (cmd.stride < int(sizeof(Binding))) continue;
            const auto& bind = *reinterpret_cast<const Binding*>(start);
            const bool clear = cmd.kind == 9;
            if (!clear && bind.targets > 8) continue;
            auto view = clear ? *reinterpret_cast<ID3D11DepthStencilView* const*>(start+8) : bind.depth;
            if (!view) continue;
            if (!clear) ++bindings;
            UINT j=0;
            while (j<used && candidates[j].view!=view) ++j;
            if (j == used) {
                if (used == 32) continue;
                candidates[used++] = {view,0,0,-1.0f};
            }
            if (clear) {
                if (*reinterpret_cast<const UINT*>(start+16) & D3D11_CLEAR_DEPTH)
                    std::memcpy(&candidates[j].clear, reinterpret_cast<const void*>(start+20), sizeof(float));
            } else {
                ++candidates[j].binds;
                candidates[j].targets = std::max(candidates[j].targets,bind.targets);
            }
        }
    }
    std::sort(candidates,candidates+used,[](const Candidate& a,const Candidate& b) {
        return a.targets != b.targets ? a.targets > b.targets : a.binds > b.binds;
    });
    UINT copied = 0;
    for (UINT j=0; j<used && copied<MAX_DEPTH_SNAPS; ++j) {
        const auto& item = candidates[j];
        if (!item.binds) continue;
        // Only accept the same native DSV implementation and device.
        if (!Readable(item.view,sizeof(void*)) ||
            *reinterpret_cast<void**>(item.view) != *reinterpret_cast<void**>(g_dsv)) {
            ++rejected;
            continue;
        }
        ID3D11Device* owner = nullptr;
        item.view->GetDevice(&owner);
        bool local = owner == g_dev;
        SafeRelease(owner);
        if (!local) continue;
        D3D11_TEXTURE2D_DESC desc{};
        ID3D11Texture2D* tex = nullptr;
        if (!IsFullScreenSceneDepth(item.view,&tex,desc) || !tex) continue;
        bool unique = desc.MipLevels == 1 && desc.SampleDesc.Count == g_bbSampleCnt;
        for (int s=0; s<MAX_DEPTH_SNAPS; ++s)
            if (g_hasDepthSnap[s] && g_depthSnapMeta[s].srcRes == tex) unique = false;
        if (!unique) { tex->Release(); continue; }
        ++g_depthTrace.attempts;
        ++g_depthTrace.candidates;
        g_depthTrace.format = UINT(desc.Format);
        CopyDepthCandidate(tex,desc,nullptr,item.targets,0);
        for (int s=0; s<MAX_DEPTH_SNAPS; ++s) {
            if (g_hasDepthSnap[s] && g_depthSnapMeta[s].srcRes == tex) {
                g_depthSnapMeta[s].clearDepth = item.clear;
                ++copied;
                break;
            }
        }
    }
    g_depthTrace.binds += bindings;
    if (report) LogMsg("DepthQueue frame=%u context=%d lists=%u commands=%u binds=%u views=%u rejected=%u copied=%u",
                       g_depthAudit.frames,int(sameContext),end,commands,bindings,used,rejected,copied);
}
} // namespace SubmittedDepth

void STDMETHODCALLTYPE Hook_DrawIndexed(ID3D11DeviceContext* ctx, UINT idxCnt, UINT startIdx, INT baseVtx) {
    if (!g_inOurRender && ctx == g_ctx && g_lastSceneDSV && !g_lastWasBackBuffer) {
        g_dsvDrawnSinceClear = true;
        ++g_dsvDrawCount;
    }
    g_origDrawIndexed(ctx, idxCnt, startIdx, baseVtx);
}

void STDMETHODCALLTYPE Hook_Draw(ID3D11DeviceContext* ctx, UINT vtxCnt, UINT startVtx) {
    if (!g_inOurRender && ctx == g_ctx && g_lastSceneDSV && !g_lastWasBackBuffer) {
        g_dsvDrawnSinceClear = true;
        ++g_dsvDrawCount;
    }
    g_origDraw(ctx, vtxCnt, startVtx);
}

void STDMETHODCALLTYPE Hook_DrawIndexedInstanced(ID3D11DeviceContext* ctx, UINT idxCnt, UINT instCnt, UINT startIdx, INT baseVtx, UINT startInst) {
    if (!g_inOurRender && ctx == g_ctx && g_lastSceneDSV && !g_lastWasBackBuffer) {
        g_dsvDrawnSinceClear = true;
        ++g_dsvDrawCount;
    }
    g_origDrawIdxInst(ctx, idxCnt, instCnt, startIdx, baseVtx, startInst);
}

void STDMETHODCALLTYPE Hook_DrawInstanced(ID3D11DeviceContext* ctx, UINT vtxCnt, UINT instCnt, UINT startVtx, UINT startInst) {
    if (!g_inOurRender && ctx == g_ctx && g_lastSceneDSV && !g_lastWasBackBuffer) {
        g_dsvDrawnSinceClear = true;
        ++g_dsvDrawCount;
    }
    g_origDrawInst(ctx, vtxCnt, instCnt, startVtx, startInst);
}

void STDMETHODCALLTYPE Hook_OMSetRenderTargets(
    ID3D11DeviceContext* ctx, UINT numViews, ID3D11RenderTargetView* const* ppRTVs, ID3D11DepthStencilView* pDSV) {
    if (ctx != g_ctx) g_depthAudit.other.fetch_add(1, std::memory_order_relaxed);
    else if (g_inOurRender) ++g_depthAudit.own;
    else ++g_depthAudit.external;
    if (!g_inOurRender && ctx == g_ctx) {
        bool isBB = (numViews >= 1 && ppRTVs && ppRTVs[0] && IsBackBufferRTV(ppRTVs[0]));
        ++g_depthTrace.binds;
        if (isBB) ++g_depthTrace.backBuffers;

        if (g_lastSceneDSV && !g_lastWasBackBuffer) {
            if (pDSV != g_lastSceneDSV || (g_lastBoundNumViews >= 2 && numViews <= 1)) {
                const int first = g_lastBoundNumViews >= 2 ? 0 : 2;
                if (g_dsvDrawnSinceClear || !g_hasDepthSnap[first+1])
                    CaptureDepthSnapshot(g_lastSceneDSV, g_lastBoundNumViews, g_dsvDrawCount);
                if (pDSV != g_lastSceneDSV) {
                    g_dsvDrawnSinceClear = false;
                    g_dsvDrawCount       = 0;
                }
            }
        }

        if (!isBB && pDSV) {
            D3D11_TEXTURE2D_DESC td{};
            if (IsFullScreenSceneDepth(pDSV, nullptr, td)) {
                ++g_depthTrace.candidates;
                g_depthTrace.format = static_cast<UINT>(td.Format);
                if (pDSV != g_lastSceneDSV) {
                    SafeRelease(g_lastSceneDSV);
                    g_lastSceneDSV = pDSV;
                    g_lastSceneDSV->AddRef();
                    g_dsvDrawnSinceClear = false;
                    g_dsvDrawCount       = 0;
                }
                if (numViews >= 2) {
                    ID3D11Resource* res = nullptr;
                    pDSV->GetResource(&res);
                    if (res != g_gbufDepthRes) {
                        SafeRelease(g_gbufDepthRes);
                        g_gbufDepthRes = res;
                    } else {
                        SafeRelease(res);
                    }
                }
                g_lastBoundNumViews = numViews;
                g_lastWasBackBuffer = false;
            } else {
                if (td.Width > g_depthTrace.width && td.Width <= UINT(g_screenW)) {
                    g_depthTrace.width = td.Width;
                    g_depthTrace.height = td.Height;
                }
                SafeRelease(g_lastSceneDSV);
                g_dsvDrawnSinceClear = false;
                g_dsvDrawCount       = 0;
                g_lastBoundNumViews  = 0;
                g_lastWasBackBuffer  = false;
            }
        } else {
            if (pDSV != g_lastSceneDSV || isBB) {
                SafeRelease(g_lastSceneDSV);
                g_dsvDrawnSinceClear = false;
                g_dsvDrawCount       = 0;
                g_lastBoundNumViews  = 0;
            }
            g_lastWasBackBuffer = isBB;
        }
    }
    g_origOMSetRT(ctx, numViews, ppRTVs, pDSV);
}

void STDMETHODCALLTYPE Hook_ClearDepthStencilView(
    ID3D11DeviceContext* ctx, ID3D11DepthStencilView* pDSV, UINT flags, FLOAT depth, UINT8 stencil) {
    if (!g_inOurRender && ctx == g_ctx && pDSV && (flags & D3D11_CLEAR_DEPTH)) {
        ++g_depthAudit.clears;
        if (pDSV == g_lastSceneDSV && g_dsvDrawnSinceClear && !g_lastWasBackBuffer) {
            CaptureDepthSnapshot(pDSV, g_lastBoundNumViews, g_dsvDrawCount);
        }
        RecordDsvClear(pDSV, depth);
        if (pDSV == g_lastSceneDSV) {
            g_dsvDrawnSinceClear = false;
            g_dsvDrawCount       = 0;
        }
    }
    g_origClearDSV(ctx, pDSV, flags, depth, stencil);
}

const char* DepthClassName(DepthSlotClass c) {
    switch (c) {
        case DEPTH_CLS_EMPTY_ZERO: return "EMPTY_ZERO";
        case DEPTH_CLS_EMPTY_ONE:  return "EMPTY_ONE";
        case DEPTH_CLS_UI_FLAT:    return "UI_FLAT";
        case DEPTH_CLS_STD_Z:      return "STD_Z";
        case DEPTH_CLS_REV_Z:      return "REV_Z";
        default:                   return "UNKNOWN";
    }
}

struct DepthGridStats {
    float minV = 1.0f, maxV = 0.0f;
    float topMin = 1.0f, topMax = 0.0f, topMean = 0.0f;
    float center = 0.0f, botRight = 0.0f;
    int   zeroCnt = 0, oneCnt = 0, midCnt = 0;
    DepthSlotClass cls = DEPTH_CLS_UNKNOWN;
};

DepthGridStats AnalyzeDepthGrid(const float vals[144], const DepthSnapMeta& meta) {
    DepthGridStats st{};
    double topSum = 0.0;
    int lowDepth = 0;
    for (int y = 0; y < 9; ++y) {
        for (int x = 0; x < 16; ++x) {
            float v = vals[y * 16 + x];
            if (v < 0.5f) ++lowDepth;
            if (v < st.minV) st.minV = v;
            if (v > st.maxV) st.maxV = v;
            if (v <= 0.0001f) ++st.zeroCnt;
            else if (v >= 0.9999f) ++st.oneCnt;
            else ++st.midCnt;
            if (y < 2) {
                if (v < st.topMin) st.topMin = v;
                if (v > st.topMax) st.topMax = v;
                topSum += v;
            }
        }
    }
    st.topMean  = static_cast<float>(topSum / 32.0);
    st.center   = vals[4 * 16 + 8];
    st.botRight = vals[7 * 16 + 12];

    if (st.maxV <= 0.0005f || st.zeroCnt >= 142) {
        st.cls = DEPTH_CLS_EMPTY_ZERO;
    } else if (st.minV >= 0.9995f || st.oneCnt >= 143) {
        st.cls = DEPTH_CLS_EMPTY_ONE;
    } else if (st.midCnt < 2 && (st.zeroCnt + st.oneCnt >= 142)) {
        st.cls = DEPTH_CLS_UI_FLAT;
    } else if (meta.numViews >= 2 && meta.clearDepth < 0.0f &&
               st.midCnt >= 2 && lowDepth >= 108 && st.maxV - st.minV > 0.001f) {
        // DL1's submitted G-buffer often has no clear event. Looking down removes
        // the sky gradient and a few weapon pixels can exceed 0.45. Use the
        // distribution of the scene instead of either extreme for this MRT.
        st.cls = DEPTH_CLS_REV_Z;
    } else if ((meta.clearDepth >= 0.0f && meta.clearDepth <= 0.02f && st.midCnt >= 2 && st.maxV > 0.003f) ||
               (st.topMax <= 0.02f && st.maxV > 0.12f && st.zeroCnt >= 8 && st.midCnt >= 2)) {
        st.cls = DEPTH_CLS_REV_Z;
    } else if (st.maxV >= 0.45f && st.midCnt >= 1 && (st.zeroCnt <= 6 || (meta.clearDepth >= 0.99f && st.topMin >= 0.30f))) {
        st.cls = DEPTH_CLS_STD_Z;
    } else if (st.midCnt >= 2 && st.topMax < st.botRight && st.minV < 0.05f) {
        st.cls = DEPTH_CLS_REV_Z;
    } else if (st.midCnt >= 2 && st.topMin >= 0.10f) {
        st.cls = DEPTH_CLS_STD_Z;
    } else {
        st.cls = DEPTH_CLS_UI_FLAT;
    }
    return st;
}

bool ReadProbeGrid(float outRGBA[144][4]) {
    if (!g_depthProbeTex || !g_depthProbeStageTex) return false;
    g_ctx->CopyResource(g_depthProbeStageTex, g_depthProbeTex);
    D3D11_MAPPED_SUBRESOURCE ms{};
    if (FAILED(g_ctx->Map(g_depthProbeStageTex, 0, D3D11_MAP_READ, 0, &ms))) return false;
    const uint8_t* base = reinterpret_cast<const uint8_t*>(ms.pData);
    for (int y = 0; y < 9; ++y) {
        const float* row = reinterpret_cast<const float*>(base + size_t(y) * ms.RowPitch);
        for (int x = 0; x < 16; ++x) {
            outRGBA[y * 16 + x][0] = row[x * 4 + 0];
            outRGBA[y * 16 + x][1] = row[x * 4 + 1];
            outRGBA[y * 16 + x][2] = row[x * 4 + 2];
            outRGBA[y * 16 + x][3] = row[x * 4 + 3];
        }
    }
    g_ctx->Unmap(g_depthProbeStageTex, 0);
    return true;
}

bool CompositeCapturedSceneDepth(const RenderFrameSnapshot& snap, bool gameMenuOpen, const Vec3* firstSphereCenter) {
    g_hasCompositedDepth = false;
    bool anyCaptured = false;
    for (int i = 0; i < MAX_DEPTH_SNAPS; ++i) {
        if (g_hasDepthSnap[i] && g_depthSnapSRV[i]) anyCaptured = true;
    }
    if (!anyCaptured || !g_workingDSV || !g_workingDepthTex || !g_sceneDepthTex || !g_sceneDepthSRV ||
        !g_vsDepthComp || !g_psDepthComp || !g_cbDepthComp || !g_dssAlwaysDepthWrite) {
        return false;
    }

    uint64_t sig = gameMenuOpen ? 1ull : 2ull;
    for (int i = 0; i < MAX_DEPTH_SNAPS; ++i) {
        uint64_t s = g_hasDepthSnap[i] ? (1ull + (static_cast<uint64_t>(g_depthSnapMeta[i].numViews & 7u) << 1) +
                                          ((g_depthSnapMeta[i].clearDepth >= 0.0f && g_depthSnapMeta[i].clearDepth < 0.5f) ? 16ull : 32ull) +
                                          ((g_depthSnapSamples[i] > 1) ? 64ull : 0ull))
                                       : 0ull;
        sig = sig * 131ull + s;
    }

    if (g_probeCooldownFrames > 0) --g_probeCooldownFrames;
    bool wantGameplayDiag = (!gameMenuOpen && !g_loggedGameplayDiag);
    // A cached non-inverted MRT can occlude every JC until JCE forces a probe.
    // Retry once per new cast in that case, never per frame on the normal path.
    static uint32_t lastSphereId = 0;
    const uint32_t sphereId = firstSphereCenter && !snap.spheres.empty() ? snap.spheres.back().auditId : 0;
    const bool suspectMrt = g_hasDepthSnap[0] && g_depthSnapMeta[0].numViews >= 2 &&
        g_depthSnapMeta[0].clearDepth < 0.0f && !g_depthSlotInvert[0];
    const bool retrySphere = sphereId && sphereId != lastSphereId &&
        (suspectMrt || sig != g_lastDepthSig);
    if (sphereId) lastSphereId = sphereId;
    bool wantSphereDiag   = !gameMenuOpen && firstSphereCenter && (!g_loggedSphereDiag || retrySphere);
    static uint32_t lastProbeCast = 0;
    const bool probeCast = !gameMenuOpen && snap.jce.phase == JcePhase::ChargeDomain &&
                           lastProbeCast != snap.jce.seed;
    if (probeCast) lastProbeCast = snap.jce.seed;
    bool needProbe        = (!g_depthProfileValid || wantGameplayDiag || wantSphereDiag || probeCast ||
                             (sig != g_lastDepthSig && g_probeCooldownFrames == 0)) &&
                            g_depthProbeRTV && g_psDepthProbe;

    bool anyMS = false;
    for (int i = 0; i < MAX_DEPTH_SNAPS; ++i) {
        if (g_hasDepthSnap[i] && g_depthSnapSamples[i] > 1) anyMS = true;
    }

    if (needProbe) {
        g_probeCooldownFrames = 30;
        g_lastDepthSig        = sig;

        DepthCompCBData pcb{};
        for (int i = 0; i < MAX_DEPTH_SNAPS; ++i) {
            pcb.slotEnable[i] = (g_hasDepthSnap[i] && g_depthSnapSRV[i]) ? 1.0f : 0.0f;
        }
        pcb.screenWH[0] = g_screenW;
        pcb.screenWH[1] = g_screenH;
        D3D11_MAPPED_SUBRESOURCE mp{};
        if (SUCCEEDED(g_ctx->Map(g_cbDepthComp, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) {
            std::memcpy(mp.pData, &pcb, sizeof(pcb));
            g_ctx->Unmap(g_cbDepthComp, 0);
        }

        const FLOAT zeroClear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        D3D11_VIEWPORT pvp{0.0f, 0.0f, 16.0f, 9.0f, 0.0f, 1.0f};
        g_ctx->RSSetViewports(1, &pvp);
        g_ctx->RSSetState(g_rsNoCull);
        g_ctx->OMSetBlendState(nullptr, zeroClear, 0xFFFFFFFF);
        g_ctx->ClearRenderTargetView(g_depthProbeRTV, zeroClear);
        g_ctx->OMSetRenderTargets(1, &g_depthProbeRTV, nullptr);
        g_ctx->OMSetDepthStencilState(g_dssNoDepth, 0);
        g_ctx->IASetInputLayout(nullptr);
        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_ctx->VSSetShader(g_vsDepthComp, nullptr, 0);
        g_ctx->PSSetShader((anyMS && g_psDepthProbeMS) ? g_psDepthProbeMS : g_psDepthProbe, nullptr, 0);
        g_ctx->PSSetConstantBuffers(0, 1, &g_cbDepthComp);
        g_ctx->PSSetShaderResources(0, MAX_DEPTH_SNAPS, g_depthSnapSRV);
        g_ctx->Draw(3, 0);

        ID3D11ShaderResourceView* nullSrvs[MAX_DEPTH_SNAPS] = {};
        g_ctx->PSSetShaderResources(0, MAX_DEPTH_SNAPS, nullSrvs);
        g_ctx->OMSetRenderTargets(0, nullptr, nullptr);

        float gridRGBA[144][4]{};
        if (ReadProbeGrid(gridRGBA)) {
            bool anyValid = false;
            int validRev = 0, validStd = 0;
            DepthGridStats stats[MAX_DEPTH_SNAPS]{};
            for (int k = 0; k < MAX_DEPTH_SNAPS; ++k) {
                g_depthSlotUse[k]    = false;
                g_depthSlotInvert[k] = false;
                if (!g_hasDepthSnap[k] || !g_depthSnapSRV[k]) continue;
                float slotVals[144]{};
                for (int j = 0; j < 144; ++j) slotVals[j] = gridRGBA[j][k];
                stats[k] = AnalyzeDepthGrid(slotVals, g_depthSnapMeta[k]);
                if (stats[k].cls == DEPTH_CLS_STD_Z) ++validStd;
                else if (stats[k].cls == DEPTH_CLS_REV_Z) ++validRev;
            }

            // Pick consistent depth direction matching slot0 (or majority if mixed)
            bool wantRev = (validRev > 0 && validStd == 0) ||
                           (g_hasDepthSnap[0] && stats[0].cls == DEPTH_CLS_REV_Z);
            for (int k = 0; k < MAX_DEPTH_SNAPS; ++k) {
                if (!g_hasDepthSnap[k] || !g_depthSnapSRV[k]) continue;
                if (wantRev && stats[k].cls == DEPTH_CLS_REV_Z) {
                    g_depthSlotUse[k] = true; g_depthSlotInvert[k] = true; anyValid = true;
                } else if (!wantRev && stats[k].cls == DEPTH_CLS_STD_Z) {
                    g_depthSlotUse[k] = true; g_depthSlotInvert[k] = false; anyValid = true;
                }
            }
            g_depthProfileValid = anyValid;

            if (wantGameplayDiag || wantSphereDiag || probeCast || gameMenuOpen || !anyValid) {
                if (!gameMenuOpen) g_loggedGameplayDiag = true;
                for (int k = 0; k < MAX_DEPTH_SNAPS; ++k) {
                    if (!g_hasDepthSnap[k]) continue;
                    YAMATO_TRACE("DX11 DepthProbe slot=%d cls=%s use=%d inv=%d nViews=%u draws=%u clr=%.2f top=%.4f..%.4f ctr=%.4f br=%.4f min=%.4f max=%.4f z=%d one=%d mid=%d",
                           k, DepthClassName(stats[k].cls), g_depthSlotUse[k] ? 1 : 0, g_depthSlotInvert[k] ? 1 : 0,
                           g_depthSnapMeta[k].numViews, g_depthSnapMeta[k].drawCount, g_depthSnapMeta[k].clearDepth,
                           stats[k].topMin, stats[k].topMax, stats[k].center, stats[k].botRight,
                           stats[k].minV, stats[k].maxV, stats[k].zeroCnt, stats[k].oneCnt, stats[k].midCnt);
                }
            }
        }
    }

    // Even if the probe rejected all inputs, subsequent world passes need
    // the full viewport, not the 16x9 diagnostic viewport.
    D3D11_VIEWPORT fullVP{0.0f, 0.0f, g_screenW, g_screenH, 0.0f, 1.0f};
    if (needProbe) g_ctx->RSSetViewports(1, &fullVP);
    if (!g_depthProfileValid) return false;

    DepthCompCBData cb{};
    bool hasEnabled = false;
    bool useMS = false;
    for (int i = 0; i < MAX_DEPTH_SNAPS; ++i) {
        bool en = g_depthSlotUse[i] && g_hasDepthSnap[i] && g_depthSnapSRV[i];
        cb.slotEnable[i] = en ? 1.0f : 0.0f;
        cb.slotInvert[i] = g_depthSlotInvert[i] ? 1.0f : 0.0f;
        if (en) {
            hasEnabled = true;
            if (g_depthSnapSamples[i] > 1) useMS = true;
        }
    }
    if (!hasEnabled) return false;
    cb.screenWH[0] = g_screenW;
    cb.screenWH[1] = g_screenH;

    D3D11_MAPPED_SUBRESOURCE mp{};
    if (SUCCEEDED(g_ctx->Map(g_cbDepthComp, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) {
        std::memcpy(mp.pData, &cb, sizeof(cb));
        g_ctx->Unmap(g_cbDepthComp, 0);
    }

    const FLOAT zeroBlend[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    g_ctx->RSSetViewports(1, &fullVP);
    g_ctx->ClearDepthStencilView(g_workingDSV, D3D11_CLEAR_DEPTH, 1.0f, 0);
    g_ctx->OMSetBlendState(nullptr, zeroBlend, 0xFFFFFFFF);
    g_ctx->OMSetRenderTargets(0, nullptr, g_workingDSV);
    g_ctx->OMSetDepthStencilState(g_dssAlwaysDepthWrite, 0);
    g_ctx->RSSetState(g_rsNoCull);
    g_ctx->IASetInputLayout(nullptr);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(g_vsDepthComp, nullptr, 0);
    g_ctx->PSSetShader((useMS && g_psDepthCompMS) ? g_psDepthCompMS : g_psDepthComp, nullptr, 0);
    g_ctx->PSSetConstantBuffers(0, 1, &g_cbDepthComp);
    g_ctx->PSSetShaderResources(0, MAX_DEPTH_SNAPS, g_depthSnapSRV);
    g_ctx->Draw(3, 0);

    ID3D11ShaderResourceView* nullSrvs[MAX_DEPTH_SNAPS] = {};
    g_ctx->PSSetShaderResources(0, MAX_DEPTH_SNAPS, nullSrvs);
    g_ctx->OMSetRenderTargets(0, nullptr, nullptr);

    if (g_bbSampleCnt > 1) {
        g_ctx->ResolveSubresource(g_sceneDepthTex, 0, g_workingDepthTex, 0, DXGI_FORMAT_R32_FLOAT);
    } else {
        g_ctx->CopyResource(g_sceneDepthTex, g_workingDepthTex);
    }

    // Verify composited g_sceneDepthTex output on probe / sphere frame so 0-pixel depth cull can NEVER slip through!
    if ((needProbe || wantSphereDiag) && g_depthProbeRTV && g_psProbeComposited) {
        D3D11_VIEWPORT pvp{0.0f, 0.0f, 16.0f, 9.0f, 0.0f, 1.0f};
        g_ctx->RSSetViewports(1, &pvp);
        g_ctx->OMSetBlendState(nullptr, zeroBlend, 0xFFFFFFFF);
        g_ctx->ClearRenderTargetView(g_depthProbeRTV, zeroBlend);
        g_ctx->OMSetRenderTargets(1, &g_depthProbeRTV, nullptr);
        g_ctx->OMSetDepthStencilState(g_dssNoDepth, 0);
        g_ctx->VSSetShader(g_vsDepthComp, nullptr, 0);
        g_ctx->PSSetShader(g_psProbeComposited, nullptr, 0);
        g_ctx->PSSetConstantBuffers(0, 1, &g_cbDepthComp);
        g_ctx->PSSetShaderResources(0, 1, &g_sceneDepthSRV);
        g_ctx->Draw(3, 0);
        ID3D11ShaderResourceView* nullOne = nullptr;
        g_ctx->PSSetShaderResources(0, 1, &nullOne);
        g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
        g_ctx->RSSetViewports(1, &fullVP);

        float compRGBA[144][4]{};
        if (ReadProbeGrid(compRGBA)) {
            float cVals[144]{};
            for (int j = 0; j < 144; ++j) cVals[j] = compRGBA[j][0];
            DepthGridStats cs = AnalyzeDepthGrid(cVals, DepthSnapMeta{});
            if (probeCast && snap.hasCamera) {
                const auto& m = snap.viewProj.m;
                Vec3 q{snap.camPos.x + snap.camFwd.x*1.15f, snap.camPos.y + snap.camFwd.y*1.15f,
                       snap.camPos.z + snap.camFwd.z*1.15f};
                const float w = m[3][0]*q.x + m[3][1]*q.y + m[3][2]*q.z + m[3][3];
                if (w > 0.01f) {
                    const float cutoff = (m[2][0]*q.x + m[2][1]*q.y + m[2][2]*q.z + m[2][3])/w;
                    int nearCount = 0;
                    for (int i=80; i<144; ++i) if (cVals[i] > 0 && cVals[i] < cutoff) ++nearCount;
                    YAMATO_TRACE("JCE foreground depth: nearLower=%d/64 threshold=%.6f", nearCount, cutoff);
                }
            }
            float sphereZ = -1.0f;
            if (firstSphereCenter && snap.hasCamera) {
                const Mtx44& vpM = snap.viewProj;
                float cz = vpM.m[2][0] * firstSphereCenter->x + vpM.m[2][1] * firstSphereCenter->y + vpM.m[2][2] * firstSphereCenter->z + vpM.m[2][3];
                float cw = vpM.m[3][0] * firstSphereCenter->x + vpM.m[3][1] * firstSphereCenter->y + vpM.m[3][2] * firstSphereCenter->z + vpM.m[3][3];
                if (cw > 0.01f) sphereZ = cz / cw;
            }
            if (wantSphereDiag) g_loggedSphereDiag = true;
            YAMATO_TRACE("DX11 DepthComposited: top=%.4f..%.4f ctr=%.4f br=%.4f min=%.4f max=%.4f zero=%d sphereZ=%.5f",
                   cs.topMin, cs.topMax, cs.center, cs.botRight, cs.minV, cs.maxV, cs.zeroCnt, sphereZ);
            bool centerSkyNear = (sphereZ > 0.35f && cs.topMax < 0.08f && cs.center < 0.08f);
            if (cs.maxV < 0.02f || cs.zeroCnt > 120 || cs.oneCnt >= 143 || centerSkyNear) {
                LogMsg("WARNING: Composited depth invalid/collapsed (max=%.4f zero=%d topMax=%.4f ctr=%.4f sphereZ=%.4f) -> falling back to safe g_dsv=1.0",
                       cs.maxV, cs.zeroCnt, cs.topMax, cs.center, sphereZ);
                g_depthProfileValid  = false;
                g_hasCompositedDepth = false;
                return false;
            }
        }
    }

    if (retrySphere)
        YAMATO_TRACE("JCCheck retry id=%u suspect=%d corrected=%d", snap.spheres.back().auditId,
               int(suspectMrt), int(suspectMrt && g_depthSlotUse[0] && g_depthSlotInvert[0]));
    g_hasCompositedDepth = true;
    return true;
}

void UninstallDeviceContextHooks() {
    if (g_ctxVtableHooked && g_ctxVtbl) {
        DWORD oldProt = 0;
        if (VirtualProtect(&g_ctxVtbl[12], sizeof(void*) * 44, PAGE_READWRITE, &oldProt)) {
            if (g_origDrawIndexed) InterlockedCompareExchangePointer(&g_ctxVtbl[12], reinterpret_cast<void*>(g_origDrawIndexed),
                reinterpret_cast<void*>(&Hook_DrawIndexed));
            if (g_origDraw) InterlockedCompareExchangePointer(&g_ctxVtbl[13], reinterpret_cast<void*>(g_origDraw),
                reinterpret_cast<void*>(&Hook_Draw));
            if (g_origDrawIdxInst) InterlockedCompareExchangePointer(&g_ctxVtbl[20], reinterpret_cast<void*>(g_origDrawIdxInst),
                reinterpret_cast<void*>(&Hook_DrawIndexedInstanced));
            if (g_origDrawInst) InterlockedCompareExchangePointer(&g_ctxVtbl[21], reinterpret_cast<void*>(g_origDrawInst),
                reinterpret_cast<void*>(&Hook_DrawInstanced));
            if (g_origOMSetRT) InterlockedCompareExchangePointer(&g_ctxVtbl[33], reinterpret_cast<void*>(g_origOMSetRT),
                reinterpret_cast<void*>(&Hook_OMSetRenderTargets));
            if (g_origClearDSV) InterlockedCompareExchangePointer(&g_ctxVtbl[53], reinterpret_cast<void*>(g_origClearDSV),
                reinterpret_cast<void*>(&Hook_ClearDepthStencilView));
            VirtualProtect(&g_ctxVtbl[12], sizeof(void*) * 44, oldProt, &oldProt);
        }
        g_ctxVtableHooked = false;
    }
}

void InstallDeviceContextHooks() {
    if (g_ctxVtableHooked || !g_ctx) return;
    g_ctxVtbl = *reinterpret_cast<void***>(g_ctx);
    DWORD oldProt = 0;
    if (VirtualProtect(&g_ctxVtbl[12], sizeof(void*) * 44, PAGE_READWRITE, &oldProt)) {
        g_origDrawIndexed = reinterpret_cast<FnDrawIndexed>(g_ctxVtbl[12]);
        g_origDraw        = reinterpret_cast<FnDraw>(g_ctxVtbl[13]);
        g_origDrawIdxInst = reinterpret_cast<FnDrawIndexedInstanced>(g_ctxVtbl[20]);
        g_origDrawInst    = reinterpret_cast<FnDrawInstanced>(g_ctxVtbl[21]);
        g_origOMSetRT     = reinterpret_cast<FnOMSetRenderTargets>(g_ctxVtbl[33]);
        g_origClearDSV    = reinterpret_cast<FnClearDepthStencilView>(g_ctxVtbl[53]);

        g_ctxVtbl[12] = reinterpret_cast<void*>(&Hook_DrawIndexed);
        g_ctxVtbl[13] = reinterpret_cast<void*>(&Hook_Draw);
        g_ctxVtbl[20] = reinterpret_cast<void*>(&Hook_DrawIndexedInstanced);
        g_ctxVtbl[21] = reinterpret_cast<void*>(&Hook_DrawInstanced);
        g_ctxVtbl[33] = reinterpret_cast<void*>(&Hook_OMSetRenderTargets);
        g_ctxVtbl[53] = reinterpret_cast<void*>(&Hook_ClearDepthStencilView);
        VirtualProtect(&g_ctxVtbl[12], sizeof(void*) * 44, oldProt, &oldProt);
        g_ctxVtableHooked = true;
        LogMsg("DX11 DeviceContext vtable hooked for Real Scene + 1P Depth Capture (ctx=%p)", g_ctx);
    }
}

// Startup changes Draw/Clear and then OM independently. Observe the final
// dispatch table before registering once. Never fight later overlay changes.
void WaitForStableContext() {
    if (!g_ctx || g_ctxVtableHooked) return;
    static void* previous[6]{};
    static unsigned stable = 0;
    constexpr unsigned indices[] = {12, 13, 20, 21, 33, 53};
    auto live = *reinterpret_cast<void***>(g_ctx);
    unsigned changed = 0;
    for (unsigned i = 0; i < 6; ++i) {
        void* current = live[indices[i]];
        if (current != previous[i]) {
            previous[i] = current;
            changed |= 1u << i;
        }
    }
    if (changed) {
        stable = 0;
        if (g_depthAudit.frames < 240)
            LogMsg("DepthDispatch frame=%u changed=%02x", g_depthAudit.frames, changed);
        return;
    }
    if (++stable >= 60 && g_depthAudit.frames >= 120) {
        InstallDeviceContextHooks();
        stable = 0;
    }
}

bool CreateImmutableMeshPair(const uint8_t* vData, UINT vBytes, const uint8_t* iData, UINT iBytes,
                             ID3D11Buffer** outVB, ID3D11Buffer** outIB) {
    D3D11_BUFFER_DESC vbd{};
    vbd.ByteWidth = vBytes;
    vbd.Usage     = D3D11_USAGE_IMMUTABLE;
    vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vsd{vData, 0, 0};
    if (FAILED(g_dev->CreateBuffer(&vbd, &vsd, outVB))) return false;

    D3D11_BUFFER_DESC ibd{};
    ibd.ByteWidth = iBytes;
    ibd.Usage     = D3D11_USAGE_IMMUTABLE;
    ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA isd{iData, 0, 0};
    if (FAILED(g_dev->CreateBuffer(&ibd, &isd, outIB))) return false;
    return true;
}

bool LoadYamatoVfxGpuAsset() {
    char path[MAX_PATH] = {};
    std::snprintf(path, sizeof(path), "%s\\yamato_vfx_gpu.bin", g_modDir);
    FILE* fp = std::fopen(path, "rb");
    if (!fp) {
        LogMsg("yamato_vfx_gpu.bin not found at %s (using fallback JC sphere)", path);
        return false;
    }
    std::fseek(fp, 0, SEEK_END);
    long sz = std::ftell(fp);
    std::fseek(fp, 0, SEEK_SET);
    if (sz < 64 || sz > 64 * 1024 * 1024) { std::fclose(fp); return false; }
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    if (std::fread(buf.data(), 1, buf.size(), fp) != buf.size()) { std::fclose(fp); return false; }
    std::fclose(fp);

    if (std::memcmp(buf.data(), "YFX1", 4) != 0) return false;
    uint32_t ver = 0, texCnt = 0, meshCnt = 0;
    std::memcpy(&ver,     buf.data() + 4,  4);
    std::memcpy(&texCnt,  buf.data() + 8,  4);
    std::memcpy(&meshCnt, buf.data() + 12, 4);
    if (ver != 1 || texCnt < static_cast<uint32_t>(VFX_BASE_TEX_COUNT) || texCnt > 128u || meshCnt < 1) {
        LogMsg("yamato_vfx_gpu.bin invalid header: ver=%u tex=%u mesh=%u", ver, texCnt, meshCnt);
        return false;
    }

    size_t dirEnd = 16u + size_t(texCnt) * 16u + size_t(meshCnt) * 24u;
    if (dirEnd > buf.size()) return false;

    for (auto*& srv : g_vfxAllSRVs) SafeRelease(srv);
    g_vfxAllSRVs.assign(texCnt, nullptr);
    g_vfxAllW.assign(texCnt, 0);
    g_vfxAllH.assign(texCnt, 0);
    for (int i = 0; i < VFX_TEX_COUNT; ++i) g_vfxTexSRV[i] = nullptr;

    int loadTexCnt = static_cast<int>(texCnt);
    for (int i = 0; i < loadTexCnt; ++i) {
        uint32_t tw = 0, th = 0, doff = 0, dsz = 0;
        size_t off = 16u + size_t(i) * 16u;
        std::memcpy(&tw,   buf.data() + off + 0,  4);
        std::memcpy(&th,   buf.data() + off + 4,  4);
        std::memcpy(&doff, buf.data() + off + 8,  4);
        std::memcpy(&dsz,  buf.data() + off + 12, 4);
        if (tw == 0 || th == 0 || size_t(doff) + size_t(dsz) > buf.size() || dsz != tw * th * 4u) {
            LogMsg("yamato_vfx_gpu.bin tex slot %d corrupt (%ux%u, %uB)", i, tw, th, dsz);
            return false;
        }
        D3D11_TEXTURE2D_DESC td{};
        td.Width            = tw;
        td.Height           = th;
        td.MipLevels        = 1;
        td.ArraySize        = 1;
        td.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage            = D3D11_USAGE_IMMUTABLE;
        td.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA tsd{buf.data() + doff, tw * 4u, 0};
        ID3D11Texture2D* tex = nullptr;
        if (FAILED(g_dev->CreateTexture2D(&td, &tsd, &tex)) || !tex) return false;
        HRESULT hr = g_dev->CreateShaderResourceView(tex, nullptr, &g_vfxAllSRVs[static_cast<size_t>(i)]);
        tex->Release();
        if (FAILED(hr)) return false;
        g_vfxAllW[static_cast<size_t>(i)] = tw;
        g_vfxAllH[static_cast<size_t>(i)] = th;
        if (i < VFX_TEX_COUNT) {
            g_vfxTexSRV[i] = g_vfxAllSRVs[static_cast<size_t>(i)];
        }
    }

    uint32_t sphereVerts = 0;
    for (uint32_t m = 0; m < meshCnt && m < 12u; ++m) {
        size_t moff = 16u + size_t(texCnt) * 16u + size_t(m) * 24u;
        uint32_t vCnt = 0, iCnt = 0, vOff = 0, vBytes = 0, iOff = 0, iBytes = 0;
        std::memcpy(&vCnt,   buf.data() + moff + 0,  4);
        std::memcpy(&iCnt,   buf.data() + moff + 4,  4);
        std::memcpy(&vOff,   buf.data() + moff + 8,  4);
        std::memcpy(&vBytes, buf.data() + moff + 12, 4);
        std::memcpy(&iOff,   buf.data() + moff + 16, 4);
        std::memcpy(&iBytes, buf.data() + moff + 20, 4);
        if (vCnt == 0 || iCnt == 0 || size_t(vOff) + size_t(vBytes) > buf.size() ||
            size_t(iOff) + size_t(iBytes) > buf.size()) {
            return false;
        }
        if (m == 0) {
            if (!CreateImmutableMeshPair(buf.data() + vOff, vBytes, buf.data() + iOff, iBytes, &g_vbJcSphere, &g_ibJcSphere)) {
                return false;
            }
            g_jcSphereIdx = iCnt;
            sphereVerts   = vCnt;
        } else if (m <= static_cast<uint32_t>(MAX_DEBRIS_MESHES)) {
            uint32_t di = m - 1;
            if (!CreateImmutableMeshPair(buf.data() + vOff, vBytes, buf.data() + iOff, iBytes, &g_vbDebris[di], &g_ibDebris[di])) {
                return false;
            }
            g_debrisIdxCnt[di] = iCnt;
        } else if (m == 9) {
            if (CreateImmutableMeshPair(buf.data() + vOff, vBytes, buf.data() + iOff, iBytes, &g_vbJcePipe, &g_ibJcePipe)) {
                g_jcePipeIdx = iCnt;
            }
        } else if (m == 10 || m == 11) {
            uint32_t ei = m - 10;
            if (CreateImmutableMeshPair(buf.data() + vOff, vBytes, buf.data() + iOff, iBytes, &g_vbJceElec[ei], &g_ibJceElec[ei])) {
                g_jceElecIdx[ei] = iCnt;
            }
        }
    }

    g_debrisReady = (meshCnt >= static_cast<uint32_t>(1 + MAX_DEBRIS_MESHES));
    g_vfxGpuReady = true;
    LogMsg("Loaded DMC5 VFX GPU bundle (YFX1): %d dynamic Capcom textures (base=%d) + jc_prim_sphere (%u verts, %u indices) + debris=%d",
           loadTexCnt, VFX_TEX_COUNT, sphereVerts, g_jcSphereIdx, g_debrisReady ? MAX_DEBRIS_MESHES : 0);
    return true;
}

bool LoadMirageBladeGpuAsset() {
    char path[MAX_PATH] = {};
    std::snprintf(path, sizeof(path), "%s\\mirage_blade_gpu.bin", g_modDir);
    FILE* fp = std::fopen(path, "rb");
    if (!fp) {
        LogMsg("mirage_blade_gpu.bin not found at %s", path);
        return false;
    }
    std::fseek(fp, 0, SEEK_END);
    long sz = std::ftell(fp);
    std::fseek(fp, 0, SEEK_SET);
    if (sz < 32 || sz > 16 * 1024 * 1024) { std::fclose(fp); return false; }
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    if (std::fread(buf.data(), 1, buf.size(), fp) != buf.size()) { std::fclose(fp); return false; }
    std::fclose(fp);

    if (std::memcmp(buf.data(), "MBG1", 4) != 0) return false;
    uint32_t vCnt = 0, iCnt = 0, texW = 0, texH = 0;
    std::memcpy(&vCnt, buf.data() + 4, 4);
    std::memcpy(&iCnt, buf.data() + 8, 4);
    std::memcpy(&texW, buf.data() + 12, 4);
    std::memcpy(&texH, buf.data() + 16, 4);

    size_t vBytes = size_t(vCnt) * sizeof(Vertex3D);
    size_t iBytes = size_t(iCnt) * sizeof(uint16_t);
    size_t tBytes = size_t(texW) * size_t(texH) * 4u;
    if (20u + vBytes + iBytes + tBytes > buf.size() || vCnt == 0 || iCnt == 0) return false;

    D3D11_BUFFER_DESC vbd{};
    vbd.ByteWidth = static_cast<UINT>(vBytes);
    vbd.Usage     = D3D11_USAGE_IMMUTABLE;
    vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vsd{buf.data() + 20, 0, 0};
    if (FAILED(g_dev->CreateBuffer(&vbd, &vsd, &g_vbBladeMesh))) return false;

    D3D11_BUFFER_DESC ibd{};
    ibd.ByteWidth = static_cast<UINT>(iBytes);
    ibd.Usage     = D3D11_USAGE_IMMUTABLE;
    ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA isd{buf.data() + 20 + vBytes, 0, 0};
    if (FAILED(g_dev->CreateBuffer(&ibd, &isd, &g_ibBladeMesh))) return false;

    D3D11_TEXTURE2D_DESC td{};
    td.Width            = texW;
    td.Height           = texH;
    td.MipLevels        = 1;
    td.ArraySize        = 1;
    td.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage            = D3D11_USAGE_IMMUTABLE;
    td.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA tsd{buf.data() + 20 + vBytes + iBytes, texW * 4, 0};
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(g_dev->CreateTexture2D(&td, &tsd, &tex))) return false;
    HRESULT hr = g_dev->CreateShaderResourceView(tex, nullptr, &g_srvBladeTex);
    tex->Release();
    if (FAILED(hr)) return false;

    g_bladeIdxCnt   = iCnt;
    g_bladeGpuReady = true;
    LogMsg("Loaded wp08_001 Mirage Blade 3D GPU mesh: %u verts, %u indices, %ux%u astral tex", vCnt, iCnt, texW, texH);
    return true;
}

bool EnsureD3DResources(IDXGISwapChain* sc) {
    if (!g_dev) {
        if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_dev))) || !g_dev)
            return false;
        g_dev->GetImmediateContext(&g_ctx);
        if (!g_ctx) return false;

        FnD3DCompile compile = ResolveD3DCompile();
        if (!compile) {
            LogMsg("D3DCompile not found!");
            return false;
        }

        auto compileVS = [&](const char* src, const char* entry, ID3D11VertexShader** outVS, ID3DBlob** outBlob) {
            ID3DBlob* err = nullptr;
            HRESULT hr = compile(src, std::strlen(src), nullptr, nullptr, nullptr, entry, "vs_4_0", 0, 0, outBlob, &err);
            if (FAILED(hr) || !*outBlob) {
                if (err) {
                    LogMsg("VS %s compile failed: %s", entry, reinterpret_cast<const char*>(err->GetBufferPointer()));
                    err->Release();
                }
                return false;
            }
            if (err) err->Release();
            return SUCCEEDED(g_dev->CreateVertexShader((*outBlob)->GetBufferPointer(), (*outBlob)->GetBufferSize(), nullptr, outVS));
        };
        auto compilePS = [&](const char* src, const char* entry, ID3D11PixelShader** outPS, const char* target = "ps_4_0") {
            ID3DBlob* b = nullptr; ID3DBlob* err = nullptr;
            HRESULT hr = compile(src, std::strlen(src), nullptr, nullptr, nullptr, entry, target, 0, 0, &b, &err);
            if (FAILED(hr) || !b) {
                if (err) {
                    LogMsg("PS %s compile failed: %s", entry, reinterpret_cast<const char*>(err->GetBufferPointer()));
                    err->Release();
                }
                return false;
            }
            if (err) err->Release();
            hr = g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, outPS);
            b->Release();
            return SUCCEEDED(hr);
        };

        // 1. 2D Shaders & VB
        ID3DBlob* b2d = nullptr;
        if (!compileVS(kShader2DSrc, "VS_2D", &g_vs2D, &b2d) || !compilePS(kShader2DSrc, "PS_2D", &g_ps2D))
            return false;
        D3D11_INPUT_ELEMENT_DESC ied2D[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        g_dev->CreateInputLayout(ied2D, 2, b2d->GetBufferPointer(), b2d->GetBufferSize(), &g_il2D);
        b2d->Release();

        D3D11_BUFFER_DESC bd2{};
        bd2.ByteWidth      = static_cast<UINT>(MAX_2D_VERTS * sizeof(Vertex2D));
        bd2.Usage          = D3D11_USAGE_DYNAMIC;
        bd2.BindFlags      = D3D11_BIND_VERTEX_BUFFER;
        bd2.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        g_dev->CreateBuffer(&bd2, nullptr, &g_vb2D);

        // 1b. DMC5 ui1008 Procedural Lock-On Ring Shader & CB
        {
            ID3DBlob* bLr = nullptr;
            if (compileVS(kShaderLockOnRingSrc, "VS_LockOnRing", &g_vsLockOnRing, &bLr) &&
                compilePS(kShaderLockOnRingSrc, "PS_LockOnRing", &g_psLockOnRing)) {
                D3D11_BUFFER_DESC cbl{};
                cbl.ByteWidth      = sizeof(LockOnRingCBData);
                cbl.Usage          = D3D11_USAGE_DYNAMIC;
                cbl.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
                cbl.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                g_dev->CreateBuffer(&cbl, nullptr, &g_cbLockOnRing);
                LogMsg("Compiled DMC5 ui1008 Lock-On Ring HLSL shader OK");
            } else {
                LogMsg("WARNING: Failed to compile kShaderLockOnRingSrc!");
            }
            if (bLr) bLr->Release();
        }

        // 2. 3D Blade Shaders & CB
        ID3DBlob* bBl = nullptr;
        if (compileVS(kShaderBlade3DSrc, "VS_Blade", &g_vsBlade, &bBl) &&
            compilePS(kShaderBlade3DSrc, "PS_Blade", &g_psBlade)) {
            D3D11_INPUT_ELEMENT_DESC iedBl[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
            };
            g_dev->CreateInputLayout(iedBl, 3, bBl->GetBufferPointer(), bBl->GetBufferSize(), &g_ilBlade);
            bBl->Release();

            D3D11_BUFFER_DESC cbd{};
            cbd.ByteWidth      = sizeof(BladeCBData);
            cbd.Usage          = D3D11_USAGE_DYNAMIC;
            cbd.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
            cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            g_dev->CreateBuffer(&cbd, nullptr, &g_cbBlade);

            D3D11_SAMPLER_DESC sd{};
            sd.Filter   = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
            sd.MaxLOD   = D3D11_FLOAT32_MAX;
            g_dev->CreateSamplerState(&sd, &g_sampLinear);

            sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            g_dev->CreateSamplerState(&sd, &g_sampClamp);

            LoadMirageBladeGpuAsset();
            LoadYamatoVfxGpuAsset();
        }

        // 3. 3D Color Rift Sphere & Ribbon Shaders
        ID3DBlob* bC3 = nullptr;
        if (compileVS(kShaderColor3DSrc, "VS_Col3D", &g_vsCol3D, &bC3) &&
            compilePS(kShaderColor3DSrc, "PS_Col3D", &g_psCol3D)) {
            D3D11_INPUT_ELEMENT_DESC iedC3[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            };
            g_dev->CreateInputLayout(iedC3, 2, bC3->GetBufferPointer(), bC3->GetBufferSize(), &g_ilCol3D);
            bC3->Release();

            D3D11_BUFFER_DESC vb3{};
            vb3.ByteWidth      = static_cast<UINT>(MAX_3D_LINE_V * sizeof(ColorVertex3D));
            vb3.Usage          = D3D11_USAGE_DYNAMIC;
            vb3.BindFlags      = D3D11_BIND_VERTEX_BUFFER;
            vb3.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            g_dev->CreateBuffer(&vb3, nullptr, &g_vbCol3D);

            D3D11_BUFFER_DESC cb3{};
            cb3.ByteWidth      = sizeof(World3DCBData);
            cb3.Usage          = D3D11_USAGE_DYNAMIC;
            cb3.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
            cb3.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            g_dev->CreateBuffer(&cb3, nullptr, &g_cbCol3D);
        }

        // 3b. DMC5 BackBuffer GrabPass Refraction Sphere Shader (reuses g_ilBlade Vertex3D layout!)
        {
            ID3DBlob* bJs = nullptr;
            if (compileVS(kShaderJcSphereSrc, "VS_JcSphere", &g_vsJcSphere, &bJs) &&
                compilePS(kShaderJcSphereSrc, "PS_JcSphere", &g_psJcSphere)) {
                D3D11_BUFFER_DESC cbj{};
                cbj.ByteWidth      = sizeof(JcSphereCBData);
                cbj.Usage          = D3D11_USAGE_DYNAMIC;
                cbj.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
                cbj.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                g_dev->CreateBuffer(&cbj, nullptr, &g_cbJcSphere);
                LogMsg("Compiled DMC5 JC GrabPass Refraction Sphere HLSL shader OK");
            } else {
                LogMsg("WARNING: Failed to compile kShaderJcSphereSrc!");
            }
            if (bJs) bJs->Release();
        }

        // 3c. DMC5 Capcom-Textured 3D/2D VFX Sprite Shader
        {
            ID3DBlob* bT3 = nullptr;
            if (compileVS(kShaderTex3DSrc, "VS_Tex3D", &g_vsTex3D, &bT3) &&
                compilePS(kShaderTex3DSrc, "PS_Tex3D", &g_psTex3D)) {
                D3D11_INPUT_ELEMENT_DESC iedT3[] = {
                    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                    {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
                    {"COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0},
                };
                g_dev->CreateInputLayout(iedT3, 3, bT3->GetBufferPointer(), bT3->GetBufferSize(), &g_ilTex3D);

                D3D11_BUFFER_DESC vbt{};
                vbt.ByteWidth      = static_cast<UINT>(MAX_TEX3D_V * sizeof(TexVertex3D));
                vbt.Usage          = D3D11_USAGE_DYNAMIC;
                vbt.BindFlags      = D3D11_BIND_VERTEX_BUFFER;
                vbt.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                g_dev->CreateBuffer(&vbt, nullptr, &g_vbTex3D);

                D3D11_BUFFER_DESC cbt{};
                cbt.ByteWidth      = sizeof(Tex3DCBData);
                cbt.Usage          = D3D11_USAGE_DYNAMIC;
                cbt.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
                cbt.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                g_dev->CreateBuffer(&cbt, nullptr, &g_cbTex3D);
                LogMsg("Compiled DMC5 Capcom-Textured VFX Quad HLSL shader OK");
            } else {
                LogMsg("WARNING: Failed to compile kShaderTex3DSrc!");
            }
            if (bT3) bT3->Release();
        }

        // 3d. Scene + 1P Depth Composite, Probe & 3D Glass Debris Shaders
        {
            ID3DBlob* bDc = nullptr;
            if (compileVS(kShaderDepthCompSrc, "VS_CompDepth", &g_vsDepthComp, &bDc) &&
                compilePS(kShaderDepthCompSrc, "PS_CompDepth", &g_psDepthComp)) {
                compilePS(kShaderDepthCompSrc,   "PS_ProbeDepth",      &g_psDepthProbe);
                compilePS(kShaderDepthCompSrc,   "PS_ProbeComposited", &g_psProbeComposited);
                compilePS(kShaderDepthCompMSSrc, "PS_CompDepthMS",     &g_psDepthCompMS,  "ps_4_1");
                compilePS(kShaderDepthCompMSSrc, "PS_ProbeDepthMS",    &g_psDepthProbeMS, "ps_4_1");
                D3D11_BUFFER_DESC cbd{};
                cbd.ByteWidth      = sizeof(DepthCompCBData);
                cbd.Usage          = D3D11_USAGE_DYNAMIC;
                cbd.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
                cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                g_dev->CreateBuffer(&cbd, nullptr, &g_cbDepthComp);
            } else {
                LogMsg("WARNING: Failed to compile kShaderDepthCompSrc!");
            }
            if (bDc) bDc->Release();

            D3D11_TEXTURE2D_DESC ptd{};
            ptd.Width            = 16;
            ptd.Height           = 9;
            ptd.MipLevels        = 1;
            ptd.ArraySize        = 1;
            ptd.Format           = DXGI_FORMAT_R32G32B32A32_FLOAT;
            ptd.SampleDesc.Count = 1;
            ptd.Usage            = D3D11_USAGE_DEFAULT;
            ptd.BindFlags        = D3D11_BIND_RENDER_TARGET;
            if (SUCCEEDED(g_dev->CreateTexture2D(&ptd, nullptr, &g_depthProbeTex)) && g_depthProbeTex) {
                g_dev->CreateRenderTargetView(g_depthProbeTex, nullptr, &g_depthProbeRTV);
                ptd.Usage          = D3D11_USAGE_STAGING;
                ptd.BindFlags      = 0;
                ptd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                g_dev->CreateTexture2D(&ptd, nullptr, &g_depthProbeStageTex);
            }

            ID3DBlob* bSh = nullptr;
            if (compileVS(kShaderGlassShardSrc, "VS_Shard", &g_vsShard, &bSh) &&
                compilePS(kShaderGlassShardSrc, "PS_Shard", &g_psShard)) {
                D3D11_BUFFER_DESC cbs{};
                cbs.ByteWidth      = sizeof(GlassShardCBData);
                cbs.Usage          = D3D11_USAGE_DYNAMIC;
                cbs.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
                cbs.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                g_dev->CreateBuffer(&cbs, nullptr, &g_cbShard);
            } else {
                LogMsg("WARNING: Failed to compile kShaderGlassShardSrc!");
            }
            if (bSh) bSh->Release();

            YamatoJceVfx::Init(g_dev, g_fnCompile);
            YamatoPortalVfx::Init(g_dev, g_fnCompile);

            float oneDepth = 1.0f;
            D3D11_TEXTURE2D_DESC ftd{};
            ftd.Width            = 1;
            ftd.Height           = 1;
            ftd.MipLevels        = 1;
            ftd.ArraySize        = 1;
            ftd.Format           = DXGI_FORMAT_R32_FLOAT;
            ftd.SampleDesc.Count = 1;
            ftd.Usage            = D3D11_USAGE_IMMUTABLE;
            ftd.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA fsd{&oneDepth, sizeof(float), 0};
            if (SUCCEEDED(g_dev->CreateTexture2D(&ftd, &fsd, &g_fallbackDepthTex)) && g_fallbackDepthTex) {
                g_dev->CreateShaderResourceView(g_fallbackDepthTex, nullptr, &g_fallbackDepthSRV);
            }
        }

        // 4. Blend, Rasterizer & Depth States
        D3D11_BLEND_DESC bld{};
        bld.RenderTarget[0].BlendEnable           = TRUE;
        bld.RenderTarget[0].SrcBlend              = D3D11_BLEND_SRC_ALPHA;
        bld.RenderTarget[0].DestBlend             = D3D11_BLEND_INV_SRC_ALPHA;
        bld.RenderTarget[0].BlendOp               = D3D11_BLEND_OP_ADD;
        bld.RenderTarget[0].SrcBlendAlpha         = D3D11_BLEND_ONE;
        bld.RenderTarget[0].DestBlendAlpha        = D3D11_BLEND_INV_SRC_ALPHA;
        bld.RenderTarget[0].BlendOpAlpha          = D3D11_BLEND_OP_ADD;
        bld.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        g_dev->CreateBlendState(&bld, &g_blendAlpha);

        bld.RenderTarget[0].DestBlend = D3D11_BLEND_ONE; // Pure Additive glow!
        g_dev->CreateBlendState(&bld, &g_blendAdd);

        bld.RenderTarget[0].SrcBlend  = D3D11_BLEND_ONE; // Premultiplied HDR alpha (DMC5 ui1008 lock-on ring!)
        bld.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        g_dev->CreateBlendState(&bld, &g_blendPremul);

        D3D11_RASTERIZER_DESC rsd{};
        rsd.FillMode = D3D11_FILL_SOLID;
        rsd.CullMode = D3D11_CULL_NONE;
        rsd.DepthClipEnable = TRUE;
        g_dev->CreateRasterizerState(&rsd, &g_rsNoCull);

        D3D11_DEPTH_STENCIL_DESC dsd{};
        dsd.DepthEnable = FALSE;
        g_dev->CreateDepthStencilState(&dsd, &g_dssNoDepth);

        dsd.DepthEnable    = TRUE;
        dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        dsd.DepthFunc      = D3D11_COMPARISON_LESS_EQUAL;
        g_dev->CreateDepthStencilState(&dsd, &g_dss3DReadWrite);

        dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        g_dev->CreateDepthStencilState(&dsd, &g_dss3DReadOnly);

        dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        dsd.DepthFunc      = D3D11_COMPARISON_ALWAYS;
        g_dev->CreateDepthStencilState(&dsd, &g_dssAlwaysDepthWrite);

        // 5. Crisp DX11 2D UI + CJK Typography Engine (Authentic DMC5 DT Gauge + Orb HUD + Upgrade UI)
        g_ui2D.Init(g_dev, g_ctx, compile);
    }

    if (!g_rtv) {
        DXGI_SWAP_CHAIN_DESC scDesc{};
        if (SUCCEEDED(sc->GetDesc(&scDesc)) && scDesc.OutputWindow) {
            YamatoUpgradeUI::BindWindow(scDesc.OutputWindow);
        }
        ID3D11Texture2D* bb = nullptr;
        if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb))) || !bb)
            return false;
        D3D11_TEXTURE2D_DESC desc{};
        bb->GetDesc(&desc);
        g_screenW     = static_cast<float>(std::max(1u, desc.Width));
        g_screenH     = static_cast<float>(std::max(1u, desc.Height));
        g_bbFormat    = desc.Format;
        g_bbSampleCnt = desc.SampleDesc.Count;
        g_dev->CreateRenderTargetView(bb, nullptr, &g_rtv);
        g_bbTex = bb;
        g_bbTex->AddRef();
        bb->Release();

        // Single-frame BackBuffer GrabPass texture (non-MSAA SRV for live screen-space glass refraction!)
        auto resolveTypedFmt = [](DXGI_FORMAT f) -> DXGI_FORMAT {
            if (f == DXGI_FORMAT_R8G8B8A8_TYPELESS)   return DXGI_FORMAT_R8G8B8A8_UNORM;
            if (f == DXGI_FORMAT_B8G8R8A8_TYPELESS)   return DXGI_FORMAT_B8G8R8A8_UNORM;
            if (f == DXGI_FORMAT_R10G10B10A2_TYPELESS) return DXGI_FORMAT_R10G10B10A2_UNORM;
            return f;
        };
        DXGI_FORMAT srvFmt = resolveTypedFmt(desc.Format);
        g_bbFormat  = srvFmt;
        g_rtvIsSrgb = (srvFmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || srvFmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
        D3D11_TEXTURE2D_DESC scd{};
        scd.Width            = desc.Width;
        scd.Height           = desc.Height;
        scd.MipLevels        = 1;
        scd.ArraySize        = 1;
        scd.Format           = desc.Format;
        scd.SampleDesc.Count = 1;
        scd.Usage            = D3D11_USAGE_DEFAULT;
        scd.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
        if (SUCCEEDED(g_dev->CreateTexture2D(&scd, nullptr, &g_sceneCopyTex)) && g_sceneCopyTex) {
            D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
            srvd.Format                    = srvFmt;
            srvd.ViewDimension             = D3D11_SRV_DIMENSION_TEXTURE2D;
            srvd.Texture2D.MostDetailedMip = 0;
            srvd.Texture2D.MipLevels       = 1;
            if (FAILED(g_dev->CreateShaderResourceView(g_sceneCopyTex, &srvd, &g_sceneCopySRV))) {
                SafeRelease(g_sceneCopyTex);
                LogMsg("WARNING: Failed to create BackBuffer GrabPass SRV (fmt=%u)", static_cast<unsigned>(desc.Format));
            } else {
                LogMsg("DX11 BackBuffer GrabPass ready: %ux%u fmt=%u srvFmt=%u msaa=%u",
                       desc.Width, desc.Height, static_cast<unsigned>(desc.Format),
                       static_cast<unsigned>(srvFmt), desc.SampleDesc.Count);
            }
        }

        // Single-sample R32_TYPELESS scene depth copy (read-only SRV) + matching working DSV
        D3D11_TEXTURE2D_DESC rtd{};
        rtd.Width            = desc.Width;
        rtd.Height           = desc.Height;
        rtd.MipLevels        = 1;
        rtd.ArraySize        = 1;
        rtd.Format           = DXGI_FORMAT_R32_TYPELESS;
        rtd.SampleDesc.Count = 1;
        rtd.Usage            = D3D11_USAGE_DEFAULT;
        rtd.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
        if (SUCCEEDED(g_dev->CreateTexture2D(&rtd, nullptr, &g_sceneDepthTex)) && g_sceneDepthTex) {
            D3D11_SHADER_RESOURCE_VIEW_DESC dsrv{};
            dsrv.Format                    = DXGI_FORMAT_R32_FLOAT;
            dsrv.ViewDimension             = D3D11_SRV_DIMENSION_TEXTURE2D;
            dsrv.Texture2D.MostDetailedMip = 0;
            dsrv.Texture2D.MipLevels       = 1;
            if (FAILED(g_dev->CreateShaderResourceView(g_sceneDepthTex, &dsrv, &g_sceneDepthSRV))) {
                SafeRelease(g_sceneDepthTex);
            }
        }

        D3D11_TEXTURE2D_DESC wtd = rtd;
        wtd.SampleDesc = desc.SampleDesc;
        wtd.BindFlags  = D3D11_BIND_DEPTH_STENCIL;
        if (SUCCEEDED(g_dev->CreateTexture2D(&wtd, nullptr, &g_workingDepthTex)) && g_workingDepthTex) {
            D3D11_DEPTH_STENCIL_VIEW_DESC wdsv{};
            wdsv.Format        = DXGI_FORMAT_D32_FLOAT;
            wdsv.ViewDimension = (desc.SampleDesc.Count > 1) ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
            if (FAILED(g_dev->CreateDepthStencilView(g_workingDepthTex, &wdsv, &g_workingDSV))) {
                SafeRelease(g_workingDepthTex);
            }
        }

        D3D11_TEXTURE2D_DESC dtd{};
        dtd.Width            = desc.Width;
        dtd.Height           = desc.Height;
        dtd.MipLevels        = 1;
        dtd.ArraySize        = 1;
        dtd.Format           = DXGI_FORMAT_D24_UNORM_S8_UINT;
        dtd.SampleDesc       = desc.SampleDesc;
        dtd.Usage            = D3D11_USAGE_DEFAULT;
        dtd.BindFlags        = D3D11_BIND_DEPTH_STENCIL;
        if (SUCCEEDED(g_dev->CreateTexture2D(&dtd, nullptr, &g_depthTex)) && g_depthTex) {
            g_dev->CreateDepthStencilView(g_depthTex, nullptr, &g_dsv);
        }
    }
    return g_rtv != nullptr;
}

// =========================================================================
// 2D Geometry Primitive Helpers
// =========================================================================
inline Vertex2D ToNdc(float px, float py, float r, float g, float b, float a) {
    return {(px / g_screenW) * 2.0f - 1.0f, 1.0f - (py / g_screenH) * 2.0f, r, g, b, a};
}

void PushTri2D(float x0, float y0, float x1, float y1, float x2, float y2,
               float r, float g, float b, float a) {
    if (g_verts2D.size() + 3 > MAX_2D_VERTS) return;
    g_verts2D.push_back(ToNdc(x0, y0, r, g, b, a));
    g_verts2D.push_back(ToNdc(x1, y1, r, g, b, a));
    g_verts2D.push_back(ToNdc(x2, y2, r, g, b, a));
}

void PushSkewQuad2D(float x, float y, float w, float h, float skewX,
                    float r, float g, float b, float a) {
    if (g_verts2D.size() + 6 > MAX_2D_VERTS) return;
    Vertex2D tl = ToNdc(x + skewX,     y,     r, g, b, a);
    Vertex2D tr = ToNdc(x + w + skewX, y,     r, g, b, a);
    Vertex2D br = ToNdc(x + w,         y + h, r, g, b, a);
    Vertex2D bl = ToNdc(x,             y + h, r, g, b, a);
    g_verts2D.push_back(tl); g_verts2D.push_back(tr); g_verts2D.push_back(br);
    g_verts2D.push_back(tl); g_verts2D.push_back(br); g_verts2D.push_back(bl);
}

void PushArcSpanCCW(float cx, float cy, float rInner, float rOuter,
                    float uStart, float uEnd, int steps,
                    float r, float g, float b, float a) {
    if (uEnd <= uStart + 1e-4f || steps < 1) return;
    for (int s = 0; s < steps; ++s) {
        if (g_verts2D.size() + 6 > MAX_2D_VERTS) break;
        float u0 = uStart + (uEnd - uStart) * (float(s) / float(steps));
        float u1 = uStart + (uEnd - uStart) * (float(s + 1) / float(steps));
        // u=0 is 12 o'clock (-pi/2), increasing u moves Counter-Clockwise (12 -> 9 -> 6 -> 3 -> 12)!
        float a0 = -0.5f * PI_F - TAU_F * u0;
        float a1 = -0.5f * PI_F - TAU_F * u1;
        float c0 = std::cos(a0), s0 = std::sin(a0);
        float c1 = std::cos(a1), s1 = std::sin(a1);

        Vertex2D i0 = ToNdc(cx + rInner * c0, cy + rInner * s0, r, g, b, a);
        Vertex2D o0 = ToNdc(cx + rOuter * c0, cy + rOuter * s0, r, g, b, a);
        Vertex2D o1 = ToNdc(cx + rOuter * c1, cy + rOuter * s1, r, g, b, a);
        Vertex2D i1 = ToNdc(cx + rInner * c1, cy + rInner * s1, r, g, b, a);
        g_verts2D.push_back(i0); g_verts2D.push_back(o0); g_verts2D.push_back(o1);
        g_verts2D.push_back(i0); g_verts2D.push_back(o1); g_verts2D.push_back(i1);
    }
}

void PushText2D(float x, float y, float sc, const char* txt, float r, float g, float b, float a) {
    if (!txt) return;
    float cx = x;
    for (const char* p = txt; *p; ++p) {
        const uint8_t* rows = LookupGlyph(*p);
        for (int ry = 0; ry < 7; ++ry) {
            uint8_t bits = rows[ry];
            if (!bits) continue;
            for (int rx = 0; rx < 5; ++rx) {
                if (bits & (1u << (4 - rx))) {
                    PushSkewQuad2D(cx + rx * sc, y + ry * sc, sc, sc, 0.0f, r, g, b, a);
                }
            }
        }
        cx += 6.0f * sc;
    }
}

bool ProjectWorldToScreen(const Mtx44& vp, const Vec3& w, float& outX, float& outY) {
    // Engine Mtx44 is column-major / standard clip transform (verified in dl1-hp-damage-numbers):
    float cx = vp.m[0][0] * w.x + vp.m[0][1] * w.y + vp.m[0][2] * w.z + vp.m[0][3];
    float cy = vp.m[1][0] * w.x + vp.m[1][1] * w.y + vp.m[1][2] * w.z + vp.m[1][3];
    float cw = vp.m[3][0] * w.x + vp.m[3][1] * w.y + vp.m[3][2] * w.z + vp.m[3][3];
    if (cw <= 0.10f) return false;
    float ndcX = cx / cw;
    float ndcY = cy / cw;
    if (ndcX < -1.35f || ndcX > 1.35f || ndcY < -1.35f || ndcY > 1.35f) return false;
    outX = (ndcX * 0.5f + 0.5f) * g_screenW;
    outY = (0.5f - ndcY * 0.5f) * g_screenH;
    return true;
}

// =========================================================================
// Build DMC5 Pure Graphical HUD:
//   1. Top-Left 10-Segment Purple DT Gauge
//   2. 12-Segment Counter-Clockwise Lock-On Reticle (EnemyGaugeGUI + LockOnMarkGUI)
//   3. Sheath Just-Release Blue-White Cross Star Glint
// =========================================================================
void BuildHud2D(const RenderFrameSnapshot& snap, bool gameplayOk, bool holdingYam) {
    float uiScale = g_screenH / 1080.0f;

    // 1. Authentic DMC5 Vergil DT Gauge is now rendered in Pass 2C via YamatoHudDmc5::DrawVergilDtGauge
    //    (using exact DMC5 Vergil DT textures from YFX1 slots 16+ with dynamic 3..10 rune capacity).

    // 2. Refined Yamato Just-Release Timing Cue (4 delicate corner micro-arcs + tiny cardinal ticks, ONLY during JR window)
    if (gameplayOk && holdingYam && snap.jrWindowActive) {
        float jrProg = std::max(0.0f, std::min(1.0f, snap.jrWindowProgress));
        float cx = g_screenW * 0.5f, cy = g_screenH * 0.5f;
        float cr = (22.0f - 8.5f * jrProg) * uiScale;
        float thick = 1.25f * uiScale;
        float arcA = 0.68f * (1.0f - 0.16f * jrProg);
        float cR = 0.48f + 0.34f * jrProg;
        float cG = 0.92f + 0.06f * jrProg;
        float cB = 1.00f;
        static const float kQuadCenters[4] = {0.125f, 0.375f, 0.625f, 0.875f};
        for (int q = 0; q < 4; ++q) {
            PushArcSpanCCW(cx, cy, cr, cr + thick, kQuadCenters[q] - 0.052f, kQuadCenters[q] + 0.052f, 6, cR, cG, cB, arcA);
        }
        // Subtle 4-point tsuba-style hairline diamond ticks at 0/90/180/270 deg
        float tickIn  = cr + 2.5f * uiScale;
        float tickOut = cr + 6.5f * uiScale;
        float halfW   = 0.85f * uiScale;
        float tickA   = arcA * (0.75f + 0.25f * jrProg);
        PushSkewQuad2D(cx - halfW, cy - tickOut, halfW * 2.0f, tickOut - tickIn, 0.0f, cR, cG, cB, tickA);
        PushSkewQuad2D(cx - halfW, cy + tickIn,  halfW * 2.0f, tickOut - tickIn, 0.0f, cR, cG, cB, tickA);
        PushSkewQuad2D(cx - tickOut, cy - halfW, tickOut - tickIn, halfW * 2.0f, 0.0f, cR, cG, cB, tickA);
        PushSkewQuad2D(cx + tickIn,  cy - halfW, tickOut - tickIn, halfW * 2.0f, 0.0f, cR, cG, cB, tickA);
    }

    // 3. DMC5 Lock-On Ring is now rendered in Pass 2B-LockOn via dedicated procedural HLSL shader
    //    (UI/Mesh/ui1008/Enemy_HP_Target_V2 + Noise_ALP.tex, see DrawLockOnRing2D).

}

// Render both languages through the same atlas. The old bitmap font was ASCII only.
void DrawLocalizedHud(const RenderFrameSnapshot& snap, bool gameplayOk) {
    using YamatoHudDmc5::UiColor;
    float s = g_screenH / 1080.0f;
    if (gameplayOk && snap.shrinePromptActive) {
        int vk = g_cfg.shrineInteractKeyVK;
        wchar_t key[] = L"[F]";
        if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) key[1] = wchar_t(vk);
        const auto action = UiText(L"拾取阎魔刀", L"TAKE YAMATO");
        float px = 21 * s;
        float offset = g_ui2D.MeasureTextW(key, px, true, false) + 14 * s;
        float width = offset + g_ui2D.MeasureTextW(action, px, true, false) + 36 * s;
        float x = (g_screenW - width) * 0.5f, y = g_screenH * 0.585f;
        g_ui2D.DrawAngularPanel(x, y, width, 42*s, 5*s, UiColor::FromHex(0x101A32, .94f),
            UiColor::FromHex(0x081124, .94f), UiColor::FromHex(0x48CFFF, .9f), UiColor::FromHex(0x78E8FF, 1));
        g_ui2D.DrawTextShadowW(x+18*s, y+9*s, px, key, UiColor::FromHex(0x68DEFF, 1), true, false);
        g_ui2D.DrawTextShadowW(x+18*s+offset, y+9*s, px, action, UiColor::FromHex(0xEFF6FF, 1), true, false);
    }
    if (!g_menuOpen) return;
    float x = 42*s, y = 120*s;
    g_ui2D.DrawRect(x, y, 460*s, 250*s, UiColor::FromHex(0x100B20, .94f));
    g_ui2D.DrawTextShadowW(x+14*s, y+12*s, 21*s, UiText(L"阎魔刀参数设置 (F9)", L"YAMATO SETTINGS (F9)"),
                           UiColor::FromHex(0xCB90FF, 1), true, false);
    wchar_t lines[6][96];
    std::swprintf(lines[0], 96, UiText(L"锁定环配色：%ls", L"Reticle: %ls"),
        g_cfg.reticleBlueTheme ? UiText(L"维吉尔深蓝", L"Vergil blue") : UiText(L"冰青", L"Ice cyan"));
    std::swprintf(lines[1], 96, UiText(L"幻影剑固定伤害：%.0f", L"Mirage Blade damage: %.0f"), g_cfg.mirageFixedDamage);
    std::swprintf(lines[2], 96, UiText(L"次元斩蓄力：%.0f 毫秒", L"JC charge time: %.0f ms"), g_cfg.jcChargeThresholdMs);
    std::swprintf(lines[3], 96, UiText(L"音效音量：%.0f%%", L"SFX volume: %.0f%%"), g_cfg.masterSfxVolume * 100);
    std::wcscpy(lines[4], UiText(L"[Enter] 补满魔人槽", L"[Enter] Refill DT"));
    std::wcscpy(lines[5], UiText(L"[Enter] 保存配置", L"[Enter] Save settings"));
    for (int r = 0; r < 6; ++r) {
        bool selected = r == g_menuRow;
        g_ui2D.DrawTextShadowW(x+(selected ? 26 : 16)*s, y+(48+30*r)*s, 18*s, lines[r],
            UiColor::FromHex(selected ? 0x66EEFF : 0xDDDDFF, 1), selected, false);
    }
}

// =========================================================================
// Build 3D Judgement Cut / Void Slash Spatial Rift Spheres & Mirage Tails
// =========================================================================
void Push3DTaperedRibbon(std::vector<ColorVertex3D>& dst, const Vec3& p0, const Vec3& p1,
                         const Vec3& camPos, float halfW0, float halfW1,
                         float r, float g, float bl, float a0, float a1) {
    if (dst.size() + 6 > MAX_3D_LINE_V) return;
    Vec3 seg = {p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
    float sl = std::sqrt(seg.x * seg.x + seg.y * seg.y + seg.z * seg.z);
    if (sl < 1e-4f) return;
    Vec3 mid = {(p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f, (p0.z + p1.z) * 0.5f};
    Vec3 view = {camPos.x - mid.x, camPos.y - mid.y, camPos.z - mid.z};
    Vec3 side = {seg.y * view.z - seg.z * view.y,
                 seg.z * view.x - seg.x * view.z,
                 seg.x * view.y - seg.y * view.x};
    float sdl = std::sqrt(side.x * side.x + side.y * side.y + side.z * side.z);
    if (sdl < 1e-4f) return;
    float invS = 1.0f / sdl;
    Vec3 nSide = {side.x * invS, side.y * invS, side.z * invS};
    Vec3 s0 = {nSide.x * halfW0, nSide.y * halfW0, nSide.z * halfW0};
    Vec3 s1 = {nSide.x * halfW1, nSide.y * halfW1, nSide.z * halfW1};

    ColorVertex3D v00{p0.x - s0.x, p0.y - s0.y, p0.z - s0.z, r, g, bl, a0};
    ColorVertex3D v01{p0.x + s0.x, p0.y + s0.y, p0.z + s0.z, r, g, bl, a0};
    ColorVertex3D v11{p1.x + s1.x, p1.y + s1.y, p1.z + s1.z, r, g, bl, a1};
    ColorVertex3D v10{p1.x - s1.x, p1.y - s1.y, p1.z - s1.z, r, g, bl, a1};
    dst.push_back(v00); dst.push_back(v01); dst.push_back(v11);
    dst.push_back(v00); dst.push_back(v11); dst.push_back(v10);
}

// 4-vertex lateral-feathered 3D curved hairline slash thread (outerL[a=0] -> coreL[a=peak] -> coreR[a=peak] -> outerR[a=0])
void Push3DSoftSlashRibbon(std::vector<ColorVertex3D>& dst,
                           const Vec3& p0, const Vec3& p1, const Vec3& bendDir, float bowAmp,
                           const Vec3& camPos, float coreHalfW, float outerHalfW,
                           float rCore, float gCore, float bCore,
                           float rWing, float gWing, float bWing,
                           float peakAlpha, float skewPow = 0.90f, float tVis0 = 0.0f, float tVis1 = 1.0f) {
    constexpr int SEG = 20;
    float span = tVis1 - tVis0;
    if (span <= 0.03f || dst.size() + size_t(SEG) * 18 > MAX_3D_LINE_V || peakAlpha <= 0.002f) return;

    Vec3 prevOL{}, prevCL{}, prevCR{}, prevOR{}, prevSide{0.0f, 0.0f, 0.0f};
    float prevACore = 0.0f;
    bool hasPrev = false;
    float safeOuterW = std::max(outerHalfW, coreHalfW * 1.35f);

    auto pushQuad = [&](const ColorVertex3D& q00, const ColorVertex3D& q01,
                        const ColorVertex3D& q11, const ColorVertex3D& q10) {
        dst.push_back(q00); dst.push_back(q01); dst.push_back(q11);
        dst.push_back(q00); dst.push_back(q11); dst.push_back(q10);
    };

    for (int i = 0; i <= SEG; ++i) {
        float tRel = float(i) / float(SEG);
        float t = tVis0 + tRel * span;
        float arc = std::sin(t * PI_F);
        float dArc = PI_F * std::cos(t * PI_F);
        Vec3 pt{
            p0.x + (p1.x - p0.x) * t + bendDir.x * (bowAmp * arc),
            p0.y + (p1.y - p0.y) * t + bendDir.y * (bowAmp * arc),
            p0.z + (p1.z - p0.z) * t + bendDir.z * (bowAmp * arc)
        };
        Vec3 tan{
            (p1.x - p0.x) + bendDir.x * (bowAmp * dArc),
            (p1.y - p0.y) + bendDir.y * (bowAmp * dArc),
            (p1.z - p0.z) + bendDir.z * (bowAmp * dArc)
        };
        Vec3 view = {camPos.x - pt.x, camPos.y - pt.y, camPos.z - pt.z};
        Vec3 side{
            tan.y * view.z - tan.z * view.y,
            tan.z * view.x - tan.x * view.z,
            tan.x * view.y - tan.y * view.x
        };
        float sl = std::sqrt(side.x * side.x + side.y * side.y + side.z * side.z);
        if (sl < 1e-4f) {
            side = hasPrev ? prevSide : Vec3{0.0f, 1.0f, 0.0f};
        } else {
            side = {side.x / sl, side.y / sl, side.z / sl};
            if (hasPrev && (side.x * prevSide.x + side.y * prevSide.y + side.z * prevSide.z) < 0.0f) {
                side = {-side.x, -side.y, -side.z};
            }
        }
        prevSide = side;

        float ts = std::pow(tRel, skewPow);
        float env = std::max(0.0f, std::sin(ts * PI_F));
        float wc = coreHalfW  * std::pow(env, 0.62f);
        float wo = safeOuterW * std::pow(env, 0.78f);
        float ac = peakAlpha  * std::pow(env, 0.80f);

        Vec3 curOL = {pt.x - side.x * wo, pt.y - side.y * wo, pt.z - side.z * wo};
        Vec3 curCL = {pt.x - side.x * wc, pt.y - side.y * wc, pt.z - side.z * wc};
        Vec3 curCR = {pt.x + side.x * wc, pt.y + side.y * wc, pt.z + side.z * wc};
        Vec3 curOR = {pt.x + side.x * wo, pt.y + side.y * wo, pt.z + side.z * wo};

        if (hasPrev) {
            // Left feathered wing (0 -> ac)
            pushQuad({prevOL.x, prevOL.y, prevOL.z, rWing, gWing, bWing, 0.0f},
                     {prevCL.x, prevCL.y, prevCL.z, rCore, gCore, bCore, prevACore},
                     {curCL.x,  curCL.y,  curCL.z,  rCore, gCore, bCore, ac},
                     {curOL.x,  curOL.y,  curOL.z,  rWing, gWing, bWing, 0.0f});
            // Center razor-bright spine (ac -> ac)
            pushQuad({prevCL.x, prevCL.y, prevCL.z, rCore, gCore, bCore, prevACore},
                     {prevCR.x, prevCR.y, prevCR.z, rCore, gCore, bCore, prevACore},
                     {curCR.x,  curCR.y,  curCR.z,  rCore, gCore, bCore, ac},
                     {curCL.x,  curCL.y,  curCL.z,  rCore, gCore, bCore, ac});
            // Right feathered wing (ac -> 0)
            pushQuad({prevCR.x, prevCR.y, prevCR.z, rCore, gCore, bCore, prevACore},
                     {prevOR.x, prevOR.y, prevOR.z, rWing, gWing, bWing, 0.0f},
                     {curOR.x,  curOR.y,  curOR.z,  rWing, gWing, bWing, 0.0f},
                     {curCR.x,  curCR.y,  curCR.z,  rCore, gCore, bCore, ac});
        }
        prevOL = curOL; prevCL = curCL; prevCR = curCR; prevOR = curOR;
        prevACore = ac;
        hasPrev = true;
    }
}

static inline float Hash01(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return float(x & 0x00FFFFFFu) / 16777216.0f;
}

static inline Vec3 Cross3(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

static inline Vec3 Norm3(const Vec3& v, const Vec3& fallback = {0.0f, 1.0f, 0.0f}) {
    float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (l < 1e-5f) return fallback;
    return {v.x / l, v.y / l, v.z / l};
}

static inline void ComputeCamBasis(const RenderFrameSnapshot& snap, Vec3& outR, Vec3& outU) {
    outR = Norm3(snap.camRight, {1.0f, 0.0f, 0.0f});
    Vec3 fwd = Norm3(snap.camFwd, {0.0f, 0.0f, 1.0f});
    // Guarantee right-handed screen Up pointing upward in world space
    Vec3 u1 = Norm3(Cross3(outR, fwd), {0.0f, 1.0f, 0.0f});
    Vec3 u2 = Norm3(Cross3(fwd, outR), {0.0f, 1.0f, 0.0f});
    outU = (u1.y >= u2.y) ? u1 : u2;
}

size_t GetBatchIdx(std::vector<Tex3DBatch>& list, int texSlot, int mode, bool additive, float auxParam = 0.0f) {
    for (size_t i = 0; i < list.size(); ++i) {
        const auto& b = list[i];
        if (b.texSlot == texSlot && b.mode == mode && b.additive == additive &&
            std::fabs(b.auxParam - auxParam) < 1e-4f) {
            return i;
        }
    }
    list.push_back({texSlot, mode, additive, auxParam, {}});
    return list.size() - 1;
}

void PushTexQuad3D(std::vector<TexVertex3D>& dst,
                   const Vec3& center, const Vec3& axisX, const Vec3& axisY,
                   float halfW, float halfH, float rotRad,
                   float u0, float v0, float u1, float v1,
                   float r, float g, float b, float a) {
    if (dst.size() + 6 > MAX_TEX3D_V || a <= 0.002f) return;
    float cs = std::cos(rotRad), sn = std::sin(rotRad);
    Vec3 rx = {(axisX.x * cs + axisY.x * sn) * halfW,
               (axisX.y * cs + axisY.y * sn) * halfW,
               (axisX.z * cs + axisY.z * sn) * halfW};
    Vec3 ry = {(-axisX.x * sn + axisY.x * cs) * halfH,
               (-axisX.y * sn + axisY.y * cs) * halfH,
               (-axisX.z * sn + axisY.z * cs) * halfH};

    Vec3 p00 = {center.x - rx.x + ry.x, center.y - rx.y + ry.y, center.z - rx.z + ry.z}; // top-left (u0,v0)
    Vec3 p10 = {center.x + rx.x + ry.x, center.y + rx.y + ry.y, center.z + rx.z + ry.z}; // top-right (u1,v0)
    Vec3 p11 = {center.x + rx.x - ry.x, center.y + rx.y - ry.y, center.z + rx.z - ry.z}; // bot-right (u1,v1)
    Vec3 p01 = {center.x - rx.x - ry.x, center.y - rx.y - ry.y, center.z - rx.z - ry.z}; // bot-left (u0,v1)

    dst.push_back({p00.x, p00.y, p00.z, u0, v0, r, g, b, a});
    dst.push_back({p10.x, p10.y, p10.z, u1, v0, r, g, b, a});
    dst.push_back({p11.x, p11.y, p11.z, u1, v1, r, g, b, a});
    dst.push_back({p00.x, p00.y, p00.z, u0, v0, r, g, b, a});
    dst.push_back({p11.x, p11.y, p11.z, u1, v1, r, g, b, a});
    dst.push_back({p01.x, p01.y, p01.z, u0, v1, r, g, b, a});
}

void PushTexQuad2D(std::vector<TexVertex3D>& dst,
                   float cx, float cy, float halfW, float halfH, float rotRad,
                   float r, float g, float b, float a) {
    if (dst.size() + 6 > MAX_TEX3D_V || a <= 0.002f) return;
    float cs = std::cos(rotRad), sn = std::sin(rotRad);
    auto toNdc3 = [&](float lx, float ly, float u, float v) -> TexVertex3D {
        float px = cx + (lx * cs - ly * sn);
        float py = cy + (lx * sn + ly * cs);
        return {(px / g_screenW) * 2.0f - 1.0f, 1.0f - (py / g_screenH) * 2.0f, 0.0f, u, v, r, g, b, a};
    };
    TexVertex3D v00 = toNdc3(-halfW, -halfH, 0.0f, 0.0f);
    TexVertex3D v10 = toNdc3( halfW, -halfH, 1.0f, 0.0f);
    TexVertex3D v11 = toNdc3( halfW,  halfH, 1.0f, 1.0f);
    TexVertex3D v01 = toNdc3(-halfW,  halfH, 0.0f, 1.0f);
    dst.push_back(v00); dst.push_back(v10); dst.push_back(v11);
    dst.push_back(v00); dst.push_back(v11); dst.push_back(v01);
}

// 4-vertex lateral-feathered straight radial needle filament (2 longitudinal segments x 3 lateral quads = 36 verts)
void Push3DSoftFilament(std::vector<ColorVertex3D>& dst, const Vec3& p0, const Vec3& p1,
                        const Vec3& camPos, float coreHalfW, float outerHalfW,
                        float rCore, float gCore, float bCore,
                        float rWing, float gWing, float bWing,
                        float peakAlpha) {
    if (dst.size() + 36 > MAX_3D_LINE_V || peakAlpha <= 0.002f) return;
    Vec3 seg = {p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
    float sl = std::sqrt(seg.x * seg.x + seg.y * seg.y + seg.z * seg.z);
    if (sl < 1e-4f) return;
    Vec3 mid = {(p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f, (p0.z + p1.z) * 0.5f};
    Vec3 view = {camPos.x - mid.x, camPos.y - mid.y, camPos.z - mid.z};
    Vec3 side = {seg.y * view.z - seg.z * view.y,
                 seg.z * view.x - seg.x * view.z,
                 seg.x * view.y - seg.y * view.x};
    float sdl = std::sqrt(side.x * side.x + side.y * side.y + side.z * side.z);
    if (sdl < 1e-4f) return;
    float invS = 1.0f / sdl;
    side = {side.x * invS, side.y * invS, side.z * invS};

    float wo = std::max(outerHalfW, coreHalfW * 1.4f);
    Vec3 sc = {side.x * coreHalfW, side.y * coreHalfW, side.z * coreHalfW};
    Vec3 so = {side.x * wo,        side.y * wo,        side.z * wo};

    auto pushQuad = [&](const ColorVertex3D& q00, const ColorVertex3D& q01,
                        const ColorVertex3D& q11, const ColorVertex3D& q10) {
        dst.push_back(q00); dst.push_back(q01); dst.push_back(q11);
        dst.push_back(q00); dst.push_back(q11); dst.push_back(q10);
    };

    ColorVertex3D mOL{mid.x - so.x, mid.y - so.y, mid.z - so.z, rWing, gWing, bWing, 0.0f};
    ColorVertex3D mCL{mid.x - sc.x, mid.y - sc.y, mid.z - sc.z, rCore, gCore, bCore, peakAlpha};
    ColorVertex3D mCR{mid.x + sc.x, mid.y + sc.y, mid.z + sc.z, rCore, gCore, bCore, peakAlpha};
    ColorVertex3D mOR{mid.x + so.x, mid.y + so.y, mid.z + so.z, rWing, gWing, bWing, 0.0f};
    ColorVertex3D tip0{p0.x, p0.y, p0.z, rWing, gWing, bWing, 0.0f};
    ColorVertex3D tip1{p1.x, p1.y, p1.z, rWing, gWing, bWing, 0.0f};

    // p0 -> mid
    pushQuad(tip0, tip0, mCL, mOL);
    pushQuad(tip0, tip0, mCR, mCL);
    pushQuad(tip0, tip0, mOR, mCR);
    // mid -> p1
    pushQuad(mOL, mCL, tip1, tip1);
    pushQuad(mCL, mCR, tip1, tip1);
    pushQuad(mCR, mOR, tip1, tip1);
}

// Pass 1 (Depth-Tested 3D World Space): Draw Burst Starburst + HDR Bloom Cloud + Diffraction Halo + Soft Filaments!
void Build3DDrawBurstAtAnchor(const RenderFrameSnapshot& snap, const Vec3& camR, const Vec3& camU, const Vec3& camF) {
    if (!g_vfxGpuReady || !snap.holdingYamato || !snap.hasValidWorldCamera) return;

    // Compact bridge [u = 0.00..0.10, max 0.26] + detect active sphere to avoid duplicate Mode 6 / central starburst stacking!
    float bridgeA = 0.0f;
    bool bridgePerf = false;
    bool sphereActive = false;
    if (!snap.spheres.empty()) {
        const auto& spNew = snap.spheres.back();
        if (spNew.ageSec >= 0.0f && spNew.ageSec < spNew.durationSec) {
            sphereActive = true;
            float uSp = spNew.ageSec / std::max(0.05f, spNew.durationSec);
            if (uSp < 0.10f) {
                float tB = 1.0f - (uSp / 0.10f);
                bridgeA = tB * tB * 0.26f;
                bridgePerf = (spNew.tier == 1 || spNew.tier == 2);
            }
        }
    }

    float rawA = std::max(g_state.jcDrawFlashAlpha, bridgeA);
    if (rawA <= 0.015f) return;

    float a     = std::min(1.0f, rawA);
    bool  perf  = g_state.jcDrawFlashPerfect || (bridgeA > g_state.jcDrawFlashAlpha && bridgePerf);
    float tProg = 1.0f - a;

    Vec3 burstPos{};
    if (snap.drawAnchorValid) {
        burstPos = snap.drawAnchorWorld;
    } else if (!snap.spheres.empty()) {
        burstPos = snap.spheres.back().center;
    } else if (snap.lockOn.active) {
        burstPos = snap.lockOn.targetChestPos;
    } else {
        burstPos = {snap.camPos.x + camF.x * 4.5f, snap.camPos.y + camF.y * 4.5f, snap.camPos.z + camF.z * 4.5f};
    }

    Vec3 dc{burstPos.x - snap.camPos.x, burstPos.y - snap.camPos.y, burstPos.z - snap.camPos.z};
    float dist = std::sqrt(dc.x * dc.x + dc.y * dc.y + dc.z * dc.z);
    if (dist < 0.8f) return;
    float Rburst = 1.25f * std::max(0.68f, std::min(2.25f, dist * (perf ? 0.24f : 0.17f))) * (0.78f + 0.34f * tProg);

    // 0. Hollow-core ice-cyan atmospheric halo (only before sphere spawns so it never double-stacks with sphere B0!)
    if (!sphereActive && g_vfxTexSRV[VFX_SMOKE_0002]) {
        size_t bloomIdx = GetBatchIdx(g_vfx3DBatches, VFX_SMOKE_0002, 6, true, -0.25f);
        PushTexQuad3D(g_vfx3DBatches[bloomIdx].verts, burstPos, camR, camU, Rburst * 1.45f, Rburst * 1.45f,
                      tProg * 0.40f, 0, 0, 1, 1,
                      0.12f, 0.78f, 1.00f, a * (perf ? 0.28f : 0.20f));
    }

    // 1. Crisp compact 3D starburst pinpoint (no 120px dead-white bulb, never overlaps 1P wrists/gloves!)
    float coreOverlapScale = sphereActive ? 0.55f : 1.0f;
    size_t glintIdx = GetBatchIdx(g_vfx3DBatches, VFX_LIGHT_GLINT_0005, 0, true);
    PushTexQuad3D(g_vfx3DBatches[glintIdx].verts, burstPos, camR, camU, Rburst * 0.52f, Rburst * 0.52f,
                  0.32f + tProg * 0.45f, 0, 0, 1, 1,
                  0.26f, 0.86f, 1.00f, a * (perf ? 0.50f : 0.40f) * coreOverlapScale);
    PushTexQuad3D(g_vfx3DBatches[glintIdx].verts, burstPos, camR, camU, Rburst * 0.20f, Rburst * 0.20f,
                  -0.25f + tProg * 0.20f, 0, 0, 1, 1,
                  0.84f, 0.98f, 1.00f, a * (perf ? 0.56f : 0.45f) * coreOverlapScale);

    // 1b. Dual micro-offset vivid gold-cyan diffraction comb halo (VFX_LIGHT_LENS_0002, aux=0.25f, combA=0.38..0.48!)
    if (a > 0.08f && g_vfxTexSRV[VFX_LIGHT_LENS_0002]) {
        float da = (a - 0.08f) / 0.92f;
        size_t combIdx = GetBatchIdx(g_vfx3DBatches, VFX_LIGHT_LENS_0002, 2, true, 0.25f);
        float baseRot = tProg * 0.35f;
        float combA = da * (perf ? 0.48f : 0.38f);
        PushTexQuad3D(g_vfx3DBatches[combIdx].verts, burstPos, camR, camU, Rburst * 1.18f, Rburst * 1.18f,
                      baseRot, 0, 0, 1, 1, 0.94f, 0.98f, 1.00f, combA);
        PushTexQuad3D(g_vfx3DBatches[combIdx].verts, burstPos, camR, camU, Rburst * 1.19f, Rburst * 1.19f,
                      baseRot + 0.045f, 0, 0, 1, 1, 0.90f, 0.97f, 1.00f, combA * 0.92f);
    }

    // 2. Diagonal dimensional draw whip crescent (Mode 4 normal ~1.08:1.0 aspect!) + soft lateral-feathered needle streak
    if (a > 0.12f) {
        float ca = (a - 0.12f) / 0.88f;
        size_t lensIdx = GetBatchIdx(g_vfx3DBatches, VFX_LIGHT_LENS_0042, 4, true);
        PushTexQuad3D(g_vfx3DBatches[lensIdx].verts, burstPos, camR, camU, Rburst * 1.16f, Rburst * 1.08f,
                      -0.55f + tProg * 1.25f, 0, 0, 1, 1, 0.72f, 0.95f, 1.00f, ca * 0.64f * coreOverlapScale);
    }

    float ang = perf ? -0.42f : 0.48f;
    Vec3 slashDir = Norm3({camR.x * std::cos(ang) + camU.x * std::sin(ang),
                           camR.y * std::cos(ang) + camU.y * std::sin(ang),
                           camR.z * std::cos(ang) + camU.z * std::sin(ang)});
    Vec3 p0{burstPos.x - slashDir.x * Rburst * 1.38f, burstPos.y - slashDir.y * Rburst * 1.38f, burstPos.z - slashDir.z * Rburst * 1.38f};
    Vec3 p1{burstPos.x + slashDir.x * Rburst * 1.38f, burstPos.y + slashDir.y * Rburst * 1.38f, burstPos.z + slashDir.z * Rburst * 1.38f};
    float coreW = Rburst * (perf ? 0.0062f : 0.0046f);
    Push3DSoftFilament(g_verts3DAdd, p0, p1, snap.camPos, coreW, coreW * 4.8f,
                       0.98f, 0.99f, 1.00f, 0.22f, 0.88f, 1.00f, a * 0.96f);

    if (perf && g_vfxTexSRV[VFX_ELECTRICAL_0001]) {
        size_t elecIdx = GetBatchIdx(g_vfx3DBatches, VFX_ELECTRICAL_0001, 0, true, 1.0f);
        int fr = int(tProg * 24.0f) & 63;
        int col = fr & 7, row = fr >> 3;
        PushTexQuad3D(g_vfx3DBatches[elecIdx].verts, burstPos, camR, camU, Rburst * 0.38f, Rburst * 0.38f,
                      tProg * 1.8f, float(col) / 8.0f, float(row) / 8.0f, float(col + 1) / 8.0f, float(row + 1) / 8.0f,
                      0.40f, 0.92f, 1.00f, a * 0.90f);
    }
}

void Build2DVfxFlares(const RenderFrameSnapshot& snap) {
    if (!g_vfxGpuReady) return;
    float uiScale = std::max(0.75f, std::min(1.60f, g_screenH / 1080.0f));

    // 1. (Removed) Legacy 4-strip flat-color JC vignette caused a visible hard-edged blue frame at night.

    // 2. 1P Hilt / Tsuba Glint & Vivid DMC5 Prismatic Diffraction Ring + Anamorphic Streak (strictly anchored to visible 1P hilt!)
    float hiltA = std::max(g_state.sheathFlashAlpha, g_state.jcClickFlashAlpha * 0.92f);
    if (snap.holdingYamato && hiltA > 0.02f && snap.hasValidWorldCamera && snap.hiltPosValid) {
        float sx = 0.0f, sy = 0.0f;
        if (ProjectWorldToScreen(snap.viewProj, snap.hiltWorldPos, sx, sy) &&
            sx >= 0.03f * g_screenW && sx <= 0.97f * g_screenW &&
            sy >= 0.03f * g_screenH && sy <= 0.97f * g_screenH) {
            // Vivid prismatic diffraction halo (light_lens_0025, 64..88px) + rainbow diffraction comb (light_lens_0002, 76..108px, aux=0.18f!)
            size_t haloIdx = GetBatchIdx(g_vfx2DBatches, VFX_LIGHT_LENS_0025, 2, true, 0.0f);
            float haloR = (64.0f + 24.0f * hiltA) * uiScale;
            PushTexQuad2D(g_vfx2DBatches[haloIdx].verts, sx, sy, haloR, haloR, (1.0f - hiltA) * 0.25f,
                          0.94f, 0.99f, 1.00f, hiltA * 0.80f);

            if (g_vfxTexSRV[VFX_LIGHT_LENS_0002]) {
                size_t combIdx = GetBatchIdx(g_vfx2DBatches, VFX_LIGHT_LENS_0002, 2, true, 0.18f);
                float combR = (76.0f + 32.0f * hiltA) * uiScale; // 152..216px vivid rainbow diffraction ring!
                PushTexQuad2D(g_vfx2DBatches[combIdx].verts, sx, sy, combR, combR, -(1.0f - hiltA) * 0.18f,
                              0.96f, 0.99f, 1.00f, hiltA * 0.78f);
            }

            // Crisp 4-point starburst & wide DMC5 anamorphic horizontal lens flare (halfW=220..280px, halfH=10..14px!)
            size_t glintIdx = GetBatchIdx(g_vfx2DBatches, VFX_LIGHT_GLINT_0005, 0, true, 0.0f);
            float sr = (68.0f + 30.0f * hiltA) * uiScale;
            PushTexQuad2D(g_vfx2DBatches[glintIdx].verts, sx, sy, sr, sr, (1.0f - hiltA) * 0.35f,
                          0.42f, 0.92f, 1.00f, hiltA * 0.92f);
            PushTexQuad2D(g_vfx2DBatches[glintIdx].verts, sx, sy, sr * 0.46f, sr * 0.46f, 0.0f,
                          0.98f, 1.00f, 1.00f, std::min(1.0f, hiltA * 0.98f));
            float streakHalfW = (220.0f + 60.0f * hiltA) * uiScale;
            float streakHalfH = (10.0f + 4.0f * hiltA) * uiScale;
            PushTexQuad2D(g_vfx2DBatches[glintIdx].verts, sx, sy, streakHalfW, streakHalfH, 0.0f,
                          0.34f, 0.90f, 1.00f, std::min(1.0f, 0.92f * hiltA + 0.08f * hiltA * hiltA));
            PushTexQuad2D(g_vfx2DBatches[glintIdx].verts, sx, sy, streakHalfW * 0.52f, streakHalfH * 0.42f, 0.0f,
                          0.96f, 0.99f, 1.00f, std::min(1.0f, hiltA * 0.98f));
        }
    }
}

struct SortedSphere {
    const DimensionalSphereVisual* sp;
    float camDistSq;
    float baseR;
    float orbR;
    float u;
};

int ResolveJjcStepTier(const DimensionalSphereVisual& sp) {
    // 0 = Normal, 1 = JJC #1, 2 = JJC #2, 3 = JJC #3 Finisher, 4 = Void Slash
    if (sp.tier == 3) return 4;
    if (sp.tier == 0) return 0;
    if (sp.tier == 2 || sp.chainStep >= 3) return 3;
    if (sp.chainStep == 2) return 2;
    return 1;
}

void ComputeClampedSphereRadiusPair(const RenderFrameSnapshot& snap, const Vec3& camU,
                                    const DimensionalSphereVisual& sp, float u,
                                    float& outBaseR, float& outOrbR) {
    bool isNormal   = (sp.tier == 0);
    bool isPerfect  = (sp.tier == 1 || sp.tier == 2);
    bool isFinisher = (sp.tier == 2);
    float visBase = sp.radius * (isNormal ? 0.86f : (isFinisher ? 0.98f : (isPerfect ? 0.92f : 0.90f)));

    // Screen-clamped peak radius BEFORE centripetal collapse (used by outward 3D debris & piercing slashes)
    float baseR = visBase;
    const Mtx44& vp = snap.viewProj;
    Vec3 top = {sp.center.x + camU.x * baseR, sp.center.y + camU.y * baseR, sp.center.z + camU.z * baseR};
    float y0 = vp.m[1][0] * sp.center.x + vp.m[1][1] * sp.center.y + vp.m[1][2] * sp.center.z + vp.m[1][3];
    float w0 = vp.m[3][0] * sp.center.x + vp.m[3][1] * sp.center.y + vp.m[3][2] * sp.center.z + vp.m[3][3];
    float y1 = vp.m[1][0] * top.x       + vp.m[1][1] * top.y       + vp.m[1][2] * top.z       + vp.m[1][3];
    float w1 = vp.m[3][0] * top.x       + vp.m[3][1] * top.y       + vp.m[3][2] * top.z       + vp.m[3][3];
    if (w0 > 0.20f && w1 > 0.20f) {
        float ndcRadiusY = std::fabs((y1 / w1) - (y0 / w0));
        float maxScreenFrac = isNormal ? 0.45f : (isFinisher ? 0.62f : (isPerfect ? 0.54f : 0.50f));
        if (ndcRadiusY > maxScreenFrac && ndcRadiusY > 1e-4f) {
            baseR *= (maxScreenFrac / ndcRadiusY);
        }
    }

    // Near-clip guard at point-blank range
    Vec3 dc = {snap.camPos.x - sp.center.x, snap.camPos.y - sp.center.y, snap.camPos.z - sp.center.z};
    float camDist = std::sqrt(dc.x * dc.x + dc.y * dc.y + dc.z * dc.z);
    if (camDist < baseR * 1.12f) {
        baseR *= std::max(0.25f, (camDist - 0.25f) / std::max(0.25f, baseR * 1.12f));
    }

    // Broad dramatic implosion curve: holds grand scale, then contracts smoothly to 0.24x (never a tiny 0.12x marble!)
    float scale = 1.0f;
    if (isNormal) {
        if (u < 0.08f)      scale = 0.66f + 0.34f * (u / 0.08f);
        else if (u < 0.50f) scale = 1.00f + 0.05f * ((u - 0.08f) / 0.42f);
        else {
            float ti = std::min(1.0f, (u - 0.50f) / 0.50f);
            scale = 0.24f + 0.80f * std::pow(1.0f - ti, 1.35f);
        }
    } else if (isPerfect) {
        if (u < 0.07f)      scale = 0.70f + 0.30f * (u / 0.07f);
        else if (u < 0.48f) scale = 1.00f + 0.08f * ((u - 0.07f) / 0.41f);
        else {
            float ti = std::min(1.0f, (u - 0.48f) / 0.52f);
            scale = 0.24f + 0.84f * std::pow(1.0f - ti, 1.35f);
        }
    } else {
        float grow = std::min(1.0f, u * 6.0f);
        float ti   = (u < 0.50f) ? 0.0f : std::min(1.0f, (u - 0.50f) / 0.50f);
        scale = (0.58f + 0.42f * grow) * (0.24f + 0.76f * std::pow(1.0f - ti, 1.35f));
    }

    outBaseR = baseR;
    outOrbR  = baseR * scale;
}

void BuildMirageBladeTrails(const RenderFrameSnapshot& snap) {
    if (!snap.hasValidWorldCamera) return;
    for (const auto& b : snap.blades) {
        if (b.occluded || !b.trailOn || b.alpha <= 0.02f) continue;
        Vec3 tailEnd = {b.pos.x - b.fwd.x * 0.95f, b.pos.y - b.fwd.y * 0.95f, b.pos.z - b.fwd.z * 0.95f};
        Push3DTaperedRibbon(g_verts3DAdd, tailEnd, b.pos, snap.camPos, 0.0f, 0.042f,
                            0.22f, 0.80f, 1.00f, 0.0f, 0.58f * b.alpha);
    }
}

void BuildSphereLocalVfx(const RenderFrameSnapshot& snap, const Vec3& camR, const Vec3& camU, const Vec3& camF,
                         const DimensionalSphereVisual& sp, float baseR, float orbR, float u,
                         std::vector<Tex3DBatch>& outTex,
                         std::vector<ColorVertex3D>& outAlpha,
                         std::vector<ColorVertex3D>& outAdd) {
    (void)outAlpha;
    uint32_t seed   = sp.seed ? sp.seed : 1337u;
    int stepTier    = ResolveJjcStepTier(sp);
    bool isNormal   = (stepTier == 0);
    bool isPerfect  = (stepTier >= 1 && stepTier <= 3);
    bool isFinisher = (stepTier == 3);
    bool isVoid     = (stepTier == 4);
    float R         = orbR;

    // Helper: construct orthonormal 3D tilted plane basis (e1 _|_ e2, |sinDepth| up to 0.90 for steep 3D foreshortening)
    auto makeTiltedBasis = [&](float tiltAng, float signedDepth, Vec3& e1, Vec3& e2) {
        float ca = std::cos(tiltAng), sa = std::sin(tiltAng);
        e1 = Norm3({camR.x * ca + camU.x * sa,
                    camR.y * ca + camU.y * sa,
                    camR.z * ca + camU.z * sa});
        Vec3 upInPlane = {-camR.x * sa + camU.x * ca,
                          -camR.y * sa + camU.y * ca,
                          -camR.z * sa + camU.z * ca};
        float sinD = std::max(-0.90f, std::min(0.90f, signedDepth));
        float cosD = std::sqrt(std::max(0.04f, 1.0f - sinD * sinD));
        e2 = Norm3({upInPlane.x * cosD + camF.x * sinD,
                    upInPlane.y * cosD + camF.y * sinD,
                    upInPlane.z * cosD + camF.z * sinD});
    };

    // A1. High-Frequency Intersecting Hairline Cut Threads (12/18/24/30 threads, razor white core + wide ice-cyan glow wings!)
    {
        int nThreads = isNormal ? 12 : (isFinisher ? 30 : ((stepTier == 2) ? 24 : 18));
        float winLen = isNormal ? 0.28f : 0.26f;
        float maxSpanStart = 0.70f - winLen;

        for (int c = 0; c < nThreads; ++c) {
            uint32_t cid = seed * 73u + uint32_t(c) * 19u;
            float h0 = Hash01(cid + 5u), h1 = Hash01(cid + 1u), h2 = Hash01(cid + 2u), h3 = Hash01(cid + 3u);
            float fracIdx = (nThreads > 1) ? (float(c) / float(nThreads - 1)) : 0.0f;
            float u0 = 0.02f + fracIdx * (maxSpanStart - 0.02f) * 0.92f + h0 * 0.032f;
            float u1 = std::min(0.70f, u0 + winLen);
            if (u < u0 || u > u1) continue;

            float wu = (u - u0) / std::max(0.02f, u1 - u0);
            float tVis1 = std::min(1.0f, 0.28f + (wu / 0.38f) * 0.72f);
            float tVis0 = (wu < 0.26f) ? 0.0f : std::min(0.88f, ((wu - 0.26f) / 0.74f) * 0.88f);
            float wEnv = (wu < 0.12f) ? (wu / 0.12f) : ((wu < 0.52f) ? 1.0f : std::max(0.0f, (1.0f - wu) / 0.48f));

            float ang  = float(c) * 1.17f + (h1 - 0.5f) * 0.90f;
            float elev = (h2 - 0.5f) * 0.92f;
            Vec3 slashDir = Norm3({
                (camR.x * std::cos(ang) + camU.x * std::sin(ang)) * std::cos(elev) + camF.x * std::sin(elev),
                (camR.y * std::cos(ang) + camU.y * std::sin(ang)) * std::cos(elev) + camF.y * std::sin(elev),
                (camR.z * std::cos(ang) + camU.z * std::sin(ang)) * std::cos(elev) + camF.z * std::sin(elev)
            });
            Vec3 perp = Norm3(Cross3(slashDir, camF), camU);

            float rShell = 0.34f * baseR + 0.66f * R;
            float offNorm = (h3 - 0.5f) * rShell * 0.78f;
            float depthOff = (h0 - 0.5f) * rShell * 0.38f;
            float halfLen = rShell * (1.08f + 0.20f * h2); // slices boldly through 1.08..1.28 * R!
            Vec3 midOff{
                sp.center.x + perp.x * offNorm + camF.x * depthOff,
                sp.center.y + perp.y * offNorm + camF.y * depthOff,
                sp.center.z + perp.z * offNorm + camF.z * depthOff
            };
            Vec3 p0{midOff.x - slashDir.x * halfLen, midOff.y - slashDir.y * halfLen, midOff.z - slashDir.z * halfLen};
            Vec3 p1{midOff.x + slashDir.x * halfLen, midOff.y + slashDir.y * halfLen, midOff.z + slashDir.z * halfLen};
            if (c & 1) std::swap(p0, p1);

            float bowAmp  = rShell * ((c & 1) ? 1.0f : -1.0f) * (0.15f + 0.21f * h2);
            float skewPow = (c & 1) ? 0.82f : 1.14f;
            float wingTrim = isFinisher ? 0.88f : ((stepTier == 2) ? 0.92f : 1.00f);
            float coreW   = baseR * (0.0030f + 0.0022f * h2); // 0.0030..0.0052 * baseR bright razor spine
            float wingW   = baseR * (0.0180f + 0.0100f * h1) * wingTrim; // Normal 100% intact, JJC2/3 gently trimmed 8-12%
            float rw = isVoid ? 0.38f : 0.14f;
            float gw = isVoid ? 0.54f : 0.84f;
            float peakA = (isFinisher ? 1.00f : (isPerfect ? 0.98f : 0.96f)) * wEnv;
            Push3DSoftSlashRibbon(outAdd, p0, p1, perp, bowAmp, snap.camPos,
                                  coreW, wingW,
                                  0.98f, 1.00f, 1.00f,
                                  rw, gw, 1.00f,
                                  peakA, skewPow, tVis0, tVis1);
        }
    }

    // B1. Outer Corona Radial Light Filaments (36/48/56/68 rays, u < 0.46, rMin=0.56..0.80R -> rMax=1.25..1.65R!)
    if (u < 0.46f) {
        float ru = u / 0.46f;
        float rFade = (ru < 0.12f) ? (ru / 0.12f) : std::pow(std::max(0.0f, (1.0f - ru) / 0.88f), 1.12f);
        int nRays = isNormal ? 36 : (isFinisher ? 68 : ((stepTier == 2) ? 56 : 48));
        float rayPeak = isFinisher ? 0.92f : ((stepTier == 2) ? 0.88f : (isPerfect ? 0.84f : 0.78f));
        for (int r = 0; r < nRays; ++r) {
            uint32_t rid = seed * 61u + uint32_t(r) * 19u;
            float h1 = Hash01(rid + 1u), h2 = Hash01(rid + 2u), h3 = Hash01(rid + 3u);
            float ang = (float(r) / float(nRays)) * TAU_F + (h1 - 0.5f) * 0.15f + ru * 0.16f * ((r & 1) ? 1.0f : -1.0f);
            float elev = (h2 - 0.5f) * 1.08f;
            Vec3 dir = Norm3({
                (camR.x * std::cos(ang) + camU.x * std::sin(ang)) * std::cos(elev) + camF.x * std::sin(elev),
                (camR.y * std::cos(ang) + camU.y * std::sin(ang)) * std::cos(elev) + camF.y * std::sin(elev),
                (camR.z * std::cos(ang) + camU.z * std::sin(ang)) * std::cos(elev) + camF.z * std::sin(elev)
            });
            float rMin = R * (0.56f + 0.24f * h3);
            float rMax = R * (1.25f + 0.35f * h1 + 0.05f * ru);
            Vec3 p0 = {sp.center.x + dir.x * rMin, sp.center.y + dir.y * rMin, sp.center.z + dir.z * rMin};
            Vec3 p1 = {sp.center.x + dir.x * rMax, sp.center.y + dir.y * rMax, sp.center.z + dir.z * rMax};
            Push3DSoftFilament(outAdd, p0, p1, snap.camPos,
                               baseR * 0.0018f, baseR * 0.0085f,
                               0.96f, 0.99f, 1.00f,
                               0.22f, 0.88f, 1.00f,
                               rayPeak * rFade * (0.72f + 0.28f * h2));
        }
    }

    if (!g_vfxGpuReady) return;

    // B0. Toroidal / Low-Center-Peak HDR Ice-Cyan Atmospheric Bloom Halo (Mode 6, u=0.00..0.56, zero pre-shatter grey-disc surge!)
    if (u < 0.56f) {
        float bloomEnv = (u < 0.06f) ? (u / 0.06f)
                       : ((u < 0.28f) ? 1.0f : std::pow(std::max(0.0f, (0.56f - u) / 0.28f), 1.15f));
        int bloomTex = g_vfxTexSRV[VFX_SMOKE_0002] ? VFX_SMOKE_0002 : VFX_LIGHT_GLINT_0005;
        if (bloomEnv > 0.005f && g_vfxTexSRV[bloomTex]) {
            size_t bloomOuterIdx = GetBatchIdx(outTex, bloomTex, 6, true,  0.125f); // centerFloor = 0.20
            size_t bloomInnerIdx = GetBatchIdx(outTex, bloomTex, 6, true, -1.375f); // centerFloor = 0.00 (hollow!)
            float rotBase = Hash01(seed * 19u + 7u) * TAU_F;
            float outerPeak = isFinisher ? 0.32f : ((stepTier == 2) ? 0.29f : (isPerfect ? 0.26f : 0.22f));
            float innerPeak = isFinisher ? 0.20f : ((stepTier == 2) ? 0.18f : (isPerfect ? 0.16f : 0.14f));
            float outerR = R * 1.68f;
            float innerR = R * 1.48f;
            float orCol = isVoid ? 0.16f : 0.10f;
            float ogCol = isVoid ? 0.62f : 0.74f;
            PushTexQuad3D(outTex[bloomOuterIdx].verts, sp.center, camR, camU, outerR, outerR, rotBase + u * 0.52f,
                          0, 0, 1, 1, orCol, ogCol, 1.00f, outerPeak * bloomEnv);
            PushTexQuad3D(outTex[bloomInnerIdx].verts, sp.center, camR, camU, innerR, innerR, -rotBase * 0.7f - u * 0.40f,
                          0, 0, 1, 1, 0.22f, 0.86f, 1.00f, innerPeak * bloomEnv);
        }
    }

    // A2. Capcom Main 3D High-Inclination Saturated Prism Slash Rings (3/4/5/6 rings, sp=0.044..0.064, dark backing + HDR Bloom sub-ring!)
    if (u <= 0.72f && g_vfxTexSRV[VFX_LIGHT_RING_0009]) {
        int nRings = isNormal ? 3 : (isFinisher ? 6 : ((stepTier == 2) ? 5 : 4));
        float ringWin = isNormal ? 0.44f : 0.42f;
        float ringStep = (nRings > 1) ? ((0.68f - ringWin) / float(nRings - 1)) : 0.0f;
        float spDisp = isNormal ? 0.044f : (isFinisher ? 0.064f : 0.054f);
        size_t ringDarkIdx  = GetBatchIdx(outTex, VFX_LIGHT_RING_0009, 3, false, 1.0f);
        size_t ringBloomIdx = GetBatchIdx(outTex, VFX_LIGHT_RING_0009, 5, true, -1.0f);
        size_t ringAddIdx   = GetBatchIdx(outTex, VFX_LIGHT_RING_0009, 5, true,  spDisp);
        float shellTrack = 0.34f * baseR + 0.66f * R;

        for (int k = 0; k < nRings; ++k) {
            float u0 = float(k) * ringStep * 0.88f;
            float u1 = std::min(0.72f, u0 + ringWin);
            if (u < u0 || u > u1) continue;

            float wu = (u - u0) / std::max(0.02f, u1 - u0);
            float rEnv = (wu < 0.13f) ? (wu / 0.13f) : std::pow(std::max(0.0f, (1.0f - wu) / 0.87f), 1.12f);

            uint32_t kid = seed * 37u + uint32_t(k) * 29u;
            float h1 = Hash01(kid + 1u), h2 = Hash01(kid + 2u), h3 = Hash01(kid + 3u);
            float tiltAng = (k == 0) ? (0.58f + (h1 - 0.5f) * 0.42f)
                          : ((k == 1) ? (1.78f + (h1 - 0.5f) * 0.45f)
                                      : (float(k) * 1.14f + (h1 - 0.5f) * 0.68f + 0.45f));
            float absDep = (k == 0) ? (0.52f + 0.14f * h2)
                         : ((k == 1) ? (0.76f + 0.12f * h2)
                                     : (0.48f + 0.40f * h2)); // [0.48..0.88] dramatic 3D foreshortening!
            float sinDep = ((k & 1) ? 1.0f : -1.0f) * absDep;
            Vec3 e1{}, e2{};
            makeTiltedBasis(tiltAng, sinDep, e1, e2);

            float radMul = (k == 0) ? (1.26f + 0.12f * h3)
                         : ((k == 1) ? (1.02f + 0.16f * h3)
                         : ((k == 2) ? (0.86f + 0.14f * h3)
                                     : (0.90f + 0.48f * h3))); // [0.86x..1.38x] staggered slash radii!
            float halfR = shellTrack * radMul;
            float spinSign = (k & 1) ? -1.0f : 1.0f;
            float rot = h3 * TAU_F + wu * (4.5f + 1.3f * h1) * spinSign;

            // First 3 main arcs carry heavy deep indigo-violet negative-space tear backing (1.08..1.16x, darkPeak 0.58/0.66/0.74)
            if (k < 3) {
                float darkPeak = isFinisher ? 0.74f : (isPerfect ? 0.66f : 0.58f);
                float darkScale = 1.08f + 0.04f * float(k);
                PushTexQuad3D(outTex[ringDarkIdx].verts, sp.center, e1, e2,
                              halfR * darkScale, halfR * darkScale, rot - 0.16f * spinSign,
                              0, 0, 1, 1,
                              0.012f, 0.018f, 0.065f, darkPeak * rEnv);
                if (k < 2) {
                    PushTexQuad3D(outTex[ringDarkIdx].verts, sp.center, e1, e2,
                                  halfR * (darkScale + 0.035f), halfR * (darkScale + 0.035f), rot - 0.22f * spinSign,
                                  0, 0, 1, 1,
                                  0.055f, 0.014f, 0.085f, darkPeak * 0.42f * rEnv);
                }
            }

            // First 2 main arcs carry a 1.03x wide feathered ice-cyan neon HDR Bloom sub-ring (alpha 0.34..0.44)
            if (k < 2) {
                float bloomPeak = isFinisher ? 0.44f : (isPerfect ? 0.39f : 0.34f);
                PushTexQuad3D(outTex[ringBloomIdx].verts, sp.center, e1, e2,
                              halfR * 1.03f, halfR * 1.03f, rot,
                              0, 0, 1, 1,
                              0.16f, 0.82f, 1.00f, bloomPeak * rEnv);
            }

            float addPeak = isFinisher ? 0.98f : (isPerfect ? 0.92f : 0.86f);
            PushTexQuad3D(outTex[ringAddIdx].verts, sp.center, e1, e2,
                          halfR, halfR, rot,
                          0, 0, 1, 1,
                          isVoid ? 0.84f : 0.98f, 0.99f, 1.00f, addPeak * rEnv);
        }
    }

    // A3. Capcom Multi-Track Swept Wind-Slash Crescents (VFX_LIGHT_LENS_0042, 3/4/5 tracks, u <= 0.66, cAlpha 0.72/0.82/0.92!)
    if (u <= 0.66f && g_vfxTexSRV[VFX_LIGHT_LENS_0042]) {
        int nCres = isNormal ? 3 : (isFinisher ? 5 : 4);
        size_t cresIdx = GetBatchIdx(outTex, VFX_LIGHT_LENS_0042, 4, true, 0.0f);
        float shellTrack = 0.32f * baseR + 0.68f * R;

        for (int m = 0; m < nCres; ++m) {
            float u0 = float(m) * 0.085f;
            float u1 = std::min(0.66f, u0 + 0.38f);
            if (u < u0 || u > u1) continue;

            float wu = (u - u0) / std::max(0.02f, u1 - u0);
            float cEnv = (wu < 0.14f) ? (wu / 0.14f) : std::pow(std::max(0.0f, (1.0f - wu) / 0.86f), 1.16f);
            uint32_t mid = seed * 83u + uint32_t(m) * 31u;
            float h1 = Hash01(mid + 1u), h2 = Hash01(mid + 2u), h3 = Hash01(mid + 3u);
            float tiltAng = -0.64f + float(m) * 1.18f + (h1 - 0.5f) * 0.55f;
            float sinDep  = ((m & 1) ? -1.0f : 1.0f) * (0.44f + 0.36f * h2);
            Vec3 e1{}, e2{};
            makeTiltedBasis(tiltAng, sinDep, e1, e2);

            float scaleMul = 0.96f + 0.24f * h3;
            float rot = h3 * TAU_F + wu * 4.0f * ((m & 1) ? 1.0f : -1.0f);
            float cAlpha = (isFinisher ? 0.92f : (isPerfect ? 0.82f : 0.72f)) * cEnv;
            PushTexQuad3D(outTex[cresIdx].verts, sp.center, e1, e2,
                          shellTrack * 1.18f * scaleMul, shellTrack * 1.10f * scaleMul, rot,
                          0, 0, 1, 1,
                          0.72f, 0.95f, 1.00f, cAlpha);
        }
    }

    // B2. Outer Vivid Gold-Cyan Micro-Iridescent Diffraction Comb Ring (VFX_LIGHT_LENS_0002, u < 0.56, combR = 1.42*R, aux = 0.22!)
    if (u < 0.56f && g_vfxTexSRV[VFX_LIGHT_LENS_0002]) {
        float du = u / 0.56f;
        float dEnv = (du < 0.14f) ? (du / 0.14f) : std::pow(std::max(0.0f, (1.0f - du) / 0.86f), 1.20f);
        size_t combIdx = GetBatchIdx(outTex, VFX_LIGHT_LENS_0002, 2, true, 0.22f);
        float baseRot = Hash01(seed * 17u + 3u) * TAU_F + du * 0.32f;
        float combR = 1.42f * R; // places rUV=0.44..0.81 cleanly at 0.62..1.15*R outside center!
        float combPeak = (isFinisher ? 0.52f : (isPerfect ? 0.44f : 0.36f)) * dEnv;
        PushTexQuad3D(outTex[combIdx].verts, sp.center, camR, camU, combR, combR, baseRot,
                      0, 0, 1, 1, 0.96f, 0.99f, 1.00f, combPeak);
        PushTexQuad3D(outTex[combIdx].verts, sp.center, camR, camU, combR * 1.010f, combR * 1.010f, baseRot + 0.045f,
                      0, 0, 1, 1, 0.92f, 0.98f, 1.00f, combPeak * 0.92f);
    }

    // C. High-Sharpness Crackling Lightning Arcs (VFX_ELECTRICAL_0001, 3/5/7/9 bolts, u<=0.50..0.78, sz=0.26..0.44*baseR!)
    float elecEnd = isNormal ? 0.50f : (isFinisher ? 0.78f : ((stepTier == 2) ? 0.73f : 0.68f));
    if (u >= 0.02f && u <= elecEnd && g_vfxTexSRV[VFX_ELECTRICAL_0001]) {
        float eu = (u - 0.02f) / std::max(0.05f, elecEnd - 0.02f);
        float eEnv = std::sin(eu * PI_F);
        int nBolts = isNormal ? 3 : (isFinisher ? 9 : ((stepTier == 2) ? 7 : 5));
        size_t elecIdx = GetBatchIdx(outTex, VFX_ELECTRICAL_0001, 0, true, 1.0f);
        float boltAlpha = (isNormal ? 0.82f : (isFinisher ? 1.00f : ((stepTier == 2) ? 0.94f : 0.88f))) * eEnv;
        for (int b = 0; b < nBolts; ++b) {
            uint32_t bid = seed * 43u + uint32_t(b) * 23u + uint32_t(int(u * 26.0f)) * 7u;
            float h1 = Hash01(bid + 1u), h2 = Hash01(bid + 2u), h3 = Hash01(bid + 3u);
            int fr = (int(bid) + int(u * 64.0f)) & 63;
            int col = fr & 7, row = fr >> 3;

            float ang = h1 * TAU_F;
            float rad = R * (0.48f + 0.48f * h2);
            Vec3 e1{}, e2{};
            makeTiltedBasis(ang, (h3 - 0.5f) * 1.15f, e1, e2);
            Vec3 bPos = {
                sp.center.x + (camR.x * std::cos(ang) + camU.x * std::sin(ang)) * rad,
                sp.center.y + (camR.y * std::cos(ang) + camU.y * std::sin(ang)) * rad,
                sp.center.z + (camR.z * std::cos(ang) + camU.z * std::sin(ang)) * rad
            };
            float sz = baseR * (0.26f + 0.18f * h3) * (0.65f + 0.35f * (R / std::max(0.1f, baseR)));
            PushTexQuad3D(outTex[elecIdx].verts, bPos, e1, e2, sz, sz, h3 * TAU_F,
                          float(col) / 8.0f, float(row) / 8.0f, float(col + 1) / 8.0f, float(row + 1) / 8.0f,
                          0.36f, 0.92f, 1.00f, boltAlpha);
        }
    }

    // D. Star-River Clustered Shell Micro-Crystals (60/110/160/220 slivers, 70% clustered in 2~3 +-0.08R fracture bands!)
    if (u >= 0.20f && u <= 0.88f) {
        float su = (u - 0.20f) / 0.68f;
        float sEnv = (su < 0.13f) ? (su / 0.13f) : ((su < 0.72f) ? 1.0f : std::max(0.0f, (1.0f - su) / 0.28f));
        float shellExpand = 1.0f + 0.20f * su;
        size_t needlesIdx = GetBatchIdx(outTex, VFX_CRYSTAL_0001, 1, true, 0.0f);
        size_t chipsIdx   = GetBatchIdx(outTex, VFX_CRYSTAL_0000, 1, true, 0.0f);
        int nShards = isNormal ? 60 : (isFinisher ? 220 : ((stepTier == 2) ? 160 : 110));
        int nClusterBands = isNormal ? 2 : 3;

        Vec3 bandE1[3]{}, bandE2[3]{}, bandNrm[3]{};
        float bandMul[3]{};
        for (int b = 0; b < nClusterBands; ++b) {
            uint32_t bseed = seed * 131u + uint32_t(b) * 47u;
            float hb1 = Hash01(bseed + 1u), hb2 = Hash01(bseed + 2u);
            float bAng = float(b) * 1.18f + (hb1 - 0.5f) * 0.36f + 0.38f;
            float bDep = ((b & 1) ? 1.0f : -1.0f) * (0.48f + 0.34f * hb2);
            makeTiltedBasis(bAng, bDep, bandE1[b], bandE2[b]);
            bandNrm[b] = Norm3(Cross3(bandE1[b], bandE2[b]), camF);
            bandMul[b] = 0.88f + 0.10f * float(b);
        }

        static const float kIcePal[3][3] = {
            {0.96f, 0.99f, 1.00f}, // pure diamond crystal white
            {0.62f, 0.93f, 1.00f}, // pale vergil ice-cyan
            {0.78f, 0.92f, 1.00f}, // crisp frost blue-white
        };
        static const float kMicroPrismPal[3][3] = {
            {0.36f, 0.92f, 1.00f}, // cold diamond ice-cyan
            {0.68f, 0.62f, 1.00f}, // delicate frost violet
            {1.00f, 0.90f, 0.64f}, // pale champagne prism glint
        };

        float rBandBase = std::max(R, baseR * 0.42f);
        for (int s = 0; s < nShards; ++s) {
            uint32_t sid = seed * 97u + uint32_t(s) * 13u;
            float a1 = Hash01(sid + 1u), a2 = Hash01(sid + 2u), a3 = Hash01(sid + 3u), a4 = Hash01(sid + 4u);
            bool inCluster = ((s % 10) < 7); // 70% tightly clustered along 2~3 shell-fracture star-river arc bands!

            Vec3 pos{};
            if (inCluster) {
                int b = s % nClusterBands;
                float theta = a1 * TAU_F + su * (0.95f + 0.32f * float(b));
                float rad = rBandBase * (bandMul[b] + (a3 - 0.5f) * 0.16f) * shellExpand; // +-0.08R tight arc band!
                float nrmJit = rBandBase * (a2 - 0.5f) * 0.055f;
                pos = {
                    sp.center.x + (bandE1[b].x * std::cos(theta) + bandE2[b].x * std::sin(theta)) * rad + bandNrm[b].x * nrmJit,
                    sp.center.y + (bandE1[b].y * std::cos(theta) + bandE2[b].y * std::sin(theta)) * rad + bandNrm[b].y * nrmJit,
                    sp.center.z + (bandE1[b].z * std::cos(theta) + bandE2[b].z * std::sin(theta)) * rad + bandNrm[b].z * nrmJit
                };
            } else {
                float pAng = a2 * PI_F;
                float pDep = ((s & 1) ? 1.0f : -1.0f) * (0.40f + 0.42f * a3);
                Vec3 e1{}, e2{};
                makeTiltedBasis(pAng, pDep, e1, e2);
                float theta = a1 * TAU_F + su * 1.15f;
                float rad = rBandBase * (0.54f + 0.62f * a3) * shellExpand;
                pos = {
                    sp.center.x + (e1.x * std::cos(theta) + e2.x * std::sin(theta)) * rad,
                    sp.center.y + (e1.y * std::cos(theta) + e2.y * std::sin(theta)) * rad,
                    sp.center.z + (e1.z * std::cos(theta) + e2.z * std::sin(theta)) * rad
                };
            }

            // Fine sliver size [0.015..0.034 * baseR], skewed fine so micro-prism is strictly gated to <0.020*baseR (~25%)
            float sz = baseR * (0.015f + 0.019f * a1 * a1);
            bool useMicroPrism = (sz < 0.020f * baseR) && (Hash01(sid + 7u) < 0.48f);
            int pal = s % 3;
            float cr = useMicroPrism ? kMicroPrismPal[pal][0] : kIcePal[pal][0];
            float cg = useMicroPrism ? kMicroPrismPal[pal][1] : kIcePal[pal][1];
            float cb = useMicroPrism ? kMicroPrismPal[pal][2] : kIcePal[pal][2];

            float twinkle = 0.62f + 0.38f * std::sin(su * 26.0f + a4 * TAU_F);
            float shA = sEnv * twinkle * 0.94f;
            float rotS = a4 * TAU_F + su * 4.8f * ((s & 1) ? 1.0f : -1.0f);

            if ((s & 1) == 0) {
                int cell = int(a3 * 16.0f) & 15;
                int col = cell & 7, row = cell >> 3;
                PushTexQuad3D(outTex[needlesIdx].verts, pos, camR, camU, sz * 0.52f, sz * 1.78f, rotS,
                              float(col) / 8.0f, float(row) / 2.0f, float(col + 1) / 8.0f, float(row + 1) / 2.0f,
                              cr, cg, cb, shA);
            } else {
                int cell = int(a2 * 32.0f) & 31;
                int col = cell & 7, row = cell >> 3;
                PushTexQuad3D(outTex[chipsIdx].verts, pos, camR, camU, sz, sz * 1.14f, rotS,
                              float(col) / 8.0f, float(row) / 4.0f, float(col + 1) / 8.0f, float(row + 1) / 4.0f,
                              cr, cg, cb, shA);
            }
        }
    }

    // E1. Terminal Outward Shatter Shockwave Rings (u = 0.56..0.84, 0.85R -> 1.55R rapid expansion, alpha 0.48..0.68!)
    if (u >= 0.56f && u <= 0.84f) {
        float suShock = (u - 0.56f) / 0.28f;
        float easeOut = 1.0f - std::pow(1.0f - suShock, 1.85f);
        float shockEnv = (suShock < 0.14f) ? (suShock / 0.14f) : std::pow(std::max(0.0f, (1.0f - suShock) / 0.86f), 1.15f);
        float shockR = baseR * (0.85f + 0.70f * easeOut); // 0.85 * baseR -> 1.55 * baseR!
        float shockPeak = (isFinisher ? 0.68f : ((stepTier == 2) ? 0.62f : (isPerfect ? 0.56f : 0.48f))) * shockEnv;

        if (g_vfxTexSRV[VFX_LIGHT_RING_0009]) {
            size_t shockRingIdx = GetBatchIdx(outTex, VFX_LIGHT_RING_0009, 5, true, 0.038f);
            Vec3 e1{}, e2{};
            float sAng = 0.48f + (Hash01(seed * 71u + 1u) - 0.5f) * 0.40f;
            makeTiltedBasis(sAng, 0.58f, e1, e2);
            PushTexQuad3D(outTex[shockRingIdx].verts, sp.center, e1, e2,
                          shockR, shockR, Hash01(seed * 71u + 2u) * TAU_F + suShock * 1.9f,
                          0, 0, 1, 1, 0.84f, 0.97f, 1.00f, shockPeak);
        }
        if (u >= 0.58f && g_vfxTexSRV[VFX_LIGHT_LENS_0042]) {
            float su2 = (u - 0.58f) / 0.26f;
            float ease2 = 1.0f - std::pow(1.0f - su2, 1.75f);
            float env2 = (su2 < 0.15f) ? (su2 / 0.15f) : std::pow(std::max(0.0f, (1.0f - su2) / 0.85f), 1.15f);
            float shockR2 = baseR * (0.85f + 0.68f * ease2);
            size_t shockCresIdx = GetBatchIdx(outTex, VFX_LIGHT_LENS_0042, 4, true, 0.0f);
            Vec3 e1{}, e2{};
            float sAng2 = -0.72f + (Hash01(seed * 79u + 3u) - 0.5f) * 0.40f;
            makeTiltedBasis(sAng2, -0.64f, e1, e2);
            PushTexQuad3D(outTex[shockCresIdx].verts, sp.center, e1, e2,
                          shockR2 * 1.04f, shockR2 * 0.98f, Hash01(seed * 79u + 4u) * TAU_F - su2 * 2.1f,
                          0, 0, 1, 1, 0.68f, 0.95f, 1.00f, shockPeak * 0.88f * (env2 / std::max(0.05f, shockEnv)));
        }
    }

    // E2. Broad Collapse Interdimensional Rift Smoke Vortex (VFX_SMOKE_0002, u = 0.44..1.00, 14/16/18/22 broad puffs + emerald-cyan rim!)
    if (u >= 0.44f && g_vfxTexSRV[VFX_SMOKE_0002]) {
        float vu = (u - 0.44f) / 0.56f;
        float vEnv = (vu < 0.18f) ? (vu / 0.18f) : std::pow(std::max(0.0f, (1.0f - vu) / 0.82f), 0.86f);
        size_t wispDarkIdx = GetBatchIdx(outTex, VFX_SMOKE_0002, 3, false, 1.0f);
        size_t wispRimIdx  = GetBatchIdx(outTex, VFX_SMOKE_0002, 3, true,  0.0f);

        int nPuffs = isNormal ? 14 : (isFinisher ? 22 : ((stepTier == 2) ? 18 : 16));
        float mr = isVoid ? 0.018f : 0.008f;
        float mg = isVoid ? 0.028f : 0.032f;
        float mb = isVoid ? 0.075f : 0.055f;
        float wispPeak = isFinisher ? 0.82f : ((stepTier == 2) ? 0.74f : (isPerfect ? 0.68f : 0.62f));
        float rimPeak  = isFinisher ? 0.38f : ((stepTier == 2) ? 0.34f : (isPerfect ? 0.31f : 0.28f));

        for (int p = 0; p < nPuffs; ++p) {
            uint32_t pid = seed * 53u + uint32_t(p) * 17u;
            float h1 = Hash01(pid + 1u), h2 = Hash01(pid + 2u), h3 = Hash01(pid + 3u);
            float spinDir = (p & 1) ? 1.0f : -1.0f;
            float ang = (float(p) / float(nPuffs)) * TAU_F + (h1 - 0.5f) * 0.42f + vu * (2.8f + 1.2f * h3) * spinDir;
            float pullR = baseR * (0.62f + 0.24f * h3) * (1.0f - 0.40f * vu);
            float backDepth = baseR * (0.10f + 0.14f * h2);
            Vec3 pPos = {
                sp.center.x + (camR.x * std::cos(ang) + camU.x * std::sin(ang)) * pullR + camF.x * backDepth,
                sp.center.y + (camR.y * std::cos(ang) + camU.y * std::sin(ang)) * pullR + camF.y * backDepth,
                sp.center.z + (camR.z * std::cos(ang) + camU.z * std::sin(ang)) * pullR + camF.z * backDepth
            };
            int fr = (int(h3 * 64.0f) + int(vu * 24.0f)) & 63;
            int col = fr & 7, row = fr >> 3;
            float puffSz = baseR * (0.42f + 0.24f * h2) * (1.0f - 0.14f * vu);
            float puffA = wispPeak * vEnv * (0.78f + 0.22f * h1);
            PushTexQuad3D(outTex[wispDarkIdx].verts, pPos, camR, camU, puffSz, puffSz, ang * 0.78f,
                          float(col) / 8.0f, float(row) / 8.0f, float(col + 1) / 8.0f, float(row + 1) / 8.0f,
                          mr, mg, mb, puffA);

            // Vivid dark-cyan-emerald vortex rim wisps on alternating puffs to frame the 500px+ swirling abyssal rift!
            if ((p & 1) == 0) {
                Vec3 rimPos = {
                    pPos.x + (camR.x * std::cos(ang) + camU.x * std::sin(ang)) * (puffSz * 0.20f),
                    pPos.y + (camR.y * std::cos(ang) + camU.y * std::sin(ang)) * (puffSz * 0.20f),
                    pPos.z + (camR.z * std::cos(ang) + camU.z * std::sin(ang)) * (puffSz * 0.20f)
                };
                PushTexQuad3D(outTex[wispRimIdx].verts, rimPos, camR, camU, puffSz * 0.94f, puffSz * 0.94f, ang * 0.78f + 0.26f,
                              float(col) / 8.0f, float(row) / 8.0f, float(col + 1) / 8.0f, float(row + 1) / 8.0f,
                              0.08f, 0.58f, 0.66f, rimPeak * vEnv);
            }
        }
    }
}

// Render-thread only. Keep three independent GPU samples per cast; no spin,
// Flush, readback texture or extra draw. A missing result is never a pass.
struct JcAudit {
    ID3D11Query* query[3]{};
    uint32_t id = 0;
    unsigned sent = 0, ready = 0, draws = 0, snapshots = 0;
    unsigned onscreen = 0, composite = 0, inverted = 0;
    UINT64 samples[3]{};
    bool failed = false, closed = false;
    ULONGLONG start = 0;
};
JcAudit jcAudit[8]{};
unsigned jcPending = 0;

void EndJcAudit(JcAudit& a, const char* reason) {
    if (!a.id || a.closed) return;
    YAMATO_TRACE("JCCheck gpu id=%u status=%s snap=%u draws=%u sent=%u ready=%u screen=%u depth=%u inv=%u samples=%llu,%llu,%llu",
        a.id, reason, a.snapshots, a.draws, a.sent, a.ready, a.onscreen,
        a.composite, a.inverted, a.samples[0], a.samples[1], a.samples[2]);
    a.closed = true;
    --jcPending;
    if (a.failed || a.ready != a.sent)
        for (auto& q : a.query) SafeRelease(q);
}

void PollJcAudit(const RenderFrameSnapshot& snap) {
    if (!kTraceYamatoCombat) return;
    if (!jcPending && snap.spheres.empty()) return;
    const auto tick = GetTickCount64();
    for (const auto& sp : snap.spheres) {
        if (!sp.auditId) continue;
        auto& a = jcAudit[sp.auditId % 8];
        if (a.id != sp.auditId) {
            EndJcAudit(a, "overflow");
            JcAudit fresh{};
            for (int i=0; i<3; ++i) fresh.query[i] = a.query[i];
            a = fresh;
            a.id = sp.auditId;
            a.start = tick;
            ++jcPending;
        }
        if (!a.closed) ++a.snapshots;
    }
    for (auto& a : jcAudit) {
        if (!a.id || a.closed) continue;
        if (a.ready < a.sent && !a.failed) {
            const HRESULT hr = g_ctx->GetData(a.query[a.ready], &a.samples[a.ready],
                sizeof(UINT64), D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if (hr == S_OK) ++a.ready;
            else if (FAILED(hr)) a.failed = true;
        }
        if (a.failed) EndJcAudit(a, "query_error");
        else if (a.ready == 3) EndJcAudit(a, "complete");
        else if (tick - a.start > 2500) EndJcAudit(a, "timeout");
        else if (a.ready == a.sent) {
            bool visibleWindow = false;
            for (const auto& sp : snap.spheres)
                if (sp.auditId == a.id && sp.ageSec < 0.42f * sp.durationSec) visibleWindow = true;
            if (!visibleWindow) EndJcAudit(a, a.draws ? "partial" : "no_draw");
        }
    }
}

ID3D11Query* BeginJcSample(const RenderFrameSnapshot& snap, const DimensionalSphereVisual& sp, float u) {
    if (!kTraceYamatoCombat) return nullptr;
    auto& a = jcAudit[sp.auditId % 8];
    if (!sp.auditId || a.id != sp.auditId || a.closed || a.failed) return nullptr;
    ++a.draws;
    if (a.sent >= 3 || u < 0.08f + 0.12f * a.sent || u >= 0.42f) return nullptr;
    auto& q = a.query[a.sent];
    D3D11_QUERY_DESC desc{D3D11_QUERY_OCCLUSION, 0};
    if (!q && FAILED(g_dev->CreateQuery(&desc, &q))) {
        a.failed = true;
        return nullptr;
    }
    float x=0, y=0;
    if (ProjectWorldToScreen(snap.viewProj, sp.center, x, y) &&
        x >= 0 && y >= 0 && x < g_screenW && y < g_screenH) ++a.onscreen;
    if (g_hasCompositedDepth) {
        ++a.composite;
        if (g_depthSlotUse[0] && g_depthSlotInvert[0]) ++a.inverted;
    }
    ++a.sent;
    g_ctx->Begin(q);
    return q;
}

void ReleaseJcAudit() {
    for (auto& a : jcAudit) {
        EndJcAudit(a, "reset");
        for (auto& q : a.query) SafeRelease(q);
        a = {};
    }
}

void DrawSingleJcRefractSphere(const RenderFrameSnapshot& snap, const Vec3& camR, const Vec3& camU,
                               const DimensionalSphereVisual& sp, float R, float u) {
    if (!g_vfxGpuReady || !g_sceneCopySRV || !g_vsJcSphere || !g_psJcSphere || !g_ilBlade ||
        !g_cbJcSphere || !g_vbJcSphere || !g_ibJcSphere || g_jcSphereIdx == 0) {
        return;
    }

    int stepTier    = ResolveJjcStepTier(sp);
    bool isNormal   = (stepTier == 0);
    bool isPerfect  = (stepTier >= 1 && stepTier <= 3);
    bool isFinisher = (stepTier == 3);

    auto smooth01 = [](float a, float b, float x) {
        float t = std::max(0.0f, std::min(1.0f, (x - a) / std::max(1e-4f, b - a)));
        return t * t * (3.0f - 2.0f * t);
    };
    float refrDecay = 1.0f - smooth01(0.38f, 0.78f, u);
    float caDecay   = 1.0f - smooth01(0.26f, 0.48f, u);
    // DMC5 translucent ice-cyan volume -> crystal shatter -> smooth wide-funnel abyssal singularity collapse
    float midAbsorb = (u <= 0.54f) ? 0.0f : smooth01(0.54f, 0.82f, u);
    float volEnv    = (u >= 0.52f) ? 0.0f
                    : ((u < 0.07f) ? smooth01(0.0f, 0.07f, u) : (1.0f - smooth01(0.26f, 0.52f, u)));

    float refractStr = 0.0f, chromaSpread = 0.0f, darkCore = 0.0f, implosion = 0.0f;
    float rimGlow = 0.0f, plasmaCore = 0.0f, emeraldTint = 0.0f, alphaFade = 0.0f;
    float crackAlpha = 0.0f, rimIri = 0.0f, maxVoidCap = 0.90f, volGlow = 0.0f;

    if (isNormal) {
        float fadeIn  = std::min(1.0f, u / 0.06f);
        float fadeOut = (u < 0.62f) ? 1.0f : std::max(0.0f, 1.0f - std::pow((u - 0.62f) / 0.38f, 0.82f));
        implosion     = smooth01(0.46f, 0.94f, u);
        refractStr    = (0.032f + 0.010f * std::sin(u * PI_F)) * refrDecay;
        chromaSpread  = 0.08f * caDecay;
        darkCore      = midAbsorb * 0.95f;
        rimGlow       = 0.58f * (1.0f - 0.58f * implosion);
        plasmaCore    = (u >= 0.54f && u <= 0.96f) ? (0.30f * std::sin(((u - 0.54f) / 0.42f) * PI_F)) : 0.0f;
        emeraldTint   = 0.58f;
        crackAlpha    = (u >= 0.18f && u <= 0.80f) ? (0.84f * std::sin(((u - 0.18f) / 0.62f) * PI_F)) : 0.0f;
        rimIri        = 0.58f;
        maxVoidCap    = 0.90f;
        volGlow       = 0.26f * volEnv;
        alphaFade     = 0.90f * fadeIn * fadeOut;
    } else if (isPerfect) {
        float fadeIn  = std::min(1.0f, u / 0.05f);
        float fadeOut = (u < 0.64f) ? 1.0f : std::max(0.0f, 1.0f - std::pow((u - 0.64f) / 0.36f, 0.82f));
        implosion     = smooth01(0.46f, 0.94f, u);
        refractStr    = (isFinisher ? 0.042f : (stepTier == 2 ? 0.037f : 0.034f)) * refrDecay;
        chromaSpread  = (isFinisher ? 0.12f : (stepTier == 2 ? 0.10f : 0.09f)) * caDecay;
        darkCore      = midAbsorb * (isFinisher ? 1.00f : 0.98f);
        rimGlow       = (isFinisher ? 0.76f : 0.66f) * (1.0f - 0.54f * implosion);
        plasmaCore    = (u >= 0.54f && u <= 0.96f)
                      ? ((isFinisher ? 0.46f : (stepTier == 2 ? 0.38f : 0.32f)) * std::sin(((u - 0.54f) / 0.42f) * PI_F))
                      : 0.0f;
        emeraldTint   = 0.88f;
        crackAlpha    = (u >= 0.18f && u <= 0.80f)
                      ? ((isFinisher ? 1.00f : (stepTier == 2 ? 0.94f : 0.88f)) * std::sin(((u - 0.18f) / 0.62f) * PI_F))
                      : 0.0f;
        rimIri        = isFinisher ? 0.86f : (stepTier == 2 ? 0.72f : 0.62f);
        maxVoidCap    = isFinisher ? 0.96f : ((stepTier == 2) ? 0.94f : 0.92f);
        volGlow       = (isFinisher ? 0.38f : (stepTier == 2 ? 0.34f : 0.30f)) * volEnv;
        alphaFade     = (isFinisher ? 0.94f : 0.92f) * fadeIn * fadeOut;
    } else {
        float fadeIn  = std::min(1.0f, u / 0.07f);
        float fadeOut = (u < 0.62f) ? 1.0f : std::max(0.0f, (1.0f - u) / 0.38f);
        implosion     = smooth01(0.44f, 0.92f, u);
        refractStr    = 0.035f * refrDecay;
        chromaSpread  = 0.09f * caDecay;
        darkCore      = midAbsorb * 0.96f;
        rimGlow       = 0.60f * (1.0f - 0.54f * implosion);
        plasmaCore    = (u >= 0.52f && u <= 0.94f) ? (0.34f * std::sin(((u - 0.52f) / 0.42f) * PI_F)) : 0.0f;
        emeraldTint   = 0.38f;
        crackAlpha    = (u >= 0.18f && u <= 0.80f) ? (0.82f * std::sin(((u - 0.18f) / 0.62f) * PI_F)) : 0.0f;
        rimIri        = 0.62f;
        maxVoidCap    = 0.92f;
        volGlow       = 0.28f * volEnv;
        alphaFade     = 0.90f * fadeIn * fadeOut;
    }

    if (alphaFade <= 0.01f) return;

    g_ctx->VSSetShader(g_vsJcSphere, nullptr, 0);
    g_ctx->PSSetShader(g_psJcSphere, nullptr, 0);
    g_ctx->IASetInputLayout(g_ilBlade);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    UINT st = sizeof(Vertex3D), of = 0;
    g_ctx->IASetVertexBuffers(0, 1, &g_vbJcSphere, &st, &of);
    g_ctx->IASetIndexBuffer(g_ibJcSphere, DXGI_FORMAT_R16_UINT, 0);
    g_ctx->VSSetConstantBuffers(0, 1, &g_cbJcSphere);
    g_ctx->PSSetConstantBuffers(0, 1, &g_cbJcSphere);

    ID3D11ShaderResourceView* depthSrv = (g_hasCompositedDepth && g_sceneDepthSRV) ? g_sceneDepthSRV : g_fallbackDepthSRV;
    ID3D11ShaderResourceView* srvs[5] = {
        g_sceneCopySRV,
        g_vfxTexSRV[VFX_PL0300_FRACTAL],
        g_vfxTexSRV[VFX_VECTOR_DIST],
        depthSrv,
        g_vfxTexSRV[VFX_GLASS_0000]
    };
    ID3D11SamplerState* samps[2] = {g_sampClamp, g_sampLinear};
    g_ctx->PSSetShaderResources(0, 5, srvs);
    g_ctx->PSSetSamplers(0, 2, samps);
    FLOAT zeroBF[4] = {0, 0, 0, 0};
    g_ctx->OMSetBlendState(g_blendAlpha, zeroBF, 0xFFFFFFFF);
    g_ctx->OMSetDepthStencilState(g_dss3DReadOnly, 0);

    JcSphereCBData cb{};
    std::memcpy(cb.viewProj, snap.viewProj.m, sizeof(cb.viewProj));
    cb.centerRadius[0] = sp.center.x; cb.centerRadius[1] = sp.center.y; cb.centerRadius[2] = sp.center.z; cb.centerRadius[3] = R;
    cb.camPosTime[0]   = snap.camPos.x; cb.camPosTime[1] = snap.camPos.y; cb.camPosTime[2] = snap.camPos.z; cb.camPosTime[3] = u;
    cb.camRight[0]     = camR.x; cb.camRight[1] = camR.y; cb.camRight[2] = camR.z; cb.camRight[3] = float(sp.seed & 255u);
    cb.camUp[0]        = camU.x; cb.camUp[1]    = camU.y; cb.camUp[2]    = camU.z; cb.camUp[3]    = float(sp.tier);
    cb.params0[0]      = refractStr; cb.params0[1] = chromaSpread; cb.params0[2] = darkCore; cb.params0[3] = implosion;
    cb.params1[0]      = rimGlow;    cb.params1[1] = plasmaCore;   cb.params1[2] = emeraldTint; cb.params1[3] = alphaFade;
    cb.params2[0]      = crackAlpha; cb.params2[1] = rimIri;       cb.params2[2] = maxVoidCap;  cb.params2[3] = volGlow;
    cb.screenSize[0]   = 1.0f / g_screenW; cb.screenSize[1] = 1.0f / g_screenH; cb.screenSize[2] = g_screenW / g_screenH; cb.screenSize[3] = g_rtvIsSrgb ? 1.0f : 0.0f;

    D3D11_MAPPED_SUBRESOURCE mp{};
    if (SUCCEEDED(g_ctx->Map(g_cbJcSphere, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) {
        std::memcpy(mp.pData, &cb, sizeof(cb));
        g_ctx->Unmap(g_cbJcSphere, 0);
        auto* query = BeginJcSample(snap, sp, u);
        g_ctx->DrawIndexed(g_jcSphereIdx, 0, 0);
        if (query) g_ctx->End(query);
    }
}

void DrawTex3DBatches(const std::vector<Tex3DBatch>& batches, const float vpMtx[16], bool useDepth) {
    if (batches.empty() || !g_vfxGpuReady || !g_vsTex3D || !g_psTex3D || !g_ilTex3D || !g_vbTex3D || !g_cbTex3D)
        return;

    g_ctx->VSSetShader(g_vsTex3D, nullptr, 0);
    g_ctx->PSSetShader(g_psTex3D, nullptr, 0);
    g_ctx->IASetInputLayout(g_ilTex3D);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    UINT st = sizeof(TexVertex3D), of = 0;
    g_ctx->IASetVertexBuffers(0, 1, &g_vbTex3D, &st, &of);
    g_ctx->VSSetConstantBuffers(0, 1, &g_cbTex3D);
    g_ctx->PSSetConstantBuffers(0, 1, &g_cbTex3D);
    g_ctx->PSSetSamplers(0, 1, &g_sampLinear);
    g_ctx->OMSetDepthStencilState(useDepth ? g_dss3DReadOnly : g_dssNoDepth, 0);

    FLOAT zeroBF[4] = {0, 0, 0, 0};
    // Render alpha-blended dark-ink / wispy cyan-slate batches first, then luminous additive batches on top!
    for (int pass = 0; pass < 2; ++pass) {
        bool wantAdd = (pass == 1);
        g_ctx->OMSetBlendState(wantAdd ? g_blendAdd : g_blendAlpha, zeroBF, 0xFFFFFFFF);
        for (const auto& b : batches) {
            if (b.additive != wantAdd || b.verts.empty()) continue;
            if (b.texSlot < 0 || static_cast<size_t>(b.texSlot) >= g_vfxAllSRVs.size() || !g_vfxAllSRVs[static_cast<size_t>(b.texSlot)]) continue;

            Tex3DCBData cb{};
            std::memcpy(cb.viewProj, vpMtx, sizeof(cb.viewProj));
            cb.modeParams[0] = float(b.mode);
            cb.modeParams[1] = g_rtvIsSrgb ? 1.0f : 0.0f;
            cb.modeParams[2] = b.auxParam;
            D3D11_MAPPED_SUBRESOURCE mpCB{};
            if (SUCCEEDED(g_ctx->Map(g_cbTex3D, 0, D3D11_MAP_WRITE_DISCARD, 0, &mpCB))) {
                std::memcpy(mpCB.pData, &cb, sizeof(cb));
                g_ctx->Unmap(g_cbTex3D, 0);
            }

            D3D11_MAPPED_SUBRESOURCE mpV{};
            if (SUCCEEDED(g_ctx->Map(g_vbTex3D, 0, D3D11_MAP_WRITE_DISCARD, 0, &mpV))) {
                size_t cnt = std::min(b.verts.size(), MAX_TEX3D_V);
                std::memcpy(mpV.pData, b.verts.data(), cnt * sizeof(TexVertex3D));
                g_ctx->Unmap(g_vbTex3D, 0);
                ID3D11ShaderResourceView* texSrv = g_vfxAllSRVs[static_cast<size_t>(b.texSlot)];
                g_ctx->PSSetShaderResources(0, 1, &texSrv);
                g_ctx->Draw(static_cast<UINT>(cnt), 0);
            }
        }
    }
}

void FlushColor3DBuffers(const Mtx44& vp,
                         const std::vector<ColorVertex3D>& alphaVerts,
                         const std::vector<ColorVertex3D>& addVerts) {
    if ((alphaVerts.empty() && addVerts.empty()) ||
        !g_vsCol3D || !g_psCol3D || !g_ilCol3D || !g_vbCol3D || !g_cbCol3D) {
        return;
    }
    D3D11_MAPPED_SUBRESOURCE mpCB{};
    if (SUCCEEDED(g_ctx->Map(g_cbCol3D, 0, D3D11_MAP_WRITE_DISCARD, 0, &mpCB))) {
        std::memcpy(mpCB.pData, vp.m, sizeof(World3DCBData));
        g_ctx->Unmap(g_cbCol3D, 0);
    }
    g_ctx->VSSetShader(g_vsCol3D, nullptr, 0);
    g_ctx->PSSetShader(g_psCol3D, nullptr, 0);
    g_ctx->IASetInputLayout(g_ilCol3D);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    UINT st = sizeof(ColorVertex3D), of = 0;
    g_ctx->IASetVertexBuffers(0, 1, &g_vbCol3D, &st, &of);
    g_ctx->VSSetConstantBuffers(0, 1, &g_cbCol3D);
    g_ctx->OMSetDepthStencilState(g_dss3DReadOnly, 0);
    FLOAT zeroBF[4] = {0, 0, 0, 0};

    auto drawVerts = [&](const std::vector<ColorVertex3D>& verts, ID3D11BlendState* blend) {
        if (verts.empty()) return;
        D3D11_MAPPED_SUBRESOURCE mv{};
        if (SUCCEEDED(g_ctx->Map(g_vbCol3D, 0, D3D11_MAP_WRITE_DISCARD, 0, &mv))) {
            size_t cnt = std::min(verts.size(), MAX_3D_LINE_V);
            std::memcpy(mv.pData, verts.data(), cnt * sizeof(ColorVertex3D));
            g_ctx->Unmap(g_vbCol3D, 0);
            g_ctx->OMSetBlendState(blend, zeroBF, 0xFFFFFFFF);
            g_ctx->Draw(static_cast<UINT>(cnt), 0);
        }
    };
    drawVerts(alphaVerts, g_blendAlpha);
    drawVerts(addVerts,   g_blendAdd);
}

void DrawGlassDebrisForSphere(const RenderFrameSnapshot& snap, const Vec3& camR, const Vec3& camU, const Vec3& camF,
                              const DimensionalSphereVisual& sp, float baseR, float u) {
    if (!g_debrisReady || !g_sceneCopySRV || !g_vsShard || !g_psShard || !g_ilBlade || !g_cbShard ||
        !g_vfxTexSRV[VFX_GLASS_DEBRIS_ALB] || u < 0.28f || u > 0.98f) {
        return;
    }

    float du = (u - 0.28f) / 0.70f;
    float fadeEnv = (du < 0.11f) ? (du / 0.11f) : std::max(0.0f, 1.0f - (du - 0.11f) / 0.89f);
    if (fadeEnv <= 0.01f) return;

    int stepTier = ResolveJjcStepTier(sp);
    int nShards  = (stepTier == 0) ? 12 : ((stepTier == 3) ? 26 : ((stepTier == 2) ? 20 : 16));
    uint32_t seed = sp.seed ? sp.seed : 1337u;

    g_ctx->VSSetShader(g_vsShard, nullptr, 0);
    g_ctx->PSSetShader(g_psShard, nullptr, 0);
    g_ctx->IASetInputLayout(g_ilBlade);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetConstantBuffers(0, 1, &g_cbShard);
    g_ctx->PSSetConstantBuffers(0, 1, &g_cbShard);

    ID3D11ShaderResourceView* depthSrv = (g_hasCompositedDepth && g_sceneDepthSRV) ? g_sceneDepthSRV : g_fallbackDepthSRV;
    ID3D11ShaderResourceView* srvs[3] = {g_sceneCopySRV, depthSrv, g_vfxTexSRV[VFX_GLASS_DEBRIS_ALB]};
    ID3D11SamplerState* samps[2] = {g_sampClamp, g_sampLinear};
    g_ctx->PSSetShaderResources(0, 3, srvs);
    g_ctx->PSSetSamplers(0, 2, samps);
    FLOAT zeroBF[4] = {0, 0, 0, 0};
    g_ctx->OMSetBlendState(g_blendAlpha, zeroBF, 0xFFFFFFFF);
    g_ctx->OMSetDepthStencilState(g_dss3DReadOnly, 0);

    float burstOut = 1.0f - std::pow(1.0f - du, 1.55f);

    for (int s = 0; s < nShards; ++s) {
        uint32_t sid = seed * 109u + uint32_t(s) * 29u;
        float h1 = Hash01(sid + 1u), h2 = Hash01(sid + 2u), h3 = Hash01(sid + 3u), h4 = Hash01(sid + 4u);
        int mi = static_cast<int>((seed + uint32_t(s)) % MAX_DEBRIS_MESHES);
        if (!g_vbDebris[mi] || !g_ibDebris[mi] || g_debrisIdxCnt[mi] == 0) continue;

        // Scatter in camera space clamping camera-ward dz >= -0.10 so shards never fly past foreground 1P/sandbags!
        float ang = h1 * TAU_F;
        float el = (h2 - 0.35f) * 1.18f;
        float ce = std::cos(el);
        Vec3 localDir = Norm3({
            ce * std::cos(ang),
            ce * std::sin(ang),
            std::max(-0.10f, std::sin(el) * 0.55f + 0.14f)
        });
        Vec3 dir = {
            camR.x * localDir.x + camU.x * localDir.y + camF.x * localDir.z,
            camR.y * localDir.x + camU.y * localDir.y + camF.y * localDir.z,
            camR.z * localDir.x + camU.z * localDir.y + camF.z * localDir.z
        };
        float rad = baseR * ((0.45f + 0.30f * h3) + (0.42f + 0.28f * h1) * burstOut); // [0.45..1.45 * baseR] wide shatter!
        float backBias = baseR * 0.10f;
        Vec3 pos = {
            sp.center.x + dir.x * rad + camF.x * backBias,
            sp.center.y + dir.y * rad + camF.y * backBias - baseR * 0.30f * du * du,
            sp.center.z + dir.z * rad + camF.z * backBias
        };

        Vec3 ax = Norm3({h1 - 0.5f, h2 - 0.5f, h3 - 0.5f}, {0.0f, 1.0f, 0.0f});
        float angRot = h4 * TAU_F + du * (4.8f + 5.6f * h3) * ((s & 1) ? 1.0f : -1.0f);
        float c = std::cos(angRot), sn = std::sin(angRot), oc = 1.0f - c;
        float sc = baseR * (0.044f + 0.038f * h2) * (1.0f - 0.14f * du); // [0.044..0.082 * baseR] bold faceted prisms!

        GlassShardCBData cb{};
        // Row-major world transform (v * uWorld in VS_Shard)
        cb.worldMtx[0]  = (c + ax.x * ax.x * oc) * sc;
        cb.worldMtx[1]  = (ax.x * ax.y * oc + ax.z * sn) * sc;
        cb.worldMtx[2]  = (ax.x * ax.z * oc - ax.y * sn) * sc;
        cb.worldMtx[3]  = 0.0f;
        cb.worldMtx[4]  = (ax.y * ax.x * oc - ax.z * sn) * sc;
        cb.worldMtx[5]  = (c + ax.y * ax.y * oc) * sc;
        cb.worldMtx[6]  = (ax.y * ax.z * oc + ax.x * sn) * sc;
        cb.worldMtx[7]  = 0.0f;
        cb.worldMtx[8]  = (ax.z * ax.x * oc + ax.y * sn) * sc;
        cb.worldMtx[9]  = (ax.z * ax.y * oc - ax.x * sn) * sc;
        cb.worldMtx[10] = (c + ax.z * ax.z * oc) * sc;
        cb.worldMtx[11] = 0.0f;
        cb.worldMtx[12] = pos.x;
        cb.worldMtx[13] = pos.y;
        cb.worldMtx[14] = pos.z;
        cb.worldMtx[15] = 1.0f;
        std::memcpy(cb.viewProj, snap.viewProj.m, sizeof(cb.viewProj));
        cb.camPosAlpha[0] = snap.camPos.x; cb.camPosAlpha[1] = snap.camPos.y;
        cb.camPosAlpha[2] = snap.camPos.z; cb.camPosAlpha[3] = fadeEnv;
        cb.tintParams[0]  = 0.36f; cb.tintParams[1] = 0.88f; cb.tintParams[2] = 1.00f; cb.tintParams[3] = 0.034f;
        cb.screenSize[0]  = 1.0f / g_screenW; cb.screenSize[1] = 1.0f / g_screenH;
        cb.screenSize[2]  = g_screenW / g_screenH; cb.screenSize[3] = g_rtvIsSrgb ? 1.0f : 0.0f;

        UINT st = sizeof(Vertex3D), of = 0;
        g_ctx->IASetVertexBuffers(0, 1, &g_vbDebris[mi], &st, &of);
        g_ctx->IASetIndexBuffer(g_ibDebris[mi], DXGI_FORMAT_R16_UINT, 0);
        D3D11_MAPPED_SUBRESOURCE mp{};
        if (SUCCEEDED(g_ctx->Map(g_cbShard, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) {
            std::memcpy(mp.pData, &cb, sizeof(cb));
            g_ctx->Unmap(g_cbShard, 0);
            g_ctx->DrawIndexed(g_debrisIdxCnt[mi], 0, 0);
        }
    }
}

void HandleTuningMenuKeys() {
    if (!g_cfg.enableTuningMenu || YamatoUpgradeUI::IsOpen()) {
        g_menuOpen = false;
        return;
    }
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    if (pid != GetCurrentProcessId()) return;

    bool f9 = (GetAsyncKeyState(g_cfg.menuHotkeyVK) & 0x8000) != 0;
    if (f9 && !g_menuKeyWasDown) g_menuOpen = !g_menuOpen;
    g_menuKeyWasDown = f9;
    if (!g_menuOpen) return;

    bool up = (GetAsyncKeyState(VK_UP) & 0x8000) != 0;
    bool dn = (GetAsyncKeyState(VK_DOWN) & 0x8000) != 0;
    bool lt = (GetAsyncKeyState(VK_LEFT) & 0x8000) != 0;
    bool rt = (GetAsyncKeyState(VK_RIGHT) & 0x8000) != 0;
    bool en = (GetAsyncKeyState(VK_RETURN) & 0x8000) != 0;

    if (up && !g_upWas) g_menuRow = (g_menuRow + 5) % 6;
    if (dn && !g_dnWas) g_menuRow = (g_menuRow + 1) % 6;
    if ((lt && !g_ltWas) || (rt && !g_rtWas)) {
        float dir = rt ? 1.0f : -1.0f;
        if (g_menuRow == 0) g_cfg.reticleBlueTheme = !g_cfg.reticleBlueTheme;
        else if (g_menuRow == 1) g_cfg.mirageFixedDamage = std::max(50.0f, g_cfg.mirageFixedDamage + dir * 40.0f);
        else if (g_menuRow == 2) g_cfg.jcChargeThresholdMs = std::max(150.0f, std::min(1000.0f, g_cfg.jcChargeThresholdMs + dir * 25.0f));
        else if (g_menuRow == 3) g_cfg.masterSfxVolume = std::max(0.0f, std::min(1.5f, g_cfg.masterSfxVolume + dir * 0.05f));
    }
    if (en && (!g_ltWas && !g_rtWas)) {
        if (g_menuRow == 4) YamatoCombat::RefillDevilTriggerFull();
        else if (g_menuRow == 5) { SaveConfig(); SetStatusToast(UiText(u8"已保存至 dmc5_yamato.ini", "SAVED TO DMC5_YAMATO.INI"), 1600); }
    }
    g_upWas = up; g_dnWas = dn; g_ltWas = lt; g_rtWas = rt;
}

YamatoJceVfx::SharedResources BuildJceSharedResources(ID3D11DepthStencilView* activeDSV) {
    YamatoJceVfx::SharedResources r{};
    r.dev           = g_dev;
    r.ctx           = g_ctx;
    r.rtv           = g_rtv;
    r.activeDSV     = activeDSV;
    r.sceneCopySRV  = g_sceneCopySRV;
    r.sceneDepthSRV = g_sceneDepthSRV;
    r.fallbackDepth = g_fallbackDepthSRV;

    auto srvAt = [](int idx) -> ID3D11ShaderResourceView* {
        return (idx >= 0 && static_cast<size_t>(idx) < g_vfxAllSRVs.size()) ? g_vfxAllSRVs[static_cast<size_t>(idx)] : nullptr;
    };
    r.srvFractal   = srvAt(VFX_PL0300_FRACTAL);
    r.srvSmoke     = srvAt(VFX_SMOKE_0002);
    r.srvRing0009  = srvAt(VFX_LIGHT_RING_0009);
    r.srvLens0042  = srvAt(VFX_LIGHT_LENS_0042);
    r.srvGlint0005 = srvAt(VFX_LIGHT_GLINT_0005);
    r.srvCrystal0  = srvAt(VFX_CRYSTAL_0000);
    r.srvCrystal1  = srvAt(VFX_CRYSTAL_0001);
    r.srvGlass0000 = srvAt(VFX_GLASS_0000);
    r.srvElec0001  = srvAt(VFX_ELECTRICAL_0001);
    r.srvDebrisAlb = srvAt(VFX_GLASS_DEBRIS_ALB);
    r.srvCaustics  = srvAt(VFX_JCE_WATER_CAUSTICS);
    r.srvMagicFog  = srvAt(VFX_JCE_MAGIC_CIRCLE);
    r.srvGlassNrm  = srvAt(VFX_JCE_GLASS_NRM);

    r.vbPipe     = g_vbJcePipe;
    r.ibPipe     = g_ibJcePipe;
    r.pipeIdxCnt = g_jcePipeIdx;
    for (int i = 0; i < 2; ++i) {
        r.vbElec[i]     = g_vbJceElec[i];
        r.ibElec[i]     = g_ibJceElec[i];
        r.elecIdxCnt[i] = g_jceElecIdx[i];
    }
    for (int i = 0; i < MAX_DEBRIS_MESHES; ++i) {
        r.vbDebris[i]     = g_vbDebris[i];
        r.ibDebris[i]     = g_ibDebris[i];
        r.debrisIdxCnt[i] = g_debrisIdxCnt[i];
    }
    r.debrisReady   = g_debrisReady;
    r.ilMesh3D      = g_ilBlade;
    r.blendAlpha    = g_blendAlpha;
    r.blendAdd      = g_blendAdd;
    r.rsNoCull      = g_rsNoCull;
    r.dssNoDepth    = g_dssNoDepth;
    r.dss3DReadOnly = g_dss3DReadOnly;
    r.sampWrap      = g_sampLinear;
    r.sampClamp     = g_sampClamp;
    r.screenW       = g_screenW;
    r.screenH       = g_screenH;
    r.rtvIsSrgb     = g_rtvIsSrgb;
    r.hasSceneDepth = g_hasCompositedDepth;
    r.hasOccluders = activeDSV && (g_hasCompositedDepth || g_hasDepthFallback);
    return r;
}

void DrawLockOnRing2D(const RenderFrameSnapshot& snap) {
    if (!g_vsLockOnRing || !g_psLockOnRing || !g_cbLockOnRing || !g_blendPremul) return;
    if (!snap.hasValidWorldCamera || (!snap.lockOn.active && !snap.lockOn.fadingOut)) return;

    float cx = 0.0f, cy = 0.0f;
    if (!ProjectWorldToScreen(snap.viewProj, snap.lockOn.targetChestPos, cx, cy)) return;

    // Exact DMC5 ui1008.gui CLIP animations:
    //   FADE_IN  (10f = 166.7ms): Alpha 0->1 (first 3f), Radius 0.49->0.35, Noise 6.0->1.0
    //   FADE_OUT (15f = 250.0ms): Alpha 1->0,            Radius 0.35->0.50, Noise 1.0->8.0
    float radius    = 0.35f;
    float quadScale = 1.00f;
    float noiseMul  = 1.00f;
    float alpha     = 1.00f;

    if (snap.lockOn.fadingOut) {
        float tOut = std::max(0.0f, std::min(1.0f, snap.lockOn.fadeOutAnimT));
        alpha     = (1.0f - tOut) * (1.0f - 0.25f * tOut);
        radius    = 0.35f + (0.43f - 0.35f) * tOut;
        quadScale = 1.00f + (1.16f - 1.00f) * tOut; // Combined visual 0.35 -> 0.50 with zero bloom border clip
        noiseMul  = 1.00f + (8.00f - 1.00f) * tOut;
    } else {
        float tIn    = std::max(0.0f, std::min(1.0f, snap.lockOn.lockInAnimT));
        float easeIn = 1.0f - (1.0f - tIn) * (1.0f - tIn);
        alpha     = std::min(1.0f, tIn / 0.30f);
        radius    = 0.44f + (0.35f - 0.44f) * easeIn;
        quadScale = 1.11f + (1.00f - 1.11f) * easeIn; // Combined visual 0.49 -> 0.35 with zero bloom border clip
        noiseMul  = 6.00f + (1.00f - 6.00f) * easeIn;
    }
    if (alpha <= 0.002f) return;

    // Adaptive chest-hugging screen size (clamped cleanly across close melee & 25m range)
    float uiScale = g_screenH / 1080.0f;
    float dx = snap.lockOn.targetChestPos.x - snap.camPos.x;
    float dy = snap.lockOn.targetChestPos.y - snap.camPos.y;
    float dz = snap.lockOn.targetChestPos.z - snap.camPos.z;
    float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    float baseQuadPx = std::max(165.0f, std::min(255.0f, 880.0f / std::max(1.5f, dist)));
    float quadPx = baseQuadPx * uiScale * quadScale;

    float centerNdcX = (cx / g_screenW) * 2.0f - 1.0f;
    float centerNdcY = 1.0f - (cy / g_screenH) * 2.0f;
    float halfW_ndc  = quadPx / g_screenW;
    float halfH_ndc  = quadPx / g_screenH;

    // Prefer Capcom authentic Noise_ALP (slot 13); gracefully fall back to pl0300_fractal (slot 2) or analytical noise
    ID3D11ShaderResourceView* noiseSrv = nullptr;
    if (g_vfxGpuReady) {
        if (g_vfxTexSRV[VFX_LOCKON_NOISE])        noiseSrv = g_vfxTexSRV[VFX_LOCKON_NOISE];
        else if (g_vfxTexSRV[VFX_PL0300_FRACTAL]) noiseSrv = g_vfxTexSRV[VFX_PL0300_FRACTAL];
    }

    LockOnRingCBData cb{};
    cb.rectNdc[0] = centerNdcX;
    cb.rectNdc[1] = centerNdcY;
    cb.rectNdc[2] = halfW_ndc;
    cb.rectNdc[3] = halfH_ndc;
    cb.params0[0] = std::max(0.0f, std::min(1.0f, snap.lockOn.hpRatio));
    cb.params0[1] = radius;
    cb.params0[2] = noiseMul;
    cb.params0[3] = alpha;
    cb.params1[0] = snap.lockOn.animTimeSec;
    cb.params1[1] = std::max(0.0f, std::min(1.0f, snap.lockOn.whiteFlashAlpha));
    cb.params1[2] = g_rtvIsSrgb ? 1.0f : 0.0f;
    cb.params1[3] = noiseSrv ? 1.0f : 0.0f;
    cb.params2[0] = 1.0f / std::max(32.0f, quadPx);
    cb.params2[1] = g_cfg.reticleBlueTheme ? 0.055f : 0.0f;
    cb.params2[2] = 1.0f;
    cb.params2[3] = 0.0f;

    D3D11_MAPPED_SUBRESOURCE mp{};
    if (FAILED(g_ctx->Map(g_cbLockOnRing, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) return;
    std::memcpy(mp.pData, &cb, sizeof(cb));
    g_ctx->Unmap(g_cbLockOnRing, 0);

    FLOAT zeroBF[4] = {0, 0, 0, 0};
    g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
    g_ctx->VSSetShader(g_vsLockOnRing, nullptr, 0);
    g_ctx->PSSetShader(g_psLockOnRing, nullptr, 0);
    g_ctx->IASetInputLayout(nullptr);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetConstantBuffers(0, 1, &g_cbLockOnRing);
    g_ctx->PSSetConstantBuffers(0, 1, &g_cbLockOnRing);
    if (noiseSrv) g_ctx->PSSetShaderResources(0, 1, &noiseSrv);
    if (g_sampLinear) g_ctx->PSSetSamplers(0, 1, &g_sampLinear);
    g_ctx->OMSetBlendState(g_blendPremul, zeroBF, 0xFFFFFFFF);
    g_ctx->OMSetDepthStencilState(g_dssNoDepth, 0);
    g_ctx->Draw(6, 0);
}

// =========================================================================
// BalanceRevision=3 — Top-Right Transient BLUE Orb HUD row
//   Companion row of the Red/Purple transient Orb HUD (yamato_hud_dmc5.cpp):
//     * identical 5-fold hard gate (game menu / upgrade UI / invalid local player /
//       invalid world camera / cutscene-freeze) + the alpha > 0.001 gate;
//     * identical minimap-safe anchor (x_right = W - 0.345*H, y_top = 0.036*H)
//       and the same row metrics (rowH = 0.038*H, rowGap = 0.008*H);
//     * identical auto-fade envelope (FadeIn 0.18s -> Hold 2.80s -> FadeOut 0.45s)
//       plus the same 18px right-to-left slide-in;
//     * identical rolling total + accumulating (+/-)Delta badge.
//   DMC5 ships no authentic Blue Orb GUI atlas (YFX1 slot 14/15 = Red/Purple only),
//   so the Blue row renders a procedural faceted ice-blue / indigo crystal icon.
// =========================================================================
enum class BlueOrbHudPhase { Hidden = 0, FadeIn, Hold, FadeOut };

constexpr float kBlueOrbFadeInSec  = 0.18f;
constexpr float kBlueOrbHoldSec    = 2.80f;
constexpr float kBlueOrbFadeOutSec = 0.45f;
constexpr float kBlueOrbLifeSec    = kBlueOrbFadeInSec + kBlueOrbHoldSec + kBlueOrbFadeOutSec;

struct BlueOrbHudRuntime {
    bool              initialized     = false;
    BlueOrbHudPhase  phase           = BlueOrbHudPhase::Hidden;
    float             phaseTimer      = 0.0f;
    float             alpha           = 0.0f;
    float             slideProgress   = 0.0f;
    double            displayTotal    = 0.0;
    int64_t           accumDelta      = 0;
    int64_t           totalSpent      = 0;
    float             flashPulse      = 0.0f;

    uint64_t          lastSeenSeq     = 0;
    uint64_t          lastSeenGainSeq = 0;
    int64_t           prevRed         = 0;
    int64_t           prevPurple      = 0;
    int32_t           prevBlue        = 0;
    int64_t           prevRedGained   = 0;
    int64_t           prevPurpleGained = 0;
    int64_t           prevBlueGained  = 0;

    // True while the Red/Purple HUD may still own the 2nd row slot (Purple row on screen)
    bool              purpleRowMaybe  = false;
    // Age of the Red/Purple HUD transient window (its Purple row lives inside that window)
    float             sinceChangeSec  = 0.0f;
};

BlueOrbHudRuntime g_blueOrbHud{};

inline float BlueOrbClamp01(float v) { return (v < 0.0f) ? 0.0f : ((v > 1.0f) ? 1.0f : v); }
inline float BlueOrbEaseOutCubic(float t) { const float u = 1.0f - t; return 1.0f - u * u * u; }
inline float BlueOrbEaseInOutQuad(float t) {
    if (t < 0.5f) return 2.0f * t * t;
    const float u = -2.0f * t + 2.0f;
    return 1.0f - (u * u) * 0.5f;
}

void UpdateAndDrawTransientBlueOrbHud(YamatoHudDmc5::Ui2DRenderer& ui,
                                      const YamatoHudDmc5::YfxTextureTable& tex,
                                      const YamatoProgression::OrbHudEventState& ev,
                                      float dtSec, float screenW, float screenH,
                                      bool gameplayOk,
                                      float offsetX, float offsetY, float scale) {
    using YamatoHudDmc5::UiColor;
    BlueOrbHudRuntime& hud = g_blueOrbHud;
    const float dt = std::max(0.0f, std::min(0.10f, dtSec));

    // Age the Red/Purple HUD transient window: once it expired, its Purple row is gone
    hud.sinceChangeSec += dt;
    if (hud.sinceChangeSec >= kBlueOrbLifeSec) {
        hud.sinceChangeSec = 0.0f;
        hud.purpleRowMaybe = false;
    }

    // First-frame sync: never falsely pop the HUD on save load / boot
    if (!hud.initialized) {
        hud.initialized      = true;
        hud.lastSeenSeq      = ev.changeSeq;
        hud.lastSeenGainSeq  = ev.gainSeq;
        hud.prevRed          = ev.currentRedOrbs;
        hud.prevPurple       = ev.currentPurpleOrbs;
        hud.prevBlue         = ev.currentBlueOrbs;
        hud.prevRedGained    = ev.totalRedGained;
        hud.prevPurpleGained = ev.totalPurpleGained;
        hud.prevBlueGained   = ev.totalBlueGained;
        hud.displayTotal     = static_cast<double>(ev.currentBlueOrbs);
        hud.totalSpent       = ev.totalBlueSpent;
        hud.phase            = BlueOrbHudPhase::Hidden;
        hud.phaseTimer       = 0.0f;
        hud.alpha            = 0.0f;
        hud.slideProgress    = 0.0f;
        hud.accumDelta       = 0;
        hud.flashPulse       = 0.0f;
        hud.purpleRowMaybe   = false;
        hud.sinceChangeSec   = 0.0f;
        return;
    }

    // Detect balance / changeSeq / gainSeq updates (same contract as the Red/Purple HUD)
    const bool seqChanged = (ev.changeSeq != hud.lastSeenSeq) ||
                            (ev.gainSeq  != hud.lastSeenGainSeq) ||
                            (ev.currentBlueOrbs != hud.prevBlue);

    if (seqChanged) {
        const uint64_t oldGainSeq      = hud.lastSeenGainSeq;
        const int64_t  oldRed          = hud.prevRed;
        const int64_t  oldPurple       = hud.prevPurple;
        const int32_t  oldBlue         = hud.prevBlue;
        const int64_t  oldRedGained    = hud.prevRedGained;
        const int64_t  oldPurpleGained = hud.prevPurpleGained;
        const int64_t  oldBlueGained   = hud.prevBlueGained;

        hud.lastSeenSeq      = ev.changeSeq;
        hud.lastSeenGainSeq  = ev.gainSeq;
        hud.prevRed          = ev.currentRedOrbs;
        hud.prevPurple       = ev.currentPurpleOrbs;
        hud.prevBlue         = ev.currentBlueOrbs;
        hud.prevRedGained    = ev.totalRedGained;
        hud.prevPurpleGained = ev.totalPurpleGained;
        hud.prevBlueGained   = ev.totalBlueGained;

        // Upgrade UI purchases, per-item undos, full resets or non-gameplay states
        // NEVER pop the transient Orb HUD!
        if (ev.lastFromUpgradeUi || !gameplayOk) {
            hud.displayTotal   = static_cast<double>(ev.currentBlueOrbs);
            hud.totalSpent     = ev.totalBlueSpent;
            hud.phase          = BlueOrbHudPhase::Hidden;
            hud.phaseTimer     = 0.0f;
            hud.alpha          = 0.0f;
            hud.slideProgress  = 0.0f;
            hud.accumDelta     = 0;
            hud.purpleRowMaybe = false;
            return;
        }

        // Blue delta derivation (mirrors the Red/Purple HUD fall-back chain)
        int64_t dBlue = 0;
        if (ev.gainSeq != oldGainSeq) dBlue = ev.totalBlueGained - oldBlueGained;
        if (dBlue == 0) dBlue = static_cast<int64_t>(ev.currentBlueOrbs) - static_cast<int64_t>(oldBlue);
        if (dBlue == 0) dBlue = static_cast<int64_t>(ev.lastBlueDelta);

        // Red/Purple deltas: only used to mirror the Red/Purple HUD window for row stacking
        int64_t dRed    = 0;
        int64_t dPurple = 0;
        if (ev.gainSeq != oldGainSeq) {
            dRed    = ev.totalRedGained    - oldRedGained;
            dPurple = ev.totalPurpleGained - oldPurpleGained;
        }
        if (dRed == 0 && dPurple == 0) {
            dRed    = static_cast<int64_t>(ev.currentRedOrbs)    - oldRed;
            dPurple = static_cast<int64_t>(ev.currentPurpleOrbs) - oldPurple;
        }
        if (dRed == 0 && dPurple == 0) {
            dRed    = static_cast<int64_t>(ev.lastRedDelta);
            dPurple = static_cast<int64_t>(ev.lastPurpleDelta);
        }
        if (dRed != 0 || dPurple != 0) hud.sinceChangeSec = 0.0f; // Red/Purple HUD window restarts
        if (dPurple != 0)              hud.purpleRowMaybe = true;  // Purple row owns the 2nd slot

        // Trigger: the Blue Orb balance actually changed (blueChanged / lastBlueDelta contract)
        if (dBlue != 0 || ev.blueChanged || ev.lastBlueDelta != 0) {
            const int64_t shownDelta = (dBlue != 0) ? dBlue : static_cast<int64_t>(ev.lastBlueDelta);
            if (hud.phase == BlueOrbHudPhase::Hidden) {
                hud.displayTotal  = static_cast<double>(oldBlue);
                hud.accumDelta    = shownDelta;
                hud.phase         = BlueOrbHudPhase::FadeIn;
                hud.phaseTimer    = 0.0f;
                hud.alpha         = 0.0f;
                hud.slideProgress = 0.0f;
            } else {
                hud.accumDelta += shownDelta;
                if (hud.phase == BlueOrbHudPhase::FadeOut) {
                    // Smooth uninterrupted re-entry from the current alpha
                    hud.phase      = BlueOrbHudPhase::FadeIn;
                    hud.phaseTimer = BlueOrbClamp01(hud.alpha) * kBlueOrbFadeInSec;
                } else if (hud.phase == BlueOrbHudPhase::Hold) {
                    hud.phaseTimer = 0.0f; // Refresh the 2.80s hold timer
                }
            }
            hud.flashPulse = 1.0f;
        }
        hud.totalSpent = ev.totalBlueSpent;
    }

    // Five-fold hard gate: ANY failure clears the HUD immediately with ZERO ghosting!
    if (!gameplayOk) {
        if (hud.phase != BlueOrbHudPhase::Hidden) {
            hud.displayTotal  = static_cast<double>(ev.currentBlueOrbs);
            hud.phase         = BlueOrbHudPhase::Hidden;
            hud.phaseTimer    = 0.0f;
            hud.alpha         = 0.0f;
            hud.slideProgress = 0.0f;
            hud.accumDelta    = 0;
        }
        hud.purpleRowMaybe = false;
        return;
    }

    // Advance the transient state machine (FadeIn 0.18s -> Hold 2.80s -> FadeOut 0.45s)
    hud.flashPulse = std::max(0.0f, hud.flashPulse - dt * 3.6f);

    if (hud.phase == BlueOrbHudPhase::FadeIn) {
        hud.phaseTimer += dt;
        const float t = BlueOrbClamp01(hud.phaseTimer / kBlueOrbFadeInSec);
        hud.alpha         = BlueOrbEaseOutCubic(t);
        hud.slideProgress = BlueOrbEaseOutCubic(t);
        if (hud.phaseTimer >= kBlueOrbFadeInSec) {
            hud.phase         = BlueOrbHudPhase::Hold;
            hud.phaseTimer    = 0.0f;
            hud.alpha         = 1.0f;
            hud.slideProgress = 1.0f;
        }
    } else if (hud.phase == BlueOrbHudPhase::Hold) {
        hud.phaseTimer  += dt;
        hud.alpha        = 1.0f;
        hud.slideProgress = 1.0f;
        if (hud.phaseTimer >= kBlueOrbHoldSec) {
            hud.phase      = BlueOrbHudPhase::FadeOut;
            hud.phaseTimer = 0.0f;
        }
    } else if (hud.phase == BlueOrbHudPhase::FadeOut) {
        hud.phaseTimer += dt;
        const float t = BlueOrbClamp01(hud.phaseTimer / kBlueOrbFadeOutSec);
        hud.alpha = 1.0f - BlueOrbEaseInOutQuad(t);
        if (hud.phaseTimer >= kBlueOrbFadeOutSec) {
            hud.displayTotal  = static_cast<double>(ev.currentBlueOrbs);
            hud.phase         = BlueOrbHudPhase::Hidden;
            hud.phaseTimer    = 0.0f;
            hud.alpha         = 0.0f;
            hud.slideProgress = 0.0f;
            hud.accumDelta    = 0;
            return;
        }
    }

    // Five-fold hard gate #5: alpha > 0.001f
    if (hud.alpha <= 0.001f) return;

    // Smoothly roll the displayed total toward the true total
    {
        const double target = static_cast<double>(ev.currentBlueOrbs);
        const double diff   = target - hud.displayTotal;
        if (std::fabs(diff) < 0.8) {
            hud.displayTotal = target;
        } else {
            double step = diff * std::min(1.0, static_cast<double>(dt) * 14.0);
            if (std::fabs(step) < 1.0) step = (diff > 0.0) ? 1.0 : -1.0;
            hud.displayTotal += step;
            if ((diff > 0.0 && hud.displayTotal > target) || (diff < 0.0 && hud.displayTotal < target)) {
                hud.displayTotal = target;
            }
        }
    }

    // Layout: strictly left of the DL1 top-right minimap (identical to the Red/Purple HUD)
    const float H        = screenH;
    const float W        = screenW;
    const float uiScale  = H / 1080.0f;
    const float hudScale = std::max(0.50f, std::min(2.00f, scale));
    const float rowH     = 0.038f * H * hudScale;
    const float rowGap   = 0.008f * H * hudScale;
    const float slidePx  = (1.0f - hud.slideProgress) * 18.0f * uiScale * hudScale;
    const float xRight   = W - 0.345f * H + offsetX * uiScale + slidePx;
    const float yTop     = 0.036f * H + offsetY * uiScale;
    const float a        = hud.alpha;

    // Row slot: directly under the Red row, or one slot lower while the Purple row is up
    const float rowY = yTop + (hud.purpleRowMaybe ? 2.0f : 1.0f) * (rowH + rowGap);

    const int64_t shownTotal = static_cast<int64_t>(std::llround(hud.displayTotal));
    const int64_t deltaVal   = hud.accumDelta;

    const float iconSz   = rowH * 0.96f;
    const float numPx    = rowH * 0.78f;
    const float deltaPx  = rowH * 0.56f;
    const float gapIcon  = rowH * 0.24f;
    const float gapDelta = rowH * 0.28f;
    const float padLeft  = rowH * 0.36f;
    const float padRight = rowH * 0.34f;

    const std::wstring totalStr = YamatoHudDmc5::FormatCommaInt64(shownTotal);
    const std::wstring deltaStr = (deltaVal != 0) ? YamatoHudDmc5::FormatSignedCommaInt64(deltaVal) : L"";

    const float totalW = ui.MeasureTextW(totalStr.c_str(), numPx, true, true);
    const float deltaW = deltaStr.empty() ? 0.0f : ui.MeasureTextW(deltaStr.c_str(), deltaPx, true, true);

    const float contentW = iconSz + gapIcon + totalW + (deltaW > 0.0f ? (gapDelta + deltaW) : 0.0f);
    const float pillW    = padLeft + contentW + padRight;
    const float pillX    = xRight - pillW;
    const float skewX    = 6.0f * uiScale * hudScale;

    // Sleek dark obsidian translucent backdrop ribbon with an ice-blue rim
    ui.DrawRectGradientH(pillX, rowY, pillW, rowH,
                         UiColor{0.03f, 0.04f, 0.08f, 0.16f * a},
                         UiColor{0.04f, 0.05f, 0.11f, 0.76f * a});

    const UiColor accent = UiColor::FromHex(0x3FA9FF, (0.72f + 0.28f * hud.flashPulse) * a);
    // Right vertical glowing energy edge + thin bottom hairline
    ui.DrawRect(xRight - 2.5f * uiScale, rowY + 2.0f * uiScale, 2.5f * uiScale, rowH - 4.0f * uiScale, accent);
    ui.DrawRectGradientH(pillX + skewX, rowY + rowH - 1.5f * uiScale, pillW - skewX, 1.5f * uiScale,
                         accent.WithAlpha(0.0f), accent.MulAlpha(0.80f));

    float curX = pillX + padLeft;
    const float iconY = rowY + (rowH - iconSz) * 0.5f;
    // Authentic DMC5 Blue Orb GUI icon (YFX1 slot 25 = ui_2020_06_IAM pat[72] tile4).
    // Identical icon size / alignment / premultiplied-alpha modulation as the Red (slot 14)
    // & Purple (slot 15) orb icons: the already-premultiplied sample is scaled by alpha
    // (equivalent to a float4(alpha, alpha, alpha, alpha) premultiply of the premultiplied quad).
    ID3D11ShaderResourceView* blueOrbSrv = tex.Get(YamatoHudDmc5::YFX_UI_BLUE_ORB);
    if (blueOrbSrv) {
        ui.DrawSprite(blueOrbSrv, curX, iconY, iconSz, iconSz, 0.0f, 0.0f, 1.0f, 1.0f,
                      UiColor{1.0f, 1.0f, 1.0f, a}, YamatoHudDmc5::UiBlend::Premul, true);
    } else {
        // Fallback ONLY when an older 25-slot yamato_vfx_gpu.bin is loaded (no slot 25):
        // procedural faceted ice-blue / indigo crystal, identical to the previous look.
        const float cx = curX + iconSz * 0.5f;
        const float cy = iconY + iconSz * 0.5f;
        const float r  = iconSz * 0.44f;
        const UiColor outer = UiColor::FromHex(0x2E6BFF, a);
        const UiColor mid   = UiColor::FromHex(0x49B7FF, a);
        const UiColor core  = UiColor::FromHex(0xDFF4FF, a);
        ui.DrawTri(cx, cy - r, cx + r * 0.78f, cy, cx, cy + r, outer);
        ui.DrawTri(cx, cy - r, cx, cy + r, cx - r * 0.78f, cy, mid.MulAlpha(0.88f));
        ui.DrawTri(cx, cy - r * 0.55f, cx + r * 0.36f, cy - r * 0.05f, cx - r * 0.36f, cy - r * 0.05f, core);
    }
    curX += iconSz + gapIcon;

    // Tabular comma-formatted live total with a crisp dark outline for daylight readability
    const UiColor numCol = UiColor::FromHex(0xE6F6FF, a);
    const float numY = rowY + (rowH - numPx) * 0.45f;
    ui.DrawTextOutlinedW(curX, numY, numPx, totalStr.c_str(), numCol,
                         UiColor{0.02f, 0.02f, 0.05f, 0.85f}, true, true);
    curX += totalW;

    // Accumulating (+/-)Delta badge (a spend drains the Blue balance -> warm tint)
    if (!deltaStr.empty()) {
        curX += gapDelta;
        UiColor deltaCol = UiColor::FromHex(0x6FD2FF, a);
        if (deltaVal < 0) deltaCol = UiColor::FromHex(0xFFB078, a);
        const float deltaY = rowY + (rowH - deltaPx) * 0.56f;
        ui.DrawTextOutlinedW(curX, deltaY, deltaPx, deltaStr.c_str(), deltaCol,
                             UiColor{0.02f, 0.02f, 0.05f, 0.85f}, true, true);
    }
}

void RenderFrame(IDXGISwapChain* sc) {
    RenderFrameSnapshot snap{};
    YamatoCombat::CopyRenderSnapshot(snap);
    HandleTuningMenuKeys();

    if (!g_cfg.enableOverlay) {
        if (YamatoUpgradeUI::IsOpen()) {
            YamatoUpgradeUI::ForceClose();
        }
        ResetFrameDepthTracking();
        return;
    }
    if (!EnsureD3DResources(sc)) {
        ResetFrameDepthTracking();
        return;
    }
    PollJcAudit(snap);

    auto& audit = g_depthAudit;
    ++audit.frames;
    const auto nativeRenderer = SubmittedDepth::Renderer();
    if (!nativeRenderer) WaitForStableContext();
    bool reportDepth = audit.frames == 121 || audit.frames == 125 || audit.frames == 180 ||
                       audit.frames == 480 || audit.frames == 1200 || (audit.frames % 3600) == 0;
    if (audit.frames == 1 || audit.frames == 120 || reportDepth) {
        auto live = *reinterpret_cast<void***>(g_ctx);
        if (g_ctxVtableHooked) {
            LogMsg("DepthOriginal frame=%u om=%d draw=%d clear=%d", audit.frames,
                   int(live[33] == reinterpret_cast<void*>(g_origOMSetRT)),
                   int(live[12] == reinterpret_cast<void*>(g_origDrawIndexed)),
                   int(live[53] == reinterpret_cast<void*>(g_origClearDSV)));
        }
        LogMsg("DepthAudit frame=%u resets=%u table=%d om=%d draw=%d clear=%d guard=%d outside=%u own=%u other=%u clears=%u frameBinds=%u candidates=%u attempts=%u",
               audit.frames, audit.resets, int(live == g_ctxVtbl),
               int(live[33] == reinterpret_cast<void*>(&Hook_OMSetRenderTargets)),
               int(live[12] == reinterpret_cast<void*>(&Hook_DrawIndexed)),
               int(live[53] == reinterpret_cast<void*>(&Hook_ClearDepthStencilView)),
               int(g_inOurRender), audit.external, audit.own, audit.other.load(std::memory_order_relaxed),
               audit.clears, g_depthTrace.binds, g_depthTrace.candidates, g_depthTrace.attempts);
    }
    g_inOurRender = true;
    // Capture any still-bound scene DSV before saving/modifying DX11 state
    if (g_lastSceneDSV && !g_lastWasBackBuffer) {
        CaptureDepthSnapshot(g_lastSceneDSV, g_lastBoundNumViews, g_dsvDrawCount);
    }
    if (reportDepth) LogMsg("DepthTransition frame=%u copied=%u slots=%d%d%d%d",
                            audit.frames, g_depthTrace.transitions, int(g_hasDepthSnap[0]),
                            int(g_hasDepthSnap[1]), int(g_hasDepthSnap[2]), int(g_hasDepthSnap[3]));

    g_verts2D.clear();
    g_verts3DAlpha.clear();
    g_verts3DAdd.clear();
    g_vfx3DBatches.clear();
    g_vfx2DBatches.clear();

    // Unified 5-fold real-time gameplay gate (blocks ALL combat 3D/2D passes during menus, loading screens, fades, and cutscenes!)
    const bool upgradeOpen  = YamatoUpgradeUI::IsOpen();
    const bool anyGameMenu  = snap.isGameMenuOpen || YamatoCombat::IsGameMenuOpen();
    const bool validPlayer  = snap.hasValidLocalPlayer;
    const bool validCam     = snap.hasValidWorldCamera;
    const bool inFreeze     = snap.inCutsceneOrFreeze;
    const bool gameplayOk   = !anyGameMenu && !upgradeOpen && validPlayer && validCam && !inFreeze;
    const bool holdingYam   = snap.holdingYamato;

    std::vector<SortedSphere> sortedSpheres;
    Vec3 camR{}, camU{}, camF{};
    if (gameplayOk) {
        ComputeCamBasis(snap, camR, camU);
        camF = Norm3(snap.camFwd, {0.0f, 0.0f, 1.0f});
        BuildMirageBladeTrails(snap);
        if (holdingYam) {
            Build3DDrawBurstAtAnchor(snap, camR, camU, camF);
        }
        if (!snap.spheres.empty()) {
            for (const auto& sp : snap.spheres) {
                if (sp.ageSec < 0.0f || sp.ageSec >= sp.durationSec) continue;
                float u = sp.ageSec / std::max(0.05f, sp.durationSec);
                float baseR = 0.0f, orbR = 0.0f;
                ComputeClampedSphereRadiusPair(snap, camU, sp, u, baseR, orbR);
                Vec3 d = {sp.center.x - snap.camPos.x, sp.center.y - snap.camPos.y, sp.center.z - snap.camPos.z};
                float dsq = d.x * d.x + d.y * d.y + d.z * d.z;
                sortedSpheres.push_back({&sp, dsq, baseR, orbR, u});
            }
            // Back-to-front (and oldest first on equal distance) so newer spheres render cleanly over older ones
            std::sort(sortedSpheres.begin(), sortedSpheres.end(), [](const SortedSphere& a, const SortedSphere& b) {
                if (std::fabs(a.camDistSq - b.camDistSq) > 0.04f) return a.camDistSq > b.camDistSq;
                return a.sp->ageSec > b.sp->ageSec;
            });
        }
        if (holdingYam) {
            Build2DVfxFlares(snap);
        }
    }
    RefreshUiLanguage();
    BuildHud2D(snap, gameplayOk, holdingYam);

    // Compute monotonic frame dt for DMC5 DT Gauge shimmer, transient Orb HUD state machine, and Upgrade UI
    if (g_qpcFreq.QuadPart == 0) QueryPerformanceFrequency(&g_qpcFreq);
    LARGE_INTEGER nowQpc{};
    QueryPerformanceCounter(&nowQpc);
    float frameDtSec = 0.016f;
    if (g_lastFrameQpc.QuadPart != 0 && g_qpcFreq.QuadPart > 0) {
        double d = double(nowQpc.QuadPart - g_lastFrameQpc.QuadPart) / double(g_qpcFreq.QuadPart);
        frameDtSec = static_cast<float>(std::max(0.001, std::min(0.10, d)));
    }
    g_lastFrameQpc = nowQpc;
    g_hudAnimTimeSec += frameDtSec;

    // Pass 2C queuing: Authentic DMC5 Vergil DT Gauge + Stylish Rank UI + Top-Right Transient Orb HUD + Upgrade UI
    if (g_ui2D.IsReady()) {
        g_ui2D.BeginFrame(g_screenW, g_screenH, g_rtvIsSrgb);
        DrawLocalizedHud(snap, gameplayOk);
        YamatoHudDmc5::YfxTextureTable yfxTex{
            g_vfxAllSRVs.empty() ? nullptr : g_vfxAllSRVs.data(),
            g_vfxAllW.empty()    ? nullptr : g_vfxAllW.data(),
            g_vfxAllH.empty()    ? nullptr : g_vfxAllH.data(),
            static_cast<int>(g_vfxAllSRVs.size())
        };
        if (gameplayOk && holdingYam && !snap.upgradeUiOpen && !YamatoRenderer::IsMenuOpen())
            YamatoStyle::draw(g_ui2D, yfxTex, snap.style, g_screenW, g_screenH, g_hudAnimTimeSec);

        // 1. Authentic DMC5 Vergil DT Gauge (3..10 dynamic runes, strictly hidden in menus/upgrade UI/loading/cutscene)
        if (gameplayOk && g_cfg.showDtBar && holdingYam) {
            float uiScale = g_screenH / 1080.0f;
            YamatoHudDmc5::DtGaugeParams dp{};
            dp.maxRunes      = std::max(3, std::min(10, snap.dtMaxRunes > 0 ? snap.dtMaxRunes : YamatoProgression::GetCurrentDtMaxRunes()));
            dp.currentRunes  = snap.dtCurrentRunes;
            dp.flashAlpha    = std::min(1.0f, snap.dtFlashTimer * 2.2f);
            dp.animTimeSec   = g_hudAnimTimeSec;
            dp.baseX         = 60.0f * uiScale;
            dp.baseY         = 138.0f * uiScale;
            dp.scale         = uiScale;
            dp.masterAlpha   = 1.0f;
            dp.showNextGhost = false;
            YamatoHudDmc5::DrawVergilDtGauge(g_ui2D, yfxTex, dp);
        }

        // 2. Top-Right Transient Red/Purple Orb HUD (strictly left of minimap + 5-fold hard gate)
        {
            YamatoProgression::OrbHudEventState orbEv = YamatoProgression::GetOrbHudEventState();
            YamatoHudDmc5::OrbHudFrameInput orbIn{};
            orbIn.dtSec               = frameDtSec;
            orbIn.screenW             = g_screenW;
            orbIn.screenH             = g_screenH;
            orbIn.redOrbs             = orbEv.currentRedOrbs;
            orbIn.purpleOrbs          = orbEv.currentPurpleOrbs;
            orbIn.changeSeq           = orbEv.changeSeq;
            orbIn.gainSeq             = orbEv.gainSeq;
            orbIn.lastRedDelta        = orbEv.lastRedDelta;
            orbIn.lastPurpleDelta     = orbEv.lastPurpleDelta;
            orbIn.totalRedGained      = orbEv.totalRedGained;
            orbIn.totalPurpleGained   = orbEv.totalPurpleGained;
            orbIn.lastFromUpgradeUi   = orbEv.lastFromUpgradeUi;
            orbIn.offsetX             = g_cfg.orbHudOffsetX;
            orbIn.offsetY             = g_cfg.orbHudOffsetY;
            orbIn.scale               = g_cfg.orbHudScale;
            orbIn.isGameMenuOpen      = anyGameMenu;
            orbIn.isUpgradeUiOpen     = upgradeOpen;
            orbIn.hasValidLocalPlayer = validPlayer;
            orbIn.hasValidWorldCamera = validCam;
            orbIn.inCutsceneOrFreeze  = inFreeze;
            YamatoHudDmc5::UpdateAndDrawOrbHud(g_ui2D, yfxTex, orbIn);

            // 2a. Top-Right Transient BLUE Orb HUD row (BalanceRevision=3)
            //     Companion row of the Red/Purple HUD above: identical 5-fold hard gate,
            //     identical minimap-safe anchor + layout, identical auto-fade envelope.
            //     Uses the authentic DMC5 Blue Orb atlas (YFX1 slot 22) when the loaded
            //     bundle provides it, otherwise falls back to the procedural crystal icon.
            UpdateAndDrawTransientBlueOrbHud(g_ui2D, yfxTex, orbEv, frameDtSec, g_screenW, g_screenH,
                                              gameplayOk,
                                              g_cfg.orbHudOffsetX, g_cfg.orbHudOffsetY, g_cfg.orbHudScale);
        }

        // 2b. Crisp UTF-8 CJK + English status toast (skill lock notice, config saved, etc.)
        if (!upgradeOpen && g_state.statusMsg[0] && GetTickCount64() < g_state.statusMsgUntilMs) {
            float uiScale = g_screenH / 1080.0f;
            float pxH = 21.0f * uiScale;
            std::wstring wmsg = YamatoHudDmc5::Utf8ToWide(g_state.statusMsg);
            if (!wmsg.empty()) {
                float tw = g_ui2D.MeasureTextW(wmsg.c_str(), pxH, true, false);
                float padX = 22.0f * uiScale;
                float padY = 10.0f * uiScale;
                float bw = tw + padX * 2.0f;
                float bh = pxH + padY * 2.0f;
                float bx = (g_screenW - bw) * 0.5f;
                float by = g_screenH * 0.135f;
                g_ui2D.DrawAngularPanel(bx, by, bw, bh, 7.0f * uiScale,
                                        YamatoHudDmc5::UiColor::FromHex(0x0E1628, 0.90f),
                                        YamatoHudDmc5::UiColor::FromHex(0x080D18, 0.92f),
                                        YamatoHudDmc5::UiColor::FromHex(0x52C8FF, 0.85f),
                                        YamatoHudDmc5::UiColor::FromHex(0x88EAFF, 0.95f));
                g_ui2D.DrawTextShadowW(bx + padX, by + padY - 1.0f * uiScale, pxH, wmsg.c_str(),
                                       YamatoHudDmc5::UiColor::FromHex(0xE8F4FF, 1.0f), true, false);
            }
        }

        // 3. ESC Pause Menu Entry ("阎魔刀强化") & Full-Screen DMC5 Upgrade UI
        YamatoUpgradeUI::UpdateAndRender(g_ui2D, yfxTex, snap, g_screenW, g_screenH, frameDtSec);

        // 4. Anti-Save-Corruption VFS Mount Guard Banner (Scheme C)
        //    Deliberately UNGATED by gameplayOk / upgradeOpen / anyGameMenu so it is immediately
        //    visible on the Main Menu BEFORE loading any save (preventing AutosaveOnQuitGame weapon loss).
        if (snap.vfsCheckDone && (snap.vfsYamatoMissing || snap.vfsMgrrMissing)) {
            const float uiScale = g_screenH / 1080.0f;
            const wchar_t* line1 = nullptr;
            if (snap.vfsYamatoMissing && snap.vfsMgrrMissing) {
                line1 = UiText(L"【防毁档警报】未检测到 阎魔刀 / 高频刀 脚本挂载（可能被 Steam 验证覆盖或 DLMM 漏挂）！", L"SAVE WARNING: Yamato and HF Blades scripts are missing.");
            } else if (snap.vfsYamatoMissing) {
                line1 = UiText(L"【防毁档警报】未检测到 阎魔刀 (DMC5_Yamato) 脚本挂载（可能被 Steam 验证覆盖或 DLMM 漏挂）！", L"SAVE WARNING: Yamato scripts are missing.");
            } else {
                line1 = UiText(L"【防毁档警报】未检测到 高频刀 (MGRR_HF_Blades) 脚本挂载（可能被 Steam 验证覆盖或 DLMM 漏挂）！", L"SAVE WARNING: HF Blades scripts are missing.");
            }
            const wchar_t* line2 =
                UiText(L"切勿读取或保存存档！请直接按 Alt+F4 退出游戏，并重新运行同步脚本 sync_native_data3.py 修复！", L"Do not load or save. Exit with Alt+F4 and reinstall the affected mods.");

            float pxH1 = 21.0f * uiScale;
            float pxH2 = 17.5f * uiScale;
            float w1   = g_ui2D.MeasureTextW(line1, pxH1, true, false);
            float w2   = g_ui2D.MeasureTextW(line2, pxH2, false, false);
            float maxTextW = std::max(w1, w2);
            const float maxAllowedTextW = g_screenW * 0.88f;
            if (maxTextW > maxAllowedTextW && maxTextW > 1.0f) {
                const float shrink = maxAllowedTextW / maxTextW;
                pxH1 *= shrink;
                pxH2 *= shrink;
                w1   = g_ui2D.MeasureTextW(line1, pxH1, true, false);
                w2   = g_ui2D.MeasureTextW(line2, pxH2, false, false);
                maxTextW = std::max(w1, w2);
            }

            const float padX  = 28.0f * uiScale;
            const float padY  = 11.0f * uiScale;
            const float gapY  = 6.0f * uiScale;
            const float bw    = maxTextW + padX * 2.0f;
            const float bh    = padY * 2.0f + pxH1 + gapY + pxH2;
            const float bx    = (g_screenW - bw) * 0.5f;
            const float by    = 22.0f * uiScale;
            const float cx    = bx + bw * 0.5f;
            const float pulse = 0.78f + 0.22f * std::sin(g_hudAnimTimeSec * 5.0f);

            g_ui2D.DrawAngularPanel(
                bx, by, bw, bh, 8.0f * uiScale,
                YamatoHudDmc5::UiColor::FromHex(0x42070C, 0.94f),
                YamatoHudDmc5::UiColor::FromHex(0x210306, 0.96f),
                YamatoHudDmc5::UiColor::FromHex(0xFF3240, pulse),
                YamatoHudDmc5::UiColor::FromHex(0xFF707A, 1.0f));
            g_ui2D.DrawRectOutline(
                bx + 2.0f * uiScale, by + 2.0f * uiScale,
                bw - 4.0f * uiScale, bh - 4.0f * uiScale,
                2.0f * uiScale,
                YamatoHudDmc5::UiColor::FromHex(0xFF2A38, pulse));

            g_ui2D.DrawTextCenterShadowW(
                cx, by + padY - 1.0f * uiScale, pxH1, line1,
                YamatoHudDmc5::UiColor::FromHex(0xFFE978, 1.0f), true, false);
            g_ui2D.DrawTextCenterShadowW(
                cx, by + padY + pxH1 + gapY - 1.0f * uiScale, pxH2, line2,
                YamatoHudDmc5::UiColor::FromHex(0xFFF2F0, 1.0f), false, false);
        }
    }

    bool has3DBlades   = gameplayOk && g_bladeGpuReady && !snap.blades.empty();
    bool hasSpheres    = gameplayOk && !sortedSpheres.empty();
    bool hasJce        = gameplayOk && (snap.jce.phase != JcePhase::Idle);
    bool hasBladeTrl   = gameplayOk && !g_verts3DAdd.empty();
    bool has3DBurst    = gameplayOk && holdingYam && g_vfxGpuReady && !g_vfx3DBatches.empty();
    bool hasTex2D      = gameplayOk && holdingYam && g_vfxGpuReady && !g_vfx2DBatches.empty();
    bool hasLockOnRing = gameplayOk && holdingYam && g_cfg.showLockOnReticle &&
                         (snap.lockOn.active || snap.lockOn.fadingOut) &&
                         g_vsLockOnRing && g_psLockOnRing && g_cbLockOnRing && g_blendPremul;
    bool has2D         = !g_verts2D.empty();
    bool hasUi2D       = g_ui2D.IsReady() && g_ui2D.HasQueuedDraws();
    bool hasPortal     = snap.portal.active;
    // Sample the menu's 3D background without entering a save. The normal
    // state save/restore below also covers these two offscreen probes.
    static uint32_t lastDepthSeed = 0;
    const bool traceCast = hasJce && lastDepthSeed != snap.jce.seed;
    if (hasJce) lastDepthSeed = snap.jce.seed;
    if (reportDepth || hasJce || has3DBlades || hasSpheres || hasBladeTrl || has3DBurst || hasPortal) {
        SubmittedDepth::Collect(nativeRenderer, reportDepth || traceCast);
        ReadPresentDepth(reportDepth || traceCast);
    }
    bool probeMenu = !gameplayOk && (audit.frames == 480 || audit.frames == 1200) && g_depthTrace.attempts;
    if (!probeMenu && !has3DBlades && !hasSpheres && !hasJce && !hasBladeTrl && !has3DBurst && !hasTex2D && !hasLockOnRing && !has2D && !hasUi2D && !hasPortal) {
        ResetFrameDepthTracking();
        g_inOurRender = false;
        return;
    }

    // Save complete DX11 state (RTV, DSV, VP, VS, GS, HS, DS, PS, CB0, SRV0..4, Samp0..1, IL, Topo, VB0, IB, Blend, RS, DSS)
    ID3D11RenderTargetView* oldRTV = nullptr;
    ID3D11DepthStencilView* oldDSV = nullptr;
    g_ctx->OMGetRenderTargets(1, &oldRTV, &oldDSV);

    UINT numVP = 1;
    D3D11_VIEWPORT oldVP{};
    g_ctx->RSGetViewports(&numVP, &oldVP);

    ID3D11VertexShader*   oldVS = nullptr;
    ID3D11GeometryShader* oldGS = nullptr;
    ID3D11HullShader*     oldHS = nullptr;
    ID3D11DomainShader*   oldDS = nullptr;
    ID3D11PixelShader*    oldPS = nullptr;
    ID3D11Buffer*       oldVSCB = nullptr;
    ID3D11Buffer*       oldPSCB = nullptr;
    ID3D11ShaderResourceView* oldSRVs[5] = {};
    ID3D11SamplerState* oldSamps[2]      = {};
    ID3D11InputLayout*  oldIL = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY oldTopo = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    ID3D11Buffer* oldVB = nullptr;
    UINT oldStride = 0, oldOffset = 0;
    ID3D11Buffer* oldIB = nullptr;
    DXGI_FORMAT oldIBFmt = DXGI_FORMAT_R16_UINT;
    UINT oldIBOff = 0;
    ID3D11BlendState* oldBlend = nullptr;
    FLOAT oldBF[4] = {};
    UINT oldMask = 0xFFFFFFFF;
    ID3D11RasterizerState* oldRS = nullptr;
    ID3D11DepthStencilState* oldDSS = nullptr;
    UINT oldStencil = 0;

    g_ctx->VSGetShader(&oldVS, nullptr, nullptr);
    g_ctx->GSGetShader(&oldGS, nullptr, nullptr);
    g_ctx->HSGetShader(&oldHS, nullptr, nullptr);
    g_ctx->DSGetShader(&oldDS, nullptr, nullptr);
    g_ctx->PSGetShader(&oldPS, nullptr, nullptr);
    g_ctx->VSGetConstantBuffers(0, 1, &oldVSCB);
    g_ctx->PSGetConstantBuffers(0, 1, &oldPSCB);
    g_ctx->PSGetShaderResources(0, 5, oldSRVs);
    g_ctx->PSGetSamplers(0, 2, oldSamps);
    g_ctx->IAGetInputLayout(&oldIL);
    g_ctx->IAGetPrimitiveTopology(&oldTopo);
    g_ctx->IAGetVertexBuffers(0, 1, &oldVB, &oldStride, &oldOffset);
    g_ctx->IAGetIndexBuffer(&oldIB, &oldIBFmt, &oldIBOff);
    g_ctx->OMGetBlendState(&oldBlend, oldBF, &oldMask);
    g_ctx->RSGetState(&oldRS);
    g_ctx->OMGetDepthStencilState(&oldDSS, &oldStencil);

    // Clear hull/domain/geometry stages so stale engine stages cannot break depth composite or 3D draws
    g_ctx->GSSetShader(nullptr, nullptr, 0);
    g_ctx->HSSetShader(nullptr, nullptr, 0);
    g_ctx->DSSetShader(nullptr, nullptr, 0);

    D3D11_VIEWPORT vp{0.0f, 0.0f, g_screenW, g_screenH, 0.0f, 1.0f};
    g_ctx->RSSetViewports(1, &vp);
    g_ctx->RSSetState(g_rsNoCull);
    FLOAT zeroBF[4] = {0, 0, 0, 0};

    // -----------------------------------------------------------------
    // Pass 1: Real Scene + 1P Depth Occlusion -> GrabPass -> Mirage Blades -> Burst -> Per-Sphere VFX
    // -----------------------------------------------------------------
    ID3D11DepthStencilView* frameActiveDSV = nullptr;
    ID3D11ShaderResourceView* foreground = nullptr;
    if (probeMenu || has3DBlades || hasSpheres || hasJce || hasBladeTrl || has3DBurst || snap.portal.active) {
        const Vec3* firstSpCenter = sortedSpheres.empty() ? nullptr : &sortedSpheres.back().sp->center;
        ID3D11DepthStencilView* activeDSV = nullptr;
        if (CompositeCapturedSceneDepth(snap, !gameplayOk, firstSpCenter) && g_workingDSV) {
            activeDSV = g_workingDSV;
        } else {
            if (hasSpheres) {
                static bool loggedSphereDepthFallback = false;
                if (!loggedSphereDepthFallback) {
                    loggedSphereDepthFallback = true;
                    LogMsg("WARNING: Active spheres rendered on fallback DSV (profileValid=%d composited=%d workingDSV=%p)",
                           g_depthProfileValid ? 1 : 0, g_hasCompositedDepth ? 1 : 0, g_workingDSV);
                }
            }
            if (g_hasDepthFallback && g_depthFallbackDSV) {
                activeDSV = g_depthFallbackDSV;
            } else if (g_dsv) {
                g_ctx->ClearDepthStencilView(g_dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
                activeDSV = g_dsv;
            }
        }

        if (probeMenu) LogMsg("DepthAudit menu frame=%u composite=%d", audit.frames, int(g_hasCompositedDepth));
        if (hasJce) {
            static uint32_t lastSeed = 0;
            static int lastPath = -1;
            static unsigned changes = 0;
            if (lastSeed != snap.jce.seed) {
                lastSeed = snap.jce.seed;
                lastPath = -1;
                changes = 0;
            }
            int path = g_hasCompositedDepth ? 2 : (g_hasDepthFallback ? 1 : 0);
            if (path != lastPath && changes < 4) {
                lastPath = path;
                ++changes;
                unsigned mask = 0;
                for (int k = 0; k < MAX_DEPTH_SNAPS; ++k)
                    if (g_hasDepthSnap[k]) mask |= 1u << k;
                YAMATO_TRACE("JCE Depth path=%s binds=%u bb=%u candidates=%u fmt=%u rejected=%ux%u attempts=%u slots=%x profile=%d eyeAboveOrigin=%.3f",
                       path == 2 ? "composite" : (path == 1 ? "hardware" : "empty"),
                       g_depthTrace.binds, g_depthTrace.backBuffers, g_depthTrace.candidates,
                       g_depthTrace.format, g_depthTrace.width, g_depthTrace.height,
                       g_depthTrace.attempts, mask, int(g_depthProfileValid), snap.camPos.y - snap.jce.originWorld.y);
            }
        }
        // Conditional BackBuffer GrabPass (before drawing any spheres/shards!)
        bool grabPassReady = false;
        if (hasSpheres && g_vfxGpuReady && g_sceneCopyTex && g_sceneCopySRV) {
            g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
            ID3D11Texture2D* bb = nullptr;
            if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb))) && bb) {
                if (g_bbSampleCnt > 1) {
                    g_ctx->ResolveSubresource(g_sceneCopyTex, 0, bb, 0, g_bbFormat);
                } else {
                    g_ctx->CopyResource(g_sceneCopyTex, bb);
                }
                bb->Release();
                grabPassReady = true;
            }
        }

        if (activeDSV && (has3DBlades || hasSpheres || hasJce || hasBladeTrl || has3DBurst)) {
            g_ctx->RSSetViewports(1, &vp);
            g_ctx->RSSetState(g_rsNoCull);
            g_ctx->OMSetRenderTargets(1, &g_rtv, activeDSV);

            // Pass 1A: 3D Mirage Blades (Pass 0: Ethereal Core + Soft-Depth Seam, Pass 1: Outer Additive Bloom Halo)
            if (has3DBlades && g_vsBlade && g_psBlade && g_ilBlade && g_cbBlade && g_srvBladeTex) {
                g_ctx->VSSetShader(g_vsBlade, nullptr, 0);
                g_ctx->PSSetShader(g_psBlade, nullptr, 0);
                g_ctx->IASetInputLayout(g_ilBlade);
                g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                UINT st = sizeof(Vertex3D), of = 0;
                g_ctx->IASetVertexBuffers(0, 1, &g_vbBladeMesh, &st, &of);
                g_ctx->IASetIndexBuffer(g_ibBladeMesh, DXGI_FORMAT_R16_UINT, 0);
                g_ctx->VSSetConstantBuffers(0, 1, &g_cbBlade);
                g_ctx->PSSetConstantBuffers(0, 1, &g_cbBlade);

                const bool hasDepthSrv = (g_hasCompositedDepth && g_sceneDepthSRV != nullptr);
                ID3D11ShaderResourceView* bladeNoiseSrv =
                    g_vfxTexSRV[VFX_LOCKON_NOISE] ? g_vfxTexSRV[VFX_LOCKON_NOISE] : g_srvBladeTex;
                ID3D11ShaderResourceView* bladeSrvs[3] = {
                    g_srvBladeTex,
                    hasDepthSrv ? g_sceneDepthSRV : g_srvBladeTex,
                    bladeNoiseSrv
                };
                ID3D11SamplerState* bladeSamps[2] = {g_sampLinear, g_sampClamp};
                g_ctx->PSSetShaderResources(0, 3, bladeSrvs);
                g_ctx->PSSetSamplers(0, 2, bladeSamps);

                auto drawBladeList = [&](bool haloPass) {
                    g_ctx->OMSetBlendState(haloPass ? g_blendAdd : g_blendAlpha, zeroBF, 0xFFFFFFFF);
                    g_ctx->OMSetDepthStencilState(haloPass ? g_dss3DReadOnly : g_dss3DReadWrite, 0);

                    for (size_t bi = 0; bi < snap.blades.size(); ++bi) {
                        const auto& b = snap.blades[bi];
                        if (b.occluded || b.alpha <= 0.01f) continue;
                        Vec3 f = b.fwd;
                        Vec3 u = b.up;
                        if (std::fabs(f.x * u.x + f.y * u.y + f.z * u.z) > 0.92f) {
                            u = {1.0f, 0.0f, 0.0f};
                        }
                        Vec3 rx = {u.y * f.z - u.z * f.y, u.z * f.x - u.x * f.z, u.x * f.y - u.y * f.x};
                        float rl = std::max(1e-5f, std::sqrt(rx.x * rx.x + rx.y * rx.y + rx.z * rx.z));
                        rx = {rx.x / rl, rx.y / rl, rx.z / rl};
                        Vec3 uy = {f.y * rx.z - f.z * rx.y, f.z * rx.x - f.x * rx.z, f.x * rx.y - f.y * rx.x};

                        BladeCBData cb{};
                        cb.worldRow0[0] = rx.x * b.scale; cb.worldRow0[1] = rx.y * b.scale; cb.worldRow0[2] = rx.z * b.scale; cb.worldRow0[3] = 0.0f;
                        cb.worldRow1[0] = uy.x * b.scale; cb.worldRow1[1] = uy.y * b.scale; cb.worldRow1[2] = uy.z * b.scale; cb.worldRow1[3] = 0.0f;
                        cb.worldRow2[0] = f.x  * b.scale; cb.worldRow2[1] = f.y  * b.scale; cb.worldRow2[2] = f.z  * b.scale; cb.worldRow2[3] = 0.0f;
                        cb.worldRow3[0] = b.pos.x;        cb.worldRow3[1] = b.pos.y;        cb.worldRow3[2] = b.pos.z;        cb.worldRow3[3] = 1.0f;
                        std::memcpy(cb.viewProj, snap.viewProj.m, sizeof(cb.viewProj));
                        cb.camPosAndAlpha[0] = snap.camPos.x; cb.camPosAndAlpha[1] = snap.camPos.y;
                        cb.camPosAndAlpha[2] = snap.camPos.z; cb.camPosAndAlpha[3] = b.alpha;
                        cb.tintAndGlow[0] = 0.16f; cb.tintAndGlow[1] = 0.76f; cb.tintAndGlow[2] = 1.00f; cb.tintAndGlow[3] = b.glow;
                        cb.fxParams0[0]   = g_hudAnimTimeSec;
                        cb.fxParams0[1]   = haloPass ? 1.0f : 0.0f;
                        cb.fxParams0[2]   = hasDepthSrv ? 1.0f : 0.0f;
                        cb.fxParams0[3]   = g_rtvIsSrgb ? 1.0f : 0.0f;
                        cb.screenParams[0] = (g_screenW > 1.0f) ? (1.0f / g_screenW) : 0.0f;
                        cb.screenParams[1] = (g_screenH > 1.0f) ? (1.0f / g_screenH) : 0.0f;
                        cb.screenParams[2] = static_cast<float>(bi) * 0.73f;
                        cb.screenParams[3] = haloPass ? 0.018f : 0.0f;

                        D3D11_MAPPED_SUBRESOURCE mp{};
                        if (SUCCEEDED(g_ctx->Map(g_cbBlade, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) {
                            std::memcpy(mp.pData, &cb, sizeof(cb));
                            g_ctx->Unmap(g_cbBlade, 0);
                            g_ctx->DrawIndexed(g_bladeIdxCnt, 0, 0);
                        }
                    }
                };

                drawBladeList(false);
                drawBladeList(true);

                ID3D11ShaderResourceView* nullSrvs[3] = {nullptr, nullptr, nullptr};
                g_ctx->PSSetShaderResources(0, 3, nullSrvs);
            }
            if (has3DBurst) {
                float vpFlatBurst[16];
                std::memcpy(vpFlatBurst, snap.viewProj.m, sizeof(vpFlatBurst));
                DrawTex3DBatches(g_vfx3DBatches, vpFlatBurst, true);
            }
            if (hasBladeTrl) {
                FlushColor3DBuffers(snap.viewProj, g_verts3DAlpha, g_verts3DAdd);
            }

            // Pass 1B..1D: Per-Sphere Chronological / Back-to-Front Self-Contained Rendering
            if (hasSpheres) {
                float vpFlat[16];
                std::memcpy(vpFlat, snap.viewProj.m, sizeof(vpFlat));
                std::vector<Tex3DBatch> localTex;
                std::vector<ColorVertex3D> localAlpha;
                std::vector<ColorVertex3D> localAdd;

                for (const auto& s : sortedSpheres) {
                    localTex.clear();
                    localAlpha.clear();
                    localAdd.clear();

                    if (grabPassReady) {
                        DrawSingleJcRefractSphere(snap, camR, camU, *s.sp, s.orbR, s.u);
                    }
                    BuildSphereLocalVfx(snap, camR, camU, camF, *s.sp, s.baseR, s.orbR, s.u, localTex, localAlpha, localAdd);
                    DrawTex3DBatches(localTex, vpFlat, true);
                    FlushColor3DBuffers(snap.viewProj, localAlpha, localAdd);
                    if (grabPassReady) {
                        DrawGlassDebrisForSphere(snap, camR, camU, camF, *s.sp, s.baseR, s.u);
                    }
                }
            }

            // Pass 1E: JCE Phase 1 (5-layer 3D Ice-Blue Domain) & Phase 2 (Concentric Magic Rings + Burst Cloud)
            if (hasJce) {
                if (g_hasCompositedDepth && g_bbTex && g_sceneCopyTex && g_sceneCopySRV &&
                    (snap.jce.phase == JcePhase::ChargeDomain || snap.jce.phase == JcePhase::BurstVoid)) {
                    if (!g_beforeDomain) {
                        D3D11_TEXTURE2D_DESC td{};
                        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
                        g_sceneCopyTex->GetDesc(&td);
                        g_sceneCopySRV->GetDesc(&sd);
                        if (SUCCEEDED(g_dev->CreateTexture2D(&td,nullptr,&g_beforeDomain)) &&
                            FAILED(g_dev->CreateShaderResourceView(g_beforeDomain,&sd,&g_beforeDomainSRV)))
                            SafeRelease(g_beforeDomain);
                    }
                    if (g_beforeDomainSRV) {
                        g_ctx->OMSetRenderTargets(0,nullptr,nullptr);
                        if (g_bbSampleCnt > 1) g_ctx->ResolveSubresource(g_beforeDomain,0,g_bbTex,0,g_bbFormat);
                        else g_ctx->CopyResource(g_beforeDomain,g_bbTex);
                        foreground = g_beforeDomainSRV;
                        g_ctx->OMSetRenderTargets(1,&g_rtv,activeDSV);
                    }
                }
                auto jceRes = BuildJceSharedResources(activeDSV);
                YamatoJceVfx::RenderWorldPrePost(snap, jceRes);
            }
            frameActiveDSV = activeDSV;
        }
    }

    // -----------------------------------------------------------------
    // Pass 1F: JCE Fullscreen Post-Process (RGB Oil-Film, Midnight Void, Voronoi Mirror Freeze & Shatter)
    //          + 3-Layer Spatial Slash Storm + 3D Foreground Glass Shards
    // -----------------------------------------------------------------
    if (hasJce && g_vfxGpuReady && g_sceneCopyTex && g_sceneCopySRV) {
        g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
        ID3D11Texture2D* bb = nullptr;
        if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb))) && bb) {
            if (g_bbSampleCnt > 1) {
                g_ctx->ResolveSubresource(g_sceneCopyTex, 0, bb, 0, g_bbFormat);
            } else {
                g_ctx->CopyResource(g_sceneCopyTex, bb);
            }
            bb->Release();
            g_ctx->OMSetRenderTargets(1, &g_rtv, frameActiveDSV);
            auto jceRes = BuildJceSharedResources(frameActiveDSV);
            jceRes.beforeDomainSRV = foreground;
            YamatoJceVfx::RenderPostAndSpatial3D(snap, jceRes);
        }
    }

    // -----------------------------------------------------------------
    // Pass 1G: DMC5 Spatial Portal (world quad + ground projection, fullscreen overlay, HUD toast)
    // -----------------------------------------------------------------
    if (snap.portal.active) {
        if (g_sceneCopyTex && g_sceneCopySRV && sc) {
            ID3D11Texture2D* bbP = nullptr;
            if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bbP))) && bbP) {
                if (g_bbSampleCnt > 1) {
                    g_ctx->ResolveSubresource(g_sceneCopyTex, 0, bbP, 0, g_bbFormat);
                } else {
                    g_ctx->CopyResource(g_sceneCopyTex, bbP);
                }
                bbP->Release();
                g_ctx->OMSetRenderTargets(1, &g_rtv, frameActiveDSV);
            }
        }
        auto portalRes = BuildJceSharedResources(frameActiveDSV);
        if (snap.hasCamera) {
            g_ctx->OMSetRenderTargets(1, &g_rtv, frameActiveDSV);
            Vec3 camUpP = Norm3(Cross3(snap.camRight, snap.camFwd), {0.0f, 1.0f, 0.0f});
            YamatoPortalVfx::RenderWorld(portalRes, snap.portal, &snap.viewProj.m[0][0],
                                         &snap.camPos.x, &snap.camRight.x, &camUpP.x);
        }
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        YamatoPortalVfx::RenderScreenOverlay(portalRes, snap.portal);
        if (snap.portal.hudToastAlpha > 0.01f && snap.portal.hudToastId != 0 && g_ui2D.IsReady()) {
            const wchar_t* toastMsg = nullptr;
            switch (snap.portal.hudToastId) {
                case 1:  toastMsg = UiText(L"未设置地图标记", L"Set a waypoint on the map first"); break;
                case 2:  toastMsg = UiText(L"前方空间不足", L"Not enough room ahead"); break;
                case 3:  toastMsg = UiText(L"请在升级界面「其他」解锁空间传送门", L"Unlock Spatial Portal under Upgrades > Other"); break;
                default: break;
            }
            if (toastMsg) {
                float uiScale = g_screenH / 1080.0f;
                float pxH = 22.0f * uiScale;
                float tw = g_ui2D.MeasureTextW(toastMsg, pxH, true, false);
                g_ui2D.DrawTextShadowW((g_screenW - tw) * 0.5f, g_screenH * 0.82f, pxH, toastMsg,
                                       YamatoHudDmc5::UiColor::FromHex(0xE8F4FF, snap.portal.hudToastAlpha),
                                       true, false);
            }
        }
    }

    // -----------------------------------------------------------------
    // Pass 2A: Screen-Space 1P Hilt Glint & Bounded Draw Burst Flare
    // -----------------------------------------------------------------
    if (hasTex2D) {
        static const float kIdMtx[16] = {
            1, 0, 0, 0,
            0, 1, 0, 0,
            0, 0, 1, 0,
            0, 0, 0, 1
        };
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        DrawTex3DBatches(g_vfx2DBatches, kIdMtx, false);
    }

    // -----------------------------------------------------------------
    // Pass 2B-LockOn: DMC5 ui1008 Procedural Ice-Cyan Lock-On Ring (Enemy_HP_Target_V2)
    // -----------------------------------------------------------------
    if (hasLockOnRing) {
        DrawLockOnRing2D(snap);
    }

    // -----------------------------------------------------------------
    // Pass 2B: Pure Graphical DMC5 2D HUD (10-Rune DT Bar + JR Window Ring + Shrine Prompt)
    // -----------------------------------------------------------------
    if (has2D && g_vs2D && g_ps2D && g_il2D && g_vb2D) {
        D3D11_MAPPED_SUBRESOURCE mv{};
        if (SUCCEEDED(g_ctx->Map(g_vb2D, 0, D3D11_MAP_WRITE_DISCARD, 0, &mv))) {
            std::memcpy(mv.pData, g_verts2D.data(), g_verts2D.size() * sizeof(Vertex2D));
            g_ctx->Unmap(g_vb2D, 0);

            g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
            g_ctx->VSSetShader(g_vs2D, nullptr, 0);
            g_ctx->PSSetShader(g_ps2D, nullptr, 0);
            g_ctx->IASetInputLayout(g_il2D);
            g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            UINT st = sizeof(Vertex2D), of = 0;
            g_ctx->IASetVertexBuffers(0, 1, &g_vb2D, &st, &of);
            g_ctx->OMSetBlendState(g_blendAlpha, zeroBF, 0xFFFFFFFF);
            g_ctx->OMSetDepthStencilState(g_dssNoDepth, 0);
            g_ctx->Draw(static_cast<UINT>(g_verts2D.size()), 0);
        }
    }

    // -----------------------------------------------------------------
    // Pass 2C: Authentic DMC5 Vergil DT Gauge, Transient Orb HUD, ESC Pause Entry & Upgrade UI
    // -----------------------------------------------------------------
    if (g_ui2D.IsReady() && g_ui2D.HasQueuedDraws()) { // re-check: Pass 1G portal toast may queue after hasUi2D was computed
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_ui2D.Flush();
    }

    // Restore complete DX11 state cleanly (including all 5 SRV slots & 2 Sampler slots!)
    g_ctx->OMSetRenderTargets(1, &oldRTV, oldDSV);
    SafeRelease(oldRTV); SafeRelease(oldDSV);
    if (numVP > 0) g_ctx->RSSetViewports(numVP, &oldVP);
    g_ctx->VSSetShader(oldVS, nullptr, 0); SafeRelease(oldVS);
    g_ctx->GSSetShader(oldGS, nullptr, 0); SafeRelease(oldGS);
    g_ctx->HSSetShader(oldHS, nullptr, 0); SafeRelease(oldHS);
    g_ctx->DSSetShader(oldDS, nullptr, 0); SafeRelease(oldDS);
    g_ctx->PSSetShader(oldPS, nullptr, 0); SafeRelease(oldPS);
    g_ctx->VSSetConstantBuffers(0, 1, &oldVSCB); SafeRelease(oldVSCB);
    g_ctx->PSSetConstantBuffers(0, 1, &oldPSCB); SafeRelease(oldPSCB);
    g_ctx->PSSetShaderResources(0, 5, oldSRVs);
    for (int i = 0; i < 5; ++i) SafeRelease(oldSRVs[i]);
    g_ctx->PSSetSamplers(0, 2, oldSamps);
    for (int i = 0; i < 2; ++i) SafeRelease(oldSamps[i]);
    g_ctx->IASetInputLayout(oldIL); SafeRelease(oldIL);
    g_ctx->IASetPrimitiveTopology(oldTopo);
    g_ctx->IASetVertexBuffers(0, 1, &oldVB, &oldStride, &oldOffset); SafeRelease(oldVB);
    g_ctx->IASetIndexBuffer(oldIB, oldIBFmt, oldIBOff); SafeRelease(oldIB);
    g_ctx->OMSetBlendState(oldBlend, oldBF, oldMask); SafeRelease(oldBlend);
    g_ctx->RSSetState(oldRS); SafeRelease(oldRS);
    g_ctx->OMSetDepthStencilState(oldDSS, oldStencil); SafeRelease(oldDSS);

    ResetFrameDepthTracking();
    g_inOurRender = false;
}

thread_local bool g_inPresentHook = false;
thread_local bool g_inResizeHook  = false;

bool IsYamatoGameMainWindowReady(HWND hwnd) {
    if (!hwnd || !IsWindowVisible(hwnd)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return pid == GetCurrentProcessId();
}

bool WaitForYamatoGameMainWindow(DWORD timeoutMs) {
    const DWORD pollMs = 100;
    DWORD waited = 0;
    while (waited <= timeoutMs) {
        HWND hwnd = FindWindowA("techland_game_class", nullptr);
        if (IsYamatoGameMainWindowReady(hwnd)) {
            LogMsg("DX11 game main window ready (hwnd=%p) after %lu ms",
                   static_cast<void*>(hwnd), static_cast<unsigned long>(waited));
            return true;
        }
        Sleep(pollMs);
        waited += pollMs;
    }
    LogMsg("DX11 game main window wait timed out after %lu ms; proceeding",
           static_cast<unsigned long>(timeoutMs));
    return false;
}

void** TryReadSharedSwapChainVTable() {
    char buf[64] = {};
    DWORD n = GetEnvironmentVariableA("DL1_MOD_DXGI_VTBL", buf, static_cast<DWORD>(sizeof(buf)));
    if (n == 0 || n >= sizeof(buf)) return nullptr;
    unsigned long pid = 0;
    unsigned long long ptr = 0;
    if (std::sscanf(buf, "%lu:%llx", &pid, &ptr) != 2) return nullptr;
    if (pid != GetCurrentProcessId() || ptr == 0) return nullptr;
    void* raw = reinterpret_cast<void*>(static_cast<uintptr_t>(ptr));
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(raw, &mbi, sizeof(mbi))) return nullptr;
    if (mbi.State != MEM_COMMIT) return nullptr;
    DWORD prot = mbi.Protect & 0xFFu;
    if (prot != PAGE_READONLY && prot != PAGE_READWRITE &&
        prot != PAGE_EXECUTE_READ && prot != PAGE_EXECUTE_READWRITE) {
        return nullptr;
    }
    return reinterpret_cast<void**>(raw);
}

void PublishSharedSwapChainVTable(void** vtbl) {
    if (!vtbl) return;
    char buf[64] = {};
    std::snprintf(buf, sizeof(buf), "%lu:%llx",
                  static_cast<unsigned long>(GetCurrentProcessId()),
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(vtbl)));
    SetEnvironmentVariableA("DL1_MOD_DXGI_VTBL", buf);
}

HRESULT STDMETHODCALLTYPE Hook_Present(IDXGISwapChain* sc, UINT sync, UINT flags) {
    if (!g_origPresent || g_origPresent == &Hook_Present) return E_FAIL;
    if (g_inPresentHook) return S_OK;
    g_inPresentHook = true;
    RenderFrame(sc);
    HRESULT hr = g_origPresent(sc, sync, flags);
    g_inPresentHook = false;
    return hr;
}

HRESULT STDMETHODCALLTYPE Hook_ResizeBuffers(IDXGISwapChain* sc, UINT cnt, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags) {
    if (!g_origResize || g_origResize == &Hook_ResizeBuffers) return E_FAIL;
    if (g_inResizeHook) return S_OK;
    g_inResizeHook = true;
    ReleaseRenderTargets();
    HRESULT hr = g_origResize(sc, cnt, w, h, fmt, flags);
    g_inResizeHook = false;
    return hr;
}

} // namespace

namespace YamatoRenderer {

bool Install() {
    for (int i = 0; i < 120; ++i) {
        if (GetModuleHandleA("rd3d11_x64_rwdi.dll") && GetModuleHandleA("d3d11.dll")) break;
        Sleep(200);
    }
    // Wait for the real game window (and Steam overlay's own hook on the real
    // swapchain) before touching the shared IDXGISwapChain vtable.
    WaitForYamatoGameMainWindow(30000);
    // Extra settle so CreateSwapChain + first ResizeBuffers + sibling mods finish cleanly.
    Sleep(1800);

    char mtxName[64] = {};
    std::snprintf(mtxName, sizeof(mtxName), "Local\\DL1_Mod_DXGI_VTable_Init_%lu",
                  static_cast<unsigned long>(GetCurrentProcessId()));
    HANDLE hMtx = CreateMutexA(nullptr, FALSE, mtxName);
    if (hMtx) WaitForSingleObject(hMtx, 15000);

    bool reusedShared = false;
    g_swapVtbl = TryReadSharedSwapChainVTable();
    if (g_swapVtbl) {
        reusedShared = true;
        LogMsg("DX11 SwapChain vtable reused from shared DL1_MOD_DXGI_VTBL=%p (skipped dummy CreateSwapChain)",
               static_cast<void*>(g_swapVtbl));
    } else {
        HMODULE hD3D11 = GetModuleHandleA("d3d11.dll");
        if (!hD3D11) {
            if (hMtx) { ReleaseMutex(hMtx); CloseHandle(hMtx); }
            return false;
        }

        using FnCreateDevSC = HRESULT (WINAPI*)(
            IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
            const D3D_FEATURE_LEVEL*, UINT, UINT,
            const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**, ID3D11Device**,
            D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
        auto fnCreate = reinterpret_cast<FnCreateDevSC>(reinterpret_cast<void*>(GetProcAddress(hD3D11, "D3D11CreateDeviceAndSwapChain")));
        if (!fnCreate) {
            if (hMtx) { ReleaseMutex(hMtx); CloseHandle(hMtx); }
            return false;
        }

        WNDCLASSEXA wc{};
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = DefWindowProcA;
        wc.hInstance     = GetModuleHandleA(nullptr);
        wc.lpszClassName = "DMC5_Yamato_DummyDX11Wnd";
        RegisterClassExA(&wc);
        HWND dummyWnd = CreateWindowExA(0, wc.lpszClassName, "", WS_OVERLAPPEDWINDOW,
                                        0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
        if (!dummyWnd) {
            UnregisterClassA(wc.lpszClassName, wc.hInstance);
            if (hMtx) { ReleaseMutex(hMtx); CloseHandle(hMtx); }
            return false;
        }

        DXGI_SWAP_CHAIN_DESC scd{};
        scd.BufferCount       = 1;
        scd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        scd.BufferUsage       = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scd.OutputWindow      = dummyWnd;
        scd.SampleDesc.Count  = 1;
        scd.Windowed          = TRUE;
        scd.SwapEffect        = DXGI_SWAP_EFFECT_DISCARD;

        IDXGISwapChain* dummySC = nullptr;
        ID3D11Device* dummyDev = nullptr;
        ID3D11DeviceContext* dummyCtx = nullptr;
        D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
        HRESULT hr = fnCreate(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                              &fl, 1, D3D11_SDK_VERSION, &scd, &dummySC, &dummyDev, nullptr, &dummyCtx);
        if (SUCCEEDED(hr) && dummySC) {
            g_swapVtbl = *reinterpret_cast<void***>(dummySC);
            dummySC->Release();
            if (dummyCtx) dummyCtx->Release();
            if (dummyDev) dummyDev->Release();
            if (g_swapVtbl) {
                PublishSharedSwapChainVTable(g_swapVtbl);
            }
        }

        DestroyWindow(dummyWnd);
        UnregisterClassA(wc.lpszClassName, wc.hInstance);
    }

    if (g_swapVtbl) {
        DWORD oldProt = 0;
        if (VirtualProtect(&g_swapVtbl[8], sizeof(void*) * 8, PAGE_READWRITE, &oldProt)) {
            void* myPresent = reinterpret_cast<void*>(&Hook_Present);
            void* myResize  = reinterpret_cast<void*>(&Hook_ResizeBuffers);
            if (g_swapVtbl[8] != myPresent) {
                g_origPresent = reinterpret_cast<FnPresent>(g_swapVtbl[8]);
                g_swapVtbl[8] = myPresent;
            }
            if (g_swapVtbl[13] != myResize) {
                g_origResize   = reinterpret_cast<FnResizeBuffers>(g_swapVtbl[13]);
                g_swapVtbl[13] = myResize;
            }
            VirtualProtect(&g_swapVtbl[8], sizeof(void*) * 8, oldProt, &oldProt);
            g_vtableHooked = true;
            g_state.hookOverlayOk = true;
            LogMsg("DX11 SwapChain vtable hooked (shared=%d): Present=%p Resize=%p",
                   reusedShared ? 1 : 0,
                   reinterpret_cast<void*>(g_origPresent), reinterpret_cast<void*>(g_origResize));
        }
    }

    if (hMtx) { ReleaseMutex(hMtx); CloseHandle(hMtx); }
    return g_vtableHooked;
}

void Uninstall() {
    if (g_vtableHooked && g_swapVtbl) {
        DWORD oldProt = 0;
        if (VirtualProtect(&g_swapVtbl[8], sizeof(void*) * 8, PAGE_READWRITE, &oldProt)) {
            if (g_origPresent && g_swapVtbl[8] == reinterpret_cast<void*>(&Hook_Present)) {
                g_swapVtbl[8] = reinterpret_cast<void*>(g_origPresent);
            }
            if (g_origResize && g_swapVtbl[13] == reinterpret_cast<void*>(&Hook_ResizeBuffers)) {
                g_swapVtbl[13] = reinterpret_cast<void*>(g_origResize);
            }
            VirtualProtect(&g_swapVtbl[8], sizeof(void*) * 8, oldProt, &oldProt);
        }
        g_vtableHooked = false;
    }
    ReleaseAllResources();
}

bool IsMenuOpen() {
    return g_menuOpen || YamatoUpgradeUI::IsOpen();
}

} // namespace YamatoRenderer
