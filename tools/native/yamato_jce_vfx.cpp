#include "yamato_jce_vfx.h"
#include "config.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace YamatoJceVfx {
namespace {

constexpr float kPi = 3.1415926535f;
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
    float hiltUvFlag[4];      // xy = hilt uv, z = valid anchor, w = valid fracture projection
    float cutPlane[8][4];
    float cutSlip[8][4];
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

        float breaks = smoothstep(0.14f, 0.65f, turb);
        float a = saturate((baseBelt * 0.32f + wisps * 0.68f) * (0.26f + 0.74f*breaks) * uParams0.y);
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
        float a = saturate((veins * 0.32f * edgeFade + rimRing * 0.23f) * uParams0.y);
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
        float core    = exp(-dCross * dCross * (uModeParams.z > 0.5f ? 19.0f : 18.0f));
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
        // Leave the umbra round. Wind shears the outer filaments, not the disc.
        float theta = atan2(p.y, p.x + 1e-6f);
        float time = uModeParams.w;
        float eddy = sin(3*theta + 1.3f*time) + 0.52f*sin(7*theta - 2.1f*time);
        float strand = 0.5f + 0.5f*sin(17*theta + 2.8f*eddy - 9*r + time);
        float flare = saturate(0.43f + 0.34f*eddy + 0.23f*strand);
        float d = r - 0.403f;
        float coreMask = 1.0f - smoothstep(-0.021f, 0.008f, d);
        float rim = exp(-abs(d-0.013f)*38.0f);
        float veil = exp(-max(d,0.0f)/(0.065f + 0.22f*flare*flare))
                   * (1.0f - smoothstep(0.77f,1.0f,r));
        float3 plasma = lerp(MaybeLinR(float3(0.34f,0.27f,0.90f)),
                             MaybeLinR(float3(0.55f,0.86f,1.0f)),flare);
        float3 rgb = lerp(plasma*(0.48f + 0.36f*strand + 0.48f*flare)
                        + float3(1.0f,0.92f,1.0f)*rim, MaybeLinR(float3(0.012f,0.008f,0.034f)),coreMask);
        float a = saturate(max(coreMask, rim + veil*(0.45f + 0.52f*flare)) * i.col.a);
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
    float  prot = JceMirrorProtect(suv);   // M1b: 刀镡星芒/屏心保护区（本次补修: P4/P5 的 alpha 也生效）

    float isBevel = step(1.05f, i.uv.x);
    float bx      = min(frac(i.uv.x), 1.0f - frac(i.uv.x));
    float by      = min(frac(i.uv.y), 1.0f - frac(i.uv.y));
    float edgeLip = (1.0f - smoothstep(0.004f, 0.020f, min(bx, by))) * (1.0f - isBevel);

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

    float rim = saturate(isBevel + edgeLip);
    // Transmitted scene, dark grazing face and a narrow travelling reflection.
    float3 face = envRefr * lerp(0.48f, 0.16f, fres) * albMod;
    float glint = spec * (0.34f + 0.56f * rim) + rim * (0.10f + 0.28f * fres);
    float3 col = face + MaybeLinM(float3(0.81f,0.90f,1.0f)) * glint;
    float a = saturate((0.82f + 0.18f*fres) * uCamPosAlpha.w);
    return float4(col, a * (1.0f - 0.86f * prot));
}
)";

// =========================================================================
// Shader 4: Fullscreen Optical Post-Process
//   - Phase 1: Radial 6-tap zoom blur + cyan/magenta aurora dispersion pulse from player center (F011-F028!)
//   - Phase 2: Clean ice-white center starburst + cool indigo-cyan vortex pull -> midnight void (NO muddy red/green RGB blocks!)
//   - Phase 3: Deep midnight indigo void (ready for true-3D spatial slashes on top!)
//   - Phase 4: narrow world-space refraction at the cuts only.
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
    float4 uHiltUvFlag;   // xy = hilt uv, z = valid anchor, w = valid fracture projection
    float4 uCutPlane[8];
    float4 uCutSlip[8];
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

// Same signed half-spaces and displacements as the CPU ribbon pass.
// Inverse of the rigid motion used by TraceCut. Sample the whole cell.
float3 InverseCell(float3 wp) {
    float3 rel=wp-uOriginWorldV.xyz, shift=0, w=0;
    [unroll] for(int k=0;k<8;++k) {
        float3 n=uCutPlane[k].xyz;
        float d=dot(rel,n)-uCutPlane[k].w;
        float3 slip=(d < -0.00001f ? -1.0f:1.0f)*uCutSlip[k].xyz;
        shift+=slip;
        w-=cross(n,slip)*0.072f;
    }
    float3 p=rel-shift;
    return wp-shift+cross(w,p+cross(w,p))*(2.0f/(1.0f+dot(w,w)));
}

// Grade both sides of each phase boundary with the same exposure and palette.
float3 JceHold(float3 scene, float protect) {
    float l = dot(scene, float3(0.299f,0.587f,0.114f));
    float3 steel = lerp(scene, l*float3(0.76f,0.88f,1.08f),0.52f);
    return lerp(scene, steel*0.81f, 1.0f-0.72f*protect);
}

float3 JceMidnight(float3 scene, float2 uv, float radius) {
    float l = dot(scene, float3(0.299f,0.587f,0.114f));
    float4 farH = mul(uInvViewProj,float4(uv*float2(2,-2)+float2(-1,1),0.995f,1));
    float3 dir = farH.xyz - farH.w*uCamPosOriginU.xyz;
    dir *= rsqrt(max(dot(dir,dir),1e-8f)) * (farH.w < 0 ? -1.0f : 1.0f);
    float bank = dir.y + 0.09f*dir.x - 0.05f*dir.z;
    float ember = saturate(1.0f-abs(bank-0.035f)*4.2f);
    ember *= ember * saturate(0.52f+0.38f*dir.x-0.23f*dir.z);
    float3 dusk = lerp(float3(0.29f,0.32f,0.87f),float3(0.12f,0.38f,0.86f),
                       smoothstep(0.03f,0.55f,dir.y));
    dusk = lerp(dusk,float3(1.02f,0.25f,0.28f),ember);
    float3 shade = (0.25f*scene + 0.75f*l*dusk)*0.32f;
    shade += MaybeLinP(float3(0.040f,0.026f,0.086f)) * 0.60f;
    return shade * lerp(1.10f,0.74f,smoothstep(0.28f,0.96f,radius));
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
    // Keep a single sample per pixel. Fade the displacement at the lens and
    // frame boundaries rather than blending two copies of a shifted object.
    if (phase>2.5f && phase<4.5f && uHiltUvFlag.w>0.5f) {
        float3 wp, ray;
        float dist, raw;
        bool sky;
        ReconstructWorldPos(uv,wp,ray,dist,sky,raw);
        float protect=JceProtectWeight(uv,burstCenter,uHiltUvFlag.xy,aspect);
        float w=JceScreenEdgeFade(uv,aspect)*smoothstep(1.10f,2.15f,dist)*(1.0f-0.85f*protect);
        float4 pos=mul(uViewProj,float4(InverseCell(wp),1));
        if(pos.w>0.05f && w>0.001f) {
            float2 delta=pos.xy/pos.w*float2(0.5f,-0.5f)+0.5f-uv;
            float magnitude=length(delta*float2(aspect,1));
            float limit=sky ? 0.040f : 0.065f;
            delta*=min(1.0f,limit/max(magnitude,1e-6f))*w;
            col=SampleScene(uv+delta);
        }
    }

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
        col = lerp(col, JceMidnight(col,uv,rDist), darkAmt);

        // Single sharp horizontal + radial ice-white center draw-flash (exact F112!)
        float2 dB = uv - burstCenter;
        float hFlare = exp(-abs(dB.y) * 95.0f) * exp(-abs(dB.x) * 1.25f) * flashEnv;
        float cBloom = exp(-rBurst * 4.5f) * flashEnv;
        col += MaybeLinP(float3(0.74f, 0.95f, 1.00f)) * (hFlare * 1.55f + cBloom * 0.75f);
        col += MaybeLinP(float3(0.84f, 0.97f, 1.00f)) * (uFxParams.x * 0.22f);
    } else if (phase < 3.5f) {
        // Phase 3: Deep midnight void backdrop (true-3D spatial slashes render right on top!)
        float protect = JceProtectWeight(uv, burstCenter, uHiltUvFlag.xy, aspect);
        col = lerp(JceMidnight(col,uv,rDist), JceHold(col,protect), smoothstep(0.83f,1.0f,phaseT));
    } else if (phase < 4.5f) {
        float protect = JceProtectWeight(uv, burstCenter, uHiltUvFlag.xy, aspect);
        col = JceHold(col,protect);
    } else if (phase < 5.5f) {
        // Phase 5: 0..0.060s 3D world fracture critical tremble + triple-ghost (F310!) -> 0.060s+ instant release to natural world!
        if (pEl < 0.060f) {
            float3 wp, rayDir;
            float camDist, rawDepth;
            bool isSky;
            ReconstructWorldPos(uv, wp, rayDir, camDist, isSky, rawDepth);

            float3 shift3D = uHiltUvFlag.w>0.5f ? InverseCell(wp)-wp : float3(0,0,0);
            float distWeight = isSky ? 1.0f : smoothstep(0.95f, 1.45f, camDist);
            if (uFxParams.w > 0.5f && rawDepth < 0.014f) distWeight = 0.0f;

            float jitter = sin(pEl * 360.0f) * 0.25f;
            float edgeFade = JceScreenEdgeFade(uv, aspect);
            float protect  = JceProtectWeight(uv, burstCenter, uHiltUvFlag.xy, aspect);
            float refrW    = distWeight * edgeFade * (1.0f - 0.90f * protect);
            float2 refrUv = uv;
            float4 shiftedClip = mul(uViewProj, float4(wp + shift3D * (1.0f + jitter), 1.0f));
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
            float hBar = exp(-abs(dH.y) * 154.0f) * exp(-abs(dH.x*aspect) * 5.2f);
            float vBar = exp(-abs(dH.x * aspect) * 95.0f) * exp(-abs(dH.y) * 14.0f);
            float core = exp(-length(float2(dH.x * aspect, dH.y)) * 28.0f);
            col += MaybeLinP(float3(0.76f, 0.96f, 1.00f)) * ((hBar * 1.55f + vBar * 0.85f + core * 1.95f) * cf);
            float2 local = dH * float2(aspect,1);
            if (dot(local,local) < 0.012f && pEl < 0.16f) {
                float age = saturate(pEl / 0.16f);
                [unroll] for (int k=0; k<6; ++k) {
                    float angle = 6.283185f*Hash11(seed*0.016f + k*7.13f);
                    float2 dir = float2(cos(angle),sin(angle));
                    float travel = (0.012f+0.083f*age)*(0.42f+0.56f*Hash11(k+seed*0.031f));
                    float2 q = local - dir*travel;
                    float2 st = float2(dot(q,dir)*185.0f,dot(q,float2(-dir.y,dir.x))*890.0f);
                    col += MaybeLinP(float3(0.86f,0.95f,1.0f)) * (exp(-dot(st,st))*cf*(1.0f-age));
                }
            }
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
// Coordinates relative to the cast keep plane tests stable far from the map origin.
constexpr int kCuts = 8;
struct Strike {
    Vec3 mid, axis, radial;
    float half, radius, birth;
};
struct Cut {
    Vec3 n, slip;
    float offset;
};
struct Fracture {
    Strike strikes[60]{};
    Cut planes[kCuts]{};
};
float Ramp(float x) {
    x = std::clamp(x,0.0f,1.0f);
    return x*x*(3.0f-2.0f*x);
}
Fracture MakeFracture(uint32_t seed, float atkR, float t) {
    Fracture field{};
    const float spin = Hash01(seed+307u,0)*6.283185f;
    for (int i=0; i<60; ++i) {
        auto rnd = [&](uint32_t salt) { return Hash01(seed+salt,i); };
        const float az = spin + 2.3999632f*i + 0.24f*rnd(359u);
        const float y = -0.16f + 1.14f*((i*31)%60 + rnd(373u))/60.0f;
        const float h = std::sqrt(1.0f-y*y);
        const Vec3 radial{std::cos(az)*h,y,std::sin(az)*h};
        const Vec3 side{-std::sin(az),0,std::cos(az)};
        const float radius = std::min(atkR*0.53f,4.2f+7.4f*rnd(389u));
        const float tilt = (i%3 == 0 ? 1.08f : -0.24f) + (rnd(401u)-0.5f)*0.93f;
        const Vec3 axis = VAdd(VMul(side,std::cos(tilt)),VMul(VCross(side,radial),std::sin(tilt)));
        field.strikes[i] = {VAdd({0,1.45f,0},VMul(radial,radius)),axis,radial,
                            radius*(0.55f+0.58f*rnd(419u)),radius,(i%5)*0.088f+rnd(317u)*0.065f};
    }
    // The last two waves cleave the earlier strokes. Each plane contains
    // its driving blade; the two half-spaces slide in opposite directions.
    constexpr int drivers[kCuts] = {3,18,33,48,9,24,39,54};
    for (int k=0; k<kCuts; ++k) {
        const auto& blade = field.strikes[drivers[k]];
        const float lean = Hash01(seed+701u,k)<0.5f ? -0.88f : 0.88f;
        const Vec3 n = VNorm(VAdd(VMul(VCross(blade.radial,blade.axis),0.48f),VMul(blade.radial,lean)));
        // Stagger the cleaves within a short impact window after the final wave.
        const float open = Ramp((t-0.506f-0.36f*(blade.birth-0.264f))/0.048f);
        const float step = (0.080f+0.085f*Hash01(seed+719u,k))*open;
        field.planes[k] = {n,VMul(VAdd(blade.axis,VMul(n,0.32f)),step),VDot(n,blade.mid)};
    }
    return field;
}
float SignedGap(const Cut& c, Vec3 p) { return VDot(c.n,p)-c.offset; }
// Cayley rotation. Negating the rotation vector gives its exact inverse.
Vec3 Turn(Vec3 p,Vec3 w) {
    return VAdd(p,VMul(VCross(w,VAdd(p,VCross(w,p))),2.0f/(1.0f+VLenSq(w))));
}
struct Motion {
    Vec3 shift{},turn{};
    Vec3 apply(Vec3 p) const { return VAdd(Turn(p,turn),shift); }
};
Motion CellMotion(const Fracture& field,Vec3 sample) {
    Motion m{};
    for(const Cut& c:field.planes) {
        float side=SignedGap(c,sample)<-0.00001f ? -1.0f:1.0f;
        m.shift=VAdd(m.shift,VMul(c.slip,side));
        m.turn=VAdd(m.turn,VMul(VCross(c.n,c.slip),side*0.072f));
    }
    return m;
}
// Emit every interval, including both endpoints. UVs stay on the parent
// stroke so neither a gap nor an artificial taper appears at a cut.
template<class Emit>
void TraceCut(const Fracture& field, Vec3 a, Vec3 b, Emit emit) {
    float edges[kCuts+2] = {0,1};
    int count = 2;
    const Vec3 span = VSub(b,a);
    for (const Cut& c : field.planes) {
        if (VLenSq(c.slip)==0) continue;
        const float da = SignedGap(c,a), db = SignedGap(c,b);
        if (std::fabs(da)<1e-5f && std::fabs(db)<1e-5f) continue;
        if ((da<0 && db>0) || (da>0 && db<0)) edges[count++] = da/(da-db);
    }
    std::sort(edges,edges+count);
    for (int j=1;j<count;++j) {
        float u = edges[j-1], v = edges[j];
        if (v<=u) continue;
        auto cell=CellMotion(field,VAdd(a,VMul(span,(u+v)*0.5f)));
        emit(u,v,cell.apply(VAdd(a,VMul(span,u))),cell.apply(VAdd(a,VMul(span,v))));
    }
}
// Attach the centre of each existing shard to its nearest frozen seam.
// Retain the source side so neighbouring shards inherit their cell motion.
Vec3 SeamAnchor(const Fracture& field, Vec3 local) {
    const Cut* nearest = &field.planes[0];
    for (const Cut& c : field.planes)
        if (std::fabs(SignedGap(c,local)) < std::fabs(SignedGap(*nearest,local))) nearest=&c;
    const float gap = SignedGap(*nearest,local);
    Vec3 anchor = VSub(local,VMul(nearest->n,gap));
    return CellMotion(field,VAdd(anchor,VMul(nearest->n,gap<0 ? -0.001f : 0.001f))).apply(anchor);
}
// Slice each strike plane by the other seven. A convex footprint bounds
// the visible part of the plane; every internal edge is an actual cut.
using Face = std::vector<Vec3>;
template<class Emit>
void FractureFaces(const Fracture& field, Emit emit) {
    for (const Cut& owner:field.planes) {
        const Vec3 n=owner.n;
        const Vec3 x=VNorm(VCross(n,std::fabs(n.y)<0.85f ? Vec3{0,1,0}:Vec3{1,0,0}));
        const Vec3 y=VCross(n,x);
        const Vec3 centre=VMul(n,owner.offset);
        std::vector<Face> cells(1);
        for(int j=0;j<12;++j) {
            float a=j*(kPi/6);
            cells[0].push_back(VAdd(centre,VAdd(VMul(x,13*std::cos(a)),VMul(y,13*std::sin(a)))));
        }
        for(const Cut& plane:field.planes) {
            if(&plane==&owner) continue;
            const size_t count=cells.size();
            for(size_t i=0;i<count;++i) {
                const Face& src=cells[i];
                Face plus,minus;
                Vec3 a=src.back();
                float da=SignedGap(plane,a);
                for(Vec3 b:src) {
                    const float db=SignedGap(plane,b);
                    if((da<0 && db>0)||(da>0 && db<0)) {
                        Vec3 hit=VAdd(a,VMul(VSub(b,a),da/(da-db)));
                        plus.push_back(hit); minus.push_back(hit);
                    }
                    if(db>=0) plus.push_back(b);
                    if(db<=0) minus.push_back(b);
                    a=b; da=db;
                }
                if(plus.size()<3 || minus.size()<3) continue;
                cells[i]=std::move(plus);
                cells.push_back(std::move(minus));
            }
        }
        for(const Face& polygon:cells) emit(owner,polygon);
    }
}



void RenderPhase3SpatialSlashes3D(const RenderFrameSnapshot& snap, const SharedResources& r, const Fracture& field) {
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
    constexpr float kM2CoreScale = 0.34f;
    constexpr float kM2HaloScale = 0.27f;

    // High-sky 3D dimensional eclipse anchor (exact F132-F166!)
    RenderHighSkyEclipse3D(snap, r, 0.88f);

    std::vector<RibbonVertex3D> darkPlanes;
    std::vector<RibbonVertex3D> wideHalos;
    std::vector<RibbonVertex3D> razorCores;
    std::vector<RibbonVertex3D> elecVerts;
    darkPlanes.reserve(4096);
    wideHalos.reserve(16384);
    razorCores.reserve(24576);
    elecVerts.reserve(2048);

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

    for (int i=0; i<60; ++i) {
        const auto& blade = field.strikes[i];
        const float age = t-blade.birth;
        if (age<=0) continue;
        const float fade = 1.0f-Ramp((t-0.69f-0.14f*Hash01(seed+347u,i))/0.17f);
        if (fade<=0) continue;
        const float head = Ramp(age/0.093f);
        const float flash = 1.0f-Ramp(age/0.17f);
        const float impact=Ramp((t-0.48f)/0.044f)*(1-Ramp((t-0.56f)/0.10f));
        const float energy = fade*Ramp(age/0.018f)*(0.60f+0.40f*Hash01(seed+431u,i));
        const float width = blade.radius*(0.0021f+0.0010f*Hash01(seed+443u,i));
        const Vec3 start = VSub(blade.mid,VMul(blade.axis,blade.half));
        const Vec3 end = VAdd(start,VMul(blade.axis,2*blade.half*head));
        TraceCut(field,start,end,[&](float u,float v,Vec3 p,Vec3 q) {
            const Vec3 a=VAdd(orig,p), b=VAdd(orig,q);
            Push3DRibbonSegment(darkPlanes,a,b,snap.camPos,
                width*(4+5*u),width*(4+5*v),u,v,0.025f,0.035f,0.09f,0.60f*energy);
            if (flash>0 || impact>0)
                Push3DRibbonSegment(wideHalos,a,b,snap.camPos,
                    width*(2+3*u),width*(2+3*v),u,v,0.20f,0.36f,0.91f,energy*(0.23f*flash+0.12f*impact));
            Push3DRibbonSegment(razorCores,a,b,snap.camPos,
                width*(0.55f+(0.41f+flash)*u),width*(0.55f+(0.41f+flash)*v),u,v,
                0.71f,0.87f,1.0f,energy*(0.72f+0.27f*flash+0.24f*impact));
        });
        if (age<0.093f) {
            const Vec3 trail=VSub(end,VMul(blade.axis,blade.half*std::min(0.44f,2*head)));
            TraceCut(field,trail,end,[&](float u,float v,Vec3 p,Vec3 q) {
                Push3DRibbonSegment(razorCores,VAdd(orig,p),VAdd(orig,q),snap.camPos,
                    width*(0.35f+1.95f*u),width*(0.35f+1.95f*v),u,v,
                    0.85f,0.96f,1.0f,energy*std::sin(kPi*age/0.093f));
            });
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
            float sc = 0.72f + Hash01(seed + 997u, i) * 0.85f;
            for (int k = 0; k < 2; ++k) {
                float kf = static_cast<float>(k);
                Vec3 cc = VAdd(c, VMul(right, (kf - 0.5f) * sc * 0.9f));
                cc = VAdd(cc, {0.0f, (Hash01(seed + 1013u, i + k * 17) - 0.5f) * sc * 0.65f, 0.0f});
                Push3DPlaneQuad(elecVerts, cc, VMul(right, sc * 0.62f), {0.0f, sc * 0.75f, 0.0f},
                                u0, v0, u0 + 0.125f, v0 + 0.125f,
                                0.38f, 0.86f, 1.0f, 0.26f * eEnv);
            }
        }
    }

    FlushRibbons3D(r, snap.viewProj, darkPlanes, 1, 0.0f, false, true, nullptr, jce.totalElSec);
    FlushRibbons3D(r, snap.viewProj, wideHalos,  0, 0.0f, true,  true, nullptr, jce.totalElSec);
    FlushRibbons3D(r, snap.viewProj, razorCores, 0, 1.0f, true,  true, nullptr, jce.totalElSec);
    if (!elecVerts.empty() && r.srvElec0001) {
        FlushRibbons3D(r, snap.viewProj, elecVerts, 2, 1.0f, true, true, r.srvElec0001, jce.totalElSec);
    }
}

// =========================================================================
// Phase 4 suspended motes and Phase 5 depth-tested glass.
// =========================================================================
struct ShardDrawItem {
    UINT first=0;
    float bound=0;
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
    if (!it.vb || it.idxCnt == 0 || it.alpha <= 0.01f) return;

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
    if (it.ib) {
        r.ctx->IASetIndexBuffer(it.ib, DXGI_FORMAT_R16_UINT, 0);
        r.ctx->DrawIndexed(it.idxCnt, 0, 0);
    } else {
        r.ctx->Draw(it.idxCnt,it.first);
    }
}

void RenderPhase4And5MirrorShards3D(const RenderFrameSnapshot& snap, const SharedResources& r, const Fracture& field) {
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
    const float flyAlpha = (1.0f - blastT * blastT) * std::min(1.0f, blastT * 28.0f);
    std::vector<ShardDrawItem> worldItems;
    // Hold all geometry until the hilt flash has passed.
    if (isP5Fly) worldItems.reserve(98);
    // Upload one triangle list per cast frame. Subsequent ribbon passes
    // use WRITE_DISCARD after these draws have been submitted.
    if (isP5Fly && g_vbRibbon) {
        std::vector<MeshVertex3D> verts;
        verts.reserve(10000);
        int id=0;
        FractureFaces(field,[&](const Cut& owner,const Face& poly) {
            ++id;
            Vec3 centre{};
            for(Vec3 p:poly) centre=VAdd(centre,p);
            centre=VMul(centre,1.0f/poly.size());
            if(centre.y < -1.0f) return;
            const auto cell=CellMotion(field,centre);
            float radius=0;
            for(Vec3 p:poly) radius=std::max(radius,VLenSq(VSub(p,centre)));
            radius=std::sqrt(radius);
            if(radius<0.14f) return;
            const float span=std::min(radius*0.55f,0.62f+Hash01(seed+311u,id)*1.16f);
            const float scale=span/radius;
            Vec3 n=Turn(owner.n,cell.turn);
            Vec3 x=VNorm(VCross(n,std::fabs(n.y)<0.85f ? Vec3{0,1,0}:Vec3{1,0,0}));
            Vec3 y=VCross(n,x);
            ShardDrawItem it{};
            it.first=static_cast<UINT>(verts.size());
            it.vb=g_vbRibbon;
            auto vertex=[&](Vec3 p,float sign,Vec3 normal,bool side) {
                Vec3 offset=VMul(Turn(VSub(p,centre),cell.turn),scale);
                Vec3 q=VAdd(offset,VMul(n,sign*0.014f));
                verts.push_back({q.x,q.y,q.z,normal.x,normal.y,normal.z,
                    side?1.35f:0.5f+0.48f*VDot(offset,x)/span,0.5f+0.48f*VDot(offset,y)/span});
            };
            for(size_t j=0;j<poly.size();++j) {
                const Vec3 a=poly[j],b=poly[(j+1)%poly.size()];
                if(VLenSq(VSub(a,b))<1e-8f) continue;
                Vec3 back=VMul(n,-1);
                Vec3 edge=VNorm(VCross(Turn(VSub(b,a),cell.turn),n));
                vertex(centre,1,n,false); vertex(a,1,n,false); vertex(b,1,n,false);
                vertex(centre,-1,back,false); vertex(b,-1,back,false); vertex(a,-1,back,false);
                vertex(a,1,edge,true); vertex(a,-1,edge,true); vertex(b,1,edge,true);
                vertex(b,1,edge,true); vertex(a,-1,edge,true); vertex(b,-1,edge,true);
            }
            it.idxCnt=static_cast<UINT>(verts.size())-it.first;
            const Vec3 radial=VNorm(centre);
            const float time=blastT*(1.65f-0.65f*blastT);
            const Vec3 velocity=VAdd(VMul(radial,3+6*Hash01(seed+331u,id)),
                                     VMul(x,(Hash01(seed+349u,id)-0.5f)*7));
            it.pos=VAdd(VAdd(orig,cell.apply(centre)),VMul(velocity,time));
            it.pos.y+=1.4f*blastT-4.6f*blastT*blastT;
            it.scale={1,1,1}; it.bound=span;
            it.rx=blastT*(Hash01(seed+359u,id)-0.5f)*12;
            it.ry=blastT*(Hash01(seed+367u,id)-0.5f)*14;
            it.rz=blastT*(Hash01(seed+379u,id)-0.5f)*9;
            it.mode=2; it.alpha=flyAlpha*0.76f;
            it.shiftU=0.025f*n.x; it.shiftV=0.025f*n.y;
            it.distSq=VLenSq(VSub(it.pos,snap.camPos));
            worldItems.push_back(it);
        });
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const size_t bytes=verts.size()*sizeof(MeshVertex3D);
        if(!bytes || bytes>kMaxRibbonVerts*sizeof(RibbonVertex3D) ||
           FAILED(r.ctx->Map(g_vbRibbon,0,D3D11_MAP_WRITE_DISCARD,0,&mapped))) {
            worldItems.clear();
        } else {
            std::memcpy(mapped.pData,verts.data(),bytes);
            r.ctx->Unmap(g_vbRibbon,0);
        }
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
            Vec3 basePos = VAdd(orig,SeamAnchor(field,{std::cos(az)*dist,hy,std::sin(az)*dist}));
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
            it.alpha   = flyAlpha * 0.76f * std::min(1.0f, bt * 24.0f);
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
    for (auto& it : worldItems) {
        // Avoid a full-screen polygon when orbiting through a flying plate.
        const float size = it.bound>0 ? it.bound : std::max(it.scale.x,it.scale.y);
        const float distance = std::sqrt(it.distSq);
        it.alpha *= std::clamp((distance - size - 0.45f) / 1.25f, 0.0f, 1.0f);
        DrawSingleMirrorShard(r, snap, it);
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
                            0.40f, 0.88f, 1.0f, 0.42f * eEnv);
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

        // A low return wave draws the eye back to the feet as the outer wall recedes.
        if (el > 0.30f) {
            const float pull = std::clamp((el-0.30f)/1.38f, 0.0f, 1.0f);
            const float envelope = std::sin(kPi*pull);
            if (envelope > 0.001f) {
                float outer = 2.25f + 6.8f*(1.0f-pull)*(1.0f-pull);
                DrawDomainPass(r,snap,2,orig,outer,outer*0.45f,0.26f+0.23f*envelope,
                               0.46f*envelope,0.42f,0.68f,1.0f,0.92f,true);
            }
        }
        if (el >= 0.26f) {
            float wallIn = std::min(1.0f, (el - 0.26f) / 0.28f)
                         * (1.0f - 0.57f*std::clamp((el-0.54f)/0.90f,0.0f,1.0f));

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
                float reach = std::min(curR, 4.0f+6.0f*Hash01(jce.seed+157u,i));
                float rad = reach * (1.0f - cycle) + 0.85f;
                float ang = Hash01(jce.seed + 163u, i) * 6.283185f + cycle * 1.65f;
                float hy  = 0.18f + Hash01(jce.seed + 179u, i) * 2.4f * (0.25f + 0.75f * cycle);
                Vec3 p0 = {orig.x + std::cos(ang) * rad, orig.y + hy, orig.z + std::sin(ang) * rad};
                Vec3 inward = VNorm({-reach*std::cos(ang)-1.65f*rad*std::sin(ang), 0.85f,
                                     -reach*std::sin(ang)+1.65f*rad*std::cos(ang)});
                Vec3 p1 = VAdd(p0, VMul(inward, 0.08f + 0.26f * cycle));
                float a = std::sin(cycle * kPi) * std::min(1.0f,el*3.0f) * 0.44f;
                Push3DRibbonSegment(motes, p0, p1, snap.camPos, 0.004f, 0.013f, 0.0f, 1.0f, 0.52f, 0.90f, 1.0f, a);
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

    const bool storm = snap.jce.phase == JcePhase::SlashStorm;
    const bool cuts = storm || snap.jce.phase == JcePhase::FreezeSheath || snap.jce.phase == JcePhase::ShatterFin;
    const Fracture field = cuts ? MakeFracture(snap.jce.seed,std::max(8.0f,snap.jce.attackRadius),
                                               storm ? snap.jce.phaseT : 1.0f) : Fracture{};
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
        cb.hiltUvFlag[2] = snap.hiltPosValid ? 1.0f : 0.0f;
        cb.hiltUvFlag[3] = cuts && invOk ? 1.0f : 0.0f;
        for (int k=0;k<kCuts;++k) {
            const auto& c=field.planes[k];
            float* p=cb.cutPlane[k]; float* s=cb.cutSlip[k];
            p[0]=c.n.x; p[1]=c.n.y; p[2]=c.n.z; p[3]=c.offset;
            s[0]=c.slip.x; s[1]=c.slip.y; s[2]=c.slip.z; s[3]=VLenSq(c.slip);
        }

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
        RenderPhase3SpatialSlashes3D(snap, r, field);
    }

    // 3. Suspended dust during the hold, then tumbling glass after the flash.
    if ((snap.jce.phase == JcePhase::FreezeSheath || snap.jce.phase == JcePhase::ShatterFin) && snap.hasCamera) {
        RenderPhase4And5MirrorShards3D(snap, r, field);
    }
}

} // namespace YamatoJceVfx
