#pragma once

// Steam DL1 1.55 only. All exported operations are guarded against SEH faults.
// Call world-mutating/query operations on the game main thread.
namespace YamatoPortalEngine {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct WaypointInfo {
    bool visible = false;
    Vec3 pos{};
};

struct RayHit {
    bool hit = false;
    Vec3 pos{};
    float dist = 0.0f;
};

bool Init();
bool ReadMapWaypoint(WaypointInfo& out);
bool IsLevelTransitioning();
bool RaycastWorld(const Vec3& from, const Vec3& to, RayHit& outHit);
bool SnapToGround(const Vec3& approxPos, float upDist, float downDist, Vec3& outGround);
// 1:1 port of dl1-agent-debug's ResolveWaypointGroundPos (player_commands.cpp:228).
// Two tiers: (1) local indoor / near-ground snap with a ceiling clamp, (2) a
// high-altitude vertical sweep with NO ceiling clamp that lands on rooftops,
// cliffs and building cavities. Returns false when no ground could be found
// (far chunk not streamed in yet).
bool ResolveWaypointGround(const Vec3& wp, Vec3& outGround);
bool CheckForwardClearance(const Vec3& eyePos, const Vec3& fwdXZ,
                           float maxDist, float& outHitDist);
bool TeleportPlayer(void* playerDI, const Vec3& pos);
void GrantFallImmunity(void* playerDI, float durationSec);
// True while the granted fall-immunity window is active for the given player.
// The caller (PlayerDI::CalcFallDmg detour) must skip the damage roll and
// clear the early-state fields (+0x1025 / +0x1020) exactly like the game does.
bool IsFallImmune(void* playerDI);
bool IsPlayerOnGround(void* playerDI);

} // namespace YamatoPortalEngine
