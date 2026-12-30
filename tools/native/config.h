#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "ui_language.h"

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
    bool  enableOrbDropSfx       = true;

    // Devil Trigger (DT) Gauge — Dynamic 3..10 runes driven by yamato_progression.ini
    int   dtMaxRunes             = 3;     // Synced to YamatoProgression::DtMaxRunes (3..10, initial 3)
    float dtInitialRunes         = 3.0f;  // Start with 3 runes (clamped to dtMaxRunes)
    float styleRankMul           = 1.0f;  // Phase 3 hook point (D..SSS multiplier)
    float dtGainHitSlash         = 0.12f; // Minor DT on melee hit (Rev 3: 0.08 -> 0.12)
    float dtGainHitMirage        = 0.0f;  // Spec locked: Mirage Blade normal/skill hits grant 0 DT
    float dtGainPerfectJjc       = 0.35f; // Bonus DT on Just Judgement Cut
    float dtGainNotoShort        = 0.50f; // Combo A-1 / A-2 short sheath click
    float dtGainNotoFull         = 1.20f; // Combo A-3 full Chiburi + Noto click
    float dtGainNotoSkill        = 0.85f; // Rapid / Upper / Void / Aerial Cleave Noto click

    // DT auto-heal (Rev 3): burns DT to restore HP, with a hard DT reserve floor
    bool  dtAutoHealEnable       = true;   // Master switch for the DT -> HP auto-heal loop
    float dtAutoHealHpThreshold  = 0.80f;  // Trigger below 80% MaxHP; stop again at 80% MaxHP
    float dtAutoHealMinReserveDt = 3.00f; // 保留至少 3.00 格（扩容至 >=4 格时自动生效）
    float dtAutoHealDtPerSec     = 0.10f; // 每秒消耗 0.10 格 DT
    float dtAutoHealHpFracPerSec = 0.032f; // 每秒回复 3.2% MaxHP（1 格 DT = 32% MaxHP）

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
    float jcBaseDamageMul        = 1.50f;  // Normal JC total multiplier (split across 3 hits)
    float jjc12DamageMul         = 3.00f;  // JJC #1 & #2 total multiplier (2.0x Normal JC across 9 hits)
    float jjc3FinisherDamageMul  = 3.60f;  // JJC #3 Finisher total multiplier (9 hits, 9th hit Ragdoll burst; 3-chain = 9.60x B)
    float jcNormalRadius         = 2.5f;
    float jjc12Radius            = 3.0f;
    float jjc3Radius             = 3.3f;
    float jjcFinisherForce       = 195.0f; // Ragdoll burst launch force on JJC #3 9th (final) hit

    // Judgement Cut End (JCE, v0.4.0) — Hold Z (press filter 0.22s + 1.80s charge auto-release, requires full 10 DT runes)
    int   jceHoldKeyVK           = 0x5A;   // 'Z' key
    float jcePressDelaySec       = 0.22f;  // Anti-tap hold filter before starting ChargeDomain & voice/VFX
    float jceChargeSec           = 1.80f;  // Phase 1 hold duration before auto-locking into Phase 2..6
    float jceRequiredDtRunes     = 10.0f;  // Requires full 10-rune DT bar; consumes all 10 runes
    float jceAttackRadius        = 30.0f;  // Core spatial slash & freeze radius (meters) — actual hit range
    float jceFieldRadius         = 40.0f;  // Ice-blue cylindrical domain wall visual radius (meters) — barrier visuals only
    int   jceStormHits           = 8;      // Phase 3 multi-hit slash count (clamped to 1 HP until Phase 5)
    float jceStormTotalDmgMul    = 12.0f;  // Total Phase 3 multiplier across all storm hits
    float jceFinisherDmgMul      = 20.0f;  // Phase 5 sheath-click shatter finisher multiplier (total 32.0x)
    float jceFinisherForce       = 260.0f; // Radial ragdoll launch impulse on Phase 5 shatter execution

    // Yamato Iai Melee Multipliers & Ranges
    float comboA1DamageMul       = 0.85f;  // IaiSlash single-draw multiplier (0.85x; key kept for INI compat)
    float comboA2DamageMul       = 1.05f;  // DEPRECATED (silent compat only)
    float comboA3DamageMul       = 1.65f;  // DEPRECATED (silent compat only)
    float rapidSlashDamageMul    = 1.50f;
    float rapidSlashDashDist     = 15.0f;  // Direct meters: 15.0m closed-loop all-terrain RapidSlash surge
    float rapidSlashCooldownSec  = 1.80f;  // Cooldown after RapidSlash dash ends before next RapidSlash
    float upperSlashDamageMul    = 1.30f;  // DEPRECATED (silent compat only)
    float voidSlashDamageMul     = 1.40f;  // DEPRECATED (silent compat only)
    float voidSlashSlowSec       = 3.2f;   // DEPRECATED (silent compat only)
    float aerialCleaveDamageMul  = 1.55f;  // DEPRECATED (silent compat only)

    // Lock-on system
    float lockOnMaxRange         = 25.0f;
    float lockOnBreakRange       = 28.0f;

    // Mirage Blades (Damage driven by YamatoProgression 12-tier table; stuck-on-wall 2.0s)
    float mirageFixedDamage        = 360.0f; // DEPRECATED (silent compat only; combat uses kMirageDmg[lv-1])
    bool  mirageScaleWithResonance = false;  // DEPRECATED (silent compat only; combat never scales with resonance)
    float mirageNormalCooldownSec  = 0.12f;  // Spec locked: 0.12s normal shot CD (max ~8.3 shots/s = 1.5x of the 0.18s / ~5.6 shots/s cap)
    float mirageWallStickSec       = 2.0f;   // Disappear 2.0s after hitting wall/ground
    float mirageEnemyStickSec      = 3.5f;   // Disappear after 3.5s OR immediately on zombie death!
    float mirageProjectileSpeed    = 46.0f;  // m/s
    float mirageHoldThresholdMs    = 320.0f; // Hold RMB >= 320ms for 1-DT formations
    float spiralRadius             = 1.42f;
    float spiralDurationSec        = 9.0f;
    int   spiralHitsPerBlade       = 3;
    float stormRingRadius          = 1.90f;
    float stormHoverSec            = 0.52f;
    float stormLaunchForce         = 220.0f;
    float heavyRainHeight          = 5.5f;
    float heavyRainRadius          = 2.8f;
    float heavyRainPinSec          = 2.8f;

    // [Portal] Spatial Portal (空间传送门) — "其他" category skill unlocked for 500,000 Red Orbs.
    // Charging/opening is driven by the runtime (hold portalKeyVK for portalHoldSec).
    bool  portalEnabled          = true;  // Master switch for the spatial portal skill
    int   portalKeyVK            = 0x58;  // 'X' key — hold to charge & open the portal
    float portalHoldSec          = 1.5f;  // Hold duration required to open the portal (seconds)
    float portalOpenDurationSec  = 15.0f; // How long an opened portal stays usable (seconds)
    float portalVolume           = 1.0f;  // Portal SFX volume (0..1)
    bool  portalAllowInSafezone  = true;  // Allow opening the portal inside safe zones

    // DEPRECATED legacy resonance field (silent compat only; never overrides combat damage)
    float yamatoResonanceDmg       = 0.0f;

    // [Progression] synced preset preference (Purple: 14/18/45; Blue: 120/200/320) & balance schema revision
    int   redOrbPreset             = 1;
    int   purpleOrbPreset          = 1;
    int   blueOrbPreset            = 1;  // 0=25, 1=42 (default), 2=76
    int   balanceRevision          = 3;

    // [OrbHud] Top-right transient Red/Purple Orb HUD layout tuning
    float orbHudOffsetX            = 0.0f;
    float orbHudOffsetY            = 0.0f;
    float orbHudScale              = 1.0f;

    // [UpgradeUI] ESC Pause Menu entry & DMC5 Upgrade UI options
    bool  upgradeUiAllowWithoutYamato   = false;
    int   escPauseMainScreenIdOverride  = -1; // -1 = use verified engine default screen ID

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

    float dtCurrentRunes    = 3.0f; // 0.0 .. dtMaxRunes (3..10)
    float dtFlashTimer      = 0.0f; // flashes purple/white when Noto click restores DT!
    float sheathFlashAlpha  = 0.0f; // 0..1 blue-white cross flash when Just window opens!
    float jcDrawFlashAlpha  = 0.0f; // 0..1 explosive ~110ms (6f) JC/JJC draw starburst + anamorphic flare!
    bool  jcDrawFlashPerfect = false;
    float jcClickFlashAlpha = 0.0f; // 0..1 crisp cyan sheath-click glint on Noto return!
    int   currentJjcChain   = 0;

    // 5-fold HUD gate, ESC pause menu probe, ownership & progression telemetry
    bool    upgradeUiOpen       = false; // Mirror of g_upgradeUiOpen
    int32_t menuState           = 0;     // CMenuLevel +0xA8C (EMenuState)
    int32_t activeMenuScreenId  = -1;    // CMenuLevel +0xA98 (-1 when closed)
    int32_t overlayMenuScreenId = -1;    // CMenuLevel +0xAA0 (-1 when none)
    int32_t menuMode            = 0;     // CMenuLevel +0xAA4 (0 when closed)
    bool    isGameMenuOpen      = false; // True if any DL1 menu/overlay is open
    bool    isEscPauseMainPage  = false; // True strictly on in-game ESC pause main screen
    bool    hasValidLocalPlayer = false; // True when LocalPlayer pointer is valid in world
    bool    hasValidWorldCamera = false; // True when active world camera matrix is valid
    bool    inCutsceneOrFreeze  = false; // True during cutscenes / dialogue / sleep freeze
    bool    hasYamatoOwned      = false; // True when player owns DMC5_Yamato (equipped or in inventory)
    int32_t survivorLevel       = 1;     // Clamped StatusLevel 1..25
    float   survivorOrbMul      = 1.0f;  // kSurvivorOrbMul[survivorLevel - 1]

    char      statusMsg[128]   = {};
    ULONGLONG statusMsgUntilMs = 0;
};

extern YamatoConfig       g_cfg;
extern YamatoRuntimeState g_state;
extern std::atomic<bool>  g_upgradeUiOpen; // Shared flag controlled by yamato_upgrade_ui, read by combat & HUD gate
extern char               g_gameDir[MAX_PATH];
extern char               g_modDir[MAX_PATH];
extern char               g_iniPath[MAX_PATH];

void LogInit(const char* gameDir);
void LogMsg(const char* fmt, ...);
// Opt in only for combat diagnostics. Save binding and errors always use LogMsg.
constexpr bool kTraceYamatoCombat = false;
#define YAMATO_TRACE(...) do { if (kTraceYamatoCombat) LogMsg(__VA_ARGS__); } while (false)
void LogFlushPending();
void LogFlushAndShutdown(bool isProcessDetach);
void LoadConfig();
void ReloadShrineConfig();
void SaveConfig();
void SetStatusToast(const char* msg, ULONGLONG durMs = 2000);
