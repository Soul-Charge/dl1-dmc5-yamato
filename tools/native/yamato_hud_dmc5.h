#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace YamatoHudDmc5 {

using FnD3DCompile = HRESULT (WINAPI*)(
    LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*,
    LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

struct UiColor {
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;

    UiColor WithAlpha(float alpha) const { return {r, g, b, alpha}; }
    UiColor MulAlpha(float factor) const { return {r, g, b, a * factor}; }

    static UiColor FromHex(uint32_t rgb, float alpha = 1.0f) {
        return {
            float((rgb >> 16) & 0xFFu) / 255.0f,
            float((rgb >> 8)  & 0xFFu) / 255.0f,
            float((rgb >> 0)  & 0xFFu) / 255.0f,
            alpha
        };
    }
};

enum class UiBlend : uint8_t {
    Alpha          = 0, // Straight alpha: SRC_ALPHA, INV_SRC_ALPHA
    Premul         = 1, // Premultiplied alpha: ONE, INV_SRC_ALPHA
    Additive       = 2, // Straight additive: ONE, ONE (shader multiplies rgb*a)
    PremulAdditive = 3  // Premultiplied additive: ONE, ONE
};

struct YfxTextureTable {
    ID3D11ShaderResourceView* const* srvs    = nullptr;
    const uint32_t*                  widths  = nullptr;
    const uint32_t*                  heights = nullptr;
    int                              count   = 0;

    ID3D11ShaderResourceView* Get(int slot) const {
        return (srvs && slot >= 0 && slot < count) ? srvs[slot] : nullptr;
    }
    uint32_t Width(int slot) const {
        return (widths && slot >= 0 && slot < count) ? widths[slot] : 0;
    }
    uint32_t Height(int slot) const {
        return (heights && slot >= 0 && slot < count) ? heights[slot] : 0;
    }
};

// YFX1 UI texture slot indices (slots 0..13 are existing VFX; 14..21 are DMC5 original UI assets).
// Verified against research/20261206-dmc5-dt-orb-ui-assets.md (YFX1 v1, slots 0..21) plus the
// Phase-4 JCE tail (slots 22..24: water_caustics / magic_circle / glass_debris_nrm) which is
// addressed by the VFX_JCE_* constants in yamato_renderer.cpp, not by this UI enum.
// The Blue Orb is APPENDED at slot 25 so slots 0..24 never shift: an older 25-slot .bin has
// no slot 25, so YfxTextureTable::Get(25) returns nullptr and callers keep their procedural
// fallback (it can never resolve to slot 22 water_caustics and mispaint it as a blue orb).
enum YfxUiSlot : int {
    YFX_UI_RED_ORB         = 14, // 128x128 Premul RGBA (ui_2020_06_IAM pat[68])
    YFX_UI_PURPLE_ORB      = 15, // 128x128 Premul RGBA (ui_2020_06_IAM pat[70])
    YFX_UI_DT_FRAME_ATOS   = 16, // 256x256 Linear RGBA (DT_GaugeOut_ATOS 1:1 center crop)
    YFX_UI_DT_FRAME_NRMR   = 17, // 128x128 Linear RGBA (DT_GaugeOut_NRMR 1:1 center crop)
    YFX_UI_DT_FILL_MASK    = 18, // 256x256 Premul RGBA (DT_Gauge_ALP 1:1 center crop)
    YFX_UI_DT_PLASMA_NOISE = 19, // 128x128 Tileable RGBA (DTNoise_IAM wrap sampler)
    YFX_UI_DT_EDGE_WISPS   = 20, // 256x256 Linear RGBA (DT_ATOS rail glow & scrolling wisps)
    YFX_UI_DT_RUNE_GLOW    = 21, // 128x128 Premul RGBA (ui0007_IAM pat[4] t_glow)
    // Blue Orb GUI icon: DMC5 ui_2020_06_IAM pat[72] = tile4 (x=[0..128), y=[128..256)).
    // Slot 25 is the appended tail slot (slots 22..24 stay the legacy JCE textures); an older
    // 25-slot .bin simply has no slot 25, so YfxTextureTable::Get(25) returns nullptr and
    // callers keep their procedural fallback.
    YFX_UI_BLUE_ORB           = 25, // 128x128 Premul RGBA (ui_2020_06_IAM pat[72] tile4)
    // Authentic DMC5 Stylish Rank UI atlases (appended at 26..28; zero shift to slots 0..25):
    YFX_UI_STYLE_WORDS        = 26, // 1024x1024 Premul RGBA (ui1014_IAM wordmark titles)
    YFX_UI_STYLE_EMBLEM_FRAME = 27, // 1024x512 Premul RGBA (4x2 SRT3_{D..SSS} metallic bevel frame)
    YFX_UI_STYLE_EMBLEM_FILL  = 28, // 1024x512 Premul RGBA (4x2 SRT3_{D..SSS} liquid-flame inner fill)
    YFX_TOTAL_TEX_COUNT       = 29  // highest defined UI slot index + 1 (slots 0..28)
};

// Formatting & string conversion utilities
std::wstring Utf8ToWide(const char* utf8);
std::wstring FormatCommaInt64(int64_t val);
std::wstring FormatSignedCommaInt64(int64_t delta);

// =========================================================================
// Shared DX11 2D UI + Dynamic On-Demand CJK/English Glyph Atlas Renderer
// =========================================================================
class Ui2DRenderer {
public:
    bool Init(ID3D11Device* dev, ID3D11DeviceContext* ctx, FnD3DCompile fnCompile);
    void Shutdown();
    bool IsReady() const { return ready_; }
    bool IsDtShaderReady() const { return vsDt_ && psDtFill_ && psDtFrame_ && psDtWisps_ && cbDt_ && sampWrap_; }
    bool HasQueuedDraws() const { return !batches_.empty(); }
    size_t GetCachedGlyphCount() const { return glyphCache_.size(); }

    void BeginFrame(float screenW, float screenH, bool rtvIsSrgb);
    void Flush();

    // Queue an authentic DMC5 Vergil DT shader quad in strict painter's order (kind: 0=Fill, 1=Frame, 2=EdgeWisps)
    void DrawDtShaderQuad(int dtPassKind,
                          ID3D11ShaderResourceView* srv0,
                          ID3D11ShaderResourceView* srv1,
                          float cx, float cy, float halfW, float halfH,
                          float fill, float timeSec,
                          float isFirst, float isLast, float isStepRight, float isFull,
                          float flashOrIntensity, float masterAlpha, float isGhost);

    // Vector primitives
    void DrawTri(float x0, float y0, float x1, float y1, float x2, float y2, const UiColor& col);
    void DrawRect(float x, float y, float w, float h, const UiColor& col);
    void DrawRectGradientV(float x, float y, float w, float h, const UiColor& topCol, const UiColor& botCol);
    void DrawRectGradientH(float x, float y, float w, float h, const UiColor& leftCol, const UiColor& rightCol);
    void DrawSkewQuad(float x, float y, float w, float h, float skewX, const UiColor& col);
    void DrawRectOutline(float x, float y, float w, float h, float thickness, const UiColor& col);
    void DrawLine(float x0, float y0, float x1, float y1, float thickness, const UiColor& col);
    void DrawAngularPanel(float x, float y, float w, float h, float cutPx,
                          const UiColor& fillTop, const UiColor& fillBot,
                          const UiColor& borderCol, const UiColor& accentCol);
    void DrawSelectionArrow(float x, float y, float size, const UiColor& col);
    void DrawCursorPointer(float x, float y, float scale);

    // Textured quads (supports Premultiplied RGBA DMC5 assets, straight alpha, and additive glow)
    void DrawSprite(ID3D11ShaderResourceView* srv,
                    float x, float y, float w, float h,
                    float u0, float v0, float u1, float v1,
                    const UiColor& tint, UiBlend blend, bool texIsPremul = true);
    void DrawSpriteSkew(ID3D11ShaderResourceView* srv,
                        float x, float y, float w, float h, float skewX,
                        float u0, float v0, float u1, float v1,
                        const UiColor& tint, UiBlend blend, bool texIsPremul = true);

    // Crisp CJK + English Typography (zero missing glyphs including '阎', tabular digit support)
    float MeasureTextW(const wchar_t* text, float pxH, bool bold = false, bool tabularDigits = false);
    float MeasureTextUtf8(const char* utf8, float pxH, bool bold = false, bool tabularDigits = false);

    void DrawTextW(float x, float y, float pxH, const wchar_t* text, const UiColor& col,
                   bool bold = false, bool tabularDigits = false);
    void DrawTextShadowW(float x, float y, float pxH, const wchar_t* text, const UiColor& col,
                         bool bold = false, bool tabularDigits = false, float shadowAlpha = 0.85f);
    void DrawTextOutlinedW(float x, float y, float pxH, const wchar_t* text,
                           const UiColor& col, const UiColor& outlineCol,
                           bool bold = false, bool tabularDigits = false);
    void DrawTextUtf8(float x, float y, float pxH, const char* utf8, const UiColor& col,
                      bool bold = false, bool tabularDigits = false);
    void DrawTextShadowUtf8(float x, float y, float pxH, const char* utf8, const UiColor& col,
                            bool bold = false, bool tabularDigits = false, float shadowAlpha = 0.85f);
    void DrawTextRightShadowW(float xRight, float y, float pxH, const wchar_t* text, const UiColor& col,
                              bool bold = false, bool tabularDigits = false, float shadowAlpha = 0.85f);
    void DrawTextCenterShadowW(float cx, float y, float pxH, const wchar_t* text, const UiColor& col,
                               bool bold = false, bool tabularDigits = false, float shadowAlpha = 0.85f);

private:
    struct Vertex {
        float x, y;
        float u, v;
        float r, g, b, a;
    };

    struct Batch {
        bool                      isDtCmd = false;
        int                       mode  = 0; // Quad: 0..5; DT: 0=Fill, 1=Frame, 2=EdgeWisps
        UiBlend                   blend = UiBlend::Alpha;
        ID3D11ShaderResourceView* srv   = nullptr;
        ID3D11ShaderResourceView* srv1  = nullptr;
        uint32_t                  start = 0; // Quad: vertex start; DT: index into dtCmds_
        uint32_t                  count = 0;
    };

    struct DtDrawCmd {
        float cx, cy, halfW, halfH;
        float fill, timeSec;
        float isFirst, isLast, isStepRight, isFull;
        float flashOrIntensity, masterAlpha, isGhost;
    };

    struct GlyphEntry {
        float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
        float w = 0, h = 0;
        float offX = 0, offY = 0;
        float advance = 0;
        bool  valid = false;
    };

    struct FontBucket {
        int   pxH         = 24;
        HFONT asciiFont   = nullptr;
        HFONT cjkFont     = nullptr;
        int   asciiAscent = 0;
        int   cjkAscent   = 0;
        int   commonAscent = 0;
        int   lineHeight  = 24;
        float tabularDigitAdv = 12.0f;
    };

    static constexpr int   kNumSizeBuckets = 3; // 22px, 32px, 44px
    static constexpr int   kNumFontSlots   = kNumSizeBuckets * 2; // regular + bold
    static constexpr int   kAtlasW         = 1024;
    static constexpr int   kAtlasH         = 2048;
    static constexpr int   kScratchSize    = 128;
    static constexpr size_t kMaxVerts      = 65536;

    int PickFontSlot(float pxH, bool bold, float& outScale) const;
    const GlyphEntry* RasterizeGlyphImpl(int fontSlot, wchar_t ch, uint8_t* optCpuAtlas);
    const GlyphEntry* GetOrRasterizeGlyph(int fontSlot, wchar_t ch);
    void PushQuadInternal(int mode, UiBlend blend, ID3D11ShaderResourceView* srv,
                          const Vertex& v0, const Vertex& v1, const Vertex& v2, const Vertex& v3);
    void PushTriInternal(int mode, UiBlend blend, ID3D11ShaderResourceView* srv,
                         const Vertex& v0, const Vertex& v1, const Vertex& v2);

    ID3D11Device*             dev_          = nullptr;
    ID3D11DeviceContext*      ctx_          = nullptr;
    ID3D11VertexShader*       vs_           = nullptr;
    ID3D11PixelShader*        ps_           = nullptr;
    ID3D11InputLayout*        il_           = nullptr;
    ID3D11Buffer*             vb_           = nullptr;
    ID3D11Buffer*             cb_           = nullptr;
    ID3D11VertexShader*       vsDt_         = nullptr;
    ID3D11PixelShader*        psDtFill_     = nullptr;
    ID3D11PixelShader*        psDtFrame_    = nullptr;
    ID3D11PixelShader*        psDtWisps_    = nullptr;
    ID3D11Buffer*             cbDt_         = nullptr;
    ID3D11SamplerState*       sampClamp_    = nullptr;
    ID3D11SamplerState*       sampWrap_     = nullptr;
    ID3D11BlendState*         blendAlpha_   = nullptr;
    ID3D11BlendState*         blendPremul_  = nullptr;
    ID3D11BlendState*         blendAddOne_  = nullptr;
    ID3D11RasterizerState*    rsNoCull_     = nullptr;
    ID3D11DepthStencilState*  dssNoDepth_   = nullptr;

    ID3D11Texture2D*          atlasTex_     = nullptr;
    ID3D11ShaderResourceView* atlasSRV_     = nullptr;
    int                       atlasCurX_    = 2;
    int                       atlasCurY_    = 2;
    int                       atlasShelfH_  = 0;

    HDC                       gdiDc_        = nullptr;
    HBITMAP                   gdiBmp_       = nullptr;
    HGDIOBJ                   gdiOldBmp_    = nullptr;
    uint32_t*                 gdiBits_      = nullptr;
    FontBucket                fonts_[kNumFontSlots]{};
    std::unordered_map<uint32_t, GlyphEntry> glyphCache_;

    std::vector<Vertex>       verts_;
    std::vector<Batch>        batches_;
    std::vector<DtDrawCmd>    dtCmds_;
    float                     screenW_      = 1920.0f;
    float                     screenH_      = 1080.0f;
    bool                      rtvIsSrgb_    = false;
    bool                      ready_        = false;
};

// =========================================================================
// 1. Authentic DMC5 Vergil DT Gauge Renderer (3..10 Dynamic Runes)
// =========================================================================
struct DtGaugeParams {
    int   maxRunes      = 3;     // 3..10 unlocked capacity
    float currentRunes  = 3.0f;  // 0.0..maxRunes
    float flashAlpha    = 0.0f;  // 0..1 Noto click / gain flash
    float animTimeSec   = 0.0f;  // monotonic clock for subtle glow/shimmer
    float baseX         = 60.0f;
    float baseY         = 138.0f;
    float scale         = 1.0f;  // 1.0 = 1080p native gameplay scale
    float masterAlpha   = 1.0f;
    bool  showNextGhost = false; // Upgrade UI preview: highlight the next unlockable slot (maxRunes)
};

// Computes bounding box width/height of the DT gauge for layout centering in Upgrade UI
void MeasureVergilDtGauge(int maxRunes, float scale, bool showNextGhost, float& outW, float& outH);

// Renders DMC5 Vergil DT Gauge using authentic YFX1 sprites (slots 16+) with dynamic 3..10 slots
void DrawVergilDtGauge(Ui2DRenderer& ui, const YfxTextureTable& tex, const DtGaugeParams& p);

// =========================================================================
// 2. Top-Right Transient Red/Purple Orb HUD (Safe Minimap Anchor + 5-Fold Gate)
// =========================================================================
struct OrbHudFrameInput {
    float    dtSec               = 0.016f;
    float    screenW             = 1920.0f;
    float    screenH             = 1080.0f;

    // Live progression balances & monotonic change event sequence
    int64_t  redOrbs             = 0;
    int32_t  purpleOrbs          = 0;
    uint64_t changeSeq           = 0;
    uint64_t gainSeq             = 0;
    int64_t  lastRedDelta        = 0;
    int32_t  lastPurpleDelta     = 0;
    int64_t  totalRedGained      = 0;
    int64_t  totalPurpleGained   = 0;
    bool     lastFromUpgradeUi   = false;

    // Configurable [OrbHud] INI offsets/scale
    float    offsetX             = 0.0f;
    float    offsetY             = 0.0f;
    float    scale               = 1.0f;

    // Five-fold hard gate flags (ANY failure skips draw with zero ghosting!)
    bool     isGameMenuOpen      = false;
    bool     isUpgradeUiOpen     = false;
    bool     hasValidLocalPlayer = false;
    bool     hasValidWorldCamera = false;
    bool     inCutsceneOrFreeze  = false;
};

void ResetOrbHudState();
void UpdateAndDrawOrbHud(Ui2DRenderer& ui, const YfxTextureTable& tex, const OrbHudFrameInput& in);

} // namespace YamatoHudDmc5
