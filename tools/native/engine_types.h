#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdint>
#include <vector>
#include "yamato_style.h"

struct Vec3 {
    float x, y, z;
};

struct Mtx44 {
    float m[4][4];
};

struct TtlString {
    char*    ptr;
    uint32_t len;
    uint32_t cap;
};

struct TtlPtrVec {
    void**   data;
    uint32_t count;
    uint32_t cap;
    uint64_t pad;
};

struct SeqTrack {
    const char* name;     // +0x00
    void*       anmRes;   // +0x08
    uint32_t    priority; // +0x10
    float       blend;    // +0x14
    float       fps;      // +0x18
    float       startF;   // +0x1C
    float       endF;     // +0x20
    void*       events;   // +0x28
    uint32_t    evCount;  // +0x30
};

struct AnimTrackInstance {
    void*     unk0;     // +0x00
    void*     layer;    // +0x08
    SeqTrack* seqTrack; // +0x10
    void*     unk18;    // +0x18
    uint32_t  evCursor; // +0x20
    int32_t   loops;    // +0x24
    float     curFrame; // +0x28
    float     speedMul; // +0x2C
};

// Per-frame 3D Mirage Blade instance sent from game thread -> DX11 renderer
struct MirageBladeVisual {
    Vec3  pos;      // World position of blade guard/origin
    Vec3  fwd;      // Unit vector pointing toward blade tip (+Z_local)
    Vec3  up;       // Unit vector for flat normal (+Y_local)
    float scale;    // Uniform scale (~1.0f)
    float alpha;    // Fade-in / shatter fade-out (0..1)
    float glow;     // Extra flash intensity on condense / pierce
    bool  occluded; // True if Raytest from camera to blade hit wall/terrain
    bool  trailOn;  // True when flying at high speed (draws astral ribbon wake)
    Vec3  prevPos;  // Previous frame/tail world position for wake ribbon
};

// Active 3D Judgement Cut / Void Slash sphere rift sent to DX11 renderer
struct DimensionalSphereVisual {
    Vec3     center;
    float    radius;
    float    ageSec;
    float    durationSec;
    int      tier; // 0 = Normal JC, 1 = JJC #1/#2, 2 = JJC #3 Finisher, 3 = Void Slash
    uint32_t seed; // Unique per-spawn deterministic seed for arcs/shards/smoke
    uint8_t  chainStep = 0; // 0 = Normal JC / Void Slash, 1 = JJC #1, 2 = JJC #2, 3 = JJC #3 Finisher
    uint32_t auditId = 0; // independent of the two overlapping visual seed ranges
};

// Active Lock-On Reticle state sent to DX11 renderer (DMC5 ui1008 Enemy_HP_Target_V2)
struct LockOnHudSnapshot {
    bool  active          = false; // True only while actively hard-locked to a living target
    bool  fadingOut       = false; // True during 250ms (15f) DMC5 FADE_OUT dissipation after release/kill
    Vec3  targetChestPos  = {0.0f, 0.0f, 0.0f};
    float hpRatio         = 1.0f;  // 0..1 smoothed display HP ratio driving tapered crescent arc
    float trailRatio      = 1.0f;  // 0..1 delayed damage trail (retained for telemetry/compatibility)
    float whiteFlashAlpha = 0.0f;  // 0..1 brief cyan-white impact pulse on damage
    float lockInAnimT     = 1.0f;  // 0..1 over 167ms (10f) DMC5 FADE_IN (Radius 0.49->0.35, Noise 6->1)
    float fadeOutAnimT    = 0.0f;  // 0..1 over 250ms (15f) DMC5 FADE_OUT (Radius 0.35->0.50, Noise 1->8)
    float animTimeSec     = 0.0f;  // Monotonic clock (seconds) driving dual-layer polar noise scroll
};

// 1P/3D Yamato Scabbard (Saya) transform & visibility sent to DX11 renderer
struct YamatoScabbardVisual {
    bool  visible = false;
    Vec3  origin{};
    Vec3  axisX{1.0f, 0.0f, 0.0f};
    Vec3  axisY{0.0f, 1.0f, 0.0f};
    Vec3  axisZ{0.0f, 0.0f, 1.0f};
    float scale   = 1.0f;
    float alpha   = 1.0f;
};

// Judgement Cut End (JCE) 6-phase cinematic state sent from game thread -> DX11 renderer
enum class JcePhase : int32_t {
    Idle         = 0,
    ChargeDomain = 1, // Phase 1 (0.00..1.80s): Hold Z (>0.22s filter), "You shall die", expanding ice-blue domain + super-armor
    BurstVoid    = 2, // Phase 2 (1.80..2.30s): RGB oil-film dispersion, magic circle, midnight void
    SlashStorm   = 3, // Phase 3 (2.30..3.53s): 3-layer full-screen spatial slash storm (1HP lock)
    FreezeSheath = 4, // Phase 4 (3.53..5.07s): Voronoi mirror freeze + slow 1P sheath + 0.65s silence
    ShatterFin   = 5, // Phase 5 (5.07..5.82s): Noto starburst + 60ms -> 3D Voronoi & glass shatter + execute
    Recover      = 6, // Phase 6 (5.82..6.22s): World color & shards settle back to normal
};

struct JceRenderState {
    JcePhase phase        = JcePhase::Idle;
    float    phaseT       = 0.0f;  // 0..1 normalized progress within current phase
    float    phaseElSec   = 0.0f;  // seconds elapsed in current phase
    float    totalElSec   = 0.0f;  // seconds elapsed since Phase 1 start
    Vec3     originWorld  = {0.0f, 0.0f, 0.0f}; // player feet world position
    float    attackRadius = 30.0f; // actual hit/freeze radius (meters)
    float    fieldRadius  = 40.0f; // barrier / dome visual radius (meters)
    uint32_t seed         = 0;
    float    flashAlpha   = 0.0f;  // Phase 1/2/5 screen flash intensity (0..1)
    float    clickFlash   = 0.0f;  // Phase 5 Noto cross-starburst intensity (0..1)
};

// Thread-safe snapshot updated every frame and consumed by Hook_Present
struct RenderFrameSnapshot {
    YamatoStyle::View style{};
    bool                              hasCamera = false;
    Mtx44                             viewProj{};
    Vec3                              camPos{};
    Vec3                              camFwd{};
    Vec3                              camRight{};
    LockOnHudSnapshot                 lockOn{};
    std::vector<MirageBladeVisual>    blades;
    std::vector<DimensionalSphereVisual> spheres;

    // 1P 刀锷/刀柄锚点（仅当 Yamato 已装备且刀柄可见于视口时 hiltPosValid = true；空屏/离画期间置 false）
    bool  hiltPosValid    = false;
    Vec3  hiltWorldPos    = {0.0f, 0.0f, 0.0f};

    // Just Release (JR) 精确判定窗状态（仅在 [jrStartMs, jrEndMs) 窗口内且可释放 JJC 时为 true）
    bool  jrWindowActive  = false;
    float jrWindowProgress= 0.0f; // 0.0..1.0 across [jrStartMs, jrEndMs)

    // 爆发闪光世界坐标锚点（drawMs 到 shellMs 之间同步给 2D 爆发耀斑，未填时回退屏幕中心/锁定目标）
    bool  drawAnchorValid = false;
    Vec3  drawAnchorWorld = {0.0f, 0.0f, 0.0f};

    // 可选：相机 FOV 脉冲 / 爆发暗角强度（0..1，未填保持 0）
    float jcBurstVignette = 0.0f;

    // Capcom 3D Yamato Scabbard (Saya): synced to r_handholder in standby/sheathed, lowered aside during swings
    YamatoScabbardVisual scabbard{};

    // Judgement Cut End (JCE) 6-phase visual & post-process state
    JceRenderState jce{};

    // DMC5 Yamato Spatial Portal state
    enum PortalPhase : int32_t {
        kPortalPhaseIdle           = 0,
        kPortalPhaseHold3s         = 1,
        kPortalPhaseSlashV         = 2,
        kPortalPhaseSlashH         = 3,
        kPortalPhaseOvercharge     = 4,
        kPortalPhaseTearOpen       = 5,
        kPortalPhaseOpenStable     = 6,
        kPortalPhaseWarpTransition = 7,
        kPortalPhaseExitOpen       = 8,
        kPortalPhaseCollapse       = 9
    };

    struct PortalRenderStateData {
        bool  active          = false;
        int   phase           = kPortalPhaseIdle;
        float holdProgress    = 0.0f;
        float phaseTime       = 0.0f;
        float totalTime       = 0.0f;
        float slashVProg      = 0.0f;
        float slashHProg      = 0.0f;
        float chargeGlow      = 0.0f;
        float openT           = 0.0f;
        float collapseT       = 0.0f;
        float warpAlpha       = 0.0f;
        float portalPos[3]    = {0.0f, 0.0f, 0.0f};
        float portalFwd[3]    = {0.0f, 0.0f, 1.0f};
        float portalRight[3]  = {1.0f, 0.0f, 0.0f};
        float portalScale     = 1.0f;
        int   hudToastId      = 0;
        float hudToastAlpha   = 0.0f;
    } portal{};

    // Tower Rooftop Shrine (White Plastic Chair + Sheathed Yamato) interact prompt
    bool  shrinePromptActive   = false;
    Vec3  shrinePromptWorldPos = {0.0f, 0.0f, 0.0f};

    // 5-fold HUD gate, ESC pause menu probe, ownership & progression telemetry
    int32_t menuState           = 0;     // CMenuLevel +0xA8C (EMenuState: 0=none, 1=common, 2=main, 3=ingame_sp, 4=ingame_mp)
    int32_t activeMenuScreenId  = -1;    // CMenuLevel +0xA98 (-1 when gameplay)
    int32_t overlayMenuScreenId = -1;    // CMenuLevel +0xAA0 (-1 when none)
    int32_t menuMode            = 0;     // CMenuLevel +0xAA4 (0 when closed)
    bool    isGameMenuOpen      = false; // True if any DL1 menu/overlay is open (+A98!=-1 || +AA0!=-1 || +AA4!=0)
    bool    isEscPauseMainPage  = false; // True strictly on in-game ESC pause main page
    bool    upgradeUiOpen       = false; // Mirror of g_upgradeUiOpen
    bool    hasValidLocalPlayer = false; // True when LocalPlayer pointer is valid in world
    bool    hasValidWorldCamera = false; // True when active world camera matrix is valid (mirror of hasCamera)
    bool    inCutsceneOrFreeze  = false; // True during cutscenes / full-screen dialogue / sleep freeze
    bool    hasYamatoOwned      = false; // True when player owns DMC5_Yamato (equipped or in inventory)
    bool    holdingYamato       = false; // True when DMC5_Yamato is equipped in hand
    int32_t survivorLevel       = 1;     // Clamped StatusLevel 1..25
    float   survivorOrbMul      = 1.0f;  // kSurvivorOrbMul[survivorLevel - 1] (1.00..12.00)
    int32_t dtMaxRunes          = 3;     // Current DT max runes (3..10)
    float   dtCurrentRunes      = 3.0f;  // Current DT fill (0.0 .. dtMaxRunes)
    float   dtFlashTimer        = 0.0f;  // Flash pulse timer on Noto click / DT expansion

    bool    vfsCheckDone        = false; // True once engine VFS is ready and probed
    bool    vfsYamatoMissing    = false; // True if data/scripts/audio/dmc5_snd_groups.scr NOT found in VFS
    bool    vfsMgrrMissing      = false; // True if local game-dir proxy avifil32.dll loaded AND data/scripts/audio/mgrr_snd_groups.scr NOT found
};
