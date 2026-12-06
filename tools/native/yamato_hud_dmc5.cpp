#include "yamato_hud_dmc5.h"
#include "config.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace YamatoHudDmc5 {

namespace {

constexpr float kPi = 3.1415926535f;

template <typename T>
void SafeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

struct alignas(16) Ui2DCBData {
    float screenParams[4]; // x=2/W, y=-2/H, z=rtvIsSrgb (0/1), w=mode (0..5)
};

struct alignas(16) DtRuneCBData {
    float screenAndRect[4]; // x=2/W, y=-2/H, z=cx_px, w=cy_px
    float halfSizeAndUv[4]; // x=halfW_px, y=halfH_px, z=fill (0..1), w=timeSec
    float edgeFlags[4];     // x=isFirst, y=isLast, z=isStepRight, w=isFull
    float styleParams[4];   // x=flashOrIntensity, y=masterAlpha, z=rtvIsSrgb, w=isGhost
};

// 100% Authentic DMC5 Vergil DT Gauge Shaders (ui1027.gui.270020 + HUD_DT_in/Out + DT_ATOS)
const char* const kShaderDtRuneSrc = R"(
cbuffer CBDtRune : register(b0) {
    float4 uScreenRect;  // x=2/W, y=-2/H, z=cx, w=cy
    float4 uSizeFillT;   // x=halfW, y=halfH, z=fill, w=timeSec
    float4 uEdgeFlags;   // x=isFirst, y=isLast, z=isStepRight, w=isFull
    float4 uStyleParams; // x=flashOrIntensity, y=masterAlpha, z=rtvIsSrgb, w=isGhost
};
struct PS_IN {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};
PS_IN VS_DtQuad(uint id : SV_VertexID) {
    static const float2 kUV[6] = {
        float2(0.0f, 0.0f), float2(1.0f, 0.0f), float2(1.0f, 1.0f),
        float2(0.0f, 0.0f), float2(1.0f, 1.0f), float2(0.0f, 1.0f)
    };
    float2 uv = kUV[id];
    float2 px = float2(uScreenRect.z + (uv.x * 2.0f - 1.0f) * uSizeFillT.x,
                       uScreenRect.w + (uv.y * 2.0f - 1.0f) * uSizeFillT.y);
    PS_IN o;
    o.pos = float4(px.x * uScreenRect.x - 1.0f, px.y * uScreenRect.y + 1.0f, 0.0f, 1.0f);
    o.uv  = uv;
    return o;
}
Texture2D texA : register(t0);
Texture2D texB : register(t1);
SamplerState sampClamp : register(s0);
SamplerState sampWrap  : register(s1);

float3 DtToOutRgb(float3 c) {
    return (uStyleParams.z > 0.5f) ? pow(max(c, 0.0f), 2.2f) : c;
}

// Layer 1: Inner 50-degree parallelogram fill (Slot 18 DT_Gauge_ALP + Slot 19 DTNoise_IAM)
float4 PS_DtFill(PS_IN i) : SV_TARGET {
    float mask = texA.Sample(sampClamp, i.uv).a;
    if (mask <= 0.002f) return float4(0.0f, 0.0f, 0.0f, 0.0f);

    float fill    = saturate(uSizeFillT.z);
    float timeSec = uSizeFillT.w;
    float isFull  = uEdgeFlags.w;
    float flash   = uStyleParams.x;
    float mAlpha  = uStyleParams.y;
    float isGhost = uStyleParams.w;

    if (isGhost > 0.5f) {
        float pulse = 0.45f + 0.40f * sin(timeSec * 4.5f);
        float3 gRgb = DtToOutRgb(float3(0.56f, 0.28f, 0.94f) * (0.75f + 0.35f * pulse));
        float gA    = mask * (0.34f + 0.16f * pulse) * mAlpha;
        return float4(gRgb * gA, gA);
    }

    float vIn  = saturate((i.uv.y - 0.250f) / 0.500f);
    float xInL = 0.570f - vIn * (0.570f - 0.168f);
    float uIn  = saturate((i.uv.x - xInL) / 0.270f);
    float fMask = (fill >= 0.999f) ? 1.0f : saturate((fill - uIn) * 20.0f + 0.5f);

    float n1 = texB.Sample(sampWrap, i.uv * 1.6f + float2(-0.059f, -0.210f) * timeSec).r;
    float n2 = texB.Sample(sampWrap, i.uv * 2.4f + float2( 0.051f, -0.179f) * timeSec).r;
    float plasma = saturate(0.55f * n1 + 0.45f * n2);

    float3 cTop = float3(0.82f, 0.44f, 1.00f);
    float3 cMid = float3(0.62f, 0.31f, 0.99f);
    float3 cBot = float3(0.46f, 0.22f, 0.94f);
    float3 grad = (vIn < 0.5f) ? lerp(cTop, cMid, vIn * 2.0f) : lerp(cMid, cBot, (vIn - 0.5f) * 2.0f);

    float3 filledRgb = saturate(grad * (0.80f + 0.36f * plasma) + float3(0.16f, 0.08f, 0.18f) * plasma * plasma);
    filledRgb = (isFull > 0.5f)
        ? saturate(filledRgb + float3(0.32f, 0.24f, 0.38f) * flash)
        : (filledRgb * 0.72f);

    float3 emptyRgb = float3(0.10f, 0.09f, 0.16f);
    float3 rgb = lerp(emptyRgb, filledRgb, fMask);
    float a = mask * lerp(0.72f, 0.98f, fMask) * mAlpha;
    float3 outRgb = DtToOutRgb(rgb);
    return float4(outRgb * a, a);
}

// Layer 2: 3D Normal-Mapped Beveled Frame & Dark Metallic Dividers (Slot 16 ATOS + Slot 17 NRMR)
float4 PS_DtFrame(PS_IN i) : SV_TARGET {
    float4 atos = texA.Sample(sampClamp, i.uv);
    float frameA = atos.r;
    if (frameA <= 0.002f) return float4(0.0f, 0.0f, 0.0f, 0.0f);

    float4 nrmr = texB.Sample(sampClamp, i.uv);
    float fill        = saturate(uSizeFillT.z);
    float timeSec     = uSizeFillT.w;
    float isFirst     = uEdgeFlags.x;
    float isLast      = uEdgeFlags.y;
    float isStepRight = uEdgeFlags.z;
    float isFull      = uEdgeFlags.w;
    float flash       = uStyleParams.x;
    float mAlpha      = uStyleParams.y;
    float isGhost     = uStyleParams.w;

    float vF = (i.uv.y - 0.195f) / 0.610f;
    float uF = (i.uv.x - (0.547f - vF * 0.496f)) / 0.402f;
    float topRail = saturate((0.12f - vF) * 18.0f + 0.5f);
    float botRail = saturate((vF - 0.88f) * 18.0f + 0.5f);
    float tbMax   = max(topRail, botRail);
    float lWall   = saturate((0.18f - uF) * 14.0f + 0.5f) * (1.0f - tbMax);
    float rWall   = saturate((uF - 0.82f) * 14.0f + 0.5f) * (1.0f - tbMax);

    float perim = tbMax;
    if (isFirst > 0.5f)     perim = max(perim, lWall);
    if (isLast > 0.5f)      perim = max(perim, rWall);
    if (isStepRight > 0.5f) perim = max(perim, rWall * saturate((vF - 0.72f) * 14.0f + 0.5f));

    float nx = nrmr.r * 2.0f - 1.0f;
    float ny = -(nrmr.g * 2.0f - 1.0f);
    float nz = sqrt(saturate(1.0f - nx * nx - ny * ny));
    float3 n = normalize(float3(nx, ny, nz));
    float rough = nrmr.a;

    float3 L = normalize(float3(-0.30f, 0.50f, 0.81f));
    float3 H = normalize(L + float3(0.0f, 0.0f, 1.0f));
    float ndotl = saturate(dot(n, L));
    float spec  = pow(saturate(dot(n, H)), 16.0f + (1.0f - rough) * 40.0f) * (0.35f + 0.65f * (1.0f - rough));

    float3 metalRgb = float3(0.20f, 0.19f, 0.30f) * (0.55f + 0.75f * ndotl)
                    + float3(0.45f, 0.42f, 0.62f) * (spec * 0.45f);
    float bevelEdge = saturate(atos.r - atos.a);
    float3 litRim = float3(0.74f, 0.50f, 1.00f) * (0.55f + 0.55f * ndotl) * (0.85f + 0.25f * atos.g)
                  + float3(0.96f, 0.80f, 1.00f) * (spec * 0.75f + bevelEdge * 0.40f);

    float3 frameRgb;
    float outA = frameA * mAlpha;
    if (isGhost > 0.5f) {
        float pulse = 0.50f + 0.50f * sin(timeSec * 4.5f);
        frameRgb = lerp(metalRgb * 0.75f, litRim * 1.12f, perim * (0.55f + 0.45f * pulse));
        outA *= (0.55f + 0.35f * pulse);
    } else {
        float rimCharge = (isFull > 0.5f) ? 1.0f : (0.32f + 0.45f * fill);
        frameRgb = lerp(metalRgb, litRim, saturate(perim * rimCharge));
        if (isFull > 0.5f && flash > 0.01f) {
            frameRgb = saturate(frameRgb + float3(0.36f, 0.22f, 0.42f) * (flash * (0.45f + 0.55f * perim)));
        }
    }

    float3 outRgb = DtToOutRgb(saturate(frameRgb));
    return float4(outRgb * outA, outA);
}

// Layer 3b: Scrolling Rail Edge Flame Wisps (Slot 20 DT_ATOS, Additive ONE/ONE)
float4 PS_DtEdgeWisps(PS_IN i) : SV_TARGET {
    float band    = texA.Sample(sampClamp, i.uv).r;
    if (band <= 0.002f) return float4(0.0f, 0.0f, 0.0f, 0.0f);
    float timeSec = uSizeFillT.w;
    float intens  = uStyleParams.x;
    float mAlpha  = uStyleParams.y;

    float gW = texA.Sample(sampWrap, float2(i.uv.x * 2.2f + 0.23f * timeSec, i.uv.y)).g;
    float bW = texA.Sample(sampWrap, float2(i.uv.x * 2.8f - 0.37f * timeSec, i.uv.y)).b;
    float endFade = pow(saturate(sin(3.14159265f * i.uv.x)), 0.70f);
    float e = band * (0.20f + 1.55f * gW * bW) * endFade * intens * mAlpha;
    float3 col = DtToOutRgb(float3(0.85f, 0.55f, 1.00f));
    return float4(col * e, 0.0f);
}
)";

const char* const kShaderUi2DSrc = R"(
cbuffer CBUi2D : register(b0) {
    float4 uScreen; // x=2/W, y=-2/H, z=rtvIsSrgb, w=mode
};
struct VS_IN {
    float2 pos : POSITION;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};
struct PS_IN {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};
PS_IN VS_Ui2D(VS_IN i) {
    PS_IN o;
    o.pos = float4(i.pos.x * uScreen.x - 1.0f, i.pos.y * uScreen.y + 1.0f, 0.0f, 1.0f);
    o.uv  = i.uv;
    o.col = i.col;
    return o;
}
Texture2D texUi : register(t0);
SamplerState sampUi : register(s0);

float3 SrgbToLin(float3 c) {
    return (uScreen.z > 0.5f) ? pow(max(c, 0.0f), 2.2f) : c;
}

float4 PS_Ui2D(PS_IN i) : SV_TARGET {
    float mode = uScreen.w;
    float3 tintLin = SrgbToLin(i.col.rgb);

    if (mode < 0.5f) {
        // Mode 0: Solid / gradient colored vector primitive (straight alpha)
        return float4(tintLin, saturate(i.col.a));
    } else if (mode < 1.5f) {
        // Mode 1: Crisp R8_UNORM dynamic glyph atlas (straight alpha)
        float cov = texUi.Sample(sampUi, i.uv).r;
        // Slight gamma lift on sRGB RTV keeps thin CJK strokes razor-sharp like DirectWrite
        if (uScreen.z > 0.5f) {
            cov = pow(saturate(cov), 0.86f);
        }
        return float4(tintLin, saturate(cov * i.col.a));
    } else if (mode < 2.5f) {
        // Mode 2: Premultiplied RGBA DMC5 Texture (blend: ONE, INV_SRC_ALPHA)
        float4 s = texUi.Sample(sampUi, i.uv);
        float outA = saturate(s.a * i.col.a);
        if (outA <= 0.0002f) return float4(0.0f, 0.0f, 0.0f, 0.0f);
        if (uScreen.z > 0.5f) {
            float safeA = max(s.a, 0.004f);
            float3 unp  = min(s.rgb / safeA, 4.0f);
            float3 lin  = pow(max(unp, 0.0f), 2.2f) * tintLin;
            return float4(lin * outA, outA);
        }
        return float4(s.rgb * i.col.rgb * i.col.a, outA);
    } else if (mode < 3.5f) {
        // Mode 3: Straight RGBA Texture (blend: SRC_ALPHA, INV_SRC_ALPHA)
        float4 s = texUi.Sample(sampUi, i.uv);
        float3 rgb = SrgbToLin(s.rgb) * tintLin;
        return float4(rgb, saturate(s.a * i.col.a));
    } else if (mode < 4.5f) {
        // Mode 4: Straight Additive Glow Texture (blend: ONE, ONE)
        float4 s = texUi.Sample(sampUi, i.uv);
        float3 rgb = SrgbToLin(s.rgb) * tintLin;
        return float4(rgb * saturate(s.a * i.col.a), 0.0f);
    } else {
        // Mode 5: Premultiplied Additive Glow Texture (blend: ONE, ONE)
        float4 s = texUi.Sample(sampUi, i.uv);
        float outA = saturate(s.a * i.col.a);
        if (uScreen.z > 0.5f) {
            float safeA = max(s.a, 0.004f);
            float3 unp  = min(s.rgb / safeA, 4.0f);
            float3 lin  = pow(max(unp, 0.0f), 2.2f) * tintLin;
            return float4(lin * outA, 0.0f);
        }
        return float4(s.rgb * i.col.rgb * i.col.a, 0.0f);
    }
}
)";

float Clamp01(float v) {
    return std::max(0.0f, std::min(1.0f, v));
}

float EaseOutCubic(float t) {
    float u = 1.0f - Clamp01(t);
    return 1.0f - u * u * u;
}

float EaseInOutQuad(float t) {
    t = Clamp01(t);
    return (t < 0.5f) ? (2.0f * t * t) : (1.0f - 2.0f * (1.0f - t) * (1.0f - t));
}

} // namespace

// =========================================================================
// String & Number Formatting Helpers
// =========================================================================

std::wstring Utf8ToWide(const char* utf8) {
    if (!utf8 || !utf8[0]) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (n <= 1) return L"";
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, &out[0], n);
    return out;
}

std::wstring FormatCommaInt64(int64_t val) {
    bool neg = (val < 0);
    uint64_t uval = neg ? static_cast<uint64_t>(-(val + 1)) + 1ULL : static_cast<uint64_t>(val);
    wchar_t raw[32] = {};
    int len = 0;
    do {
        raw[len++] = static_cast<wchar_t>(L'0' + (uval % 10ULL));
        uval /= 10ULL;
    } while (uval > 0ULL && len < 30);

    std::wstring out;
    out.reserve(static_cast<size_t>(len + len / 3 + 2));
    if (neg) out.push_back(L'-');
    for (int i = len - 1; i >= 0; --i) {
        out.push_back(raw[i]);
        if (i > 0 && (i % 3) == 0) out.push_back(L',');
    }
    return out;
}

std::wstring FormatSignedCommaInt64(int64_t delta) {
    if (delta > 0) return L"+" + FormatCommaInt64(delta);
    return FormatCommaInt64(delta);
}

// =========================================================================
// Ui2DRenderer Implementation
// =========================================================================

bool Ui2DRenderer::Init(ID3D11Device* dev, ID3D11DeviceContext* ctx, FnD3DCompile fnCompile) {
    if (ready_) return true;
    if (!dev || !ctx || !fnCompile) return false;

    dev_ = dev;
    ctx_ = ctx;

    // 1. Compile UI2D shaders
    ID3DBlob* vsBlob = nullptr;
    ID3DBlob* psBlob = nullptr;
    ID3DBlob* errBlob = nullptr;
    HRESULT hr = fnCompile(kShaderUi2DSrc, std::strlen(kShaderUi2DSrc), nullptr, nullptr, nullptr,
                           "VS_Ui2D", "vs_4_0", 0, 0, &vsBlob, &errBlob);
    if (FAILED(hr) || !vsBlob) {
        if (errBlob) {
            LogMsg("Ui2D VS compile failed: %s", reinterpret_cast<const char*>(errBlob->GetBufferPointer()));
            errBlob->Release();
        }
        SafeRelease(vsBlob);
        return false;
    }
    SafeRelease(errBlob);

    hr = fnCompile(kShaderUi2DSrc, std::strlen(kShaderUi2DSrc), nullptr, nullptr, nullptr,
                   "PS_Ui2D", "ps_4_0", 0, 0, &psBlob, &errBlob);
    if (FAILED(hr) || !psBlob) {
        if (errBlob) {
            LogMsg("Ui2D PS compile failed: %s", reinterpret_cast<const char*>(errBlob->GetBufferPointer()));
            errBlob->Release();
        }
        SafeRelease(vsBlob);
        SafeRelease(psBlob);
        return false;
    }
    SafeRelease(errBlob);

    hr = dev_->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &vs_);
    if (SUCCEEDED(hr)) {
        hr = dev_->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &ps_);
    }
    D3D11_INPUT_ELEMENT_DESC ied[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT,       0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0,  8, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    if (SUCCEEDED(hr)) {
        hr = dev_->CreateInputLayout(ied, 3, vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), &il_);
    }
    SafeRelease(vsBlob);
    SafeRelease(psBlob);
    if (FAILED(hr)) {
        Shutdown();
        return false;
    }

    // 2. Dynamic Vertex Buffer & Constant Buffer
    D3D11_BUFFER_DESC vbd{};
    vbd.ByteWidth      = static_cast<UINT>(kMaxVerts * sizeof(Vertex));
    vbd.Usage          = D3D11_USAGE_DYNAMIC;
    vbd.BindFlags      = D3D11_BIND_VERTEX_BUFFER;
    vbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(dev_->CreateBuffer(&vbd, nullptr, &vb_))) {
        Shutdown();
        return false;
    }

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth      = sizeof(Ui2DCBData);
    cbd.Usage          = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(dev_->CreateBuffer(&cbd, nullptr, &cb_))) {
        Shutdown();
        return false;
    }

    // 2b. Authentic DMC5 Vergil DT Gauge Shaders (VS_DtQuad + PS_DtFill/Frame/EdgeWisps)
    {
        auto compileDtPs = [&](const char* entry, ID3D11PixelShader** outPS) {
            ID3DBlob* b = nullptr;
            ID3DBlob* err = nullptr;
            HRESULT h = fnCompile(kShaderDtRuneSrc, std::strlen(kShaderDtRuneSrc), nullptr, nullptr, nullptr,
                                  entry, "ps_4_0", 0, 0, &b, &err);
            if (SUCCEEDED(h) && b) {
                dev_->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, outPS);
            } else if (err) {
                LogMsg("DT PS %s compile failed: %s", entry, reinterpret_cast<const char*>(err->GetBufferPointer()));
            }
            SafeRelease(b);
            SafeRelease(err);
        };
        ID3DBlob* dtVsB = nullptr;
        ID3DBlob* dtErr = nullptr;
        if (SUCCEEDED(fnCompile(kShaderDtRuneSrc, std::strlen(kShaderDtRuneSrc), nullptr, nullptr, nullptr,
                                "VS_DtQuad", "vs_4_0", 0, 0, &dtVsB, &dtErr)) && dtVsB) {
            dev_->CreateVertexShader(dtVsB->GetBufferPointer(), dtVsB->GetBufferSize(), nullptr, &vsDt_);
            compileDtPs("PS_DtFill",      &psDtFill_);
            compileDtPs("PS_DtFrame",     &psDtFrame_);
            compileDtPs("PS_DtEdgeWisps", &psDtWisps_);

            D3D11_BUFFER_DESC cbdDt{};
            cbdDt.ByteWidth      = sizeof(DtRuneCBData);
            cbdDt.Usage          = D3D11_USAGE_DYNAMIC;
            cbdDt.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
            cbdDt.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            dev_->CreateBuffer(&cbdDt, nullptr, &cbDt_);
        } else if (dtErr) {
            LogMsg("DT VS compile failed: %s", reinterpret_cast<const char*>(dtErr->GetBufferPointer()));
        }
        SafeRelease(dtVsB);
        SafeRelease(dtErr);
    }

    // 3. Sampler, Blend, Rasterizer, DepthStencil states
    D3D11_SAMPLER_DESC sd{};
    sd.Filter   = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD   = D3D11_FLOAT32_MAX;
    dev_->CreateSamplerState(&sd, &sampClamp_);

    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    dev_->CreateSamplerState(&sd, &sampWrap_);

    D3D11_BLEND_DESC bld{};
    bld.RenderTarget[0].BlendEnable           = TRUE;
    bld.RenderTarget[0].SrcBlend              = D3D11_BLEND_SRC_ALPHA;
    bld.RenderTarget[0].DestBlend             = D3D11_BLEND_INV_SRC_ALPHA;
    bld.RenderTarget[0].BlendOp               = D3D11_BLEND_OP_ADD;
    bld.RenderTarget[0].SrcBlendAlpha         = D3D11_BLEND_ONE;
    bld.RenderTarget[0].DestBlendAlpha        = D3D11_BLEND_INV_SRC_ALPHA;
    bld.RenderTarget[0].BlendOpAlpha          = D3D11_BLEND_OP_ADD;
    bld.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    dev_->CreateBlendState(&bld, &blendAlpha_);

    bld.RenderTarget[0].SrcBlend  = D3D11_BLEND_ONE;
    bld.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    dev_->CreateBlendState(&bld, &blendPremul_);

    bld.RenderTarget[0].SrcBlend  = D3D11_BLEND_ONE;
    bld.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    dev_->CreateBlendState(&bld, &blendAddOne_);

    D3D11_RASTERIZER_DESC rsd{};
    rsd.FillMode        = D3D11_FILL_SOLID;
    rsd.CullMode        = D3D11_CULL_NONE;
    rsd.DepthClipEnable = TRUE;
    dev_->CreateRasterizerState(&rsd, &rsNoCull_);

    D3D11_DEPTH_STENCIL_DESC dsd{};
    dsd.DepthEnable = FALSE;
    dev_->CreateDepthStencilState(&dsd, &dssNoDepth_);

    // 4. GDI Scratch DIBSection (128x128 32-bit top-down) + Font Buckets
    //    Initialized BEFORE CreateTexture2D so Orb HUD glyphs ("0123456789,+- ") can be
    //    pre-baked directly into initData on the CPU with ZERO ID3D11DeviceContext calls
    //    and ZERO first-kill TextOutW/GdiFlush/UpdateSubresource frame hitches!
    gdiDc_ = CreateCompatibleDC(nullptr);
    if (!gdiDc_) {
        Shutdown();
        return false;
    }
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = kScratchSize;
    bmi.bmiHeader.biHeight      = -kScratchSize; // top-down
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    gdiBmp_ = CreateDIBSection(gdiDc_, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!gdiBmp_ || !bits) {
        Shutdown();
        return false;
    }
    gdiBits_   = static_cast<uint32_t*>(bits);
    gdiOldBmp_ = SelectObject(gdiDc_, gdiBmp_);
    SetTextColor(gdiDc_, RGB(255, 255, 255));
    SetBkMode(gdiDc_, TRANSPARENT);

    static const int kBucketHeights[kNumSizeBuckets] = {22, 32, 44};
    for (int b = 0; b < kNumSizeBuckets; ++b) {
        for (int isBold = 0; isBold < 2; ++isBold) {
            int slot = b * 2 + isBold;
            FontBucket& fb = fonts_[slot];
            fb.pxH = kBucketHeights[b];
            int asciiWeight = isBold ? FW_BOLD : FW_SEMIBOLD;
            int cjkWeight   = isBold ? FW_BOLD : FW_NORMAL;

            fb.asciiFont = CreateFontW(
                -fb.pxH, 0, 0, 0, asciiWeight, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            fb.cjkFont = CreateFontW(
                -fb.pxH, 0, 0, 0, cjkWeight, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
            if (!fb.cjkFont) {
                fb.cjkFont = CreateFontW(
                    -fb.pxH, 0, 0, 0, cjkWeight, FALSE, FALSE, FALSE,
                    GB2312_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                    ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei");
            }

            TEXTMETRICW tmA{}, tmC{};
            if (fb.asciiFont) {
                HGDIOBJ oldF = SelectObject(gdiDc_, fb.asciiFont);
                GetTextMetricsW(gdiDc_, &tmA);
                // Precompute max digit advance for jitter-free tabular counters
                float maxDig = 0.0f;
                for (wchar_t d = L'0'; d <= L'9'; ++d) {
                    SIZE sz{};
                    if (GetTextExtentPoint32W(gdiDc_, &d, 1, &sz)) {
                        maxDig = std::max(maxDig, static_cast<float>(sz.cx));
                    }
                }
                fb.tabularDigitAdv = (maxDig > 1.0f) ? maxDig : static_cast<float>(fb.pxH) * 0.56f;
                SelectObject(gdiDc_, oldF);
            }
            if (fb.cjkFont) {
                HGDIOBJ oldF = SelectObject(gdiDc_, fb.cjkFont);
                GetTextMetricsW(gdiDc_, &tmC);
                SelectObject(gdiDc_, oldF);
            }
            fb.asciiAscent  = tmA.tmAscent > 0 ? tmA.tmAscent : fb.pxH;
            fb.cjkAscent    = tmC.tmAscent > 0 ? tmC.tmAscent : fb.asciiAscent;
            fb.commonAscent = std::max(fb.asciiAscent, fb.cjkAscent);
            int descA = tmA.tmDescent > 0 ? tmA.tmDescent : 4;
            int descC = tmC.tmDescent > 0 ? tmC.tmDescent : descA;
            fb.lineHeight   = fb.commonAscent + std::max(descA, descC);
        }
    }

    // 5. Pre-warm Orb HUD glyphs ("0123456789,+- ") across all 6 font slots (22/32/44px regular+bold)
    //    into the initial R8_UNORM atlas buffer before CreateTexture2D (zero UpdateSubresource hazard!).
    atlasCurX_   = 2;
    atlasCurY_   = 2;
    atlasShelfH_ = 0;
    glyphCache_.clear();
    glyphCache_.reserve(256);

    std::vector<uint8_t> atlasInit(static_cast<size_t>(kAtlasW * kAtlasH), 0);
    static constexpr const wchar_t* kOrbPrewarmChars = L"0123456789,+- ";
    for (int slot = 0; slot < kNumFontSlots; ++slot) {
        for (const wchar_t* p = kOrbPrewarmChars; *p != L'\0'; ++p) {
            RasterizeGlyphImpl(slot, *p, atlasInit.data());
        }
    }

    // 6. Dynamic On-Demand R8_UNORM Glyph Atlas (1024 x 2048 = 2 MB VRAM), uploaded pre-warmed
    D3D11_TEXTURE2D_DESC atd{};
    atd.Width            = kAtlasW;
    atd.Height           = kAtlasH;
    atd.MipLevels        = 1;
    atd.ArraySize        = 1;
    atd.Format           = DXGI_FORMAT_R8_UNORM;
    atd.SampleDesc.Count = 1;
    atd.Usage            = D3D11_USAGE_DEFAULT;
    atd.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA initData{atlasInit.data(), static_cast<UINT>(kAtlasW), 0};
    if (FAILED(dev_->CreateTexture2D(&atd, &initData, &atlasTex_)) || !atlasTex_) {
        Shutdown();
        return false;
    }
    if (FAILED(dev_->CreateShaderResourceView(atlasTex_, nullptr, &atlasSRV_)) || !atlasSRV_) {
        Shutdown();
        return false;
    }

    verts_.reserve(4096);
    batches_.reserve(128);
    dtCmds_.reserve(32);

    ready_ = true;
    LogMsg("Ui2DRenderer initialized (1024x2048 R8 CJK+English atlas, prewarmed=%zu glyphs, dtShader=%d)",
           glyphCache_.size(), IsDtShaderReady() ? 1 : 0);
    return true;
}

void Ui2DRenderer::Shutdown() {
    ready_ = false;
    glyphCache_.clear();
    verts_.clear();
    batches_.clear();
    dtCmds_.clear();

    for (int i = 0; i < kNumFontSlots; ++i) {
        if (fonts_[i].asciiFont) { DeleteObject(fonts_[i].asciiFont); fonts_[i].asciiFont = nullptr; }
        if (fonts_[i].cjkFont)   { DeleteObject(fonts_[i].cjkFont);   fonts_[i].cjkFont   = nullptr; }
    }
    if (gdiDc_) {
        if (gdiOldBmp_) { SelectObject(gdiDc_, gdiOldBmp_); gdiOldBmp_ = nullptr; }
        if (gdiBmp_)    { DeleteObject(gdiBmp_); gdiBmp_ = nullptr; }
        DeleteDC(gdiDc_);
        gdiDc_ = nullptr;
    }
    gdiBits_ = nullptr;

    SafeRelease(atlasSRV_);
    SafeRelease(atlasTex_);
    SafeRelease(dssNoDepth_);
    SafeRelease(rsNoCull_);
    SafeRelease(blendAddOne_);
    SafeRelease(blendPremul_);
    SafeRelease(blendAlpha_);
    SafeRelease(sampWrap_);
    SafeRelease(sampClamp_);
    SafeRelease(cbDt_);
    SafeRelease(psDtWisps_);
    SafeRelease(psDtFrame_);
    SafeRelease(psDtFill_);
    SafeRelease(vsDt_);
    SafeRelease(cb_);
    SafeRelease(vb_);
    SafeRelease(il_);
    SafeRelease(ps_);
    SafeRelease(vs_);
    dev_ = nullptr;
    ctx_ = nullptr;
}

void Ui2DRenderer::BeginFrame(float screenW, float screenH, bool rtvIsSrgb) {
    screenW_   = std::max(1.0f, screenW);
    screenH_   = std::max(1.0f, screenH);
    rtvIsSrgb_ = rtvIsSrgb;
    verts_.clear();
    batches_.clear();
    dtCmds_.clear();
}

void Ui2DRenderer::DrawDtShaderQuad(int dtPassKind,
                                    ID3D11ShaderResourceView* srv0,
                                    ID3D11ShaderResourceView* srv1,
                                    float cx, float cy, float halfW, float halfH,
                                    float fill, float timeSec,
                                    float isFirst, float isLast, float isStepRight, float isFull,
                                    float flashOrIntensity, float masterAlpha, float isGhost) {
    if (!ready_ || !IsDtShaderReady() || !srv0) return;
    Batch b{};
    b.isDtCmd = true;
    b.mode    = dtPassKind;
    b.blend   = (dtPassKind == 2) ? UiBlend::PremulAdditive : UiBlend::Premul;
    b.srv     = srv0;
    b.srv1    = srv1;
    b.start   = static_cast<uint32_t>(dtCmds_.size());
    b.count   = 1;
    batches_.push_back(b);

    DtDrawCmd cmd{};
    cmd.cx = cx; cmd.cy = cy; cmd.halfW = halfW; cmd.halfH = halfH;
    cmd.fill = fill; cmd.timeSec = timeSec;
    cmd.isFirst = isFirst; cmd.isLast = isLast; cmd.isStepRight = isStepRight; cmd.isFull = isFull;
    cmd.flashOrIntensity = flashOrIntensity; cmd.masterAlpha = masterAlpha; cmd.isGhost = isGhost;
    dtCmds_.push_back(cmd);
}

void Ui2DRenderer::PushTriInternal(int mode, UiBlend blend, ID3D11ShaderResourceView* srv,
                                   const Vertex& v0, const Vertex& v1, const Vertex& v2) {
    if (!ready_ || verts_.size() + 3 > kMaxVerts) return;
    if (batches_.empty() ||
        batches_.back().isDtCmd ||
        batches_.back().mode != mode ||
        batches_.back().blend != blend ||
        batches_.back().srv != srv) {
        Batch b{};
        b.isDtCmd = false;
        b.mode  = mode;
        b.blend = blend;
        b.srv   = srv;
        b.start = static_cast<uint32_t>(verts_.size());
        b.count = 0;
        batches_.push_back(b);
    }
    verts_.push_back(v0);
    verts_.push_back(v1);
    verts_.push_back(v2);
    batches_.back().count += 3;
}

void Ui2DRenderer::PushQuadInternal(int mode, UiBlend blend, ID3D11ShaderResourceView* srv,
                                    const Vertex& v0, const Vertex& v1, const Vertex& v2, const Vertex& v3) {
    if (!ready_ || verts_.size() + 6 > kMaxVerts) return;
    if (batches_.empty() ||
        batches_.back().isDtCmd ||
        batches_.back().mode != mode ||
        batches_.back().blend != blend ||
        batches_.back().srv != srv) {
        Batch b{};
        b.isDtCmd = false;
        b.mode  = mode;
        b.blend = blend;
        b.srv   = srv;
        b.start = static_cast<uint32_t>(verts_.size());
        b.count = 0;
        batches_.push_back(b);
    }
    verts_.push_back(v0);
    verts_.push_back(v1);
    verts_.push_back(v2);
    verts_.push_back(v0);
    verts_.push_back(v2);
    verts_.push_back(v3);
    batches_.back().count += 6;
}

void Ui2DRenderer::Flush() {
    if (!ready_ || !ctx_ || batches_.empty()) return;

    if (!verts_.empty()) {
        D3D11_MAPPED_SUBRESOURCE mv{};
        if (FAILED(ctx_->Map(vb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mv))) return;
        std::memcpy(mv.pData, verts_.data(), verts_.size() * sizeof(Vertex));
        ctx_->Unmap(vb_, 0);
    }

    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->RSSetState(rsNoCull_);
    ctx_->OMSetDepthStencilState(dssNoDepth_, 0);
    ID3D11SamplerState* samps[2] = {sampClamp_, sampWrap_ ? sampWrap_ : sampClamp_};
    ctx_->PSSetSamplers(0, 2, samps);

    FLOAT zeroBF[4] = {0, 0, 0, 0};
    int activePipeline = 0; // 0=none, 1=quad, 2=dt
    int lastMode = -1;
    UiBlend lastBlend = static_cast<UiBlend>(255);
    ID3D11ShaderResourceView* lastSrv0 = reinterpret_cast<ID3D11ShaderResourceView*>(1);
    ID3D11ShaderResourceView* lastSrv1 = reinterpret_cast<ID3D11ShaderResourceView*>(1);

    for (const auto& b : batches_) {
        if (b.count == 0) continue;

        if (b.blend != lastBlend) {
            ID3D11BlendState* bs = blendAlpha_;
            if (b.blend == UiBlend::Premul) bs = blendPremul_;
            else if (b.blend == UiBlend::Additive || b.blend == UiBlend::PremulAdditive) bs = blendAddOne_;
            ctx_->OMSetBlendState(bs, zeroBF, 0xFFFFFFFF);
            lastBlend = b.blend;
        }

        if (b.isDtCmd) {
            if (!IsDtShaderReady() || b.start >= dtCmds_.size()) continue;
            if (activePipeline != 2) {
                ctx_->VSSetShader(vsDt_, nullptr, 0);
                ctx_->IASetInputLayout(nullptr);
                ctx_->VSSetConstantBuffers(0, 1, &cbDt_);
                ctx_->PSSetConstantBuffers(0, 1, &cbDt_);
                activePipeline = 2;
                lastMode = -1;
            }
            ID3D11PixelShader* ps = (b.mode == 0) ? psDtFill_ : (b.mode == 1) ? psDtFrame_ : psDtWisps_;
            ctx_->PSSetShader(ps, nullptr, 0);

            const DtDrawCmd& c = dtCmds_[b.start];
            DtRuneCBData cbd{};
            cbd.screenAndRect[0] = 2.0f / screenW_;
            cbd.screenAndRect[1] = -2.0f / screenH_;
            cbd.screenAndRect[2] = c.cx;
            cbd.screenAndRect[3] = c.cy;
            cbd.halfSizeAndUv[0] = c.halfW;
            cbd.halfSizeAndUv[1] = c.halfH;
            cbd.halfSizeAndUv[2] = c.fill;
            cbd.halfSizeAndUv[3] = c.timeSec;
            cbd.edgeFlags[0]     = c.isFirst;
            cbd.edgeFlags[1]     = c.isLast;
            cbd.edgeFlags[2]     = c.isStepRight;
            cbd.edgeFlags[3]     = c.isFull;
            cbd.styleParams[0]   = c.flashOrIntensity;
            cbd.styleParams[1]   = c.masterAlpha;
            cbd.styleParams[2]   = rtvIsSrgb_ ? 1.0f : 0.0f;
            cbd.styleParams[3]   = c.isGhost;
            D3D11_MAPPED_SUBRESOURCE mc{};
            if (SUCCEEDED(ctx_->Map(cbDt_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mc))) {
                std::memcpy(mc.pData, &cbd, sizeof(cbd));
                ctx_->Unmap(cbDt_, 0);
            }

            ID3D11ShaderResourceView* srvs[2] = {b.srv, b.srv1};
            ctx_->PSSetShaderResources(0, 2, srvs);
            lastSrv0 = b.srv;
            lastSrv1 = b.srv1;
            ctx_->Draw(6, 0);
            continue;
        }

        if (activePipeline != 1) {
            ctx_->VSSetShader(vs_, nullptr, 0);
            ctx_->PSSetShader(ps_, nullptr, 0);
            ctx_->IASetInputLayout(il_);
            UINT stride = sizeof(Vertex), offset = 0;
            ctx_->IASetVertexBuffers(0, 1, &vb_, &stride, &offset);
            ctx_->VSSetConstantBuffers(0, 1, &cb_);
            ctx_->PSSetConstantBuffers(0, 1, &cb_);
            activePipeline = 1;
            lastMode = -1;
        }
        if (b.mode != lastMode) {
            Ui2DCBData cbd{};
            cbd.screenParams[0] = 2.0f / screenW_;
            cbd.screenParams[1] = -2.0f / screenH_;
            cbd.screenParams[2] = rtvIsSrgb_ ? 1.0f : 0.0f;
            cbd.screenParams[3] = static_cast<float>(b.mode);
            D3D11_MAPPED_SUBRESOURCE mc{};
            if (SUCCEEDED(ctx_->Map(cb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mc))) {
                std::memcpy(mc.pData, &cbd, sizeof(cbd));
                ctx_->Unmap(cb_, 0);
            }
            lastMode = b.mode;
        }
        if (b.srv != lastSrv0 || lastSrv1 != nullptr) {
            ID3D11ShaderResourceView* srvs[2] = {b.srv, nullptr};
            ctx_->PSSetShaderResources(0, 2, srvs);
            lastSrv0 = b.srv;
            lastSrv1 = nullptr;
        }
        ctx_->Draw(b.count, b.start);
    }

    ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};
    ctx_->PSSetShaderResources(0, 2, nullSrvs);
}

void Ui2DRenderer::DrawTri(float x0, float y0, float x1, float y1, float x2, float y2, const UiColor& col) {
    if (col.a <= 0.001f) return;
    Vertex a{x0, y0, 0, 0, col.r, col.g, col.b, col.a};
    Vertex b{x1, y1, 0, 0, col.r, col.g, col.b, col.a};
    Vertex c{x2, y2, 0, 0, col.r, col.g, col.b, col.a};
    PushTriInternal(0, UiBlend::Alpha, nullptr, a, b, c);
}

void Ui2DRenderer::DrawRect(float x, float y, float w, float h, const UiColor& col) {
    if (w <= 0.0f || h <= 0.0f || col.a <= 0.001f) return;
    Vertex v0{x,     y,     0, 0, col.r, col.g, col.b, col.a};
    Vertex v1{x + w, y,     0, 0, col.r, col.g, col.b, col.a};
    Vertex v2{x + w, y + h, 0, 0, col.r, col.g, col.b, col.a};
    Vertex v3{x,     y + h, 0, 0, col.r, col.g, col.b, col.a};
    PushQuadInternal(0, UiBlend::Alpha, nullptr, v0, v1, v2, v3);
}

void Ui2DRenderer::DrawRectGradientV(float x, float y, float w, float h, const UiColor& t, const UiColor& b) {
    if (w <= 0.0f || h <= 0.0f) return;
    Vertex v0{x,     y,     0, 0, t.r, t.g, t.b, t.a};
    Vertex v1{x + w, y,     0, 0, t.r, t.g, t.b, t.a};
    Vertex v2{x + w, y + h, 0, 0, b.r, b.g, b.b, b.a};
    Vertex v3{x,     y + h, 0, 0, b.r, b.g, b.b, b.a};
    PushQuadInternal(0, UiBlend::Alpha, nullptr, v0, v1, v2, v3);
}

void Ui2DRenderer::DrawRectGradientH(float x, float y, float w, float h, const UiColor& l, const UiColor& r) {
    if (w <= 0.0f || h <= 0.0f) return;
    Vertex v0{x,     y,     0, 0, l.r, l.g, l.b, l.a};
    Vertex v1{x + w, y,     0, 0, r.r, r.g, r.b, r.a};
    Vertex v2{x + w, y + h, 0, 0, r.r, r.g, r.b, r.a};
    Vertex v3{x,     y + h, 0, 0, l.r, l.g, l.b, l.a};
    PushQuadInternal(0, UiBlend::Alpha, nullptr, v0, v1, v2, v3);
}

void Ui2DRenderer::DrawSkewQuad(float x, float y, float w, float h, float skewX, const UiColor& col) {
    if (w <= 0.0f || h <= 0.0f || col.a <= 0.001f) return;
    Vertex v0{x + skewX,     y,     0, 0, col.r, col.g, col.b, col.a};
    Vertex v1{x + skewX + w, y,     0, 0, col.r, col.g, col.b, col.a};
    Vertex v2{x + w,         y + h, 0, 0, col.r, col.g, col.b, col.a};
    Vertex v3{x,             y + h, 0, 0, col.r, col.g, col.b, col.a};
    PushQuadInternal(0, UiBlend::Alpha, nullptr, v0, v1, v2, v3);
}

void Ui2DRenderer::DrawRectOutline(float x, float y, float w, float h, float t, const UiColor& col) {
    if (w <= 0.0f || h <= 0.0f || t <= 0.0f || col.a <= 0.001f) return;
    DrawRect(x,         y,         w, t, col);
    DrawRect(x,         y + h - t, w, t, col);
    DrawRect(x,         y + t,     t, std::max(0.0f, h - 2.0f * t), col);
    DrawRect(x + w - t, y + t,     t, std::max(0.0f, h - 2.0f * t), col);
}

void Ui2DRenderer::DrawLine(float x0, float y0, float x1, float y1, float thickness, const UiColor& col) {
    if (thickness <= 0.0f || col.a <= 0.001f) return;
    float dx = x1 - x0, dy = y1 - y0;
    float len = std::sqrt(dx * dx + dy * dy);
    if (len < 0.001f) return;
    float nx = -dy / len * (thickness * 0.5f);
    float ny =  dx / len * (thickness * 0.5f);
    Vertex v0{x0 + nx, y0 + ny, 0, 0, col.r, col.g, col.b, col.a};
    Vertex v1{x1 + nx, y1 + ny, 0, 0, col.r, col.g, col.b, col.a};
    Vertex v2{x1 - nx, y1 - ny, 0, 0, col.r, col.g, col.b, col.a};
    Vertex v3{x0 - nx, y0 - ny, 0, 0, col.r, col.g, col.b, col.a};
    PushQuadInternal(0, UiBlend::Alpha, nullptr, v0, v1, v2, v3);
}

void Ui2DRenderer::DrawAngularPanel(float x, float y, float w, float h, float cutPx,
                                    const UiColor& fillTop, const UiColor& fillBot,
                                    const UiColor& borderCol, const UiColor& accentCol) {
    float c = std::max(0.0f, std::min(cutPx, std::min(w, h) * 0.35f));
    if (c < 1.0f) {
        DrawRectGradientV(x, y, w, h, fillTop, fillBot);
        DrawRectOutline(x, y, w, h, 1.2f, borderCol);
        return;
    }
    // Chamfer top-left and bottom-right corners for signature Vergil DMC5 geometry:
    // Polygon vertices clockwise: (x+c, y), (x+w, y), (x+w, y+h-c), (x+w-c, y+h), (x, y+h), (x, y+c)
    auto lerpCol = [&](float t) -> UiColor {
        return {
            fillTop.r + (fillBot.r - fillTop.r) * t,
            fillTop.g + (fillBot.g - fillTop.g) * t,
            fillTop.b + (fillBot.b - fillTop.b) * t,
            fillTop.a + (fillBot.a - fillTop.a) * t
        };
    };
    UiColor cCutTop = lerpCol(c / std::max(1.0f, h));
    UiColor cCutBot = lerpCol(1.0f - c / std::max(1.0f, h));

    Vertex p0{x + c,     y,         0, 0, fillTop.r, fillTop.g, fillTop.b, fillTop.a};
    Vertex p1{x + w,     y,         0, 0, fillTop.r, fillTop.g, fillTop.b, fillTop.a};
    Vertex p2{x + w,     y + h - c, 0, 0, cCutBot.r, cCutBot.g, cCutBot.b, cCutBot.a};
    Vertex p3{x + w - c, y + h,     0, 0, fillBot.r, fillBot.g, fillBot.b, fillBot.a};
    Vertex p4{x,         y + h,     0, 0, fillBot.r, fillBot.g, fillBot.b, fillBot.a};
    Vertex p5{x,         y + c,     0, 0, cCutTop.r, cCutTop.g, cCutTop.b, cCutTop.a};

    PushTriInternal(0, UiBlend::Alpha, nullptr, p0, p1, p2);
    PushTriInternal(0, UiBlend::Alpha, nullptr, p0, p2, p3);
    PushTriInternal(0, UiBlend::Alpha, nullptr, p0, p3, p4);
    PushTriInternal(0, UiBlend::Alpha, nullptr, p0, p4, p5);

    float bt = 1.25f;
    DrawLine(p0.x, p0.y, p1.x, p1.y, bt, borderCol);
    DrawLine(p1.x, p1.y, p2.x, p2.y, bt, borderCol);
    DrawLine(p2.x, p2.y, p3.x, p3.y, bt, borderCol);
    DrawLine(p3.x, p3.y, p4.x, p4.y, bt, borderCol);
    DrawLine(p4.x, p4.y, p5.x, p5.y, bt, borderCol);
    DrawLine(p5.x, p5.y, p0.x, p0.y, bt, borderCol);

    if (accentCol.a > 0.01f) {
        DrawLine(p5.x, p5.y, p0.x, p0.y, 2.2f, accentCol);
        DrawLine(p0.x, p0.y, p0.x + std::min(w * 0.24f, 64.0f), p0.y, 2.2f, accentCol);
        DrawLine(p2.x, p2.y, p3.x, p3.y, 2.2f, accentCol.MulAlpha(0.75f));
    }
}

void Ui2DRenderer::DrawSelectionArrow(float x, float y, float size, const UiColor& col) {
    // Sleek geometric Vergil ice-cyan chevron triangle (replaces U+25B6 which YaHei UI lacks)
    float h = size;
    float w = size * 0.72f;
    DrawTri(x, y, x + w, y + h * 0.5f, x, y + h, col);
    // Crisp bright center highlight facet
    DrawTri(x + w * 0.14f, y + h * 0.24f, x + w * 0.72f, y + h * 0.5f, x + w * 0.14f, y + h * 0.5f,
            UiColor{1.0f, 1.0f, 1.0f, col.a * 0.45f});
}

void Ui2DRenderer::DrawCursorPointer(float x, float y, float scale) {
    float s = std::max(0.7f, scale);
    // Outer dark shadow blade
    DrawTri(x - 1.0f, y - 1.0f, x + 21.0f * s, y + 11.5f * s, x + 7.5f * s, y + 23.0f * s,
            UiColor{0.02f, 0.04f, 0.08f, 0.88f});
    // Silver-cyan DMC5 pointer blade
    DrawTri(x, y, x + 18.0f * s, y + 10.0f * s, x + 7.0f * s, y + 19.5f * s,
            UiColor::FromHex(0xB8ECFF, 0.98f));
    // Crisp top metallic bevel
    DrawTri(x, y, x + 18.0f * s, y + 10.0f * s, x + 6.5f * s, y + 8.5f * s,
            UiColor::FromHex(0xFFFFFF, 0.96f));
    DrawLine(x, y, x + 18.0f * s, y + 10.0f * s, 1.3f * s, UiColor::FromHex(0x3CD2FF, 0.95f));
    DrawLine(x, y, x + 7.0f * s,  y + 19.5f * s, 1.3f * s, UiColor::FromHex(0x3CD2FF, 0.95f));
}

void Ui2DRenderer::DrawSprite(ID3D11ShaderResourceView* srv,
                              float x, float y, float w, float h,
                              float u0, float v0, float u1, float v1,
                              const UiColor& tint, UiBlend blend, bool texIsPremul) {
    if (!srv || w <= 0.0f || h <= 0.0f || tint.a <= 0.001f) return;
    int mode = 2;
    if (blend == UiBlend::Additive)            mode = 4;
    else if (blend == UiBlend::PremulAdditive) mode = 5;
    else if (texIsPremul)                      mode = 2;
    else                                       mode = 3;

    UiBlend actualBlend = blend;
    if (mode == 2 && actualBlend == UiBlend::Alpha) actualBlend = UiBlend::Premul;

    Vertex vtx0{x,     y,     u0, v0, tint.r, tint.g, tint.b, tint.a};
    Vertex vtx1{x + w, y,     u1, v0, tint.r, tint.g, tint.b, tint.a};
    Vertex vtx2{x + w, y + h, u1, v1, tint.r, tint.g, tint.b, tint.a};
    Vertex vtx3{x,     y + h, u0, v1, tint.r, tint.g, tint.b, tint.a};
    PushQuadInternal(mode, actualBlend, srv, vtx0, vtx1, vtx2, vtx3);
}

void Ui2DRenderer::DrawSpriteSkew(ID3D11ShaderResourceView* srv,
                                  float x, float y, float w, float h, float skewX,
                                  float u0, float v0, float u1, float v1,
                                  const UiColor& tint, UiBlend blend, bool texIsPremul) {
    if (!srv || w <= 0.0f || h <= 0.0f || tint.a <= 0.001f) return;
    int mode = 2;
    if (blend == UiBlend::Additive)            mode = 4;
    else if (blend == UiBlend::PremulAdditive) mode = 5;
    else if (texIsPremul)                      mode = 2;
    else                                       mode = 3;

    UiBlend actualBlend = blend;
    if (mode == 2 && actualBlend == UiBlend::Alpha) actualBlend = UiBlend::Premul;

    Vertex vtx0{x + skewX,     y,     u0, v0, tint.r, tint.g, tint.b, tint.a};
    Vertex vtx1{x + skewX + w, y,     u1, v0, tint.r, tint.g, tint.b, tint.a};
    Vertex vtx2{x + w,         y + h, u1, v1, tint.r, tint.g, tint.b, tint.a};
    Vertex vtx3{x,             y + h, u0, v1, tint.r, tint.g, tint.b, tint.a};
    PushQuadInternal(mode, actualBlend, srv, vtx0, vtx1, vtx2, vtx3);
}

int Ui2DRenderer::PickFontSlot(float pxH, bool bold, float& outScale) const {
    int bucket = 0;
    if (pxH > 35.0f)      bucket = 2; // 44px
    else if (pxH > 23.5f) bucket = 1; // 32px
    else                  bucket = 0; // 22px
    int slot = bucket * 2 + (bold ? 1 : 0);
    outScale = pxH / static_cast<float>(std::max(1, fonts_[slot].pxH));
    return slot;
}

const Ui2DRenderer::GlyphEntry* Ui2DRenderer::RasterizeGlyphImpl(int fontSlot, wchar_t ch, uint8_t* optCpuAtlas) {
    if (!gdiDc_ || !gdiBits_ || fontSlot < 0 || fontSlot >= kNumFontSlots) return nullptr;
    uint32_t key = (static_cast<uint32_t>(fontSlot) << 16) | static_cast<uint32_t>(ch);
    auto it = glyphCache_.find(key);
    if (it != glyphCache_.end()) return &it->second;

    const FontBucket& fb = fonts_[fontSlot];
    GlyphEntry g{};
    if (ch == L'\r' || ch == L'\n') {
        g.valid = true;
        return &(glyphCache_[key] = g);
    }

    bool useAscii = (ch >= 0x20 && ch < 0x0080);
    HFONT hFont = useAscii ? fb.asciiFont : fb.cjkFont;
    if (!hFont) hFont = fb.cjkFont ? fb.cjkFont : fb.asciiFont;
    if (!hFont) return nullptr;

    HGDIOBJ oldF = SelectObject(gdiDc_, hFont);
    SIZE sz{};
    GetTextExtentPoint32W(gdiDc_, &ch, 1, &sz);
    g.advance = static_cast<float>(sz.cx);

    if (ch == L' ' || ch == L'\t') {
        if (ch == L'\t') g.advance *= 4.0f;
        SelectObject(gdiDc_, oldF);
        g.valid = true;
        return &(glyphCache_[key] = g);
    }

    // Clear only the scratch region needed for this glyph
    const int padX = 6;
    const int padY = 4;
    const int yOff = fb.commonAscent - (useAscii ? fb.asciiAscent : fb.cjkAscent);
    const int clearW = std::min(kScratchSize, static_cast<int>(sz.cx) + padX * 2 + 16);
    const int clearH = std::min(kScratchSize, fb.lineHeight + padY * 2 + 12);
    for (int r = 0; r < clearH; ++r) {
        std::memset(gdiBits_ + r * kScratchSize, 0, static_cast<size_t>(clearW) * sizeof(uint32_t));
    }

    TextOutW(gdiDc_, padX, padY + yOff, &ch, 1);
    GdiFlush();
    SelectObject(gdiDc_, oldF);

    // Scan tight bounding box of non-zero luminance coverage
    int minX = clearW, minY = clearH, maxX = -1, maxY = -1;
    for (int y = 0; y < clearH; ++y) {
        const uint32_t* row = gdiBits_ + y * kScratchSize;
        for (int x = 0; x < clearW; ++x) {
            if ((row[x] & 0xFFu) != 0) {
                if (x < minX) minX = x;
                if (x > maxX) maxX = x;
                if (y < minY) minY = y;
                if (y > maxY) maxY = y;
            }
        }
    }

    if (maxX >= minX && maxY >= minY) {
        // 1px transparent safety ring so bilinear filtering never samples neighbor glyphs
        minX = std::max(0, minX - 1);
        minY = std::max(0, minY - 1);
        maxX = std::min(clearW - 1, maxX + 1);
        maxY = std::min(clearH - 1, maxY + 1);
        int gw = maxX - minX + 1;
        int gh = maxY - minY + 1;

        if (atlasCurX_ + gw + 2 > kAtlasW) {
            atlasCurX_   = 2;
            atlasCurY_  += atlasShelfH_ + 2;
            atlasShelfH_ = 0;
        }
        if (atlasCurY_ + gh + 2 <= kAtlasH) {
            if (optCpuAtlas) {
                for (int y = 0; y < gh; ++y) {
                    const uint32_t* srcRow = gdiBits_ + (minY + y) * kScratchSize + minX;
                    uint8_t* dstRow = optCpuAtlas + (atlasCurY_ + y) * kAtlasW + atlasCurX_;
                    for (int x = 0; x < gw; ++x) {
                        dstRow[x] = static_cast<uint8_t>(srcRow[x] & 0xFFu);
                    }
                }
            } else if (ctx_ && atlasTex_) {
                uint8_t r8[kScratchSize * kScratchSize];
                for (int y = 0; y < gh; ++y) {
                    const uint32_t* srcRow = gdiBits_ + (minY + y) * kScratchSize + minX;
                    uint8_t* dstRow = r8 + y * gw;
                    for (int x = 0; x < gw; ++x) {
                        dstRow[x] = static_cast<uint8_t>(srcRow[x] & 0xFFu);
                    }
                }
                D3D11_BOX box{};
                box.left   = static_cast<UINT>(atlasCurX_);
                box.top    = static_cast<UINT>(atlasCurY_);
                box.front  = 0;
                box.right  = static_cast<UINT>(atlasCurX_ + gw);
                box.bottom = static_cast<UINT>(atlasCurY_ + gh);
                box.back   = 1;
                ctx_->UpdateSubresource(atlasTex_, 0, &box, r8, static_cast<UINT>(gw), 0);
            }

            g.u0   = static_cast<float>(atlasCurX_) / static_cast<float>(kAtlasW);
            g.v0   = static_cast<float>(atlasCurY_) / static_cast<float>(kAtlasH);
            g.u1   = static_cast<float>(atlasCurX_ + gw) / static_cast<float>(kAtlasW);
            g.v1   = static_cast<float>(atlasCurY_ + gh) / static_cast<float>(kAtlasH);
            g.w    = static_cast<float>(gw);
            g.h    = static_cast<float>(gh);
            g.offX = static_cast<float>(minX - padX);
            g.offY = static_cast<float>(minY - padY);
            g.valid = true;

            atlasCurX_  += gw + 2;
            atlasShelfH_ = std::max(atlasShelfH_, gh);
        }
    } else {
        g.valid = true; // Blank glyph (e.g. non-breaking space)
    }

    return &(glyphCache_[key] = g);
}

const Ui2DRenderer::GlyphEntry* Ui2DRenderer::GetOrRasterizeGlyph(int fontSlot, wchar_t ch) {
    if (!ready_) return nullptr;
    return RasterizeGlyphImpl(fontSlot, ch, nullptr);
}

float Ui2DRenderer::MeasureTextW(const wchar_t* text, float pxH, bool bold, bool tabularDigits) {
    if (!ready_ || !text || !text[0]) return 0.0f;
    float scale = 1.0f;
    int slot = PickFontSlot(pxH, bold, scale);
    float tabAdv = fonts_[slot].tabularDigitAdv;
    float total = 0.0f;
    for (const wchar_t* p = text; *p; ++p) {
        const GlyphEntry* g = GetOrRasterizeGlyph(slot, *p);
        if (!g) continue;
        float adv = (tabularDigits && *p >= L'0' && *p <= L'9') ? tabAdv : g->advance;
        total += adv * scale;
    }
    return total;
}

float Ui2DRenderer::MeasureTextUtf8(const char* utf8, float pxH, bool bold, bool tabularDigits) {
    std::wstring w = Utf8ToWide(utf8);
    return MeasureTextW(w.c_str(), pxH, bold, tabularDigits);
}

void Ui2DRenderer::DrawTextW(float x, float y, float pxH, const wchar_t* text, const UiColor& col,
                             bool bold, bool tabularDigits) {
    if (!ready_ || !text || !text[0] || col.a <= 0.001f) return;
    float scale = 1.0f;
    int slot = PickFontSlot(pxH, bold, scale);
    float tabAdv = fonts_[slot].tabularDigitAdv;

    float cx = std::floor(x + 0.5f);
    float cy = std::floor(y + 0.5f);

    for (const wchar_t* p = text; *p; ++p) {
        const GlyphEntry* g = GetOrRasterizeGlyph(slot, *p);
        if (!g) continue;
        bool isDig = (tabularDigits && *p >= L'0' && *p <= L'9');
        float adv  = isDig ? tabAdv : g->advance;
        float xPad = isDig ? (tabAdv - g->advance) * 0.5f * scale : 0.0f;

        if (g->w > 0.0f && g->h > 0.0f) {
            float gx = cx + xPad + g->offX * scale;
            float gy = cy + g->offY * scale;
            float gw = g->w * scale;
            float gh = g->h * scale;
            Vertex v0{gx,      gy,      g->u0, g->v0, col.r, col.g, col.b, col.a};
            Vertex v1{gx + gw, gy,      g->u1, g->v0, col.r, col.g, col.b, col.a};
            Vertex v2{gx + gw, gy + gh, g->u1, g->v1, col.r, col.g, col.b, col.a};
            Vertex v3{gx,      gy + gh, g->u0, g->v1, col.r, col.g, col.b, col.a};
            PushQuadInternal(1, UiBlend::Alpha, atlasSRV_, v0, v1, v2, v3);
        }
        cx += adv * scale;
    }
}

void Ui2DRenderer::DrawTextShadowW(float x, float y, float pxH, const wchar_t* text, const UiColor& col,
                                   bool bold, bool tabularDigits, float shadowAlpha) {
    if (!text || !text[0] || col.a <= 0.001f) return;
    float off = std::max(1.0f, pxH * 0.065f);
    DrawTextW(x + off, y + off, pxH, text, UiColor{0.01f, 0.02f, 0.05f, col.a * shadowAlpha}, bold, tabularDigits);
    DrawTextW(x, y, pxH, text, col, bold, tabularDigits);
}

void Ui2DRenderer::DrawTextOutlinedW(float x, float y, float pxH, const wchar_t* text,
                                     const UiColor& col, const UiColor& outlineCol,
                                     bool bold, bool tabularDigits) {
    if (!text || !text[0] || col.a <= 0.001f) return;
    float d = std::max(1.0f, pxH * 0.055f);
    UiColor oc = outlineCol.MulAlpha(col.a);
    DrawTextW(x - d, y,     pxH, text, oc, bold, tabularDigits);
    DrawTextW(x + d, y,     pxH, text, oc, bold, tabularDigits);
    DrawTextW(x,     y - d, pxH, text, oc, bold, tabularDigits);
    DrawTextW(x,     y + d, pxH, text, oc, bold, tabularDigits);
    DrawTextW(x + d, y + d, pxH, text, oc.MulAlpha(0.75f), bold, tabularDigits);
    DrawTextW(x,     y,     pxH, text, col, bold, tabularDigits);
}

void Ui2DRenderer::DrawTextUtf8(float x, float y, float pxH, const char* utf8, const UiColor& col,
                                bool bold, bool tabularDigits) {
    std::wstring w = Utf8ToWide(utf8);
    DrawTextW(x, y, pxH, w.c_str(), col, bold, tabularDigits);
}

void Ui2DRenderer::DrawTextShadowUtf8(float x, float y, float pxH, const char* utf8, const UiColor& col,
                                      bool bold, bool tabularDigits, float shadowAlpha) {
    std::wstring w = Utf8ToWide(utf8);
    DrawTextShadowW(x, y, pxH, w.c_str(), col, bold, tabularDigits, shadowAlpha);
}

void Ui2DRenderer::DrawTextRightShadowW(float xRight, float y, float pxH, const wchar_t* text, const UiColor& col,
                                        bool bold, bool tabularDigits, float shadowAlpha) {
    float tw = MeasureTextW(text, pxH, bold, tabularDigits);
    DrawTextShadowW(xRight - tw, y, pxH, text, col, bold, tabularDigits, shadowAlpha);
}

void Ui2DRenderer::DrawTextCenterShadowW(float cx, float y, float pxH, const wchar_t* text, const UiColor& col,
                                         bool bold, bool tabularDigits, float shadowAlpha) {
    float tw = MeasureTextW(text, pxH, bold, tabularDigits);
    DrawTextShadowW(cx - tw * 0.5f, y, pxH, text, col, bold, tabularDigits, shadowAlpha);
}

// =========================================================================
// 1. 100% Authentic DMC5 Vergil DT Gauge (ui1027.gui.270020 + YFX1 Slots 16..21)
//    - Runes 0..2: pos=(i*26.0, +4.0), s=1.30 (initial 3-rune DT threshold block)
//    - Runes 3..k: pos=(78.0+(i-3)*20.0, 0.0), s=1.00 (flush top, 50-deg step at rune 2->3)
//    - Layer 1: Slot 18 (DT_Gauge_ALP) + Slot 19 (DTNoise_IAM wrap plasma), 50-deg sweep
//    - Layer 2: Slot 16 (DT_GaugeOut_ATOS) + Slot 17 (DT_GaugeOut_NRMR 3D bevel normals)
//    - Layer 3: Slot 21 (ui0007 t_glow full/Noto flash) + Slot 20 (DT_ATOS rail wisps)
// =========================================================================

void MeasureVergilDtGauge(int maxRunes, float scale, bool showNextGhost, float& outW, float& outH) {
    int count = std::max(3, std::min(10, maxRunes));
    int drawCount = (showNextGhost && count < 10) ? (count + 1) : count;
    float unitScale = std::max(0.25f, scale) * 1.02f;

    // Exact visible outer frame extents in ui1027 local units (u in [0.0508..0.9492], v in [0.1953..0.8047])
    constexpr float kLeftEdge = -27.80f;
    float rightEdge = 0.0f;
    int last = drawCount - 1;
    if (last < 3) {
        rightEdge = static_cast<float>(last) * 26.0f + 27.80f;
    } else {
        rightEdge = 78.0f + static_cast<float>(last - 3) * 20.0f + 21.38f;
    }
    outW = (rightEdge - kLeftEdge) * unitScale;
    outH = 36.44f * unitScale; // y in [-14.22 .. +22.22]
}

void DrawVergilDtGauge(Ui2DRenderer& ui, const YfxTextureTable& tex, const DtGaugeParams& p) {
    if (p.masterAlpha <= 0.001f) return;
    int maxRunes  = std::max(3, std::min(10, p.maxRunes));
    int drawCount = (p.showNextGhost && maxRunes < 10) ? (maxRunes + 1) : maxRunes;
    float curR    = std::max(0.0f, std::min(static_cast<float>(maxRunes), p.currentRunes));
    float flash   = Clamp01(p.flashAlpha);
    float a       = Clamp01(p.masterAlpha);
    float unitS   = std::max(0.25f, p.scale) * 1.02f;

    ID3D11ShaderResourceView* srvAtos  = tex.Get(YFX_UI_DT_FRAME_ATOS);
    ID3D11ShaderResourceView* srvNrmr  = tex.Get(YFX_UI_DT_FRAME_NRMR);
    ID3D11ShaderResourceView* srvFill  = tex.Get(YFX_UI_DT_FILL_MASK);
    ID3D11ShaderResourceView* srvNoise = tex.Get(YFX_UI_DT_PLASMA_NOISE);
    ID3D11ShaderResourceView* srvWisps = tex.Get(YFX_UI_DT_EDGE_WISPS);
    ID3D11ShaderResourceView* srvGlow  = tex.Get(YFX_UI_DT_RUNE_GLOW);

    if (ui.IsDtShaderReady() && srvAtos && srvNrmr && srvFill && srvNoise) {
        // Anchor so top-left visible edge of rune 0 sits cleanly at (p.baseX, p.baseY)
        const float originX = p.baseX + 27.80f * unitS;
        const float originY = p.baseY + 14.22f * unitS;

        auto runePosScale = [&](int i, float& outX, float& outY, float& outSi) {
            if (i < 3) {
                outX  = originX + static_cast<float>(i) * 26.0f * unitS;
                outY  = originY + 4.0f * unitS;
                outSi = 1.30f;
            } else {
                outX  = originX + (78.0f + static_cast<float>(i - 3) * 20.0f) * unitS;
                outY  = originY;
                outSi = 1.00f;
            }
        };

        int filledCnt = static_cast<int>(std::floor(curR + 0.001f));

        // Pass 1: Inner 50-degree parallelogram fill + scrolling DTNoise_IAM plasma
        for (int i = 0; i < drawCount; ++i) {
            float cx = 0.0f, cy = 0.0f, si = 1.0f;
            runePosScale(i, cx, cy, si);
            bool isGhost = (i >= maxRunes);
            float fill   = isGhost ? 0.0f : Clamp01(curR - static_cast<float>(i));
            float isFull = (!isGhost && fill >= 0.999f) ? 1.0f : 0.0f;
            float halfSz = 24.0f * si * unitS; // 48.0 x 48.0 * s_i * unitScale
            ui.DrawDtShaderQuad(0, srvFill, srvNoise, cx, cy, halfSz, halfSz,
                                fill, p.animTimeSec,
                                (i == 0) ? 1.0f : 0.0f,
                                (i == drawCount - 1) ? 1.0f : 0.0f,
                                (i == 2 && drawCount > 3) ? 1.0f : 0.0f,
                                isFull, flash, a, isGhost ? 1.0f : 0.0f);
        }

        // Pass 2: 3D Normal-Mapped Beveled Frame (dark metallic internal dividers + lit lavender outer perimeter)
        for (int i = 0; i < drawCount; ++i) {
            float cx = 0.0f, cy = 0.0f, si = 1.0f;
            runePosScale(i, cx, cy, si);
            bool isGhost = (i >= maxRunes);
            float fill   = isGhost ? 0.0f : Clamp01(curR - static_cast<float>(i));
            float isFull = (!isGhost && fill >= 0.999f) ? 1.0f : 0.0f;
            float halfW  = 23.8f * si * unitS; // 47.6 * s_i * unitScale (closes 1.3px seam)
            float halfH  = 23.0f * si * unitS; // 46.0 * s_i * unitScale
            ui.DrawDtShaderQuad(1, srvAtos, srvNrmr, cx, cy, halfW, halfH,
                                fill, p.animTimeSec,
                                (i == 0) ? 1.0f : 0.0f,
                                (i == drawCount - 1) ? 1.0f : 0.0f,
                                (i == 2 && drawCount > 3) ? 1.0f : 0.0f,
                                isFull, flash, a, isGhost ? 1.0f : 0.0f);
        }

        // Pass 3a: Per-rune Additive Glow (Slot 21 ui0007_IAM pat[4], #DD45FF active + #DC65C4 Noto flash)
        if (srvGlow) {
            for (int i = 0; i < maxRunes; ++i) {
                float fill = Clamp01(curR - static_cast<float>(i));
                if (fill < 0.999f) continue;
                float cx = 0.0f, cy = 0.0f, si = 1.0f;
                runePosScale(i, cx, cy, si);
                float sz = 56.0f * si * unitS;

                float shimmer = 0.5f + 0.5f * std::sin(p.animTimeSec * 3.8f + static_cast<float>(i) * 0.55f);
                float baseG   = (filledCnt >= 3) ? (0.18f + 0.10f * shimmer) : 0.10f;
                ui.DrawSprite(srvGlow, cx - sz * 0.5f, cy - sz * 0.5f, sz, sz,
                              0.0f, 0.0f, 1.0f, 1.0f,
                              UiColor{0.87f, 0.27f, 1.00f, baseG * a}, UiBlend::PremulAdditive, true);

                if (flash > 0.01f) {
                    float fSz = sz * (1.04f + 0.14f * flash);
                    ui.DrawSprite(srvGlow, cx - fSz * 0.5f, cy - fSz * 0.5f, fSz, fSz,
                                  0.0f, 0.0f, 1.0f, 1.0f,
                                  UiColor{0.86f, 0.40f, 0.77f, 0.68f * flash * a}, UiBlend::PremulAdditive, true);
                }
            }
        }

        // Pass 3b: Upper & Lower Rail Scrolling Flame Wisps (Slot 20 DT_ATOS, Additive ONE/ONE)
        if (srvWisps && filledCnt >= 1) {
            int lastAct = std::min(maxRunes - 1, filledCnt - 1);
            float wispInt = ((filledCnt >= 3) ? 0.52f : 0.32f) + 0.48f * flash;

            // Top rail (aligned to slanted top edge: rune 0 top-left = +2.9 .. lastAct top-right)
            float topL = 2.9f;
            float topR = (lastAct < 3)
                ? (static_cast<float>(lastAct) * 26.0f + 27.8f)
                : (78.0f + static_cast<float>(lastAct - 3) * 20.0f + 21.4f);
            float topMidX = originX + (topL + topR) * 0.5f * unitS;
            float topHalfW = (topR - topL) * 0.5f * unitS;
            ui.DrawDtShaderQuad(2, srvWisps, nullptr, topMidX, originY - 14.2f * unitS, topHalfW, 7.5f * unitS,
                                1.0f, p.animTimeSec, 0, 0, 0, 1.0f, wispInt, a, 0.0f);

            // Bottom rail for runes 0..min(2, lastAct) (y = +22.0, height 15.0)
            int b3End = std::min(2, lastAct);
            float b3L = -27.8f;
            float b3R = static_cast<float>(b3End) * 26.0f - 2.9f;
            float b3MidX = originX + (b3L + b3R) * 0.5f * unitS;
            float b3HalfW = std::max(8.0f, (b3R - b3L) * 0.5f) * unitS;
            ui.DrawDtShaderQuad(2, srvWisps, nullptr, b3MidX, originY + 22.0f * unitS, b3HalfW, 7.5f * unitS,
                                1.0f, p.animTimeSec + 1.7f, 0, 0, 0, 1.0f, wispInt, a, 0.0f);

            // Bottom rail for runes 3..lastAct (y = +14.0, height 13.0)
            if (lastAct >= 3) {
                float b7L = 56.6f;
                float b7R = 78.0f + static_cast<float>(lastAct - 3) * 20.0f - 2.2f;
                float b7MidX = originX + (b7L + b7R) * 0.5f * unitS;
                float b7HalfW = std::max(8.0f, (b7R - b7L) * 0.5f) * unitS;
                ui.DrawDtShaderQuad(2, srvWisps, nullptr, b7MidX, originY + 14.0f * unitS, b7HalfW, 6.5f * unitS,
                                    1.0f, p.animTimeSec + 3.1f, 0, 0, 0, 1.0f, wispInt, a, 0.0f);
            }
        }
        return;
    }

    // Graceful fallback ONLY if an older pre-22-slot yamato_vfx_gpu.bin is loaded
    float s = std::max(0.25f, p.scale);
    float pulse = 0.5f + 0.5f * std::sin(p.animTimeSec * 4.2f);
    float segW  = 24.0f * s;
    float segH  = 12.0f * s;
    float gap   = 4.5f * s;
    float skew  = 5.5f * s;
    float padX  = 10.0f * s;
    float padY  = 6.0f * s;
    float totW  = padX * 2.0f + drawCount * segW + std::max(0, drawCount - 1) * gap;

    ui.DrawSkewQuad(p.baseX - padX, p.baseY - padY, totW, segH + padY * 2.0f, skew,
                    UiColor{0.03f, 0.04f, 0.09f, 0.78f * a});
    for (int i = 0; i < drawCount; ++i) {
        float sx = p.baseX + i * (segW + gap);
        if (i >= maxRunes) {
            ui.DrawSkewQuad(sx, p.baseY, segW, segH, skew, UiColor{0.35f, 0.18f, 0.62f, (0.35f + 0.35f * pulse) * a});
            continue;
        }
        ui.DrawSkewQuad(sx, p.baseY, segW, segH, skew, UiColor{0.10f, 0.07f, 0.20f, 0.90f * a});
        float fill = Clamp01(curR - static_cast<float>(i));
        if (fill > 0.005f) {
            bool fullSeg = (fill >= 0.999f);
            UiColor c = fullSeg
                ? UiColor{0.62f + 0.32f * flash, 0.31f + 0.45f * flash, 0.99f, 0.96f * a}
                : UiColor{0.42f, 0.20f, 0.78f, 0.90f * a};
            ui.DrawSkewQuad(sx, p.baseY, segW * fill, segH, skew, c);
        }
    }
}

// =========================================================================
// 2. Top-Right Transient Red/Purple Orb HUD
//    - Safe anchor strictly left of top-right minimap (x_right = W - 0.345 * H)
//    - FadeIn 0.18s -> Hold 2.80s -> FadeOut 0.45s
//    - Smoothly rolling total + accumulating +Delta on rapid kills
//    - Five-fold hard gate (zero ghosting in any menu/cutscene/loading/upgrade UI)
// =========================================================================

namespace {

enum class OrbHudPhase : uint8_t {
    Hidden = 0,
    FadeIn,
    Hold,
    FadeOut
};

constexpr float kFadeInSec  = 0.18f;
constexpr float kHoldSec    = 2.80f;
constexpr float kFadeOutSec = 0.45f;

struct OrbHudRuntime {
    bool        initialized     = false;
    OrbHudPhase phase           = OrbHudPhase::Hidden;
    float       phaseTimer      = 0.0f;
    float       alpha           = 0.0f;
    float       slideProgress   = 0.0f; // 0..1

    uint64_t    lastSeenSeq         = 0;
    uint64_t    lastSeenGainSeq     = 0;
    int64_t     prevRed             = 0;
    int32_t     prevPurple          = 0;
    int64_t     prevTotalRedGained  = 0;
    int64_t     prevTotalPurpGained = 0;

    double      displayRed      = 0.0;
    double      displayPurple   = 0.0;
    int64_t     accumRedDelta   = 0;
    int32_t     accumPurpDelta  = 0;
    bool        showPurpleRow   = false;
    float       flashPulse      = 0.0f; // brief shimmer when +Delta increments
};

OrbHudRuntime g_orbHud{};

void DrawOrbIconFallback(Ui2DRenderer& ui, float x, float y, float sz, bool isPurple, float alpha) {
    float cx = x + sz * 0.5f;
    float cy = y + sz * 0.5f;
    float r  = sz * 0.44f;
    UiColor outer = isPurple ? UiColor::FromHex(0xA84BFF, alpha) : UiColor::FromHex(0xE8283C, alpha);
    UiColor core  = isPurple ? UiColor::FromHex(0xE8B8FF, alpha) : UiColor::FromHex(0xFFA0A8, alpha);
    // Faceted crystal diamond fallback (only if YFX1 slots 14/15 missing)
    ui.DrawTri(cx, cy - r, cx + r * 0.78f, cy, cx, cy + r, outer);
    ui.DrawTri(cx, cy - r, cx, cy + r, cx - r * 0.78f, cy, outer.MulAlpha(0.85f));
    ui.DrawTri(cx, cy - r * 0.55f, cx + r * 0.36f, cy - r * 0.05f, cx - r * 0.36f, cy - r * 0.05f, core);
}

} // namespace

void ResetOrbHudState() {
    g_orbHud.phase          = OrbHudPhase::Hidden;
    g_orbHud.phaseTimer     = 0.0f;
    g_orbHud.alpha          = 0.0f;
    g_orbHud.slideProgress  = 0.0f;
    g_orbHud.accumRedDelta  = 0;
    g_orbHud.accumPurpDelta = 0;
    g_orbHud.showPurpleRow  = false;
    g_orbHud.flashPulse     = 0.0f;
}

void UpdateAndDrawOrbHud(Ui2DRenderer& ui, const YfxTextureTable& tex, const OrbHudFrameInput& in) {
    float dt = std::max(0.0f, std::min(0.10f, in.dtSec));

    // First-frame sync: never falsely pop HUD on save load / boot
    if (!g_orbHud.initialized) {
        g_orbHud.initialized         = true;
        g_orbHud.lastSeenSeq         = in.changeSeq;
        g_orbHud.lastSeenGainSeq     = in.gainSeq;
        g_orbHud.prevRed             = in.redOrbs;
        g_orbHud.prevPurple          = in.purpleOrbs;
        g_orbHud.prevTotalRedGained  = in.totalRedGained;
        g_orbHud.prevTotalPurpGained = in.totalPurpleGained;
        g_orbHud.displayRed          = static_cast<double>(in.redOrbs);
        g_orbHud.displayPurple       = static_cast<double>(in.purpleOrbs);
        ResetOrbHudState();
        return;
    }

    // Four non-alpha hard gates
    const bool gameplayAllowed =
        !in.isGameMenuOpen &&
        !in.isUpgradeUiOpen &&
        in.hasValidLocalPlayer &&
        in.hasValidWorldCamera &&
        !in.inCutsceneOrFreeze;

    // Detect balance / changeSeq / gainSeq updates
    bool seqChanged = (in.changeSeq != g_orbHud.lastSeenSeq) ||
                      (in.gainSeq != g_orbHud.lastSeenGainSeq) ||
                      (in.redOrbs != g_orbHud.prevRed) ||
                      (in.purpleOrbs != g_orbHud.prevPurple);
    if (seqChanged) {
        int64_t oldRed        = g_orbHud.prevRed;
        int32_t oldPurp       = g_orbHud.prevPurple;
        uint64_t oldGainSeq   = g_orbHud.lastSeenGainSeq;
        int64_t oldTotRedG    = g_orbHud.prevTotalRedGained;
        int64_t oldTotPurpG   = g_orbHud.prevTotalPurpGained;

        g_orbHud.lastSeenSeq         = in.changeSeq;
        g_orbHud.lastSeenGainSeq     = in.gainSeq;
        g_orbHud.prevRed             = in.redOrbs;
        g_orbHud.prevPurple          = in.purpleOrbs;
        g_orbHud.prevTotalRedGained  = in.totalRedGained;
        g_orbHud.prevTotalPurpGained = in.totalPurpleGained;

        // Upgrade UI purchases, per-item undos, full resets, or non-gameplay states NEVER pop the transient Orb HUD!
        if (in.lastFromUpgradeUi || in.isUpgradeUiOpen || !gameplayAllowed) {
            g_orbHud.displayRed    = static_cast<double>(in.redOrbs);
            g_orbHud.displayPurple = static_cast<double>(in.purpleOrbs);
            ResetOrbHudState();
            return;
        }

        int64_t dRed  = 0;
        int32_t dPurp = 0;
        if (in.gainSeq != oldGainSeq) {
            dRed  = in.totalRedGained - oldTotRedG;
            dPurp = static_cast<int32_t>(in.totalPurpleGained - oldTotPurpG);
        }
        if (dRed == 0 && dPurp == 0) {
            dRed  = in.redOrbs - oldRed;
            dPurp = in.purpleOrbs - oldPurp;
        }
        if (dRed == 0 && dPurp == 0) {
            dRed  = in.lastRedDelta;
            dPurp = in.lastPurpleDelta;
        }

        if (dRed != 0 || dPurp != 0) {
            if (g_orbHud.phase == OrbHudPhase::Hidden) {
                g_orbHud.displayRed     = static_cast<double>(oldRed);
                g_orbHud.displayPurple  = static_cast<double>(oldPurp);
                g_orbHud.accumRedDelta  = dRed;
                g_orbHud.accumPurpDelta = dPurp;
                g_orbHud.showPurpleRow  = (dPurp != 0);
                g_orbHud.phase          = OrbHudPhase::FadeIn;
                g_orbHud.phaseTimer     = 0.0f;
                g_orbHud.alpha          = 0.0f;
                g_orbHud.slideProgress  = 0.0f;
            } else {
                g_orbHud.accumRedDelta  += dRed;
                g_orbHud.accumPurpDelta += dPurp;
                if (dPurp != 0) g_orbHud.showPurpleRow = true;
                if (g_orbHud.phase == OrbHudPhase::FadeOut) {
                    // Smooth uninterrupted re-entry from current alpha
                    g_orbHud.phase      = OrbHudPhase::FadeIn;
                    g_orbHud.phaseTimer = Clamp01(g_orbHud.alpha) * kFadeInSec;
                } else if (g_orbHud.phase == OrbHudPhase::Hold) {
                    g_orbHud.phaseTimer = 0.0f; // Refresh 2.80s hold timer!
                }
            }
            g_orbHud.flashPulse = 1.0f;
        }
    }

    // Five-fold hard gate check #1..#4: if ANY fails, clear immediately with ZERO ghosting!
    if (!gameplayAllowed) {
        if (g_orbHud.phase != OrbHudPhase::Hidden) {
            g_orbHud.displayRed    = static_cast<double>(in.redOrbs);
            g_orbHud.displayPurple = static_cast<double>(in.purpleOrbs);
            ResetOrbHudState();
        }
        return;
    }

    // Advance transient state machine
    g_orbHud.flashPulse = std::max(0.0f, g_orbHud.flashPulse - dt * 3.6f);

    if (g_orbHud.phase == OrbHudPhase::FadeIn) {
        g_orbHud.phaseTimer += dt;
        float t = Clamp01(g_orbHud.phaseTimer / kFadeInSec);
        g_orbHud.alpha         = EaseOutCubic(t);
        g_orbHud.slideProgress = EaseOutCubic(t);
        if (g_orbHud.phaseTimer >= kFadeInSec) {
            g_orbHud.phase         = OrbHudPhase::Hold;
            g_orbHud.phaseTimer    = 0.0f;
            g_orbHud.alpha         = 1.0f;
            g_orbHud.slideProgress = 1.0f;
        }
    } else if (g_orbHud.phase == OrbHudPhase::Hold) {
        g_orbHud.phaseTimer += dt;
        g_orbHud.alpha         = 1.0f;
        g_orbHud.slideProgress = 1.0f;
        if (g_orbHud.phaseTimer >= kHoldSec) {
            g_orbHud.phase      = OrbHudPhase::FadeOut;
            g_orbHud.phaseTimer = 0.0f;
        }
    } else if (g_orbHud.phase == OrbHudPhase::FadeOut) {
        g_orbHud.phaseTimer += dt;
        float t = Clamp01(g_orbHud.phaseTimer / kFadeOutSec);
        g_orbHud.alpha = 1.0f - EaseInOutQuad(t);
        if (g_orbHud.phaseTimer >= kFadeOutSec) {
            g_orbHud.displayRed    = static_cast<double>(in.redOrbs);
            g_orbHud.displayPurple = static_cast<double>(in.purpleOrbs);
            ResetOrbHudState();
            return;
        }
    }

    // Five-fold hard gate check #5: alpha > 0.001f
    if (g_orbHud.alpha <= 0.001f) return;

    // Smoothly roll displayed totals toward true totals
    auto rollToward = [&](double& cur, double target) {
        double diff = target - cur;
        if (std::fabs(diff) < 0.8) {
            cur = target;
        } else {
            double step = diff * std::min(1.0, static_cast<double>(dt) * 14.0);
            if (std::fabs(step) < 1.0) step = (diff > 0.0) ? 1.0 : -1.0;
            cur += step;
            if ((diff > 0.0 && cur > target) || (diff < 0.0 && cur < target)) cur = target;
        }
    };
    rollToward(g_orbHud.displayRed,    static_cast<double>(in.redOrbs));
    rollToward(g_orbHud.displayPurple, static_cast<double>(in.purpleOrbs));

    // Layout: strictly left of DL1 top-right minimap (0px overlap, >=24px gap)
    // x_right = W - 0.345 * H + offsetX, y_top = 0.036 * H + offsetY, lineH = 0.038 * H * scale
    const float H        = in.screenH;
    const float W        = in.screenW;
    const float uiScale  = H / 1080.0f;
    const float hudScale = std::max(0.50f, std::min(2.00f, in.scale));
    const float rowH     = 0.038f * H * hudScale;
    const float rowGap   = 0.008f * H * hudScale;
    const float slidePx  = (1.0f - g_orbHud.slideProgress) * 18.0f * uiScale * hudScale;
    const float xRight   = W - 0.345f * H + in.offsetX * uiScale + slidePx;
    const float yTop     = 0.036f * H + in.offsetY * uiScale;
    const float a        = g_orbHud.alpha;

    auto drawOrbRow = [&](float rowY, bool isPurple, int64_t shownTotal, int64_t deltaVal) {
        float iconSz    = rowH * 0.96f;
        float numPx     = rowH * 0.78f;
        float deltaPx   = rowH * 0.56f;
        float gapIcon   = rowH * 0.24f;
        float gapDelta  = rowH * 0.28f;
        float padLeft   = rowH * 0.36f;
        float padRight  = rowH * 0.34f;

        std::wstring totalStr = FormatCommaInt64(shownTotal);
        std::wstring deltaStr = (deltaVal != 0) ? FormatSignedCommaInt64(deltaVal) : L"";

        float totalW = ui.MeasureTextW(totalStr.c_str(), numPx, true, true);
        float deltaW = deltaStr.empty() ? 0.0f : ui.MeasureTextW(deltaStr.c_str(), deltaPx, true, true);

        float contentW = iconSz + gapIcon + totalW + (deltaW > 0.0f ? (gapDelta + deltaW) : 0.0f);
        float pillW    = padLeft + contentW + padRight;
        float pillX    = xRight - pillW;
        float skewX    = 6.0f * uiScale * hudScale;

        // Sleek dark obsidian translucent backdrop ribbon with subtle crimson/purple rim
        UiColor bgLeft  = UiColor{0.03f, 0.04f, 0.08f, 0.16f * a};
        UiColor bgRight = UiColor{0.04f, 0.05f, 0.11f, 0.76f * a};
        ui.DrawRectGradientH(pillX, rowY, pillW, rowH, bgLeft, bgRight);

        UiColor accent = isPurple
            ? UiColor::FromHex(0xB85EFF, (0.72f + 0.28f * g_orbHud.flashPulse) * a)
            : UiColor::FromHex(0xE83244, (0.72f + 0.28f * g_orbHud.flashPulse) * a);
        // Right vertical glowing energy edge + thin bottom hairline
        ui.DrawRect(xRight - 2.5f * uiScale, rowY + 2.0f * uiScale, 2.5f * uiScale, rowH - 4.0f * uiScale, accent);
        ui.DrawRectGradientH(pillX + skewX, rowY + rowH - 1.5f * uiScale, pillW - skewX, 1.5f * uiScale,
                             accent.WithAlpha(0.0f), accent.MulAlpha(0.80f));

        float curX = pillX + padLeft;
        // Original DMC5 Red/Purple Orb icon (YFX1 slots 14 & 15)
        int slot = isPurple ? YFX_UI_PURPLE_ORB : YFX_UI_RED_ORB;
        ID3D11ShaderResourceView* orbSrv = tex.Get(slot);
        float iconY = rowY + (rowH - iconSz) * 0.5f;
        if (orbSrv) {
            ui.DrawSprite(orbSrv, curX, iconY, iconSz, iconSz, 0.0f, 0.0f, 1.0f, 1.0f,
                          UiColor{1.0f, 1.0f, 1.0f, a}, UiBlend::Premul, true);
            if (g_orbHud.flashPulse > 0.05f) {
                ui.DrawSprite(orbSrv, curX - 2.0f, iconY - 2.0f, iconSz + 4.0f, iconSz + 4.0f,
                              0.0f, 0.0f, 1.0f, 1.0f,
                              UiColor{1.0f, 0.92f, 0.96f, g_orbHud.flashPulse * 0.45f * a},
                              UiBlend::PremulAdditive, true);
            }
        } else {
            DrawOrbIconFallback(ui, curX, iconY, iconSz, isPurple, a);
        }
        curX += iconSz + gapIcon;

        // Tabular comma-formatted live total with crisp dark outline for readability over daylight sky
        UiColor numCol = isPurple
            ? UiColor::FromHex(0xF0DCFF, a)
            : UiColor::FromHex(0xFFF0F2, a);
        float numY = rowY + (rowH - numPx) * 0.45f;
        ui.DrawTextOutlinedW(curX, numY, numPx, totalStr.c_str(), numCol,
                             UiColor{0.02f, 0.02f, 0.05f, 0.85f}, true, true);
        curX += totalW;

        // Accumulating +Delta badge
        if (!deltaStr.empty()) {
            curX += gapDelta;
            UiColor deltaCol = isPurple
                ? UiColor::FromHex(0xD898FF, a)
                : UiColor::FromHex(0xFF6B7A, a);
            if (deltaVal < 0) deltaCol = UiColor::FromHex(0xFFB078, a);
            float deltaY = rowY + (rowH - deltaPx) * 0.56f;
            ui.DrawTextOutlinedW(curX, deltaY, deltaPx, deltaStr.c_str(), deltaCol,
                                 UiColor{0.02f, 0.02f, 0.05f, 0.85f}, true, true);
        }
    };

    // Always draw Red Orb row on top (if red changed or purple changed together);
    // draw Purple Orb row underneath only when Purple changed in this cycle!
    int64_t shownRed  = static_cast<int64_t>(std::llround(g_orbHud.displayRed));
    int64_t shownPurp = static_cast<int64_t>(std::llround(g_orbHud.displayPurple));
    drawOrbRow(yTop, false, shownRed, g_orbHud.accumRedDelta);
    if (g_orbHud.showPurpleRow) {
        drawOrbRow(yTop + rowH + rowGap, true, shownPurp, g_orbHud.accumPurpDelta);
    }
}

} // namespace YamatoHudDmc5
