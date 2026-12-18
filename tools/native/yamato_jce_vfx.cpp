#include "yamato_jce_vfx.h"
#include "config.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace YamatoJceVfx {
namespace {

constexpr float kPi = 3.1415926535f;
// M1 (收刀折射 / 终爆遮挡): visual-only parameters; never changes combat or timing.
constexpr float kP4RefrScale = 0.20f;   // M1b: 收刀世界切面位移再降至 ~20% (M1 为 30%)

template <typename T>
inline void SafeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

struct MeshVertex3D {
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
};

struct RibbonVertex3D {
    float px, py, pz;
    float u, v;
    float r, g, b, a;
};

struct alignas(16) JceDomainCB {
    float viewProj[16];
    float originAndRadius[4]; // xyz = world origin, w = target radius
    float camPosTime[4];      // xyz = camPos, w = timeSec
    float params0[4];         // x = heightOrAmp, y = alpha, z = mode (0=wall,1=auroraDisc,2=iceWave,3=groundFog,4=groundVeins), w = rtvIsSrgb
    float params1[4];         // x = phaseT, y = phaseElSec, z = innerRadius, w = flipFrame
    float tintColor[4];       // rgb = tint, w = glowMul
};

struct alignas(16) JceRibbonCB {
    float viewProj[16];
    float modeParams[4];      // x = mode (0=slashBeam,1=darkPlane,2=alphaTex,3=crystal,4=eclipseOrb,5=auroraRay), y = rtvIsSrgb, z = aux, w = timeSec
};

struct alignas(16) JceMirrorCB {
    float worldMtx[16];       // row-major 4x4 (translation in row 3 -> mul(float4(pos,1), uWorld))
    float viewProj[16];       // row-major 4x4 (mul(uViewProj, worldPos))
    float camPosAlpha[4];     // xyz = camPos, w = alpha
    float tintParams[4];      // rgb = mirror/space tint, w = refractStr
    float screenParams[4];    // x = 1/W, y = 1/H, z = W/H, w = rtvIsSrgb
    float fxParams[4];        // x = mode (0=P4 sky/far slab, 1=P4 mid/near refractive slab, 2=P5 obsidian flying shard), y = ghostStr, z = hasDepth, w = hasNrm
    float refractVec[4];      // xy = projected 2D screen-space shift (in UV units), z = ghostSign (+1/-1), w = shardTimeOrSeed
    float protectUv[4];       // xy = 3P player-centre screen uv, zw = 1P hilt/tsuba screen uv (M1)
};

struct alignas(16) JcePostCB {
    float viewProj[16];       // row-major 4x4
    float invViewProj[16];    // row-major 4x4 inverse of viewProj
    float phaseParams[4];     // x = phase (1..6), y = phaseT (0..1), z = phaseElSec, w = totalElSec
    float screenParams[4];    // x = 1/W, y = 1/H, z = W/H, w = rtvIsSrgb
    float fxParams[4];        // x = flashAlpha, y = clickFlash, z = seedF, w = hasValidDepthAndInv (0 or 1)
    float camPosOriginU[4];   // xyz = camPos, w = originScreenU
    float originWorldV[4];    // xyz = originWorld, w = originScreenV
    float camFwdFlag[4];      // xyz = camFwd, w = originOnScreen (0..1)
    float hiltUvFlag[4];      // xy = 1P hilt/tsuba screen uv, z = 1 when from world anchor, w = unused
};

// =========================================================================
// Shader 1: Phase 1 3D Ice-Blue Domain & Radial Aurora Wave (50-ring polar mesh -> 5 modes)
//   mode 0: Compact boiling Boss pl0300 blue flame ring barrier (H ~ 2.8m..4.6m, F048-F095)
//   mode 1: Expanding low-elevation 3D radial aurora fluid burst cone/disc (F011-F028, ZERO vertical stripes!)
//   mode 2: Ground-skimming volumetric ice-wave splash ring (F004-F008, ZERO jagged zigzag!)
//   mode 3: Ground cool-blue shadow disc + inward-spiraling magic fog (blendAlpha, F048-F095)
//   mode 4: Subtle restrained ground caustics ice veins + crisp outer boundary line (blendAdd)
// =========================================================================
const char* const kShaderJceDomainSrc = R"(
cbuffer JceDomainCB : register(b0) {
    row_major float4x4 uViewProj;
    float4 uOriginRadius; // xyz = origin, w = outer radius
    float4 uCamPosTime;   // xyz = camPos, w = timeSec
    float4 uParams0;      // x = heightOrAmp, y = alpha, z = mode (0..4), w = rtvIsSrgb
    float4 uParams1;      // x = phaseT, y = phaseElSec, z = innerRadius, w = flipFrame
    float4 uTintColor;    // rgb = tint, w = glowMul
};
Texture2D g_fractalTex  : register(t0); // pl0300_fractal: noise lives strictly in v in [0.02, 0.46]!
Texture2D g_causticsTex : register(t1); // water_caustics: 8x4 flipbook in .a channel!
Texture2D g_magicFogTex : register(t2); // tex_03_magic_001_0001 / smoke_0002: 8x8 flipbook in .a channel!
SamplerState g_sampWrap : register(s0);

struct VS_IN {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv  : TEXCOORD0;
};
struct PS_IN {
    float4 pos      : SV_POSITION;
    float3 worldPos : TEXCOORD0;
    float3 worldNrm : TEXCOORD1;
    float2 uv       : TEXCOORD2;
    float  paramV   : TEXCOORD3;
};

float3 MaybeLin(float3 c) {
    return (uParams0.w > 0.5f) ? pow(max(c, 0.0f), 2.2f) : c;
}

float SampleCausticsFlipbook(float2 tileUv, float frameIdx) {
    float f = floor(fmod(max(0.0f, frameIdx), 32.0f));
    float col = fmod(f, 8.0f);
    float row = floor(f / 8.0f);
    float2 uv = (float2(col, row) + frac(tileUv)) * float2(0.125f, 0.25f);
    return g_causticsTex.Sample(g_sampWrap, uv).a;
}

float SampleMagicFog8x8(float2 tileUv, float frameIdx) {
    float f = floor(fmod(max(0.0f, frameIdx), 64.0f));
    float col = fmod(f, 8.0f);
    float row = floor(f / 8.0f);
    float2 uv = (float2(col, row) + frac(tileUv)) * 0.125f;
    return g_magicFogTex.Sample(g_sampWrap, uv).a;
}

float2 SampleFractalTopHalf(float2 uv) {
    float2 fuv = float2(frac(uv.x), 0.02f + frac(uv.y) * 0.44f);
    return g_fractalTex.Sample(g_sampWrap, fuv).rg;
}

PS_IN VS_JceDomain(VS_IN i) {
    PS_IN o;
    float mode = uParams0.z;
    float t    = uCamPosTime.w;
    float ang  = i.uv.x * 6.2831853f;
    float v    = saturate(i.uv.y);
    float ca   = cos(ang);
    float sa   = sin(ang);

    float3 wp;
    float3 wn;
    if (mode < 0.5f) {
        // Mode 0: Low, intense boiling cylindrical flame ring (height ~2.8m..4.6m, exact F048-F095!)
        float R = uOriginRadius.w;
        float H = uParams0.x;
        float sway = (sin(ang * 5.0f + t * 3.2f) * 0.22f + cos(ang * 11.0f - t * 4.5f) * 0.12f) * v;
        wp = uOriginRadius.xyz + float3(ca * (R + sway), v * H, sa * (R + sway));
        wn = normalize(float3(-ca, 0.15f, -sa));
    } else if (mode < 1.5f) {
        // Mode 1: Radial 3D Aurora Blast Cone / Wing Disc (radiates outward from player center, NO vertical wall!)
        float rIn  = uParams1.z;
        float rOut = uOriginRadius.w;
        float rad  = lerp(rIn, rOut, pow(v, 0.92f));
        float lift = uParams0.x * pow(v, 1.15f) + sin(ang * 6.0f + t * 5.0f) * 0.18f * v;
        wp = uOriginRadius.xyz + float3(ca * rad, lift, sa * rad);
        wn = normalize(float3(-ca * 0.28f, 1.0f, -sa * 0.28f));
    } else if (mode < 2.5f) {
        // Mode 2: Smooth ground-skimming rolling ice-wave splash ring (F004-F008, smooth organic crest!)
        float rIn  = uParams1.z;
        float rOut = uOriginRadius.w;
        float rad  = lerp(rIn, rOut, v);
        float arch = sin(saturate(v) * 3.1415926f);
        float roll = 0.62f + 0.24f * sin(ang * 5.0f + t * 3.4f) + 0.14f * cos(ang * 9.0f - t * 4.8f);
        float yH   = arch * roll * uParams0.x;
        wp = uOriginRadius.xyz + float3(ca * rad, yH, sa * rad);
        wn = normalize(float3(ca * 0.30f, 1.0f, sa * 0.30f));
    } else {
        // Mode 3 & 4: Ground domain fog vortex / subtle veins disc
        float rad = lerp(0.25f, uOriginRadius.w, v);
        wp = uOriginRadius.xyz + float3(ca * rad, (mode < 3.5f) ? 0.05f : 0.08f, sa * rad);
        wn = float3(0.0f, 1.0f, 0.0f);
    }

    o.worldPos = wp;
    o.worldNrm = wn;
    o.uv       = i.uv;
    o.paramV   = v;
    o.pos      = mul(uViewProj, float4(wp, 1.0f));
    return o;
}

float4 PS_JceDomain(PS_IN i) : SV_TARGET {
    float mode = uParams0.z;
    float t    = uCamPosTime.w;
    float v    = i.paramV;
    float u    = i.uv.x;
    float3 V   = normalize(uCamPosTime.xyz - i.worldPos);
    float3 N   = normalize(i.worldNrm);
    float fres = pow(saturate(1.0f - abs(dot(N, V))), 1.5f);

    if (mode < 0.5f) {
        // Mode 0: Low boiling blue flame belt hugging the circular boundary (F048/F060/F075/F095!)
        float2 fA = SampleFractalTopHalf(float2(u * 7.0f + t * 0.06f, v * 1.15f - t * 0.95f));
        float2 fB = SampleFractalTopHalf(float2(u * 13.0f - t * 0.09f, v * 1.95f - t * 1.55f));
        float caus = SampleCausticsFlipbook(float2(u * 11.0f, v * 1.4f - t * 0.72f), uParams1.w);
        float turb = saturate(fA.r * 0.48f + fB.g * 0.42f + caus * 0.38f);

        // Sharp licking fire contour: concentrated bright electric-cyan fire belt in lower 0..0.42, wispy fade above!
        float flameRoof = 0.24f + 0.72f * turb;
        float topCut    = 1.0f - smoothstep(flameRoof - 0.16f, flameRoof + 0.06f, v);
        float baseBelt  = exp(-v * 7.5f);
        float groundRim = exp(-v * 24.0f);
        float wisps     = smoothstep(0.02f, 0.18f, v) * topCut * pow(turb, 1.25f) * (1.0f - v * 0.65f);

        float3 deepIndigo = MaybeLin(float3(0.04f, 0.18f, 0.82f));
        float3 elecCyan   = MaybeLin(float3(0.14f, 0.78f, 1.00f));
        float3 hotIce     = MaybeLin(float3(0.88f, 0.98f, 1.00f));

        float3 col = lerp(deepIndigo, elecCyan, saturate(turb * 1.10f + baseBelt * 0.65f));
        col = lerp(col, hotIce, saturate(baseBelt * 0.85f + groundRim * 0.65f + pow(max(caus, 0.0f), 1.8f) * 0.35f));
        col *= MaybeLin(uTintColor.rgb) * uTintColor.w;

        float a = saturate((baseBelt * 0.92f + wisps * 0.72f) * uParams0.y);
        return float4(col * a, a);
    } else if (mode < 1.5f) {
        // Mode 1: True Radial Aurora Fluid Stream Wave (F011-F028! High-freq angular fractal stretched radially!)
        float2 f1 = SampleFractalTopHalf(float2(u * 12.0f + t * 0.12f, v * 0.55f - t * 2.60f));
        float2 f2 = SampleFractalTopHalf(float2(u * 21.0f - t * 0.18f + 0.37f, v * 0.95f - t * 3.85f));
        float2 f3 = SampleFractalTopHalf(float2(u * 5.0f + 0.19f, v * 0.35f - t * 1.75f));

        // Natural organic radial ray filaments (NO uniform vertical sine pillars!)
        float radialSilk = saturate(pow(saturate(f1.r * 0.58f + f2.g * 0.52f + f3.r * 0.35f), 1.35f) * 1.55f);
        float brightCore = pow(saturate(f1.g * f2.r * 2.4f), 1.4f);

        // Exact F011-F026 palette: blinding ice-white core -> luminous cyan-aqua stream -> dreamy magenta-violet wing fringe!
        float3 iceWhite   = MaybeLin(float3(0.92f, 0.99f, 1.00f));
        float3 aquaCyan   = MaybeLin(float3(0.18f, 0.88f, 1.00f));
        float3 auroraPink = MaybeLin(float3(0.84f, 0.28f, 0.86f));
        float3 royalBlue  = MaybeLin(float3(0.16f, 0.42f, 1.00f));

        float outerFringe = smoothstep(0.45f, 0.92f, v);
        float3 midCol = lerp(aquaCyan, lerp(royalBlue, auroraPink, saturate(f2.g * 1.15f + 0.20f)), outerFringe);
        float3 col = lerp(midCol, iceWhite, saturate((1.0f - smoothstep(0.0f, 0.42f, v)) * 0.85f + brightCore * 0.70f));
        col *= uTintColor.w;

        float radialEnv = smoothstep(0.0f, 0.08f, v) * (1.0f - smoothstep(0.72f, 1.0f, v));
        float a = saturate((0.22f + 0.85f * radialSilk + 0.30f * brightCore) * radialEnv * uParams0.y);
        return float4(col * a, a);
    } else if (mode < 2.5f) {
        // Mode 2: Ground-skimming rolling ice-mist wave ring (F004-F008! Volumetric mist wave, NO zigzag line!)
        float2 fA = SampleFractalTopHalf(float2(u * 8.0f + t * 0.10f, v * 1.35f - t * 1.25f));
        float2 fB = SampleFractalTopHalf(float2(u * 15.0f - t * 0.14f, v * 2.10f - t * 1.85f));
        float fog = SampleMagicFog8x8(float2(u * 9.0f, v * 1.4f - t * 0.45f), uParams1.w);
        float foam = saturate(fA.r * 0.50f + fB.g * 0.45f + fog * 0.55f);

        float crestEnv = smoothstep(0.02f, 0.35f, v) * (1.0f - smoothstep(0.68f, 1.0f, v));
        float3 deepIce  = MaybeLin(float3(0.08f, 0.38f, 0.92f));
        float3 cyanMist = MaybeLin(float3(0.32f, 0.88f, 1.00f));
        float3 iceCrest = MaybeLin(float3(0.88f, 0.98f, 1.00f));

        float3 col = lerp(deepIce, cyanMist, saturate(foam * 1.15f));
        col = lerp(col, iceCrest, saturate(pow(foam, 2.0f) * 0.75f));
        col *= uTintColor.w;

        float a = saturate(crestEnv * (0.28f + 0.78f * foam) * uParams0.y);
        return float4(col * a, a);
    } else if (mode < 3.5f) {
        // Mode 3: Ground Domain Cool-Shadow + Inward-Spiraling Soft Mist (blendAlpha, exact F048-F095 ground tone!)
        float swirlU = u * 4.0f + v * 0.45f + t * 0.08f;
        float swirlV = v * 2.2f + t * 0.58f; // Inward suction toward player!
        float fogA = SampleMagicFog8x8(float2(swirlU, swirlV), uParams1.w);
        float2 fA  = SampleFractalTopHalf(float2(u * 5.0f - t * 0.05f, v * 1.8f + t * 0.48f));
        float mist = saturate(fogA * 0.72f + fA.r * 0.38f);

        float radialMask = smoothstep(0.0f, 0.08f, v) * (1.0f - smoothstep(0.84f, 1.0f, v));
        float outerDarkRing = exp(-pow((v - 0.94f) * 16.0f, 2.0f));

        float3 shadowBase = MaybeLin(float3(0.04f, 0.08f, 0.18f));
        float3 coldMist   = MaybeLin(float3(0.28f, 0.54f, 0.82f));
        float3 col = lerp(shadowBase, coldMist, saturate(mist * 0.65f));
        float a = saturate((0.24f + mist * 0.26f + outerDarkRing * 0.35f) * radialMask * uParams0.y);
        return float4(col, a);
    } else {
        // Mode 4: Subtle restrained ground ice-caustics veins + crisp outer domain ring (blendAdd)
        float causA = SampleCausticsFlipbook(float2(u * 8.0f + t * 0.04f, v * 3.0f + t * 0.65f), uParams1.w);
        float2 fA   = SampleFractalTopHalf(float2(u * 6.0f, v * 2.0f + t * 0.55f));
        float veins = pow(saturate(causA * (0.45f + 0.75f * fA.r)), 1.65f);
        float rimRing = exp(-pow((v - 0.965f) * 26.0f, 2.0f));
        float edgeFade = smoothstep(0.04f, 0.16f, v) * (1.0f - smoothstep(0.94f, 1.0f, v));

        float3 col = lerp(MaybeLin(float3(0.12f, 0.52f, 1.00f)), MaybeLin(float3(0.75f, 0.95f, 1.00f)), saturate(veins * 0.7f + rimRing));
        col *= uTintColor.w;
        float a = saturate((veins * 0.32f * edgeFade + rimRing * 0.82f) * uParams0.y);
        return float4(col * a, a);
    }
}
)";

// =========================================================================
// Shader 2: True-3D Spatial Slash Ribbons, Curved 3D Arcs, Dark Tear Planes,
//           3D Radial Aurora Rays, High-Sky Eclipse Singularity & Micro-Crystals
// =========================================================================
const char* const kShaderJceRibbonSrc = R"(
cbuffer JceRibbonCB : register(b0) {
    row_major float4x4 uViewProj;
    float4 uModeParams; // x = mode (0=slashBeam,1=darkPlane,2=alphaTex,3=crystal,4=eclipseOrb,5=auroraRay), y = rtvIsSrgb, z = aux, w = timeSec
};
Texture2D g_tex : register(t0);
SamplerState g_samp : register(s0);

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

PS_IN VS_JceRibbon(VS_IN i) {
    PS_IN o;
    o.pos = mul(uViewProj, float4(i.pos, 1.0f));
    o.uv  = i.uv;
    o.col = i.col;
    return o;
}

float3 MaybeLinR(float3 c) {
    return (uModeParams.y > 0.5f) ? pow(max(c, 0.0f), 2.2f) : c;
}

float4 PS_JceRibbon(PS_IN i) : SV_TARGET {
    float mode = uModeParams.x;
    float3 cLin = MaybeLinR(i.col.rgb);

    if (mode < 0.5f) {
        // Mode 0: True-3D Spatial Slash Beam Ribbon
        float dCross = abs(i.uv.y - 0.5f) * 2.0f;
        float lenFade = smoothstep(0.0f, 0.08f, i.uv.x) * smoothstep(1.0f, 0.88f, i.uv.x);
        float core    = exp(-dCross * dCross * (uModeParams.z > 0.5f ? 32.0f : 18.0f));
        float halo    = exp(-dCross * dCross * 3.2f) * (1.0f - smoothstep(0.72f, 1.0f, dCross));
        float3 rgb    = cLin * (halo * 1.45f) + float3(1.0f, 1.0f, 1.0f) * (core * 2.45f);
        float a       = saturate(max(core, halo * 0.82f) * lenFade * i.col.a);
        return float4(rgb, a);
    } else if (mode < 1.5f) {
        // Mode 1: True-3D Indigo-Black Spatial Tear Backing / Shadow Plane
        float dCross = abs(i.uv.y - 0.5f) * 2.0f;
        float lenFade = smoothstep(0.0f, 0.12f, i.uv.x) * smoothstep(1.0f, 0.85f, i.uv.x);
        float a = saturate((1.0f - smoothstep(0.25f, 1.0f, dCross)) * lenFade * i.col.a);
        return float4(cLin, a);
    } else if (mode < 2.5f) {
        // Mode 2: True-3D Capcom _ALPG Texture (Ring / Smoke / Electrical Flipbook in .a!)
        float4 s = g_tex.Sample(g_samp, i.uv);
        float aRaw = s.a;
        if (uModeParams.z > 0.5f) {
            float glow = pow(saturate((aRaw - 0.14f) / 0.86f), 2.1f);
            float core = smoothstep(0.45f, 0.88f, aRaw);
            float3 rgb = cLin * (glow * 1.35f) + float3(1.0f, 1.0f, 1.0f) * (core * 2.65f);
            float a    = saturate(max(glow * 0.85f, core) * i.col.a);
            return float4(rgb, a);
        }
        float core = pow(saturate(aRaw), 1.8f);
        float3 rgb = lerp(cLin, float3(1.0f, 1.0f, 1.0f), core * 0.65f) * 1.55f;
        float a    = saturate(pow(saturate(aRaw), 1.05f) * i.col.a);
        return float4(rgb, a);
    } else if (mode < 3.5f) {
        // Mode 3: True-3D Faceted Micro-Crystal Snowflakes (crystal_0000 / 0001)
        float4 s = g_tex.Sample(g_samp, i.uv);
        float spec = max(s.r, max(s.g, s.b));
        float3 rgb = lerp(cLin, float3(1.0f, 1.0f, 1.0f), saturate(spec * 0.78f)) * (1.75f + 1.35f * spec);
        float a    = saturate(pow(saturate(s.a), 0.82f) * i.col.a);
        return float4(rgb, a);
    } else if (mode < 4.5f) {
        // Mode 4: High-Sky 3D Dimensional Eclipse Singularity (exact DMC5 F122-F304 dark orb with glowing corona!)
        float2 p = i.uv * 2.0f - 1.0f;
        float r  = length(p);
        clip(1.0f - r);
        float coreMask = 1.0f - smoothstep(0.36f, 0.44f, r);
        float rimRing  = exp(-pow((r - 0.43f) * 15.0f, 2.0f));
        float corona   = exp(-pow(max(0.0f, r - 0.42f) * 4.2f, 1.6f)) * (1.0f - smoothstep(0.70f, 1.0f, r));
        float3 rimCol  = lerp(cLin, MaybeLinR(float3(0.95f, 0.97f, 1.00f)), rimRing * 0.72f);
        float3 darkOrb = MaybeLinR(float3(0.012f, 0.015f, 0.035f));
        float3 rgb     = lerp(rimCol * (rimRing * 1.65f + corona * 0.55f), darkOrb, coreMask);
        float a        = saturate(max(coreMask * 0.94f, rimRing * 0.92f + corona * 0.52f) * i.col.a);
        return float4(rgb, a);
    } else {
        // Mode 5: 3D Volumetric Radial Aurora Stream Ray (F011-F026! Uses pl0300_fractal top half!)
        float dCross = abs(i.uv.y - 0.5f) * 2.0f;
        float2 fuv = float2(frac(i.uv.x * 1.4f - uModeParams.w * 2.6f), 0.02f + frac(i.uv.y * 1.1f) * 0.44f);
        float2 f   = g_tex.Sample(g_samp, fuv).rg;
        float silk = saturate(0.45f + 0.85f * f.r);
        float lenEnv = smoothstep(0.0f, 0.10f, i.uv.x) * (1.0f - smoothstep(0.68f, 1.0f, i.uv.x));
        float crossEnv = exp(-dCross * dCross * 4.2f) * (1.0f - smoothstep(0.76f, 1.0f, dCross));

        // Inner origin ice-white -> cyan body -> dreamy magenta-violet tip!
        float3 tipTint = lerp(cLin, MaybeLinR(float3(0.86f, 0.30f, 0.88f)), smoothstep(0.48f, 0.95f, i.uv.x));
        float3 rgb = lerp(tipTint, float3(1.0f, 1.0f, 1.0f), (1.0f - smoothstep(0.0f, 0.32f, i.uv.x)) * 0.72f + f.g * 0.25f) * 1.45f;
        float a = saturate(crossEnv * lenEnv * silk * i.col.a);
        return float4(rgb * a, a);
    }
}
)";

// =========================================================================
// Shader 3: True-3D World-Space Spatial Fracture Slabs (Phase 4) &
//           In-Place Shattering Dark Obsidian Mirror Shards (Phase 5)
//   mode 0: Phase 4 Far/Sky Giant Dimensional Rift Slabs (deep indigo-cyan nebula refraction, ZERO white border!)
//   mode 1: Phase 4 Mid/Near Transparent 3D Spatial Fracture Prisms (sharp high-opacity offset + double-image ghost, ZERO white border!)
//   mode 2: Phase 5 Shattered Dark Obsidian Steel-Blue Mirror Shards (wide dark reflective plates, NO white window-frame bars!)
// =========================================================================
const char* const kShaderJceMirrorSrc = R"(
cbuffer JceMirrorCB : register(b0) {
    row_major float4x4 uWorld;
    row_major float4x4 uViewProj;
    float4 uCamPosAlpha;  // xyz = camPos, w = alpha
    float4 uTintParams;   // rgb = slab/mirror body tint, w = refractStr
    float4 uScreenParams; // x = 1/W, y = 1/H, z = W/H, w = rtvIsSrgb
    float4 uFxParams;     // x = mode (0=P4 far sky slab, 1=P4 mid/near refractive slab, 2=P5 obsidian shard), y = ghostStr, z = hasDepth, w = hasNrm
    float4 uRefractVec;   // xy = projected 2D UV shift for this 3D slab, z = ghostSign, w = seedVal
    float4 uProtectUv;    // xy = 3P player-centre screen uv, zw = 1P hilt/tsuba screen uv (M1)
};
Texture2D g_sceneTex      : register(t0);
Texture2D g_nrmTex        : register(t1);
Texture2D g_albTex        : register(t2);
Texture2D g_sceneDepthTex : register(t3);
SamplerState g_sampClamp : register(s0);
SamplerState g_sampWrap  : register(s1);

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

PS_IN VS_JceMirror(VS_IN i) {
    PS_IN o;
    float4 wp = mul(float4(i.pos, 1.0f), uWorld);
    o.pos  = mul(uViewProj, wp);
    o.wpos = wp.xyz;
    o.wnrm = normalize(mul(float4(i.nrm, 0.0f), uWorld).xyz);
    o.uv   = i.uv;
    return o;
}

float3 MaybeLinM(float3 c) {
    return (uScreenParams.w > 0.5f) ? pow(max(c, 0.0f), 2.2f) : c;
}

float2 SafeSampleUV(float2 baseUv, float2 shiftUv, float shardDepth) {
    float2 target = clamp(baseUv + shiftUv, float2(0.002f, 0.002f), float2(0.998f, 0.998f));
    if (uFxParams.z > 0.5f) {
        // Prevent 1P close-up hands/weapon (d < 0.015) from bleeding into mid/far spatial slabs!
        float dT = g_sceneDepthTex.SampleLevel(g_sampClamp, target, 0.0f).r;
        if (dT < 0.015f && shardDepth > 0.03f) {
            target = clamp(baseUv - shiftUv * 0.65f, float2(0.002f, 0.002f), float2(0.998f, 0.998f));
        }
    }
    return target;
}

float JceMirrorEdgeFade(float2 uv) {
    float2 e = min(uv, 1.0f - uv);
    return smoothstep(0.0f, 0.12f, min(e.x * uScreenParams.z, e.y));
}

float JceMirrorProtect(float2 uv) {
    float2 dC = uv - uProtectUv.xy;
    float pC = 1.0f - smoothstep(0.05f, 0.22f, length(float2(dC.x * uScreenParams.z, dC.y)));
    float2 dH = uv - uProtectUv.zw;
    float pH = 1.0f - smoothstep(0.03f, 0.13f, length(float2(dH.x * uScreenParams.z, dH.y)));
    return saturate(max(pC, pH));
}

float4 PS_JceMirror(PS_IN i) : SV_TARGET {
    float3 N = normalize(i.wnrm);
    float3 V = normalize(uCamPosAlpha.xyz - i.wpos);
    if (dot(N, V) < 0.0f) N = -N;

    if (uFxParams.w > 0.5f && uFxParams.x > 1.5f) {
        float3 mn = g_nrmTex.Sample(g_sampWrap, frac(i.uv) * 1.4f).xyz * 2.0f - 1.0f;
        N = normalize(N + mn * 0.10f);
    }

    float ndv   = saturate(dot(N, V));
    float fres  = pow(1.0f - ndv, 2.8f);
    float2 suv  = i.pos.xy * uScreenParams.xy;
    float curZ  = i.pos.z;
    float  prot = JceMirrorProtect(suv);   // M1b: 刀镡星芒/屏心保护区（本次补修: P4/P5 的 alpha 也生效）

    float isBevel = step(1.05f, i.uv.x);
    float bx      = min(frac(i.uv.x), 1.0f - frac(i.uv.x));
    float by      = min(frac(i.uv.y), 1.0f - frac(i.uv.y));
    float edgeLip = (1.0f - smoothstep(0.004f, 0.020f, min(bx, by))) * (1.0f - isBevel);

    float3 bodyTint = MaybeLinM(uTintParams.rgb);

    if (uFxParams.x < 0.5f) {
        // Mode 0: Phase 4 Far / High-Sky Giant Dimensional Rift Slabs (exact F268-F304 broken indigo-cyan sky geometry!)
        float2 shiftUv = uRefractVec.xy * JceMirrorEdgeFade(suv) * (1.0f - 0.90f * JceMirrorProtect(suv));
        float2 uvMain  = SafeSampleUV(suv, shiftUv, curZ);
        float3 refr;
        refr.r = g_sceneTex.SampleLevel(g_sampClamp, clamp(uvMain + float2(0.0016f, 0.0f), 0.002f, 0.998f), 0.0f).r;
        refr.g = g_sceneTex.SampleLevel(g_sampClamp, uvMain, 0.0f).g;
        refr.b = g_sceneTex.SampleLevel(g_sampClamp, clamp(uvMain - float2(0.0016f, 0.0f), 0.002f, 0.998f), 0.0f).b;

        // Subtle cool-indigo nebula depth gradient across the giant 3D slab (ZERO white outline!)
        float grad = lerp(0.76f, 1.08f, saturate(frac(i.uv.y) * 0.85f + frac(i.uv.x) * 0.15f));
        float lum  = dot(refr, float3(0.299f, 0.587f, 0.114f));
        float3 coolRefr = lerp(refr, float3(lum * 0.45f, lum * 0.72f, lum * 1.18f), 0.24f);
        float3 col = coolRefr * bodyTint * grad;
        // Very subtle dark bevel / dim cool optical rim (NO bright white lines!)
        col = lerp(col, col * 0.72f, edgeLip * 0.45f + isBevel * 0.55f);
        col += MaybeLinM(float3(0.22f, 0.42f, 0.76f)) * (fres * 0.14f);

        float a = saturate(lerp(0.68f, 0.88f, saturate(0.35f + fres * 0.55f)) * uCamPosAlpha.w);
        return float4(col, a * (1.0f - 0.75f * prot));
    } else if (uFxParams.x < 1.5f) {
        // Mode 1: Phase 4 Mid / Near 3D Transparent Refractive Spatial Slabs (exact F244/F268/F278/F288/F296!)
        // High opacity clean world-space offset + crisp double-image ghost, ZERO 2D white border!
        float2 shiftUv = uRefractVec.xy * JceMirrorEdgeFade(suv) * (1.0f - 0.90f * JceMirrorProtect(suv));
        float2 uvMain  = SafeSampleUV(suv, shiftUv, curZ);
        float2 uvGhost = SafeSampleUV(suv, shiftUv * (-0.52f * uRefractVec.z), curZ);

        float3 refrMain;
        refrMain.r = g_sceneTex.SampleLevel(g_sampClamp, clamp(uvMain + float2(0.0015f, 0.0f), 0.002f, 0.998f), 0.0f).r;
        refrMain.g = g_sceneTex.SampleLevel(g_sampClamp, uvMain, 0.0f).g;
        refrMain.b = g_sceneTex.SampleLevel(g_sampClamp, clamp(uvMain - float2(0.0015f, 0.0f), 0.002f, 0.998f), 0.0f).b;
        float3 refrGhost = g_sceneTex.SampleLevel(g_sampClamp, uvGhost, 0.0f).rgb;

        // Crisp double-image offset (F278 side-by-side ghost silhouette!)
        float3 refr = lerp(refrMain, refrMain * 0.64f + refrGhost * 0.40f, uFxParams.y);

        // Mild cool steel tint so the displaced slab reads as an unmistakable physical cut in 3D space without glowing white
        float lum = dot(refr, float3(0.299f, 0.587f, 0.114f));
        float3 coldRefr = lerp(refr, float3(lum * 0.78f, lum * 0.88f, lum * 1.08f), 0.14f);
        float3 col = coldRefr * bodyTint;

        // Subtle dark prism edge refraction shadow + whisper-thin grazing optical sheen (NEVER bright white!)
        col *= (1.0f - edgeLip * 0.14f - isBevel * 0.24f);
        col += MaybeLinM(float3(0.42f, 0.62f, 0.88f)) * (fres * 0.12f);

        float a = saturate(lerp(0.86f, 0.96f, fres) * uCamPosAlpha.w);
        return float4(col, a * (1.0f - 0.85f * prot));
    } else {
        // Mode 2: Phase 5 Shattered Dark Obsidian Steel-Blue Mirror Shards (exact F313/F316/F320/F334!)
        float2 shiftUv = (uRefractVec.xy + float2(N.x, -N.y) * (uTintParams.w * 0.35f)) * (1.0f - 0.90f * prot);
        float2 uvMain  = clamp(suv - shiftUv, float2(0.002f, 0.002f), float2(0.998f, 0.998f));
        float3 envRefr = g_sceneTex.SampleLevel(g_sampClamp, uvMain, 0.0f).rgb;
        float albMod   = 0.82f + 0.28f * g_albTex.Sample(g_sampWrap, frac(i.uv)).r;

        // Narrow razor specular glints as wide dark mirror monoliths tumble across light directions
        float3 L1 = normalize(float3(0.45f, 0.80f, 0.38f));
        float3 L2 = normalize(float3(-0.62f, 0.42f, -0.66f));
        float spec = pow(saturate(dot(N, normalize(L1 + V))), 48.0f) * 2.20f
                   + pow(saturate(dot(N, normalize(L2 + V))), 64.0f) * 1.30f
                   + pow(1.0f - ndv, 1.5f) * 0.55f;   // M1b: 高反光碎片掠射亮边

        // Deep dark smoked obsidian-indigo mirror body (F313/F320/F334 dark reflective plates!)
        float3 darkBody = bodyTint * lerp(0.55f, 1.05f, fres) * albMod;
        float3 darkRefl = envRefr * MaybeLinM(float3(0.28f, 0.32f, 0.46f));
        float3 col = lerp(darkBody, darkRefl, lerp(0.42f, 0.18f, fres));

        // Restrained dark steel-blue cut edge (eliminates white aluminum window-frame artifact!)
        col += MaybeLinM(float3(0.26f, 0.34f, 0.52f)) * (isBevel * (0.34f + 0.30f * fres));
        col += MaybeLinM(float3(0.36f, 0.46f, 0.66f)) * (edgeLip * 0.30f);
        col += MaybeLinM(float3(0.84f, 0.92f, 1.00f)) * spec;

        float a = saturate(lerp(0.62f, 0.95f, saturate(fres * 0.7f + spec * 0.3f)) * uCamPosAlpha.w);
        return float4(col, a * (1.0f - 0.95f * prot));
    }
}
)";

// =========================================================================
// Shader 4: Fullscreen Optical Post-Process
//   - Phase 1: Radial 6-tap zoom blur + cyan/magenta aurora dispersion pulse from player center (F011-F028!)
//   - Phase 2: Clean ice-white center starburst + cool indigo-cyan vortex pull -> midnight void (NO muddy red/green RGB blocks!)
//   - Phase 3: Deep midnight indigo void (ready for true-3D spatial slashes on top!)
//   - Phase 4: True 3D WORLD-SPACE Volumetric Plane Slicing (via sceneDepth + invViewProj, ZERO 2D white lines!)
//              + True 3D Horizon Frost Mist + Deep Indigo-Cyan Nebula Sky Dome (exact F244-F309!)
//   - Phase 5: 0..0.060s 3D world fracture tremble + triple-ghost + razor Noto hilt flash -> instant natural world release!
// =========================================================================
const char* const kShaderJcePostSrc = R"(
cbuffer JcePostCB : register(b0) {
    row_major float4x4 uViewProj;
    row_major float4x4 uInvViewProj;
    float4 uPhaseParams;   // x = phase (1..6), y = phaseT, z = phaseElSec, w = totalElSec
    float4 uScreenParams;  // x = 1/W, y = 1/H, z = W/H, w = rtvIsSrgb
    float4 uFxParams;      // x = flashAlpha, y = clickFlash, z = seedF, w = hasValidDepthAndInv
    float4 uCamPosOriginU; // xyz = camPos, w = originScreenU
    float4 uOriginWorldV;  // xyz = originWorld, w = originScreenV
    float4 uCamFwdFlag;    // xyz = camFwd, w = originOnScreen
    float4 uHiltUvFlag;   // xy = 1P hilt/tsuba screen uv, z = valid, w = unused
};
Texture2D g_sceneTex      : register(t0);
Texture2D g_fractalTex    : register(t1);
Texture2D g_sceneDepthTex : register(t2);
SamplerState g_sampClamp : register(s0);
SamplerState g_sampWrap  : register(s1);

struct VS_OUT {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

VS_OUT VS_JcePost(uint id : SV_VertexID) {
    VS_OUT o;
    float2 p = float2((id == 1) ? 3.0f : -1.0f, (id == 2) ? -3.0f : 1.0f);
    o.pos = float4(p, 0.0f, 1.0f);
    o.uv  = float2(p.x * 0.5f + 0.5f, 0.5f - p.y * 0.5f);
    return o;
}

float3 MaybeLinP(float3 c) {
    return (uScreenParams.w > 0.5f) ? pow(max(c, 0.0f), 2.2f) : c;
}

float3 SampleScene(float2 uv) {
    return g_sceneTex.SampleLevel(g_sampClamp, clamp(uv, float2(0.001f, 0.001f), float2(0.999f, 0.999f)), 0.0f).rgb;
}

float2 SampleFracTop(float2 uv) {
    return g_fractalTex.SampleLevel(g_sampWrap, float2(frac(uv.x), 0.02f + frac(uv.y) * 0.44f), 0.0f).rg;
}

float Hash11(float p) {
    p = frac(p * 0.1031f);
    p *= p + 33.33f;
    p *= p + p;
    return frac(p);
}

// M1: screen-edge displacement fade + 3P player-centre / 1P hilt protect-zone weight
float JceScreenEdgeFade(float2 uv, float aspect) {
    float2 e = min(uv, 1.0f - uv);
    return smoothstep(0.0f, 0.16f, min(e.x * aspect, e.y));
}

float JceProtectWeight(float2 uv, float2 centerUv, float2 hiltUv, float aspect) {
    float2 dC = uv - centerUv;
    float pC = 1.0f - smoothstep(0.05f, 0.22f, length(float2(dC.x * aspect, dC.y)));
    float2 dH = uv - hiltUv;
    float pH = 1.0f - smoothstep(0.03f, 0.13f, length(float2(dH.x * aspect, dH.y)));
    return saturate(max(pC, pH));
}

// Reconstruct world position & world ray from screen UV and normalized depth [0=near, 1=far]
void ReconstructWorldPos(float2 uv, out float3 wp, out float3 rayDir, out float camDist, out bool isSky, out float rawDepth) {
    float ndcX = uv.x * 2.0f - 1.0f;
    float ndcY = 1.0f - uv.y * 2.0f;

    float4 farH = mul(uInvViewProj, float4(ndcX, ndcY, 0.995f, 1.0f));
    float3 farW = farH.xyz / max(1e-5f, abs(farH.w)) * (farH.w < 0.0f ? -1.0f : 1.0f);
    rayDir = normalize(farW - uCamPosOriginU.xyz);

    rawDepth = 1.0f;
    isSky = true;
    camDist = 26.0f;
    wp = uCamPosOriginU.xyz + rayDir * 26.0f;
    if (uFxParams.w > 0.5f) {
        rawDepth = g_sceneDepthTex.SampleLevel(g_sampClamp, uv, 0.0f).r;
        if (rawDepth > 0.0005f && rawDepth < 0.9985f) {
            float4 wpH = mul(uInvViewProj, float4(ndcX, ndcY, rawDepth, 1.0f));
            if (abs(wpH.w) > 1e-5f) {
                wp = wpH.xyz / wpH.w;
                camDist = length(wp - uCamPosOriginU.xyz);
                isSky = false;
                return;
            }
        }
    }
}

// True 3D World-Space Volumetric Plane Partition (6 bold 3D oblique cut planes anchored to originWorld!)
// Cuts literally bend across roads, car roofs, vertical walls & sky in true 3D perspective when turning the camera!
void EvalWorldSpaceCuts3D(float3 wp, float seed, out float cellId, out float minPlaneDistM, out float3 shiftWorld3D) {
    float3 rel = wp - uOriginWorldV.xyz;
    float idAcc = 0.0f;
    float minD  = 100.0f;

    [unroll]
    for (int k = 0; k < 6; ++k) {
        float fk = float(k);
        float a1 = Hash11(seed * 0.017f + fk * 19.37f) * 6.2831853f;
        float ny = (Hash11(seed * 0.031f + fk * 37.13f) - 0.45f) * 1.15f;
        float3 n = normalize(float3(cos(a1), ny, sin(a1)));
        float planeOff = (Hash11(seed * 0.053f + fk * 53.71f) - 0.5f) * 9.5f;
        float d = dot(rel, n) - planeOff;
        if (d > 0.0f) {
            idAcc += exp2(fk);
        }
        minD = min(minD, abs(d));
    }

    float h1 = Hash11(idAcc * 0.371f + seed * 0.011f);
    float h2 = Hash11(idAcc * 0.719f + seed * 0.023f);
    float h3 = Hash11(idAcc * 0.913f + seed * 0.037f);

    // Deterministic 3D spatial displacement vector in meters for each cut 3D volume cell
    shiftWorld3D = float3((h1 - 0.5f) * 1.35f, (h2 - 0.5f) * 0.55f, (h3 - 0.5f) * 1.35f);
    cellId = idAcc;
    minPlaneDistM = minD;
}

float4 PS_JcePost(VS_OUT i) : SV_TARGET {
    float phase  = uPhaseParams.x;
    float phaseT = uPhaseParams.y;
    float pEl    = uPhaseParams.z;
    float tAll   = uPhaseParams.w;
    float aspect = uScreenParams.z;
    float seed   = uFxParams.z;
    float2 uv    = i.uv;

    float2 burstCenter = (uCamFwdFlag.w > 0.5f)
                         ? clamp(float2(uCamPosOriginU.w, uOriginWorldV.w), float2(0.15f, 0.15f), float2(0.85f, 0.85f))
                         : float2(0.50f, 0.52f);
    float2 fromB  = uv - burstCenter;
    float  rBurst = length(float2(fromB.x * aspect, fromB.y));
    float2 rDirB  = (rBurst > 1e-4f) ? normalize(fromB) : float2(1.0f, 0.0f);

    float2 fromC  = uv - float2(0.5f, 0.5f);
    float  rDist  = length(float2(fromC.x * aspect, fromC.y));
    float2 rDir   = (rDist > 1e-4f) ? normalize(fromC) : float2(1.0f, 0.0f);

    float3 col = SampleScene(uv);

    if (phase < 1.5f) {
        // Phase 1: Radial 6-tap Aurora Shockwave Zoom Blur + Cyan/Magenta Prism Dispersion (exact F011-F028!)
        float burstEnv = sin(saturate((pEl - 0.04f) / 0.50f) * 3.1415926f);
        if (burstEnv > 0.005f) {
            float3 blurAcc = float3(0.0f, 0.0f, 0.0f);
            float zoomStr  = 0.055f * burstEnv * smoothstep(0.04f, 0.72f, rBurst);
            [unroll]
            for (int k = 0; k < 6; ++k) {
                float fk = float(k) / 5.0f;
                float2 sUv = uv - fromB * (zoomStr * fk);
                blurAcc += SampleScene(sUv);
            }
            float3 zoomed = blurAcc / 6.0f;

            // Chromatic prism shift: cyan inward, dreamy magenta-pink outward (F011-F024!)
            float ca = 0.015f * burstEnv * smoothstep(0.08f, 0.85f, rBurst);
            float3 prism;
            prism.r = SampleScene(uv - rDirB * ca * 1.15f).r;
            prism.g = zoomed.g;
            prism.b = SampleScene(uv + rDirB * ca * 1.15f).b;
            col = lerp(zoomed, prism, 0.65f);

            // Soft aurora halo bloom concentrated near burst origin -> magenta outer rim
            float coreGlow = exp(-rBurst * 2.2f) * burstEnv;
            float ringGlow = exp(-pow((rBurst - 0.45f * saturate(pEl / 0.45f) - 0.12f) * 4.5f, 2.0f)) * burstEnv;
            col += MaybeLinP(float3(0.42f, 0.90f, 1.00f)) * (coreGlow * 0.34f);
            col += MaybeLinP(float3(0.76f, 0.32f, 0.88f)) * (ringGlow * 0.18f);
        }

        // Cool blue pressure vignette as domain stabilizes (F048-F095)
        float vig = smoothstep(0.38f, 1.02f, rDist) * (0.20f + 0.28f * phaseT);
        col = lerp(col, col * MaybeLinP(float3(0.68f, 0.86f, 1.12f)), vig * 0.58f);
        col += MaybeLinP(float3(0.32f, 0.85f, 1.00f)) * (uFxParams.x * 0.18f);
    } else if (phase < 2.5f) {
        // Phase 2: Crisp Single-Center Ice-White Anamorphic Flash + Silky Cool Indigo-Cyan Suction Vortex -> Midnight Void!
        // (Zero muddy red/green RGB blotches, zero dead double horizontal bars!)
        float flashEnv = exp(-phaseT * 6.5f);
        float vortexEnv = sin(saturate(phaseT * 1.35f) * 3.1415926f);

        float2 fA = SampleFracTop(uv * 2.4f + float2(pEl * 0.55f, -pEl * 0.35f));
        float2 swirlOff = (fA - 0.5f) * (0.014f * vortexEnv) - rDirB * (0.022f * vortexEnv * smoothstep(0.05f, 0.90f, rBurst));

        // Clean cool chromatic edge dispersion (indigo-cyan only, silky!)
        float ca = 0.008f * vortexEnv * smoothstep(0.08f, 0.85f, rBurst);
        col.r = SampleScene(uv + swirlOff + rDirB * ca).r;
        col.g = SampleScene(uv + swirlOff).g;
        col.b = SampleScene(uv + swirlOff - rDirB * ca).b;

        // Subtle sapphire-violet spatial vortex aura
        float vortexGlow = saturate(fA.r * 1.35f) * vortexEnv * smoothstep(0.10f, 0.78f, rBurst);
        col += MaybeLinP(float3(0.18f, 0.45f, 0.98f)) * (vortexGlow * 0.22f);

        // Smooth transition into deep midnight indigo void (F122 -> F144)
        float darkAmt = smoothstep(0.18f, 0.90f, phaseT);
        float lum = dot(col, float3(0.299f, 0.587f, 0.114f));
        float3 voidCol = lerp(col, float3(lum * 0.28f, lum * 0.46f, lum * 1.06f), 0.74f) * (1.0f - 0.72f * darkAmt);
        col = lerp(col, voidCol, darkAmt);

        // Single sharp horizontal + radial ice-white center draw-flash (exact F112!)
        float2 dB = uv - burstCenter;
        float hFlare = exp(-abs(dB.y) * 95.0f) * exp(-abs(dB.x) * 1.25f) * flashEnv;
        float cBloom = exp(-rBurst * 4.5f) * flashEnv;
        col += MaybeLinP(float3(0.74f, 0.95f, 1.00f)) * (hFlare * 1.55f + cBloom * 0.75f);
        col += MaybeLinP(float3(0.84f, 0.97f, 1.00f)) * (uFxParams.x * 0.22f);
    } else if (phase < 3.5f) {
        // Phase 3: Deep midnight void backdrop (true-3D spatial slashes render right on top!)
        float lum = dot(col, float3(0.299f, 0.587f, 0.114f));
        float lift = smoothstep(0.82f, 1.0f, phaseT) * 0.42f;
        float3 voidCol = lerp(col, float3(lum * 0.28f, lum * 0.46f, lum * 1.02f), 0.74f) * (0.28f + lift);
        col = voidCol * lerp(1.06f, 0.74f, smoothstep(0.30f, 0.95f, rDist));
    } else if (phase < 4.5f) {
        // Phase 4: True 3D WORLD-SPACE Volumetric Fracture + True 3D Horizon Frost Mist + Nebula Sky (ZERO 2D white lines!)
        float3 wp, rayDir;
        float camDist, rawDepth;
        bool isSky;
        ReconstructWorldPos(uv, wp, rayDir, camDist, isSky, rawDepth);

        float cellId, minPlaneDistM;
        float3 shift3D;
        EvalWorldSpaceCuts3D(wp, seed, cellId, minPlaneDistM, shift3D);

        // Protect ultra-close 1P hands/katana (< 1.15m) from being torn apart by far world planes,
        // while keeping 3P player (~2.5m+) and the entire 3D city/cars/buildings/sky 100% fractured in true 3D!
        float distWeight = isSky ? 1.0f : smoothstep(0.95f, 1.45f, camDist);
        if (uFxParams.w > 0.5f && rawDepth < 0.014f) distWeight = 0.0f;

        // ---- M1: 收刀折射位移约 30% + 屏幕边缘渐隐 + 中心/刀镡保护区 ----
        float edgeFade = JceScreenEdgeFade(uv, aspect);
        float protect  = JceProtectWeight(uv, burstCenter, uHiltUvFlag.xy, aspect);
        float refrW    = distWeight * edgeFade * (1.0f - 0.90f * protect);

        // Project 3D displaced world coordinate back to screen UV -> genuine 3D perspective displacement!
        float2 refrUv = uv;
        float4 shiftedClip = mul(uViewProj, float4(wp + shift3D * (0.30f * refrW), 1.0f));
        if (shiftedClip.w > 0.05f) {
            float2 projUv = float2(shiftedClip.x / shiftedClip.w * 0.5f + 0.5f,
                                   0.5f - shiftedClip.y / shiftedClip.w * 0.5f);
            float2 deltaUv = projUv - uv;
            // Clamp max shift to +/- 72px to avoid extreme UV stretching near silhouette boundaries
            float2 maxShift = float2(72.0f, 54.0f) * uScreenParams.xy;
            deltaUv = clamp(deltaUv, -maxShift, maxShift);
            refrUv = uv + deltaUv * refrW;
            // Guard against dragging close 1P hands into displaced background pixels
            if (uFxParams.w > 0.5f && refrW > 0.2f) {
                float dRef = g_sceneDepthTex.SampleLevel(g_sampClamp, clamp(refrUv, 0.002f, 0.998f), 0.0f).r;
                if (dRef < 0.014f) refrUv = uv - deltaUv * (refrW * 0.5f);
            }
        }

        float3 refrCol;
        refrCol.r = SampleScene(refrUv + float2(0.0014f, 0.0f) * refrW).r;
        refrCol.g = SampleScene(refrUv).g;
        refrCol.b = SampleScene(refrUv - float2(0.0014f, 0.0f) * refrW).b;

        // Subtle cool steel-blue vs slate-indigo tone shift per 3D world cell (NO white lines!)
        float h1 = Hash11(cellId * 0.419f + seed * 0.019f);
        float h2 = Hash11(cellId * 0.787f + seed * 0.031f);
        float lum = dot(refrCol, float3(0.299f, 0.587f, 0.114f));
        // M1: halve the blue-violet stasis tint; the centre/hilt zone keeps more true scene colour
        float3 stasisBase = lerp(refrCol, float3(lum * 0.80f, lum * 0.86f, lum * 1.02f), 0.21f);
        float3 cellTint = lerp(MaybeLinP(float3(0.84f, 0.90f, 1.04f)),
                               MaybeLinP(float3(0.92f, 0.86f, 1.06f)), h1);
        cellTint = lerp(float3(1.0f, 1.0f, 1.0f), cellTint, 0.50f);
        float tintW = distWeight * (1.0f - 0.50f * protect);
        col = stasisBase * lerp(float3(1.0f, 1.0f, 1.0f), cellTint * lerp(0.86f, 1.04f, h2), tintW);

        // Extremely subtle 3D-world-anchored dark refraction crease (defined in 3D meters, NOT 2D screen lines!)
        float crease3D = (1.0f - smoothstep(0.005f, 0.045f, minPlaneDistM)) * distWeight * (isSky ? 0.25f : 0.65f);
        col *= (1.0f - crease3D * 0.22f * (1.0f - 0.8f * protect));

        // Signature DMC5 F244-F309 atmosphere driven by TRUE 3D world ray elevation (rayDir.y) & world distance!
        float distFog = isSky ? 1.0f : smoothstep(7.0f, 34.0f, camDist);
        // 1) Pale cool frost band along the real 3D horizon (rayDir.y ~ 0)
        float horizonBand = exp(-pow((rayDir.y - 0.01f) * 6.2f, 2.0f)) * distFog;
        col = lerp(col, MaybeLinP(float3(0.56f, 0.62f, 0.72f)), horizonBand * 0.38f);
        // 2) Deep indigo-cyan nebula canopy in the upper 3D sky (rayDir.y > 0.06)
        float skyElev = smoothstep(0.05f, 0.48f, rayDir.y) * (isSky ? 0.72f : distFog * 0.45f);
        float2 fNeb = SampleFracTop(float2(atan2(rayDir.z, rayDir.x) * 0.48f + tAll * 0.008f, rayDir.y * 1.6f));
        float3 nebulaCol = lerp(MaybeLinP(float3(0.08f, 0.16f, 0.34f)),
                                MaybeLinP(float3(0.22f, 0.46f, 0.74f)), fNeb.r);
        col = lerp(col, nebulaCol, skyElev * (0.48f + 0.28f * fNeb.g));
    } else if (phase < 5.5f) {
        // Phase 5: 0..0.060s 3D world fracture critical tremble + triple-ghost (F310!) -> 0.060s+ instant release to natural world!
        if (pEl < 0.060f) {
            float3 wp, rayDir;
            float camDist, rawDepth;
            bool isSky;
            ReconstructWorldPos(uv, wp, rayDir, camDist, isSky, rawDepth);

            float cellId, minPlaneDistM;
            float3 shift3D;
            EvalWorldSpaceCuts3D(wp, seed, cellId, minPlaneDistM, shift3D);
            float distWeight = isSky ? 1.0f : smoothstep(0.95f, 1.45f, camDist);
            if (uFxParams.w > 0.5f && rawDepth < 0.014f) distWeight = 0.0f;

            float jitter = sin(pEl * 360.0f) * 0.25f;
            float edgeFade = JceScreenEdgeFade(uv, aspect);
            float protect  = JceProtectWeight(uv, burstCenter, uHiltUvFlag.xy, aspect);
            float refrW    = distWeight * edgeFade * (1.0f - 0.90f * protect);
            float2 refrUv = uv;
            float4 shiftedClip = mul(uViewProj, float4(wp + shift3D * (0.30f * (1.25f + jitter) * refrW), 1.0f));
            if (shiftedClip.w > 0.05f) {
                float2 projUv = float2(shiftedClip.x / shiftedClip.w * 0.5f + 0.5f,
                                       0.5f - shiftedClip.y / shiftedClip.w * 0.5f);
                float2 deltaUv = clamp(projUv - uv, float2(-90.0f, -65.0f) * uScreenParams.xy, float2(90.0f, 65.0f) * uScreenParams.xy);
                refrUv = uv + deltaUv * refrW;
            }
            // Crisp horizontal triple-image split at the exact Noto click frame (F310!)
            float3 c0 = SampleScene(refrUv);
            float3 c1 = SampleScene(refrUv + float2(24.0f, 0.0f) * uScreenParams.xy * refrW);
            float3 c2 = SampleScene(refrUv - float2(24.0f, 0.0f) * uScreenParams.xy * refrW);
            col = (c0 * 0.58f + c1 * 0.23f + c2 * 0.23f) * MaybeLinP(float3(0.86f, 0.93f, 1.05f));
        } else {
            // Instant shatter release shockwave fading rapidly to crisp natural DL1 world!
            float shockT = saturate((pEl - 0.060f) / 0.22f);
            float ca = (1.0f - shockT) * 0.011f * smoothstep(0.10f, 0.90f, rDist);
            col.r = SampleScene(uv + rDir * ca).r;
            col.b = SampleScene(uv - rDir * ca).b;
            float coolFade = 1.0f - saturate((pEl - 0.060f) / 0.28f);
            col = lerp(col, col * MaybeLinP(float3(0.90f, 0.95f, 1.03f)), coolFade * 0.35f);
        }

        // Razor Noto sheath-click starburst + sleek horizontal ice-white lens flare (exact F308-F310!)
        float cf = uFxParams.y;
        if (cf > 0.01f) {
            float2 hiltUv = uHiltUvFlag.xy;   // M1b: 星芒锚在真实刀镡/刀柄投影上(此前硬编码会错位)
            float2 dH = uv - hiltUv;
            float hBar = exp(-abs(dH.y) * 140.0f) * exp(-abs(dH.x) * 1.55f);
            float vBar = exp(-abs(dH.x * aspect) * 95.0f) * exp(-abs(dH.y) * 14.0f);
            float core = exp(-length(float2(dH.x * aspect, dH.y)) * 28.0f);
            col += MaybeLinP(float3(0.76f, 0.96f, 1.00f)) * ((hBar * 1.55f + vBar * 0.85f + core * 1.95f) * cf);
        }
        col += MaybeLinP(float3(0.80f, 0.95f, 1.00f)) * (uFxParams.x * 0.16f);
    } else {
        float fade = 1.0f - phaseT;
        col = lerp(col, col * MaybeLinP(float3(0.96f, 0.98f, 1.02f)), fade * 0.18f);
    }

    return float4(col, 1.0f);
}
)";

// =========================================================================
// Internal GPU State
// =========================================================================
constexpr int    kNumPrismShapes = 6;
constexpr size_t kMaxRibbonVerts = 65536;

struct PrismMeshGpu {
    ID3D11Buffer* vb     = nullptr;
    ID3D11Buffer* ib     = nullptr;
    UINT          idxCnt = 0;
};

ID3D11VertexShader* g_vsDomain  = nullptr;
ID3D11PixelShader*  g_psDomain  = nullptr;
ID3D11Buffer*       g_cbDomain  = nullptr;

ID3D11VertexShader* g_vsRibbon  = nullptr;
ID3D11PixelShader*  g_psRibbon  = nullptr;
ID3D11InputLayout*  g_ilRibbon  = nullptr;
ID3D11Buffer*       g_vbRibbon  = nullptr;
ID3D11Buffer*       g_cbRibbon  = nullptr;

ID3D11VertexShader* g_vsMirror  = nullptr;
ID3D11PixelShader*  g_psMirror  = nullptr;
ID3D11Buffer*       g_cbMirror  = nullptr;

ID3D11VertexShader* g_vsPost    = nullptr;
ID3D11PixelShader*  g_psPost    = nullptr;
ID3D11Buffer*       g_cbPost    = nullptr;

PrismMeshGpu        g_prismMeshes[kNumPrismShapes] = {};
bool                g_ready = false;

// World-locked high-sky eclipse anchor (captured once per JCE cast so turning camera reveals true 3D sky parallax!)
uint32_t            g_eclipseSeed     = 0;
Vec3                g_eclipseWorldPos = {0.0f, 0.0f, 0.0f};

// Read-only depth-stencil state for the Layer 4 "occluded silhouette" pass of the blue flame wall.
// DepthEnable=TRUE, DepthWriteMask=ZERO, DepthFunc=GREATER -> the fragment passes ONLY where the
// domain wall sits BEHIND cars / obstacles already present in the depth buffer, revealing the 40m
// ring as a faint translucent blue ghost instead of looking severed at waist height.
// Against a cleared 1.0f depth buffer GREATER is always FALSE, so it can never double-brighten
// the normal unoccluded (LESS_EQUAL) wall draw.
ID3D11DepthStencilState* g_dss3DReadOnlyOccluded = nullptr;

// =========================================================================
// Math & Deterministic Hash Helpers
// =========================================================================
inline uint32_t HashU32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

inline float Hash01(uint32_t seed, uint32_t idx) {
    return static_cast<float>(HashU32(seed ^ (idx * 0x9E3779B9u)) & 0x00FFFFFFu) / 16777216.0f;
}

inline Vec3 VAdd(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 VSub(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 VMul(const Vec3& a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float VDot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float VLenSq(const Vec3& a) { return a.x * a.x + a.y * a.y + a.z * a.z; }
inline Vec3 VCross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline Vec3 VNorm(const Vec3& a, const Vec3& fb = {0.0f, 1.0f, 0.0f}) {
    float l = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
    return (l > 1e-5f) ? Vec3{a.x / l, a.y / l, a.z / l} : fb;
}

// Gauss-Jordan 4x4 matrix inversion in double precision (row-major M * invM = I)
bool InvertMatrix4x4(const Mtx44& in, float out[16]) {
    double a[4][8]{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            a[r][c]     = static_cast<double>(in.m[r][c]);
            a[r][c + 4] = (r == c) ? 1.0 : 0.0;
        }
    }
    for (int col = 0; col < 4; ++col) {
        int piv = col;
        double maxAbs = std::fabs(a[col][col]);
        for (int r = col + 1; r < 4; ++r) {
            double v = std::fabs(a[r][col]);
            if (v > maxAbs) { maxAbs = v; piv = r; }
        }
        if (maxAbs < 1e-12) {
            for (int i = 0; i < 16; ++i) out[i] = ((i % 5) == 0) ? 1.0f : 0.0f;
            return false;
        }
        if (piv != col) {
            for (int c = 0; c < 8; ++c) std::swap(a[col][c], a[piv][c]);
        }
        double invP = 1.0 / a[col][col];
        for (int c = 0; c < 8; ++c) a[col][c] *= invP;
        for (int r = 0; r < 4; ++r) {
            if (r == col) continue;
            double factor = a[r][col];
            for (int c = 0; c < 8; ++c) a[r][c] -= factor * a[col][c];
        }
    }
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            out[r * 4 + c] = static_cast<float>(a[r][c + 4]);
        }
    }
    return true;
}

bool ProjectWorldToUV(const Mtx44& vp, const Vec3& wp, float& outU, float& outV) {
    float cx = vp.m[0][0] * wp.x + vp.m[0][1] * wp.y + vp.m[0][2] * wp.z + vp.m[0][3];
    float cy = vp.m[1][0] * wp.x + vp.m[1][1] * wp.y + vp.m[1][2] * wp.z + vp.m[1][3];
    float cw = vp.m[3][0] * wp.x + vp.m[3][1] * wp.y + vp.m[3][2] * wp.z + vp.m[3][3];
    if (cw <= 0.05f) return false;
    float invW = 1.0f / cw;
    outU = (cx * invW) * 0.5f + 0.5f;
    outV = 0.5f - (cy * invW) * 0.5f;
    return true;
}

// Compute projected 2D screen-space UV shift corresponding to a 3D world-space offset at position wp
void ComputeProjectedShiftUV(const Mtx44& vp, const Vec3& wp, const Vec3& worldOffset,
                             float maxShiftU, float maxShiftV, float& outDu, float& outDv) {
    float u0 = 0.5f, v0 = 0.5f, u1 = 0.5f, v1 = 0.5f;
    if (ProjectWorldToUV(vp, wp, u0, v0) && ProjectWorldToUV(vp, VAdd(wp, worldOffset), u1, v1)) {
        outDu = std::max(-maxShiftU, std::min(maxShiftU, u1 - u0));
        outDv = std::max(-maxShiftV, std::min(maxShiftV, v1 - v0));
    } else {
        outDu = maxShiftU * 0.45f;
        outDv = maxShiftV * 0.20f;
    }
}

// M1: shared screen-space protect anchors — 3P player torso centre + 1P hilt/tsuba.
void ComputeJceProtectUv(const RenderFrameSnapshot& snap, float& outCU, float& outCV,
                         float& outHU, float& outHV) {
    outCU = 0.5f; outCV = 0.52f;
    if (snap.hasCamera) {
        Vec3 pcW = {snap.jce.originWorld.x, snap.jce.originWorld.y + 1.10f, snap.jce.originWorld.z};
        if (VLenSq(VSub(pcW, snap.camPos)) > 1.96f) {
            float ou = 0.5f, ov = 0.52f;
            if (ProjectWorldToUV(snap.viewProj, pcW, ou, ov)) { outCU = ou; outCV = ov; }
        }
    }
    outHU = 0.45f; outHV = 0.56f;   // 1P click-starburst anchor fallback
    if (snap.hiltPosValid) {
        float hu = 0.45f, hv = 0.56f;
        if (ProjectWorldToUV(snap.viewProj, snap.hiltWorldPos, hu, hv) &&
            hu > 0.0f && hu < 1.0f && hv > 0.0f && hv < 1.0f) { outHU = hu; outHV = hv; }
    }
}

// Build a wide, sharp-angled extruded 3D prism mirror plate (front + back + sleek beveled side edge!)
bool BuildExtrudedPrismMesh(ID3D11Device* dev, const std::vector<std::pair<float, float>>& poly2D,
                            float halfThick, PrismMeshGpu& outMesh) {
    const size_t n = poly2D.size();
    if (n < 3) return false;

    std::vector<MeshVertex3D> verts;
    std::vector<uint16_t> idx;

    float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
    for (const auto& pt : poly2D) {
        minX = std::min(minX, pt.first);
        maxX = std::max(maxX, pt.first);
        minY = std::min(minY, pt.second);
        maxY = std::max(maxY, pt.second);
    }
    float invW = 1.0f / std::max(1e-4f, maxX - minX);
    float invH = 1.0f / std::max(1e-4f, maxY - minY);

    uint16_t frontBase = static_cast<uint16_t>(verts.size());
    for (size_t i = 0; i < n; ++i) {
        float x = poly2D[i].first, y = poly2D[i].second;
        verts.push_back({x, y, halfThick, 0.0f, 0.0f, 1.0f, (x - minX) * invW, (y - minY) * invH});
    }
    for (size_t i = 1; i + 1 < n; ++i) {
        idx.push_back(frontBase);
        idx.push_back(static_cast<uint16_t>(frontBase + i));
        idx.push_back(static_cast<uint16_t>(frontBase + i + 1));
    }

    uint16_t backBase = static_cast<uint16_t>(verts.size());
    for (size_t i = 0; i < n; ++i) {
        float x = poly2D[i].first, y = poly2D[i].second;
        verts.push_back({x, y, -halfThick, 0.0f, 0.0f, -1.0f, (x - minX) * invW, (y - minY) * invH});
    }
    for (size_t i = 1; i + 1 < n; ++i) {
        idx.push_back(backBase);
        idx.push_back(static_cast<uint16_t>(backBase + i + 1));
        idx.push_back(static_cast<uint16_t>(backBase + i));
    }

    for (size_t i = 0; i < n; ++i) {
        size_t j = (i + 1) % n;
        float x0 = poly2D[i].first, y0 = poly2D[i].second;
        float x1 = poly2D[j].first, y1 = poly2D[j].second;
        float ex = x1 - x0, ey = y1 - y0;
        float el = std::max(1e-4f, std::hypot(ex, ey));
        float nx = ey / el, ny = -ex / el;

        uint16_t b = static_cast<uint16_t>(verts.size());
        verts.push_back({x0, y0,  halfThick, nx, ny, 0.12f, 1.25f, 0.0f});
        verts.push_back({x1, y1,  halfThick, nx, ny, 0.12f, 1.75f, 0.0f});
        verts.push_back({x1, y1, -halfThick, nx, ny, -0.12f, 1.75f, 1.0f});
        verts.push_back({x0, y0, -halfThick, nx, ny, -0.12f, 1.25f, 1.0f});
        idx.push_back(b + 0); idx.push_back(b + 1); idx.push_back(b + 2);
        idx.push_back(b + 0); idx.push_back(b + 2); idx.push_back(b + 3);
    }

    D3D11_BUFFER_DESC vbd{};
    vbd.ByteWidth = static_cast<UINT>(verts.size() * sizeof(MeshVertex3D));
    vbd.Usage     = D3D11_USAGE_IMMUTABLE;
    vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vsd{verts.data(), 0, 0};
    if (FAILED(dev->CreateBuffer(&vbd, &vsd, &outMesh.vb))) return false;

    D3D11_BUFFER_DESC ibd{};
    ibd.ByteWidth = static_cast<UINT>(idx.size() * sizeof(uint16_t));
    ibd.Usage     = D3D11_USAGE_IMMUTABLE;
    ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA isd{idx.data(), 0, 0};
    if (FAILED(dev->CreateBuffer(&ibd, &isd, &outMesh.ib))) {
        SafeRelease(outMesh.vb);
        return false;
    }
    outMesh.idxCnt = static_cast<UINT>(idx.size());
    return true;
}

// =========================================================================
// True-3D Ribbon / Billboard Geometry Builders
// =========================================================================
void Push3DRibbonSegment(std::vector<RibbonVertex3D>& out,
                         const Vec3& p0, const Vec3& p1,
                         const Vec3& camPos,
                         float halfW0, float halfW1,
                         float u0, float u1,
                         float r, float g, float b, float a) {
    Vec3 dir = VSub(p1, p0);
    Vec3 mid = VMul(VAdd(p0, p1), 0.5f);
    Vec3 toCam = VSub(camPos, mid);
    Vec3 side = VNorm(VCross(dir, toCam), {0.0f, 1.0f, 0.0f});

    Vec3 a0 = VAdd(p0, VMul(side,  halfW0));
    Vec3 b0 = VSub(p0, VMul(side,  halfW0));
    Vec3 a1 = VAdd(p1, VMul(side,  halfW1));
    Vec3 b1 = VSub(p1, VMul(side,  halfW1));

    out.push_back({a0.x, a0.y, a0.z, u0, 0.0f, r, g, b, a});
    out.push_back({b0.x, b0.y, b0.z, u0, 1.0f, r, g, b, a});
    out.push_back({b1.x, b1.y, b1.z, u1, 1.0f, r, g, b, a});
    out.push_back({a0.x, a0.y, a0.z, u0, 0.0f, r, g, b, a});
    out.push_back({b1.x, b1.y, b1.z, u1, 1.0f, r, g, b, a});
    out.push_back({a1.x, a1.y, a1.z, u1, 0.0f, r, g, b, a});
}

void Push3DPlaneQuad(std::vector<RibbonVertex3D>& out,
                     const Vec3& center, const Vec3& axisX, const Vec3& axisY,
                     float u0, float v0, float u1, float v1,
                     float r, float g, float b, float a) {
    Vec3 p0 = VSub(VSub(center, axisX), axisY);
    Vec3 p1 = VSub(VAdd(center, axisX), axisY);
    Vec3 p2 = VAdd(VAdd(center, axisX), axisY);
    Vec3 p3 = VAdd(VSub(center, axisX), axisY);
    out.push_back({p0.x, p0.y, p0.z, u0, v0, r, g, b, a});
    out.push_back({p1.x, p1.y, p1.z, u1, v0, r, g, b, a});
    out.push_back({p2.x, p2.y, p2.z, u1, v1, r, g, b, a});
    out.push_back({p0.x, p0.y, p0.z, u0, v0, r, g, b, a});
    out.push_back({p2.x, p2.y, p2.z, u1, v1, r, g, b, a});
    out.push_back({p3.x, p3.y, p3.z, u0, v1, r, g, b, a});
}

void FlushRibbons3D(const SharedResources& r, const Mtx44& vp,
                    const std::vector<RibbonVertex3D>& verts,
                    int mode, float aux, bool additive, bool useDepth,
                    ID3D11ShaderResourceView* texSrv, float timeSec) {
    if (verts.empty() || !g_vsRibbon || !g_psRibbon || !g_ilRibbon || !g_vbRibbon || !g_cbRibbon) return;
    size_t cnt = std::min(verts.size(), kMaxRibbonVerts);

    JceRibbonCB cb{};
    std::memcpy(cb.viewProj, vp.m, sizeof(cb.viewProj));
    cb.modeParams[0] = static_cast<float>(mode);
    cb.modeParams[1] = r.rtvIsSrgb ? 1.0f : 0.0f;
    cb.modeParams[2] = aux;
    cb.modeParams[3] = timeSec;

    D3D11_MAPPED_SUBRESOURCE mpCB{};
    if (FAILED(r.ctx->Map(g_cbRibbon, 0, D3D11_MAP_WRITE_DISCARD, 0, &mpCB))) return;
    std::memcpy(mpCB.pData, &cb, sizeof(cb));
    r.ctx->Unmap(g_cbRibbon, 0);

    D3D11_MAPPED_SUBRESOURCE mpV{};
    if (FAILED(r.ctx->Map(g_vbRibbon, 0, D3D11_MAP_WRITE_DISCARD, 0, &mpV))) return;
    std::memcpy(mpV.pData, verts.data(), cnt * sizeof(RibbonVertex3D));
    r.ctx->Unmap(g_vbRibbon, 0);

    FLOAT zeroBF[4] = {0, 0, 0, 0};
    r.ctx->OMSetRenderTargets(1, &r.rtv, useDepth ? r.activeDSV : nullptr);
    r.ctx->VSSetShader(g_vsRibbon, nullptr, 0);
    r.ctx->PSSetShader(g_psRibbon, nullptr, 0);
    r.ctx->IASetInputLayout(g_ilRibbon);
    r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    UINT st = sizeof(RibbonVertex3D), of = 0;
    r.ctx->IASetVertexBuffers(0, 1, &g_vbRibbon, &st, &of);
    r.ctx->VSSetConstantBuffers(0, 1, &g_cbRibbon);
    r.ctx->PSSetConstantBuffers(0, 1, &g_cbRibbon);
    if (texSrv) {
        r.ctx->PSSetShaderResources(0, 1, &texSrv);
    }
    r.ctx->PSSetSamplers(0, 1, &r.sampWrap);
    r.ctx->OMSetBlendState(additive ? r.blendAdd : r.blendAlpha, zeroBF, 0xFFFFFFFF);
    r.ctx->OMSetDepthStencilState(useDepth ? r.dss3DReadOnly : r.dssNoDepth, 0);
    r.ctx->RSSetState(r.rsNoCull);
    r.ctx->Draw(static_cast<UINT>(cnt), 0);
    if (texSrv) {
        ID3D11ShaderResourceView* nullOne = nullptr;
        r.ctx->PSSetShaderResources(0, 1, &nullOne);
    }
}

void DrawDomainPass(const SharedResources& r, const RenderFrameSnapshot& snap,
                    int mode, const Vec3& origin, float radius, float innerRadius,
                    float heightOrAmp, float alpha,
                    float tr, float tg, float tb, float glowMul, bool additive,
                    bool occludedPass = false) {
    if (!g_vsDomain || !g_psDomain || !g_cbDomain || !r.vbPipe || !r.ibPipe || r.pipeIdxCnt == 0) return;
    if (alpha <= 0.004f) return;
    // Occluded-silhouette pass needs its own GREATER depth state; bail out safely if it is missing.
    if (occludedPass && !g_dss3DReadOnlyOccluded) return;

    ID3D11ShaderResourceView* fracSrv  = r.srvFractal ? r.srvFractal : r.srvCaustics;
    ID3D11ShaderResourceView* causSrv  = r.srvCaustics ? r.srvCaustics : fracSrv;
    ID3D11ShaderResourceView* magicSrv = r.srvMagicFog ? r.srvMagicFog : (r.srvSmoke ? r.srvSmoke : fracSrv);
    if (!fracSrv || !causSrv || !magicSrv) return;
    ID3D11ShaderResourceView* srvs[3] = {fracSrv, causSrv, magicSrv};

    JceDomainCB cb{};
    std::memcpy(cb.viewProj, snap.viewProj.m, sizeof(cb.viewProj));
    cb.originAndRadius[0] = origin.x;
    cb.originAndRadius[1] = origin.y;
    cb.originAndRadius[2] = origin.z;
    cb.originAndRadius[3] = radius;
    cb.camPosTime[0]      = snap.camPos.x;
    cb.camPosTime[1]      = snap.camPos.y;
    cb.camPosTime[2]      = snap.camPos.z;
    cb.camPosTime[3]      = snap.jce.totalElSec;
    cb.params0[0]         = heightOrAmp;
    cb.params0[1]         = alpha;
    cb.params0[2]         = static_cast<float>(mode);
    cb.params0[3]         = r.rtvIsSrgb ? 1.0f : 0.0f;
    cb.params1[0]         = snap.jce.phaseT;
    cb.params1[1]         = snap.jce.phaseElSec;
    cb.params1[2]         = innerRadius;
    cb.params1[3]         = std::floor(snap.jce.totalElSec * 20.0f);
    cb.tintColor[0]       = tr;
    cb.tintColor[1]       = tg;
    cb.tintColor[2]       = tb;
    cb.tintColor[3]       = glowMul;

    D3D11_MAPPED_SUBRESOURCE mp{};
    if (FAILED(r.ctx->Map(g_cbDomain, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) return;
    std::memcpy(mp.pData, &cb, sizeof(cb));
    r.ctx->Unmap(g_cbDomain, 0);

    FLOAT zeroBF[4] = {0, 0, 0, 0};
    r.ctx->OMSetRenderTargets(1, &r.rtv, r.activeDSV);
    r.ctx->VSSetShader(g_vsDomain, nullptr, 0);
    r.ctx->PSSetShader(g_psDomain, nullptr, 0);
    r.ctx->IASetInputLayout(r.ilMesh3D);
    r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    UINT st = sizeof(MeshVertex3D), of = 0;
    r.ctx->IASetVertexBuffers(0, 1, &r.vbPipe, &st, &of);
    r.ctx->IASetIndexBuffer(r.ibPipe, DXGI_FORMAT_R16_UINT, 0);
    r.ctx->VSSetConstantBuffers(0, 1, &g_cbDomain);
    r.ctx->PSSetConstantBuffers(0, 1, &g_cbDomain);
    r.ctx->PSSetShaderResources(0, 3, srvs);
    r.ctx->PSSetSamplers(0, 1, &r.sampWrap);
    r.ctx->OMSetBlendState(additive ? r.blendAdd : r.blendAlpha, zeroBF, 0xFFFFFFFF);
    r.ctx->OMSetDepthStencilState(occludedPass ? g_dss3DReadOnlyOccluded : r.dss3DReadOnly, 0);
    r.ctx->RSSetState(r.rsNoCull);
    r.ctx->DrawIndexed(r.pipeIdxCnt, 0, 0);

    ID3D11ShaderResourceView* nullSrvs[3] = {nullptr, nullptr, nullptr};
    r.ctx->PSSetShaderResources(0, 3, nullSrvs);
}

void EnsureEclipseWorldAnchor(const RenderFrameSnapshot& snap) {
    const uint32_t s = snap.jce.seed;
    if (s == 0 || s == g_eclipseSeed) return;
    g_eclipseSeed = s;
    Vec3 fwdH = VNorm({snap.camFwd.x, 0.0f, snap.camFwd.z}, {0.0f, 0.0f, 1.0f});
    Vec3 rgtH = VNorm(VCross({0.0f, 1.0f, 0.0f}, fwdH), {1.0f, 0.0f, 0.0f});
    // Place high in sky slightly right-forward of cast heading, then lock strictly in 3D world space!
    Vec3 dir = VNorm(VAdd(VMul(fwdH, 0.90f), VMul(rgtH, 0.36f)), fwdH);
    g_eclipseWorldPos = {
        snap.jce.originWorld.x + dir.x * 22.0f,
        snap.jce.originWorld.y + 11.5f,
        snap.jce.originWorld.z + dir.z * 22.0f
    };
}

void RenderHighSkyEclipse3D(const RenderFrameSnapshot& snap, const SharedResources& r, float alpha) {
    if (alpha <= 0.01f) return;
    EnsureEclipseWorldAnchor(snap);
    Vec3 toCam = VNorm(VSub(snap.camPos, g_eclipseWorldPos), {0.0f, 0.0f, 1.0f});
    Vec3 right = VNorm(VCross({0.0f, 1.0f, 0.0f}, toCam), {1.0f, 0.0f, 0.0f});
    Vec3 up    = VNorm(VCross(toCam, right), {0.0f, 1.0f, 0.0f});

    std::vector<RibbonVertex3D> orb;
    orb.reserve(6);
    float rad = 4.6f;
    Push3DPlaneQuad(orb, g_eclipseWorldPos, VMul(right, rad), VMul(up, rad),
                    0.0f, 0.0f, 1.0f, 1.0f, 0.72f, 0.56f, 0.96f, alpha);
    FlushRibbons3D(r, snap.viewProj, orb, 4, 0.0f, false, true, nullptr, snap.jce.totalElSec);
}

// =========================================================================
// Phase 3: True-3D World-Space Spatial Slash Storm (Zero 2D screen lines!)
// =========================================================================
void RenderPhase3SpatialSlashes3D(const RenderFrameSnapshot& snap, const SharedResources& r) {
    const auto& jce = snap.jce;
    const float t   = jce.phaseT;
    const float el  = jce.phaseElSec;
    const uint32_t seed = jce.seed;
    const Vec3 orig = jce.originWorld;
    // Phase 3 storm = the actual spatial slashes that deal the Phase-3 damage, so its spread stays
    // bound to the real hit radius (jce.attackRadius, 30m). Only the Phase-1 barrier/dome visuals use
    // jce.fieldRadius (40m).
    const float atkR = std::max(8.0f, jce.attackRadius);

    // ---- M2 (连斩密度 / 刀光材质): Phase-3-only visual constants; combat timing is untouched. ----
    constexpr float kM2CoreScale   = 0.55f;   // 主痕白芯宽度缩放
    constexpr float kM2HaloScale   = 0.55f;   // 青紫泛光宽度缩放
    constexpr float kM2MainLifeMul = 1.75f;   // 主痕寿命延长 -> 主痕重叠更久

    // High-sky 3D dimensional eclipse anchor (exact F132-F166!)
    RenderHighSkyEclipse3D(snap, r, 0.88f);

    std::vector<RibbonVertex3D> darkPlanes;
    std::vector<RibbonVertex3D> wideHalos;
    std::vector<RibbonVertex3D> razorCores;
    std::vector<RibbonVertex3D> elecVerts;
    std::vector<RibbonVertex3D> camHalos, camCores;   // M2b: 相机基向量视野跟随斩层
    darkPlanes.reserve(4096);
    wideHalos.reserve(16384);
    razorCores.reserve(24576);
    elecVerts.reserve(2048);
    camHalos.reserve(4096);
    camCores.reserve(4096);

    // 1. 12 Giant 3D Indigo-Black Spatial Tear Shadow Planes slicing the midnight void
    for (int i = 0; i < 12; ++i) {
        float spT = Hash01(seed + 13u, static_cast<uint32_t>(i)) * 0.65f;
        float age = (t - spT) / 0.36f;
        if (age < 0.0f || age > 1.0f) continue;
        float env = std::sin(age * kPi);
        float yaw = Hash01(seed + 29u, static_cast<uint32_t>(i)) * 6.283185f;
        float dist = 3.5f + Hash01(seed + 41u, static_cast<uint32_t>(i)) * (atkR * 0.75f);
        float h = 1.0f + Hash01(seed + 59u, static_cast<uint32_t>(i)) * 6.5f;
        Vec3 c = {orig.x + std::cos(yaw) * dist, orig.y + h, orig.z + std::sin(yaw) * dist};
        Vec3 d1 = VNorm({Hash01(seed + 71u, i) - 0.5f, Hash01(seed + 83u, i) - 0.5f, Hash01(seed + 97u, i) - 0.5f});
        Vec3 d2 = VNorm(VCross(d1, {0.0f, 1.0f, 0.0f}), {1.0f, 0.0f, 0.0f});
        Push3DPlaneQuad(darkPlanes, c, VMul(d1, 4.5f), VMul(d2, 2.2f), 0, 0, 1, 1, 0.03f, 0.05f, 0.16f, 0.42f * env);
    }

    // 2. M2: 4 Giant 3D Curved Crescent Spatial Arcs (少量弧形起笔, exact F144/F156)
    for (int i = 0; i < 4; ++i) {
        float spT = Hash01(seed + 131u, static_cast<uint32_t>(i)) * 0.52f;
        float life = 0.24f + 0.14f * Hash01(seed + 149u, static_cast<uint32_t>(i));
        float age = (t - spT) / life;
        if (age < 0.0f || age > 1.0f) continue;
        float env = std::sin(age * kPi);
        float sweep = std::min(1.0f, age * 3.2f);

        float az  = Hash01(seed + 167u, i) * 6.283185f;
        float rad = 4.2f + Hash01(seed + 179u, i) * 6.8f;
        float cy  = 1.2f + Hash01(seed + 191u, i) * 4.5f;
        Vec3 arcC = {orig.x + std::cos(az) * 2.2f, orig.y + cy, orig.z + std::sin(az) * 2.2f};

        Vec3 axA = VNorm({Hash01(seed + 211u, i) - 0.5f, (Hash01(seed + 223u, i) - 0.5f) * 0.7f, Hash01(seed + 227u, i) - 0.5f});
        Vec3 tmp = VNorm({Hash01(seed + 239u, i) - 0.5f, 1.0f, Hash01(seed + 251u, i) - 0.5f});
        Vec3 axB = VNorm(VCross(axA, tmp), {0.0f, 1.0f, 0.0f});

        float arcSpan = 1.65f + 0.85f * Hash01(seed + 263u, i);
        float aStart  = Hash01(seed + 271u, i) * 6.283185f;
        constexpr int kSegs = 16;
        Vec3 prevPt{};
        for (int s = 0; s <= kSegs; ++s) {
            float u = static_cast<float>(s) / static_cast<float>(kSegs);
            if (u > sweep) break;
            float th = aStart + u * arcSpan;
            Vec3 pt = VAdd(arcC, VAdd(VMul(axA, std::cos(th) * rad), VMul(axB, std::sin(th) * rad)));
            if (s > 0) {
                float taper = std::sin(u * kPi);
                float uPrev = static_cast<float>(s - 1) / static_cast<float>(kSegs);
                bool violet = (i % 2 == 0);
                Push3DRibbonSegment(wideHalos, prevPt, pt, snap.camPos,
                                    0.32f * kM2HaloScale * taper * env, 0.32f * kM2HaloScale * taper * env, uPrev, u,
                                    violet ? 0.68f : 0.25f, violet ? 0.42f : 0.85f, 1.0f, 0.78f * env);
                Push3DRibbonSegment(razorCores, prevPt, pt, snap.camPos,
                                    0.075f * kM2CoreScale * taper * env, 0.075f * kM2CoreScale * taper * env, uPrev, u,
                                    0.98f, 0.99f, 1.0f, 0.98f * env);
            }
            prevPt = pt;
        }
    }

    // 3. 56 True-3D Long Perspective Spatial Laser Slashes (exact F156/F168 crossing the entire 3D arena!)
    for (int i = 0; i < 56; ++i) {
        float spT = Hash01(seed + 307u, static_cast<uint32_t>(i)) * 0.72f;
        float life = (0.16f + 0.20f * Hash01(seed + 317u, static_cast<uint32_t>(i))) * kM2MainLifeMul;
        float age = (t - spT) / life;
        if (age < 0.0f || age > 1.0f) continue;

        float env = std::sin(age * kPi);
        float headU = std::min(1.0f, age * 4.2f);
        float tailU = std::max(0.0f, (age - 0.45f) * 1.82f);
        if (headU <= tailU + 0.01f) continue;

        float az   = Hash01(seed + 331u, i) * 6.283185f;
        float dist = 1.6f + std::sqrt(Hash01(seed + 347u, i)) * (atkR * 0.88f);
        float midY = 0.35f + Hash01(seed + 359u, i) * 7.8f;
        Vec3 mid   = {orig.x + std::cos(az) * dist, orig.y + midY, orig.z + std::sin(az) * dist};

        Vec3 dir = VNorm({
            Hash01(seed + 373u, i) - 0.5f,
            (Hash01(seed + 389u, i) - 0.5f) * 0.65f,
            Hash01(seed + 401u, i) - 0.5f
        }, {1.0f, 0.0f, 0.0f});
        float halfLen = 7.0f + Hash01(seed + 419u, i) * 11.0f;

        Vec3 full0 = VSub(mid, VMul(dir, halfLen));
        Vec3 full1 = VAdd(mid, VMul(dir, halfLen));
        Vec3 p0 = VAdd(full0, VMul(VSub(full1, full0), tailU));
        Vec3 p1 = VAdd(full0, VMul(VSub(full1, full0), headU));

        bool isWideBlueBand = (i % 3 == 0);
        bool isJaggedCrack  = (i % 3 == 1);

        if (isJaggedCrack) {
            Vec3 perpA = VNorm(VCross(dir, {0.0f, 1.0f, 0.0f}), {1.0f, 0.0f, 0.0f});
            Vec3 perpB = VNorm(VCross(dir, perpA), {0.0f, 1.0f, 0.0f});
            constexpr int kJags = 14;
            Vec3 prev = p0;
            for (int s = 1; s <= kJags; ++s) {
                float u = static_cast<float>(s) / static_cast<float>(kJags);
                Vec3 pt = VAdd(p0, VMul(VSub(p1, p0), u));
                if (s < kJags) {
                    float jA = (Hash01(seed + 503u + s * 19u, i) - 0.5f) * 0.42f;
                    float jB = (Hash01(seed + 607u + s * 29u, i) - 0.5f) * 0.42f;
                    pt = VAdd(pt, VAdd(VMul(perpA, jA), VMul(perpB, jB)));
                }
                float uPrev = static_cast<float>(s - 1) / static_cast<float>(kJags);
                Push3DRibbonSegment(wideHalos, prev, pt, snap.camPos,
                                    0.18f * kM2HaloScale * env, 0.18f * kM2HaloScale * env, uPrev, u,
                                    0.26f, 0.72f, 1.0f, 0.72f * env);
                Push3DRibbonSegment(razorCores, prev, pt, snap.camPos,
                                    0.055f * kM2CoreScale * env, 0.055f * kM2CoreScale * env, uPrev, u,
                                    0.98f, 0.99f, 1.0f, 1.0f * env);
                prev = pt;
            }
        } else {
            Push3DRibbonSegment(darkPlanes, p0, p1, snap.camPos,
                                (isWideBlueBand ? 0.62f : 0.28f) * env,
                                (isWideBlueBand ? 0.62f : 0.28f) * env,
                                0.0f, 1.0f, 0.03f, 0.06f, 0.22f, 0.65f * env);
            Push3DRibbonSegment(wideHalos, p0, p1, snap.camPos,
                                (isWideBlueBand ? 0.48f : 0.20f) * kM2HaloScale * env,
                                (isWideBlueBand ? 0.48f : 0.20f) * kM2HaloScale * env,
                                0.0f, 1.0f,
                                isWideBlueBand ? 0.28f : 0.36f,
                                isWideBlueBand ? 0.44f : 0.80f,
                                1.0f, (isWideBlueBand ? 0.84f : 0.72f) * env);
            Push3DRibbonSegment(razorCores, p0, p1, snap.camPos,
                                0.055f * kM2CoreScale * env, 0.055f * kM2CoreScale * env,
                                0.0f, 1.0f, 0.98f, 0.99f, 1.0f, 1.0f * env);
        }
    }

    // 4. Late-Storm (t > 0.42) 120 True-3D Streaking Short Silver Slash Needles (exact F182/F184/F200!)
    if (t > 0.42f) {
        float lateT = std::min(1.0f, (t - 0.42f) / 0.58f);
        for (int i = 0; i < 120; ++i) {
            float sp = Hash01(seed + 809u, static_cast<uint32_t>(i)) * 0.58f;
            float age = (lateT - sp) / 0.42f;
            if (age < 0.0f || age > 1.0f) continue;
            float env = std::sin(age * kPi);

            float az   = Hash01(seed + 823u, i) * 6.283185f;
            float dist = 1.4f + std::sqrt(Hash01(seed + 839u, i)) * (atkR * 0.95f);
            float h    = 0.25f + Hash01(seed + 857u, i) * 7.2f;
            Vec3 baseP = {orig.x + std::cos(az) * dist, orig.y + h, orig.z + std::sin(az) * dist};
            Vec3 dir   = VNorm({
                Hash01(seed + 877u, i) - 0.5f,
                (Hash01(seed + 887u, i) - 0.5f) * 0.5f,
                Hash01(seed + 907u, i) - 0.5f
            }, {1.0f, 0.0f, 0.0f});

            float travel = age * (3.5f + 5.0f * Hash01(seed + 919u, i));
            float segLen = 0.85f + 2.25f * Hash01(seed + 937u, i);
            Vec3 p0 = VAdd(baseP, VMul(dir, travel));
            Vec3 p1 = VAdd(p0, VMul(dir, segLen));

            Push3DRibbonSegment(wideHalos, p0, p1, snap.camPos,
                                0.095f * kM2HaloScale * env, 0.025f * kM2HaloScale * env, 0.0f, 1.0f,
                                0.42f, 0.78f, 1.0f, 0.68f * env);
            Push3DRibbonSegment(razorCores, p0, p1, snap.camPos,
                                0.032f * kM2CoreScale * env, 0.010f * kM2CoreScale * env, 0.0f, 1.0f,
                                0.98f, 0.99f, 1.0f, 0.96f * env);
        }
    }

    // 4b. M2 确定性短次斩: seed 哈希锁定的短直刃线（与长主痕分层, 端点锐利）
    for (int i = 0; i < 64; ++i) {
        float spT = Hash01(seed + 1201u, static_cast<uint32_t>(i)) * 0.82f;
        float life = 0.10f + 0.12f * Hash01(seed + 1213u, static_cast<uint32_t>(i));
        float age = (t - spT) / life;
        if (age < 0.0f || age > 1.0f) continue;
        float env = std::sin(age * kPi);

        float az   = Hash01(seed + 1223u, i) * 6.283185f;
        float dist = 2.2f + std::sqrt(Hash01(seed + 1237u, i)) * (atkR * 0.78f);
        float h    = 0.30f + Hash01(seed + 1249u, i) * 7.0f;
        Vec3 c   = {orig.x + std::cos(az) * dist, orig.y + h, orig.z + std::sin(az) * dist};
        Vec3 dir = VNorm({
            Hash01(seed + 1259u, i) - 0.5f,
            (Hash01(seed + 1277u, i) - 0.5f) * 0.35f,
            Hash01(seed + 1279u, i) - 0.5f
        }, {1.0f, 0.0f, 0.0f});
        float halfLen = 0.80f + 1.65f * Hash01(seed + 1283u, i);
        Vec3 p0 = VSub(c, VMul(dir, halfLen));
        Vec3 p1 = VAdd(c, VMul(dir, halfLen));

        Push3DRibbonSegment(wideHalos, p0, p1, snap.camPos,
                            0.060f * env, 0.020f * env, 0.0f, 1.0f,
                            0.50f, 0.74f, 1.0f, 0.60f * env);
        Push3DRibbonSegment(razorCores, p0, p1, snap.camPos,
                            0.020f * env, 0.006f * env, 0.0f, 1.0f,
                            0.98f, 0.99f, 1.0f, 0.90f * env);
    }

    // 4c. M2 断裂余痕: 晚段沿主方向断开的 3..5 段短碎痕（确定性间隔, 逐段变淡）
    for (int i = 0; i < 24; ++i) {
        float spT = 0.36f + Hash01(seed + 1301u, static_cast<uint32_t>(i)) * 0.48f;
        float life = 0.20f + 0.16f * Hash01(seed + 1319u, static_cast<uint32_t>(i));
        float age = (t - spT) / life;
        if (age < 0.0f || age > 1.0f) continue;
        float env = std::sin(age * kPi);

        float az   = Hash01(seed + 1321u, i) * 6.283185f;
        float dist = 1.8f + std::sqrt(Hash01(seed + 1361u, i)) * (atkR * 0.80f);
        float h    = 0.30f + Hash01(seed + 1373u, i) * 7.2f;
        Vec3 c   = {orig.x + std::cos(az) * dist, orig.y + h, orig.z + std::sin(az) * dist};
        Vec3 dir = VNorm({
            Hash01(seed + 1381u, i) - 0.5f,
            (Hash01(seed + 1399u, i) - 0.5f) * 0.45f,
            Hash01(seed + 1409u, i) - 0.5f
        }, {1.0f, 0.0f, 0.0f});
        int   pieces = 3 + static_cast<int>(Hash01(seed + 1423u, i) * 3.0f);  // 3..5 段
        float segLen = 0.28f + 0.42f * Hash01(seed + 1427u, i);
        float gapLen = 0.18f + 0.22f * Hash01(seed + 1429u, i);
        for (int s = 0; s < pieces; ++s) {
            float off = (static_cast<float>(s) - 0.5f * static_cast<float>(pieces - 1)) * (segLen + gapLen);
            Vec3 a = VAdd(c, VMul(dir, off - segLen * 0.5f));
            Vec3 b = VAdd(c, VMul(dir, off + segLen * 0.5f));
            float fade = 1.0f - 0.12f * static_cast<float>(s);
            Push3DRibbonSegment(wideHalos, a, b, snap.camPos,
                                0.050f * env * fade, 0.016f * env * fade, 0.0f, 1.0f,
                                0.52f, 0.70f, 1.0f, 0.52f * env);
            Push3DRibbonSegment(razorCores, a, b, snap.camPos,
                                0.016f * env * fade, 0.005f * env * fade, 0.0f, 1.0f,
                                0.98f, 0.99f, 1.0f, 0.85f * env);
        }
    }

    // 4d. M2 返工: 视野跟随斩层 — 用相机基向量把 分批交叉长斩 / 密集短斩 / 断续余痕
    //     锚在可视锥内(任意俯仰/转身都可见)，原世界斩保留；端点渐显渐隐，避开屏心。
    {
        const Vec3 cF = snap.camFwd, cR = snap.camRight;
        const Vec3 cU = VNorm(VCross(cF, cR), {0.0f, 1.0f, 0.0f});
        // ProjectWorldToUV: cy = m[1][0]*x + m[1][1]*y + m[1][2]*z + m[1][3]，垂直投影轴是第 1 行 xyz。
        // 取整行长度倒数（仰视近 90° 不趋零）；长度非有限/近零时回退 0.55。
        const float vpYLen2 = snap.viewProj.m[1][0] * snap.viewProj.m[1][0]
                            + snap.viewProj.m[1][1] * snap.viewProj.m[1][1]
                            + snap.viewProj.m[1][2] * snap.viewProj.m[1][2];
        const float ty = (std::isfinite(vpYLen2) && vpYLen2 > 1e-8f) ? 1.0f / std::sqrt(vpYLen2) : 0.55f;
        // 末段淡出：三类新增线统一乘，t→1 时 alpha 平滑归零，避免相位终点硬截断。
        const float tailK = std::max(0.0f, std::min(1.0f, (t - 0.82f) / 0.18f));
        const float tailFade = 1.0f - tailK * tailK * (3.0f - 2.0f * tailK);
        auto camPt = [&](float sx, float sy) {
            float ax = sx * ty, ay = sy * ty;
            return Vec3{snap.camPos.x + (cF.x + cR.x * ax + cU.x * ay) * 4.0f,
                        snap.camPos.y + (cF.y + cR.y * ax + cU.y * ay) * 4.0f,
                        snap.camPos.z + (cF.z + cR.z * ax + cU.z * ay) * 4.0f};
        };
        auto camSlash = [&](float x0, float y0, float x1, float y1, float w, float a) {
            a *= tailFade;
            Vec3 p0 = camPt(x0, y0), p1 = camPt(x1, y1);
            Push3DRibbonSegment(camHalos, p0, p1, snap.camPos, w, w, 0.0f, 1.0f, 0.50f, 0.76f, 1.0f, a);
            Push3DRibbonSegment(camCores, p0, p1, snap.camPos, w * 0.20f, w * 0.20f, 0.0f, 1.0f, 0.98f, 0.99f, 1.0f, std::min(1.0f, a * 1.5f));
        };
        // (1) 分批交叉长斩: 3 批, 每批在偏屏心点 X 形交叉的长斩
        for (int b = 0; b < 3; ++b) {
            float age = (t - (0.05f + 0.31f * b)) / 0.30f;
            if (age <= 0.0f || age >= 1.0f) continue;
            float env = std::sin(age * kPi);
            float ca = Hash01(seed + 1501u, b) * 6.283185f;
            float cr = 0.34f + 0.22f * Hash01(seed + 1511u, b);
            float ox = std::cos(ca) * cr, oy = std::sin(ca) * cr;
            float g = std::min(1.0f, age * 3.2f);
            for (int k = 0; k < 2; ++k) {
                float th = ca + 1.570796f + ((k == 0) ? 1.0f : -1.0f) * (0.25f + 0.30f * Hash01(seed + 1521u, k * 7 + b));
                float hL = (1.00f + 0.65f * Hash01(seed + 1541u, b * 2 + k)) * g;
                camSlash(ox - std::cos(th) * hL, oy - std::sin(th) * hL,
                         ox + std::cos(th) * hL, oy + std::sin(th) * hL, 0.045f, 0.80f * env);
            }
        }
        // (2) 密集短斩: 72 条环带短刃, 方向近切向, 远离屏心
        for (int i = 0; i < 72; ++i) {
            float age = (t - Hash01(seed + 1601u, i) * 0.92f) / (0.10f + 0.10f * Hash01(seed + 1611u, i));
            if (age <= 0.0f || age >= 1.0f) continue;
            float env = std::sin(age * kPi);
            float ang = Hash01(seed + 1621u, i) * 6.283185f;
            float rad = 0.38f + 0.35f * Hash01(seed + 1631u, i);
            float cx = std::cos(ang) * rad, cy = std::sin(ang) * rad;
            float th = ang + 1.570796f + (Hash01(seed + 1641u, i) - 0.5f) * 1.4f;
            float hl = 0.05f + 0.10f * Hash01(seed + 1651u, i);
            camSlash(cx - std::cos(th) * hl, cy - std::sin(th) * hl,
                     cx + std::cos(th) * hl, cy + std::sin(th) * hl, 0.024f, 0.70f * env);
        }
        // (3) 断续余痕: 16 串 × 4..6 段短碎痕, 逐段减淡
        for (int i = 0; i < 16; ++i) {
            float age = (t - (0.18f + 0.62f * Hash01(seed + 1701u, i))) / (0.22f + 0.16f * Hash01(seed + 1711u, i));
            if (age <= 0.0f || age >= 1.0f) continue;
            float env = std::sin(age * kPi);
            float ang = Hash01(seed + 1721u, i) * 6.283185f;
            float rad = 0.38f + 0.35f * Hash01(seed + 1731u, i);
            float cx = std::cos(ang) * rad, cy = std::sin(ang) * rad;
            float th = ang + 1.570796f + (Hash01(seed + 1741u, i) - 0.5f) * 1.4f;
            int pc = 4 + static_cast<int>(Hash01(seed + 1751u, i) * 3.0f);
            for (int s = 0; s < pc; ++s) {
                float off = (static_cast<float>(s) - 0.5f * static_cast<float>(pc - 1)) * 0.115f;
                float hl = 0.030f + 0.020f * Hash01(seed + 1761u, i + s * 7);
                float px = cx + std::cos(th) * off, py = cy + std::sin(th) * off;
                camSlash(px - std::cos(th) * hl, py - std::sin(th) * hl,
                         px + std::cos(th) * hl, py + std::sin(th) * hl,
                         0.020f, 0.52f * env * (1.0f - 0.10f * static_cast<float>(s)));
            }
        }
    }

    // 5. M2: sparse 3D electric arcs — 4 arcs, each two bent quads (F200-F212)
    if (r.srvElec0001 && t > 0.65f) {
        float eEnv = std::sin(((t - 0.65f) / 0.35f) * kPi);
        int baseFrame = static_cast<int>(el * 28.0f);
        for (int i = 0; i < 4; ++i) {
            int f = (baseFrame + i * 5) & 63;
            float u0 = (f % 8) * 0.125f, v0 = (f / 8) * 0.125f;
            float ang = Hash01(seed + 971u, i) * 6.283185f;
            float dist = 1.4f + Hash01(seed + 983u, i) * 6.5f;
            Vec3 c = {orig.x + std::cos(ang) * dist, orig.y + 0.65f, orig.z + std::sin(ang) * dist};
            Vec3 toCam = VNorm(VSub(snap.camPos, c), {0.0f, 0.0f, 1.0f});
            Vec3 right = VNorm(VCross({0.0f, 1.0f, 0.0f}, toCam), {1.0f, 0.0f, 0.0f});
            float sc = 1.1f + Hash01(seed + 997u, i) * 1.4f;
            for (int k = 0; k < 2; ++k) {
                float kf = static_cast<float>(k);
                Vec3 cc = VAdd(c, VMul(right, (kf - 0.5f) * sc * 0.9f));
                cc = VAdd(cc, {0.0f, (Hash01(seed + 1013u, i + k * 17) - 0.5f) * sc * 0.65f, 0.0f});
                Push3DPlaneQuad(elecVerts, cc, VMul(right, sc * 0.62f), {0.0f, sc * 0.75f, 0.0f},
                                u0, v0, u0 + 0.125f, v0 + 0.125f,
                                0.38f, 0.86f, 1.0f, 0.82f * eEnv);
            }
        }
    }

    FlushRibbons3D(r, snap.viewProj, darkPlanes, 1, 0.0f, false, true, nullptr, jce.totalElSec);
    FlushRibbons3D(r, snap.viewProj, wideHalos,  0, 0.0f, true,  true, nullptr, jce.totalElSec);
    FlushRibbons3D(r, snap.viewProj, razorCores, 0, 1.0f, true,  true, nullptr, jce.totalElSec);
    if (!elecVerts.empty() && r.srvElec0001) {
        FlushRibbons3D(r, snap.viewProj, elecVerts, 2, 1.0f, true, true, r.srvElec0001, jce.totalElSec);
    }
    if (!camHalos.empty()) {
        FlushRibbons3D(r, snap.viewProj, camHalos, 0, 0.0f, true, false, nullptr, jce.totalElSec);
        FlushRibbons3D(r, snap.viewProj, camCores, 0, 1.0f, true, false, nullptr, jce.totalElSec);
    }
}

// =========================================================================
// Phase 4 (68 True-3D World-Locked Refractive Spatial Slabs: Far Sky Rift Dome + Mid/Near Prisms)
//   & Phase 5 (Same Slabs Shattering In-Place into Wide Dark Obsidian Mirror Shards + Hero Flybys!)
// =========================================================================
struct ShardDrawItem {
    ID3D11Buffer* vb      = nullptr;
    ID3D11Buffer* ib      = nullptr;
    UINT          idxCnt  = 0;
    Vec3          pos     = {};
    Vec3          scale   = {};
    float         rx = 0.0f, ry = 0.0f, rz = 0.0f;
    float         alpha   = 1.0f;
    float         refrStr = 0.08f;
    int           mode    = 0;
    float         ghost   = 0.0f;
    float         tr = 1.0f, tg = 1.0f, tb = 1.0f;
    float         shiftU  = 0.0f, shiftV = 0.0f;
    float         ghostSign = 1.0f;
    float         seedVal = 0.0f;
    float         distSq  = 0.0f;
};

void DrawSingleMirrorShard(const SharedResources& r, const RenderFrameSnapshot& snap, const ShardDrawItem& it) {
    if (!it.vb || !it.ib || it.idxCnt == 0 || it.alpha <= 0.01f) return;

    float cx = std::cos(it.rx), sx = std::sin(it.rx);
    float cy = std::cos(it.ry), sy = std::sin(it.ry);
    float cz = std::cos(it.rz), sz = std::sin(it.rz);

    float r00 = (cy * cz) * it.scale.x;
    float r01 = (cy * sz) * it.scale.x;
    float r02 = (-sy)     * it.scale.x;
    float r10 = (sx * sy * cz - cx * sz) * it.scale.y;
    float r11 = (sx * sy * sz + cx * cz) * it.scale.y;
    float r12 = (sx * cy) * it.scale.y;
    float r20 = (cx * sy * cz + sx * sz) * it.scale.z;
    float r21 = (cx * sy * sz - sx * cz) * it.scale.z;
    float r22 = (cx * cy) * it.scale.z;

    JceMirrorCB cb{};
    cb.worldMtx[0]  = r00;      cb.worldMtx[1]  = r01;      cb.worldMtx[2]  = r02;      cb.worldMtx[3]  = 0.0f;
    cb.worldMtx[4]  = r10;      cb.worldMtx[5]  = r11;      cb.worldMtx[6]  = r12;      cb.worldMtx[7]  = 0.0f;
    cb.worldMtx[8]  = r20;      cb.worldMtx[9]  = r21;      cb.worldMtx[10] = r22;      cb.worldMtx[11] = 0.0f;
    cb.worldMtx[12] = it.pos.x; cb.worldMtx[13] = it.pos.y; cb.worldMtx[14] = it.pos.z; cb.worldMtx[15] = 1.0f;
    std::memcpy(cb.viewProj, snap.viewProj.m, sizeof(cb.viewProj));
    cb.camPosAlpha[0]  = snap.camPos.x; cb.camPosAlpha[1] = snap.camPos.y;
    cb.camPosAlpha[2]  = snap.camPos.z; cb.camPosAlpha[3] = it.alpha;
    cb.tintParams[0]   = it.tr; cb.tintParams[1] = it.tg; cb.tintParams[2] = it.tb; cb.tintParams[3] = it.refrStr;
    cb.screenParams[0] = (r.screenW > 1.0f) ? (1.0f / r.screenW) : 0.0f;
    cb.screenParams[1] = (r.screenH > 1.0f) ? (1.0f / r.screenH) : 0.0f;
    cb.screenParams[2] = (r.screenH > 1.0f) ? (r.screenW / r.screenH) : 1.7777f;
    cb.screenParams[3] = r.rtvIsSrgb ? 1.0f : 0.0f;
    cb.fxParams[0]     = static_cast<float>(it.mode);
    cb.fxParams[1]     = it.ghost;
    cb.fxParams[2]     = r.hasSceneDepth ? 1.0f : 0.0f;
    cb.fxParams[3]     = r.srvGlassNrm ? 1.0f : 0.0f;
    cb.refractVec[0]   = it.shiftU;
    cb.refractVec[1]   = it.shiftV;
    cb.refractVec[2]   = it.ghostSign;
    cb.refractVec[3]   = it.seedVal;
    float pcU = 0.5f, pcV = 0.52f, phU = 0.45f, phV = 0.56f;
    ComputeJceProtectUv(snap, pcU, pcV, phU, phV);
    cb.protectUv[0] = pcU; cb.protectUv[1] = pcV;
    cb.protectUv[2] = phU; cb.protectUv[3] = phV;

    D3D11_MAPPED_SUBRESOURCE mp{};
    if (FAILED(r.ctx->Map(g_cbMirror, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) return;
    std::memcpy(mp.pData, &cb, sizeof(cb));
    r.ctx->Unmap(g_cbMirror, 0);

    UINT st = sizeof(MeshVertex3D), of = 0;
    r.ctx->IASetVertexBuffers(0, 1, &it.vb, &st, &of);
    r.ctx->IASetIndexBuffer(it.ib, DXGI_FORMAT_R16_UINT, 0);
    r.ctx->DrawIndexed(it.idxCnt, 0, 0);
}

void RenderPhase4And5MirrorShards3D(const RenderFrameSnapshot& snap, const SharedResources& r) {
    const auto& jce = snap.jce;
    const bool isP4    = (jce.phase == JcePhase::FreezeSheath);
    const bool isP5Pre = (jce.phase == JcePhase::ShatterFin && jce.phaseElSec < 0.060f);
    const bool isP5Fly = (jce.phase == JcePhase::ShatterFin && jce.phaseElSec >= 0.060f);
    if (!isP4 && !isP5Pre && !isP5Fly) return;
    if (!g_vsMirror || !g_psMirror || !g_cbMirror || !r.sceneCopySRV) return;

    // Keep the 3D high-sky dimensional eclipse hanging above the frozen fractured world during Phase 4 & pre-shatter!
    if (isP4 || isP5Pre) {
        RenderHighSkyEclipse3D(snap, r, isP5Pre ? 0.95f : 0.86f);
    }

    ID3D11ShaderResourceView* nrmSrv   = r.srvGlassNrm ? r.srvGlassNrm : r.sceneCopySRV;
    ID3D11ShaderResourceView* albSrv   = r.srvDebrisAlb ? r.srvDebrisAlb : r.sceneCopySRV;
    ID3D11ShaderResourceView* depthSrv = (r.hasSceneDepth && r.sceneDepthSRV) ? r.sceneDepthSRV
                                       : (r.fallbackDepth ? r.fallbackDepth : r.sceneCopySRV);
    ID3D11ShaderResourceView* srvs[4]  = {r.sceneCopySRV, nrmSrv, albSrv, depthSrv};
    ID3D11SamplerState* samps[2]       = {r.sampClamp, r.sampWrap};
    FLOAT zeroBF[4] = {0, 0, 0, 0};

    r.ctx->VSSetShader(g_vsMirror, nullptr, 0);
    r.ctx->PSSetShader(g_psMirror, nullptr, 0);
    r.ctx->IASetInputLayout(r.ilMesh3D);
    r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    r.ctx->VSSetConstantBuffers(0, 1, &g_cbMirror);
    r.ctx->PSSetConstantBuffers(0, 1, &g_cbMirror);
    r.ctx->PSSetShaderResources(0, 4, srvs);
    r.ctx->PSSetSamplers(0, 2, samps);
    r.ctx->OMSetBlendState(r.blendAlpha, zeroBF, 0xFFFFFFFF);
    r.ctx->RSSetState(r.rsNoCull);

    const uint32_t seed = jce.seed ^ 0x3C6EF372u;
    const Vec3 orig = jce.originWorld;
    const Vec3 camF = snap.camFwd;
    const Vec3 camR = snap.camRight;
    const Vec3 camU = VNorm(VCross(camF, camR), {0.0f, 1.0f, 0.0f});

    const float blastT = isP5Fly ? std::max(0.0f, std::min(1.0f, (jce.phaseElSec - 0.060f) / 0.72f)) : 0.0f;
    const float fadeInP4 = isP5Pre ? 1.0f : std::min(1.0f, jce.phaseElSec / 0.22f);
    const float tremble = isP5Pre ? std::sin(jce.phaseElSec * 360.0f) * 0.055f : 0.0f;
    const float flyAlpha = (1.0f - blastT * blastT * blastT) * 0.96f;

    std::vector<ShardDrawItem> worldItems;
    worldItems.reserve(128);

    // -------------------------------------------------------------------------
    // Layer A: 24 Giant Far / High-Sky 3D Spatial Rift Slabs (11m..24m, H=2m..14m, size 4.5m..10.5m)
    //   Phase 4: Intersecting indigo-cyan/violet geometric sky fracture dome (exact F268-F304!)
    //   Phase 5: Same giant slabs shatter in-place into dark obsidian plates tumbling outward!
    // -------------------------------------------------------------------------
    for (int i = 0; i < 24; ++i) {
        const auto& pm = g_prismMeshes[i % kNumPrismShapes];
        float az   = (static_cast<float>(i) / 24.0f) * 6.283185f + Hash01(seed + 11u, i) * 0.22f;
        float dist = 11.5f + Hash01(seed + 23u, i) * 12.5f;
        float hy   = 2.2f + Hash01(seed + 37u, i) * 11.5f;
        Vec3 basePos = {orig.x + std::cos(az) * dist, orig.y + hy, orig.z + std::sin(az) * dist};

        float baseW = 3.2f + Hash01(seed + 53u, i) * 3.8f;
        float baseH = 4.2f + Hash01(seed + 67u, i) * 5.2f;
        float faceYaw = std::atan2(-std::cos(az), -std::sin(az));
        float rx0   = (Hash01(seed + 79u, i) - 0.5f) * 0.95f;
        float ry0   = faceYaw + (Hash01(seed + 89u, i) - 0.5f) * 0.82f;
        float rz0   = (Hash01(seed + 101u, i) - 0.5f) * 1.75f;

        Vec3 outDir = VNorm({std::cos(az), 0.15f + (Hash01(seed + 109u, i) - 0.4f) * 0.6f, std::sin(az)});
        float spd   = 7.5f + Hash01(seed + 113u, i) * 11.0f;

        ShardDrawItem it{};
        it.vb = pm.vb; it.ib = pm.ib; it.idxCnt = pm.idxCnt;
        if (isP5Fly) {
            it.pos = {
                basePos.x + outDir.x * (spd * blastT),
                basePos.y + outDir.y * (spd * blastT) - 3.8f * blastT * blastT,
                basePos.z + outDir.z * (spd * blastT)
            };
            // M1b: 终爆改细长高反光半透明碎片 (原 0.50 大块)
            it.scale = {baseW * 0.16f, baseH * 0.66f, 1.0f};
            it.rx = rx0 + blastT * (2.6f + 4.4f * Hash01(seed + 127u, i));
            it.ry = ry0 + blastT * (2.2f + 4.0f * Hash01(seed + 131u, i));
            it.rz = rz0 + blastT * (2.8f + 4.8f * Hash01(seed + 137u, i));
            it.mode    = 2;
            it.alpha   = flyAlpha * 0.42f;
            it.refrStr = 0.08f;
            it.tr = 0.56f; it.tg = 0.70f; it.tb = 0.96f;
            it.shiftU  = 0.03f; it.shiftV = 0.015f;
        } else {
            it.pos   = {basePos.x + tremble, basePos.y, basePos.z};
            it.scale = {baseW * 0.68f, baseH * 0.68f, 1.0f};   // M1b: 收刀大块切面进一步缩小
            it.rx = rx0; it.ry = ry0; it.rz = rz0;
            it.mode    = 0;
            it.alpha   = 0.60f * fadeInP4;
            it.refrStr = 0.09f;
            bool cyanSlab = (i % 3 != 0);
            it.tr = cyanSlab ? 0.44f : 0.56f;
            it.tg = cyanSlab ? 0.64f : 0.48f;
            it.tb = cyanSlab ? 0.92f : 0.88f;
            Vec3 shift3D = {
                (Hash01(seed + 149u, i) - 0.5f) * 3.8f,
                (Hash01(seed + 157u, i) - 0.5f) * 1.8f,
                (Hash01(seed + 163u, i) - 0.5f) * 3.8f
            };
            ComputeProjectedShiftUV(snap.viewProj, it.pos, shift3D, 0.075f, 0.055f, it.shiftU, it.shiftV);
            it.shiftU *= kP4RefrScale;   // M1: 收刀折射位移约 30%
            it.shiftV *= kP4RefrScale;
        }
        it.ghostSign = (i % 2 == 0) ? 1.0f : -1.0f;
        it.seedVal   = static_cast<float>(i);
        it.distSq    = VLenSq(VSub(it.pos, snap.camPos));
        worldItems.push_back(it);
    }

    // -------------------------------------------------------------------------
    // Layer B: 38 Mid / Near 3D Transparent Spatial Cut Prisms (2.4m..10.5m, depth-tested against world!)
    //   Phase 4: Slices buildings, cars, zombies & 3P Vergil with sharp offset + double-image ghost (F244/F268/F278/F296!)
    //   Phase 5: Same 38 slabs shatter in-place into wide dark obsidian shards (+ Capcom glass_debris!)
    // -------------------------------------------------------------------------
    for (int i = 0; i < 38; ++i) {
        bool useCapcomDebris = isP5Fly && r.debrisReady && (i >= 24);
        const auto& pm = g_prismMeshes[i % kNumPrismShapes];
        float az   = (static_cast<float>(i) / 38.0f) * 6.283185f + (Hash01(seed + 211u, i) - 0.5f) * 0.24f;
        float dist = 2.4f + Hash01(seed + 227u, i) * 8.2f;
        float hy   = 0.65f + Hash01(seed + 241u, i) * 4.4f;
        Vec3 basePos = {orig.x + std::cos(az) * dist, orig.y + hy, orig.z + std::sin(az) * dist};

        // Keep wide, bold geometric area (effective aspect 1.5:1 .. 2.4:1 — NEVER thin strips!)
        float baseW = 1.15f + Hash01(seed + 251u, i) * 1.55f;
        float baseH = 1.65f + Hash01(seed + 263u, i) * 2.15f;
        float faceYaw = std::atan2(-std::cos(az), -std::sin(az));
        float rx0   = (Hash01(seed + 271u, i) - 0.5f) * 0.85f;
        float ry0   = faceYaw + (Hash01(seed + 281u, i) - 0.5f) * 0.88f;
        float rz0   = (Hash01(seed + 293u, i) - 0.5f) * 1.80f;

        Vec3 outDir = VNorm({std::cos(az), (Hash01(seed + 307u, i) - 0.30f) * 0.85f, std::sin(az)});
        float spd   = 6.0f + Hash01(seed + 311u, i) * 12.5f;

        ShardDrawItem it{};
        if (useCapcomDebris) {
            int di = (i - 24) % 8;
            it.vb = r.vbDebris[di]; it.ib = r.ibDebris[di]; it.idxCnt = r.debrisIdxCnt[di];
        } else {
            it.vb = pm.vb; it.ib = pm.ib; it.idxCnt = pm.idxCnt;
        }

        if (isP5Fly) {
            it.pos = {
                basePos.x + outDir.x * (spd * blastT),
                basePos.y + outDir.y * (spd * blastT) - 4.6f * blastT * blastT,
                basePos.z + outDir.z * (spd * blastT)
            };
            if (useCapcomDebris) {
                float dsc = 0.55f + 0.70f * Hash01(seed + 317u, i);
                it.scale = {dsc, dsc, dsc};
            } else {
                // M1b: 终爆改细长高反光半透明碎片
                it.scale = {baseW * 0.17f, baseH * 0.62f, 1.0f};
            }
            it.rx = rx0 + blastT * (3.6f + 6.2f * Hash01(seed + 331u, i));
            it.ry = ry0 + blastT * (3.2f + 5.8f * Hash01(seed + 347u, i));
            it.rz = rz0 + blastT * (4.0f + 6.6f * Hash01(seed + 353u, i));
            it.mode    = 2;
            it.alpha   = flyAlpha * 0.46f;
            it.refrStr = 0.09f;
            it.tr = 0.60f; it.tg = 0.74f; it.tb = 0.98f;
            it.shiftU  = 0.035f; it.shiftV = 0.018f;
        } else {
            // Skip mid/near slab if right on top of the camera lens (< 1.15m) so it doesn't clip near plane
            float cDist = std::sqrt(VLenSq(VSub(basePos, snap.camPos)));
            if (cDist < 1.25f) continue;

            it.pos   = {basePos.x + tremble, basePos.y, basePos.z};
            it.scale = {baseW * 0.64f, baseH * 0.62f, 1.0f};   // M1b: 收刀大块切面进一步缩小
            it.rx = rx0; it.ry = ry0; it.rz = rz0;
            it.mode    = 1;
            it.alpha   = 0.62f * fadeInP4;
            it.refrStr = 0.10f;
            it.ghost   = isP5Pre ? 0.78f : ((i % 2 == 0) ? 0.56f : 0.28f);
            // Subtle cool-slate / pale-violet variation per 3D slab
            float hv = Hash01(seed + 367u, i);
            it.tr = 0.84f + 0.12f * hv;
            it.tg = 0.88f + 0.08f * (1.0f - hv);
            it.tb = 1.00f;
            // Compute genuine 3D projected displacement for this spatial slab (45px..125px!)
            Vec3 shift3D = {
                (Hash01(seed + 379u, i) - 0.5f) * 2.15f,
                (Hash01(seed + 389u, i) - 0.5f) * 0.75f,
                (Hash01(seed + 401u, i) - 0.5f) * 2.15f
            };
            ComputeProjectedShiftUV(snap.viewProj, it.pos, shift3D, 0.082f, 0.048f, it.shiftU, it.shiftV);
            // Ensure minimum noticeable horizontal fracture displacement so every 3D slab reads crisply!
            if (std::fabs(it.shiftU) < 0.024f) {
                it.shiftU = ((i % 2 == 0) ? 1.0f : -1.0f) * (0.032f + 0.028f * Hash01(seed + 409u, i));
            }
            it.shiftU *= kP4RefrScale;   // M1: 收刀折射位移约 30%
            it.shiftV *= kP4RefrScale;
        }
        it.ghostSign = (i % 2 == 0) ? 1.0f : -1.0f;
        it.seedVal   = static_cast<float>(i + 30);
        it.distSq    = VLenSq(VSub(it.pos, snap.camPos));
        worldItems.push_back(it);
    }

    // -------------------------------------------------------------------------
    // Layer B2 (M1, Phase 5 only): 36 slender small splinters add a near/mid
    // depth layer of facets + brighter rims (no big centre cover).
    // -------------------------------------------------------------------------
    if (isP5Fly) {
        for (int i = 0; i < 36; ++i) {
            const auto& pm = g_prismMeshes[(i + 1) % kNumPrismShapes];
            float az   = (static_cast<float>(i) / 36.0f) * 6.283185f + (Hash01(seed + 907u, i) - 0.5f) * 0.55f;
            float dist = 1.3f + Hash01(seed + 911u, i) * 5.4f;
            float hy   = 0.40f + Hash01(seed + 919u, i) * 3.3f;
            Vec3 basePos = {orig.x + std::cos(az) * dist, orig.y + hy, orig.z + std::sin(az) * dist};
            float delay = Hash01(seed + 929u, i) * 0.16f;
            float bt = std::max(0.0f, std::min(1.0f, (blastT - delay) / (1.0f - delay)));
            Vec3 outDir = VNorm({std::cos(az), (Hash01(seed + 941u, i) - 0.3f) * 0.8f, std::sin(az)});
            float spd   = 9.0f + Hash01(seed + 947u, i) * 13.0f;

            ShardDrawItem it{};
            it.vb = pm.vb; it.ib = pm.ib; it.idxCnt = pm.idxCnt;
            it.pos = {
                basePos.x + outDir.x * (spd * bt),
                basePos.y + outDir.y * (spd * bt) - 4.0f * bt * bt,
                basePos.z + outDir.z * (spd * bt)
            };
            it.scale = {0.10f + 0.20f * Hash01(seed + 953u, i),
                        0.50f + 0.70f * Hash01(seed + 961u, i), 1.0f};
            it.rx = (Hash01(seed + 971u, i) - 0.5f) * 2.2f + bt * (3.0f + 5.0f * Hash01(seed + 977u, i));
            it.ry = (Hash01(seed + 983u, i) - 0.5f) * 2.2f + bt * (2.5f + 5.5f * Hash01(seed + 991u, i));
            it.rz = (Hash01(seed + 997u, i) - 0.5f) * 3.0f + bt * (3.2f + 5.8f * Hash01(seed + 1009u, i));
            it.mode    = 2;
            it.alpha   = flyAlpha * 0.58f;
            it.refrStr = 0.12f;
            it.tr = 0.68f; it.tg = 0.80f; it.tb = 1.00f;
            it.shiftU  = 0.02f * ((i % 2 == 0) ? 1.0f : -1.0f);
            it.shiftV  = 0.010f;
            it.ghostSign = 1.0f;
            it.seedVal = static_cast<float>(i + 150);
            it.distSq  = VLenSq(VSub(it.pos, snap.camPos));
            worldItems.push_back(it);
        }
    }

    // Back-to-front depth sort for physically accurate 3D translucent/refractive overlap!
    std::sort(worldItems.begin(), worldItems.end(), [](const ShardDrawItem& a, const ShardDrawItem& b) {
        return a.distSq > b.distSq;
    });

    r.ctx->OMSetRenderTargets(1, &r.rtv, r.activeDSV);
    r.ctx->OMSetDepthStencilState(r.dss3DReadOnly, 0);
    for (const auto& it : worldItems) {
        DrawSingleMirrorShard(r, snap, it);
    }

    // -------------------------------------------------------------------------
    // Layer C (Phase 5 only): 6 Hero Wide Dark Obsidian Foreground Mirror Plates sweeping past lens (M1: was 12)!
    //   Exact F313 / F316 / F320 / F334: massive wide dark obsidian polygons, ZERO white metal sticks!
    // -------------------------------------------------------------------------
    if (isP5Fly) {
        std::vector<ShardDrawItem> fgItems;
        fgItems.reserve(6);
        for (int i = 0; i < 6; ++i) {
            const auto& pm = g_prismMeshes[i % kNumPrismShapes];
            float sideAng = (static_cast<float>(i) / 6.0f) * 6.283185f + Hash01(seed + 509u, i) * 0.30f;
            // M1: start farther out around the periphery; the centre stays readable
            float sx0 = std::cos(sideAng) * (0.95f + 1.10f * Hash01(seed + 521u, i));
            float sy0 = std::sin(sideAng) * (0.62f + 0.75f * Hash01(seed + 541u, i));
            float sz0 = 2.05f + Hash01(seed + 557u, i) * 2.65f;
            float delay = Hash01(seed + 647u, i) * 0.14f;   // M1: stagger the pass through centre
            float bt = std::max(0.0f, std::min(1.0f, (blastT - delay) / (1.0f - delay)));

            float radialPush = 1.0f + bt * (2.4f + 2.6f * Hash01(seed + 563u, i));
            float fwdZ = sz0 - bt * (1.55f + 1.75f * Hash01(seed + 577u, i));
            if (fwdZ < 0.42f) continue;
            float dropY = -bt * bt * (0.95f + 1.25f * Hash01(seed + 587u, i));

            Vec3 wp = VAdd(snap.camPos,
                           VAdd(VMul(camF, fwdZ),
                                VAdd(VMul(camR, sx0 * radialPush),
                                     VMul(camU, sy0 * radialPush + dropY))));

            // M1: smaller hero plates (was 0.72..1.50 x 1.15..2.40)
            float wSc = 0.14f + 0.16f * Hash01(seed + 599u, i);   // M1b: 细长高反光碎片
            float hSc = 0.60f + 0.60f * Hash01(seed + 607u, i);

            ShardDrawItem it{};
            it.vb = pm.vb; it.ib = pm.ib; it.idxCnt = pm.idxCnt;
            it.pos   = wp;
            it.scale = {wSc, hSc, 1.0f};
            it.rx    = (Hash01(seed + 613u, i) - 0.5f) * 2.0f + bt * (2.8f + 4.2f * Hash01(seed + 617u, i));
            it.ry    = (Hash01(seed + 619u, i) - 0.5f) * 2.0f + bt * (2.4f + 4.4f * Hash01(seed + 631u, i));
            it.rz    = (Hash01(seed + 641u, i) - 0.5f) * 3.14f + bt * (1.8f + 3.2f * Hash01(seed + 643u, i));
            it.mode    = 2;
            it.alpha   = flyAlpha * 0.36f;
            it.refrStr = 0.11f;
            it.tr = 0.52f; it.tg = 0.64f; it.tb = 0.90f;
            it.shiftU  = 0.045f * ((i % 2 == 0) ? 1.0f : -1.0f);
            it.shiftV  = 0.020f;
            it.ghostSign = 1.0f;
            it.seedVal = static_cast<float>(i + 90);
            it.distSq  = VLenSq(VSub(wp, snap.camPos));
            fgItems.push_back(it);
        }
        std::sort(fgItems.begin(), fgItems.end(), [](const ShardDrawItem& a, const ShardDrawItem& b) {
            return a.distSq > b.distSq;
        });

        r.ctx->OMSetRenderTargets(1, &r.rtv, nullptr);
        r.ctx->OMSetDepthStencilState(r.dssNoDepth, 0);
        for (const auto& it : fgItems) {
            DrawSingleMirrorShard(r, snap, it);
        }
    }

    ID3D11ShaderResourceView* nullSrvs[4] = {nullptr, nullptr, nullptr, nullptr};
    r.ctx->PSSetShaderResources(0, 4, nullSrvs);

    // Suspended (Phase 4) or scattering (Phase 5) 3D micro-crystal dust + Phase 5 electric sparks (F326!)
    std::vector<RibbonVertex3D> crystalVerts;
    std::vector<RibbonVertex3D> sparkVerts;
    crystalVerts.reserve(1024);
    sparkVerts.reserve(512);

    float p5T = isP5Fly ? std::min(1.0f, (jce.phaseElSec - 0.060f) / 0.72f) : 0.0f;
    float cAlpha = isP5Fly ? (1.0f - p5T * p5T) * 0.88f : 0.48f;
    for (int i = 0; i < 72; ++i) {
        float az   = Hash01(seed + 701u, i) * 6.283185f;
        float dist = 1.6f + Hash01(seed + 719u, i) * 9.5f;
        float hy   = 0.4f + Hash01(seed + 733u, i) * 5.2f;
        Vec3 wp = {
            orig.x + std::cos(az) * (dist + p5T * 4.5f),
            orig.y + hy - p5T * p5T * 2.4f,
            orig.z + std::sin(az) * (dist + p5T * 4.5f)
        };
        float sc = 0.038f + 0.068f * Hash01(seed + 743u, i);
        int cell = i & 31;
        float u0 = (cell % 8) * 0.125f, v0 = (cell / 8) * 0.25f;
        Push3DPlaneQuad(crystalVerts, wp, VMul(camR, sc), VMul(camU, sc),
                        u0, v0, u0 + 0.125f, v0 + 0.25f,
                        0.82f, 0.94f, 1.0f, cAlpha);
    }
    if (r.srvCrystal0 && !crystalVerts.empty()) {
        FlushRibbons3D(r, snap.viewProj, crystalVerts, 3, 0.0f, true, true, r.srvCrystal0, jce.totalElSec);
    }

    if (isP5Fly && p5T < 0.55f && r.srvElec0001) {
        float eEnv = std::sin((p5T / 0.55f) * kPi);
        int baseF = static_cast<int>(jce.totalElSec * 30.0f);
        for (int i = 0; i < 10; ++i) {
            int f = (baseF + i * 7) & 63;
            float u0 = (f % 8) * 0.125f, v0 = (f / 8) * 0.125f;
            float ang = Hash01(seed + 811u, i) * 6.283185f;
            float d   = 1.8f + Hash01(seed + 827u, i) * 4.5f;
            Vec3 wp = {orig.x + std::cos(ang) * d, orig.y + 0.9f + Hash01(seed + 853u, i) * 1.8f, orig.z + std::sin(ang) * d};
            float sc = 0.95f + 0.85f * Hash01(seed + 863u, i);
            Push3DPlaneQuad(sparkVerts, wp, VMul(camR, sc), VMul(camU, sc),
                            u0, v0, u0 + 0.125f, v0 + 0.125f,
                            0.40f, 0.88f, 1.0f, 0.95f * eEnv);
        }
        FlushRibbons3D(r, snap.viewProj, sparkVerts, 2, 1.0f, true, true, r.srvElec0001, jce.totalElSec);
    }
}

} // namespace

// =========================================================================
// Public API
// =========================================================================
bool Init(ID3D11Device* dev, FnD3DCompile fnCompile) {
    if (g_ready) return true;
    if (!dev || !fnCompile) return false;

    auto compileVS = [&](const char* src, const char* entry, ID3D11VertexShader** outVS, ID3DBlob** outBlob) -> bool {
        ID3DBlob* bc = nullptr;
        ID3DBlob* err = nullptr;
        HRESULT hr = fnCompile(src, std::strlen(src), nullptr, nullptr, nullptr, entry, "vs_5_0", 0, 0, &bc, &err);
        if (err) {
            if (FAILED(hr)) LogMsg("JCE VS(%s) compile err: %.*s", entry, (int)err->GetBufferSize(), (const char*)err->GetBufferPointer());
            err->Release();
        }
        if (FAILED(hr) || !bc) return false;
        hr = dev->CreateVertexShader(bc->GetBufferPointer(), bc->GetBufferSize(), nullptr, outVS);
        if (SUCCEEDED(hr) && outBlob) {
            *outBlob = bc;
        } else {
            bc->Release();
        }
        return SUCCEEDED(hr);
    };

    auto compilePS = [&](const char* src, const char* entry, ID3D11PixelShader** outPS) -> bool {
        ID3DBlob* bc = nullptr;
        ID3DBlob* err = nullptr;
        HRESULT hr = fnCompile(src, std::strlen(src), nullptr, nullptr, nullptr, entry, "ps_5_0", 0, 0, &bc, &err);
        if (err) {
            if (FAILED(hr)) LogMsg("JCE PS(%s) compile err: %.*s", entry, (int)err->GetBufferSize(), (const char*)err->GetBufferPointer());
            err->Release();
        }
        if (FAILED(hr) || !bc) return false;
        hr = dev->CreatePixelShader(bc->GetBufferPointer(), bc->GetBufferSize(), nullptr, outPS);
        bc->Release();
        return SUCCEEDED(hr);
    };

    auto makeCB = [&](UINT bytes, ID3D11Buffer** outCB) -> bool {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth      = bytes;
        d.Usage          = D3D11_USAGE_DYNAMIC;
        d.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        return SUCCEEDED(dev->CreateBuffer(&d, nullptr, outCB));
    };

    ID3DBlob* bRib = nullptr;

    // Read-only depth-stencil state for the Layer 4 occluded-silhouette pass of the blue flame wall.
    // DepthEnable = TRUE, DepthWriteMask = ZERO, DepthFunc = GREATER, StencilEnable = FALSE.
    // GREATER passes ONLY where the domain wall is behind cars / obstacles; against a cleared 1.0f
    // depth buffer (depth compositing fallback) GREATER is always FALSE, so it never double-brightens.
    {
        D3D11_DEPTH_STENCIL_DESC dsd{};
        dsd.DepthEnable                  = TRUE;
        dsd.DepthWriteMask               = D3D11_DEPTH_WRITE_MASK_ZERO;
        dsd.DepthFunc                    = D3D11_COMPARISON_GREATER;
        dsd.StencilEnable                = FALSE;
        dsd.StencilReadMask              = D3D11_DEFAULT_STENCIL_READ_MASK;
        dsd.StencilWriteMask             = D3D11_DEFAULT_STENCIL_WRITE_MASK;
        dsd.FrontFace.StencilFailOp      = D3D11_STENCIL_OP_KEEP;
        dsd.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
        dsd.FrontFace.StencilPassOp      = D3D11_STENCIL_OP_KEEP;
        dsd.FrontFace.StencilFunc        = D3D11_COMPARISON_ALWAYS;
        dsd.BackFace.StencilFailOp       = D3D11_STENCIL_OP_KEEP;
        dsd.BackFace.StencilDepthFailOp  = D3D11_STENCIL_OP_KEEP;
        dsd.BackFace.StencilPassOp       = D3D11_STENCIL_OP_KEEP;
        dsd.BackFace.StencilFunc         = D3D11_COMPARISON_ALWAYS;
        HRESULT hrDss = dev->CreateDepthStencilState(&dsd, &g_dss3DReadOnlyOccluded);
        if (FAILED(hrDss)) {
            g_dss3DReadOnlyOccluded = nullptr;
            LogMsg("JCE occluded silhouette DSS create failed hr=0x%08lX", static_cast<unsigned long>(hrDss));
        }
    }

    bool ok =
        compileVS(kShaderJceDomainSrc, "VS_JceDomain", &g_vsDomain, nullptr) &&
        compilePS(kShaderJceDomainSrc, "PS_JceDomain", &g_psDomain) &&
        makeCB(sizeof(JceDomainCB), &g_cbDomain) &&
        compileVS(kShaderJceRibbonSrc, "VS_JceRibbon", &g_vsRibbon, &bRib) &&
        compilePS(kShaderJceRibbonSrc, "PS_JceRibbon", &g_psRibbon) &&
        makeCB(sizeof(JceRibbonCB), &g_cbRibbon) &&
        compileVS(kShaderJceMirrorSrc, "VS_JceMirror", &g_vsMirror, nullptr) &&
        compilePS(kShaderJceMirrorSrc, "PS_JceMirror", &g_psMirror) &&
        makeCB(sizeof(JceMirrorCB), &g_cbMirror) &&
        compileVS(kShaderJcePostSrc,   "VS_JcePost",   &g_vsPost, nullptr) &&
        compilePS(kShaderJcePostSrc,   "PS_JcePost",   &g_psPost) &&
        makeCB(sizeof(JcePostCB), &g_cbPost);

    if (ok && bRib) {
        D3D11_INPUT_ELEMENT_DESC il[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 0,  D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        ok = SUCCEEDED(dev->CreateInputLayout(il, 3, bRib->GetBufferPointer(), bRib->GetBufferSize(), &g_ilRibbon));
    }
    if (bRib) bRib->Release();

    if (ok) {
        D3D11_BUFFER_DESC vbd{};
        vbd.ByteWidth      = static_cast<UINT>(kMaxRibbonVerts * sizeof(RibbonVertex3D));
        vbd.Usage          = D3D11_USAGE_DYNAMIC;
        vbd.BindFlags      = D3D11_BIND_VERTEX_BUFFER;
        vbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        ok = SUCCEEDED(dev->CreateBuffer(&vbd, nullptr, &g_vbRibbon));
    }

    // Generate 6 WIDE, sharp-angled irregular 3D mirror plate silhouettes (exact F313/F316/F320/F334 wide plates, NOT thin sticks!)
    if (ok) {
        const std::vector<std::pair<float, float>> shapes[kNumPrismShapes] = {
            // 0: Bold wide acute shard triangle (F316/F320!)
            {{0.08f, 1.0f}, {-0.72f, -0.76f}, {0.58f, -0.96f}},
            // 1: Wide asymmetric beveled trapezoid monolith (F313 left plate!)
            {{-0.38f, 1.0f}, {0.56f, 0.72f}, {0.74f, -0.84f}, {-0.68f, -1.0f}},
            // 2: Broad skewed diamond crystal plate (F334 right monolith!)
            {{0.12f, 1.0f}, {0.78f, 0.16f}, {-0.18f, -1.0f}, {-0.70f, 0.28f}},
            // 3: Sharp broad triangular guillotine wedge
            {{-0.14f, 1.0f}, {0.66f, -0.35f}, {-0.62f, -1.0f}},
            // 4: Massive angular pentagon glass block (F320 right prism!)
            {{-0.44f, 0.96f}, {0.64f, 0.68f}, {0.76f, -0.44f}, {-0.16f, -1.0f}, {-0.74f, -0.18f}},
            // 5: Broad oblique slash-cut quadrilateral
            {{0.26f, 1.0f}, {0.72f, -0.18f}, {-0.12f, -1.0f}, {-0.66f, 0.42f}},
        };
        for (int s = 0; s < kNumPrismShapes; ++s) {
            if (!BuildExtrudedPrismMesh(dev, shapes[s], 0.015f, g_prismMeshes[s])) {
                ok = false;
                break;
            }
        }
    }

    if (!ok) {
        Shutdown();
        return false;
    }
    g_ready = true;
    LogMsg("YamatoJceVfx initialized: 4 HLSL 5.0 shaders (true-3D world-space fracture + radial aurora wave) + %d wide mirror meshes", kNumPrismShapes);
    return true;
}

void Shutdown() {
    g_ready = false;
    g_eclipseSeed = 0;
    SafeRelease(g_vsDomain); SafeRelease(g_psDomain); SafeRelease(g_cbDomain);
    SafeRelease(g_vsRibbon); SafeRelease(g_psRibbon); SafeRelease(g_ilRibbon);
    SafeRelease(g_vbRibbon); SafeRelease(g_cbRibbon);
    SafeRelease(g_vsMirror); SafeRelease(g_psMirror); SafeRelease(g_cbMirror);
    SafeRelease(g_vsPost);   SafeRelease(g_psPost);   SafeRelease(g_cbPost);
    SafeRelease(g_dss3DReadOnlyOccluded);
    for (int i = 0; i < kNumPrismShapes; ++i) {
        SafeRelease(g_prismMeshes[i].vb);
        SafeRelease(g_prismMeshes[i].ib);
        g_prismMeshes[i].idxCnt = 0;
    }
}

void RenderWorldPrePost(const RenderFrameSnapshot& snap, const SharedResources& r) {
    if (!g_ready || !snap.hasCamera) return;
    const auto& jce = snap.jce;
    const Vec3 orig = jce.originWorld;
    // Barrier / dome VISUAL radius: driven by jce.fieldRadius (40m default) so the ice-blue
    // cylindrical domain wall, ground mist ring, aurora cone and ground sparks all read at the
    // full 40m field size. The real hit / freeze range stays g_cfg.jceAttackRadius (30m) in
    // yamato_combat.cpp — this file never decides who gets hit.
    const float fieldR = std::max(10.0f, jce.fieldRadius > 0.1f ? jce.fieldRadius : jce.attackRadius);
    const Vec3 camF = snap.camFwd;
    const Vec3 camR = snap.camRight;
    const Vec3 camU = VNorm(VCross(camF, camR), {0.0f, 1.0f, 0.0f});

    if (jce.phase == JcePhase::ChargeDomain) {
        const float el = jce.phaseElSec;
        const float expandP = std::min(1.0f, el / 0.48f);
        const float easeOut = 1.0f - (1.0f - expandP) * (1.0f - expandP) * (1.0f - expandP);
        const float curR = 1.2f + (fieldR - 1.2f) * easeOut;

        // Layer 1 (0.00..0.46s): Smooth ground-skimming rolling ice-mist wave ring (exact F004-F008, NO zigzag!)
        if (el < 0.46f) {
            float wt = el / 0.46f;
            float wEase = 1.0f - (1.0f - wt) * (1.0f - wt) * (1.0f - wt);
            float wAlpha = (1.0f - wt * wt) * 0.92f;
            float rOut = 1.4f + (fieldR + 1.5f) * wEase;
            float rIn  = std::max(0.4f, rOut - 4.2f);
            DrawDomainPass(r, snap, 2, orig, rOut, rIn, 0.92f * (1.0f - 0.30f * wt), wAlpha,
                           0.75f, 0.94f, 1.0f, 1.45f, true);
        }

        // Layer 1B (0.02..0.24s): Crisp center optical shockwave ring expanding from Vergil's torso (exact F005!)
        if (el >= 0.02f && el < 0.24f && r.srvRing0009) {
            float rt = (el - 0.02f) / 0.22f;
            float rSc = 0.55f + 3.4f * (1.0f - (1.0f - rt) * (1.0f - rt));
            float rA  = std::sin(rt * kPi) * 0.85f;
            std::vector<RibbonVertex3D> ringV;
            ringV.reserve(6);
            Push3DPlaneQuad(ringV, {orig.x, orig.y + 1.15f, orig.z}, VMul(camR, rSc), VMul(camU, rSc),
                            0, 0, 1, 1, 0.65f, 0.92f, 1.0f, rA);
            FlushRibbons3D(r, snap.viewProj, ringV, 2, 0.0f, true, true, r.srvRing0009, jce.totalElSec);
        }

        // Layer 2 (0.06..0.56s): True 3D Radial Aurora Burst Cone + 44 3D Spherical Radial Stream Rays (exact F011-F028!)
        if (el >= 0.06f && el < 0.56f) {
            float bt = (el - 0.06f) / 0.50f;
            float bEase = 1.0f - (1.0f - bt) * (1.0f - bt);
            float bEnv = std::sin(bt * kPi);
            float coneOut = 2.0f + (fieldR + 2.5f) * bEase;
            float coneIn  = 0.35f + 2.2f * bt;

            // Dual overlapping shallow radial aurora cones (ground-hugging: sit on the floor instead
            // of floating at waist height, slight upward tilt + horizontal sweep, ZERO vertical pillars!)
            DrawDomainPass(r, snap, 1, {orig.x, orig.y + 0.25f, orig.z}, coneOut, coneIn, 3.6f, bEnv * 0.82f,
                           0.86f, 0.96f, 1.0f, 1.60f, true);
            DrawDomainPass(r, snap, 1, {orig.x, orig.y + 0.12f, orig.z}, coneOut * 1.06f, coneIn * 0.7f, 1.3f, bEnv * 0.68f,
                           0.76f, 0.92f, 1.0f, 1.45f, true);

            // 44 True-3D Radial Volumetric Aurora Stream Rays shooting outward from player torso in 360 deg!
            if (r.srvFractal) {
                std::vector<RibbonVertex3D> rays;
                rays.reserve(44 * 6);
                Vec3 burstOrig = {orig.x, orig.y + 1.08f, orig.z};
                for (int i = 0; i < 44; ++i) {
                    float az   = (static_cast<float>(i) / 44.0f) * 6.283185f + (Hash01(jce.seed + 31u, i) - 0.5f) * 0.14f;
                    float elev = -0.05f + Hash01(jce.seed + 47u, i) * 0.52f; // Horizontal -> +30 deg fan!
                    Vec3 dir   = {std::cos(az) * std::cos(elev), std::sin(elev), std::sin(az) * std::cos(elev)};
                    float r0   = 0.55f + 2.8f * bt * Hash01(jce.seed + 59u, i);
                    float r1   = r0 + (4.5f + 11.5f * bEase) * (0.65f + 0.55f * Hash01(jce.seed + 71u, i));
                    float w0   = 0.18f + 0.24f * Hash01(jce.seed + 83u, i);
                    float w1   = 0.95f + 1.45f * Hash01(jce.seed + 97u, i);
                    Vec3 p0    = VAdd(burstOrig, VMul(dir, r0));
                    Vec3 p1    = VAdd(burstOrig, VMul(dir, r1));
                    bool magentaShift = (i % 3 == 0);
                    Push3DRibbonSegment(rays, p0, p1, snap.camPos, w0 * bEnv, w1 * bEnv, 0.0f, 1.0f,
                                        magentaShift ? 0.58f : 0.24f,
                                        magentaShift ? 0.62f : 0.88f,
                                        1.0f, 0.72f * bEnv);
                }
                FlushRibbons3D(r, snap.viewProj, rays, 5, 0.0f, true, true, r.srvFractal, jce.totalElSec);
            }
        }

        // Layer 3 (0.00..1.80s): Ground cool-blue shadow & inward spiraling mist (alpha) + restrained caustics rim (add)
        DrawDomainPass(r, snap, 3, orig, curR, 0.25f, 1.0f, 0.92f,
                       0.65f, 0.88f, 1.0f, 1.0f, false);
        DrawDomainPass(r, snap, 4, orig, curR, 0.25f, 1.0f, 0.78f,
                       0.58f, 0.90f, 1.0f, 1.25f, true);

        // Layer 4 (0.26..1.80s): Low, intense boiling Boss pl0300 blue flame ring barrier (H = 2.9m / 4.6m, exact F048-F095!)
        if (el >= 0.26f) {
            float wallIn = std::min(1.0f, (el - 0.26f) / 0.28f);

            // Layer 4a: Occluded silhouette pass (DepthFunc = GREATER, no depth write).
            // Only the fragments hidden behind cars / walls are drawn, so a faint translucent blue
            // ghost of the ring still shows through and reads as rooted on the ground instead of
            // looking severed at waist height. Uses the exact same radii / heights as the main wall.
            DrawDomainPass(r, snap, 0, {orig.x, orig.y - 0.15f, orig.z}, curR, 0.0f, 2.95f, 0.20f * wallIn,
                           0.52f, 0.92f, 1.0f, 1.05f, true, /*occludedPass=*/true);
            DrawDomainPass(r, snap, 0, {orig.x, orig.y - 0.10f, orig.z}, curR + 0.45f, 0.0f, 4.65f, 0.09f * wallIn,
                           0.24f, 0.58f, 1.0f, 0.90f, true, /*occludedPass=*/true);

            // Layer 4b: Unoccluded main wall (LESS_EQUAL, depth-tested, no depth write) — unchanged.
            DrawDomainPass(r, snap, 0, {orig.x, orig.y - 0.15f, orig.z}, curR, 0.0f, 2.95f, 0.94f * wallIn,
                           0.52f, 0.92f, 1.0f, 1.85f, true);
            DrawDomainPass(r, snap, 0, {orig.x, orig.y - 0.10f, orig.z}, curR + 0.45f, 0.0f, 4.65f, 0.36f * wallIn,
                           0.24f, 0.58f, 1.0f, 1.25f, true);
        }

        // Layer 5: Restrained crackling 3D ground sparks + inward-pulling gravity dust streaks (F048-F095!)
        if (r.srvElec0001) {
            std::vector<RibbonVertex3D> elecVerts;
            elecVerts.reserve(256);
            int baseF = static_cast<int>(el * 24.0f);
            for (int i = 0; i < 10; ++i) {
                int f = (baseF + i * 5) & 63;
                float u0 = (f % 8) * 0.125f, v0 = (f / 8) * 0.125f;
                float ang = Hash01(jce.seed + 51u, i) * 6.283185f + el * 0.75f;
                float dist = 1.6f + Hash01(jce.seed + 67u, i) * (curR * 0.65f);
                float hy   = 0.35f + Hash01(jce.seed + 83u, i) * 1.45f;
                Vec3 wp = {orig.x + std::cos(ang) * dist, orig.y + hy, orig.z + std::sin(ang) * dist};
                float sc = 0.65f + 0.70f * Hash01(jce.seed + 97u, i);
                Push3DPlaneQuad(elecVerts, wp, VMul(camR, sc), VMul(camU, sc),
                                u0, v0, u0 + 0.125f, v0 + 0.125f,
                                0.38f, 0.86f, 1.0f, 0.72f);
            }
            FlushRibbons3D(r, snap.viewProj, elecVerts, 2, 1.0f, true, true, r.srvElec0001, jce.totalElSec);
        }
        {
            std::vector<RibbonVertex3D> motes;
            motes.reserve(512);
            for (int i = 0; i < 42; ++i) {
                float cycle = std::fmod(el * (0.60f + 0.50f * Hash01(jce.seed + 131u, i)) + Hash01(jce.seed + 149u, i), 1.0f);
                float rad = curR * (1.0f - cycle) + 0.7f;
                float ang = Hash01(jce.seed + 163u, i) * 6.283185f + cycle * 1.3f;
                float hy  = 0.18f + Hash01(jce.seed + 179u, i) * 2.4f * (0.25f + 0.75f * cycle);
                Vec3 p0 = {orig.x + std::cos(ang) * rad, orig.y + hy, orig.z + std::sin(ang) * rad};
                Vec3 inward = VNorm({orig.x - p0.x, 0.15f, orig.z - p0.z});
                Vec3 p1 = VAdd(p0, VMul(inward, 0.65f + 0.75f * cycle));
                float a = std::sin(cycle * kPi) * 0.65f;
                Push3DRibbonSegment(motes, p0, p1, snap.camPos, 0.028f, 0.008f, 0.0f, 1.0f, 0.52f, 0.90f, 1.0f, a);
            }
            FlushRibbons3D(r, snap.viewProj, motes, 0, 0.0f, true, true, nullptr, jce.totalElSec);
        }
    } else if (jce.phase == JcePhase::BurstVoid) {
        // Phase 2: Crisp concentric spinning cyan magic rings + hot cold-white core burst cloud + emerging sky eclipse!
        float fade = 1.0f - jce.phaseT;
        Vec3 gPos = {orig.x, orig.y + 0.09f, orig.z};
        if (r.srvRing0009) {
            std::vector<RibbonVertex3D> rings;
            for (int k = 0; k < 3; ++k) {
                float rad = (1.5f + 1.1f * k) * (0.76f + 0.42f * jce.phaseT);
                float rot = jce.totalElSec * ((k % 2 == 0) ? 4.8f : -3.6f) + k * 1.2f;
                Vec3 ax = {std::cos(rot) * rad, 0.0f, std::sin(rot) * rad};
                Vec3 az = {-std::sin(rot) * rad, 0.0f, std::cos(rot) * rad};
                Push3DPlaneQuad(rings, {gPos.x, gPos.y + 0.02f * k, gPos.z}, ax, az,
                                0, 0, 1, 1, 0.40f, 0.94f, 1.0f, 0.95f * fade);
            }
            FlushRibbons3D(r, snap.viewProj, rings, 2, 0.0f, true, true, r.srvRing0009, jce.totalElSec);
        }
        if (r.srvSmoke && jce.phaseT > 0.12f && jce.phaseT < 0.85f) {
            float bt = (jce.phaseT - 0.12f) / 0.73f;
            float bEnv = std::sin(bt * kPi);
            std::vector<RibbonVertex3D> burstCloud;
            int f = static_cast<int>(bt * 40.0f) & 63;
            float u0 = (f % 8) * 0.125f, v0 = (f / 8) * 0.125f;
            float sc = 1.3f + 2.1f * bt;
            Push3DPlaneQuad(burstCloud, {orig.x, orig.y + 1.15f, orig.z}, VMul(camR, sc), VMul(camU, sc * 0.85f),
                            u0, v0, u0 + 0.125f, v0 + 0.125f,
                            0.95f, 0.94f, 0.86f, 0.85f * bEnv);
            FlushRibbons3D(r, snap.viewProj, burstCloud, 2, 0.0f, true, true, r.srvSmoke, jce.totalElSec);
        }
        if (jce.phaseT > 0.35f) {
            RenderHighSkyEclipse3D(snap, r, std::min(1.0f, (jce.phaseT - 0.35f) / 0.50f) * 0.88f);
        }
    }
}

void RenderPostAndSpatial3D(const RenderFrameSnapshot& snap, const SharedResources& r) {
    if (!g_ready || snap.jce.phase == JcePhase::Idle || !r.sceneCopySRV) return;

    // 1. Fullscreen Optical Post-Process
    if (g_vsPost && g_psPost && g_cbPost) {
        ID3D11ShaderResourceView* fracSrv  = r.srvFractal ? r.srvFractal : r.sceneCopySRV;
        ID3D11ShaderResourceView* depthSrv = (r.hasSceneDepth && r.sceneDepthSRV) ? r.sceneDepthSRV
                                           : (r.fallbackDepth ? r.fallbackDepth : r.sceneCopySRV);
        ID3D11ShaderResourceView* srvs[3]  = {r.sceneCopySRV, fracSrv, depthSrv};
        ID3D11SamplerState* samps[2]       = {r.sampClamp, r.sampWrap};

        JcePostCB cb{};
        std::memcpy(cb.viewProj, snap.viewProj.m, sizeof(cb.viewProj));
        bool invOk = snap.hasCamera && InvertMatrix4x4(snap.viewProj, cb.invViewProj);
        float origU = 0.5f, origV = 0.52f;
        Vec3 burstAnchor = {snap.jce.originWorld.x, snap.jce.originWorld.y + 1.10f, snap.jce.originWorld.z};
        bool farFromCam = VLenSq(VSub(burstAnchor, snap.camPos)) > (1.40f * 1.40f);
        bool origOnScr = snap.hasCamera && farFromCam && ProjectWorldToUV(snap.viewProj, burstAnchor, origU, origV);

        cb.phaseParams[0]   = static_cast<float>(static_cast<int32_t>(snap.jce.phase));
        cb.phaseParams[1]   = snap.jce.phaseT;
        cb.phaseParams[2]   = snap.jce.phaseElSec;
        cb.phaseParams[3]   = snap.jce.totalElSec;
        cb.screenParams[0]  = (r.screenW > 1.0f) ? (1.0f / r.screenW) : 0.0f;
        cb.screenParams[1]  = (r.screenH > 1.0f) ? (1.0f / r.screenH) : 0.0f;
        cb.screenParams[2]  = (r.screenH > 1.0f) ? (r.screenW / r.screenH) : 1.7777f;
        cb.screenParams[3]  = r.rtvIsSrgb ? 1.0f : 0.0f;
        cb.fxParams[0]      = snap.jce.flashAlpha;
        cb.fxParams[1]      = snap.jce.clickFlash;
        cb.fxParams[2]      = static_cast<float>(snap.jce.seed & 0xFFFFu);
        cb.fxParams[3]      = (invOk && r.hasSceneDepth && r.sceneDepthSRV) ? 1.0f : 0.0f;
        cb.camPosOriginU[0] = snap.camPos.x;
        cb.camPosOriginU[1] = snap.camPos.y;
        cb.camPosOriginU[2] = snap.camPos.z;
        cb.camPosOriginU[3] = origU;
        cb.originWorldV[0]  = snap.jce.originWorld.x;
        cb.originWorldV[1]  = snap.jce.originWorld.y;
        cb.originWorldV[2]  = snap.jce.originWorld.z;
        cb.originWorldV[3]  = origV;
        cb.camFwdFlag[0]    = snap.camFwd.x;
        cb.camFwdFlag[1]    = snap.camFwd.y;
        cb.camFwdFlag[2]    = snap.camFwd.z;
        cb.camFwdFlag[3]    = origOnScr ? 1.0f : 0.0f;
        float pcU = 0.5f, pcV = 0.52f, hU = 0.45f, hV = 0.56f;
        ComputeJceProtectUv(snap, pcU, pcV, hU, hV);
        cb.hiltUvFlag[0] = hU; cb.hiltUvFlag[1] = hV;
        cb.hiltUvFlag[2] = snap.hiltPosValid ? 1.0f : 0.0f; cb.hiltUvFlag[3] = 0.0f;

        D3D11_MAPPED_SUBRESOURCE mp{};
        if (SUCCEEDED(r.ctx->Map(g_cbPost, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) {
            std::memcpy(mp.pData, &cb, sizeof(cb));
            r.ctx->Unmap(g_cbPost, 0);

            FLOAT zeroBF[4] = {0, 0, 0, 0};
            r.ctx->OMSetRenderTargets(1, &r.rtv, nullptr);
            r.ctx->VSSetShader(g_vsPost, nullptr, 0);
            r.ctx->PSSetShader(g_psPost, nullptr, 0);
            r.ctx->PSSetConstantBuffers(0, 1, &g_cbPost);
            r.ctx->PSSetShaderResources(0, 3, srvs);
            r.ctx->PSSetSamplers(0, 2, samps);
            r.ctx->IASetInputLayout(nullptr);
            r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            r.ctx->OMSetBlendState(nullptr, zeroBF, 0xFFFFFFFF);
            r.ctx->OMSetDepthStencilState(r.dssNoDepth, 0);
            r.ctx->RSSetState(r.rsNoCull);
            r.ctx->Draw(3, 0);

            ID3D11ShaderResourceView* nullSrvs[3] = {nullptr, nullptr, nullptr};
            r.ctx->PSSetShaderResources(0, 3, nullSrvs);
        }
    }

    // 2. Phase 3: True-3D World-Space Spatial Slash Storm rendered ON TOP of the midnight void (with real REV_Z depth!)
    if (snap.jce.phase == JcePhase::SlashStorm && snap.hasCamera) {
        RenderPhase3SpatialSlashes3D(snap, r);
    }

    // 3. Phase 4 (62 True-3D World-Locked Spatial Fracture Slabs) & Phase 5 (Same Slabs Shattering into Obsidian Shards!)
    if ((snap.jce.phase == JcePhase::FreezeSheath || snap.jce.phase == JcePhase::ShatterFin) && snap.hasCamera) {
        RenderPhase4And5MirrorShards3D(snap, r);
    }
}

} // namespace YamatoJceVfx
