#pragma once
// Yamato portal v6: shared resources, math, world VS, and cross slash.
namespace YamatoPortalVfx {
static const char* const kPortalWorldPart1 = R"HLSL(
cbuffer PortalCB : register(b0)
{
    row_major float4x4 gViewProj;
    row_major float4x4 gInvViewProj;
    float4 gCamPos_Time;
    float4 gPortalPos_Scale;
    float4 gPortalRight_Open;
    float4 gPortalFwd_Collapse;
    float4 gSlash_Charge_Warp;
    float4 gHold_Screen_Srgb;
    float4 gTexFlags;
    float4 gExtraFlags;
    float4 gBloomTexel_Aspect;
};
Texture2D gSceneCopy : register(t0);
Texture2D gSceneDepth : register(t1);
Texture2D gSmoke : register(t2);
Texture2D gMagicFog : register(t3);
Texture2D gFractal : register(t4);
Texture2D gGlint : register(t5);
SamplerState sWrap : register(s0);
SamplerState sClamp : register(s1);

struct VSIn { float3 pos : POSITION; float2 uv : TEXCOORD0; float4 aux : TEXCOORD1; };
struct VSOut {
    float4 pos : SV_POSITION;
    float3 worldPos : TEXCOORD0;
    float2 uv : TEXCOORD1;
    float4 clipPos : TEXCOORD2;
};
struct FSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };

float Hash11(float p) {
    p = frac(p * 0.1031); p *= p + 33.33; p *= p + p; return frac(p);
}
float Hash21(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}
float Hash31(float3 p) {
    p = frac(p * 0.1031); p += dot(p, p.zyx + 31.32);
    return frac((p.x + p.y) * p.z);
}
float Noise3(float3 p) {
    float3 cell = floor(p), f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(lerp(Hash31(cell), Hash31(cell + float3(1,0,0)), f.x),
                     lerp(Hash31(cell + float3(0,1,0)), Hash31(cell + float3(1,1,0)), f.x), f.y),
                lerp(lerp(Hash31(cell + float3(0,0,1)), Hash31(cell + float3(1,0,1)), f.x),
                     lerp(Hash31(cell + float3(0,1,1)), Hash31(cell + float3(1,1,1)), f.x), f.y), f.z);
}
float Fbm3(float3 p) {
    float n = Noise3(p) * 0.533333;
    n += Noise3(p * 2.03 + float3(7.1, 13.7, 3.4)) * 0.266667;
    n += Noise3(p * 4.11 + float3(17.3, 2.9, 19.1)) * 0.133333;
    n += Noise3(p * 8.17 + float3(5.2, 23.1, 11.8)) * 0.066667;
    return n;
}
float SampleFlipbookA(Texture2D tex, float2 uv, float frame, float cols, float rows) {
    float count = cols * rows;
    float f0 = floor(frame);
    float f1 = fmod(f0 + 1.0, count);
    f0 = fmod(f0, count);
    float2 tile = lerp(0.03, 0.97, frac(uv));
    float2 c0 = float2(fmod(f0, cols), floor(f0 / cols));
    float2 c1 = float2(fmod(f1, cols), floor(f1 / cols));
    float a0 = tex.SampleLevel(sClamp, (c0 + tile) / float2(cols, rows), 0.0).a;
    float a1 = tex.SampleLevel(sClamp, (c1 + tile) / float2(cols, rows), 0.0).a;
    return lerp(a0, a1, frac(frame));
}
float2 SampleFractalRG(float2 uv) {
    float2 fuv = float2(frac(uv.x), 0.02 + frac(uv.y) * 0.44);
    return gFractal.SampleLevel(sWrap, fuv, 0.0).rg;
}
float3 ToLinear(float3 c) {
    return gHold_Screen_Srgb.w > 0.5 ? pow(max(c, 0.0), 2.2) : c;
}

// A single concave four-quadrant field is shared by void, refraction, rim and mist.
float EvalPortalField(float2 p, float t, float openFactor, float collapseFactor,
                      out float noiseOut, out float mistNoiseOut) {
    float2 aspectP = float2(p.x / 0.82, p.y / 0.74);
    float2 radialDir = normalize(aspectP + 1e-5);
    // Calm v4-style field: one slow radial drift keeps the silhouette tight and stable.
    float2 drift = -radialDir * (t * 0.028);
    float large = Fbm3(float3(aspectP * 2.35 + drift, t * 0.14));
    float2 curl = float2(Fbm3(float3(aspectP * 3.1 + drift, t * 0.12)),
                         Fbm3(float3(aspectP * 3.1 - drift.yx + 19.7, t * 0.12))) - 0.5;
    float fine = Fbm3(float3(aspectP * 10.8 + curl * 1.6 + drift * 1.4, t * 0.34 + 9.0));
    float filament = Fbm3(float3(aspectP * 24.0 + curl * 2.2 + drift * 2.0, t * 0.52 + 27.0));
    float N = 0.43 + large * 0.32 + fine * 0.46 + filament * 0.23;
    noiseOut = saturate(fine * 0.52 + filament * 0.48);
    mistNoiseOut = saturate(large * 0.42 + fine * 0.58);

    float opened = smoothstep(0.0, 1.0, saturate(openFactor));
    float scaleOpen = lerp(6.0, 1.0, opened);
    float collapsed = saturate(collapseFactor);
    float expP = lerp(0.50, 0.28, collapsed);
    float collapseZoom = lerp(1.0, 2.8, collapsed * collapsed);
    float2 q = abs(aspectP * scaleOpen * collapseZoom) * N;
    // Normalized distance: 0 at the portal centre, 1 at the lip, above 1 outside the void.
    return sqrt(max(pow(max(q.x, 1e-6), expP) + pow(max(q.y, 1e-6), expP), 1e-6));
}

float2 ScreenUV(VSOut i) {
    return float2(i.clipPos.x / max(abs(i.clipPos.w), 0.00001) * 0.5 + 0.5,
                  0.5 - i.clipPos.y / max(abs(i.clipPos.w), 0.00001) * 0.5);
}
float LinearEyeDepth(float d) {
    float2 ndc = float2(0.0, 0.0);
    float4 nearH = mul(gInvViewProj, float4(ndc, 0.0, 1.0));
    float4 farH = mul(gInvViewProj, float4(ndc, 1.0, 1.0));
    float3 nearW = nearH.xyz / nearH.w;
    float3 farW = farH.xyz / farH.w;
    float zn = length(nearW - gCamPos_Time.xyz);
    float zf = length(farW - gCamPos_Time.xyz);
    return zn * zf / max(zf - d * (zf - zn), 0.00001);
}
bool CheckManualDepthOccluded(float2 screenUV, float pixelDepth) {
    if (gTexFlags.y < 0.5) return false;
    float sceneD = gSceneDepth.SampleLevel(sClamp, screenUV, 0.0).r;
    // DL1 uses conventional depth: smaller values are nearer to the camera.
    return sceneD < pixelDepth - 0.00008;
}
float2 SafeRefractScreenUV(float2 baseUV, float2 offsetUV, float portalDepth) {
    float2 uv1 = clamp(baseUV - offsetUV, float2(0.002, 0.002), float2(0.998, 0.998));
    float d1 = gSceneDepth.SampleLevel(sClamp, uv1, 0.0).r;
    float w1 = gTexFlags.y > 0.5 ? smoothstep(portalDepth - 0.024, portalDepth - 0.004, d1) : 1.0;
    float2 uv2 = clamp(baseUV - offsetUV * w1, float2(0.002, 0.002), float2(0.998, 0.998));
    float d2 = gSceneDepth.SampleLevel(sClamp, uv2, 0.0).r;
    float w2 = gTexFlags.y > 0.5 ? smoothstep(portalDepth - 0.022, portalDepth - 0.003, d2) : 1.0;
    return clamp(baseUV - offsetUV * min(w1, w2), float2(0.002, 0.002), float2(0.998, 0.998));
}

VSOut VS_World(VSIn i) {
    VSOut o;
    o.pos = mul(gViewProj, float4(i.pos, 1.0));
    o.clipPos = o.pos;
    o.worldPos = i.pos;
    o.uv = i.uv;
    return o;
}
FSOut VS_Fullscreen(uint id : SV_VertexID) {
    FSOut o;
    float2 p = float2(float((id << 1) & 2), float(id & 2));
    o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = float2(p.x, 1.0 - p.y);
    return o;
}

float4 PS_CrossSlash(VSOut i) : SV_TARGET {
    float vProg = saturate(gSlash_Charge_Warp.x);
    float hProg = saturate(gSlash_Charge_Warp.y);
    float charge = saturate(gSlash_Charge_Warp.z);
    float openRaw = saturate(gBloomTexel_Aspect.z);
    float collapse = saturate(gPortalFwd_Collapse.w);
    float openGate = 1.0 - smoothstep(0.20, 0.22, openRaw) * (1.0 - smoothstep(0.30, 0.35, collapse));
    float collapseReturn = smoothstep(0.35, 0.52, collapse);
    float t = gCamPos_Time.w;
    float2 q = i.uv * 2.0 - 1.0;
    float av = 5.0 * 0.01745329252, ah = 1.2 * 0.01745329252;
    float2 qv = float2(q.x * cos(av) - q.y * sin(av), q.x * sin(av) + q.y * cos(av));
    float2 qh = float2(q.x * cos(ah) - q.y * sin(ah), q.x * sin(ah) + q.y * cos(ah));
    float vGate = max(step(0.0001, vProg), collapseReturn);
    float hGate = max(step(0.0001, hProg), collapseReturn);
    // Sweep fronts: vertical blade travels top (+qv.y) to bottom (-qv.y),
    // horizontal blade travels left (-qh.x) to right (+qh.x).
    float vFront = 1.05 - vProg * 2.15;
    float hFront = -1.05 + hProg * 2.15;
    float vSweep = lerp(smoothstep(vFront - 0.08, vFront + 0.02, qv.y), 1.0, collapseReturn);
    float hSweep = lerp(1.0 - smoothstep(hFront - 0.02, hFront + 0.08, qh.x), 1.0, collapseReturn);
    float vAlong = qv.y, hAlong = qh.x;
    float nv = Fbm3(float3(vAlong * 36.0, t * 1.9, 3.0));
    float nh = Fbm3(float3(hAlong * 36.0 + 17.0, t * 1.9, 7.0));
    float vEnd = smoothstep(0.96, 0.76, abs(vAlong));
    float hEnd = smoothstep(0.96, 0.76, abs(hAlong));
    float vBreak = lerp(1.0, smoothstep(0.28, 0.72, nv), smoothstep(0.62, 0.96, abs(vAlong)));
    float hBreak = lerp(1.0, smoothstep(0.28, 0.72, nh), smoothstep(0.62, 0.96, abs(hAlong)));
    float vShape = vGate * vSweep * vEnd * vBreak;
    float hShape = hGate * hSweep * hEnd * hBreak;
    // A: hairline cuts. B: perpendicular seepage. C: the cuts themselves swell.
    // Collapse explicitly reverses this curve from broad blades back to hairlines.
    float swell = pow(smoothstep(0.28, 1.0, charge), 1.55) * (1.0 - collapseReturn);
    float vTaper = pow(saturate(1.0 - abs(vAlong)), 1.35);
    float hTaper = pow(saturate(1.0 - abs(hAlong)), 1.35);
    float vWidthBase = lerp(0.0014, 0.00165, nv);
    float hWidthBase = lerp(0.0026, 0.0030, nh);
    float vWidth = vWidthBase * (1.0 + swell * 15.0 * vTaper);
    float hWidth = hWidthBase * (1.0 + swell * 15.0 * hTaper);
    float vCore = exp2(-qv.x * qv.x / max(vWidth * vWidth, 0.000001) * 2.0) * vShape;
    float hCore = exp2(-qh.y * qh.y / max(hWidth * hWidth, 0.000001) * 2.0) * hShape;
    float fibersV = 0.12 + 0.88 * pow(saturate(Noise3(float3(qv.x * 420.0, vAlong * 22.0 - t * 8.5, t * 0.7))), 2.4);
    float fibersH = 0.12 + 0.88 * pow(saturate(Noise3(float3(hAlong * 22.0 - t * 8.5, qh.y * 420.0, t * 0.7 + 8.0))), 2.4);
    float coreI = (vCore * lerp(1.0, fibersV, swell) + hCore * lerp(1.0, fibersH, swell)) * openGate;
    float haloV = exp(-abs(qv.x) * lerp(280.0, 42.0, swell)) * vShape;
    float haloH = exp(-abs(qh.y) * lerp(155.0, 24.0, swell)) * hShape;
    float haloEnergy = lerp(0.15, 1.15, swell);

    // Opposed half-period flowmaps continuously push smoke away from each cut.
    float sp0 = frac(t * 0.55), sp1 = frac(t * 0.55 + 0.5);
    float sw0 = sin(sp0 * 3.14159265), sw1 = sin(sp1 * 3.14159265);
    float2 sideV = float2(sign(qv.x), 0.0);
    float2 sideH = float2(0.0, sign(qh.y));
    float2 smokeV0 = float2(qv.x * 1.45, vAlong * 0.24) - sideV * sp0 * 0.34 + float2(0.17, 0.0);
    float2 smokeV1 = float2(qv.x * 1.45, vAlong * 0.24) - sideV * sp1 * 0.34 + float2(0.53, 0.19);
    float2 smokeH0 = float2(hAlong * 0.24, qh.y * 1.45) - sideH * sp0 * 0.29 + float2(0.0, 0.61);
    float2 smokeH1 = float2(hAlong * 0.24, qh.y * 1.45) - sideH * sp1 * 0.29 + float2(0.23, 0.37);
    float smokeV = SampleFlipbookA(gSmoke, smokeV0, fmod(t * 10.0, 64.0), 8.0, 8.0) * sw0
                 + SampleFlipbookA(gSmoke, smokeV1, fmod(t * 10.0 + 19.0, 64.0), 8.0, 8.0) * sw1;
    float smokeH = SampleFlipbookA(gSmoke, smokeH0, fmod(t * 10.0 + 11.0, 64.0), 8.0, 8.0) * sw0
                 + SampleFlipbookA(gSmoke, smokeH1, fmod(t * 10.0 + 37.0, 64.0), 8.0, 8.0) * sw1;
    float seepGate = smoothstep(0.05, 0.55, charge) * openGate;
    float seepV = exp(-abs(qv.x) * lerp(55.0, 12.0, swell)) * vEnd * vGate * smokeV;
    float seepH = exp(-abs(qh.y) * lerp(42.0, 10.0, swell)) * hEnd * hGate * smokeH;
    float seep = (seepV + seepH) * seepGate;
    float tipSparks = (pow(saturate(nv), 7.0) * vShape + pow(saturate(nh), 7.0) * hShape)
                    * (smoothstep(0.55, 0.94, abs(vAlong)) + smoothstep(0.55, 0.94, abs(hAlong)));
    float coreEnergy = lerp(1.65, 7.5, swell);
    float3 col = float3(0.94, 0.88, 1.00) * coreI * coreEnergy;
    col += float3(0.50, 0.20, 1.00) * (haloV + haloH) * openGate * haloEnergy;
    col += float3(0.38, 0.14, 0.90) * seep * 0.34;
    col += float3(0.86, 0.78, 1.00) * tipSparks * openGate * 0.16;
    if (gExtraFlags.y > 0.5) {
        if (CheckManualDepthOccluded(ScreenUV(i), i.pos.z)) discard;
        // At charge==0 the complete hairline stays below the 1.35 bloom threshold.
        float hdrEnergy = lerp(0.95, 11.5, swell);
        col = float3(0.94, 0.88, 1.00) * coreI * hdrEnergy
            + float3(0.50, 0.20, 1.00) * (haloV + haloH) * openGate * haloEnergy * 0.55
            + float3(0.38, 0.14, 0.90) * seep * 0.035
            + float3(0.86, 0.78, 1.00) * tipSparks * openGate * 0.12;
        return float4(col, 1.0);
    }
    return float4(ToLinear(col), 1.0);
}
)HLSL";
} // namespace YamatoPortalVfx
