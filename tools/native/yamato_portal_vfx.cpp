#include "yamato_portal_vfx.h"
#include "yamato_portal_vfx_shaders.h"

#include "config.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// ============================================================================
// YamatoPortalVfx implementation (v4, CG-matched).
//
// ---------------------------------------------------------------------------
// Shader contract (yamato_portal_vfx_shaders_p1.h / _p2.h) — byte exact:
//   cbuffer PortalCB : register(b0)   -> 272 bytes, row-major
//     off   0  row_major float4x4 gViewProj
//     off  64  row_major float4x4 gInvViewProj
//     off 128  float4 gCamPos_Time        xyz = camera position, w = total time
//     off 144  float4 gPortalPos_Scale    xyz = portal centre,     w = portal scale
//     off 160  float4 gPortalRight_Open   xyz = portal right,     w = openVisual
//     off 176  float4 gPortalFwd_Collapse xyz = portal forward,   w = collapse
//     off 192  float4 gSlash_Charge_Warp  x = slashV, y = slashH, z = charge, w = warp
//     off 208  float4 gHold_Screen_Srgb   x = hold, y = screenW, z = screenH, w = srgb
//     off 224  float4 gTexFlags           x = hasFractal, y = hasSceneDepth,
//                                          z = hasSmoke,   w = hasMagicFog
//     off 240  float4 gExtraFlags         x = hasSceneCopy, y = hdrMode,
//                                          z = passParamA, w = passParamB
//     off 256  float4 gBloomTexel_Aspect  xy = source texel size, z = openRaw, w = aspect
//
//   Texture slots: t0 gSceneCopy, t1 gSceneDepth, t2 gSmoke,
//                  t3 gMagicFog, t4 gFractal, t5 gGlint
//   Samplers:      s0 sWrap (repeat), s1 sClamp (clamp)
//
//   UV convention (world quad): uv.y = 0 -> BOTTOM of the door (the ground
//   mist / rising smoke of PS_MistAndRim lives at p.y < 0, i.e. uv.y < 0.5),
//   uv.y = 1 -> TOP. uv.x = 0 -> the viewer's left, uv.x = 1 -> the viewer's
//   right (the horizontal slash of PS_CrossSlash sweeps qh.x from -1 to +1).
//
//   gExtraFlags.y ("hdrMode") > 0.5 switches PS_CrossSlash / PS_MistAndRim to
//   their linear-HDR branch and enables the manual foreground-arm occlusion
//   through gSceneDepth in t1.
//
//   gExtraFlags.z ("passParamA") is the bright-pass threshold in PS_BloomDown,
//   the bloom gain in PS_BloomComposite and the hold-bar enable in PS_Overlay
//   (three separate draws -> three separate constant buffer uploads).
//   gExtraFlags.w ("passParamB") is the up-sample radius in PS_BloomUp.
//
// ---------------------------------------------------------------------------
// Render order (RenderWorld):
//   1) PS_PortalPointLight  fullscreen, additive, needs scene depth
//   2) PS_VoidAndRefract    world quad, alpha blend
//   3) PS_MistAndRim        world quad, additive
//   4) PS_CrossSlash        world quad, additive
//   5) 4 level FP16 fog-glow bloom pyramid + additive composite
// ============================================================================

namespace YamatoPortalVfx {
namespace {

template <typename T>
inline void SafeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

// POSITION (R32G32B32) + TEXCOORD0 (R32G32) + TEXCOORD1 (R32G32B32A32) = 36 bytes
struct PortalVertex {
    float pos[3];
    float uv[2];
    float extra[4];
};

// Must stay byte-identical to "cbuffer PortalCB" in the v4 HLSL headers.
struct alignas(16) PortalCB {
    float gViewProj[16];
    float gInvViewProj[16];
    float gCamPos_Time[4];
    float gPortalPos_Scale[4];
    float gPortalRight_Open[4];
    float gPortalFwd_Collapse[4];
    float gSlash_Charge_Warp[4];
    float gHold_Screen_Srgb[4];
    float gTexFlags[4];
    float gExtraFlags[4];
    float gBloomTexel_Aspect[4];
};
static_assert(sizeof(PortalCB) == 272, "PortalCB must match the HLSL cbuffer byte for byte");

// ------------------------------------------------------------------ bloom
struct BloomMip {
    ID3D11Texture2D*          tex = nullptr;
    ID3D11RenderTargetView*   rtv = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    UINT                      w   = 0;
    UINT                      h   = 0;
};

constexpr int   kBloomLevels    = 4;      // W/2, W/4, W/8, W/16
constexpr UINT  kBloomMinSize   = 4;
constexpr float kBloomThreshold = 1.35f;  // bright-pass knee (PS_BloomDown, gExtraFlags.z)
constexpr float kBloomRadius    = 1.00f;  // up-sample radius  (PS_BloomUp,   gExtraFlags.w)
constexpr float kBloomGain      = 0.42f;  // composite gain    (PS_BloomComposite)

BloomMip g_bloom[kBloomLevels];
UINT     g_bloomBaseW = 0;
UINT     g_bloomBaseH = 0;

// ------------------------------------------------------------------ sizes
constexpr UINT  kMaxVerts  = 16;     // one quad (6 verts) with headroom
constexpr float kQuadHalfW = 5.40f;  // 10.8m envelope
constexpr float kQuadHalfH = 2.75f;  //  5.5m envelope

// ------------------------------------------------------------- open curve
constexpr float kOpenOvershoot      = 0.045f;  // peak +4.5% elastic overshoot
constexpr float kTearWindowSec      = 0.40f;  // TearOpen duration
constexpr float kTearOvershootStart = 0.62f;  // fraction of the tear that overshoots
constexpr float kStableSettleSec    = 0.25f;  // OpenStable settling window

// ------------------------------------------------------------------ state
ID3D11VertexShader* g_vsWorld           = nullptr;
ID3D11VertexShader* g_vsFull            = nullptr;
ID3D11PixelShader*  g_psPointLight      = nullptr;
ID3D11PixelShader*  g_psVoid            = nullptr;
ID3D11PixelShader*  g_psMist            = nullptr;
ID3D11PixelShader*  g_psSlash           = nullptr;
ID3D11PixelShader*  g_psBloomDown       = nullptr;
ID3D11PixelShader*  g_psBloomUp         = nullptr;
ID3D11PixelShader*  g_psBloomComposite  = nullptr;
ID3D11PixelShader*  g_psOverlay         = nullptr;
ID3D11InputLayout*  g_il                = nullptr;
ID3D11Buffer*       g_cb                = nullptr;
ID3D11Buffer*       g_vb                = nullptr;
ID3D11Texture2D*    g_fallbackTex       = nullptr;
ID3D11ShaderResourceView* g_fallbackSRV = nullptr;
bool                g_ready             = false;

// ------------------------------------------------------------------ math
struct V3 {
    float x, y, z;
};

inline V3 VAdd(V3 a, V3 b) { return V3{a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 VMul(V3 a, float s) { return V3{a.x * s, a.y * s, a.z * s}; }
inline float VDot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 VCross(V3 a, V3 b) {
    return V3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline V3 VNorm(V3 a, V3 fallback) {
    const float l2 = VDot(a, a);
    if (l2 < 1e-8f) return fallback;
    return VMul(a, 1.0f / std::sqrt(l2));
}
inline V3 VArr(const float v[3]) { return V3{v[0], v[1], v[2]}; }
inline float Clamp01(float v) { return std::min(1.0f, std::max(0.0f, v)); }
inline float SmoothStep(float e0, float e1, float x) {
    const float t = Clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

// Gauss-Jordan 4x4 matrix inversion in double precision (row-major).
// Falls back to the identity matrix when the matrix is singular.
bool InvertMatrix4x4(const float m[16], float out[16]) {
    double a[4][8]{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            a[r][c]     = static_cast<double>(m[r * 4 + c]);
            a[r][c + 4] = (r == c) ? 1.0 : 0.0;
        }
    }
    for (int col = 0; col < 4; ++col) {
        int piv = col;
        double maxAbs = std::fabs(a[col][col]);
        for (int r = col + 1; r < 4; ++r) {
            const double v = std::fabs(a[r][col]);
            if (v > maxAbs) { maxAbs = v; piv = r; }
        }
        if (maxAbs < 1e-12) {
            for (int i = 0; i < 16; ++i) out[i] = ((i % 5) == 0) ? 1.0f : 0.0f;
            return false;
        }
        if (piv != col) {
            for (int c = 0; c < 8; ++c) std::swap(a[col][c], a[piv][c]);
        }
        const double invP = 1.0 / a[col][col];
        for (int c = 0; c < 8; ++c) a[col][c] *= invP;
        for (int r = 0; r < 4; ++r) {
            if (r == col) continue;
            const double factor = a[r][col];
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

// Elastic overshoot of the opening curve: a light +4.5% bounce at the end of
// TearOpen that settles back to exactly 1.0 during the first 0.25s of
// OpenStable. The raw (un-bounced) value is kept separately for the shaders.
float ComputeOpenVisual(const PortalRenderState& st) {
    const float raw = st.openT;
    if (raw <= 0.0f) return 0.0f;

    float over = 0.0f;
    if (st.phase == kPhaseTearOpen) {
        const float x = Clamp01(st.phaseTime / kTearWindowSec);
        const float k = SmoothStep(kTearOvershootStart, 1.0f, x);
        over = kOpenOvershoot * k * k;
    } else if (st.phase == kPhaseOpenStable) {
        const float k = 1.0f - Clamp01(st.phaseTime / kStableSettleSec);
        over = kOpenOvershoot * (k * k * (3.0f - 2.0f * k));
    }
    return raw * (1.0f + over);
}

// ------------------------------------------------------------- geometry
void PushQuad(std::vector<PortalVertex>& out, V3 center, V3 ax, V3 ay,
              float halfW, float halfH, const float extra[4]) {
    static const float kCorner[6][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}};
    for (const auto& c : kCorner) {
        const float sx = c[0] * 2.0f - 1.0f;
        const float sy = c[1] * 2.0f - 1.0f;
        const V3 p = VAdd(center, VAdd(VMul(ax, sx * halfW), VMul(ay, sy * halfH)));
        PortalVertex v{};
        v.pos[0] = p.x;
        v.pos[1] = p.y;
        v.pos[2] = p.z;
        v.uv[0]  = c[0];
        v.uv[1]  = c[1];
        std::memcpy(v.extra, extra, sizeof(v.extra));
        out.push_back(v);
    }
}

void UploadAndDraw(ID3D11DeviceContext* ctx, const std::vector<PortalVertex>& verts) {
    if (verts.empty()) return;
    const UINT count = static_cast<UINT>(std::min<size_t>(verts.size(), kMaxVerts));
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(g_vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    std::memcpy(m.pData, verts.data(), sizeof(PortalVertex) * count);
    ctx->Unmap(g_vb, 0);
    const UINT stride = sizeof(PortalVertex);
    const UINT offset = 0;
    ctx->IASetVertexBuffers(0, 1, &g_vb, &stride, &offset);
    ctx->Draw(count, 0);
}

// ----------------------------------------------------------- bloom targets
void ReleaseBloomTargets() {
    for (int i = 0; i < kBloomLevels; ++i) {
        SafeRelease(g_bloom[i].srv);
        SafeRelease(g_bloom[i].rtv);
        SafeRelease(g_bloom[i].tex);
        g_bloom[i].w = 0;
        g_bloom[i].h = 0;
    }
    g_bloomBaseW = 0;
    g_bloomBaseH = 0;
}

// Creates (or re-creates on resolution change) the 4 level FP16 pyramid:
// W/2, W/4, W/8, W/16. Returns false on any failure -> caller skips the pass.
bool EnsureBloomTargets(ID3D11Device* dev, UINT screenW, UINT screenH) {
    if (!dev) return false;
    if (screenW < 1u) screenW = 1u;
    if (screenH < 1u) screenH = 1u;

    if (g_bloom[0].tex && g_bloom[0].rtv && g_bloom[0].srv &&
        g_bloomBaseW == screenW && g_bloomBaseH == screenH) {
        return true;
    }
    ReleaseBloomTargets();

    for (int i = 0; i < kBloomLevels; ++i) {
        const UINT w = std::max(kBloomMinSize, screenW >> (i + 1));
        const UINT h = std::max(kBloomMinSize, screenH >> (i + 1));

        D3D11_TEXTURE2D_DESC td{};
        td.Width            = w;
        td.Height           = h;
        td.MipLevels        = 1;
        td.ArraySize        = 1;
        td.Format           = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage            = D3D11_USAGE_DEFAULT;
        td.BindFlags        = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

        if (FAILED(dev->CreateTexture2D(&td, nullptr, &g_bloom[i].tex)) || !g_bloom[i].tex) {
            LogMsg("[PortalVfx] bloom level %d texture creation failed", i);
            ReleaseBloomTargets();
            return false;
        }
        if (FAILED(dev->CreateRenderTargetView(g_bloom[i].tex, nullptr, &g_bloom[i].rtv)) ||
            !g_bloom[i].rtv) {
            LogMsg("[PortalVfx] bloom level %d RTV creation failed", i);
            ReleaseBloomTargets();
            return false;
        }
        if (FAILED(dev->CreateShaderResourceView(g_bloom[i].tex, nullptr, &g_bloom[i].srv)) ||
            !g_bloom[i].srv) {
            LogMsg("[PortalVfx] bloom level %d SRV creation failed", i);
            ReleaseBloomTargets();
            return false;
        }
        g_bloom[i].w = w;
        g_bloom[i].h = h;
    }
    g_bloomBaseW = screenW;
    g_bloomBaseH = screenH;
    return true;
}

// -------------------------------------------------------------- state set
void SetViewportSize(ID3D11DeviceContext* ctx, UINT w, UINT h) {
    D3D11_VIEWPORT vp{};
    vp.Width    = static_cast<float>(w);
    vp.Height   = static_cast<float>(h);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    ctx->RSSetViewports(1, &vp);
}

void SetViewport(const YamatoJceVfx::SharedResources& r) {
    const UINT w = static_cast<UINT>(std::max(1.0f, r.screenW));
    const UINT h = static_cast<UINT>(std::max(1.0f, r.screenH));
    SetViewportSize(r.ctx, w, h);
}

// Always unbind t0 before (re)binding it: a resource that is bound for SRV
// while it is used as a render target is a D3D11 usage hazard.
void SetSlot0(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* srv) {
    ID3D11ShaderResourceView* nullSrvs[1] = {nullptr};
    ctx->PSSetShaderResources(0, 1, nullSrvs);
    if (srv) ctx->PSSetShaderResources(0, 1, &srv);
}

// t0..t5 contract: sceneCopy, sceneDepth, smoke, magicFog, fractal, glint.
void BindTextureSlots(const YamatoJceVfx::SharedResources& r) {
    ID3D11ShaderResourceView* srvs[6];
    srvs[0] = r.sceneCopySRV ? r.sceneCopySRV : g_fallbackSRV;
    srvs[1] = r.sceneDepthSRV ? r.sceneDepthSRV
                               : (r.fallbackDepth ? r.fallbackDepth : g_fallbackSRV);
    srvs[2] = r.srvSmoke     ? r.srvSmoke     : g_fallbackSRV;
    srvs[3] = r.srvMagicFog  ? r.srvMagicFog  : g_fallbackSRV;
    srvs[4] = r.srvFractal   ? r.srvFractal   : g_fallbackSRV;
    srvs[5] = r.srvGlint0005 ? r.srvGlint0005 : g_fallbackSRV;
    r.ctx->PSSetShaderResources(0, 6, srvs);
}

// Per pass overrides of the constant buffer.
struct PassSetup {
    float hdrMode       = 0.0f;  // gExtraFlags.y
    float passParamA    = 0.0f;  // gExtraFlags.z
    float passParamB    = 0.0f;  // gExtraFlags.w
    float bloomTexelX   = 0.0f;  // gBloomTexel_Aspect.x
    float bloomTexelY   = 0.0f;  // gBloomTexel_Aspect.y
    float srgbOverride  = -1.0f; // gHold_Screen_Srgb.w (< 0 -> r.rtvIsSrgb)
    float depthOverride = -1.0f; // gTexFlags.y      (< 0 -> computed)
};

void FillCB(const YamatoJceVfx::SharedResources& r, const PortalRenderState& st,
            const float viewProj[16], const float invViewProj[16], const float camPos[3],
            float openRaw, float openVisual, const PassSetup& ps) {
    ID3D11DeviceContext* ctx = r.ctx;
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    PortalCB* cb = static_cast<PortalCB*>(m.pData);
    std::memset(cb, 0, sizeof(PortalCB));

    std::memcpy(cb->gViewProj, viewProj, sizeof(float) * 16);
    std::memcpy(cb->gInvViewProj, invViewProj, sizeof(float) * 16);

    cb->gCamPos_Time[0] = camPos[0];
    cb->gCamPos_Time[1] = camPos[1];
    cb->gCamPos_Time[2] = camPos[2];
    cb->gCamPos_Time[3] = st.totalTime;

    cb->gPortalPos_Scale[0] = st.portalPos[0];
    cb->gPortalPos_Scale[1] = st.portalPos[1];
    cb->gPortalPos_Scale[2] = st.portalPos[2];
    cb->gPortalPos_Scale[3] = st.portalScale;

    cb->gPortalRight_Open[0] = st.portalRight[0];
    cb->gPortalRight_Open[1] = st.portalRight[1];
    cb->gPortalRight_Open[2] = st.portalRight[2];
    cb->gPortalRight_Open[3] = openVisual;

    cb->gPortalFwd_Collapse[0] = st.portalFwd[0];
    cb->gPortalFwd_Collapse[1] = st.portalFwd[1];
    cb->gPortalFwd_Collapse[2] = st.portalFwd[2];
    cb->gPortalFwd_Collapse[3] = st.collapseT;

    cb->gSlash_Charge_Warp[0] = st.slashVProg;
    cb->gSlash_Charge_Warp[1] = st.slashHProg;
    cb->gSlash_Charge_Warp[2] = st.chargeGlow;
    cb->gSlash_Charge_Warp[3] = st.warpAlpha;

    const float screenW = r.screenW > 1.0f ? r.screenW : 1920.0f;
    const float screenH = r.screenH > 1.0f ? r.screenH : 1080.0f;
    cb->gHold_Screen_Srgb[0] = st.holdProgress;
    cb->gHold_Screen_Srgb[1] = screenW;
    cb->gHold_Screen_Srgb[2] = screenH;
    cb->gHold_Screen_Srgb[3] = (ps.srgbOverride >= 0.0f)
                             ? (ps.srgbOverride > 0.5f ? 1.0f : 0.0f)
                             : (r.rtvIsSrgb ? 1.0f : 0.0f);

    cb->gTexFlags[0] = r.srvFractal   ? 1.0f : 0.0f;
    cb->gTexFlags[1] = (ps.depthOverride >= 0.0f)
                     ? (ps.depthOverride > 0.5f ? 1.0f : 0.0f)
                     : ((r.hasSceneDepth && r.sceneDepthSRV) ? 1.0f : 0.0f);
    cb->gTexFlags[2] = r.srvSmoke     ? 1.0f : 0.0f;
    cb->gTexFlags[3] = r.srvMagicFog  ? 1.0f : 0.0f;

    cb->gExtraFlags[0] = r.sceneCopySRV ? 1.0f : 0.0f;
    cb->gExtraFlags[1] = ps.hdrMode;
    cb->gExtraFlags[2] = ps.passParamA;
    cb->gExtraFlags[3] = ps.passParamB;

    cb->gBloomTexel_Aspect[0] = ps.bloomTexelX;
    cb->gBloomTexel_Aspect[1] = ps.bloomTexelY;
    cb->gBloomTexel_Aspect[2] = openRaw;
    cb->gBloomTexel_Aspect[3] = screenW / screenH;

    ctx->Unmap(g_cb, 0);

    ID3D11SamplerState* samps[2] = {r.sampWrap, r.sampClamp};
    ctx->PSSetSamplers(0, 2, samps);
    ctx->VSSetConstantBuffers(0, 1, &g_cb);
    ctx->PSSetConstantBuffers(0, 1, &g_cb);
}

// --------------------------------------------------------------- the quad
void BuildPortalQuad(std::vector<PortalVertex>& out, const PortalRenderState& st, float scale) {
    const V3 center = VArr(st.portalPos);
    const V3 fwd    = VNorm(VArr(st.portalFwd), V3{0.0f, 0.0f, 1.0f});
    const V3 right  = VNorm(VArr(st.portalRight), V3{1.0f, 0.0f, 0.0f});
    // cross(fwd, right) points up (+Y): uv.y = 0 lands on the ground edge.
    const V3 up     = VNorm(VCross(fwd, right), V3{0.0f, 1.0f, 0.0f});
    const float extra[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    out.clear();
    PushQuad(out, center, right, up, kQuadHalfW * scale, kQuadHalfH * scale, extra);
}

// ------------------------------------------------------------- bloom pass
void RenderBloomChain(const YamatoJceVfx::SharedResources& r, const PortalRenderState& st,
                      const float viewProj[16], const float invViewProj[16], const float camPos[3],
                      const std::vector<PortalVertex>& quad, float openRaw, float openVisual) {
    ID3D11DeviceContext* ctx = r.ctx;
    const UINT screenW = static_cast<UINT>(std::max(1.0f, r.screenW));
    const UINT screenH = static_cast<UINT>(std::max(1.0f, r.screenH));

    if (!EnsureBloomTargets(r.dev, screenW, screenH)) return; // graceful degrade

    ctx->OMSetDepthStencilState(r.dssNoDepth, 0);
    ctx->RSSetState(r.rsNoCull);

    // ---- 1) render the glow sources into bloom[0] (half res, FP16) --------
    const bool wantMist  = (openVisual > 0.005f) || (st.collapseT > 0.005f);
    const bool wantSlash = (st.slashVProg > 0.001f) || (st.slashHProg > 0.001f) ||
                           (st.chargeGlow > 0.001f) || (st.collapseT > 0.35f);

    if (wantMist || wantSlash) {
        BloomMip& m0 = g_bloom[0];
        const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        ctx->OMSetRenderTargets(1, &m0.rtv, nullptr);
        SetViewportSize(ctx, m0.w, m0.h);
        ctx->ClearRenderTargetView(m0.rtv, clear);

        // t0 must not stay bound while we render into bloom[0].
        SetSlot0(ctx, nullptr);

        ctx->OMSetBlendState(r.blendAdd, nullptr, 0xFFFFFFFF);
        ctx->IASetInputLayout(g_il);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(g_vsWorld, nullptr, 0);

        PassSetup ps;
        ps.hdrMode      = 1.0f;  // linear HDR branch of the world shaders
        ps.passParamA   = 0.0f;
        ps.passParamB   = 0.0f;
        ps.bloomTexelX  = 1.0f / static_cast<float>(screenW);
        ps.bloomTexelY  = 1.0f / static_cast<float>(screenH);
        ps.srgbOverride = 0.0f;  // the FP16 target already holds linear light
        FillCB(r, st, viewProj, invViewProj, camPos, openRaw, openVisual, ps);

        if (wantMist) {
            ctx->PSSetShader(g_psMist, nullptr, 0);
            UploadAndDraw(ctx, quad);
        }
        if (wantSlash) {
            ctx->PSSetShader(g_psSlash, nullptr, 0);
            UploadAndDraw(ctx, quad);
        }
    }

    // ---- 2) down-sample chain (bloom[0] -> [1] -> [2] -> [3]) -------------
    // The first step applies the bright-pass knee, the rest are plain boxes.
    for (int i = 0; i < kBloomLevels - 1; ++i) {
        const BloomMip& src = g_bloom[i];
        BloomMip&       dst = g_bloom[i + 1];
        ctx->OMSetRenderTargets(1, &dst.rtv, nullptr);
        SetViewportSize(ctx, dst.w, dst.h);
        SetSlot0(ctx, src.srv);

        PassSetup ps;
        ps.hdrMode      = 0.0f;
        ps.passParamA   = (i == 0) ? kBloomThreshold : 0.0f;
        ps.passParamB   = 0.0f;
        ps.bloomTexelX  = 1.0f / static_cast<float>(src.w);
        ps.bloomTexelY  = 1.0f / static_cast<float>(src.h);
        ps.srgbOverride = 0.0f;
        FillCB(r, st, viewProj, invViewProj, camPos, openRaw, openVisual, ps);

        ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF); // overwrite
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(g_vsFull, nullptr, 0);
        ctx->PSSetShader(g_psBloomDown, nullptr, 0);
        ctx->Draw(3, 0);
    }

    // ---- 3) up-sample chain (bloom[3] -> [2] -> [1] -> [0]) ---------------
    // The last step overwrites bloom[0] so it holds the pure, smooth glow
    // instead of re-adding the hard core that was drawn in step 1.
    for (int i = kBloomLevels - 1; i > 0; --i) {
        const BloomMip& src = g_bloom[i];
        BloomMip&       dst = g_bloom[i - 1];
        ctx->OMSetRenderTargets(1, &dst.rtv, nullptr);
        SetViewportSize(ctx, dst.w, dst.h);
        SetSlot0(ctx, src.srv);

        PassSetup ps;
        ps.hdrMode      = 0.0f;
        ps.passParamA   = 0.0f;
        ps.passParamB   = kBloomRadius;
        ps.bloomTexelX  = 1.0f / static_cast<float>(src.w);
        ps.bloomTexelY  = 1.0f / static_cast<float>(src.h);
        ps.srgbOverride = 0.0f;
        FillCB(r, st, viewProj, invViewProj, camPos, openRaw, openVisual, ps);

        ctx->OMSetBlendState((i == 1) ? nullptr : r.blendAdd, nullptr, 0xFFFFFFFF);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(g_vsFull, nullptr, 0);
        ctx->PSSetShader(g_psBloomUp, nullptr, 0);
        ctx->Draw(3, 0);
    }

    // ---- 4) composite the glow back onto the main frame ------------------
    {
        ctx->OMSetRenderTargets(1, &r.rtv, nullptr);
        SetViewport(r);
        SetSlot0(ctx, g_bloom[0].srv);

        PassSetup ps;
        ps.hdrMode      = 0.0f;
        ps.passParamA   = kBloomGain;
        ps.passParamB   = 0.0f;
        ps.bloomTexelX  = 1.0f / static_cast<float>(g_bloom[0].w);
        ps.bloomTexelY  = 1.0f / static_cast<float>(g_bloom[0].h);
        ps.srgbOverride = -1.0f; // follow r.rtvIsSrgb when writing backbuffer
        FillCB(r, st, viewProj, invViewProj, camPos, openRaw, openVisual, ps);

        ctx->OMSetBlendState(r.blendAdd, nullptr, 0xFFFFFFFF);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(g_vsFull, nullptr, 0);
        ctx->PSSetShader(g_psBloomComposite, nullptr, 0);
        ctx->Draw(3, 0);
    }
}

} // namespace

// ============================================================================
// Public API
// ============================================================================
bool Init(ID3D11Device* dev, YamatoJceVfx::FnD3DCompile fnCompile) {
    if (g_ready) return true;
    if (!dev || !fnCompile) return false;

    auto compile = [&](const char* src, const char* entry, const char* target, ID3DBlob** out) -> bool {
        ID3DBlob* bc  = nullptr;
        ID3DBlob* err = nullptr;
        const HRESULT hr = fnCompile(src, std::strlen(src), nullptr, nullptr, nullptr, entry, target, 0, 0, &bc, &err);
        if (err) {
            if (err->GetBufferSize() > 1) {
                LogMsg("[PortalVfx] %s compile diagnostics:\n%s", entry,
                       static_cast<const char*>(err->GetBufferPointer()));
            }
            err->Release();
        }
        if (FAILED(hr) || !bc) {
            LogMsg("[PortalVfx] %s (%s) compile failed hr=0x%08lX", entry, target,
                   static_cast<unsigned long>(hr));
            return false;
        }
        *out = bc;
        return true;
    };

    ID3DBlob* bVsWorld = nullptr;
    ID3DBlob* bVsFull  = nullptr;
    ID3DBlob* bPoint   = nullptr;
    ID3DBlob* bVoid    = nullptr;
    ID3DBlob* bMist    = nullptr;
    ID3DBlob* bSlash   = nullptr;
    ID3DBlob* bDown    = nullptr;
    ID3DBlob* bUp      = nullptr;
    ID3DBlob* bComp    = nullptr;
    ID3DBlob* bOver    = nullptr;

    const bool ok = compile(kPortalWorldHlsl,   "VS_World",          "vs_5_0", &bVsWorld) &&
                    compile(kPortalOverlayHlsl, "VS_Fullscreen",     "vs_5_0", &bVsFull)  &&
                    compile(kPortalWorldHlsl,   "PS_PortalPointLight","ps_5_0", &bPoint)  &&
                    compile(kPortalWorldHlsl,   "PS_VoidAndRefract", "ps_5_0", &bVoid)   &&
                    compile(kPortalWorldHlsl,   "PS_MistAndRim",     "ps_5_0", &bMist)   &&
                    compile(kPortalWorldHlsl,   "PS_CrossSlash",     "ps_5_0", &bSlash)  &&
                    compile(kPortalBloomHlsl,   "PS_BloomDown",      "ps_5_0", &bDown)   &&
                    compile(kPortalBloomHlsl,   "PS_BloomUp",        "ps_5_0", &bUp)     &&
                    compile(kPortalBloomHlsl,   "PS_BloomComposite", "ps_5_0", &bComp)   &&
                    compile(kPortalOverlayHlsl, "PS_Overlay",        "ps_5_0", &bOver);
    if (!ok) {
        SafeRelease(bVsWorld); SafeRelease(bVsFull); SafeRelease(bPoint); SafeRelease(bVoid);
        SafeRelease(bMist);    SafeRelease(bSlash); SafeRelease(bDown);  SafeRelease(bUp);
        SafeRelease(bComp);    SafeRelease(bOver);
        return false;
    }

    HRESULT hr = dev->CreateVertexShader(bVsWorld->GetBufferPointer(), bVsWorld->GetBufferSize(), nullptr, &g_vsWorld);
    if (SUCCEEDED(hr)) hr = dev->CreateVertexShader(bVsFull->GetBufferPointer(), bVsFull->GetBufferSize(), nullptr, &g_vsFull);
    if (SUCCEEDED(hr)) hr = dev->CreatePixelShader(bPoint->GetBufferPointer(), bPoint->GetBufferSize(), nullptr, &g_psPointLight);
    if (SUCCEEDED(hr)) hr = dev->CreatePixelShader(bVoid->GetBufferPointer(), bVoid->GetBufferSize(), nullptr, &g_psVoid);
    if (SUCCEEDED(hr)) hr = dev->CreatePixelShader(bMist->GetBufferPointer(), bMist->GetBufferSize(), nullptr, &g_psMist);
    if (SUCCEEDED(hr)) hr = dev->CreatePixelShader(bSlash->GetBufferPointer(), bSlash->GetBufferSize(), nullptr, &g_psSlash);
    if (SUCCEEDED(hr)) hr = dev->CreatePixelShader(bDown->GetBufferPointer(), bDown->GetBufferSize(), nullptr, &g_psBloomDown);
    if (SUCCEEDED(hr)) hr = dev->CreatePixelShader(bUp->GetBufferPointer(), bUp->GetBufferSize(), nullptr, &g_psBloomUp);
    if (SUCCEEDED(hr)) hr = dev->CreatePixelShader(bComp->GetBufferPointer(), bComp->GetBufferSize(), nullptr, &g_psBloomComposite);
    if (SUCCEEDED(hr)) hr = dev->CreatePixelShader(bOver->GetBufferPointer(), bOver->GetBufferSize(), nullptr, &g_psOverlay);

    if (SUCCEEDED(hr)) {
        auto elem = [](const char* sem, UINT idx, DXGI_FORMAT fmt, UINT off) {
            D3D11_INPUT_ELEMENT_DESC d{};
            d.SemanticName      = sem;
            d.SemanticIndex     = idx;
            d.Format            = fmt;
            d.AlignedByteOffset = off;
            d.InputSlotClass    = D3D11_INPUT_PER_VERTEX_DATA;
            return d;
        };
        const D3D11_INPUT_ELEMENT_DESC ie[3] = {
            elem("POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0),
            elem("TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 12),
            elem("TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 20)};
        hr = dev->CreateInputLayout(ie, 3, bVsWorld->GetBufferPointer(), bVsWorld->GetBufferSize(), &g_il);
    }

    SafeRelease(bVsWorld); SafeRelease(bVsFull); SafeRelease(bPoint); SafeRelease(bVoid);
    SafeRelease(bMist);    SafeRelease(bSlash); SafeRelease(bDown);  SafeRelease(bUp);
    SafeRelease(bComp);    SafeRelease(bOver);

    if (SUCCEEDED(hr)) {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth      = sizeof(PortalCB);
        d.Usage          = D3D11_USAGE_DYNAMIC;
        d.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        hr = dev->CreateBuffer(&d, nullptr, &g_cb);
    }

    if (SUCCEEDED(hr)) {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth      = sizeof(PortalVertex) * kMaxVerts;
        d.Usage          = D3D11_USAGE_DYNAMIC;
        d.BindFlags      = D3D11_BIND_VERTEX_BUFFER;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        hr = dev->CreateBuffer(&d, nullptr, &g_vb);
    }

    if (SUCCEEDED(hr)) {
        static const uint8_t kBlack[4] = {0, 0, 0, 0};
        D3D11_TEXTURE2D_DESC td{};
        td.Width            = 1;
        td.Height           = 1;
        td.MipLevels        = 1;
        td.ArraySize        = 1;
        td.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage            = D3D11_USAGE_DEFAULT;
        td.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd{};
        sd.pSysMem     = kBlack;
        sd.SysMemPitch = 4;
        hr = dev->CreateTexture2D(&td, &sd, &g_fallbackTex);
        if (SUCCEEDED(hr)) {
            D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
            vd.Format                    = DXGI_FORMAT_R8G8B8A8_UNORM;
            vd.ViewDimension             = D3D11_SRV_DIMENSION_TEXTURE2D;
            vd.Texture2D.MipLevels       = 1;
            vd.Texture2D.MostDetailedMip = 0;
            hr = dev->CreateShaderResourceView(g_fallbackTex, &vd, &g_fallbackSRV);
        }
    }

    if (FAILED(hr) || !g_fallbackSRV) {
        Shutdown();
        return false;
    }
    g_ready = true;
    return true;
}

void Shutdown() {
    SafeRelease(g_vsWorld);
    SafeRelease(g_vsFull);
    SafeRelease(g_psPointLight);
    SafeRelease(g_psVoid);
    SafeRelease(g_psMist);
    SafeRelease(g_psSlash);
    SafeRelease(g_psBloomDown);
    SafeRelease(g_psBloomUp);
    SafeRelease(g_psBloomComposite);
    SafeRelease(g_psOverlay);
    SafeRelease(g_il);
    SafeRelease(g_cb);
    SafeRelease(g_vb);
    SafeRelease(g_fallbackSRV);
    SafeRelease(g_fallbackTex);
    ReleaseBloomTargets();
    g_ready = false;
}

void RenderWorld(const YamatoJceVfx::SharedResources& r, const PortalRenderState& st,
                 const float viewProj[16], const float camPos[3],
                 const float camRight[3], const float camUp[3]) {
    (void)camRight;
    (void)camUp;
    if (!g_ready || !r.ctx || !r.rtv || !st.active) return;
    if (!r.blendAlpha || !r.blendAdd || !r.dss3DReadOnly || !r.dssNoDepth || !r.rsNoCull) return;

    ID3D11DeviceContext* ctx = r.ctx;

    const float scale     = st.portalScale > 0.0f ? st.portalScale : 1.0f;
    const float openRaw   = st.openT;
    const float openVisual = ComputeOpenVisual(st);

    float invViewProj[16] = {};
    InvertMatrix4x4(viewProj, invViewProj);

    // t0..t5 are fixed for the whole frame: sceneCopy, sceneDepth, smoke,
    // magicFog, fractal, glint (missing ones fall back to the black texture).
    BindTextureSlots(r);

    std::vector<PortalVertex> quad;
    BuildPortalQuad(quad, st, scale);

    // ---- Pass 1: portal point light (fullscreen, additive) --------------
    const bool hasEnergy = (openVisual > 0.005f) || (st.chargeGlow > 0.005f) ||
                           (st.collapseT > 0.005f);
    if (r.hasSceneDepth && r.sceneDepthSRV && hasEnergy) {
        ctx->OMSetRenderTargets(1, &r.rtv, nullptr);
        SetViewport(r);
        ctx->RSSetState(r.rsNoCull);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetVertexBuffers(0, 0, nullptr, nullptr, nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(g_vsFull, nullptr, 0);
        ctx->OMSetDepthStencilState(r.dssNoDepth, 0);
        ctx->OMSetBlendState(r.blendAdd, nullptr, 0xFFFFFFFF);

        PassSetup ps;
        ps.hdrMode      = 0.0f;
        ps.passParamA   = 0.0f;
        ps.passParamB   = 0.0f;
        ps.bloomTexelX  = 1.0f / std::max(1.0f, r.screenW);
        ps.bloomTexelY  = 1.0f / std::max(1.0f, r.screenH);
        FillCB(r, st, viewProj, invViewProj, camPos, openRaw, openVisual, ps);

        ctx->PSSetShader(g_psPointLight, nullptr, 0);
        ctx->Draw(3, 0);
    }

    // ---- Pass 2..4: the world space portal face --------------------------
    const bool faceVisible = (openVisual > 0.005f) || (st.collapseT > 0.005f);
    const bool slashVisible = (st.slashVProg > 0.001f) || (st.slashHProg > 0.001f) ||
                              (st.chargeGlow > 0.001f) || (st.collapseT > 0.35f);

    if (faceVisible || slashVisible) {
        ctx->OMSetRenderTargets(1, &r.rtv, r.activeDSV);
        SetViewport(r);
        ctx->RSSetState(r.rsNoCull);
        ctx->IASetInputLayout(g_il);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(g_vsWorld, nullptr, 0);
        ctx->OMSetDepthStencilState(r.dss3DReadOnly, 0);

        if (faceVisible) {
            PassSetup ps;
            ps.hdrMode      = 0.0f;
            ps.passParamA   = 0.0f;
            ps.passParamB   = 0.0f;
            ps.bloomTexelX  = 1.0f / std::max(1.0f, r.screenW);
            ps.bloomTexelY  = 1.0f / std::max(1.0f, r.screenH);
            FillCB(r, st, viewProj, invViewProj, camPos, openRaw, openVisual, ps);

            // Pass 2: void + refraction (alpha blended)
            ctx->OMSetBlendState(r.blendAlpha, nullptr, 0xFFFFFFFF);
            ctx->PSSetShader(g_psVoid, nullptr, 0);
            UploadAndDraw(ctx, quad);

            // Pass 3: rolling mist + hot rim (additive)
            ctx->OMSetBlendState(r.blendAdd, nullptr, 0xFFFFFFFF);
            ctx->PSSetShader(g_psMist, nullptr, 0);
            UploadAndDraw(ctx, quad);
        }

        if (slashVisible) {
            PassSetup ps;
            ps.hdrMode      = 0.0f;
            ps.passParamA   = 0.0f;
            ps.passParamB   = 0.0f;
            ps.bloomTexelX  = 1.0f / std::max(1.0f, r.screenW);
            ps.bloomTexelY  = 1.0f / std::max(1.0f, r.screenH);
            FillCB(r, st, viewProj, invViewProj, camPos, openRaw, openVisual, ps);

            // Pass 4: cross slash (additive)
            ctx->OMSetBlendState(r.blendAdd, nullptr, 0xFFFFFFFF);
            ctx->PSSetShader(g_psSlash, nullptr, 0);
            UploadAndDraw(ctx, quad);
        }
    }

    // ---- Pass 5: FP16 fog glow bloom pyramid + composite ------------------
    if (faceVisible || slashVisible) {
        RenderBloomChain(r, st, viewProj, invViewProj, camPos, quad, openRaw, openVisual);
    }

    // ---- clean up: drop the temporary SRVs and restore the frame state ---
    ID3D11ShaderResourceView* nullSrvs[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
    ctx->PSSetShaderResources(0, 6, nullSrvs);
    ctx->OMSetRenderTargets(1, &r.rtv, r.activeDSV);
    SetViewport(r);
}

void RenderScreenOverlay(const YamatoJceVfx::SharedResources& r, const PortalRenderState& st) {
    if (!g_ready || !r.ctx || !r.rtv || !st.active) return;
    if (!r.blendAlpha || !r.dssNoDepth) return;
    if (st.warpAlpha <= 0.001f && !(st.phase == kPhaseHold3s && st.holdProgress > 0.001f)) return;

    static const float kIdentity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    static const float kZero[3] = {0.0f, 0.0f, 0.0f};

    ID3D11DeviceContext* ctx = r.ctx;
    ctx->OMSetRenderTargets(1, &r.rtv, nullptr);
    SetViewport(r);
    ctx->RSSetState(r.rsNoCull);
    BindTextureSlots(r);

    PassSetup ps;
    ps.hdrMode      = 0.0f;
    ps.passParamA   = (st.phase == kPhaseHold3s) ? 1.0f : 0.0f;  // PS_Overlay hold mode
    ps.passParamB   = 0.0f;
    ps.bloomTexelX  = 1.0f / std::max(1.0f, r.screenW);
    ps.bloomTexelY  = 1.0f / std::max(1.0f, r.screenH);
    FillCB(r, st, kIdentity, kIdentity, kZero, st.openT, st.openT, ps);

    ctx->IASetInputLayout(nullptr);
    ctx->IASetVertexBuffers(0, 0, nullptr, nullptr, nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(g_vsFull, nullptr, 0);
    ctx->PSSetShader(g_psOverlay, nullptr, 0);
    ctx->OMSetDepthStencilState(r.dssNoDepth, 0);
    ctx->OMSetBlendState(r.blendAlpha, nullptr, 0xFFFFFFFF);
    ctx->Draw(3, 0);

    ID3D11ShaderResourceView* nullSrvs[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
    ctx->PSSetShaderResources(0, 6, nullSrvs);
}

} // namespace YamatoPortalVfx
