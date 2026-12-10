// ============================================================================
// yamato_portal.cpp — Spatial Portal runtime state machine (see yamato_portal.h)
//
// Timeline (CG original speed, dt-accumulated):
//   Idle -> Hold3s (g_cfg.portalHoldSec, default 1.5s) -> SlashV 0.00~1.00 -> SlashH 1.00~2.00
//        -> Overcharge 2.00~3.40 -> TearOpen 3.40~3.80 -> OpenStable (<= 15s)
//        -> WarpTransition -> ExitOpen (0.90s, no return door) -> Collapse (1.30s)
//        -> Idle
// ============================================================================

#include "yamato_portal.h"

#include "audio_mixer.h"
#include "config.h"
#include "yamato_portal_engine.h"
#include "yamato_progression.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>

namespace YamatoPortal {
namespace {

namespace PE = YamatoPortalEngine;
using Vec3 = PE::Vec3;

constexpr int kIdle     = YamatoPortalVfx::kPhaseIdle;
constexpr int kHold3s   = YamatoPortalVfx::kPhaseHold3s;
constexpr int kSlashV   = YamatoPortalVfx::kPhaseSlashV;
constexpr int kSlashH   = YamatoPortalVfx::kPhaseSlashH;
constexpr int kCharge   = YamatoPortalVfx::kPhaseOvercharge;
constexpr int kTear     = YamatoPortalVfx::kPhaseTearOpen;
constexpr int kStable   = YamatoPortalVfx::kPhaseOpenStable;
constexpr int kWarp     = YamatoPortalVfx::kPhaseWarpTransition;
constexpr int kExit     = YamatoPortalVfx::kPhaseExitOpen;
constexpr int kCollapse = YamatoPortalVfx::kPhaseCollapse;

constexpr int kTagRitual = 890; // slash / charge / sheath one-shots
constexpr int kTagLoop   = 891; // 3D looping door hum
constexpr int kTagDoor   = 892; // 3D open / close one-shots

constexpr float kSlashVEnd      = 1.00f;
constexpr float kSlashHEnd      = 2.00f;
constexpr float kChargeEnd      = 3.40f;
constexpr float kOverchargeDur  = 1.40f; // Overcharge phase length (2.00 -> 3.40)
constexpr float kRitualEnd      = 3.80f;
constexpr float kCollapseSec    = 1.30f;
constexpr float kCollapseCloseSec = 0.48f; // openT slams shut within this window
constexpr float kExitStaySec    = 0.90f;
constexpr float kDoorHalfHeight = 1.85f;
constexpr float kForwardDist    = 3.55f;
constexpr float kForwardProbe   = 4.00f;
constexpr float kForwardBackoff = 0.55f;
constexpr float kClearanceMin   = 1.40f;
constexpr float kToastFadeSec   = 2.50f;
constexpr float kLoopFadeInSec  = 0.25f;
constexpr float kWarpRampSec    = 0.35f;
constexpr float kWarpOutDelay   = 0.20f;
constexpr float kWarpOutDelayFast = 0.24f; // first snap hit solid ground: brief mask dwell
constexpr float kWarpFadeOutSec = 0.25f;
constexpr float kWarpRetrySec      = 2.20f; // max streaming hover timeout
constexpr float kWarpStreamDist    = 80.0f;  // horizontal distance above which we MUST hover first
constexpr float kWarpHoldOffset    = 95.0f;  // hover offset above wp.y (max(wp.y+95, 150))
constexpr float kWarpMinStreamSec  = 0.45f;  // minimum streaming settle time on far warps
constexpr float kWarpProbeInterval = 0.10f;  // poll interval during streaming hover
constexpr int   kWarpStableNeeded  = 3;      // consecutive consistent height probes before landing
constexpr float kLandGuardDur      = 1.50f;  // post-land anti-clip monitor duration
constexpr float kLandGuardInterval = 0.15f;  // post-land anti-clip poll interval
constexpr float kExitBehind     = 0.95f;

PolyAudioPool* g_audio  = nullptr;
bool           g_inited = false;

PolyAudioPool::SoundClip g_clipSlashV, g_clipSlashH, g_clipCharge;
PolyAudioPool::SoundClip g_clipOpen, g_clipLoop, g_clipClose, g_clipSheath;
bool g_hasSlashV = false, g_hasSlashH = false, g_hasCharge = false;
bool g_hasOpen   = false, g_hasLoop   = false, g_hasClose  = false, g_hasSheath = false;

struct Runtime {
    int   phase      = kIdle;
    float phaseTime  = 0.0f;
    float totalTime  = 0.0f;
    float ritualT    = 0.0f;
    float holdTime   = 0.0f;
    float slashVProg = 0.0f;
    float slashHProg = 0.0f;
    float chargeGlow = 0.0f;
    float openT      = 0.0f;
    float collapseT  = 0.0f;
    float warpAlpha  = 0.0f;
    float stableTime = 0.0f;
    float warpTimer  = 0.0f;
    bool  requireRelease = false;
    bool  warpPlaced = false;
    bool  warpLanded = false;
    bool  warpFirstHit = false;
    bool  exitPlaced = false;
    bool  evWmcV = false, evSlashV = false, evWmcH = false;
    bool  evCharge = false, evSheath = false, evOpen = false;
    int   toastId   = 0;
    float toastTime = 0.0f;
    Vec3  wp{};
    Vec3  portalPos{};
    Vec3  portalFwd{ 0.0f, 0.0f, -1.0f };
    Vec3  portalRight{ 1.0f, 0.0f, 0.0f };
    // Far-warp streaming state (reset by `g_rt = Runtime{}` in ResetRuntime).
    Vec3  warpOrigin{};        // camera position when the warp started
    bool  warpFarStream   = false; // destination chunk is not loaded yet
    float warpProbeAccum  = 0.0f;  // time since the last streaming probe
    int   warpStableCount = 0;     // consecutive consistent height probes
    bool  warpHasBest     = false; // a ground candidate was already seen
    Vec3  warpBestPos{};         // highest consistent ground candidate
    float landGuardTimer  = 0.0f;  // post-land anti-clip monitor remaining
    float landGuardAccum  = 0.0f;  // post-land anti-clip poll accumulator
    Vec3  landedPos{};            // ground position the player was dropped on
};
Runtime g_rt;

std::mutex                        g_snapMutex;
YamatoPortalVfx::PortalRenderState g_snap;
std::atomic<bool>  g_inputLocked{ false };
std::atomic<float> g_impPitch{ 0.0f }, g_impYaw{ 0.0f }, g_impRoll{ 0.0f }, g_impFov{ 0.0f };

float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

float Pulse(float t, float start, float dur) {
    const float x = (t - start) / dur;
    if (x <= 0.0f || x >= 1.0f) return 0.0f;
    return std::sin(x * 3.14159265f);
}

bool NormalizeXZ(const float v[3], Vec3& out) {
    const float len = std::sqrt(v[0] * v[0] + v[2] * v[2]);
    if (len < 1e-4f) return false;
    out.x = v[0] / len; out.y = 0.0f; out.z = v[2] / len;
    return true;
}

void EnterPhase(int p) {
    g_rt.phase     = p;
    g_rt.phaseTime = 0.0f;
}

void SetToast(int id) {
    g_rt.toastId   = id;
    g_rt.toastTime = 0.0f;
}

void PlayClip(const PolyAudioPool::SoundClip& clip, bool have, int tag, float volume,
              bool spatial, const Vec3& pos) {
    if (!g_audio || !have) return;
    PolyAudioPool::PlayOptions opt;
    opt.volume    = volume * g_cfg.portalVolume;
    opt.tag       = tag;
    opt.loop      = false;
    opt.spatial3D = spatial;
    if (spatial) {
        opt.worldPos[0] = pos.x; opt.worldPos[1] = pos.y; opt.worldPos[2] = pos.z;
        opt.refDist = 5.0f;
        opt.maxDist = 30.0f;
    }
    g_audio->PlayEx(clip, opt);
}

void PlayLoop3D(const Vec3& pos) {
    if (!g_audio || !g_hasLoop) return;
    PolyAudioPool::PlayOptions opt;
    opt.volume      = 0.85f * g_cfg.portalVolume;
    opt.tag         = kTagLoop;
    opt.loop        = true;
    opt.fadeInSec   = kLoopFadeInSec;
    opt.spatial3D   = true;
    opt.worldPos[0] = pos.x; opt.worldPos[1] = pos.y; opt.worldPos[2] = pos.z;
    opt.refDist     = 5.0f;
    opt.maxDist     = 30.0f;
    g_audio->PlayEx(g_clipLoop, opt);
}

void StopPortalVoices(float fadeSec) {
    if (!g_audio) return;
    g_audio->StopByTagFade(kTagRitual, fadeSec);
    g_audio->StopByTagFade(kTagLoop, fadeSec);
    g_audio->StopByTagFade(kTagDoor, fadeSec);
}

void ResetRuntime() {
    g_rt = Runtime{};
    g_inputLocked.store(false, std::memory_order_relaxed);
    g_impPitch.store(0.0f, std::memory_order_relaxed);
    g_impYaw.store(0.0f, std::memory_order_relaxed);
    g_impRoll.store(0.0f, std::memory_order_relaxed);
    g_impFov.store(0.0f, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(g_snapMutex);
    g_snap = YamatoPortalVfx::PortalRenderState{};
}

// Door centre at `xz`, snapped to the ground (+1.85m); door normal faces towardPlayer.
void PlaceDoorAt(const Vec3& xz, const Vec3& towardPlayer, float fallbackY) {
    Vec3 ground{};
    float gy = fallbackY;
    if (PE::SnapToGround(xz, 2.5f, 4.0f, ground)) gy = ground.y;
    g_rt.portalPos.x = xz.x;
    g_rt.portalPos.y = gy + kDoorHalfHeight;
    g_rt.portalPos.z = xz.z;
    g_rt.portalFwd   = towardPlayer;
    g_rt.portalRight = Vec3{ towardPlayer.z, 0.0f, -towardPlayer.x };
}

void PublishSnapshot() {
    YamatoPortalVfx::PortalRenderState st;
    st.active       = (g_rt.phase != kIdle);
    st.phase        = g_rt.phase;
    st.holdProgress = (g_rt.phase == kHold3s)
                    ? Clamp01(g_rt.holdTime / (g_cfg.portalHoldSec > 0.05f ? g_cfg.portalHoldSec : 1.5f))
                    : (st.active ? 1.0f : 0.0f);
    st.phaseTime    = g_rt.phaseTime;
    st.totalTime    = g_rt.totalTime;
    st.slashVProg   = g_rt.slashVProg;
    st.slashHProg   = g_rt.slashHProg;
    st.chargeGlow   = g_rt.chargeGlow;
    st.openT        = g_rt.openT;
    st.collapseT    = g_rt.collapseT;
    st.warpAlpha    = g_rt.warpAlpha;
    st.portalPos[0]   = g_rt.portalPos.x;
    st.portalPos[1]   = g_rt.portalPos.y;
    st.portalPos[2]   = g_rt.portalPos.z;
    st.portalFwd[0]   = g_rt.portalFwd.x;
    st.portalFwd[1]   = g_rt.portalFwd.y;
    st.portalFwd[2]   = g_rt.portalFwd.z;
    st.portalRight[0] = g_rt.portalRight.x;
    st.portalRight[1] = g_rt.portalRight.y;
    st.portalRight[2] = g_rt.portalRight.z;
    st.portalScale    = 1.0f;
    st.hudToastId     = g_rt.toastId;
    st.hudToastAlpha  = g_rt.toastId ? Clamp01(1.0f - g_rt.toastTime / kToastFadeSec) : 0.0f;
    std::lock_guard<std::mutex> lk(g_snapMutex);
    g_snap = st;
}

// 3.80s CG opening ritual (SlashV / SlashH / Overcharge / TearOpen).
void TickRitual(void* wmc, FnTriggerWmc fnTriggerWmc, float dt) {
    Runtime& r = g_rt;
    r.ritualT += dt;
    const float t = r.ritualT;

    if (!r.evWmcV && t >= 0.05f) {
        r.evWmcV = true;
        if (fnTriggerWmc && wmc) fnTriggerWmc(wmc, 2, 0.72f, 0.70f);
    }
    if (!r.evSlashV && t >= 0.20f) {
        r.evSlashV = true;
        PlayClip(g_clipSlashV, g_hasSlashV, kTagRitual, 1.0f, false, Vec3{});
    }
    if (!r.evWmcH && t >= kSlashVEnd) {
        r.evWmcH = true;
        if (fnTriggerWmc && wmc) fnTriggerWmc(wmc, 1, 0.72f, 0.72f);
        PlayClip(g_clipSlashH, g_hasSlashH, kTagRitual, 1.0f, false, Vec3{});
    }
    if (!r.evCharge && t >= 2.55f) {
        r.evCharge = true;
        PlayClip(g_clipCharge, g_hasCharge, kTagRitual, 1.0f, false, Vec3{});
    }
    if (!r.evSheath && t >= 3.18f) {
        r.evSheath = true;
        PlayClip(g_clipSheath, g_hasSheath, kTagRitual, 1.0f, false, Vec3{});
    }
    if (!r.evOpen && t >= kChargeEnd) {
        r.evOpen = true;
        PlayClip(g_clipOpen, g_hasOpen, kTagDoor, 1.0f, true, r.portalPos);
    }

    r.slashVProg = Clamp01((t - 0.20f) / 0.55f); // 0.20 ~ 0.75
    r.slashHProg = Clamp01((t - 1.02f) / 0.53f); // 1.02 ~ 1.55
    // chargeGlow: exactly 0 during SlashV / SlashH (blade stays a hairline, no
    // premature thickening), then a smooth 0 -> 1 ramp across the whole
    // Overcharge phase (t 2.00 -> 3.40, kOverchargeDur = 1.40s).
    // The shader turns it into the purple seep first (smoothstep 0.05..0.65)
    // and into the hairline -> thick burst in the second half
    // (overload = smoothstep 0.30..0.95, brightness lerp 2.5 -> 7.5).
    r.chargeGlow = Clamp01((t - kSlashHEnd) / kOverchargeDur); // 0.0 @ 2.00 -> 1.0 @ 3.40

    if (t >= kRitualEnd) {
        r.openT = 1.0f;
        r.slashVProg = r.slashHProg = r.chargeGlow = 0.0f;
        r.stableTime = 0.0f;
        g_inputLocked.store(false, std::memory_order_relaxed); // player is free at once
        EnterPhase(kStable);
        PlayLoop3D(r.portalPos);
        return;
    }

    int target = kSlashV;
    if      (t >= kChargeEnd)  target = kTear;
    else if (t >= kSlashHEnd)  target = kCharge;
    else if (t >= kSlashVEnd)  target = kSlashH;
    if (r.phase != target) EnterPhase(target);

    if (r.phase == kTear) { // burst open: the void must not keep any cross lines
        const float x = Clamp01((t - kChargeEnd) / (kRitualEnd - kChargeEnd));
        r.openT = 1.0f - (1.0f - x) * (1.0f - x) * (1.0f - x); // burst ease-out 0 -> 1
        const float f = Clamp01(1.0f - (t - kChargeEnd) / 0.18f);
        const float crossFade = f * f * (3.0f - 2.0f * f); // smoothstep to 0 within 0.18s
        r.slashVProg *= crossFade;
        r.slashHProg *= crossFade;
        r.chargeGlow *= crossFade;
    } else { // SlashV / SlashH / Overcharge: door still fully shut
        r.openT = 0.0f;
    }

    // Soft 1P micro-impulses (degrees) — additive only, never leaves first person.
    g_impPitch.store(-0.30f * Pulse(t, 0.05f, 0.30f) + 0.45f * Pulse(t, 3.40f, 0.40f), std::memory_order_relaxed);
    g_impYaw.store(0.25f * Pulse(t, 0.20f, 0.35f), std::memory_order_relaxed);
    g_impRoll.store(0.20f * Pulse(t, 0.05f, 0.30f) - 0.45f * Pulse(t, 1.00f, 0.35f), std::memory_order_relaxed);
    g_impFov.store(-1.40f * Pulse(t, 3.40f, 0.40f), std::memory_order_relaxed);
}

void TickWarp(void* playerDI, float dt) {
    Runtime& r = g_rt;
    r.warpAlpha = Clamp01(r.warpAlpha + dt / kWarpRampSec);
    if (r.warpAlpha < 0.92f) return;

    // Hover altitude: stay above hills/bridges but inside the DL1 near-field
    // physics streaming radius so the destination chunk actually loads.
    float holdY = std::max(r.wp.y + kWarpHoldOffset, 150.0f);
    if (r.warpHasBest) holdY = std::max(holdY, r.warpBestPos.y + 45.0f);
    const Vec3 hold{ r.wp.x, holdY, r.wp.z };

    if (!r.warpPlaced) {
        if (r.warpFarStream) {
            // The destination chunk is not loaded yet: teleport to the hover
            // point FIRST so DL1 streams it in around the player. Never raycast
            // the ground from the old location (it would hit nothing or a
            // stale collision shell and drop the player under the terrain).
            PE::TeleportPlayer(playerDI, hold);
            PE::GrantFallImmunity(playerDI, 6.0f);
            r.warpPlaced = true;
            r.warpLanded = false;
            r.warpTimer = 0.0f;
            r.warpProbeAccum = 0.0f;
            LogMsg("[Portal] stream_hover wp=(%.1f,%.1f,%.1f) hold=(%.1f,%.1f,%.1f)",
                   r.wp.x, r.wp.y, r.wp.z, hold.x, hold.y, hold.z);
            return;
        }
        // Near waypoint (<= kWarpStreamDist): the chunk is already loaded.
        Vec3 land{};
        const bool hit = PE::ResolveWaypointGround(r.wp, land);
        if (hit && PE::TeleportPlayer(playerDI, land)) {
            PE::GrantFallImmunity(playerDI, 5.0f);
            r.warpLanded = true;
            r.warpFirstHit = true; // solid ground on the first snap: short mask dwell
            r.landedPos = land;
            r.landGuardTimer = kLandGuardDur;
            r.landGuardAccum = 0.0f;
            LogMsg("[Portal] land snap=1 wp=(%.1f,%.1f,%.1f) land=(%.1f,%.1f,%.1f)",
                   r.wp.x, r.wp.y, r.wp.z, land.x, land.y, land.z);
        } else { // no ground yet: hover safely and retry
            PE::TeleportPlayer(playerDI, hold);
            PE::GrantFallImmunity(playerDI, 5.0f);
            r.warpLanded = false;
            LogMsg("[Portal] land snap=0 wp=(%.1f,%.1f,%.1f) land=(%.1f,%.1f,%.1f)",
                   r.wp.x, r.wp.y, r.wp.z, hold.x, hold.y, hold.z);
        }
        r.warpPlaced = true;
        r.warpTimer  = 0.0f;
        return;
    }
    if (!r.warpLanded) { // far waypoint: chunk may still be loading, poll up to kWarpRetrySec
        r.warpTimer += dt;
        r.warpProbeAccum += dt;

        // Keep the player pinned at the safe hover altitude BEFORE any landing
        // decision: the ground probe is only trustworthy once the destination
        // chunk streamed in, and the player must never free-fall through it.
        PE::TeleportPlayer(playerDI, hold);
        PE::GrantFallImmunity(playerDI, 6.0f);

        const bool nearFirstProbe = (!r.warpFarStream && r.warpStableCount == 0);
        const bool intervalDue    = (r.warpProbeAccum >= kWarpProbeInterval);
        if (nearFirstProbe || intervalDue) {
            r.warpProbeAccum = 0.0f;
            if (!r.warpFarStream) ++r.warpStableCount; // near: one-shot immediate probe
            Vec3 cand{};
            if (PE::ResolveWaypointGround(r.wp, cand)) {
                if (!r.warpFarStream) {
                    // Near waypoint: the chunk is loaded, land immediately.
                    if (PE::TeleportPlayer(playerDI, cand)) {
                        PE::GrantFallImmunity(playerDI, 5.0f);
                        r.warpLanded = true;
                        r.warpTimer = 0.0f;
                        r.landedPos = cand;
                        r.landGuardTimer = kLandGuardDur;
                        r.landGuardAccum = 0.0f;
                        LogMsg("[Portal] land snap=1 wp=(%.1f,%.1f,%.1f) land=(%.1f,%.1f,%.1f)",
                               r.wp.x, r.wp.y, r.wp.z, cand.x, cand.y, cand.z);
                        return;
                    }
                } else {
                    if (!r.warpHasBest || cand.y > r.warpBestPos.y + 0.35f) {
                        // A higher surface just streamed in (bridge / road deck over
                        // the base terrain): adopt it, restart the stability count.
                        r.warpBestPos = cand;
                        r.warpHasBest = true;
                        r.warpStableCount = 1;
                    } else if (std::fabs(cand.y - r.warpBestPos.y) <= 0.35f) {
                        r.warpStableCount++;
                        // Keep the higher of the two within tolerance: never dip under slopes.
                        if (cand.y > r.warpBestPos.y) r.warpBestPos = cand;
                    } else {
                        // A lower hit after a higher one: ignore the transient, keep the best.
                        r.warpStableCount++;
                    }
                    if (r.warpTimer >= kWarpMinStreamSec && r.warpStableCount >= kWarpStableNeeded) {
                        if (PE::TeleportPlayer(playerDI, r.warpBestPos)) {
                            PE::GrantFallImmunity(playerDI, 5.0f);
                            r.warpLanded = true;
                            r.warpTimer = 0.0f;
                            r.landedPos = r.warpBestPos;
                            r.landGuardTimer = kLandGuardDur;
                            r.landGuardAccum = 0.0f;
                            LogMsg("[Portal] land snap=1 streamed=%.2fs stable=%d wp=(%.1f,%.1f,%.1f) land=(%.1f,%.1f,%.1f)",
                                   r.warpTimer, r.warpStableCount, r.wp.x, r.wp.y, r.wp.z,
                                   r.warpBestPos.x, r.warpBestPos.y, r.warpBestPos.z);
                            return;
                        }
                    }
                }
            }
        }

        // Timeout: the chunk never produced a usable surface.
        if (r.warpTimer >= kWarpRetrySec) {
            if (r.warpHasBest && PE::TeleportPlayer(playerDI, r.warpBestPos)) {
                PE::GrantFallImmunity(playerDI, 5.0f);
                r.warpLanded = true;
                r.warpTimer = 0.0f;
                r.landedPos = r.warpBestPos;
                r.landGuardTimer = kLandGuardDur;
                r.landGuardAccum = 0.0f;
                LogMsg("[Portal] land snap=1 timeout_best wp=(%.1f,%.1f,%.1f) land=(%.1f,%.1f,%.1f)",
                       r.wp.x, r.wp.y, r.wp.z, r.warpBestPos.x, r.warpBestPos.y, r.warpBestPos.z);
            } else {
                PE::GrantFallImmunity(playerDI, 6.0f);
                r.warpLanded = true;
                r.warpTimer = 0.0f;
                r.landedPos = hold;
                r.landGuardTimer = kLandGuardDur;
                r.landGuardAccum = 0.0f;
                LogMsg("[Portal] land snap=0 timeout_hold wp=(%.1f,%.1f,%.1f) land=(%.1f,%.1f,%.1f)",
                       r.wp.x, r.wp.y, r.wp.z, hold.x, hold.y, hold.z);
            }
        }
        return;
    }
    r.warpTimer += dt;
    const float dwell = r.warpFirstHit ? kWarpOutDelayFast : kWarpOutDelay;
    if (r.warpTimer >= dwell) EnterPhase(kExit);
}

} // namespace

// ---------------------------------------------------------------------------
bool Init(PolyAudioPool* audio, const char* sfxDir) {
    g_audio  = audio;
    g_inited = true;
    PE::Init();

    char path[MAX_PATH] = {};
    struct ClipSlot { const char* name; PolyAudioPool::SoundClip* clip; bool* have; };
    const ClipSlot slots[] = {
        { "portal_slash_v.wav",   &g_clipSlashV, &g_hasSlashV },
        { "portal_slash_h.wav",   &g_clipSlashH, &g_hasSlashH },
        { "portal_charge.wav",    &g_clipCharge,  &g_hasCharge  },
        { "portal_open.wav",      &g_clipOpen,    &g_hasOpen    },
        { "portal_loop.wav",      &g_clipLoop,    &g_hasLoop    },
        { "portal_close.wav",     &g_clipClose,   &g_hasClose   },
        { "jce_sheath_click.wav", &g_clipSheath,  &g_hasSheath  },
    };
    for (const ClipSlot& s : slots) {
        *s.have = false;
        if (!sfxDir || !*sfxDir) continue;
        std::snprintf(path, sizeof(path), "%s\\%s", sfxDir, s.name);
        if (PolyAudioPool::LoadWav44kStereo(path, *s.clip)) {
            *s.have = true;
        } else {
            LogMsg("[Portal] missing sfx (skipped): %s", path);
        }
    }
    ResetRuntime();
    return true;
}

void Shutdown() {
    StopPortalVoices(0.10f);
    ResetRuntime();
    g_clipSlashV = PolyAudioPool::SoundClip{};
    g_clipSlashH = PolyAudioPool::SoundClip{};
    g_clipCharge = PolyAudioPool::SoundClip{};
    g_clipOpen   = PolyAudioPool::SoundClip{};
    g_clipLoop   = PolyAudioPool::SoundClip{};
    g_clipClose  = PolyAudioPool::SoundClip{};
    g_clipSheath = PolyAudioPool::SoundClip{};
    g_hasSlashV = g_hasSlashH = g_hasCharge = false;
    g_hasOpen = g_hasLoop = g_hasClose = g_hasSheath = false;
    g_audio  = nullptr;
    g_inited = false;
}

void ResetCrossLevel() {
    StopPortalVoices(0.25f);
    ResetRuntime();
}

void Tick(void* playerDI, void* wmc, bool holdingYamato, bool menuActive, bool appActive,
          const float camPos[3], const float camFwd[3], const float camRight[3],
          float dt, double /*nowSec*/, FnTriggerWmc fnTriggerWmc) {
    if (g_audio) {
        g_audio->SetListener(camPos[0], camPos[1], camPos[2], camRight[0], camRight[1], camRight[2]);
    }
    if (!g_inited || !camPos || !camFwd || !camRight) return;
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 0.1f) dt = 0.1f;

    Runtime& r = g_rt;
    r.phaseTime += dt;
    if (r.phase != kIdle) r.totalTime += dt;

    if (r.toastId) {
        r.toastTime += dt;
        if (r.toastTime >= kToastFadeSec) { r.toastId = 0; r.toastTime = 0.0f; }
    }

    const bool keyDown = (GetAsyncKeyState(g_cfg.portalKeyVK) & 0x8000) != 0;
    if (!keyDown) r.requireRelease = false;
    const bool canUse = g_cfg.portalEnabled && holdingYamato && !menuActive && appActive &&
                        !PE::IsLevelTransitioning();

    switch (r.phase) {
    case kIdle: {
        if (!canUse || !keyDown || r.requireRelease) { r.holdTime = 0.0f; break; }
        r.holdTime += dt;
        if (!YamatoProgression::IsPortalUnlocked()) {
            if (r.holdTime >= 0.5f) { SetToast(3); r.requireRelease = true; r.holdTime = 0.0f; }
            break;
        }
        if (r.holdTime < 0.12f) break;

        PE::WaypointInfo wp{};
        Vec3 fwd{};
        float hitDist = 0.0f;
        const Vec3 eye{ camPos[0], camPos[1], camPos[2] };
        if (!PE::ReadMapWaypoint(wp) || !wp.visible || !NormalizeXZ(camFwd, fwd)) {
            SetToast(1); r.requireRelease = true; r.holdTime = 0.0f; break;
        }
        if (PE::CheckForwardClearance(eye, fwd, kForwardProbe, hitDist) && hitDist < kClearanceMin) {
            SetToast(2); r.requireRelease = true; r.holdTime = 0.0f; break;
        }
        r.wp = wp.pos;
        EnterPhase(kHold3s);
        break;
    }
    case kHold3s: {
        if (!canUse || !keyDown) { // released or swapped weapon: cancel
            r.holdTime = 0.0f;
            r.requireRelease = true;
            EnterPhase(kIdle);
            break;
        }
        r.holdTime += dt;
        const float need = (g_cfg.portalHoldSec > 0.05f) ? g_cfg.portalHoldSec : 1.5f;
        if (r.holdTime < need) break;

        Vec3 fwd{};
        if (!NormalizeXZ(camFwd, fwd)) fwd = Vec3{ 0.0f, 0.0f, -1.0f };
        const Vec3 eye{ camPos[0], camPos[1], camPos[2] };
        float hitDist = 0.0f;
        float dist = kForwardDist;
        if (PE::CheckForwardClearance(eye, fwd, kForwardProbe, hitDist) && hitDist < kForwardProbe)
            dist = (hitDist - kForwardBackoff > 0.30f) ? (hitDist - kForwardBackoff) : 0.30f;
        PlaceDoorAt(Vec3{ eye.x + fwd.x * dist, eye.y, eye.z + fwd.z * dist },
                    Vec3{ -fwd.x, 0.0f, -fwd.z }, eye.y - 1.60f);

        r.requireRelease = true;
        r.totalTime  = 0.0f;
        r.ritualT    = 0.0f;
        r.phaseTime  = 0.0f;
        r.slashVProg = r.slashHProg = r.chargeGlow = 0.0f;
        r.openT = r.collapseT = r.warpAlpha = 0.0f;
        r.evWmcV = r.evSlashV = r.evWmcH = false;
        r.evCharge = r.evSheath = r.evOpen = false;
        g_inputLocked.store(true, std::memory_order_relaxed);
        LogMsg("[Portal] open wp=(%.1f,%.1f,%.1f) door=(%.1f,%.1f,%.1f)",
               r.wp.x, r.wp.y, r.wp.z, r.portalPos.x, r.portalPos.y, r.portalPos.z);
        EnterPhase(kSlashV);
        break;
    }
    case kSlashV:
    case kSlashH:
    case kCharge:
    case kTear:
        TickRitual(wmc, fnTriggerWmc, dt);
        break;
    case kStable: {
        r.openT = 1.0f;
        r.slashVProg = r.slashHProg = r.chargeGlow = 0.0f;
        r.stableTime += dt;
        const float dx = camPos[0] - r.portalPos.x;
        const float dy = camPos[1] - r.portalPos.y;
        const float dz = camPos[2] - r.portalPos.z;
        const float localX = dx * r.portalRight.x + dz * r.portalRight.z;
        const float localZ = dx * r.portalFwd.x + dz * r.portalFwd.z;
        if (std::fabs(localX) < 1.15f && dy > -1.45f && dy < 1.15f && std::fabs(localZ) < 0.55f) {
            if (g_audio) g_audio->StopByTagFade(kTagLoop, 0.30f);
            r.warpPlaced = r.warpLanded = r.warpFirstHit = false;
            r.exitPlaced = false;
            r.warpTimer = 0.0f;
            // Far destinations (> kWarpStreamDist horizontally) are not streamed
            // in yet: the ground must NOT be raycast from the old location.
            r.warpOrigin = { camPos[0], camPos[1], camPos[2] };
            const float wdx   = r.wp.x - r.warpOrigin.x;
            const float wdz   = r.wp.z - r.warpOrigin.z;
            const float wdist = std::sqrt(wdx * wdx + wdz * wdz);
            r.warpFarStream  = (wdx * wdx + wdz * wdz) > (kWarpStreamDist * kWarpStreamDist);
            r.warpProbeAccum  = 0.0f;
            r.warpStableCount = 0;
            r.warpHasBest     = false;
            r.warpBestPos     = {};
            r.landGuardTimer  = 0.0f;
            r.landGuardAccum  = 0.0f;
            g_inputLocked.store(true, std::memory_order_relaxed);
            LogMsg("[Portal] warp snap=0 far=%d dist=%.0f wp=(%.1f,%.1f,%.1f)",
                   r.warpFarStream ? 1 : 0, wdist, r.wp.x, r.wp.y, r.wp.z);
            EnterPhase(kWarp);
            break;
        }
        if (r.stableTime >= g_cfg.portalOpenDurationSec) {
            if (g_audio) g_audio->StopByTagFade(kTagLoop, 0.25f);
            PlayClip(g_clipClose, g_hasClose, kTagDoor, 1.0f, true, r.portalPos);
            LogMsg("[Portal] collapse door=(%.1f,%.1f,%.1f)",
                   r.portalPos.x, r.portalPos.y, r.portalPos.z);
            EnterPhase(kCollapse);
        }
        break;
    }
    case kWarp:
        TickWarp(playerDI, dt);
        break;
    case kExit: {
        if (!r.exitPlaced) { // first frame: door 0.95m behind the player
            r.exitPlaced = true;
            Vec3 fwd{};
            if (!NormalizeXZ(camFwd, fwd)) fwd = Vec3{ 0.0f, 0.0f, 1.0f };
            PlaceDoorAt(Vec3{ camPos[0] - fwd.x * kExitBehind, camPos[1], camPos[2] - fwd.z * kExitBehind },
                        Vec3{ fwd.x, 0.0f, fwd.z }, camPos[1] - 1.60f);
            r.collapseT = 0.0f;
            LogMsg("[Portal] exit door=(%.1f,%.1f,%.1f)",
                   r.portalPos.x, r.portalPos.y, r.portalPos.z);
            PlayLoop3D(r.portalPos);
        }
        r.openT = 1.0f; // force every frame: exit door fully open, no residual cross lines
        r.slashVProg = r.slashHProg = r.chargeGlow = 0.0f;
        r.warpAlpha = Clamp01(1.0f - r.phaseTime / kWarpFadeOutSec);
        g_inputLocked.store(false, std::memory_order_relaxed);
        if (r.phaseTime >= kExitStaySec) { // no return door: straight to collapse
            if (g_audio) g_audio->StopByTagFade(kTagLoop, 0.25f);
            PlayClip(g_clipClose, g_hasClose, kTagDoor, 1.0f, true, r.portalPos);
            LogMsg("[Portal] collapse door=(%.1f,%.1f,%.1f)",
                   r.portalPos.x, r.portalPos.y, r.portalPos.z);
            EnterPhase(kCollapse);
        }
        break;
    }
    case kCollapse: {
        const float x = Clamp01(r.phaseTime / kCollapseSec);
        r.collapseT = x; // 0 -> 1 over 1.30s; shader re-shows a faint cross past 0.45
        const float c = Clamp01(r.phaseTime / kCollapseCloseSec);
        r.openT     = 1.0f - c * c * c; // sharp implosion to 0 within the first 0.48s
        if (x >= 1.0f) ResetRuntime();
        break;
    }
    default:
        ResetRuntime();
        break;
    }

    // ---- Post-land anti-clip rescue guard ----------------------------------
    // A surface that streams in late can leave the player under the terrain:
    // re-probe the ground and pull him back up when the real ground is above him.
    if (r.landGuardTimer > 0.0f && (r.phase == kExit || r.phase == kCollapse)) {
        r.landGuardTimer -= dt;
        r.landGuardAccum += dt;
        if (r.landGuardAccum >= kLandGuardInterval) {
            r.landGuardAccum = 0.0f;
            const bool airOrDropped = (!PE::IsPlayerOnGround(playerDI)) ||
                                      (camPos[1] < r.landedPos.y - 1.5f);
            if (airOrDropped) {
                Vec3 rescue{};
                if (PE::ResolveWaypointGround(r.wp, rescue) &&
                    rescue.y > camPos[1] + 0.5f) {
                    if (PE::TeleportPlayer(playerDI, rescue)) {
                        PE::GrantFallImmunity(playerDI, 4.0f);
                        r.landedPos = rescue;
                        LogMsg("[Portal] rescue_ground camY=%.1f -> land=(%.1f,%.1f,%.1f)",
                               camPos[1], rescue.x, rescue.y, rescue.z);
                    }
                }
            }
        }
    }

    if (r.phase < kSlashV || r.phase > kTear) { // zero the impulses outside the ritual
        g_impPitch.store(0.0f, std::memory_order_relaxed);
        g_impYaw.store(0.0f, std::memory_order_relaxed);
        g_impRoll.store(0.0f, std::memory_order_relaxed);
        g_impFov.store(0.0f, std::memory_order_relaxed);
    }

    PublishSnapshot();
}

bool IsInputLocked() {
    return g_inputLocked.load(std::memory_order_relaxed);
}

void GetCameraImpulse(float& pitchDeg, float& yawDeg, float& rollDeg, float& fovDeg) {
    pitchDeg = g_impPitch.load(std::memory_order_relaxed);
    yawDeg   = g_impYaw.load(std::memory_order_relaxed);
    rollDeg  = g_impRoll.load(std::memory_order_relaxed);
    fovDeg   = g_impFov.load(std::memory_order_relaxed);
}

void FillRenderState(YamatoPortalVfx::PortalRenderState& out) {
    std::lock_guard<std::mutex> lk(g_snapMutex);
    out = g_snap;
}

} // namespace YamatoPortal
