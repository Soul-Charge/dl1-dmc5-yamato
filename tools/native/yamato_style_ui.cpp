#include "yamato_style_ui.h"
#include "yamato_hud_dmc5.h"
#include <cmath>
#include <cwchar>

namespace YamatoStyle {
void draw(YamatoHudDmc5::Ui2DRenderer& ui, const View& state, float w, float h, float time) {
    using YamatoHudDmc5::UiColor;
    const int r = state.rank;
    if (r < 0 || r > 7 || state.alpha <= 0 || w <= 0 || h <= 0) return;
    static constexpr const wchar_t* letters[] = {L"", L"D", L"C", L"B", L"A", L"S", L"SS", L"SSS"};
    static constexpr const wchar_t* names[] = {
        L"STYLE", L"DISMAL", L"CRAZY", L"BADASS", L"APOCALYPTIC", L"SAVAGE",
        L"SICK SKILLS", L"SMOKIN' SEXY STYLE!!"
    };
    static constexpr uint32_t colors[] = {
        0x9BB8CA,0x88B9ED,0x40EAFF,0x69FFBF,0xE5F869,0xFFD258,0xFF8748,0xFF3859
    };
    const float s = h/1080.f, x = w-172*s, y = h*.335f;
    const float a = state.alpha, flash = state.flash;
    const auto accent = UiColor::FromHex(colors[r],a);
    const auto white = UiColor::FromHex(0xF6FCFF,a);
    const auto dark = UiColor::FromHex(0x071221,.8f*a);
    const auto clear = dark.WithAlpha(0);
    ui.DrawRectGradientH(x-168*s,y-14*s,156*s,74*s,clear,dark);
    ui.DrawRectGradientH(x-12*s,y-14*s,160*s,74*s,dark,clear);
    if (r) {
        const float px = (r==7 ? 82.f : 92.f) + 16*flash*flash;
        ui.DrawTextCenterShadowW(x,y-(px+9)*s,px*s,letters[r],accent,true,false,.85f*a);
        if (flash>0)
            ui.DrawTextCenterShadowW(x,y-(px+9)*s,px*s,letters[r],white.MulAlpha(flash),true,false,0);
    }
    ui.DrawTextCenterShadowW(x,y-8*s,20*s,names[r],white,true,false,.85f*a);
    const float left=x-110*s, top=y+20*s, length=220*s;
    ui.DrawRect(left,top,length,5*s,UiColor::FromHex(0x42556A,a));
    ui.DrawRectGradientH(left,top,length*state.fill,5*s,accent.MulAlpha(.6f),accent);
    ui.DrawLine(left+length*state.fill-2*s,top+7*s,left+length*state.fill+2*s,top-2*s,2*s,white);
    wchar_t label[40]{};
    std::swprintf(label,40,L"RED ORBS   x%d.%02d",percent[r]/100,percent[r]%100);
    ui.DrawTextCenterShadowW(x,y+31*s,17*s,label,accent,true,false,.8f*a);
    // Small slivers fan out on promotion. S and above keep a few moving embers.
    for(int i=0; i<12; ++i) {
        const bool ambient = r>=5 && i<2*(r-4);
        if (!ambient && flash<=0) continue;
        float t = ambient ? std::fmod(time*.72f+i*.38197f,1.f) : 1-flash;
        float dx = ((i%2)?1.f:-1.f)*(64+6*i+30*t);
        float dy = -(12+62*t+float(i*17%32));
        ui.DrawLine(x+dx*s,y+dy*s,x+(dx+5)*s,y+(dy-8)*s,1.7f*s,
                    accent.MulAlpha(ambient ? .7f*std::sin(3.14159f*t) : flash));
    }
}
}
