// yamato_portal_engine.cpp — Steam DL1 1.55 only.
// Offsets copied verbatim from mods/dl1-agent-debug/src/dl1_engine.{h,cpp}
// and commands/world_commands.cpp (verified against Steam 1.55 gamedll).
// MinGW-w64 g++ has no MSVC SEH (__try/__except): memory access is guarded by
// VirtualQuery page-protection checks (IsReadableMem / IsWritableMem) over
// canonical user-mode pointers (0x10000 .. 0x7FFFFFFFFFFF), then called directly.
#include "yamato_portal_engine.h"

#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cmath>

namespace YamatoPortalEngine {
namespace {

// ---- Verified RVAs (gamedll_x64_rwdi.dll) ----
constexpr uintptr_t RVA_GAME_GLOBAL_GAMEDI   = 0x01C16348; // GameDI* global
constexpr uintptr_t RVA_GAME_PLAYER_TELEPORT = 0x00929440; // PlayerDI::TeleportToPosition(const Vec3*)
// Chain offsets: GameDI+0x540=SessionDI; SessionDI+0x48=LogicalLevel, +0xB8=LocalClient;
// LocalClient+0x50 sentinel / +0x58 player; LogicalLevel+0x9D8=LogicalPlayer;
// LogicalPlayer+0x8C0=waypointVisible(u8), +0x8C4=waypointPos(Vec3);
// LogicalLevel+0xA40 -> ReplData(+0x28 u8 canChangeMap, 0 = transition/cutscene);
// PlayerDI+0x18=IControlObject, +0x28=IGSObject; PhysicsBind vtbl+0xB0=walk,
// walk vtbl+0x468=IsInAir; walk+0x370/+0x394=velocity Vec3;
// Fall damage fields: playerDI+0x1020 (u32), +0x1025 (u8).

using FnRaytest     = bool  (__fastcall*)(void* gsObj, uint8_t flags, const Vec3* from,
                                          const Vec3* to, uint16_t mask, void* ignoreObj,
                                          uint32_t f1, uint32_t f2, int f3);
using FnPhysicsBind = void* (__fastcall*)(void* ctrlObj);
using FnTeleport    = void  (__fastcall*)(const Vec3* pos); // static 1-arg: RCX=Vec3*, NO this
using FnIsInAir     = bool  (__fastcall*)(void* walk);

uintptr_t     g_gameBase = 0;
bool          g_inited   = false;
FnRaytest     g_fnRaytest     = nullptr;
FnPhysicsBind g_fnPhysicsBind = nullptr;
FnTeleport    g_fnTeleport    = nullptr;

std::atomic<void*>      g_fallDI{nullptr};   // GrantFallImmunity target (no hooks, field zeroing only)
std::atomic<ULONGLONG> g_fallDeadlineMs{0};

bool IsPtr(const void* p) {
    const uintptr_t v = reinterpret_cast<uintptr_t>(p);
    return v >= 0x10000 && v < 0x00007FFFFFFFFFFFull;
}

// ---- MinGW-safe memory guards (VirtualQuery page-protection checks) ----
bool MemHasProtection(uintptr_t addr, size_t n, DWORD okMask) {
    if (n == 0 || !IsPtr(reinterpret_cast<const void*>(addr)) ||
        !IsPtr(reinterpret_cast<const void*>(addr + n - 1))) return false;
    uintptr_t cur = addr;
    const uintptr_t end = addr + n;
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<const void*>(cur), &mbi, sizeof(mbi)) == 0) return false;
        if (mbi.State != MEM_COMMIT) return false;
        if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
        if (!(mbi.Protect & okMask)) return false;
        const uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (regionEnd <= cur) return false;
        cur = regionEnd;
    }
    return true;
}
bool IsReadableMem(uintptr_t addr, size_t n) {
    return MemHasProtection(addr, n,
        PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
        PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
}
bool IsWritableMem(uintptr_t addr, size_t n) {
    return MemHasProtection(addr, n,
        PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
}
bool SafeReadRaw(uintptr_t addr, void* dst, size_t n) {
    if (!IsReadableMem(addr, n)) return false;
    std::memcpy(dst, reinterpret_cast<const void*>(addr), n);
    return true;
}
bool SafeWriteRaw(uintptr_t addr, const void* src, size_t n) {
    if (!IsWritableMem(addr, n)) return false;
    std::memcpy(reinterpret_cast<void*>(addr), src, n);
    return true;
}
template <typename T> bool Rd(const void* base, size_t off, T& out) {
    return SafeReadRaw(reinterpret_cast<uintptr_t>(base) + off, &out, sizeof(T));
}
template <typename T> bool Wr(void* base, size_t off, const T& val) {
    return SafeWriteRaw(reinterpret_cast<uintptr_t>(base) + off, &val, sizeof(T));
}

// ---- Guarded engine-call trampolines (pointer checks + direct calls) ----
bool CallRaytest(void* gsObj, const Vec3* from, const Vec3* to, void* ignore, bool& outHit) {
    if (!IsPtr(gsObj) || !IsPtr(ignore)) return false;
    if (!IsReadableMem(reinterpret_cast<uintptr_t>(from), sizeof(Vec3)) ||
        !IsReadableMem(reinterpret_cast<uintptr_t>(to), sizeof(Vec3))) return false;
    outHit = g_fnRaytest(gsObj, 0x37, from, to, 0, ignore, 0, 0x100, 0);
    return true;
}
void* CallPhysicsBind(void* ctrlObj) {
    if (!IsPtr(ctrlObj)) return nullptr;
    return g_fnPhysicsBind(ctrlObj);
}
bool CallIsInAir(void* walk, uintptr_t fnAddr, bool& outAir) {
    if (!IsPtr(walk) || !IsPtr(reinterpret_cast<void*>(fnAddr))) return false;
    outAir = reinterpret_cast<FnIsInAir>(fnAddr)(walk);
    return true;
}
bool CallTeleport(const Vec3& pos) {
    // RVA 0x00929440 is a 1-arg STATIC function (RCX = const Vec3* only, no playerDI
    // this); it resolves the local player internally via GameDI+0x540.
    if (!g_fnTeleport) return false;
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) return false;
    if (std::fabs(pos.x) + std::fabs(pos.y) + std::fabs(pos.z) <= 1e-2f) return false; // reject null-island
    if (!IsReadableMem(reinterpret_cast<uintptr_t>(&pos), sizeof(Vec3))) return false;
    g_fnTeleport(&pos);
    return true;
}

// ---- Pointer chains ----
void* GetSessionDI() {
    void* game = nullptr; void* sess = nullptr;
    if (!g_gameBase || !SafeReadRaw(g_gameBase + RVA_GAME_GLOBAL_GAMEDI, &game, sizeof(game)) || !IsPtr(game)) return nullptr;
    if (!Rd(game, 0x540, sess) || !IsPtr(sess)) return nullptr;
    return sess;
}
void* GetLogicalLevel() {
    void* sess = GetSessionDI(); void* lvl = nullptr;
    if (!sess || !Rd(sess, 0x48, lvl) || !IsPtr(lvl)) return nullptr;
    return lvl;
}
void* GetLocalPlayer() {
    void* sess = GetSessionDI(); void* lc = nullptr; void* sentinel = nullptr; void* player = nullptr;
    if (!sess || !Rd(sess, 0xB8, lc) || !IsPtr(lc)) return nullptr;
    if (!Rd(lc, 0x50, sentinel) || !sentinel) return nullptr;
    if (!Rd(lc, 0x58, player) || !IsPtr(player)) return nullptr;
    return player;
}
bool CallWalkGetter(uintptr_t fnAddr, void* pb, void*& outWalk) {
    if (!IsPtr(reinterpret_cast<void*>(fnAddr)) || !IsPtr(pb)) return false;
    using FnGetWalk = void* (__fastcall*)(void*);
    outWalk = reinterpret_cast<FnGetWalk>(fnAddr)(pb);
    return true;
}
void* GetActorWalk(void* actor) {
    if (!IsPtr(actor) || !g_fnPhysicsBind) return nullptr;
    void* pb = CallPhysicsBind(reinterpret_cast<uint8_t*>(actor) + 0x18);
    void* vtbl = nullptr; uintptr_t fnWalk = 0; void* walk = nullptr;
    if (!IsPtr(pb) || !Rd(pb, 0, vtbl) || !IsPtr(vtbl)) return nullptr;
    if (!Rd(vtbl, 0xB0, fnWalk) || !IsPtr(reinterpret_cast<void*>(fnWalk))) return nullptr;
    if (!CallWalkGetter(fnWalk, pb, walk) || !IsPtr(walk)) return nullptr;
    return walk;
}

bool RayBlocked(void* player, const Vec3& from, const Vec3& to, bool& outBlocked) {
    outBlocked = false;
    if (!IsPtr(player) || !g_fnRaytest) return false;
    return CallRaytest(reinterpret_cast<uint8_t*>(player) + 0x28, &from, &to,
                       reinterpret_cast<uint8_t*>(player) + 0x18, outBlocked);
}

void MaintainFallImmunity() {
    void* di = g_fallDI.load(std::memory_order_relaxed);
    if (!di) return;
    const ULONGLONG dl = g_fallDeadlineMs.load(std::memory_order_relaxed);
    if (dl == 0 || GetTickCount64() >= dl) {
        g_fallDI.store(nullptr, std::memory_order_relaxed);
        return;
    }
    const uint32_t z32 = 0; const uint8_t z8 = 0;
    Wr(di, 0x1020, z32);
    Wr(di, 0x1025, z8);
}

} // namespace

bool Init() {
    HMODULE hEng  = GetModuleHandleA("engine_x64_rwdi.dll");
    HMODULE hGame = GetModuleHandleA("gamedll_x64_rwdi.dll");
    if (!hEng || !hGame) return false;
    g_gameBase      = reinterpret_cast<uintptr_t>(hGame);
    g_fnRaytest     = reinterpret_cast<FnRaytest>(GetProcAddress(hEng, "?Raytest@IGSObject@@QEAA_NEAEBVvec3@@0GPEAVIControlObject@@IIH@Z"));
    g_fnPhysicsBind = reinterpret_cast<FnPhysicsBind>(GetProcAddress(hEng, "?PhysicsBind@IControlObject@@QEAAPEAVIPhysicsBind@@XZ"));
    g_fnTeleport    = reinterpret_cast<FnTeleport>(g_gameBase + RVA_GAME_PLAYER_TELEPORT);
    g_inited = (g_fnRaytest && g_fnPhysicsBind);
    return g_inited;
}

bool ReadMapWaypoint(WaypointInfo& out) {
    out = WaypointInfo{};
    void* lvl = GetLogicalLevel(); void* lp = nullptr;
    if (!lvl || !Rd(lvl, 0x9D8, lp) || !IsPtr(lp)) return false;
    uint8_t vis = 0; Vec3 pos{};
    if (!Rd(lp, 0x8C0, vis) || !Rd(lp, 0x8C4, pos)) return false;
    if (vis != 0 && std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z)) {
        out.visible = true;
        out.pos = pos;
    }
    return true;
}

bool IsLevelTransitioning() {
    void* lvl = GetLogicalLevel(); void* repl = nullptr; uint8_t canChange = 0;
    if (!lvl || !Rd(lvl, 0xA40, repl) || !IsPtr(repl) || !Rd(repl, 0x28, canChange)) return true;
    return canChange == 0; // ReplData+0x28 == 0 -> transition/cutscene active (0x4B52AC gate)
}

bool RaycastWorld(const Vec3& from, const Vec3& to, RayHit& outHit) {
    outHit = RayHit{};
    void* player = GetLocalPlayer();
    if (!player) return false;
    Vec3 d{to.x - from.x, to.y - from.y, to.z - from.z};
    float len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (!std::isfinite(len) || len < 0.1f) return false;
    Vec3 u{d.x / len, d.y / len, d.z / len};
    const float startT = std::min(0.45f, len * 0.25f);
    Vec3 startPt{from.x + u.x * startT, from.y + u.y * startT, from.z + u.z * startT};
    Vec3 farPt{to.x, to.y, to.z};
    bool blocked = false;
    if (!RayBlocked(player, startPt, farPt, blocked) || !blocked) return false;
    float lo = startT, hi = len;
    for (int i = 0; i < 14; ++i) {
        float mid = 0.5f * (lo + hi);
        Vec3 probe{from.x + u.x * mid, from.y + u.y * mid, from.z + u.z * mid};
        if (!RayBlocked(player, startPt, probe, blocked)) return false;
        if (blocked) hi = mid; else lo = mid;
    }
    outHit.hit  = true;
    outHit.dist = lo;
    outHit.pos  = {from.x + u.x * lo, from.y + u.y * lo, from.z + u.z * lo};
    return true;
}

bool SnapToGround(const Vec3& approxPos, float upDist, float downDist, Vec3& outGround) {
    void* player = GetLocalPlayer();
    if (!player) return false;
    float up = std::max(0.05f, upDist);
    float dn = std::max(0.5f, downDist);

    // Downward binary search from topY over `range` metres; +0.06m skin on the hit.
    auto scanDown = [&](float topY, float range) -> bool {
        Vec3 startPt{approxPos.x, topY, approxPos.z};
        Vec3 endPt{approxPos.x, topY - range, approxPos.z};
        bool blocked = false;
        if (!RayBlocked(player, startPt, endPt, blocked) || !blocked) return false;
        float lo = 0.0f, hi = range;
        for (int i = 0; i < 12; ++i) {
            float mid = 0.5f * (lo + hi);
            Vec3 probe{approxPos.x, topY - mid, approxPos.z};
            if (!RayBlocked(player, startPt, probe, blocked)) return false;
            if (blocked) hi = mid; else lo = mid;
        }
        outGround = {approxPos.x, (topY - hi) + 0.06f, approxPos.z};
        return true;
    };

    // Dense high-rise / indoor markers: a full up-scan (e.g. +140m) starts above nearby
    // rooftops and snaps onto them. Probe gently first: +12m up, 45m down window.
    if (up > 30.0f) {
        float probeTop = approxPos.y + 12.0f;
        bool blocked = false;
        Vec3 probeUpEnd{approxPos.x, probeTop, approxPos.z};
        if (RayBlocked(player, approxPos, probeUpEnd, blocked) && blocked) {
            // keep the probe start below any ceiling directly above the marker
            float lo = 0.0f, hi = 12.0f;
            for (int i = 0; i < 6; ++i) {
                float mid = 0.5f * (lo + hi);
                Vec3 probe{approxPos.x, approxPos.y + mid, approxPos.z};
                if (!RayBlocked(player, approxPos, probe, blocked)) break;
                if (blocked) hi = mid; else lo = mid;
            }
            probeTop = approxPos.y + std::max(0.05f, lo - 0.12f);
        }
        if (scanDown(probeTop, probeTop - (approxPos.y - 33.0f))) return true; // hit: use it
    }

    // Full (upDist, downDist) fallback scan with ceiling clamp.
    float topY = approxPos.y + up;
    bool blocked = false;
    Vec3 upEnd{approxPos.x, topY, approxPos.z};
    if (RayBlocked(player, approxPos, upEnd, blocked) && blocked) {
        float lo = 0.0f, hi = up;
        for (int i = 0; i < 6; ++i) {
            float mid = 0.5f * (lo + hi);
            Vec3 probe{approxPos.x, approxPos.y + mid, approxPos.z};
            if (!RayBlocked(player, approxPos, probe, blocked)) break;
            if (blocked) hi = mid; else lo = mid;
        }
        topY = approxPos.y + std::max(0.05f, lo - 0.12f);
    }
    return scanDown(topY, (topY - approxPos.y) + dn);
}

// ---------------------------------------------------------------------------
// ResolveWaypointGround — staged ground resolution for streamed chunks.
//
// The map waypoint Y is a coarse heightmap sample: it may sit deep inside a
// building cavity, on a roof, on a cliff face, or far BELOW the real road
// surface (e.g. Countryside wp=(138.0,41.0,-1106.9): the real road surface is
// at y=74.0m while the coarse marker says y=41.0m and the under-terrain shell
// sits at y=19.3m, 1145m away from the origin).
//
// The old implementation snapped to the FIRST solid below a ceiling-clamped
// scan, so an under-terrain cavity (or any lower shell) hijacked the result
// and the player landed ~55m under the road. Resolution is now staged:
//
//   Step A (sky-first unclamped sweep): find the TOP surface of the column.
//           Pass 1: skyTop1 = max(wp.y+180, 260), range = skyTop1-(wp.y-160)
//           Pass 2: skyTop2 = max(wp.y+320, 450), range = skyTop2-(wp.y-220)
//   Step B (strict indoor floor): accept a local hit ONLY when it is within
//           +/-5m of the coarse marker, has 1.7m of headroom, and sits under a
//           REAL ceiling 2.8..14m above it with SOLID overhead cover. The
//           local scan stops at wp.y-12m so it can never reach a distant
//           under-terrain shell.
//   Step C (sky surface / sealed interior): fall back to the sky hit, or to
//           the original ceiling-clamped scan when the level has no sky.
// ---------------------------------------------------------------------------
bool ResolveWaypointGround(const Vec3& wp, Vec3& outGround) {
    void* player = GetLocalPlayer();
    if (!player) return false;
    if (!std::isfinite(wp.x) || !std::isfinite(wp.y) || !std::isfinite(wp.z)) return false;

    // Binary-search the topmost surface strictly below `topY` within `range`.
    // `outHitY` receives the RAW hit height (no skin applied here).
    // hi < 0.05f => the start point itself is buried inside the solid => NOT a
    // ground hit; the caller must retry from a higher start point.
    auto scanDownRaw = [&](float topY, float range, float& outHitY) -> bool {
        if (!std::isfinite(topY) || !std::isfinite(range) || range < 0.5f) return false;
        Vec3 startPt{wp.x, topY, wp.z};
        Vec3 endPt{wp.x, topY - range, wp.z};
        bool blocked = false;
        if (!RayBlocked(player, startPt, endPt, blocked) || !blocked) return false;
        float lo = 0.0f, hi = range;
        for (int i = 0; i < 12; ++i) {
            const float mid = 0.5f * (lo + hi);
            Vec3 probe{wp.x, topY - mid, wp.z};
            if (!RayBlocked(player, startPt, probe, blocked)) return false;
            if (blocked) hi = mid; else lo = mid;
        }
        if (hi < 0.05f) return false; // start point is inside the solid -> keep scanning higher
        outHitY = topY - hi;
        return true;
    };

    // Free headroom probe: is the 1.7m column directly above `groundY` empty?
    auto hasHeadroom = [&](float groundY) -> bool {
        if (!std::isfinite(groundY)) return false;
        bool blocked = false;
        const Vec3 from{ wp.x, groundY + 0.35f, wp.z };
        const Vec3 to{ wp.x, groundY + 2.05f, wp.z };
        if (!RayBlocked(player, from, to, blocked)) return false;
        return !blocked;
    };

    // ---- Step A: sky-first, ceiling-clamp-free top surface sweep -----------
    // The first solid below a high start point is the topmost walkable
    // surface of the column (road deck, bridge deck, rooftop, terrain shell).
    float skyHitY = 0.0f;
    bool  hasSky  = false;
    {
        const float skyTop1  = std::max(wp.y + 180.0f, 260.0f);
        const float skyRange1 = skyTop1 - (wp.y - 160.0f);
        if (scanDownRaw(skyTop1, skyRange1, skyHitY)) {
            hasSky = true;
        } else {
            // Pass 2: the marker sits inside an ultra-tall mountain / bridge
            // stack whose summit is above pass 1's start point.
            const float skyTop2  = std::max(wp.y + 320.0f, 450.0f);
            const float skyRange2 = skyTop2 - (wp.y - 220.0f);
            if (scanDownRaw(skyTop2, skyRange2, skyHitY)) hasSky = true;
        }
    }

    // ---- Step B: strict indoor floor validation ----------------------------
    // Never let an under-terrain cavity hijack the sky surface: a local hit is
    // only trusted when it really looks like the floor of the level the marker
    // belongs to (close to the marker, with headroom, under a solid ceiling).
    if (hasSky) {
        const float seedY   = wp.y + 3.0f;   // probe slightly above the coarse marker height
        const float upDist  = 14.0f;         // ceiling search window above the seed
        float       localTopY = seedY + upDist;
        bool blocked = false;
        const Vec3 seedPt{ wp.x, seedY, wp.z };
        const Vec3 upEnd{ wp.x, localTopY, wp.z };
        if (RayBlocked(player, seedPt, upEnd, blocked) && blocked) {
            // Highest ceiling-free point above the marker, 0.12m below it.
            float lo = 0.0f, hi = upDist;
            for (int i = 0; i < 6; ++i) {
                const float mid = 0.5f * (lo + hi);
                const Vec3 probe{ wp.x, seedY + mid, wp.z };
                if (!RayBlocked(player, seedPt, probe, blocked)) break;
                if (blocked) hi = mid; else lo = mid;
            }
            localTopY = seedY + std::max(0.05f, lo - 0.12f);
        }
        // Scan down ONLY to wp.y - 12.0m: reaching further would fall into a
        // distant under-terrain shell (the 19.3m shell of the Countryside case).
        const float localBottom = wp.y - 12.0f;
        float localHitY = 0.0f;
        if (scanDownRaw(localTopY, localTopY - localBottom, localHitY)) {
            bool ok = (localHitY >= wp.y - 5.0f && localHitY <= wp.y + 5.0f); // (1) near the marker
            if (ok) ok = hasHeadroom(localHitY);                              // (2) walkable space
            if (ok) {                                                        // (3) hasSky
                const float gap = skyHitY - localHitY;                        // (4) ceiling clearance
                ok = (gap >= 2.8f && gap <= 14.0f);
            }
            if (ok) {                                                        // (5) solid ceiling above
                bool ceilBlocked = false;
                const Vec3 cFrom{ wp.x, localHitY + 1.0f, wp.z };
                const Vec3 cTo{ wp.x, skyHitY - 0.15f, wp.z };
                ok = RayBlocked(player, cFrom, cTo, ceilBlocked) && ceilBlocked;
            }
            if (ok) {
                outGround = { wp.x, localHitY + 0.10f, wp.z };
                return true;
            }
        }
    }

    // ---- Step C: sky surface, or closed-interior fallback -------------------
    if (hasSky) {
        const float skin = hasHeadroom(skyHitY) ? 0.15f : 0.25f;
        outGround = { wp.x, skyHitY + skin, wp.z };
        return true;
    }

    // No sky hit at all (sealed interior level): fall back to the original
    // ceiling-clamped local scan so indoor markers still resolve.
    {
        const float seedY = wp.y + 3.0f;
        const float upDist = 25.0f;
        float topY = seedY + upDist;
        bool blocked = false;
        const Vec3 seedPt{ wp.x, seedY, wp.z };
        const Vec3 upEnd{ wp.x, topY, wp.z };
        if (RayBlocked(player, seedPt, upEnd, blocked) && blocked) {
            float lo = 0.0f, hi = upDist;
            for (int i = 0; i < 6; ++i) {
                const float mid = 0.5f * (lo + hi);
                const Vec3 probe{ wp.x, seedY + mid, wp.z };
                if (!RayBlocked(player, seedPt, probe, blocked)) break;
                if (blocked) hi = mid; else lo = mid;
            }
            topY = seedY + std::max(0.05f, lo - 0.12f);
        }
        const float fbBottom = wp.y - 65.0f;
        float fbHitY = 0.0f;
        if (scanDownRaw(topY, topY - fbBottom, fbHitY)) {
            outGround = { wp.x, fbHitY + 0.10f, wp.z };
            return true;
        }
    }
    return false;
}

bool CheckForwardClearance(const Vec3& eyePos, const Vec3& fwdXZ, float maxDist, float& outHitDist) {
    MaintainFallImmunity();
    outHitDist = maxDist;
    float l = std::sqrt(fwdXZ.x * fwdXZ.x + fwdXZ.z * fwdXZ.z);
    if (!std::isfinite(l) || l < 1e-5f || !std::isfinite(maxDist) || maxDist <= 0.1f) return false;
    Vec3 to{eyePos.x + fwdXZ.x / l * maxDist, eyePos.y, eyePos.z + fwdXZ.z / l * maxDist};
    RayHit hit{};
    if (RaycastWorld(eyePos, to, hit)) outHitDist = hit.dist; // clear path keeps maxDist
    return true;
}

bool TeleportPlayer(void* playerDI, const Vec3& pos) {
    if (!g_inited || !IsPtr(playerDI)) return false;
    if (!CallTeleport(pos)) return false; // finite + non-degenerate target checked inside
    // Kill residual fall velocity so the portal exit does not sling the player (walk+0x370/+0x394).
    void* walk = GetActorWalk(playerDI);
    if (walk) {
        const Vec3 zero{0.0f, 0.0f, 0.0f};
        Wr(walk, 0x370, zero);
        Wr(walk, 0x394, zero);
    }
    // Zero fall-damage flags directly (no hooks): playerDI+0x1020 (u32), +0x1025 (u8).
    const uint32_t z32 = 0; const uint8_t z8 = 0;
    Wr(playerDI, 0x1020, z32);
    Wr(playerDI, 0x1025, z8);
    return true;
}

void GrantFallImmunity(void* playerDI, float durationSec) {
    if (!IsPtr(playerDI) || !std::isfinite(durationSec) || durationSec <= 0.0f) return;
    g_fallDI.store(playerDI, std::memory_order_relaxed);
    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(durationSec * 1000.0f);
    // Only ever extend the active window: a shorter call must not shrink it.
    const ULONGLONG cur = g_fallDeadlineMs.load(std::memory_order_relaxed);
    if (deadline > cur) g_fallDeadlineMs.store(deadline, std::memory_order_relaxed);
    const uint32_t z32 = 0; const uint8_t z8 = 0;
    Wr(playerDI, 0x1020, z32);
    Wr(playerDI, 0x1025, z8);
}

bool IsFallImmune(void* playerDI) {
    const ULONGLONG dl = g_fallDeadlineMs.load(std::memory_order_relaxed);
    if (dl == 0 || GetTickCount64() >= dl) return false;
    if (!IsPtr(playerDI)) return false;
    void* target = g_fallDI.load(std::memory_order_relaxed);
    if (playerDI != target && playerDI != GetLocalPlayer()) return false;
    // Mirror CalcFallDmg early state clear before skipping the damage roll.
    const uint8_t z8 = 0; const uint32_t z32 = 0;
    Wr(playerDI, 0x1025, z8);
    Wr(playerDI, 0x1020, z32);
    return true;
}

bool IsPlayerOnGround(void* playerDI) {
    MaintainFallImmunity();
    void* walk = GetActorWalk(playerDI);
    if (!walk) return true;
    void* wVtbl = nullptr; uintptr_t fnAir = 0;
    if (!Rd(walk, 0, wVtbl) || !IsPtr(wVtbl)) return true;
    if (!Rd(wVtbl, 0x468, fnAir) || !IsPtr(reinterpret_cast<void*>(fnAir))) return true;
    bool inAir = false;
    if (!CallIsInAir(walk, fnAir, inAir)) return true;
    return !inAir;
}

} // namespace YamatoPortalEngine