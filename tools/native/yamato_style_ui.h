#pragma once
#include "yamato_style.h"

namespace YamatoHudDmc5 {
class Ui2DRenderer;
struct YfxTextureTable;
}
namespace YamatoStyle {
void draw(YamatoHudDmc5::Ui2DRenderer& ui, const YamatoHudDmc5::YfxTextureTable& yfx,
          const View& state, float w, float h, float time);
}
