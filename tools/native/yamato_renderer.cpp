#include "yamato_renderer.h"
#include "config.h"
#include "engine_types.h"
#include "yamato_combat.h"

#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>
#include <algorithm>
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

struct alignas(16) BladeCBData {
    float worldRow0[4];
    float worldRow1[4];
    float worldRow2[4];
    float worldRow3[4];
    float viewProj[16];
    float camPosAndAlpha[4]; // xyz = camPos, w = alpha
    float tintAndGlow[4];    // rgb = tint, w = glow
};

struct alignas(16) World3DCBData {
    float viewProj[16];
};

constexpr size_t MAX_2D_VERTS   = 32768;
constexpr size_t MAX_3D_LINE_V  = 49152;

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

const char* const kShaderBlade3DSrc = R"(
cbuffer CBBlade : register(b0) {
    row_major float4x4 uWorld;
    row_major float4x4 uViewProj;
    float4 uCamAndAlpha;
    float4 uTintAndGlow;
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
PS_IN VS_Blade(VS_IN i) {
    PS_IN o;
    float4 wp = mul(float4(i.pos, 1.0f), uWorld);
    float3 wn = normalize(mul(float4(i.nrm, 0.0f), uWorld).xyz);
    o.pos  = mul(uViewProj, wp);
    o.wpos = wp.xyz;
    o.wnrm = wn;
    o.uv   = i.uv;
    return o;
}
Texture2D texAstral : register(t0);
SamplerState sampLin : register(s0);
float4 PS_Blade(PS_IN i) : SV_TARGET {
    float4 msk = texAstral.Sample(sampLin, i.uv);
    float3 V = normalize(uCamAndAlpha.xyz - i.wpos);
    float ndv = saturate(abs(dot(normalize(i.wnrm), V)));
    float fres = pow(1.0f - ndv, 2.1f);
    float core = saturate(0.38f + 0.62f * max(msk.r, msk.g));
    float3 cDeep = float3(0.06f, 0.42f, 0.92f);
    float3 cMid  = uTintAndGlow.rgb;
    float3 cRim  = float3(0.86f, 0.98f, 1.00f);
    float3 rgb = lerp(cDeep, cMid, core) + cRim * (fres * 0.95f * uTintAndGlow.w);
    float alpha = saturate((0.56f + 0.38f * fres + 0.22f * core) * uCamAndAlpha.w);
    return float4(rgb * uTintAndGlow.w, alpha);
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

using FnPresent       = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using FnResizeBuffers = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using FnD3DCompile    = HRESULT (WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*,
                                          LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

void**          g_swapVtbl    = nullptr;
FnPresent       g_origPresent = nullptr;
FnResizeBuffers g_origResize  = nullptr;
FnD3DCompile    g_fnCompile   = nullptr;
bool            g_vtableHooked= false;

ID3D11Device*             g_dev          = nullptr;
ID3D11DeviceContext*      g_ctx          = nullptr;
ID3D11RenderTargetView*   g_rtv          = nullptr;
ID3D11Texture2D*          g_depthTex     = nullptr;
ID3D11DepthStencilView*   g_dsv          = nullptr;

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

// Render states
ID3D11BlendState*         g_blendAlpha   = nullptr;
ID3D11BlendState*         g_blendAdd     = nullptr;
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
            auto fn = reinterpret_cast<FnD3DCompile>(GetProcAddress(h, "D3DCompile"));
            if (fn) { g_fnCompile = fn; return fn; }
        }
    }
    return nullptr;
}

void ReleaseRenderTargets() {
    SafeRelease(g_rtv);
    SafeRelease(g_dsv);
    SafeRelease(g_depthTex);
}

void ReleaseAllResources() {
    ReleaseRenderTargets();
    SafeRelease(g_vs2D); SafeRelease(g_ps2D); SafeRelease(g_il2D); SafeRelease(g_vb2D);
    SafeRelease(g_vsBlade); SafeRelease(g_psBlade); SafeRelease(g_ilBlade);
    SafeRelease(g_vbBladeMesh); SafeRelease(g_ibBladeMesh); SafeRelease(g_cbBlade);
    SafeRelease(g_srvBladeTex); SafeRelease(g_sampLinear);
    SafeRelease(g_vsCol3D); SafeRelease(g_psCol3D); SafeRelease(g_ilCol3D);
    SafeRelease(g_vbCol3D); SafeRelease(g_cbCol3D);
    SafeRelease(g_blendAlpha); SafeRelease(g_blendAdd);
    SafeRelease(g_rsNoCull); SafeRelease(g_dssNoDepth);
    SafeRelease(g_dss3DReadWrite); SafeRelease(g_dss3DReadOnly);
    SafeRelease(g_ctx); SafeRelease(g_dev);
    g_bladeGpuReady = false;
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
            if (err) err->Release();
            if (FAILED(hr) || !*outBlob) return false;
            return SUCCEEDED(g_dev->CreateVertexShader((*outBlob)->GetBufferPointer(), (*outBlob)->GetBufferSize(), nullptr, outVS));
        };
        auto compilePS = [&](const char* src, const char* entry, ID3D11PixelShader** outPS) {
            ID3DBlob* b = nullptr; ID3DBlob* err = nullptr;
            HRESULT hr = compile(src, std::strlen(src), nullptr, nullptr, nullptr, entry, "ps_4_0", 0, 0, &b, &err);
            if (err) err->Release();
            if (FAILED(hr) || !b) return false;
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

            LoadMirageBladeGpuAsset();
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
    }

    if (!g_rtv) {
        ID3D11Texture2D* bb = nullptr;
        if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb))) || !bb)
            return false;
        D3D11_TEXTURE2D_DESC desc{};
        bb->GetDesc(&desc);
        g_screenW = static_cast<float>(std::max(1u, desc.Width));
        g_screenH = static_cast<float>(std::max(1u, desc.Height));
        g_dev->CreateRenderTargetView(bb, nullptr, &g_rtv);
        bb->Release();

        D3D11_TEXTURE2D_DESC dtd{};
        dtd.Width            = desc.Width;
        dtd.Height           = desc.Height;
        dtd.MipLevels        = 1;
        dtd.ArraySize        = 1;
        dtd.Format           = DXGI_FORMAT_D24_UNORM_S8_UINT;
        dtd.SampleDesc.Count = 1;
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
void BuildHud2D(const RenderFrameSnapshot& snap) {
    float uiScale = g_screenH / 1080.0f;
    bool gameMenuOpen = YamatoCombat::IsGameMenuOpen();

    // 1. Top-Left 10-Segment Purple DT Gauge (shown only in active gameplay when holding Yamato, cleanly below Level/HP/+Medkit!)
    if (!gameMenuOpen && g_cfg.showDtBar && g_state.holdingYamato) {
        int maxRunes = std::max(3, std::min(10, g_cfg.dtMaxRunes));
        float curR   = std::max(0.0f, std::min(float(maxRunes), g_state.dtCurrentRunes));
        float flash  = std::min(1.0f, g_state.dtFlashTimer * 2.2f);

        float baseX  = 60.0f * uiScale;
        float baseY  = 138.0f * uiScale;
        float segW   = 21.0f * uiScale;
        float segH   = 10.5f * uiScale;
        float gap    = 4.5f * uiScale;
        float skew   = 5.0f * uiScale;

        // Subtle dark backing plate
        float totalW = maxRunes * (segW + gap) + 10.0f * uiScale;
        PushSkewQuad2D(baseX - 5.0f * uiScale, baseY - 3.5f * uiScale, totalW, segH + 7.0f * uiScale,
                       skew, 0.04f, 0.02f, 0.08f, 0.72f);

        for (int i = 0; i < maxRunes; ++i) {
            float sx = baseX + i * (segW + gap);
            // Slot background
            PushSkewQuad2D(sx, baseY, segW, segH, skew, 0.12f, 0.05f, 0.20f, 0.88f);

            float fill = std::max(0.0f, std::min(1.0f, curR - float(i)));
            if (fill > 0.005f) {
                bool fullSeg = (fill >= 0.999f);
                float r = fullSeg ? (0.66f + 0.34f * flash) : 0.42f;
                float g = fullSeg ? (0.30f + 0.62f * flash) : 0.16f;
                float b = fullSeg ? (1.00f)                 : 0.76f;
                PushSkewQuad2D(sx, baseY, segW * fill, segH, skew, r, g, b, 0.96f);
                if (fullSeg) {
                    // Crisp top highlight bevel on filled DT runes
                    PushSkewQuad2D(sx + 1.0f, baseY, segW - 2.0f, segH * 0.32f, skew * 0.32f,
                                   0.92f, 0.78f, 1.00f, 0.75f + 0.25f * flash);
                }
            }
        }
    }

    // 2. Sheath Flash 4-Point Star Glint (68ms Just Judgement Cut timing cue!)
    if (!gameMenuOpen && g_state.holdingYamato && g_state.sheathFlashAlpha > 0.02f) {
        float a  = std::min(1.0f, g_state.sheathFlashAlpha);
        float sx = g_screenW * 0.16f;
        float sy = g_screenH * 0.82f;
        float armLong  = (46.0f + 24.0f * a) * uiScale;
        float armThick = (4.5f + 2.5f * a) * uiScale;

        // Horizontal + Vertical + Diagonal cross-star at lower-left sheath!
        PushTri2D(sx - armLong, sy, sx, sy - armThick, sx, sy + armThick, 0.75f, 0.95f, 1.0f, a);
        PushTri2D(sx + armLong, sy, sx, sy - armThick, sx, sy + armThick, 0.75f, 0.95f, 1.0f, a);
        PushTri2D(sx, sy - armLong * 0.85f, sx - armThick, sy, sx + armThick, sy, 0.88f, 0.98f, 1.0f, a);
        PushTri2D(sx, sy + armLong * 0.85f, sx - armThick, sy, sx + armThick, sy, 0.88f, 0.98f, 1.0f, a);

        // Subtle secondary glint right around center reticle so player never misses Just window!
        float cx = g_screenW * 0.5f, cy = g_screenH * 0.5f;
        float cr = 18.0f * uiScale;
        PushArcSpanCCW(cx, cy, cr, cr + 2.5f * uiScale, 0.0f, 1.0f, 32, 0.72f, 0.94f, 1.0f, a * 0.78f);
    }

    // 3. DMC5 12-Segment Counter-Clockwise Lock-On Reticle (EnemyGaugeGUI + LockOnMarkGUI)
    if (!gameMenuOpen && snap.hasCamera && snap.lockOn.active) {
        float cx = 0.0f, cy = 0.0f;
        if (ProjectWorldToScreen(snap.viewProj, snap.lockOn.targetChestPos, cx, cy)) {
            float tLock = std::max(0.0f, std::min(1.0f, snap.lockOn.lockInAnimT));
            float snapScale = 1.0f + (1.0f - tLock) * 0.52f;
            float snapRot   = (1.0f - tLock) * (0.30f * PI_F);

            float rIn  = 39.0f * uiScale * snapScale;
            float rOut = 45.5f * uiScale * snapScale;

            float hp    = snap.lockOn.hpRatio;
            float trail = std::max(hp, snap.lockOn.trailRatio);
            float wFlsh = snap.lockOn.whiteFlashAlpha;

            // Theme color: DMC5 Mint Emerald (#3CE882) or Vergil Ice Blue (#45C8FF); <25% Crimson (#FF4A3D)
            float hr = 0.235f, hg = 0.910f, hb = 0.510f;
            if (g_cfg.reticleBlueTheme) {
                hr = 0.270f; hg = 0.784f; hb = 1.000f;
            }
            if (hp < 0.25f) {
                hr = 1.000f; hg = 0.290f; hb = 0.240f;
            }

            // Counter-clockwise depletion from 12 o'clock (u=0):
            //   Empty zone  : [0, 1 - trail]
            //   Damage trail: [1 - trail, 1 - hp]
            //   Active HP   : [1 - hp, 1.0]
            float uTrailStart = 1.0f - trail;
            float uHpStart    = 1.0f - hp;

            constexpr int   NUM_SEGS = 12;
            constexpr float GAP_U    = 0.0095f; // crisp ~3.4 deg tactical notch between the 12 segments!

            for (int seg = 0; seg < NUM_SEGS; ++seg) {
                float s0 = (float(seg) / float(NUM_SEGS)) + GAP_U * 0.5f;
                float s1 = (float(seg + 1) / float(NUM_SEGS)) - GAP_U * 0.5f;

                // Dark translucent backing slot (t_bg) so full 12-segment dial silhouette is always clear
                PushArcSpanCCW(cx, cy, rIn - 1.0f, rOut + 1.0f, s0, s1, 5, 0.05f, 0.12f, 0.10f, 0.56f);

                // Delayed red damage trail (flashes bright white on initial 2-3 hit frames!)
                float t0 = std::max(s0, uTrailStart);
                float t1 = std::min(s1, uHpStart);
                if (t1 > t0 + 1e-4f) {
                    float trR = 1.0f;
                    float trG = 0.16f + 0.84f * wFlsh;
                    float trB = 0.14f + 0.86f * wFlsh;
                    PushArcSpanCCW(cx, cy, rIn, rOut, t0, t1, 5, trR, trG, trB, 0.92f);
                }

                // Current remaining HP arc segment
                float h0 = std::max(s0, uHpStart);
                float h1 = s1;
                if (h1 > h0 + 1e-4f) {
                    PushArcSpanCCW(cx, cy, rIn, rOut, h0, h1, 5, hr, hg, hb, 0.95f);
                }
            }

            // Inner LockOnMarkGUI: center crisp dot + 4 inward-pointing triangles at 45/135/225/315 deg
            PushArcSpanCCW(cx, cy, 0.0f, 3.2f * uiScale, 0.0f, 1.0f, 12, 0.88f, 1.0f, 0.96f, 0.95f);
            float pDistIn  = 14.0f * uiScale * snapScale;
            float pDistOut = 27.0f * uiScale * snapScale;
            float pHalfW   = 4.2f * uiScale;
            for (int k = 0; k < 4; ++k) {
                float a = (0.25f + 0.50f * float(k)) * PI_F + snapRot;
                float dx = std::cos(a), dy = std::sin(a);
                float nx = -dy, ny = dx;
                PushTri2D(cx + dx * pDistIn, cy + dy * pDistIn,
                          cx + dx * pDistOut + nx * pHalfW, cy + dy * pDistOut + ny * pHalfW,
                          cx + dx * pDistOut - nx * pHalfW, cy + dy * pDistOut - ny * pHalfW,
                          0.82f, 0.98f, 0.92f, 0.92f);
            }
        }
    }

    // 4. Status toast (for Resonance imprint or DT notice)
    if (g_state.statusMsg[0] && GetTickCount64() < g_state.statusMsgUntilMs) {
        float sc = 2.0f * uiScale;
        float tw = float(std::strlen(g_state.statusMsg)) * 6.0f * sc;
        float tx = (g_screenW - tw) * 0.5f;
        float ty = g_screenH * 0.14f;
        PushSkewQuad2D(tx - 12.0f, ty - 8.0f, tw + 24.0f, 7.0f * sc + 16.0f, 4.0f, 0.06f, 0.03f, 0.12f, 0.85f);
        PushText2D(tx, ty, sc, g_state.statusMsg, 0.85f, 0.72f, 1.0f, 1.0f);
    }

    // 5. Optional F9 Tuning Panel (only when EnableTuningMenu=1)
    if (g_menuOpen) {
        float px = 42.0f * uiScale, py = 120.0f * uiScale;
        float pw = 460.0f * uiScale, ph = 250.0f * uiScale;
        PushSkewQuad2D(px, py, pw, ph, 0.0f, 0.05f, 0.03f, 0.10f, 0.92f);
        PushText2D(px + 14.0f, py + 12.0f, 1.8f * uiScale, "DMC5 YAMATO TUNING PANEL (F9)", 0.78f, 0.55f, 1.0f, 1.0f);

        char lines[6][96];
        std::snprintf(lines[0], 96, "%s RETICLE THEME: %s", g_menuRow == 0 ? ">" : " ", g_cfg.reticleBlueTheme ? "VERGIL ICE BLUE" : "DMC5 MINT GREEN");
        std::snprintf(lines[1], 96, "%s MIRAGE FIXED DMG: %.0f", g_menuRow == 1 ? ">" : " ", g_cfg.mirageFixedDamage);
        std::snprintf(lines[2], 96, "%s JUST WINDOW GROUND: %.0f MS", g_menuRow == 2 ? ">" : " ", g_cfg.jcJustWindowGroundMs);
        std::snprintf(lines[3], 96, "%s SFX VOLUME: %.0f%%", g_menuRow == 3 ? ">" : " ", g_cfg.masterSfxVolume * 100.0f);
        std::snprintf(lines[4], 96, "%s [ENTER] REFILL 10 DT RUNES NOW", g_menuRow == 4 ? ">" : " ");
        std::snprintf(lines[5], 96, "%s [ENTER] SAVE CONFIG TO INI", g_menuRow == 5 ? ">" : " ");

        for (int r = 0; r < 6; ++r) {
            bool sel = (r == g_menuRow);
            PushText2D(px + 16.0f, py + (48.0f + r * 30.0f) * uiScale, 1.55f * uiScale, lines[r],
                       sel ? 0.45f : 0.85f, sel ? 0.95f : 0.85f, 1.0f, 1.0f);
        }
    }
}

// =========================================================================
// Build 3D Judgement Cut / Void Slash Spatial Rift Spheres & Mirage Tails
// =========================================================================
void Push3DTriGrad(std::vector<ColorVertex3D>& dst,
                   const Vec3& a, float ra, float ga, float ba, float aa,
                   const Vec3& b, float rb, float gb, float bb, float ab,
                   const Vec3& c, float rc, float gc, float bc, float ac) {
    if (dst.size() + 3 > MAX_3D_LINE_V) return;
    dst.push_back({a.x, a.y, a.z, ra, ga, ba, aa});
    dst.push_back({b.x, b.y, b.z, rb, gb, bb, ab});
    dst.push_back({c.x, c.y, c.z, rc, gc, bc, ac});
}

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

// Continuous 32-segment razor-sharp curved dimensional slash arc with sin(t*pi) tapered needle tips
void Push3DSmoothArc(std::vector<ColorVertex3D>& dst,
                     const Vec3& center, const Vec3& e1, const Vec3& e2,
                     float radius, float phase, float arcSpan, const Vec3& camPos,
                     float halfW, float r, float g, float bl, float peakAlpha,
                     float wPow, float aPow) {
    constexpr int SEG = 32;
    if (dst.size() + size_t(SEG) * 6 > MAX_3D_LINE_V) return;

    Vec3 prevL{}, prevR{}, prevSide{0.0f, 0.0f, 0.0f};
    float prevA = 0.0f;
    bool hasPrev = false;

    for (int i = 0; i <= SEG; ++i) {
        float t = float(i) / float(SEG);
        float ang = phase + t * arcSpan;
        float ca = std::cos(ang), sa = std::sin(ang);

        Vec3 pt = {center.x + radius * (ca * e1.x + sa * e2.x),
                   center.y + radius * (ca * e1.y + sa * e2.y),
                   center.z + radius * (ca * e1.z + sa * e2.z)};
        Vec3 tan = {-sa * e1.x + ca * e2.x,
                    -sa * e1.y + ca * e2.y,
                    -sa * e1.z + ca * e2.z};
        Vec3 view = {camPos.x - pt.x, camPos.y - pt.y, camPos.z - pt.z};
        Vec3 side = {tan.y * view.z - tan.z * view.y,
                     tan.z * view.x - tan.x * view.z,
                     tan.x * view.y - tan.y * view.x};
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

        float env = std::max(0.0f, std::sin(t * PI_F));
        float w = halfW * std::pow(env, wPow);
        float a = peakAlpha * std::pow(env, aPow);

        Vec3 curL = {pt.x - side.x * w, pt.y - side.y * w, pt.z - side.z * w};
        Vec3 curR = {pt.x + side.x * w, pt.y + side.y * w, pt.z + side.z * w};

        if (hasPrev) {
            ColorVertex3D v00{prevL.x, prevL.y, prevL.z, r, g, bl, prevA};
            ColorVertex3D v01{prevR.x, prevR.y, prevR.z, r, g, bl, prevA};
            ColorVertex3D v11{curR.x,  curR.y,  curR.z,  r, g, bl, a};
            ColorVertex3D v10{curL.x,  curL.y,  curL.z,  r, g, bl, a};
            dst.push_back(v00); dst.push_back(v01); dst.push_back(v11);
            dst.push_back(v00); dst.push_back(v11); dst.push_back(v10);
        }
        prevL = curL;
        prevR = curR;
        prevA = a;
        hasPrev = true;
    }
}

void Build3DSpheresAndTails(const RenderFrameSnapshot& snap) {
    if (!snap.hasCamera) return;

    // 1. Streaming tapered astral sword-tail wakes behind flying/orbiting Mirage Blades
    for (const auto& b : snap.blades) {
        if (b.occluded || !b.trailOn || b.alpha <= 0.02f) continue;
        Vec3 tailEnd = {b.pos.x - b.fwd.x * 0.95f, b.pos.y - b.fwd.y * 0.95f, b.pos.z - b.fwd.z * 0.95f};
        Push3DTaperedRibbon(g_verts3DAdd, tailEnd, b.pos, snap.camPos, 0.0f, 0.042f,
                            0.22f, 0.80f, 1.00f, 0.0f, 0.58f * b.alpha);
    }

    // 2. 3D Judgement Cut / Void Slash Fresnel Dimensional Orb + Smooth 32-Seg Tapered Razor Arcs!
    for (const auto& sp : snap.spheres) {
        if (sp.ageSec < 0.0f || sp.ageSec >= sp.durationSec) continue;
        float u = sp.ageSec / std::max(0.05f, sp.durationSec);
        float grow = std::min(1.0f, u * 6.5f);
        float fade = (u < 0.52f) ? 1.0f : std::max(0.0f, (1.0f - u) / 0.48f);
        float R = sp.radius * (0.58f + 0.42f * grow);

        // Front-hemisphere-only high-subdivision Fresnel dimensional sphere:
        //   - AlphaBlend core: deep indigo-violet vacuum fading smoothly to alpha=0 at silhouette (zero hard polygon edge!)
        //   - Additive rim: subtle glassy cyan-violet Fresnel bubble highlighting 3D spherical curvature
        const int latSteps = 18, lonSteps = 32;
        const float coreR = R * 0.90f;
        const float darkPeak = (sp.tier == 2) ? 0.46f : 0.38f;
        const float coreCr = (sp.tier >= 2) ? 0.09f : 0.04f;
        const float coreCg = 0.02f;
        const float coreCb = (sp.tier >= 2) ? 0.20f : 0.14f;
        const float rimCr = (sp.tier >= 2) ? 0.62f : 0.28f;
        const float rimCg = (sp.tier >= 2) ? 0.44f : 0.62f;
        const float rimCb = 1.00f;
        const float rimPeak = (sp.tier == 2) ? 0.40f : 0.32f;

        auto evalSphereVtx = [&](float p, float t, Vec3& outP, float& outNdv) {
            float cp = std::cos(p);
            Vec3 n = {cp * std::cos(t), std::sin(p), cp * std::sin(t)};
            outP = {sp.center.x + coreR * n.x, sp.center.y + coreR * n.y, sp.center.z + coreR * n.z};
            Vec3 v = {snap.camPos.x - outP.x, snap.camPos.y - outP.y, snap.camPos.z - outP.z};
            float vl = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
            float rawNdv = (vl > 1e-4f) ? ((n.x * v.x + n.y * v.y + n.z * v.z) / vl) : 0.0f;
            outNdv = std::max(0.0f, rawNdv);
        };

        auto coreAlphaFn = [&](float ndv) -> float {
            return darkPeak * fade * std::pow(ndv, 1.55f);
        };
        auto rimAlphaFn = [&](float ndv) -> float {
            float softEdge = std::min(1.0f, ndv / 0.24f); // smoothly reaches 0 at silhouette ndv=0
            float fres = std::pow(1.0f - ndv, 2.25f);
            return rimPeak * fade * softEdge * fres;
        };

        for (int i = 0; i < latSteps; ++i) {
            float p0 = (float(i) / float(latSteps) - 0.5f) * PI_F;
            float p1 = (float(i + 1) / float(latSteps) - 0.5f) * PI_F;
            for (int j = 0; j < lonSteps; ++j) {
                float t0 = (float(j) / float(lonSteps)) * TAU_F;
                float t1 = (float(j + 1) / float(lonSteps)) * TAU_F;
                Vec3 a{}, b{}, c{}, d{};
                float na = 0.0f, nb = 0.0f, nc = 0.0f, nd = 0.0f;
                evalSphereVtx(p0, t0, a, na);
                evalSphereVtx(p0, t1, b, nb);
                evalSphereVtx(p1, t1, c, nc);
                evalSphereVtx(p1, t0, d, nd);
                if (na <= 1e-4f && nb <= 1e-4f && nc <= 1e-4f && nd <= 1e-4f) continue;

                float ca0 = coreAlphaFn(na), cb0 = coreAlphaFn(nb), cc0 = coreAlphaFn(nc), cd0 = coreAlphaFn(nd);
                Push3DTriGrad(g_verts3DAlpha, a, coreCr, coreCg, coreCb, ca0,
                                              b, coreCr, coreCg, coreCb, cb0,
                                              c, coreCr, coreCg, coreCb, cc0);
                Push3DTriGrad(g_verts3DAlpha, a, coreCr, coreCg, coreCb, ca0,
                                              c, coreCr, coreCg, coreCb, cc0,
                                              d, coreCr, coreCg, coreCb, cd0);

                float ra0 = rimAlphaFn(na), rb0 = rimAlphaFn(nb), rc0 = rimAlphaFn(nc), rd0 = rimAlphaFn(nd);
                Push3DTriGrad(g_verts3DAdd, a, rimCr, rimCg, rimCb, ra0,
                                            b, rimCr, rimCg, rimCb, rb0,
                                            c, rimCr, rimCg, rimCb, rc0);
                Push3DTriGrad(g_verts3DAdd, a, rimCr, rimCg, rimCb, ra0,
                                            c, rimCr, rimCg, rimCb, rc0,
                                            d, rimCr, rimCg, rimCb, rd0);
            }
        }

        // Smooth 32-segment razor-sharp curved dimensional slash filaments (Outer Glow Aura + Blazing Ice Core)
        int numRings = (sp.tier == 2) ? 14 : ((sp.tier == 1) ? 11 : ((sp.tier == 3) ? 10 : 9));
        float auraR = (sp.tier >= 2) ? 0.62f : 0.20f;
        float auraG = (sp.tier >= 2) ? 0.36f : 0.64f;
        float auraB = 1.00f;
        float coreArcR = (sp.tier >= 2) ? 0.96f : 0.86f;
        float coreArcG = (sp.tier >= 2) ? 0.88f : 0.96f;
        float coreArcB = 1.00f;
        float baseCoreW = (sp.tier == 2) ? 0.016f : ((sp.tier == 1) ? 0.013f : 0.011f);
        float baseAuraW = (sp.tier == 2) ? 0.048f : ((sp.tier == 1) ? 0.038f : 0.032f);

        for (int k = 0; k < numRings; ++k) {
            float tilt1 = float(k) * 1.178f + u * 2.1f;
            float tilt2 = float(k) * 0.785f - u * 1.6f;
            Vec3 e1 = {std::cos(tilt1), std::sin(tilt2) * 0.68f, std::sin(tilt1)};
            float el1 = std::sqrt(e1.x * e1.x + e1.y * e1.y + e1.z * e1.z);
            e1 = {e1.x / el1, e1.y / el1, e1.z / el1};
            Vec3 ref = (std::fabs(e1.y) < 0.8f) ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
            Vec3 e2 = {e1.y * ref.z - e1.z * ref.y, e1.z * ref.x - e1.x * ref.z, e1.x * ref.y - e1.y * ref.x};
            float el2 = std::sqrt(e2.x * e2.x + e2.y * e2.y + e2.z * e2.z);
            e2 = {e2.x / el2, e2.y / el2, e2.z / el2};

            float rK = R * (0.88f + 0.15f * std::sin(float(k) * 1.73f));
            float phase = u * 7.2f + float(k) * 0.95f;
            float arcSpan = PI_F * (1.08f + 0.36f * std::fabs(std::cos(float(k) * 1.11f)));

            // Layer A: soft luminous blue-violet aura
            Push3DSmoothArc(g_verts3DAdd, sp.center, e1, e2, rK, phase, arcSpan, snap.camPos,
                            baseAuraW, auraR, auraG, auraB, 0.38f * fade, 0.85f, 1.15f);
            // Layer B: needle-thin razor-bright ice-white core
            Push3DSmoothArc(g_verts3DAdd, sp.center, e1, e2, rK, phase, arcSpan, snap.camPos,
                            baseCoreW, coreArcR, coreArcG, coreArcB, 0.92f * fade, 0.65f, 0.55f);
        }
    }
}

void HandleTuningMenuKeys() {
    if (!g_cfg.enableTuningMenu) {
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
        else if (g_menuRow == 2) g_cfg.jcJustWindowGroundMs = std::max(34.0f, std::min(150.0f, g_cfg.jcJustWindowGroundMs + dir * 5.0f));
        else if (g_menuRow == 3) g_cfg.masterSfxVolume = std::max(0.0f, std::min(1.5f, g_cfg.masterSfxVolume + dir * 0.05f));
    }
    if (en && (!g_ltWas && !g_rtWas)) {
        if (g_menuRow == 4) YamatoCombat::RefillDevilTriggerFull();
        else if (g_menuRow == 5) { SaveConfig(); SetStatusToast("SAVED TO DMC5_YAMATO.INI", 1600); }
    }
    g_upWas = up; g_dnWas = dn; g_ltWas = lt; g_rtWas = rt;
}

void RenderFrame(IDXGISwapChain* sc) {
    RenderFrameSnapshot snap{};
    YamatoCombat::CopyRenderSnapshot(snap);
    HandleTuningMenuKeys();

    if (!g_cfg.enableOverlay) return;
    if (!EnsureD3DResources(sc)) return;

    g_verts2D.clear();
    g_verts3DAlpha.clear();
    g_verts3DAdd.clear();

    bool gameMenuOpen = YamatoCombat::IsGameMenuOpen();
    if (!gameMenuOpen) {
        Build3DSpheresAndTails(snap);
    }
    BuildHud2D(snap);

    bool has3DBlades = !gameMenuOpen && snap.hasCamera && g_bladeGpuReady && !snap.blades.empty();
    bool has3DLines  = !gameMenuOpen && snap.hasCamera && (!g_verts3DAlpha.empty() || !g_verts3DAdd.empty());
    bool has2D       = !g_verts2D.empty();
    if (!has3DBlades && !has3DLines && !has2D) return;

    // Save complete DX11 state (RTV, DSV, VP, VS, PS, CB0, SRV0, Samp0, IL, Topo, VB0, IB, Blend, RS, DSS)
    ID3D11RenderTargetView* oldRTV = nullptr;
    ID3D11DepthStencilView* oldDSV = nullptr;
    g_ctx->OMGetRenderTargets(1, &oldRTV, &oldDSV);

    UINT numVP = 1;
    D3D11_VIEWPORT oldVP{};
    g_ctx->RSGetViewports(&numVP, &oldVP);

    ID3D11VertexShader* oldVS = nullptr;
    ID3D11PixelShader*  oldPS = nullptr;
    ID3D11Buffer*       oldVSCB = nullptr;
    ID3D11Buffer*       oldPSCB = nullptr;
    ID3D11ShaderResourceView* oldSRV = nullptr;
    ID3D11SamplerState* oldSamp = nullptr;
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
    g_ctx->PSGetShader(&oldPS, nullptr, nullptr);
    g_ctx->VSGetConstantBuffers(0, 1, &oldVSCB);
    g_ctx->PSGetConstantBuffers(0, 1, &oldPSCB);
    g_ctx->PSGetShaderResources(0, 1, &oldSRV);
    g_ctx->PSGetSamplers(0, 1, &oldSamp);
    g_ctx->IAGetInputLayout(&oldIL);
    g_ctx->IAGetPrimitiveTopology(&oldTopo);
    g_ctx->IAGetVertexBuffers(0, 1, &oldVB, &oldStride, &oldOffset);
    g_ctx->IAGetIndexBuffer(&oldIB, &oldIBFmt, &oldIBOff);
    g_ctx->OMGetBlendState(&oldBlend, oldBF, &oldMask);
    g_ctx->RSGetState(&oldRS);
    g_ctx->OMGetDepthStencilState(&oldDSS, &oldStencil);

    D3D11_VIEWPORT vp{0.0f, 0.0f, g_screenW, g_screenH, 0.0f, 1.0f};
    g_ctx->RSSetViewports(1, &vp);
    g_ctx->RSSetState(g_rsNoCull);
    FLOAT zeroBF[4] = {0, 0, 0, 0};

    // -----------------------------------------------------------------
    // Pass 1: 3D Mirage Blades (wp08_001) & 3D Judgement Cut Spheres
    // -----------------------------------------------------------------
    if ((has3DBlades || has3DLines) && g_dsv) {
        g_ctx->ClearDepthStencilView(g_dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
        g_ctx->OMSetRenderTargets(1, &g_rtv, g_dsv);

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
            g_ctx->PSSetShaderResources(0, 1, &g_srvBladeTex);
            g_ctx->PSSetSamplers(0, 1, &g_sampLinear);
            g_ctx->OMSetBlendState(g_blendAlpha, zeroBF, 0xFFFFFFFF);
            g_ctx->OMSetDepthStencilState(g_dss3DReadWrite, 0);

            for (const auto& b : snap.blades) {
                if (b.occluded || b.alpha <= 0.01f) continue;
                // Orthonormal basis: +Z_local = b.fwd, +Y_local = b.up, +X_local = up x fwd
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
                cb.camPosAndAlpha[0] = snap.camPos.x;
                cb.camPosAndAlpha[1] = snap.camPos.y;
                cb.camPosAndAlpha[2] = snap.camPos.z;
                cb.camPosAndAlpha[3] = b.alpha;
                cb.tintAndGlow[0] = 0.24f; cb.tintAndGlow[1] = 0.82f; cb.tintAndGlow[2] = 1.00f;
                cb.tintAndGlow[3] = b.glow;

                D3D11_MAPPED_SUBRESOURCE mp{};
                if (SUCCEEDED(g_ctx->Map(g_cbBlade, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) {
                    std::memcpy(mp.pData, &cb, sizeof(cb));
                    g_ctx->Unmap(g_cbBlade, 0);
                    g_ctx->DrawIndexed(g_bladeIdxCnt, 0, 0);
                }
            }
        }

        if (has3DLines && g_vsCol3D && g_psCol3D && g_ilCol3D && g_vbCol3D && g_cbCol3D) {
            D3D11_MAPPED_SUBRESOURCE mpCB{};
            if (SUCCEEDED(g_ctx->Map(g_cbCol3D, 0, D3D11_MAP_WRITE_DISCARD, 0, &mpCB))) {
                std::memcpy(mpCB.pData, snap.viewProj.m, sizeof(World3DCBData));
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

            if (!g_verts3DAlpha.empty()) {
                D3D11_MAPPED_SUBRESOURCE mv{};
                if (SUCCEEDED(g_ctx->Map(g_vbCol3D, 0, D3D11_MAP_WRITE_DISCARD, 0, &mv))) {
                    std::memcpy(mv.pData, g_verts3DAlpha.data(), g_verts3DAlpha.size() * sizeof(ColorVertex3D));
                    g_ctx->Unmap(g_vbCol3D, 0);
                    g_ctx->OMSetBlendState(g_blendAlpha, zeroBF, 0xFFFFFFFF);
                    g_ctx->Draw(static_cast<UINT>(g_verts3DAlpha.size()), 0);
                }
            }
            if (!g_verts3DAdd.empty()) {
                D3D11_MAPPED_SUBRESOURCE mv{};
                if (SUCCEEDED(g_ctx->Map(g_vbCol3D, 0, D3D11_MAP_WRITE_DISCARD, 0, &mv))) {
                    std::memcpy(mv.pData, g_verts3DAdd.data(), g_verts3DAdd.size() * sizeof(ColorVertex3D));
                    g_ctx->Unmap(g_vbCol3D, 0);
                    g_ctx->OMSetBlendState(g_blendAdd, zeroBF, 0xFFFFFFFF);
                    g_ctx->Draw(static_cast<UINT>(g_verts3DAdd.size()), 0);
                }
            }
        }
    }

    // -----------------------------------------------------------------
    // Pass 2: Pure Graphical DMC5 2D HUD (10-Rune DT Bar + 12-Seg Lock-On Ring)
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

    // Restore complete DX11 state cleanly
    g_ctx->OMSetRenderTargets(1, &oldRTV, oldDSV);
    SafeRelease(oldRTV); SafeRelease(oldDSV);
    if (numVP > 0) g_ctx->RSSetViewports(numVP, &oldVP);
    g_ctx->VSSetShader(oldVS, nullptr, 0); SafeRelease(oldVS);
    g_ctx->PSSetShader(oldPS, nullptr, 0); SafeRelease(oldPS);
    g_ctx->VSSetConstantBuffers(0, 1, &oldVSCB); SafeRelease(oldVSCB);
    g_ctx->PSSetConstantBuffers(0, 1, &oldPSCB); SafeRelease(oldPSCB);
    g_ctx->PSSetShaderResources(0, 1, &oldSRV); SafeRelease(oldSRV);
    g_ctx->PSSetSamplers(0, 1, &oldSamp); SafeRelease(oldSamp);
    g_ctx->IASetInputLayout(oldIL); SafeRelease(oldIL);
    g_ctx->IASetPrimitiveTopology(oldTopo);
    g_ctx->IASetVertexBuffers(0, 1, &oldVB, &oldStride, &oldOffset); SafeRelease(oldVB);
    g_ctx->IASetIndexBuffer(oldIB, oldIBFmt, oldIBOff); SafeRelease(oldIB);
    g_ctx->OMSetBlendState(oldBlend, oldBF, oldMask); SafeRelease(oldBlend);
    g_ctx->RSSetState(oldRS); SafeRelease(oldRS);
    g_ctx->OMSetDepthStencilState(oldDSS, oldStencil); SafeRelease(oldDSS);
}

HRESULT STDMETHODCALLTYPE Hook_Present(IDXGISwapChain* sc, UINT sync, UINT flags) {
    RenderFrame(sc);
    return g_origPresent(sc, sync, flags);
}

HRESULT STDMETHODCALLTYPE Hook_ResizeBuffers(IDXGISwapChain* sc, UINT cnt, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags) {
    ReleaseRenderTargets();
    return g_origResize(sc, cnt, w, h, fmt, flags);
}

} // namespace

namespace YamatoRenderer {

bool Install() {
    for (int i = 0; i < 120; ++i) {
        if (GetModuleHandleA("rd3d11_x64_rwdi.dll") && GetModuleHandleA("d3d11.dll")) break;
        Sleep(200);
    }
    // Wait after avifil32.dll (2500ms) so our SwapChain vtable swap chains cleanly!
    Sleep(1800);

    HMODULE hD3D11 = GetModuleHandleA("d3d11.dll");
    if (!hD3D11) return false;

    using FnCreateDevSC = HRESULT (WINAPI*)(
        IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
        const D3D_FEATURE_LEVEL*, UINT, UINT,
        const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**, ID3D11Device**,
        D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    auto fnCreate = reinterpret_cast<FnCreateDevSC>(GetProcAddress(hD3D11, "D3D11CreateDeviceAndSwapChain"));
    if (!fnCreate) return false;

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
        DWORD oldProt = 0;
        if (VirtualProtect(&g_swapVtbl[8], sizeof(void*) * 8, PAGE_READWRITE, &oldProt)) {
            g_origPresent  = reinterpret_cast<FnPresent>(g_swapVtbl[8]);
            g_origResize   = reinterpret_cast<FnResizeBuffers>(g_swapVtbl[13]);
            g_swapVtbl[8]  = reinterpret_cast<void*>(&Hook_Present);
            g_swapVtbl[13] = reinterpret_cast<void*>(&Hook_ResizeBuffers);
            VirtualProtect(&g_swapVtbl[8], sizeof(void*) * 8, oldProt, &oldProt);
            g_vtableHooked = true;
            g_state.hookOverlayOk = true;
            LogMsg("DX11 SwapChain vtable hooked: Present=%p Resize=%p",
                   reinterpret_cast<void*>(g_origPresent), reinterpret_cast<void*>(g_origResize));
        }
        dummySC->Release();
        if (dummyCtx) dummyCtx->Release();
        if (dummyDev) dummyDev->Release();
    }

    DestroyWindow(dummyWnd);
    UnregisterClassA(wc.lpszClassName, wc.hInstance);
    return g_vtableHooked;
}

void Uninstall() {
    if (g_vtableHooked && g_swapVtbl) {
        DWORD oldProt = 0;
        if (VirtualProtect(&g_swapVtbl[8], sizeof(void*) * 8, PAGE_READWRITE, &oldProt)) {
            g_swapVtbl[8]  = reinterpret_cast<void*>(g_origPresent);
            g_swapVtbl[13] = reinterpret_cast<void*>(g_origResize);
            VirtualProtect(&g_swapVtbl[8], sizeof(void*) * 8, oldProt, &oldProt);
        }
        g_vtableHooked = false;
    }
    ReleaseAllResources();
}

bool IsMenuOpen() {
    return g_menuOpen;
}

} // namespace YamatoRenderer
