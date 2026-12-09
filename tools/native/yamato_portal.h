#pragma once
#ifndef YAMATO_PORTAL_H
#define YAMATO_PORTAL_H

// ============================================================================
// YamatoPortal — DMC5 Yamato spatial portal runtime (Hold X 3s -> 3.80s CG
// opening ritual -> 15s stable door -> walk-in warp to map waypoint -> exit
// door behind player 0.90s -> 1.30s cross-collapse implosion). Pure 1P: the
// camera never leaves first person; only soft additive micro-impulses.
//
// Thread model: Init/Shutdown/Tick/ResetCrossLevel on the game main thread;
// IsInputLocked/GetCameraImpulse/FillRenderState may be read from the render
// thread (plain snapshots, same pattern as the other Yamato modules).
// ============================================================================

#include "yamato_portal_vfx.h" // YamatoPortalVfx::PortalRenderState / PortalPhase

class PolyAudioPool;

namespace YamatoPortal {

// WMC action trigger supplied by yamato_combat (slot 2 = vertical, 1 = horizontal).
using FnTriggerWmc = void(*)(void* wmc, int slot, float durSec, float animSpeed);

// sfxDir: narrow-char directory holding the portal WAVs (combat passes
// "<g_modDir>\\sfx" style char paths, matching LoadWav44kStereo(const char*)).
// Loads portal_slash_v/h, portal_charge, portal_open, portal_loop, portal_close
// and jce_sheath_click. Missing files are logged and silently skipped.
bool Init(PolyAudioPool* audio, const char* sfxDir);
void Shutdown();

// Level change: drop ALL portal state and fade out every portal voice.
void ResetCrossLevel();

// Per-frame drive. camPos doubles as the player eye position for the walk-in
// detection box and the exit-door placement. nowSec is a monotonic wall clock
// (kept for caller convenience; the timeline itself is dt-accumulated).
void Tick(void* playerDI, void* wmc, bool holdingYamato, bool menuActive, bool appActive,
          const float camPos[3], const float camFwd[3], const float camRight[3],
          float dt, double nowSec, FnTriggerWmc fnTriggerWmc);

// True ONLY during the 3.80s ritual (SlashV/SlashH/Overcharge/TearOpen) and
// WarpTransition. The instant OpenStable begins the player is fully free.
bool IsInputLocked();

// Soft additive 1P camera micro-motion (degrees). Zero outside the slash /
// tear moments; never switches to third person.
void GetCameraImpulse(float& pitchDeg, float& yawDeg, float& rollDeg, float& fovDeg);

// Snapshot for YamatoPortalVfx::RenderWorld / RenderScreenOverlay.
void FillRenderState(YamatoPortalVfx::PortalRenderState& out);

} // namespace YamatoPortal

#endif // YAMATO_PORTAL_H