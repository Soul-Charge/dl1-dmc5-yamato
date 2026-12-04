#pragma once
#include "engine_types.h"

namespace YamatoCombat {

bool Install();
void Uninstall();

// Called once per frame from DX11 Present to copy a thread-safe snapshot of 3D Mirage Blades,
// 3D Judgement Cut spheres, active Camera matrix, and Lock-On EnemyGaugeGUI state.
void CopyRenderSnapshot(RenderFrameSnapshot& outSnap);

// Optional helper actions for F9 tuning menu
void RefillDevilTriggerFull();
void ResetResonanceDamage();
bool IsGameMenuOpen();
bool IsInAnyGameMenu();

} // namespace YamatoCombat
