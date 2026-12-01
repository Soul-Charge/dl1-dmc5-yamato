#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

struct YamatoConfig {
    // General & UI
    bool  enableOverlay          = true;
    bool  showDtBar              = true;
    bool  showLockOnReticle      = true;
    bool  reticleBlueTheme       = false; // false = DMC5 Mint Emerald (#3CE882), true = Vergil Ice Blue (#45C8FF)
    bool  enableTuningMenu       = false; // F9 in-game tuning panel (optional, default off)
    int   menuHotkeyVK           = VK_F9;
    int   lockOnKeyVK            = VK_LSHIFT;
    int   switchTargetKeyVK      = VK_MBUTTON;
    int   switchTargetAltKeyVK   = VK_MENU;   // Left Alt backup

    // Audio
    float masterSfxVolume        = 0.85f;

    // Devil Trigger (DT) Gauge — Phase 1 fixed 10-rune max
    int   dtMaxRunes             = 10;    // 10 segments (1000.0 pts each -> 10000.0 max)
    float dtInitialRunes         = 3.0f;  // start with 3 runes (or full in test panel)
    float styleRankMul           = 1.0f;  // Phase 3 hook point (D..SSS multiplier)
    float dtGainHitSlash         = 0.08f; // minor DT on melee hit
    float dtGainHitMirage        = 0.04f; // minor DT on mirage blade hit
    float dtGainPerfectJjc       = 0.35f; // bonus DT on Just Judgement Cut
    float dtGainNotoShort        = 0.50f; // Combo A-1 / A-2 short sheath click
    float dtGainNotoFull         = 1.20f; // Combo A-3 full Chiburi + Noto click
    float dtGainNotoSkill        = 0.85f; // Rapid / Upper / Void / Aerial Cleave Noto click

    // Judgement Cut (JC / JJC) timing & physics
    float jcFlashChargeMs        = 440.0f; // Combo A-1 sheath flash point (ms)
    float jcJustWindowGroundMs   = 68.0f;  // ~4 frames @ 60fps
    float jcJustWindowAirMs      = 85.0f;  // ~5 frames @ 60fps
    int   jjcMaxChain            = 3;      // Max 3 consecutive Just Judgement Cuts
    float jcBaseDamageMul        = 1.10f;  // Normal JC total multiplier (split across 3 hits)
    float jjc12DamageMul         = 1.65f;  // JJC #1 & #2 total multiplier (1.5x of Normal JC)
    float jjc3FinisherDamageMul  = 2.75f;  // JJC #3 Finisher total multiplier (2.5x of Normal JC)
    float jcNormalRadius         = 2.5f;
    float jjc12Radius            = 3.0f;
    float jjc3Radius             = 3.3f;
    float jjcFinisherForce       = 195.0f; // Ragdoll burst launch force on JJC #3 3rd hit

    // Yamato Iai Melee Multipliers & Ranges
    float comboA1DamageMul       = 0.90f;
    float comboA2DamageMul       = 1.05f;
    float comboA3DamageMul       = 1.65f;  // Dual cross slash
    float rapidSlashDamageMul    = 1.35f;
    float rapidSlashDashDist     = 6.8f;
    float upperSlashDamageMul    = 1.30f;
    float voidSlashDamageMul     = 1.40f;
    float voidSlashSlowSec       = 3.2f;
    float aerialCleaveDamageMul  = 1.55f;

    // Lock-on system
    float lockOnMaxRange         = 25.0f;
    float lockOnBreakRange       = 28.0f;

    // Mirage Blades (Fixed damage, stuck-on-wall 2.0s, stuck-on-zombie until timeout or IsDead())
    float mirageFixedDamage      = 360.0f; // Fixed damage per Mirage Blade hit (not velocity-based!)
    bool  mirageScaleWithResonance = false; // Strict fixed damage by default per user spec (toggleable in INI)
    float mirageWallStickSec     = 2.0f;   // Disappear 2.0s after hitting wall/ground
    float mirageEnemyStickSec    = 3.5f;   // Disappear after 3.5s OR immediately on zombie death!
    float mirageProjectileSpeed  = 46.0f;  // m/s
    float mirageHoldThresholdMs  = 320.0f; // Hold RMB >= 320ms for 1-DT formations
    float spiralRadius           = 1.42f;
    float spiralDurationSec      = 9.0f;
    int   spiralHitsPerBlade     = 3;
    float stormRingRadius        = 1.90f;
    float stormHoverSec          = 0.52f;
    float stormLaunchForce       = 220.0f;
    float heavyRainHeight        = 5.5f;
    float heavyRainRadius        = 2.8f;
    float heavyRainPinSec        = 2.8f;

    // Resonance persisted damage override (saved when using Craftplan_DMC5_Yamato_Resonance)
    float yamatoResonanceDmg     = 0.0f;
};

struct YamatoRuntimeState {
    bool hooksReady        = false;
    bool hookWmcActionOk   = false;
    bool hookWtcActionOk   = false;
    bool hookAnimOk        = false;
    bool hookDurabilityOk  = false;
    bool hookOverlayOk     = false;
    bool uiMenuActive      = false;
    bool holdingYamato     = false;

    float dtCurrentRunes   = 3.0f; // 0.0 .. dtMaxRunes (10.0)
    float dtFlashTimer     = 0.0f; // flashes purple/white when Noto click restores DT!
    float sheathFlashAlpha = 0.0f; // 0..1 blue-white cross flash when Just window opens!
    int   currentJjcChain  = 0;

    char      statusMsg[128]   = {};
    ULONGLONG statusMsgUntilMs = 0;
};

extern YamatoConfig       g_cfg;
extern YamatoRuntimeState g_state;
extern char               g_gameDir[MAX_PATH];
extern char               g_modDir[MAX_PATH];
extern char               g_iniPath[MAX_PATH];

void LogInit(const char* gameDir);
void LogMsg(const char* fmt, ...);
void LoadConfig();
void SaveConfig();
void SetStatusToast(const char* msg, ULONGLONG durMs = 2000);
