#pragma once
// Yamato portal v6: world passes, fullscreen overlay, and fog-glow bloom.
namespace YamatoPortalVfx {
static const char* const kPortalWorldPart2 = R"HLSL(
float4 PS_PortalPointLight(FSOut i) : SV_TARGET {
    if (gTexFlags.y < 0.5) discard;
    float rawDepth = gSceneDepth.SampleLevel(sClamp, i.uv, 0.0).r;
    if (rawDepth <= 0.0005 || rawDepth >= 0.9985) discard;
    float2 ndc = float2(i.uv.x * 2.0 - 1.0, 1.0 - i.uv.y * 2.0);
    float4 wpH = mul(gInvViewProj, float4(ndc, rawDepth, 1.0));
    float3 worldPos = wpH.xyz / wpH.w;
    float3 N = normalize(cross(ddy(worldPos), ddx(worldPos)));
    float3 toCam = gCamPos_Time.xyz - worldPos;
    float camDist = length(toCam);
    if (dot(N, toCam) < 0.0) N = -N;
    float3 toLight = gPortalPos_Scale.xyz - worldPos;
    float dist = length(toLight);
    float radius = max(0.01, 10.5 * gPortalPos_Scale.w);
    float radial = saturate(1.0 - dist / radius);
    radial = radial * radial * (3.0 - 2.0 * radial);
    float3 L = toLight / max(dist, 0.001);
    float wrap = saturate((dot(N, L) + 0.42) / 1.42);
    float firstPersonFade = smoothstep(0.35, 1.2, camDist);
    float openRaw = saturate(gBloomTexel_Aspect.z);
    float charge = saturate(gSlash_Charge_Warp.z);
    float collapse = saturate(gPortalFwd_Collapse.w);
    float life = max(openRaw, charge * 0.62) * lerp(1.0, 0.38, smoothstep(0.1, 1.0, collapse));
    float3 scene = gSceneCopy.SampleLevel(sClamp, i.uv, 0.0).rgb;
    float sceneLum = dot(scene, float3(0.2126, 0.7152, 0.0722));
    float baseBlend = smoothstep(gPortalPos_Scale.y + 1.5, gPortalPos_Scale.y - 0.5, worldPos.y);
    float3 lightColor = lerp(float3(0.48, 0.20, 1.00), float3(0.76, 0.60, 1.00), baseBlend * 0.42);
    float energy = radial * wrap * firstPersonFade * life * (0.40 + 1.35 * sqrt(max(sceneLum, 0.0)));
    float3 col = lightColor * energy * 1.35;
    return float4(ToLinear(col), 1.0);
}

float4 PS_VoidAndRefract(VSOut i) : SV_TARGET {
    float openVisual = gPortalRight_Open.w;
    float collapse = saturate(gPortalFwd_Collapse.w);
    if (openVisual <= 0.005 && collapse <= 0.005) discard;
    float t = gCamPos_Time.w;
    float2 p = i.uv * 2.0 - 1.0;
    float noiseOut, mistNoise;
    float d = EvalPortalField(p, t, openVisual, collapse, noiseOut, mistNoise);
    float voidMask = 1.0 - smoothstep(0.965, 1.005, d);
    float refractBand = smoothstep(0.91, 0.985, d) * (1.0 - smoothstep(1.005, 1.26 + noiseOut * 0.06, d));
    refractBand *= 0.55 + 0.45 * noiseOut;
    if (voidMask + refractBand < 0.003) discard;

    float2 suv = ScreenUV(i);
    float2 radial = p / max(length(p), 0.0001);
    float2 quadrant = float2(p.x < 0.0 ? -1.0 : 1.0, p.y < 0.0 ? -1.0 : 1.0);
    float tear = (noiseOut - 0.5) * (0.005 + collapse * 0.012);
    float2 offset = radial * (0.010 + 0.025 * refractBand) * (0.55 + mistNoise)
                  + quadrant * tear * refractBand;
    float2 uvG = SafeRefractScreenUV(suv, offset, i.pos.z);
    float2 uvR = SafeRefractScreenUV(suv, offset * 1.10 + radial * 0.0015, i.pos.z);
    float2 uvB = SafeRefractScreenUV(suv, offset * 0.90 - radial * 0.0015, i.pos.z);
    float3 scene = float3(gSceneCopy.SampleLevel(sClamp, uvR, 0.0).r,
                          gSceneCopy.SampleLevel(sClamp, uvG, 0.0).g,
                          gSceneCopy.SampleLevel(sClamp, uvB, 0.0).b);
    float crease = pow(saturate(1.0 - abs(d - 1.0) * 8.0), 2.0);
    scene *= lerp(0.96, 0.61, crease * refractBand);

    float3 viewDir = normalize(gCamPos_Time.xyz - i.worldPos);
    float2 parallax = float2(dot(viewDir, gPortalRight_Open.xyz), dot(viewDir, gPortalFwd_Collapse.xyz));
    float2 deepUV = p * float2(0.68, 0.91) - parallax * 0.12 + float2(t * 0.008, -t * 0.012);
    float2 fractal = SampleFractalRG(deepUV);
    float abyss = SampleFlipbookA(gMagicFog, deepUV * 0.73 + fractal * 0.035, fmod(t * 7.0, 64.0), 8.0, 8.0);
    float innerEdge = smoothstep(0.40, 0.98, d);
    float3 voidCol = float3(0.006, 0.002, 0.015);
    voidCol += float3(0.11, 0.014, 0.15) * abyss * innerEdge * (0.25 + 0.75 * fractal.x) * 0.30;
    float starHash = Hash21(floor((i.pos.xy + parallax * 17.0) / 2.0));
    float stars = step(0.9985, starHash) * (0.35 + 0.65 * sin(t * 2.0 + starHash * 80.0) * sin(t * 2.0 + starHash * 80.0));
    voidCol += float3(0.15, 0.10, 0.22) * stars * (1.0 - innerEdge) * 0.16;
    // gSceneCopy already carries the render-target colour space: only the authored
    // void colour is converted, the sampled scene must not be converted twice.
    float3 col = lerp(scene, ToLinear(voidCol), voidMask);
    float alpha = max(voidMask, refractBand * 0.90);
    if (alpha < 0.003) discard;
    return float4(col, alpha);
}

float4 PS_MistAndRim(VSOut i) : SV_TARGET {
    float openVisual = gPortalRight_Open.w;
    float collapse = saturate(gPortalFwd_Collapse.w);
    if (openVisual <= 0.005 && collapse <= 0.005) discard;
    float t = gCamPos_Time.w;
    float2 p = i.uv * 2.0 - 1.0;
    float noiseOut, mistNoise;
    float d = EvalPortalField(p, t, openVisual, collapse, noiseOut, mistNoise);
    float edgeGuard = (1.0 - smoothstep(0.84, 0.985, abs(p.x))) * (1.0 - smoothstep(0.82, 0.985, abs(p.y)));
    if (edgeGuard <= 0.0) discard;
    float2 radialDir = normalize(float2(p.x / 0.82, p.y / 0.74) + 1e-5);
    float2 radialP = float2(p.x / 0.82, p.y / 0.74);
    float distOut = max(0.0, d - 0.94);
    // Crisp v4 rim: slow erosion keeps the contour full but tight around the lip.
    float erosion = Fbm3(float3(p * float2(18.0, 27.0) - radialDir * (t * 0.12), t * 0.52));
    float raggedD = d + (noiseOut - 0.5) * 0.11 + (erosion - 0.5) * 0.065;
    float rimBand = exp(-abs(raggedD - 1.0) * 46.0);
    float torn = smoothstep(0.32, 0.68, erosion * 0.58 + noiseOut * 0.42);
    rimBand *= torn;
    float hotCore = exp(-abs(raggedD - 1.0) * 112.0) * smoothstep(0.45, 0.74, erosion);

    // Base mist hugs the lip: a tight envelope with slow churn, no outward spray.
    float baseBand = smoothstep(0.82, 1.00, d) * (1.0 - smoothstep(1.06, 1.46, d));
    float2 baseCurl = (SampleFractalRG(radialP * 0.70 + float2(t * 0.035, 0.13)) - 0.5) * 0.11;
    float2 baseP = radialP * 1.05 - radialDir * (t * 0.035) + baseCurl;
    float baseSmoke = SampleFlipbookA(gSmoke, baseP, fmod(t * 6.0, 64.0), 8.0, 8.0) * gTexFlags.z;
    float baseFog = SampleFlipbookA(gMagicFog, baseP * 1.19 + 0.19, fmod(t * 5.0, 64.0), 8.0, 8.0) * gTexFlags.w;
    float baseMist = saturate(baseSmoke * 0.55 + baseFog * 0.65) * baseBand * (0.45 + mistNoise * 0.65) * edgeGuard;

    // Slow outward wisps: opposed phases, normalized sin^2 weights, short reach.
    float ph0 = frac(t * 0.18), ph1 = frac(t * 0.18 + 0.5);
    float s0 = sin(ph0 * 3.14159265); float s1 = sin(ph1 * 3.14159265);
    float w0 = s0 * s0; float w1 = s1 * s1;
    float2 curl0 = (SampleFractalRG(radialP * 0.72 + float2(t * 0.015, 0.13)) - 0.5) * 0.10;
    float2 curl1 = (SampleFractalRG(radialP * 0.72 + float2(0.47, 0.61) - float2(t * 0.013, 0.0)) - 0.5) * 0.10;
    float2 driftP0 = radialP * 1.18 - radialDir * (ph0 * 0.40) + curl0;
    float2 driftP1 = radialP * 1.18 - radialDir * (ph1 * 0.40) + curl1 + float2(0.37, 0.61);
    float rawSmoke0 = SampleFlipbookA(gSmoke, driftP0, fmod(t * 6.0, 64.0), 8.0, 8.0) * gTexFlags.z;
    float rawFog0 = SampleFlipbookA(gMagicFog, driftP0 * 1.19 + 0.17, fmod(t * 5.0, 64.0), 8.0, 8.0) * gTexFlags.w;
    float rawSmoke1 = SampleFlipbookA(gSmoke, driftP1, fmod(t * 6.0 + 23.0, 64.0), 8.0, 8.0) * gTexFlags.z;
    float rawFog1 = SampleFlipbookA(gMagicFog, driftP1 * 1.19 + 0.43, fmod(t * 5.0 + 21.0, 64.0), 8.0, 8.0) * gTexFlags.w;
    // Gate every raw phase so the layer reads as delicate wisps, not a solid sheet.
    float wisp0 = smoothstep(0.24, 0.80, rawSmoke0) * 0.72 + smoothstep(0.24, 0.80, rawFog0) * 0.78;
    float wisp1 = smoothstep(0.24, 0.80, rawSmoke1) * 0.72 + smoothstep(0.24, 0.80, rawFog1) * 0.78;
    float driftBand = smoothstep(0.95, 1.05, d) * (1.0 - smoothstep(1.26, 1.68, d));
    float distDecay = exp(-max(0.0, d - 0.96) * 3.4);
    float life0 = pow(saturate(1.0 - ph0), 1.35);
    float life1 = pow(saturate(1.0 - ph1), 1.35);
    float driftMist = saturate(wisp0 * w0 * life0 + wisp1 * w1 * life1) * driftBand * distDecay * (0.45 + mistNoise * 0.65) * edgeGuard;

    float groundTip = exp(-abs(p.x) * 16.0) * smoothstep(-0.45, -0.88, p.y);
    float rising = SampleFlipbookA(gSmoke, float2(p.x * 1.2 + 0.31, p.y * 0.31 - t * 0.055), fmod(t * 8.0 + 41.0, 64.0), 8.0, 8.0) * gTexFlags.z;
    float groundMist = groundTip * rising * edgeGuard * 0.16;
    float glint = gGlint.SampleLevel(sClamp, float2(frac(noiseOut + t * 0.017), frac(mistNoise)), 0.0).a;
    rimBand *= edgeGuard;
    hotCore *= edgeGuard * (0.82 + glint * 0.18);

    float3 rimColor = lerp(float3(0.50, 0.20, 1.00), float3(0.95, 0.88, 1.00), saturate(hotCore * 1.6));
    float3 baseMistCol = float3(0.42, 0.15, 0.96);
    float3 driftMistCol = lerp(float3(0.38, 0.14, 0.88), float3(0.22, 0.10, 0.44), saturate((d - 1.0) * 1.4));
    float3 col = rimColor * rimBand * 1.30 + float3(0.95, 0.88, 1.00) * hotCore * 1.65;
    col += baseMistCol * (baseMist * 0.42 + groundMist);
    col += driftMistCol * (driftMist * 0.30);
    if (gExtraFlags.y > 0.5) {
        if (CheckManualDepthOccluded(ScreenUV(i), i.pos.z)) discard;
        float3 hdr = float3(0.95, 0.88, 1.00) * hotCore * 6.8;
        hdr += float3(0.50, 0.20, 1.00) * rimBand * 3.5;
        hdr += baseMistCol * (baseMist * 0.025 + groundMist * 0.015);
        hdr += driftMistCol * (driftMist * 0.012);
        return float4(hdr, 1.0);
    }
    return float4(ToLinear(col), 1.0);
}
)HLSL";

static const char* const kPortalOverlayHlsl = R"HLSL(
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
struct FSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
float Hash21(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}
float3 ToLinear(float3 c) {
    return gHold_Screen_Srgb.w > 0.5 ? pow(max(c, 0.0), 2.2) : c;
}
FSOut VS_Fullscreen(uint id : SV_VertexID) {
    FSOut o;
    float2 p = float2(float((id << 1) & 2), float(id & 2));
    o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = float2(p.x, 1.0 - p.y);
    return o;
}
float4 PS_Overlay(FSOut i) : SV_TARGET {
    float3 col = 0.0;
    float alpha = 0.0;
    float hold = saturate(gHold_Screen_Srgb.x);
    float holdMode = step(0.5, gExtraFlags.z);
    float2 centered = i.uv - 0.5;
    float edge = pow(saturate(length(centered * float2(1.0, 1.3)) * 1.65), 2.2);
    float holdA = edge * hold * holdMode * 0.20;
    col += float3(0.11, 0.014, 0.15) * holdA;
    alpha = holdA;

    float2 barP = float2((i.uv.x - 0.5) / 0.15, (i.uv.y - 0.925) * gHold_Screen_Srgb.z / 1.25);
    float bar = (1.0 - smoothstep(0.85, 1.0, abs(barP.y))) * (1.0 - smoothstep(0.985, 1.0, abs(barP.x)));
    float fill = bar * step(i.uv.x, 0.35 + 0.30 * hold) * holdMode;
    float barA = fill * (0.32 + hold * 0.45);
    col = lerp(col, float3(0.50, 0.20, 1.00) * (0.6 + 0.4 * hold), saturate(barA));
    alpha = max(alpha, barA);

    float warp = saturate(gSlash_Charge_Warp.w);
    // Authored overlay colours are converted individually; the scene copy is already
    // in render-target colour space and must never be converted a second time.
    float3 outCol = ToLinear(col);
    if (warp > 0.001) {
        float aspect = gHold_Screen_Srgb.y / max(gHold_Screen_Srgb.z, 1.0);
        float2 p = centered * float2(aspect, 1.0);
        float2 a = abs(p);
        float jag = (Hash21(floor((a + 0.01) * 90.0)) - 0.5) * 0.012;
        float sd = sqrt(a.x / max(aspect * 0.72, 0.01)) + sqrt(a.y / 0.62) + jag;
        float front = lerp(0.015, 2.6, pow(warp, 0.72));
        float hole = 1.0 - smoothstep(front - 0.055, front + 0.025, sd);
        float lip = exp(-abs(sd - front) * 18.0) * (1.0 - smoothstep(0.82, 1.0, warp));
        float2 dir = p / max(length(p), 0.0001);
        float2 sceneUV = clamp(i.uv + dir * lip * 0.006, 0.001, 0.999);
        float3 scene = gSceneCopy.SampleLevel(sClamp, sceneUV, 0.0).rgb;
        scene *= lerp(1.0, 0.32, lip * 0.25);
        scene += ToLinear(float3(0.11, 0.014, 0.15)) * lip * 0.12;
        float3 voidColor = ToLinear(float3(0.006, 0.002, 0.015));
        outCol = lerp(scene, voidColor, hole);
        alpha = max(alpha, max(hole * warp, lip * warp * 0.55));
    }
    if (alpha < 0.001) discard;
    return float4(outCol, saturate(alpha));
}
)HLSL";

static const char* const kPortalBloomHlsl = R"HLSL(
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
struct FSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
float3 ToLinear(float3 c) {
    return gHold_Screen_Srgb.w > 0.5 ? pow(max(c, 0.0), 2.2) : c;
}
FSOut VS_Fullscreen(uint id : SV_VertexID) {
    FSOut o;
    float2 p = float2(float((id << 1) & 2), float(id & 2));
    o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = float2(p.x, 1.0 - p.y);
    return o;
}
float4 PS_BloomDown(FSOut i) : SV_TARGET {
    float2 t = gBloomTexel_Aspect.xy;
    float3 a = gSceneCopy.SampleLevel(sClamp, i.uv + t * float2(-1,-1), 0.0).rgb;
    float3 b = gSceneCopy.SampleLevel(sClamp, i.uv + t * float2( 0,-1), 0.0).rgb;
    float3 c = gSceneCopy.SampleLevel(sClamp, i.uv + t * float2( 1,-1), 0.0).rgb;
    float3 d = gSceneCopy.SampleLevel(sClamp, i.uv + t * float2(-0.5,-0.5), 0.0).rgb;
    float3 e = gSceneCopy.SampleLevel(sClamp, i.uv + t * float2( 0.5,-0.5), 0.0).rgb;
    float3 f = gSceneCopy.SampleLevel(sClamp, i.uv + t * float2(-1, 0), 0.0).rgb;
    float3 g = gSceneCopy.SampleLevel(sClamp, i.uv, 0.0).rgb;
    float3 h = gSceneCopy.SampleLevel(sClamp, i.uv + t * float2( 1, 0), 0.0).rgb;
    float3 j = gSceneCopy.SampleLevel(sClamp, i.uv + t * float2(-0.5, 0.5), 0.0).rgb;
    float3 k = gSceneCopy.SampleLevel(sClamp, i.uv + t * float2( 0.5, 0.5), 0.0).rgb;
    float3 l = gSceneCopy.SampleLevel(sClamp, i.uv + t * float2(-1, 1), 0.0).rgb;
    float3 m = gSceneCopy.SampleLevel(sClamp, i.uv + t * float2( 0, 1), 0.0).rgb;
    float3 n = gSceneCopy.SampleLevel(sClamp, i.uv + t * float2( 1, 1), 0.0).rgb;
    float3 col = (d + e + j + k) * 0.125;
    col += (a + b + f + g) * 0.03125;
    col += (b + c + g + h) * 0.03125;
    col += (f + g + l + m) * 0.03125;
    col += (g + h + m + n) * 0.03125;
    float threshold = gExtraFlags.z;
    if (threshold > 0.0) {
        float brightness = max(col.r, max(col.g, col.b));
        float knee = max(threshold * 0.5, 0.0001);
        float soft = clamp(brightness - threshold + knee, 0.0, 2.0 * knee);
        soft = soft * soft / (4.0 * knee);
        float contribution = max(soft, brightness - threshold) / max(brightness, 0.0001);
        col *= contribution;
    }
    return float4(col, 1.0);
}
float4 PS_BloomUp(FSOut i) : SV_TARGET {
    float2 t = gBloomTexel_Aspect.xy * gExtraFlags.w;
    float3 col = gSceneCopy.SampleLevel(sClamp, i.uv, 0.0).rgb * 4.0;
    col += gSceneCopy.SampleLevel(sClamp, i.uv + float2(-t.x, 0), 0.0).rgb * 2.0;
    col += gSceneCopy.SampleLevel(sClamp, i.uv + float2( t.x, 0), 0.0).rgb * 2.0;
    col += gSceneCopy.SampleLevel(sClamp, i.uv + float2(0, -t.y), 0.0).rgb * 2.0;
    col += gSceneCopy.SampleLevel(sClamp, i.uv + float2(0,  t.y), 0.0).rgb * 2.0;
    col += gSceneCopy.SampleLevel(sClamp, i.uv + float2(-t.x,-t.y), 0.0).rgb;
    col += gSceneCopy.SampleLevel(sClamp, i.uv + float2( t.x,-t.y), 0.0).rgb;
    col += gSceneCopy.SampleLevel(sClamp, i.uv + float2(-t.x, t.y), 0.0).rgb;
    col += gSceneCopy.SampleLevel(sClamp, i.uv + float2( t.x, t.y), 0.0).rgb;
    return float4(col * 0.0625, 1.0);
}
float4 PS_BloomComposite(FSOut i) : SV_TARGET {
    float3 scene = gSceneCopy.SampleLevel(sClamp, i.uv, 0.0).rgb;
    float3 bloom = scene * float3(0.94, 0.84, 1.0) * gExtraFlags.z;
    float3 col = bloom;
    col = (col * (2.51 * col + 0.03)) / max(col * (2.43 * col + 0.59) + 0.14, 0.0001);
    return float4(ToLinear(saturate(col)), 1.0);
}
)HLSL";
} // namespace YamatoPortalVfx
