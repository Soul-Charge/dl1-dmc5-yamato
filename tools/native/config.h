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

    // Judgement Cut (JC / JJC) timing & physics (DMC5 1:1 FPS-independent ms @ 60fps = 16.6667ms/f)
    float jcChargeThresholdMs    = 500.0f; // ChargeFrame = 30.0f hard threshold (<500ms NEVER fires JC/JJC)
    int   jjcMaxChain            = 3;      // Max 3 consecutive Perfect JJCs (3 JJC or 1 Normal + 3 JJC = 4 chain)
    int   jcNormalHitCount       = 3;      // Normal JC: 3 hits (21f = 350ms, 7f = 116.7ms step, 25/25/50%)
    float jcNormalPulseWaitMs    = 66.7f;  // 4f wait after ShellSpawn
    float jcNormalPulseStepMs    = 116.7f; // 7f between Normal JC hits
    int   jjcPerfectHitCount     = 9;      // Perfect JJC: 9 hits (45f = 750ms, 5f = 83.3ms step, 3.0x total dmg)
    float jjcPerfectPulseWaitMs  = 50.0f;  // 3f wait after ShellSpawn
    float jjcPerfectPulseStepMs  = 83.3f;  // 5f between Perfect JJC hits
    float comboResetGraceMs      = 420.0f; // Ground ComboA step-advance grace after WMC swing ends
    float attackBufferMaxAgeMs   = 220.0f; // AttackReserve pre-input buffer lifetime
    int   aerialLiftMaxCount     = 3;      // Max AerialRave micro-lifts per jump (reset on landing)
    float jumpPreChargeGraceMs   = 70.0f;  // Jump_Startup silent pre-charge grace (midpoint: 40ms T12 vs 100ms T11)
    float jcBaseDamageMul        = 1.10f;  // Normal JC total multiplier (split across 3 hits)
    float jjc12DamageMul         = 3.30f;  // JJC #1 & #2 total multiplier (DMC5 1:1 = 3.0x Normal JC across 9 hits)
    float jjc3FinisherDamageMul  = 3.60f;  // JJC #3 Finisher total multiplier (9 hits, 9th hit Ragdoll burst)
    float jcNormalRadius         = 2.5f;
    float jjc12Radius            = 3.0f;
    float jjc3Radius             = 3.3f;
    float jjcFinisherForce       = 195.0f; // Ragdoll burst launch force on JJC #3 9th (final) hit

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

    // Tower Rooftop Shrine (White Plastic Chair + Sheathed Yamato acquisition)
    bool  shrineEnabled          = true;
    char  shrineMap[64]          = "slums_interior";
    float shrineChairX           = 260.525f;
    float shrineChairY           = 250.884f;
    float shrineChairZ           = 79.206f;
    float shrineChairYawDeg      = 0.57f;   // Faces +Z (mountains), matching updated rooftop spot
    float shrineSwordOffX        = 0.50f;   // Chair-local +X = LEFT side of chair
    float shrineSwordOffY        = 0.00f;   // Scabbard tip (Kojiri) resting on ground
    float shrineSwordOffZ        = 0.14f;
    float shrineSwordTiltX       = -0.19f;  // Leans inward against left armrest/backrest
    float shrineSwordTiltY       = 0.96f;
    float shrineSwordTiltZ       = -0.20f;
    float shrineSwordSpinDeg     = 20.0f;
    float shrineInteractRadius   = 2.60f;
    int   shrineInteractKeyVK    = 0x46;    // 'F' (DL1 native Interact key)

    // Debug / automated verification (STRICTLY opt-in; default false = zero FS polling & zero input override)
    bool  enableTestPresetPlayback = false;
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

    float dtCurrentRunes    = 3.0f; // 0.0 .. dtMaxRunes (10.0)
    float dtFlashTimer      = 0.0f; // flashes purple/white when Noto click restores DT!
    float sheathFlashAlpha  = 0.0f; // 0..1 blue-white cross flash when Just window opens!
    float jcDrawFlashAlpha  = 0.0f; // 0..1 explosive ~110ms (6f) JC/JJC draw starburst + anamorphic flare!
    bool  jcDrawFlashPerfect = false;
    float jcClickFlashAlpha = 0.0f; // 0..1 crisp cyan sheath-click glint on Noto return!
    int   currentJjcChain   = 0;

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
void ReloadShrineConfig();
void SaveConfig();
void SetStatusToast(const char* msg, ULONGLONG durMs = 2000);
