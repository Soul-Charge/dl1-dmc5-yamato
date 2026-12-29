#include "yamato_style_ui.h"
#include "yamato_hud_dmc5.h"
#include <algorithm>
#include <cmath>
#include <cwchar>

namespace YamatoStyle {
namespace {
struct PixelRect {
    float x0, y0, x1, y1;
};

// Exact tight pixel bounds inside UI/GUI/ui1000/tex/ui1014_IAM.tex.11 (1024x1024),
// verified against ui1014.uvs.7 pat[0..6] and visual contact sheet inspection.
constexpr PixelRect kWordRects[8] = {
    {  0,   0,   0,   0}, // 0: unused
    {  5,  24, 233, 106}, // 1: D   - Dismal
    { 17, 131, 220, 230}, // 2: C   - Crazy
    {243,  17, 507, 107}, // 3: B   - Badass
    {244, 124, 678, 231}, // 4: A   - Apocalyptic
    {  7, 253, 292, 399}, // 5: S   - Savage!
    { 16, 430, 285, 613}, // 6: SS  - Sick Skills!!
    {327, 248, 758, 498}, // 7: SSS - Smokin' Sexy Style!!
};

// Measured vertical inner-fill bounds [vTop, vBot] per 256x256 cell inside
// YFX1 slot 28 (ui_style_emblem_fill, 1024x512 4x2 grid of SRT3_{D..SSS}).
constexpr float kFillVBounds[8][2] = {
    {0.0000f, 1.0000f}, // 0: unused
    {0.1523f, 0.7344f}, // 1: D
    {0.1875f, 0.8086f}, // 2: C
    {0.1641f, 0.7578f}, // 3: B
    {0.1562f, 0.7422f}, // 4: A
    {0.1914f, 0.8086f}, // 5: S
    {0.1914f, 0.8086f}, // 6: SS
    {0.1914f, 0.8086f}, // 7: SSS
};
} // namespace

void draw(YamatoHudDmc5::Ui2DRenderer& ui, const YamatoHudDmc5::YfxTextureTable& yfx,
          const View& state, float w, float h, float time) {
    using YamatoHudDmc5::UiBlend;
    using YamatoHudDmc5::UiColor;
    const int r = state.rank;
    if (r < 0 || r > 7 || state.alpha <= 0 || w <= 0 || h <= 0) return;

    static constexpr const wchar_t* letters[] = {L"", L"D", L"C", L"B", L"A", L"S", L"SS", L"SSS"};
    static constexpr const wchar_t* names[] = {
        L"STYLE", L"DISMAL", L"CRAZY", L"BADASS", L"APOCALYPTIC", L"SAVAGE",
        L"SICK SKILLS", L"SMOKIN' SEXY STYLE!!"
    };
    static constexpr uint32_t colors[] = {
        0x9BB8CA, 0x88B9ED, 0x40EAFF, 0x69B4FF, 0x5CE1FF, 0xFFD258, 0xFF9438, 0xFF4738
    };

    const float s = h / 1080.f;
    const float x = w - 172.f * s;
    const float y = h * .335f;
    const float a = std::max(0.f, std::min(1.f, state.alpha));
    const float flash = std::max(0.f, std::min(1.f, state.flash));
    const float fill = std::max(0.f, std::min(1.f, state.fill));

    const auto accent = UiColor::FromHex(colors[r], a);
    const auto white = UiColor::FromHex(0xF6FCFF, a);
    const auto dark = UiColor::FromHex(0x071221, .78f * a);
    const auto clear = dark.WithAlpha(0);

    ID3D11ShaderResourceView* srvWords = yfx.Get(YamatoHudDmc5::YFX_UI_STYLE_WORDS);
    ID3D11ShaderResourceView* srvFrame = yfx.Get(YamatoHudDmc5::YFX_UI_STYLE_EMBLEM_FRAME);
    ID3D11ShaderResourceView* srvFill  = yfx.Get(YamatoHudDmc5::YFX_UI_STYLE_EMBLEM_FILL);
    const bool useDmc5Tex = (r >= 1 && r <= 7 && srvWords && srvFrame && srvFill);

    if (useDmc5Tex) {
        // Subtle translucent backdrop plate behind emblem + wordmark for bright daytime readability
        ui.DrawRectGradientH(x - 168.f * s, y - 40.f * s, 156.f * s, 128.f * s, clear, dark.MulAlpha(0.68f));
        ui.DrawRectGradientH(x - 12.f * s,  y - 40.f * s, 160.f * s, 128.f * s, dark.MulAlpha(0.68f), clear);

        const int cellIdx = r - 1;
        const float cu0 = float(cellIdx % 4) * 0.25f;
        const float cv0 = float(cellIdx / 4) * 0.50f;
        const float cu1 = cu0 + 0.25f;
        const float cv1 = cv0 + 0.50f;

        // Elastic promotion punch scale (decays cleanly over 0.36s flash window)
        const float popScale = 1.0f + 0.24f * flash * flash;
        const float baseSize = ((r == 7) ? 196.f : (r == 6 ? 186.f : 176.f)) * s * popScale;
        const float emX = x - baseSize * 0.5f;
        const float emY = y - baseSize * 0.72f;

        // Subtle pulsing energy bloom behind S/SS/SSS
        if (r >= 5) {
            const float pulse = 0.16f + 0.10f * std::sin(time * (r == 7 ? 7.5f : 5.0f));
            const float glowSize = baseSize * (1.06f + 0.03f * std::sin(time * 5.0f));
            ui.DrawSprite(srvFill, x - glowSize * 0.5f, emY + (baseSize - glowSize) * 0.5f,
                          glowSize, glowSize, cu0, cv0, cu1, cv1,
                          accent.WithAlpha(pulse * a), UiBlend::PremulAdditive, true);
        }

        // Layer 1: Sculpted 3D metallic bevel frame + dark glass backing
        ui.DrawSprite(srvFrame, emX, emY, baseSize, baseSize, cu0, cv0, cu1, cv1,
                      UiColor{1.f, 1.f, 1.f, a}, UiBlend::Premul, true);

        // Layer 2: Authentic vertical liquid-flame fill clipped strictly to inner glyph bounds
        const float vTopRel = kFillVBounds[r][0];
        const float vBotRel = kFillVBounds[r][1];
        const float vShowRel = vBotRel - (vBotRel - vTopRel) * fill;
        if (fill > 0.005f) {
            const float subY0 = emY + baseSize * vShowRel;
            const float subH  = baseSize * (vBotRel - vShowRel);
            const float subV0 = cv0 + 0.50f * vShowRel;
            const float subV1 = cv0 + 0.50f * vBotRel;
            ui.DrawSprite(srvFill, emX, subY0, baseSize, subH, cu0, subV0, cu1, subV1,
                          UiColor{1.f, 1.f, 1.f, a}, UiBlend::Premul, true);
        }

        // Layer 3: Crisp promotion impact burst flash (PremulAdditive)
        if (flash > 0.01f) {
            ui.DrawSprite(srvFrame, emX, emY, baseSize, baseSize, cu0, cv0, cu1, cv1,
                          UiColor{1.f, 0.98f, 0.92f, flash * 0.90f * a}, UiBlend::PremulAdditive, true);
            ui.DrawSprite(srvFill, emX, emY, baseSize, baseSize, cu0, cv0, cu1, cv1,
                          UiColor{1.f, 1.f, 1.f, flash * 0.65f * a}, UiBlend::PremulAdditive, true);
        }

        // Wordmark art title from ui1014_IAM (Slot 26), preserving native aspect ratio
        const PixelRect& wr = kWordRects[r];
        const float rawW = wr.x1 - wr.x0;
        const float rawH = wr.y1 - wr.y0;
        const float maxWordW = ((r == 7) ? 215.f : (r == 4 ? 226.f : 184.f)) * s;
        const float maxWordH = ((r >= 5) ? ((r == 7) ? 94.f : 76.f) : 44.f) * s;
        const float wScale = std::min(maxWordW / rawW, maxWordH / rawH) * (1.0f + 0.12f * flash * flash);
        const float dw = rawW * wScale;
        const float dh = rawH * wScale;
        const float wx = x - dw * 0.5f;
        const float wy = y - 10.f * s + (r >= 5 ? -4.f * s : 2.f * s);
        const float wu0 = wr.x0 / 1024.f;
        const float wv0 = wr.y0 / 1024.f;
        const float wu1 = wr.x1 / 1024.f;
        const float wv1 = wr.y1 / 1024.f;

        ui.DrawSprite(srvWords, wx, wy, dw, dh, wu0, wv0, wu1, wv1,
                      UiColor{1.f, 1.f, 1.f, a}, UiBlend::Premul, true);
        if (flash > 0.01f) {
            ui.DrawSprite(srvWords, wx, wy, dw, dh, wu0, wv0, wu1, wv1,
                          UiColor{1.f, 0.96f, 0.88f, flash * 0.72f * a}, UiBlend::PremulAdditive, true);
        }

        // Compact payout label cleanly below wordmark
        const float barY = wy + dh + 6.f * s;
        const float left = x - 96.f * s;
        const float length = 192.f * s;
        ui.DrawRect(left, barY, length, 3.5f * s, UiColor::FromHex(0x2D3C4E, 0.80f * a));
        ui.DrawRectGradientH(left, barY, length * fill, 3.5f * s, accent.MulAlpha(.65f), accent);
        ui.DrawLine(left + length * fill - 1.5f * s, barY + 5.f * s,
                    left + length * fill + 1.5f * s, barY - 1.5f * s, 1.8f * s, white);

        wchar_t label[40]{};
        std::swprintf(label, 40, L"RED ORBS   x%d.%02d", percent[r] / 100, percent[r] % 100);
        ui.DrawTextCenterShadowW(x, barY + 8.f * s, 16.f * s, label, accent, true, false, .82f * a);
    } else {
        // Fallback for Rank 0 build-up or legacy pre-29-slot yamato_vfx_gpu.bin
        ui.DrawRectGradientH(x - 168 * s, y - 14 * s, 156 * s, 74 * s, clear, dark);
        ui.DrawRectGradientH(x - 12 * s, y - 14 * s, 160 * s, 74 * s, dark, clear);
        if (r) {
            const float px = (r == 7 ? 82.f : 92.f) + 16 * flash * flash;
            ui.DrawTextCenterShadowW(x, y - (px + 9) * s, px * s, letters[r], accent, true, false, .85f * a);
            if (flash > 0)
                ui.DrawTextCenterShadowW(x, y - (px + 9) * s, px * s, letters[r], white.MulAlpha(flash), true, false, 0);
        }
        ui.DrawTextCenterShadowW(x, y - 8 * s, 20 * s, names[r], white, true, false, .85f * a);
        const float left = x - 110 * s, top = y + 20 * s, length = 220 * s;
        ui.DrawRect(left, top, length, 5 * s, UiColor::FromHex(0x42556A, a));
        ui.DrawRectGradientH(left, top, length * fill, 5 * s, accent.MulAlpha(.6f), accent);
        ui.DrawLine(left + length * fill - 2 * s, top + 7 * s, left + length * fill + 2 * s, top - 2 * s, 2 * s, white);
        wchar_t label[40]{};
        std::swprintf(label, 40, L"RED ORBS   x%d.%02d", percent[r] / 100, percent[r] % 100);
        ui.DrawTextCenterShadowW(x, y + 31 * s, 17 * s, label, accent, true, false, .8f * a);
    }

    // Small slivers fan out on promotion. S and above keep a few moving embers.
    for (int i = 0; i < 12; ++i) {
        const bool ambient = r >= 5 && i < 2 * (r - 4);
        if (!ambient && flash <= 0) continue;
        float t = ambient ? std::fmod(time * .72f + i * .38197f, 1.f) : 1 - flash;
        float dx = ((i % 2) ? 1.f : -1.f) * (64 + 6 * i + 30 * t);
        float dy = -(12 + 62 * t + float(i * 17 % 32));
        ui.DrawLine(x + dx * s, y + dy * s, x + (dx + 5) * s, y + (dy - 8) * s, 1.7f * s,
                    accent.MulAlpha(ambient ? .7f * std::sin(3.14159f * t) : flash));
    }
}
}
