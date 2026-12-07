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
    float params0[4];         // x = heightOrAmp, y = alpha, z = mode (0=wall,1=dome,2=iceWave,3=ground), w = rtvIsSrgb
    float params1[4];         // x = phaseT, y = phaseElSec, z = innerRadius, w = causticsFrame
    float tintColor[4];       // rgb = tint, w = glowMul
};

struct alignas(16) JceRibbonCB {
    float viewProj[16];
    float modeParams[4];      // x = mode (0=slashBeam,1=darkPlane,2=alphaTex,3=crystal), y = rtvIsSrgb, z = aux, w = timeSec
};

struct alignas(16) JceMirrorCB {
    float worldMtx[16];       // row-major 4x4 (translation in row 3 -> mul(float4(pos,1), uWorld))
    float viewProj[16];       // row-major 4x4 (mul(uViewProj, worldPos))
    float camPosAlpha[4];     // xyz = camPos, w = alpha
    float tintParams[4];      // rgb = dark steel-blue mirror tint, w = refractStr
    float screenParams[4];    // x = 1/W, y = 1/H, z = W/H, w = rtvIsSrgb
    float fxParams[4];        // x = mode (0=phase4 frozen plane, 1=phase5 flying mirror), y = ghostStr, z = hasDepth, w = hasNrm
};

struct alignas(16) JcePostCB {
    float phaseParams[4];     // x = phase (1..6), y = phaseT (0..1), z = phaseElSec, w = totalElSec
    float screenParams[4];    // x = 1/W, y = 1/H, z = W/H, w = rtvIsSrgb
    float fxParams[4];        // x = flashAlpha, y = clickFlash, z = seedF, w = unused
    float camBasis[4];        // x = camFwd.x, y = camFwd.z, z = camRight.x, w = camRight.z (drives 3D parallax!)
};

// =========================================================================
// Shader 1: Phase 1 3D Ice-Blue Domain (50-ring polar mesh -> 4 distinct 3D forms)
//   mode 0: Towering burning Boss pl0300 cylindrical flame barrier wall (F040-F100)
//   mode 1: Sweeping 3D radial aurora light-cascade shock dome (F010-F026)
//   mode 2: Ground-erupting 3D jagged ice-wave ring (F004-F008)
//   mode 3: Ground 8x4 flipbook caustics vortex disc (F040-F100)
// =========================================================================
const char* const kShaderJceDomainSrc = R"(
cbuffer JceDomainCB : register(b0) {
    row_major float4x4 uViewProj;
    float4 uOriginRadius; // xyz = origin, w = outer radius
    float4 uCamPosTime;   // xyz = camPos, w = timeSec
    float4 uParams0;      // x = heightOrAmp, y = alpha, z = mode (0..3), w = rtvIsSrgb
    float4 uParams1;      // x = phaseT, y = phaseElSec, z = innerRadius, w = causticsFrame
    float4 uTintColor;    // rgb = tint, w = glowMul
};
Texture2D g_fractalTex  : register(t0); // pl0300_fractal: noise lives strictly in v in [0.02, 0.46]!
Texture2D g_causticsTex : register(t1); // water_caustics: 8x4 flipbook in .a channel!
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

float2 SampleFractalTopHalf(float2 uv) {
    // Strictly wrap inside top half [0.02, 0.46] where actual Capcom noise resides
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
        // Mode 0: Boss pl0300 Cylindrical Flame Barrier Wall (u = circumference, v = height 0..H)
        float R = uOriginRadius.w;
        float H = uParams0.x;
        float sway = sin(ang * 7.0f + t * 3.8f) * cos(ang * 13.0f - t * 2.4f) * (0.45f * v);
        wp = uOriginRadius.xyz + float3(ca * (R + sway), v * H, sa * (R + sway));
        wn = normalize(float3(-ca, 0.0f, -sa));
    } else if (mode < 1.5f) {
        // Mode 1: 3D Radial Aurora Light-Cascade Shock Dome (v = elevation 0..0.49*pi)
        float R = uOriginRadius.w;
        float elev = v * 1.52f;
        float rHoriz = cos(elev) * R;
        float yUp    = sin(elev) * R * uParams0.x;
        wp = uOriginRadius.xyz + float3(ca * rHoriz, yUp, sa * rHoriz);
        wn = normalize(float3(ca * cos(elev), sin(elev), sa * cos(elev)));
    } else if (mode < 2.5f) {
        // Mode 2: Erupting 3D Jagged Ice-Wave Ring (F004-F008)
        float rIn  = uParams1.z;
        float rOut = uOriginRadius.w;
        float rad  = lerp(rIn, rOut, v);
        // Multi-harmonic jagged crystal wave crest peaking around v=0.55..0.80
        float waveEnv = sin(saturate((v - 0.08f) / 0.92f) * 3.1415926f);
        float jagged  = abs(sin(ang * 11.0f + t * 2.5f)) * 0.65f
                      + abs(cos(ang * 23.0f - t * 4.2f)) * 0.35f;
        float spikeY  = pow(jagged, 1.35f) * waveEnv * uParams0.x;
        wp = uOriginRadius.xyz + float3(ca * rad, spikeY, sa * rad);
        wn = normalize(float3(ca * 0.35f, 1.0f, sa * 0.35f));
    } else {
        // Mode 3: Ground Caustics Energy Vortex Disc
        float rad = lerp(0.4f, uOriginRadius.w, v);
        wp = uOriginRadius.xyz + float3(ca * rad, 0.06f, sa * rad);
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
    float fres = pow(saturate(1.0f - abs(dot(N, V))), 1.65f);

    if (mode < 0.5f) {
        // Mode 0: Burning Boss pl0300 Flame Barrier Wall
        // Dual scrolling upward fractal flame turbulence + caustics veins
        float2 fA = SampleFractalTopHalf(float2(u * 6.0f + t * 0.05f, v * 1.4f - t * 0.72f));
        float2 fB = SampleFractalTopHalf(float2(u * 11.0f - t * 0.08f, v * 2.2f - t * 1.18f));
        float caus = SampleCausticsFlipbook(float2(u * 8.0f, v * 1.6f - t * 0.55f), uParams1.w);
        float turb = saturate(fA.r * 0.45f + fB.g * 0.40f + caus * 0.55f);

        // Irregular licking flame silhouette at the top (NO flat cylinder rim!)
        float flameHeight = 0.32f + 0.66f * turb;
        float topCut      = 1.0f - smoothstep(flameHeight - 0.18f, flameHeight + 0.08f, v);
        float baseFire    = exp(-v * 6.5f); // Intense electric ice-white base fire belt (F070/F100!)
        float midSmoke    = smoothstep(0.02f, 0.20f, v) * topCut * (0.28f + 0.82f * turb);

        float3 deepCobalt = MaybeLin(float3(0.05f, 0.24f, 0.92f));
        float3 elecCyan   = MaybeLin(float3(0.18f, 0.80f, 1.00f));
        float3 hotWhite   = MaybeLin(float3(0.86f, 0.98f, 1.00f));

        float3 col = lerp(deepCobalt, elecCyan, saturate(turb * 1.15f + baseFire * 0.6f));
        col = lerp(col, hotWhite, saturate(baseFire * 0.88f + pow(caus, 1.6f) * 0.55f));
        col *= MaybeLin(uTintColor.rgb) * uTintColor.w;

        float a = saturate((baseFire * 0.92f + midSmoke * 0.78f) * uParams0.y);
        return float4(col * a, a);
    } else if (mode < 1.5f) {
        // Mode 1: Sweeping 3D Radial Aurora Light-Cascade Shock Dome (F010-F026!)
        // High-density radial rays streaming outward from center + cyan/violet prismatic wings
        float ray1 = pow(abs(sin(u * 36.0f * 3.1415926f + t * 2.0f)), 2.8f);
        float ray2 = pow(abs(cos(u * 61.0f * 3.1415926f - t * 3.4f)), 3.2f);
        float2 fA  = SampleFractalTopHalf(float2(u * 9.0f, v * 2.6f - t * 2.2f));
        float streak = saturate((ray1 * 0.58f + ray2 * 0.42f) * (0.55f + 0.90f * fA.r));

        float3 coreWhite  = MaybeLin(float3(0.92f, 0.99f, 1.00f));
        float3 brightCyan = MaybeLin(float3(0.24f, 0.92f, 1.00f));
        float3 prismPink  = MaybeLin(float3(0.72f, 0.36f, 1.00f));

        // Inner blast = blinding ice-white/cyan; outer upper aurora streaks = violet-pink prism tint (exact F012-F026!)
        float3 col = lerp(brightCyan, prismPink, saturate((v - 0.32f) * 1.35f + fA.g * 0.35f));
        col = lerp(col, coreWhite, saturate(streak * 0.78f + (1.0f - v) * 0.55f));
        col *= uTintColor.w;

        float bandMask = smoothstep(0.0f, 0.14f, v) * (1.0f - smoothstep(0.68f, 0.98f, v));
        float a = saturate((0.28f + 0.92f * streak + 0.35f * fres) * bandMask * uParams0.y);
        return float4(col * a, a);
    } else if (mode < 2.5f) {
        // Mode 2: 3D Ground-Erupting Jagged Ice-Wave Ring (F004-F008)
        float caus = SampleCausticsFlipbook(float2(u * 10.0f, v * 2.2f - t * 0.9f), uParams1.w);
        float2 fA  = SampleFractalTopHalf(float2(u * 7.0f, v * 1.5f - t * 0.6f));
        float crest = smoothstep(0.20f, 0.85f, v) * (1.0f - smoothstep(0.84f, 1.0f, v));
        float ridge = saturate(caus * 1.35f + fA.r * 0.45f);

        float3 deepIce  = MaybeLin(float3(0.06f, 0.32f, 0.88f));
        float3 iceCyan  = MaybeLin(float3(0.35f, 0.90f, 1.00f));
        float3 whiteTip = MaybeLin(float3(0.95f, 0.99f, 1.00f));
        float3 col = lerp(deepIce, iceCyan, saturate(ridge * 0.95f));
        col = lerp(col, whiteTip, saturate(pow(ridge, 2.2f) * 0.92f));
        col *= uTintColor.w;

        float a = saturate(crest * (0.35f + 0.85f * ridge) * uParams0.y);
        return float4(col * a, a);
    } else {
        // Mode 3: Ground Caustics Crack Vortex Disc (8x4 Flipbook .a channel, zero square edge!)
        float2 p = float2(cos(u * 6.2831853f), sin(u * 6.2831853f)) * v;
        // Inward pulling radial UV flow
        float causA = SampleCausticsFlipbook(float2(u * 7.0f + t * 0.06f, v * 3.2f + t * 0.75f), uParams1.w);
        float causB = SampleCausticsFlipbook(p * 3.8f + float2(t * 0.14f, -t * 0.11f), uParams1.w + 9.0f);
        float veins = saturate(pow(max(causA, causB * 0.85f), 1.15f) * 1.45f);

        float edgeFade = smoothstep(0.0f, 0.12f, v) * (1.0f - smoothstep(0.74f, 1.0f, v));
        float rimRing  = exp(-pow((v - 0.92f) * 14.0f, 2.0f)) * 0.75f;

        float3 col = lerp(MaybeLin(float3(0.10f, 0.46f, 0.98f)), MaybeLin(float3(0.84f, 0.97f, 1.00f)), saturate(veins * 0.85f + rimRing));
        col *= uTintColor.w;
        float a = saturate((veins * 0.72f + rimRing * 0.85f) * edgeFade * uParams0.y);
        return float4(col * a, a);
    }
}
)";

// =========================================================================
// Shader 2: True-3D Spatial Slash Ribbons, Curved 3D Arcs, Dark Tear Planes & 3D Flipbook Sparks
// =========================================================================
const char* const kShaderJceRibbonSrc = R"(
cbuffer JceRibbonCB : register(b0) {
    row_major float4x4 uViewProj;
    float4 uModeParams; // x = mode (0=3D slash beam, 1=3D dark shadow plane, 2=3D ALPG tex, 3=3D crystal), y = rtvIsSrgb, z = aux, w = timeSec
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
        // Mode 0: True-3D Spatial Slash Beam Ribbon (uv.x = along length 0..1, uv.y = across width 0..1)
        float dCross = abs(i.uv.y - 0.5f) * 2.0f; // 0 at center, 1 at edge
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
        // Mode 2: True-3D Capcom _ALPG Texture (Ring / Crescent / Smoke / Electrical Flipbook in .a!)
        float4 s = g_tex.Sample(g_samp, i.uv);
        float aRaw = s.a;
        if (uModeParams.z > 0.5f) {
            // High-sharpness electric arc mode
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
    } else {
        // Mode 3: True-3D Faceted Micro-Crystal Snowflakes (crystal_0000 / 0001)
        float4 s = g_tex.Sample(g_samp, i.uv);
        float spec = max(s.r, max(s.g, s.b));
        float3 rgb = lerp(cLin, float3(1.0f, 1.0f, 1.0f), saturate(spec * 0.78f)) * (1.75f + 1.35f * spec);
        float a    = saturate(pow(saturate(s.a), 0.82f) * i.col.a);
        return float4(rgb, a);
    }
}
)";

// =========================================================================
// Shader 3: True-3D Thick-Bevel Reflective & Refractive Dark Steel-Blue Mirror Shards
//           (Matches DMC5 Clip 3 F313/F316/F320/F334 & Clip 4 F276/F315/F320!)
// =========================================================================
const char* const kShaderJceMirrorSrc = R"(
cbuffer JceMirrorCB : register(b0) {
    row_major float4x4 uWorld;
    row_major float4x4 uViewProj;
    float4 uCamPosAlpha;  // xyz = camPos, w = alpha
    float4 uTintParams;   // rgb = dark steel-blue mirror body tint, w = refractStr
    float4 uScreenParams; // x = 1/W, y = 1/H, z = W/H, w = rtvIsSrgb
    float4 uFxParams;     // x = mode (0=phase4 frozen spatial plane, 1=phase5 flying giant mirror), y = ghostStr, z = hasDepth, w = hasNrm
};
Texture2D g_sceneTex : register(t0);
Texture2D g_nrmTex   : register(t1);
Texture2D g_albTex   : register(t2);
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

float4 PS_JceMirror(PS_IN i) : SV_TARGET {
    float3 N = normalize(i.wnrm);
    float3 V = normalize(uCamPosAlpha.xyz - i.wpos);
    if (dot(N, V) < 0.0f) N = -N;

    // Subtle micro-bevel normal perturbation from Capcom glass_debris_nrm
    if (uFxParams.w > 0.5f) {
        float3 mn = g_nrmTex.Sample(g_sampWrap, i.uv * 1.8f).xyz * 2.0f - 1.0f;
        N = normalize(N + mn * 0.14f);
    }

    float ndv  = saturate(dot(N, V));
    float fres = pow(1.0f - ndv, 2.4f);

    float2 suv = i.pos.xy * uScreenParams.xy;
    float2 nOff = float2(N.x + N.z * 0.55f, -N.y * 0.85f) * uTintParams.w;
    nOff.x /= max(0.5f, uScreenParams.z);

    // Primary strong spatial refraction + double-image ghost offset (F310/F316 signature!)
    float2 uvMain  = clamp(suv - nOff, float2(0.002f, 0.002f), float2(0.998f, 0.998f));
    float2 uvGhost = clamp(suv + nOff * 0.65f, float2(0.002f, 0.002f), float2(0.998f, 0.998f));
    float3 refrMain  = g_sceneTex.SampleLevel(g_sampClamp, uvMain, 0.0f).rgb;
    float3 refrGhost = g_sceneTex.SampleLevel(g_sampClamp, uvGhost, 0.0f).rgb;
    float3 refr = lerp(refrMain, (refrMain + refrGhost) * 0.55f, uFxParams.y);

    // Dual directional specular lights producing sweeping razor silver-white mirror glints as shards tumble!
    float3 L1 = normalize(float3(0.42f, 0.78f, 0.45f));
    float3 L2 = normalize(float3(-0.65f, 0.48f, -0.58f));
    float3 H1 = normalize(L1 + V);
    float3 H2 = normalize(L2 + V);
    float specBand = pow(saturate(dot(N, H1)), 28.0f) * 1.95f + pow(saturate(dot(N, H2)), 42.0f) * 1.15f;

    // Sharp beveled edge detection via UV border (0..1 on prism faces, >1 on thick bevel side faces!)
    float isBevel = step(1.05f, i.uv.x);
    float borderX = min(frac(i.uv.x), 1.0f - frac(i.uv.x));
    float borderY = min(frac(i.uv.y), 1.0f - frac(i.uv.y));
    float edgeLine = (1.0f - smoothstep(0.008f, 0.032f, min(borderX, borderY))) * (1.0f - isBevel);

    float albMod = 0.86f + 0.28f * g_albTex.Sample(g_sampWrap, frac(i.uv)).r;
    float3 bodyTint = MaybeLinM(uTintParams.rgb);

    if (uFxParams.x < 0.5f) {
        // Phase 4: Suspended giant translucent 3D spatial prism panes (subtle dark steel-indigo plane shift + razor edge glint)
        float3 col = refr * lerp(bodyTint * 1.35f, float3(1.0f, 1.0f, 1.0f), 0.48f) * albMod;
        col += MaybeLinM(float3(0.68f, 0.86f, 1.00f)) * (fres * 0.42f + edgeLine * 0.55f + specBand * 0.45f);
        float a = saturate((0.34f + 0.36f * fres + edgeLine * 0.25f) * uCamPosAlpha.w);
        return float4(col, a);
    } else {
        // Phase 5: Flying Giant Dark Steel-Blue / Indigo-Violet Reflective Mirror Shards (F313/F316/F320/F334!)
        // Dark one-way obsidian-steel mirror body that casts real visual occlusion weight + blinding silver reflection streaks!
        float3 darkMirror = bodyTint * lerp(0.42f, 0.85f, fres) * albMod;
        float3 col = lerp(darkMirror, refr * bodyTint * 1.25f, lerp(0.38f, 0.14f, fres));
        // Thick cut bevel faces catch crisp cold cyan-silver light (exact F320 right giant prism block!)
        col += MaybeLinM(float3(0.74f, 0.88f, 1.00f)) * (isBevel * (0.45f + 0.65f * fres));
        col += MaybeLinM(float3(0.85f, 0.94f, 1.00f)) * (edgeLine * 0.72f);
        col += MaybeLinM(float3(0.94f, 0.98f, 1.00f)) * (specBand * 1.35f);
        float a = saturate(lerp(0.76f, 0.95f, saturate(fres + isBevel * 0.4f + specBand * 0.3f)) * uCamPosAlpha.w);
        return float4(col, a);
    }
}
)";

// =========================================================================
// Shader 4: Fullscreen Optical Post-Process
//   - Phase 1: Radial aurora dispersion pulse + cool pressure vignette
//   - Phase 2: Fractal turbulent RGB oil-film dispersion cloud + dual laser bars + midnight void
//   - Phase 3: Deep midnight indigo void (ready for True-3D spatial slashes on top!)
//   - Phase 4: Large-scale 7-cut BSP spatial mirror planes + 3D camera parallax + double/triple ghosting (ZERO Voronoi grid!)
//   - Phase 5: Noto sheath-click starburst -> instant release to natural world (3D mirror shards carry the shatter!)
// =========================================================================
const char* const kShaderJcePostSrc = R"(
cbuffer JcePostCB : register(b0) {
    float4 uPhaseParams;  // x = phase (1..6), y = phaseT, z = phaseElSec, w = totalElSec
    float4 uScreenParams; // x = 1/W, y = 1/H, z = W/H, w = rtvIsSrgb
    float4 uFxParams;     // x = flashAlpha, y = clickFlash, z = seedF, w = unused
    float4 uCamBasis;     // x = camFwd.x, y = camFwd.z, z = camRight.x, w = camRight.z
};
Texture2D g_sceneTex   : register(t0);
Texture2D g_fractalTex : register(t1);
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

// Large-scale 7-cut BSP spatial plane partition (produces 9..14 huge acute irregular mirror planes, NOT small Voronoi cells!)
void EvalSpatialBspPlanes(float2 uv, float aspect, float seed, out float regionId, out float minCutDist, out float2 planeNormal2D) {
    float2 p = float2((uv.x - 0.5f) * aspect, uv.y - 0.5f);
    float idAcc = 0.0f;
    float minD  = 10.0f;
    float2 bestN = float2(0.0f, 1.0f);

    [unroll]
    for (int k = 0; k < 7; ++k) {
        float fk = float(k);
        float ang = Hash11(seed * 0.013f + fk * 17.31f) * 3.1415926f;
        // Favor bold diagonal acute cuts like Vergil's spatial slashes!
        float2 n = float2(cos(ang), sin(ang));
        float off = (Hash11(seed * 0.029f + fk * 41.17f) - 0.5f) * 0.92f;
        float d = dot(p, n) - off;
        if (d > 0.0f) {
            idAcc += exp2(fk);
        }
        float ad = abs(d);
        if (ad < minD) {
            minD = ad;
            bestN = n;
        }
    }
    regionId = idAcc;
    minCutDist = minD;
    planeNormal2D = bestN;
}

float4 PS_JcePost(VS_OUT i) : SV_TARGET {
    float phase  = uPhaseParams.x;
    float phaseT = uPhaseParams.y;
    float pEl    = uPhaseParams.z;
    float tAll   = uPhaseParams.w;
    float aspect = uScreenParams.z;
    float seed   = uFxParams.z;
    float2 uv    = i.uv;
    float2 fromC = uv - float2(0.5f, 0.5f);
    float  rDist = length(float2(fromC.x * aspect, fromC.y));
    float2 rDir  = (rDist > 1e-4f) ? normalize(fromC) : float2(1.0f, 0.0f);

    float3 col = SampleScene(uv);

    if (phase < 1.5f) {
        // Phase 1: Initial radial aurora cascade flash/dispersion (0.08..0.48s) -> cool blue domain vignette
        float burstEnv = sin(saturate((pEl - 0.05f) / 0.48f) * 3.1415926f);
        float ca = (0.0025f + 0.011f * burstEnv) * smoothstep(0.14f, 0.85f, rDist);
        col.r = SampleScene(uv + rDir * ca).r;
        col.b = SampleScene(uv - rDir * ca).b;

        float vig = smoothstep(0.32f, 0.96f, rDist) * (0.28f + 0.34f * phaseT);
        col = lerp(col, col * MaybeLinP(float3(0.64f, 0.86f, 1.15f)), vig * 0.65f);
        col += MaybeLinP(float3(0.28f, 0.84f, 1.00f)) * (burstEnv * 0.16f + uFxParams.x * 0.22f);
    } else if (phase < 2.5f) {
        // Phase 2: Fractal turbulent RGB oil-film dispersion cloud (exact F114/F118!) + dual laser bars + midnight void
        float waveEnv = sin(saturate(phaseT * 1.42f) * 3.1415926f);
        float2 fA = SampleFracTop(uv * 2.2f + float2(pEl * 0.65f, -pEl * 0.45f));
        float2 fB = SampleFracTop(uv * 4.1f - float2(pEl * 0.85f, pEl * 0.55f));
        float2 turbVec = (fA + fB - 1.0f) * (0.042f * waveEnv);

        float2 uvR = uv + turbVec * float2(1.45f, 0.85f) + rDir * (0.014f * waveEnv);
        float2 uvG = uv + turbVec * float2(-0.45f, 1.25f);
        float2 uvB = uv - turbVec * float2(1.35f, 0.95f) - rDir * (0.016f * waveEnv);
        col = float3(SampleScene(uvR).r, SampleScene(uvG).g, SampleScene(uvB).b);

        // Iridescent oil-film sheen (green / indigo / magenta wisps) where fractal turbulence peaks
        float oilMask = saturate((fA.r * fB.g) * 2.6f) * waveEnv;
        float3 oilTint = MaybeLinP(float3(0.45f + 0.55f * sin(fA.r * 9.0f),
                                          0.45f + 0.55f * sin(fA.r * 9.0f + 2.1f),
                                          0.55f + 0.45f * sin(fA.r * 9.0f + 4.2f)));
        col += oilTint * (oilMask * 0.34f);

        // Drop smoothly into deep midnight indigo void (F134/F146)
        float darkAmt = smoothstep(0.22f, 0.92f, phaseT);
        float lum = dot(col, float3(0.299f, 0.587f, 0.114f));
        float3 voidCol = lerp(col, float3(lum * 0.30f, lum * 0.48f, lum * 1.08f), 0.72f) * (1.0f - 0.72f * darkAmt);
        col = lerp(col, voidCol, darkAmt);

        // Dual full-width anamorphic cyan-white laser bars (exact F114/F118)
        float bar1 = exp(-abs(uv.y - 0.56f) * 64.0f) * waveEnv;
        float bar2 = exp(-abs(uv.y - 0.72f) * 78.0f) * waveEnv * 0.80f;
        col += MaybeLinP(float3(0.65f, 0.95f, 1.00f)) * ((bar1 + bar2) * 1.15f);
        col += MaybeLinP(float3(0.84f, 0.97f, 1.00f)) * (uFxParams.x * 0.26f);
    } else if (phase < 3.5f) {
        // Phase 3: Deep midnight void backdrop (true-3D spatial slashes render right on top in the next sub-pass!)
        float lum = dot(col, float3(0.299f, 0.587f, 0.114f));
        float lift = smoothstep(0.80f, 1.0f, phaseT) * 0.45f;
        float3 voidCol = lerp(col, float3(lum * 0.30f, lum * 0.46f, lum * 1.02f), 0.74f) * (0.28f + lift);
        // Subtle radial focus vignette
        col = voidCol * lerp(1.06f, 0.72f, smoothstep(0.30f, 0.95f, rDist));
    } else if (phase < 4.5f) {
        // Phase 4: Large-Scale 7-Cut BSP 3D Spatial Mirror Planes + Camera Parallax + Double/Triple Ghosting (F276/F296/F310!)
        float regId, cutDist;
        float2 cutN;
        EvalSpatialBspPlanes(uv, aspect, seed, regId, cutDist, cutN);

        float h1 = Hash11(regId * 0.371f + seed * 0.011f);
        float h2 = Hash11(regId * 0.719f + seed * 0.023f);
        float h3 = Hash11(regId * 0.913f + seed * 0.037f);

        // 3D camera-orientation parallax so turning the camera shifts each fractured spatial slab realistically!
        float2 camParallax = float2(uCamBasis.x * (h1 - 0.5f) + uCamBasis.z * (h2 - 0.5f),
                                    uCamBasis.y * (h2 - 0.5f) - uCamBasis.w * (h1 - 0.5f)) * 0.024f;
        float2 slabShiftPx = (float2(h1, h2) - 0.5f) * 86.0f; // clean +/-43 px hard-edge spatial offset
        float2 refrUv = uv + slabShiftPx * uScreenParams.xy + camParallax;

        float3 refrCol;
        refrCol.r = SampleScene(refrUv + float2(0.0018f, 0.0f)).r;
        refrCol.g = SampleScene(refrUv).g;
        refrCol.b = SampleScene(refrUv - float2(0.0018f, 0.0f)).b;

        // Signature DMC5 F276/F310 double/triple translucent ghost reflection on primary slabs
        if (h3 > 0.42f) {
            float2 ghostOff = cutN * ((h1 > 0.5f ? 1.0f : -1.0f) * 34.0f) * uScreenParams.xy;
            float3 ghostCol = SampleScene(refrUv + ghostOff);
            refrCol = lerp(refrCol, (refrCol + ghostCol) * 0.62f, 0.44f);
        }

        // Subtle cool steel-blue vs indigo-violet slab shading difference + ultra-thin 1px specular fracture edge (NO thick grid!)
        float3 slabTint = lerp(MaybeLinP(float3(0.76f, 0.86f, 1.02f)),
                               MaybeLinP(float3(0.88f, 0.80f, 1.06f)), h1);
        float shadeMod = lerp(0.80f, 1.04f, h2);
        col = refrCol * slabTint * shadeMod;

        // Upper cool-blue nebula stasis mist (F276/F296 sky tone)
        float2 fNeb = SampleFracTop(uv * 1.4f + float2(tAll * 0.015f, 0.0f));
        float mistMask = (1.0f - smoothstep(0.15f, 0.78f, uv.y)) * (0.12f + 0.16f * fNeb.r);
        col = lerp(col, MaybeLinP(float3(0.28f, 0.48f, 0.74f)), mistMask * 0.45f);

        // Razor 1-pixel specular fracture seam along BSP plane cuts
        float razorSeam = 1.0f - smoothstep(0.0005f, 0.0028f, cutDist);
        col += MaybeLinP(float3(0.76f, 0.92f, 1.00f)) * (razorSeam * 0.42f);
    } else if (phase < 5.5f) {
        // Phase 5: 0..0.060s critical tremble + Noto starburst -> 0.060s+ RELEASE to real world (3D mirror shards fly in next pass!)
        if (pEl < 0.060f) {
            float regId, cutDist;
            float2 cutN;
            EvalSpatialBspPlanes(uv, aspect, seed, regId, cutDist, cutN);
            float h1 = Hash11(regId * 0.371f + seed * 0.011f);
            float h2 = Hash11(regId * 0.719f + seed * 0.023f);
            float jitter = sin(pEl * 340.0f) * 14.0f;
            float2 refrUv = uv + ((float2(h1, h2) - 0.5f) * 96.0f + cutN * jitter) * uScreenParams.xy;
            // Triple-image split right at the click frame (exact F310!)
            float3 c0 = SampleScene(refrUv);
            float3 c1 = SampleScene(refrUv + float2(28.0f, 0.0f) * uScreenParams.xy);
            float3 c2 = SampleScene(refrUv - float2(28.0f, 0.0f) * uScreenParams.xy);
            col = (c0 * 0.56f + c1 * 0.26f + c2 * 0.26f) * MaybeLinP(float3(0.84f, 0.92f, 1.06f));
            float razorSeam = 1.0f - smoothstep(0.0008f, 0.0040f, cutDist);
            col += MaybeLinP(float3(0.90f, 0.98f, 1.00f)) * (razorSeam * 0.85f);
        } else {
            // Instant shatter release shockwave chromatic aberration fading cleanly to natural world lighting!
            float shockT = saturate((pEl - 0.060f) / 0.22f);
            float ca = (1.0f - shockT) * 0.012f * smoothstep(0.10f, 0.90f, rDist);
            col.r = SampleScene(uv + rDir * ca).r;
            col.b = SampleScene(uv - rDir * ca).b;
            float coolFade = 1.0f - saturate((pEl - 0.060f) / 0.32f);
            col = lerp(col, col * MaybeLinP(float3(0.88f, 0.94f, 1.04f)), coolFade * 0.45f);
        }

        // Crisp Noto sheath-click starburst + full-width horizontal cyan laser flare (exact F308-F310!)
        float cf = uFxParams.y;
        if (cf > 0.01f) {
            float2 hiltUv = float2(0.42f, 0.58f);
            float2 dH = uv - hiltUv;
            float hBar = exp(-abs(dH.y) * 115.0f) * exp(-abs(dH.x) * 1.4f);
            float vBar = exp(-abs(dH.x * aspect) * 75.0f) * exp(-abs(dH.y) * 10.0f);
            float core = exp(-length(float2(dH.x * aspect, dH.y)) * 22.0f);
            col += MaybeLinP(float3(0.75f, 0.96f, 1.00f)) * ((hBar * 1.45f + vBar * 0.95f + core * 1.85f) * cf);
        }
        col += MaybeLinP(float3(0.80f, 0.95f, 1.00f)) * (uFxParams.x * 0.20f);
    } else {
        float fade = 1.0f - phaseT;
        col = lerp(col, col * MaybeLinP(float3(0.95f, 0.98f, 1.02f)), fade * 0.22f);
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
inline Vec3 VCross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline Vec3 VNorm(const Vec3& a, const Vec3& fb = {0.0f, 1.0f, 0.0f}) {
    float l = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
    return (l > 1e-5f) ? Vec3{a.x / l, a.y / l, a.z / l} : fb;
}

// Build an extruded 3D prism glass shard (front face + back face + thick beveled side walls!)
bool BuildExtrudedPrismMesh(ID3D11Device* dev, const std::vector<std::pair<float, float>>& poly2D,
                            float halfThick, PrismMeshGpu& outMesh) {
    const size_t n = poly2D.size();
    if (n < 3) return false;

    std::vector<MeshVertex3D> verts;
    std::vector<uint16_t> idx;

    // Normalize UVs into [0, 1] across the front/back face
    float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
    for (const auto& pt : poly2D) {
        minX = std::min(minX, pt.first);
        maxX = std::max(maxX, pt.first);
        minY = std::min(minY, pt.second);
        maxY = std::max(maxY, pt.second);
    }
    float invW = 1.0f / std::max(1e-4f, maxX - minX);
    float invH = 1.0f / std::max(1e-4f, maxY - minY);

    // Front face (+Z)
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

    // Back face (-Z)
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

    // Thick beveled side edges (u > 1.1 signals bevel face to PS_JceMirror!)
    for (size_t i = 0; i < n; ++i) {
        size_t j = (i + 1) % n;
        float x0 = poly2D[i].first, y0 = poly2D[i].second;
        float x1 = poly2D[j].first, y1 = poly2D[j].second;
        float ex = x1 - x0, ey = y1 - y0;
        float el = std::max(1e-4f, std::hypot(ex, ey));
        float nx = ey / el, ny = -ex / el;

        uint16_t b = static_cast<uint16_t>(verts.size());
        verts.push_back({x0, y0,  halfThick, nx, ny, 0.15f, 1.25f, 0.0f});
        verts.push_back({x1, y1,  halfThick, nx, ny, 0.15f, 1.75f, 0.0f});
        verts.push_back({x1, y1, -halfThick, nx, ny, -0.15f, 1.75f, 1.0f});
        verts.push_back({x0, y0, -halfThick, nx, ny, -0.15f, 1.25f, 1.0f});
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
}

void DrawDomainPass(const SharedResources& r, const RenderFrameSnapshot& snap,
                    int mode, const Vec3& origin, float radius, float innerRadius,
                    float heightOrAmp, float alpha,
                    float tr, float tg, float tb, float glowMul, bool additive) {
    if (!g_vsDomain || !g_psDomain || !g_cbDomain || !r.vbPipe || !r.ibPipe || r.pipeIdxCnt == 0) return;
    if (alpha <= 0.004f) return;

    ID3D11ShaderResourceView* fracSrv = r.srvFractal ? r.srvFractal : r.srvCaustics;
    ID3D11ShaderResourceView* causSrv = r.srvCaustics ? r.srvCaustics : fracSrv;
    if (!fracSrv || !causSrv) return;
    ID3D11ShaderResourceView* srvs[2] = {fracSrv, causSrv};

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
    cb.params1[3]         = std::floor(snap.jce.totalElSec * 22.0f);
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
    r.ctx->PSSetShaderResources(0, 2, srvs);
    r.ctx->PSSetSamplers(0, 1, &r.sampWrap);
    r.ctx->OMSetBlendState(additive ? r.blendAdd : r.blendAlpha, zeroBF, 0xFFFFFFFF);
    r.ctx->OMSetDepthStencilState(r.dss3DReadOnly, 0);
    r.ctx->RSSetState(r.rsNoCull);
    r.ctx->DrawIndexed(r.pipeIdxCnt, 0, 0);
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
    const float atkR = std::max(8.0f, jce.attackRadius);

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

    // 2. 8 Giant 3D Curved Crescent Spatial Arcs (exact F144/F156 sweeping curved blades in 3D sky!)
    for (int i = 0; i < 8; ++i) {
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
                                    0.32f * taper * env, 0.32f * taper * env, uPrev, u,
                                    violet ? 0.68f : 0.25f, violet ? 0.42f : 0.85f, 1.0f, 0.78f * env);
                Push3DRibbonSegment(razorCores, prevPt, pt, snap.camPos,
                                    0.075f * taper * env, 0.075f * taper * env, uPrev, u,
                                    0.98f, 0.99f, 1.0f, 0.98f * env);
            }
            prevPt = pt;
        }
    }

    // 3. 56 True-3D Long Perspective Spatial Laser Slashes (exact F156/F168 crossing the entire 3D arena!)
    for (int i = 0; i < 56; ++i) {
        float spT = Hash01(seed + 307u, static_cast<uint32_t>(i)) * 0.72f;
        float life = 0.16f + 0.20f * Hash01(seed + 317u, static_cast<uint32_t>(i));
        float age = (t - spT) / life;
        if (age < 0.0f || age > 1.0f) continue;

        float env = std::sin(age * kPi);
        float headU = std::min(1.0f, age * 4.2f);
        float tailU = std::max(0.0f, (age - 0.45f) * 1.82f);
        if (headU <= tailU + 0.01f) continue;

        // Place midpoint anywhere inside the 3D attack cylinder around the player (2.0m .. 14.5m)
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

        bool isWideBlueBand = (i % 3 == 0); // F168 signature wide cobalt-violet perspective bands!
        bool isJaggedCrack  = (i % 3 == 1); // F146/F154/F156 3D jagged lightning tear cracks!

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
                                    0.18f * env, 0.18f * env, uPrev, u,
                                    0.26f, 0.72f, 1.0f, 0.72f * env);
                Push3DRibbonSegment(razorCores, prev, pt, snap.camPos,
                                    0.055f * env, 0.055f * env, uPrev, u,
                                    0.98f, 0.99f, 1.0f, 1.0f * env);
                prev = pt;
            }
        } else {
            // Backing dark indigo tear + wide perspective blue-violet outer ribbon + blinding razor white core
            Push3DRibbonSegment(darkPlanes, p0, p1, snap.camPos,
                                (isWideBlueBand ? 0.62f : 0.28f) * env,
                                (isWideBlueBand ? 0.62f : 0.28f) * env,
                                0.0f, 1.0f, 0.03f, 0.06f, 0.22f, 0.65f * env);
            Push3DRibbonSegment(wideHalos, p0, p1, snap.camPos,
                                (isWideBlueBand ? 0.48f : 0.20f) * env,
                                (isWideBlueBand ? 0.48f : 0.20f) * env,
                                0.0f, 1.0f,
                                isWideBlueBand ? 0.28f : 0.36f,
                                isWideBlueBand ? 0.44f : 0.80f,
                                1.0f, (isWideBlueBand ? 0.84f : 0.72f) * env);
            Push3DRibbonSegment(razorCores, p0, p1, snap.camPos,
                                0.055f * env, 0.055f * env,
                                0.0f, 1.0f, 0.98f, 0.99f, 1.0f, 1.0f * env);
        }
    }

    // 4. Late-Storm (t > 0.45) 120 True-3D Streaking Short Silver Slash Needles (exact F182/F184/F200!)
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
                                0.095f * env, 0.025f * env, 0.0f, 1.0f,
                                0.42f, 0.78f, 1.0f, 0.68f * env);
            Push3DRibbonSegment(razorCores, p0, p1, snap.camPos,
                                0.032f * env, 0.010f * env, 0.0f, 1.0f,
                                0.98f, 0.99f, 1.0f, 0.96f * env);
        }
    }

    // 5. Ground crackling 3D electric arcs during late landing skid (F200-F212)
    if (r.srvElec0001 && t > 0.65f) {
        float eEnv = std::sin(((t - 0.65f) / 0.35f) * kPi);
        int baseFrame = static_cast<int>(el * 28.0f);
        for (int i = 0; i < 12; ++i) {
            int f = (baseFrame + i * 5) & 63;
            float u0 = (f % 8) * 0.125f, v0 = (f / 8) * 0.125f;
            float ang = Hash01(seed + 971u, i) * 6.283185f;
            float dist = 1.4f + Hash01(seed + 983u, i) * 6.5f;
            Vec3 c = {orig.x + std::cos(ang) * dist, orig.y + 0.65f, orig.z + std::sin(ang) * dist};
            Vec3 toCam = VNorm(VSub(snap.camPos, c), {0.0f, 0.0f, 1.0f});
            Vec3 right = VNorm(VCross({0.0f, 1.0f, 0.0f}, toCam), {1.0f, 0.0f, 0.0f});
            float sc = 1.1f + Hash01(seed + 997u, i) * 1.4f;
            Push3DPlaneQuad(elecVerts, c, VMul(right, sc), {0.0f, sc * 0.75f, 0.0f},
                            u0, v0, u0 + 0.125f, v0 + 0.125f,
                            0.38f, 0.86f, 1.0f, 0.92f * eEnv);
        }
    }

    // Render all true-3D spatial slashes depth-tested against DL1 world geometry!
    FlushRibbons3D(r, snap.viewProj, darkPlanes, 1, 0.0f, false, true, nullptr, jce.totalElSec);
    FlushRibbons3D(r, snap.viewProj, wideHalos,  0, 0.0f, true,  true, nullptr, jce.totalElSec);
    FlushRibbons3D(r, snap.viewProj, razorCores, 0, 1.0f, true,  true, nullptr, jce.totalElSec);
    if (!elecVerts.empty() && r.srvElec0001) {
        FlushRibbons3D(r, snap.viewProj, elecVerts, 2, 1.0f, true, true, r.srvElec0001, jce.totalElSec);
    }
}

// =========================================================================
// Phase 4 (Suspended 3D Spatial Mirror Panes) & Phase 5 (74 Flying Giant 3D Mirror Shards!)
// =========================================================================
void DrawSingleMirrorShard(const SharedResources& r, const RenderFrameSnapshot& snap,
                           ID3D11Buffer* vb, ID3D11Buffer* ib, UINT idxCnt,
                           const Vec3& pos, const Vec3& scale, float rx, float ry, float rz,
                           float alpha, float refractStr, int mode, float ghostStr,
                           float tr, float tg, float tb) {
    if (!vb || !ib || idxCnt == 0 || alpha <= 0.01f) return;

    float cx = std::cos(rx), sx = std::sin(rx);
    float cy = std::cos(ry), sy = std::sin(ry);
    float cz = std::cos(rz), sz = std::sin(rz);

    // R = Rz * Ry * Rx with non-uniform scale (row-vector convention for mul(float4(i.pos,1), uWorld))
    float r00 = (cy * cz) * scale.x;
    float r01 = (cy * sz) * scale.x;
    float r02 = (-sy)     * scale.x;
    float r10 = (sx * sy * cz - cx * sz) * scale.y;
    float r11 = (sx * sy * sz + cx * cz) * scale.y;
    float r12 = (sx * cy) * scale.y;
    float r20 = (cx * sy * cz + sx * sz) * scale.z;
    float r21 = (cx * sy * sz - sx * cz) * scale.z;
    float r22 = (cx * cy) * scale.z;

    JceMirrorCB cb{};
    cb.worldMtx[0]  = r00;   cb.worldMtx[1]  = r01;   cb.worldMtx[2]  = r02;   cb.worldMtx[3]  = 0.0f;
    cb.worldMtx[4]  = r10;   cb.worldMtx[5]  = r11;   cb.worldMtx[6]  = r12;   cb.worldMtx[7]  = 0.0f;
    cb.worldMtx[8]  = r20;   cb.worldMtx[9]  = r21;   cb.worldMtx[10] = r22;   cb.worldMtx[11] = 0.0f;
    cb.worldMtx[12] = pos.x; cb.worldMtx[13] = pos.y; cb.worldMtx[14] = pos.z; cb.worldMtx[15] = 1.0f;
    std::memcpy(cb.viewProj, snap.viewProj.m, sizeof(cb.viewProj));
    cb.camPosAlpha[0]  = snap.camPos.x; cb.camPosAlpha[1] = snap.camPos.y;
    cb.camPosAlpha[2]  = snap.camPos.z; cb.camPosAlpha[3] = alpha;
    cb.tintParams[0]   = tr; cb.tintParams[1] = tg; cb.tintParams[2] = tb; cb.tintParams[3] = refractStr;
    cb.screenParams[0] = (r.screenW > 1.0f) ? (1.0f / r.screenW) : 0.0f;
    cb.screenParams[1] = (r.screenH > 1.0f) ? (1.0f / r.screenH) : 0.0f;
    cb.screenParams[2] = (r.screenH > 1.0f) ? (r.screenW / r.screenH) : 1.7777f;
    cb.screenParams[3] = r.rtvIsSrgb ? 1.0f : 0.0f;
    cb.fxParams[0]     = static_cast<float>(mode);
    cb.fxParams[1]     = ghostStr;
    cb.fxParams[2]     = r.hasSceneDepth ? 1.0f : 0.0f;
    cb.fxParams[3]     = r.srvGlassNrm ? 1.0f : 0.0f;

    D3D11_MAPPED_SUBRESOURCE mp{};
    if (FAILED(r.ctx->Map(g_cbMirror, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) return;
    std::memcpy(mp.pData, &cb, sizeof(cb));
    r.ctx->Unmap(g_cbMirror, 0);

    UINT st = sizeof(MeshVertex3D), of = 0;
    r.ctx->IASetVertexBuffers(0, 1, &vb, &st, &of);
    r.ctx->IASetIndexBuffer(ib, DXGI_FORMAT_R16_UINT, 0);
    r.ctx->DrawIndexed(idxCnt, 0, 0);
}

void RenderPhase4And5MirrorShards3D(const RenderFrameSnapshot& snap, const SharedResources& r) {
    const auto& jce = snap.jce;
    const bool isP4 = (jce.phase == JcePhase::FreezeSheath);
    const bool isP5Pre  = (jce.phase == JcePhase::ShatterFin && jce.phaseElSec < 0.060f);
    const bool isP5Fly  = (jce.phase == JcePhase::ShatterFin && jce.phaseElSec >= 0.060f);
    if (!isP4 && !isP5Pre && !isP5Fly) return;
    if (!g_vsMirror || !g_psMirror || !g_cbMirror || !r.sceneCopySRV) return;

    ID3D11ShaderResourceView* nrmSrv = r.srvGlassNrm ? r.srvGlassNrm : r.sceneCopySRV;
    ID3D11ShaderResourceView* albSrv = r.srvDebrisAlb ? r.srvDebrisAlb : r.sceneCopySRV;
    ID3D11ShaderResourceView* srvs[3] = {r.sceneCopySRV, nrmSrv, albSrv};
    ID3D11SamplerState* samps[2]      = {r.sampClamp, r.sampWrap};
    FLOAT zeroBF[4] = {0, 0, 0, 0};

    r.ctx->VSSetShader(g_vsMirror, nullptr, 0);
    r.ctx->PSSetShader(g_psMirror, nullptr, 0);
    r.ctx->IASetInputLayout(r.ilMesh3D);
    r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    r.ctx->VSSetConstantBuffers(0, 1, &g_cbMirror);
    r.ctx->PSSetConstantBuffers(0, 1, &g_cbMirror);
    r.ctx->PSSetShaderResources(0, 3, srvs);
    r.ctx->PSSetSamplers(0, 2, samps);
    r.ctx->OMSetBlendState(r.blendAlpha, zeroBF, 0xFFFFFFFF);
    r.ctx->RSSetState(r.rsNoCull);

    const uint32_t seed = jce.seed ^ 0x3C6EF372u;
    const Vec3 orig = jce.originWorld;
    const Vec3 camF = snap.camFwd;
    const Vec3 camR = snap.camRight;
    const Vec3 camU = VNorm(VCross(camF, camR), {0.0f, 1.0f, 0.0f});

    if (isP4 || isP5Pre) {
        // Phase 4: 18 Giant Frozen 3D Spatial Mirror Panes suspended in the real 3D world around the player!
        // Gives genuine 3D parallax & depth-sliced space illusion (exact F245/F276/F296!)
        r.ctx->OMSetRenderTargets(1, &r.rtv, r.activeDSV);
        r.ctx->OMSetDepthStencilState(r.dss3DReadOnly, 0);

        float fadeIn = isP5Pre ? 1.0f : std::min(1.0f, jce.phaseElSec / 0.25f);
        float tremble = isP5Pre ? std::sin(jce.phaseElSec * 360.0f) * 0.045f : 0.0f;
        for (int i = 0; i < 18; ++i) {
            const auto& pm = g_prismMeshes[i % kNumPrismShapes];
            float az   = (static_cast<float>(i) / 18.0f) * 6.283185f + Hash01(seed + 11u, i) * 0.35f;
            float dist = 2.6f + Hash01(seed + 23u, i) * 8.2f;
            float hy   = 0.8f + Hash01(seed + 37u, i) * 4.2f;
            Vec3 wp = {orig.x + std::cos(az) * dist + tremble, orig.y + hy, orig.z + std::sin(az) * dist};

            float sLen = 1.6f + Hash01(seed + 53u, i) * 2.8f;
            float sWid = 0.7f + Hash01(seed + 67u, i) * 1.4f;
            float rx = (Hash01(seed + 79u, i) - 0.5f) * 1.3f;
            float ry = az + (Hash01(seed + 89u, i) - 0.5f) * 1.4f;
            float rz = (Hash01(seed + 101u, i) - 0.5f) * 2.2f;

            DrawSingleMirrorShard(r, snap, pm.vb, pm.ib, pm.idxCnt,
                                  wp, {sWid, sLen, 1.0f}, rx, ry, rz,
                                  0.78f * fadeIn, isP5Pre ? 0.14f : 0.085f,
                                  0, isP5Pre ? 0.72f : 0.45f,
                                  0.26f, 0.34f, 0.56f);
        }
    } else {
        // Phase 5 (0.060..0.75s): 74 True-3D Tumbling Giant Dark Steel-Blue Reflective Mirror Shards!
        float blastT = std::max(0.0f, std::min(1.0f, (jce.phaseElSec - 0.060f) / 0.69f));
        float alpha  = (1.0f - blastT * blastT * blastT) * 0.96f;

        // Pass A (58 Mid/Far World-Space Shards, depth-tested against buildings/ground!)
        r.ctx->OMSetRenderTargets(1, &r.rtv, r.activeDSV);
        r.ctx->OMSetDepthStencilState(r.dss3DReadOnly, 0);
        for (int i = 0; i < 58; ++i) {
            bool useCapcomDebris = r.debrisReady && (i >= 34);
            ID3D11Buffer* vb = nullptr;
            ID3D11Buffer* ib = nullptr;
            UINT ic = 0;
            if (useCapcomDebris) {
                int di = (i - 34) % 8;
                vb = r.vbDebris[di]; ib = r.ibDebris[di]; ic = r.debrisIdxCnt[di];
            } else {
                const auto& pm = g_prismMeshes[i % kNumPrismShapes];
                vb = pm.vb; ib = pm.ib; ic = pm.idxCnt;
            }

            float az   = Hash01(seed + 211u, i) * 6.283185f;
            float r0   = 1.8f + Hash01(seed + 227u, i) * 7.5f;
            float y0   = 0.6f + Hash01(seed + 241u, i) * 4.8f;
            Vec3 outDir = VNorm({std::cos(az), (Hash01(seed + 257u, i) - 0.32f) * 0.9f, std::sin(az)});
            float spd   = 6.5f + Hash01(seed + 269u, i) * 14.0f;
            Vec3 wp = {
                orig.x + std::cos(az) * r0 + outDir.x * (spd * blastT),
                orig.y + y0 + outDir.y * (spd * blastT) - 4.8f * blastT * blastT,
                orig.z + std::sin(az) * r0 + outDir.z * (spd * blastT)
            };

            float scBase = useCapcomDebris ? (0.45f + 0.65f * Hash01(seed + 281u, i))
                                           : (0.90f + 1.85f * Hash01(seed + 281u, i));
            Vec3 sc = useCapcomDebris ? Vec3{scBase, scBase, scBase}
                                      : Vec3{scBase * 0.45f, scBase * 1.45f, 1.0f};
            float rx = Hash01(seed + 293u, i) * 6.283f + blastT * (4.5f + 7.5f * Hash01(seed + 307u, i));
            float ry = Hash01(seed + 311u, i) * 6.283f + blastT * (3.8f + 6.8f * Hash01(seed + 317u, i));
            float rz = Hash01(seed + 331u, i) * 6.283f + blastT * (5.2f + 8.0f * Hash01(seed + 347u, i));

            DrawSingleMirrorShard(r, snap, vb, ib, ic, wp, sc, rx, ry, rz,
                                  alpha, 0.11f, 1, 0.55f,
                                  0.20f, 0.24f, 0.42f);
        }

        // Pass B (16 Huge Hero Foreground Mirror Monoliths sweeping right past the camera lens! Exact F313/F316/F320/F334!)
        r.ctx->OMSetRenderTargets(1, &r.rtv, nullptr);
        r.ctx->OMSetDepthStencilState(r.dssNoDepth, 0);
        for (int i = 0; i < 16; ++i) {
            const auto& pm = g_prismMeshes[i % kNumPrismShapes];
            float sideAng = (static_cast<float>(i) / 16.0f) * 6.283185f + Hash01(seed + 409u, i) * 0.35f;
            float sx0 = std::cos(sideAng) * (0.45f + 0.85f * Hash01(seed + 421u, i));
            float sy0 = std::sin(sideAng) * (0.35f + 0.65f * Hash01(seed + 433u, i));
            float sz0 = 1.65f + Hash01(seed + 449u, i) * 2.85f;

            // Hero monoliths explode outward & forward right past camera periphery!
            float radialPush = 1.0f + blastT * (2.6f + 2.9f * Hash01(seed + 461u, i));
            float fwdZ = sz0 - blastT * (1.5f + 1.8f * Hash01(seed + 479u, i));
            if (fwdZ < 0.38f) continue;
            float dropY = -blastT * blastT * (0.85f + 1.25f * Hash01(seed + 491u, i));

            Vec3 wp = VAdd(snap.camPos,
                           VAdd(VMul(camF, fwdZ),
                                VAdd(VMul(camR, sx0 * radialPush),
                                     VMul(camU, sy0 * radialPush + dropY))));

            // Towering sharp elongated dark steel-blue mirror monoliths (aspect ratio ~3.5:1 .. 6:1!)
            float hLen = 1.55f + 2.35f * Hash01(seed + 509u, i);
            float hWid = 0.32f + 0.58f * Hash01(seed + 521u, i);
            float rx = (Hash01(seed + 541u, i) - 0.5f) * 2.2f + blastT * (3.2f + 4.8f * Hash01(seed + 557u, i));
            float ry = (Hash01(seed + 563u, i) - 0.5f) * 2.2f + blastT * (2.8f + 5.2f * Hash01(seed + 577u, i));
            float rz = (Hash01(seed + 587u, i) - 0.5f) * 3.14f + blastT * (2.0f + 3.5f * Hash01(seed + 599u, i));

            DrawSingleMirrorShard(r, snap, pm.vb, pm.ib, pm.idxCnt,
                                  wp, {hWid, hLen, 1.0f}, rx, ry, rz,
                                  alpha, 0.145f, 1, 0.68f,
                                  0.18f, 0.21f, 0.36f);
        }
    }

    ID3D11ShaderResourceView* nullSrvs[3] = {nullptr, nullptr, nullptr};
    r.ctx->PSSetShaderResources(0, 3, nullSrvs);

    // Suspended (Phase 4) or scattering (Phase 5) 3D micro-crystal snowflakes + Phase 5 electric sparks (F326!)
    std::vector<RibbonVertex3D> crystalVerts;
    std::vector<RibbonVertex3D> sparkVerts;
    crystalVerts.reserve(1024);
    sparkVerts.reserve(512);

    float p5T = isP5Fly ? std::min(1.0f, (jce.phaseElSec - 0.060f) / 0.69f) : 0.0f;
    float cAlpha = isP5Fly ? (1.0f - p5T * p5T) * 0.92f : 0.62f;
    for (int i = 0; i < 84; ++i) {
        float az   = Hash01(seed + 701u, i) * 6.283185f;
        float dist = 1.4f + Hash01(seed + 719u, i) * 9.5f;
        float hy   = 0.4f + Hash01(seed + 733u, i) * 5.2f;
        Vec3 wp = {
            orig.x + std::cos(az) * (dist + p5T * 4.5f),
            orig.y + hy - p5T * p5T * 2.4f,
            orig.z + std::sin(az) * (dist + p5T * 4.5f)
        };
        float sc = 0.045f + 0.085f * Hash01(seed + 743u, i);
        int cell = i & 31;
        float u0 = (cell % 8) * 0.125f, v0 = (cell / 8) * 0.25f;
        Push3DPlaneQuad(crystalVerts, wp, VMul(camR, sc), VMul(camU, sc),
                        u0, v0, u0 + 0.125f, v0 + 0.25f,
                        0.82f, 0.95f, 1.0f, cAlpha);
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

    // Generate 6 sharp, elongated, thick-beveled 3D prism mirror shard silhouettes (matching F313/F316/F320/F334!)
    if (ok) {
        const std::vector<std::pair<float, float>> shapes[kNumPrismShapes] = {
            // 0: Towering razor spear triangle
            {{0.0f, 1.0f}, {-0.38f, -0.82f}, {0.26f, -1.0f}},
            // 1: Asymmetric long beveled trapezoid (F313 left monolith!)
            {{-0.18f, 1.0f}, {0.32f, 0.78f}, {0.46f, -0.92f}, {-0.44f, -1.0f}},
            // 2: Sharp dagger diamond shard (F334 right monolith!)
            {{0.08f, 1.0f}, {0.48f, 0.12f}, {-0.14f, -1.0f}, {-0.42f, 0.24f}},
            // 3: Narrow sweeping needle wedge
            {{-0.05f, 1.0f}, {0.22f, -0.45f}, {-0.28f, -1.0f}},
            // 4: Thick angular pentagon glass block (F320 right prism!)
            {{-0.24f, 0.96f}, {0.44f, 0.64f}, {0.52f, -0.48f}, {-0.12f, -1.0f}, {-0.50f, -0.18f}},
            // 5: Skewed acute boomerang blade shard
            {{0.15f, 1.0f}, {0.36f, -0.10f}, {0.02f, -1.0f}, {-0.34f, 0.35f}},
        };
        for (int s = 0; s < kNumPrismShapes; ++s) {
            if (!BuildExtrudedPrismMesh(dev, shapes[s], 0.045f, g_prismMeshes[s])) {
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
    LogMsg("YamatoJceVfx initialized: 4 HLSL 5.0 shaders + %d thick-bevel 3D mirror prism meshes", kNumPrismShapes);
    return true;
}

void Shutdown() {
    g_ready = false;
    SafeRelease(g_vsDomain); SafeRelease(g_psDomain); SafeRelease(g_cbDomain);
    SafeRelease(g_vsRibbon); SafeRelease(g_psRibbon); SafeRelease(g_ilRibbon);
    SafeRelease(g_vbRibbon); SafeRelease(g_cbRibbon);
    SafeRelease(g_vsMirror); SafeRelease(g_psMirror); SafeRelease(g_cbMirror);
    SafeRelease(g_vsPost);   SafeRelease(g_psPost);   SafeRelease(g_cbPost);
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
    const float atkR = std::max(10.0f, jce.attackRadius); // Align visible barrier wall with 15m combat domain!

    if (jce.phase == JcePhase::ChargeDomain) {
        const float el = jce.phaseElSec;
        const float expandP = std::min(1.0f, el / 0.45f);
        const float easeOut = 1.0f - (1.0f - expandP) * (1.0f - expandP) * (1.0f - expandP);
        const float curR = 1.4f + (atkR - 1.4f) * easeOut;

        // Layer 1: Ground-erupting 3D jagged ice-wave ring (0.00..0.58s, exact F004-F008!)
        if (el < 0.58f) {
            float wt = el / 0.58f;
            float wEase = 1.0f - (1.0f - wt) * (1.0f - wt) * (1.0f - wt);
            float wAlpha = (1.0f - wt * wt) * 0.95f;
            float rOut = 1.8f + (atkR + 2.5f) * wEase;
            float rIn  = std::max(0.6f, rOut - 4.8f);
            DrawDomainPass(r, snap, 2, orig, rOut, rIn, 2.35f * (1.0f - 0.35f * wt), wAlpha,
                           0.75f, 0.95f, 1.0f, 1.75f, true);
        }

        // Layer 2: Sweeping 3D Radial Aurora Light-Cascade Shock Dome (0.04..0.64s, exact F010-F026!)
        if (el >= 0.04f && el < 0.64f) {
            float dtNorm = (el - 0.04f) / 0.60f;
            float dEase  = 1.0f - (1.0f - dtNorm) * (1.0f - dtNorm);
            float dAlpha = std::sin(dtNorm * kPi) * 0.92f;
            float dRad   = 2.5f + (atkR + 4.0f) * dEase;
            DrawDomainPass(r, snap, 1, {orig.x, orig.y - 0.3f, orig.z}, dRad, 0.0f, 0.68f, dAlpha,
                           0.85f, 0.96f, 1.0f, 1.90f, true);
        }

        // Layer 3: Ground 8x4 Flipbook Ice-Blue Caustics Vortex Disc (0.00..1.80s, exact .a channel!)
        DrawDomainPass(r, snap, 3, orig, curR, 0.5f, 1.0f, 0.85f,
                       0.62f, 0.92f, 1.0f, 1.55f, true);

        // Layer 4: Towering Burning Boss pl0300 Cylindrical Flame Barrier Wall (0.20..1.80s, dual thickness layers, F040-F100!)
        if (el >= 0.20f) {
            float wallIn = std::min(1.0f, (el - 0.20f) / 0.28f);
            DrawDomainPass(r, snap, 0, {orig.x, orig.y - 0.4f, orig.z}, curR, 0.0f, 11.5f, 0.92f * wallIn,
                           0.55f, 0.90f, 1.0f, 1.85f, true);
            DrawDomainPass(r, snap, 0, {orig.x, orig.y - 0.4f, orig.z}, curR + 0.9f, 0.0f, 14.0f, 0.45f * wallIn,
                           0.28f, 0.64f, 1.0f, 1.40f, true);
        }

        // Layer 5: 3D Crackling Body/Ground Electric Arcs + 48 Inward-Drawing Vortex Wind/Crystal Motes
        Vec3 camF = snap.camFwd, camR = snap.camRight;
        Vec3 camU = VNorm(VCross(camF, camR), {0.0f, 1.0f, 0.0f});
        if (r.srvElec0001) {
            std::vector<RibbonVertex3D> elecVerts;
            elecVerts.reserve(512);
            int baseF = static_cast<int>(el * 26.0f);
            for (int i = 0; i < 14; ++i) {
                int f = (baseF + i * 5) & 63;
                float u0 = (f % 8) * 0.125f, v0 = (f / 8) * 0.125f;
                float ang = Hash01(jce.seed + 51u, i) * 6.283185f + el * 0.9f;
                float dist = 1.6f + Hash01(jce.seed + 67u, i) * (curR * 0.65f);
                float hy   = 0.45f + Hash01(jce.seed + 83u, i) * 2.2f;
                Vec3 wp = {orig.x + std::cos(ang) * dist, orig.y + hy, orig.z + std::sin(ang) * dist};
                float sc = 0.85f + 0.95f * Hash01(jce.seed + 97u, i);
                Push3DPlaneQuad(elecVerts, wp, VMul(camR, sc), VMul(camU, sc),
                                u0, v0, u0 + 0.125f, v0 + 0.125f,
                                0.42f, 0.88f, 1.0f, 0.85f);
            }
            FlushRibbons3D(r, snap.viewProj, elecVerts, 2, 1.0f, true, true, r.srvElec0001, jce.totalElSec);
        }
        if (r.srvCrystal1) {
            std::vector<RibbonVertex3D> motes;
            motes.reserve(512);
            for (int i = 0; i < 48; ++i) {
                float cycle = std::fmod(el * (0.65f + 0.55f * Hash01(jce.seed + 131u, i)) + Hash01(jce.seed + 149u, i), 1.0f);
                float rad = curR * (1.0f - cycle) + 0.8f; // Inward gravity suction!
                float ang = Hash01(jce.seed + 163u, i) * 6.283185f + cycle * 1.4f;
                float hy  = 0.25f + Hash01(jce.seed + 179u, i) * 3.8f * (0.3f + 0.7f * cycle);
                Vec3 p0 = {orig.x + std::cos(ang) * rad, orig.y + hy, orig.z + std::sin(ang) * rad};
                Vec3 inward = VNorm({orig.x - p0.x, 0.2f, orig.z - p0.z});
                Vec3 p1 = VAdd(p0, VMul(inward, 0.85f + 0.95f * cycle));
                float a = std::sin(cycle * kPi) * 0.82f;
                Push3DRibbonSegment(motes, p0, p1, snap.camPos, 0.04f, 0.01f, 0.0f, 1.0f, 0.55f, 0.92f, 1.0f, a);
            }
            FlushRibbons3D(r, snap.viewProj, motes, 0, 0.0f, true, true, nullptr, jce.totalElSec);
        }
    } else if (jce.phase == JcePhase::BurstVoid) {
        // Phase 2: Multi-layer concentric spinning cyan magic rings + hot warm-gold core burst cloud (exact F118/F124!)
        float fade = 1.0f - jce.phaseT;
        Vec3 gPos = {orig.x, orig.y + 0.09f, orig.z};
        if (r.srvRing0009) {
            std::vector<RibbonVertex3D> rings;
            for (int k = 0; k < 3; ++k) {
                float rad = (1.6f + 1.15f * k) * (0.78f + 0.38f * jce.phaseT);
                float rot = jce.totalElSec * ((k % 2 == 0) ? 4.8f : -3.6f) + k * 1.2f;
                Vec3 ax = {std::cos(rot) * rad, 0.0f, std::sin(rot) * rad};
                Vec3 az = {-std::sin(rot) * rad, 0.0f, std::cos(rot) * rad};
                Push3DPlaneQuad(rings, {gPos.x, gPos.y + 0.02f * k, gPos.z}, ax, az,
                                0, 0, 1, 1, 0.42f, 0.94f, 1.0f, 0.95f * fade);
            }
            FlushRibbons3D(r, snap.viewProj, rings, 2, 0.0f, true, true, r.srvRing0009, jce.totalElSec);
        }
        if (r.srvSmoke && jce.phaseT > 0.15f && jce.phaseT < 0.88f) {
            float bt = (jce.phaseT - 0.15f) / 0.73f;
            float bEnv = std::sin(bt * kPi);
            Vec3 camR = snap.camRight;
            Vec3 camU = VNorm(VCross(snap.camFwd, camR), {0.0f, 1.0f, 0.0f});
            std::vector<RibbonVertex3D> burstCloud;
            int f = static_cast<int>(bt * 40.0f) & 63;
            float u0 = (f % 8) * 0.125f, v0 = (f / 8) * 0.125f;
            float sc = 1.4f + 2.2f * bt;
            Push3DPlaneQuad(burstCloud, {orig.x, orig.y + 1.2f, orig.z}, VMul(camR, sc), VMul(camU, sc * 0.85f),
                            u0, v0, u0 + 0.125f, v0 + 0.125f,
                            1.0f, 0.92f, 0.72f, 0.88f * bEnv);
            FlushRibbons3D(r, snap.viewProj, burstCloud, 2, 0.0f, true, true, r.srvSmoke, jce.totalElSec);
        }
    }
}

void RenderPostAndSpatial3D(const RenderFrameSnapshot& snap, const SharedResources& r) {
    if (!g_ready || snap.jce.phase == JcePhase::Idle || !r.sceneCopySRV) return;

    // 1. Fullscreen Optical Post-Process (RGB oil-film, midnight void, BSP 3D spatial refraction, Noto starburst)
    if (g_vsPost && g_psPost && g_cbPost) {
        ID3D11ShaderResourceView* fracSrv = r.srvFractal ? r.srvFractal : r.sceneCopySRV;
        ID3D11ShaderResourceView* srvs[2] = {r.sceneCopySRV, fracSrv};
        ID3D11SamplerState* samps[2]      = {r.sampClamp, r.sampWrap};

        JcePostCB cb{};
        cb.phaseParams[0]  = static_cast<float>(static_cast<int32_t>(snap.jce.phase));
        cb.phaseParams[1]  = snap.jce.phaseT;
        cb.phaseParams[2]  = snap.jce.phaseElSec;
        cb.phaseParams[3]  = snap.jce.totalElSec;
        cb.screenParams[0] = (r.screenW > 1.0f) ? (1.0f / r.screenW) : 0.0f;
        cb.screenParams[1] = (r.screenH > 1.0f) ? (1.0f / r.screenH) : 0.0f;
        cb.screenParams[2] = (r.screenH > 1.0f) ? (r.screenW / r.screenH) : 1.7777f;
        cb.screenParams[3] = r.rtvIsSrgb ? 1.0f : 0.0f;
        cb.fxParams[0]     = snap.jce.flashAlpha;
        cb.fxParams[1]     = snap.jce.clickFlash;
        cb.fxParams[2]     = static_cast<float>(snap.jce.seed & 0xFFFFu);
        cb.fxParams[3]     = 0.0f;
        cb.camBasis[0]     = snap.camFwd.x;
        cb.camBasis[1]     = snap.camFwd.z;
        cb.camBasis[2]     = snap.camRight.x;
        cb.camBasis[3]     = snap.camRight.z;

        D3D11_MAPPED_SUBRESOURCE mp{};
        if (SUCCEEDED(r.ctx->Map(g_cbPost, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) {
            std::memcpy(mp.pData, &cb, sizeof(cb));
            r.ctx->Unmap(g_cbPost, 0);

            FLOAT zeroBF[4] = {0, 0, 0, 0};
            r.ctx->OMSetRenderTargets(1, &r.rtv, nullptr);
            r.ctx->VSSetShader(g_vsPost, nullptr, 0);
            r.ctx->PSSetShader(g_psPost, nullptr, 0);
            r.ctx->PSSetConstantBuffers(0, 1, &g_cbPost);
            r.ctx->PSSetShaderResources(0, 2, srvs);
            r.ctx->PSSetSamplers(0, 2, samps);
            r.ctx->IASetInputLayout(nullptr);
            r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            r.ctx->OMSetBlendState(nullptr, zeroBF, 0xFFFFFFFF);
            r.ctx->OMSetDepthStencilState(r.dssNoDepth, 0);
            r.ctx->RSSetState(r.rsNoCull);
            r.ctx->Draw(3, 0);

            ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};
            r.ctx->PSSetShaderResources(0, 2, nullSrvs);
        }
    }

    // 2. Phase 3: True-3D World-Space Spatial Slash Storm rendered ON TOP of the midnight void (with real REV_Z depth!)
    if (snap.jce.phase == JcePhase::SlashStorm && snap.hasCamera) {
        RenderPhase3SpatialSlashes3D(snap, r);
    }

    // 3. Phase 4 (Suspended 3D Spatial Mirror Panes) & Phase 5 (74 Giant Tumbling 3D Mirror Shards!)
    if ((snap.jce.phase == JcePhase::FreezeSheath || snap.jce.phase == JcePhase::ShatterFin) && snap.hasCamera) {
        RenderPhase4And5MirrorShards3D(snap, r);
    }
}

} // namespace YamatoJceVfx
