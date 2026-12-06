#pragma once
#include "engine_types.h"

namespace YamatoCombat {

bool Install();
void Uninstall();

// Called once per frame from DX11 Present to copy a thread-safe snapshot of 3D Mirage Blades,
// 3D Judgement Cut spheres, active Camera matrix, and Lock-On EnemyGaugeGUI state.
void CopyRenderSnapshot(RenderFrameSnapshot& outSnap);

// Optional helper actions for F9 tuning menu & Upgrade UI
void RefillDevilTriggerFull();
void ResetResonanceDamage(); // Deprecated no-op kept for F9 menu compatibility
bool IsGameMenuOpen();
bool IsInAnyGameMenu();
bool IsEscPauseMainPage();
bool CanShowGameplayHud(); // Live 5-fold gate check (excluding transient HUD alpha)
void SyncDtCapFromProgression(bool grantExpandedRune = false);

// Thread-safe UI & Orb SFX triggers (usable from DX11 Present / WndProc threads)
void PlayUiMoveSfx();
void PlayUiConfirmSfx();
void PlayUiDenySfx();
void PlayOrbGainSfx(bool hasPurple = false);

} // namespace YamatoCombat
