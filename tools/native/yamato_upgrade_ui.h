#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "engine_types.h"
#include "yamato_hud_dmc5.h"

namespace YamatoUpgradeUI {

// Install/remove WndProc hook on the DL1 SwapChain OutputWindow (safe Unicode/ANSI aware)
void BindWindow(HWND hwnd);
void UnbindWindow();

// Returns true while the full-screen DMC5 Upgrade UI is open (reads shared g_upgradeUiOpen)
bool IsOpen();
void ForceClose();

// Called once per frame from DX11 Present to process queued WndProc input and draw either:
//  - The injected ESC Pause Menu entry ("阎魔刀强化" / "YAMATO UPGRADE") on ESC pause main page, OR
//  - The full-screen DMC5 Nico/Divinity-Statue style Upgrade UI when g_upgradeUiOpen == true.
void UpdateAndRender(YamatoHudDmc5::Ui2DRenderer& ui,
                     const YamatoHudDmc5::YfxTextureTable& tex,
                     const RenderFrameSnapshot& snap,
                     float screenW,
                     float screenH,
                     float dtSec);

} // namespace YamatoUpgradeUI
