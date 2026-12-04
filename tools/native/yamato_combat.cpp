#include "yamato_combat.h"
#include "audio_mixer.h"
#include "chain_detour.h"
#include "config.h"
#include "yamato_renderer.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace {

// =========================================================================
// Verified RVAs in gamedll_x64_rwdi.dll & engine_x64_rwdi.dll (Steam 1.55 x64)
// =========================================================================
constexpr uintptr_t RVA_ENGINE_ANIM_UPDATE     = 0x000DF280; // AnimTrackInstance::Update(self, dt)
constexpr uintptr_t RVA_GAME_GLOBAL_GAMEDI     = 0x01C16348; // CGame*
constexpr uintptr_t RVA_GAME_GLOBAL_MENULEVEL  = 0x01C16470; // CMenuLevel* (+0xA98 activeMenuScreenId, +0xAA0 overlayScreenId, +0xA8C EMenuState, +0xAA4 mode)
constexpr uintptr_t RVA_GAME_GLOBAL_ENGRES     = 0x01C11A70; // IEngine resource manager
constexpr uintptr_t RVA_GAME_IAT_FREE          = 0x0137A3D0; // free()
constexpr uintptr_t RVA_GAME_IAT_SET_VISIBLE   = 0x0137C500; // IUIControl::SetVisible
constexpr uintptr_t RVA_GAME_SPATIAL_SPHERE    = 0x00121E90; // SpatialMgr::QuerySphere
constexpr uintptr_t RVA_GAME_APPLY_SHOCKWAVE   = 0x00DC7190; // ApplyShockwaveHit(wmc, target, desc, mul, origin)
constexpr uintptr_t RVA_GAME_START_STEP_MOVE   = 0x00D45B90; // PlayerMovement::StartStepMove

constexpr uintptr_t RVA_GAME_WMC_ON_ACTION     = 0x00DB3720; // WeaponMeleeController::OnAction
constexpr uintptr_t RVA_GAME_WMC_SET_CUR_ATK   = 0x00DBD5C0; // WeaponMeleeController::SetCurrentAttack
constexpr uintptr_t RVA_GAME_WMC_ATTACK_DUR    = 0x00DB89F0; // WeaponMeleeController::GetAttackDuration
constexpr uintptr_t RVA_GAME_WMC_SETUP_HITWIN  = 0x00DC9320; // WeaponMeleeController::SetupHitWindow
constexpr uintptr_t RVA_GAME_WTC_ON_ACTION     = 0x00DD1120; // WeaponThrowController::OnAction

constexpr uintptr_t RVA_GAME_GET_MELEE_DMG     = 0x00BB8330; // PlayerDI::GetMeleeDamage
constexpr uintptr_t RVA_GAME_DECREASE_COND     = 0x006EAEF0; // InventoryItem::DecreaseCondition
constexpr uintptr_t RVA_GAME_DURABILITY_LOSS   = 0x00BB93A0; // PlayerDI::GetWeaponDurabilityLoss
constexpr uintptr_t RVA_GAME_CRAFTING_SLOTS0   = 0x007472C0; // ItemDescWithContext::GetCraftingSlots0
constexpr uintptr_t RVA_GAME_ITEM_GET_DAMAGE   = 0x00743EE0; // ItemDescWithContext::GetDamage
constexpr uintptr_t RVA_GAME_CTX_VTABLE        = 0x01563750; // ItemDescWithContext vtable
constexpr uintptr_t RVA_GAME_CTX_GET_NAME      = 0x0074AA60; // ItemDescWithContext::GetName
constexpr uintptr_t RVA_GAME_GET_SKILL_MODS    = 0x004298A0; // GetItemSkillMultipliers
constexpr uintptr_t RVA_GAME_GET_EQUIPPED_ITEM = 0x00BA7BF0; // PlayerDI::GetEquippedItem
constexpr uintptr_t RVA_GAME_CRAFT_ITEM        = 0x0037BDC0; // CraftItem (7 args!)
constexpr uintptr_t RVA_GAME_HUD_ENEMY_HP      = 0x005D0740; // CHudEnemyHpItem::Update

constexpr uintptr_t RVA_GAME_SLOT_BOUNDS_LOOP1 = 0x00BB5811;
constexpr uintptr_t RVA_GAME_SLOT_BOUNDS_LOOP2 = 0x00BB5961;

// Action IDs
constexpr int ACT_WEAPON_THROW      = 0x12;
constexpr int ACT_ROPE_THROW        = 0x21;
constexpr int ACT_GROUND_POUND      = 0x23;
constexpr int ACT_CHANGE_TARGET     = 0x43;
constexpr int ACT_ATTACK            = 0x44;
constexpr int ACT_CHARGE_ATTACK     = 0x45;
constexpr int ACT_WEAPON_ZOOM       = 0x8B;
constexpr int ACT_ATTACK_TRIGGER_R  = 0x9F;
constexpr int ACT_ATTACK_TRIGGER_L  = 0xA0;
constexpr int ACT_ZOMBIE_MELEE      = 0xD4;
constexpr int ACT_WEAPON_AIM_TOGGLE = 0x114;

// Function pointer typedefs
using FnLevelGetFXManager   = void*       (__fastcall*)(void* level);
using FnGetActiveCamera     = void*       (__fastcall*)(void* level);
using FnGetCombinedMatrix   = const Mtx44*(__fastcall*)(void* cam);
using FnGetCamVec           = Vec3*       (__fastcall*)(void* cam, Vec3* out);
using FnCtrlGetWorldPos     = Vec3*       (__fastcall*)(void* ctrlObj, Vec3* out);
using FnCtrlSetWorldPos     = void        (__fastcall*)(void* ctrlObj, const Vec3* pos);
using FnCtrlPhysicsBind     = void*       (__fastcall*)(void* ctrlObj);
using FnGetPhysicsRagdoll   = void*       (__fastcall*)(void* ragCfg);
using FnSetDontApplyAnim    = void        (__fastcall*)(void* modelObj, bool freeze);
using FnRaytest             = bool        (__fastcall*)(void* gsObj, uint8_t flags, const Vec3* from,
                                                        const Vec3* to, uint16_t mask, void* ignoreObj,
                                                        uint32_t f1, uint32_t f2, int f3);
using FnTakeDamage          = void        (__fastcall*)(void* ctrlObj, const void* dmgInfo);
using FnSetVisible          = void        (__fastcall*)(void* uiObj, bool vis);

using FnSpatialSphere       = void        (__fastcall*)(void* spatialMgr, int mask, const float* sphere4, TtlPtrVec* out);
using FnApplyShockwaveHit   = void        (__fastcall*)(void* wmc, void* target, void* desc, float dmgMul, const Vec3* origin);
using FnStartStepMove       = void        (__fastcall*)(void* moveCtrl, const float spd[2], const float dist[2],
                                                        float dur, uint8_t forceRestart, const Vec3* dir);
using FnWmcSetCurrentAttack = void        (__fastcall*)(void* wmc, int32_t attackType, bool flagR8);
using FnWmcOnAction         = void        (__fastcall*)(void* wmc, int actionId, float value);
using FnWtcOnAction         = void        (__fastcall*)(void* wtc, int actionId, float value);
using FnWmcGetAttackDur     = float       (__fastcall*)(void* wmc);
using FnWmcSetupHitWin      = void        (__fastcall*)(void* wmc, int attackType);
using FnAnimUpdate          = void        (__fastcall*)(AnimTrackInstance* self, float dt);

using FnGetEquippedItem     = void*       (__fastcall*)(void* player, int slot);
using FnGetMeleeDamage      = float       (__fastcall*)(void* player, float baseDmg, void* weapon, void* unk3, float unk4);
using FnDecreaseCondition   = void        (__fastcall*)(void* invItem, float amount);
using FnDurabilityLoss      = float       (__fastcall*)(void* player, void* itemInfo, float baseLoss);
using FnCraftingSlots0      = int         (__fastcall*)(void* desc);
using FnItemGetDamage       = float       (__fastcall*)(void* desc);
using FnCraftItem           = int         (__fastcall*)(void* a1, void* baseItem, void* planDesc,
                                                        void* player, void* a5, uint64_t a6, void** outCreated);
using FnHudEnemyHpUpdate    = void        (__fastcall*)(void* item, void* enemy, float curHP, float maxHP,
                                                        float curArmor, float maxArmor, int level);

using FnItemGetColor        = int         (__fastcall*)(void*);
using FnItemGetForce        = float       (__fastcall*)(void*);
using FnItemGetDmgType      = int         (__fastcall*)(void*);
using FnItemGetUpLift       = float       (__fastcall*)(void*);

// Module bases & resolved exports
uintptr_t g_engineBase = 0;
uintptr_t g_gameBase   = 0;

FnLevelGetFXManager   g_fnGetFXManager     = nullptr;
FnGetActiveCamera     g_fnGetActiveCamera  = nullptr;
FnGetCombinedMatrix   g_fnGetCombinedMtx   = nullptr;
FnGetCamVec           g_fnGetCamPos        = nullptr;
FnGetCamVec           g_fnGetCamFwd        = nullptr;
FnGetCamVec           g_fnGetCamLeft       = nullptr;
FnCtrlGetWorldPos     g_fnCtrlGetWorldPos  = nullptr;
FnCtrlSetWorldPos     g_fnCtrlSetWorldPos  = nullptr;
FnCtrlPhysicsBind     g_fnCtrlPhysicsBind  = nullptr;
FnGetPhysicsRagdoll   g_fnGetPhysicsRagdoll= nullptr;
FnSetDontApplyAnim    g_fnSetDontApplyAnim = nullptr;
FnRaytest             g_fnRaytest          = nullptr;
FnSetVisible          g_fnSetVisible       = nullptr;

FnSpatialSphere       g_fnSpatialSphere    = nullptr;
FnApplyShockwaveHit   g_fnApplyShockwave   = nullptr;
FnStartStepMove       g_fnStartStepMove    = nullptr;
FnWmcSetCurrentAttack g_fnSetCurrentAttack = nullptr;
FnGetEquippedItem     g_fnGetEquippedItem  = nullptr;

// Chainable detours
ChainDetour64 g_detWmcOnAction;
ChainDetour64 g_detWtcOnAction;
ChainDetour64 g_detWmcAttackDur;
ChainDetour64 g_detWmcSetupHitWin;
ChainDetour64 g_detAnimUpdate;
ChainDetour64 g_detMeleeDmg;
ChainDetour64 g_detDecreaseCond;
ChainDetour64 g_detDurabilityLoss;
ChainDetour64 g_detCraftingSlots0;
ChainDetour64 g_detItemGetDamage;
ChainDetour64 g_detCraftItem;
ChainDetour64 g_detHudEnemyHp;
ChainDetour64 g_detTakeDamage;

// VTable hooks (chained safely after avifil32.dll)
void**           g_ctxVtbl              = nullptr;
FnItemGetColor   g_origItemGetColor     = nullptr;
FnItemGetDmgType g_origItemGetDmgType   = nullptr;
FnItemGetForce   g_origItemGetForce     = nullptr;
FnItemGetUpLift  g_origItemGetUpLift    = nullptr;
bool             g_ctxVtblHooked        = false;
std::atomic<bool> g_inTick{false};

bool g_slotLoop1PatchedByUs = false;
bool g_slotLoop2PatchedByUs = false;

static const uint8_t kOrigSlotBounds1[11]  = {0x66,0x41,0x3B,0x7D,0x20,0x0F,0x8F,0xA2,0x00,0x00,0x00};
static const uint8_t kPatchSlotBounds1[11] = {0x3B,0x7D,0xF0,0x66,0x90,0x0F,0x83,0xA2,0x00,0x00,0x00};
static const uint8_t kOrigSlotBounds2[14]  = {0x66,0x41,0x3B,0xBD,0x00,0x02,0x00,0x00,0x0F,0x8F,0x83,0x00,0x00,0x00};
static const uint8_t kPatchSlotBounds2[14] = {0x3B,0x7D,0xF0,0x0F,0x1F,0x44,0x00,0x00,0x0F,0x83,0x83,0x00,0x00,0x00};

// =========================================================================
// Math & Safe Pointer Helpers
// =========================================================================
inline bool IsValidPtr(const void* p) {
    uintptr_t v = reinterpret_cast<uintptr_t>(p);
    return v >= 0x10000ULL && v < 0x00007FFFFFFFFFFFULL;
}

inline bool IsReadablePtr(const void* p, size_t bytes = sizeof(void*)) {
    if (!IsValidPtr(p)) return false;
    return IsBadReadPtr(p, static_cast<UINT_PTR>(bytes)) == 0;
}

inline Vec3 VAdd(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 VSub(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 VMul(const Vec3& a, float s)       { return {a.x * s, a.y * s, a.z * s}; }
inline float VDot(const Vec3& a, const Vec3& b){ return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 VCross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float VLen(const Vec3& a) { return std::sqrt(VDot(a, a)); }
inline Vec3 VNorm(const Vec3& a, const Vec3& fallback = {0.0f, 0.0f, 1.0f}) {
    float l = VLen(a);
    return (l > 1e-5f) ? VMul(a, 1.0f / l) : fallback;
}

double GetNowSec() {
    static LARGE_INTEGER freq{};
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) / static_cast<double>(freq.QuadPart);
}

uint32_t g_rng = 0x9E3779B9u;
float RandRange(float lo, float hi) {
    uint32_t x = g_rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    g_rng = x;
    return lo + (static_cast<float>(x & 0xFFFFu) / 65535.0f) * (hi - lo);
}

// =========================================================================
// Audio Pool & Sound Bank Clips
// =========================================================================
PolyAudioPool g_audio;
struct SfxBank {
    PolyAudioPool::SoundClip slash1, slash2, slash3;
    PolyAudioPool::SoundClip notoShort, notoFull, chargePing;
    PolyAudioPool::SoundClip jcNormal, jjc00, jjc01, jjc02, spaceShatter;
    PolyAudioPool::SoundClip rapidSlash, rapidMulti, upperSlash, voidSlash, aerialCleave;
    PolyAudioPool::SoundClip mirageSpawn, mirageShot, miragePierce;
    PolyAudioPool::SoundClip spiralAppear, spiralShatter;
    PolyAudioPool::SoundClip blisterAppear, blisterVolley;
    PolyAudioPool::SoundClip stormAppear, stormVolley;
    PolyAudioPool::SoundClip rainAppear, rainVolley, rainPin;
} g_sfx;

void LoadAllSfx() {
    g_audio.Init(16);
    auto loadOne = [](const char* file, PolyAudioPool::SoundClip& dst) {
        char p[MAX_PATH] = {};
        std::snprintf(p, sizeof(p), "%s\\sfx\\%s", g_modDir, file);
        return PolyAudioPool::LoadWav44kStereo(p, dst);
    };
    int ok = 0;
    ok += loadOne("yamato_slash_1.wav",           g_sfx.slash1) ? 1 : 0;
    ok += loadOne("yamato_slash_2.wav",           g_sfx.slash2) ? 1 : 0;
    ok += loadOne("yamato_slash_3.wav",           g_sfx.slash3) ? 1 : 0;
    ok += loadOne("yamato_noto_short.wav",        g_sfx.notoShort) ? 1 : 0;
    ok += loadOne("yamato_noto_full.wav",         g_sfx.notoFull) ? 1 : 0;
    ok += loadOne("yamato_charge_ping.wav",       g_sfx.chargePing) ? 1 : 0;
    ok += loadOne("yamato_jc_normal.wav",         g_sfx.jcNormal) ? 1 : 0;
    ok += loadOne("yamato_jjc_00.wav",            g_sfx.jjc00) ? 1 : 0;
    ok += loadOne("yamato_jjc_01.wav",            g_sfx.jjc01) ? 1 : 0;
    ok += loadOne("yamato_jjc_02.wav",            g_sfx.jjc02) ? 1 : 0;
    ok += loadOne("yamato_space_shatter.wav",     g_sfx.spaceShatter) ? 1 : 0;
    ok += loadOne("yamato_rapid_slash.wav",       g_sfx.rapidSlash) ? 1 : 0;
    ok += loadOne("yamato_rapid_multihit.wav",    g_sfx.rapidMulti) ? 1 : 0;
    ok += loadOne("yamato_upper_slash.wav",       g_sfx.upperSlash) ? 1 : 0;
    ok += loadOne("yamato_void_slash.wav",        g_sfx.voidSlash) ? 1 : 0;
    ok += loadOne("yamato_aerial_cleave.wav",     g_sfx.aerialCleave) ? 1 : 0;
    ok += loadOne("mirage_spawn.wav",             g_sfx.mirageSpawn) ? 1 : 0;
    ok += loadOne("mirage_shot.wav",              g_sfx.mirageShot) ? 1 : 0;
    ok += loadOne("mirage_pierce.wav",            g_sfx.miragePierce) ? 1 : 0;
    ok += loadOne("mirage_spiral_appear.wav",     g_sfx.spiralAppear) ? 1 : 0;
    ok += loadOne("mirage_spiral_shatter.wav",    g_sfx.spiralShatter) ? 1 : 0;
    ok += loadOne("mirage_blistering_appear.wav", g_sfx.blisterAppear) ? 1 : 0;
    ok += loadOne("mirage_blistering_volley.wav", g_sfx.blisterVolley) ? 1 : 0;
    ok += loadOne("mirage_storm_appear.wav",      g_sfx.stormAppear) ? 1 : 0;
    ok += loadOne("mirage_storm_volley.wav",      g_sfx.stormVolley) ? 1 : 0;
    ok += loadOne("mirage_rain_appear.wav",       g_sfx.rainAppear) ? 1 : 0;
    ok += loadOne("mirage_rain_volley.wav",       g_sfx.rainVolley) ? 1 : 0;
    ok += loadOne("mirage_rain_pin.wav",          g_sfx.rainPin) ? 1 : 0;
    LogMsg("PolyAudioPool initialized: %d/28 Vergil SFX WAVs loaded", ok);
}

inline void PlaySfx(const PolyAudioPool::SoundClip& clip, float relVol = 1.0f, float pitch = 1.0f, int tag = 0) {
    g_audio.Play(clip, g_cfg.masterSfxVolume * relVol, pitch, tag);
}

// =========================================================================
// Engine Object Inspection Helpers
// =========================================================================
const TtlString* GetItemDescName(void* desc) {
    if (!IsReadablePtr(desc, 0x10)) return nullptr;
    void** vtbl = *reinterpret_cast<void***>(desc);
    if (!IsReadablePtr(vtbl, 0x1A0)) return nullptr;
    void* fnPtr = vtbl[0x198 / 8];
    if (!IsValidPtr(fnPtr)) return nullptr;
    // Mandatory null guard on ItemDescWithContext->m_InnerDesc (+0x8) per MOD-12!
    if (g_gameBase && reinterpret_cast<uintptr_t>(fnPtr) == (g_gameBase + RVA_GAME_CTX_GET_NAME)) {
        void* inner = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(desc) + 0x8);
        if (!IsValidPtr(inner)) return nullptr;
    }
    using FnGetName = const TtlString* (__fastcall*)(void*);
    const TtlString* s = reinterpret_cast<FnGetName>(fnPtr)(desc);
    if (!IsValidPtr(s) || !IsValidPtr(s->ptr) || s->len == 0 || s->len > 256) return nullptr;
    return s;
}

bool IsYamatoDesc(void* desc) {
    const TtlString* s = GetItemDescName(desc);
    return s && s->len == 11 && std::strncmp(s->ptr, "DMC5_Yamato", 11) == 0;
}

void* GetLocalPlayer() {
    if (!g_gameBase) return nullptr;
    void* gGame = *reinterpret_cast<void**>(g_gameBase + RVA_GAME_GLOBAL_GAMEDI);
    if (!IsReadablePtr(gGame, 0x548)) return nullptr;
    void* session = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(gGame) + 0x540);
    if (!IsReadablePtr(session, 0xC0)) return nullptr;
    void* mgr = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(session) + 0xB8);
    if (!IsReadablePtr(mgr, 0x60)) return nullptr;
    void* sentinel = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(mgr) + 0x50);
    if (!sentinel) return nullptr;
    void* player = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(mgr) + 0x58);
    return IsValidPtr(player) ? player : nullptr;
}

void* GetEquippedWeapon(void* player) {
    if (!IsValidPtr(player) || !g_fnGetEquippedItem) return nullptr;
    return g_fnGetEquippedItem(player, 0);
}

void* GetWmcOwnerPlayer(void* wmc) {
    if (!IsValidPtr(wmc)) return nullptr;
    void** vtbl = *reinterpret_cast<void***>(wmc);
    if (!IsValidPtr(vtbl) || !IsValidPtr(vtbl[4])) return nullptr;
    using FnGetOwner = void* (__fastcall*)(void*);
    return reinterpret_cast<FnGetOwner>(vtbl[4])(wmc);
}

bool GetActorPos(void* actor, Vec3& out) {
    if (!IsReadablePtr(actor, 0x20)) return false;
    void** vtbl = *reinterpret_cast<void***>(actor);
    if (!IsReadablePtr(vtbl, 0x278) || !IsValidPtr(vtbl[0x270 / 8])) return false;
    using FnPos = Vec3* (__fastcall*)(void*, Vec3*);
    Vec3 tmp{};
    Vec3* r = reinterpret_cast<FnPos>(vtbl[0x270 / 8])(actor, &tmp);
    if (!r || !std::isfinite(r->x)) return false;
    out = *r;
    return true;
}

bool GetEnemyHeadPos(void* enemy, Vec3& out) {
    if (!IsReadablePtr(enemy, 0x28)) return false;
    void* sub = reinterpret_cast<uint8_t*>(enemy) + 0x18;
    void** vtbl = *reinterpret_cast<void***>(sub);
    if (!IsReadablePtr(vtbl, 0x1D0) || !IsValidPtr(vtbl[0x1C8 / 8])) return GetActorPos(enemy, out);
    using FnHead = Vec3* (__fastcall*)(void*, Vec3*);
    Vec3 tmp{};
    Vec3* r = reinterpret_cast<FnHead>(vtbl[0x1C8 / 8])(sub, &tmp);
    if (!r || !std::isfinite(r->x)) return GetActorPos(enemy, out);
    out = *r;
    return true;
}

bool IsEnemyDead(void* enemy) {
    if (!IsReadablePtr(enemy, 0x360)) return true;
    void* sub = reinterpret_cast<uint8_t*>(enemy) + 0x350;
    void** vtbl = *reinterpret_cast<void***>(sub);
    if (!IsReadablePtr(vtbl, 0x48) || !IsValidPtr(vtbl[0x40 / 8])) return true;
    using FnDead = bool (__fastcall*)(void*);
    return reinterpret_cast<FnDead>(vtbl[0x40 / 8])(sub);
}

// Cache true static maxHP per enemy (populated from enemy->vcall[+0x148](-1) and Hook_HudEnemyHp_Update)
std::unordered_map<uintptr_t, float> g_enemyTrueMaxHp;

bool ReadEnemyHealth(void* enemy, float& curHP, float& maxHP) {
    if (!IsReadablePtr(enemy, 0xCF0)) return false;
    uintptr_t e = reinterpret_cast<uintptr_t>(enemy);
    uintptr_t hm = *reinterpret_cast<uintptr_t*>(e + 0xCE8);
    if (!IsReadablePtr(reinterpret_cast<const void*>(hm), 0x80)) return false;
    if (*reinterpret_cast<uintptr_t*>(hm + 0x40) != e) return false;
    if (*reinterpret_cast<float*>(hm + 0x4C) != 0.0f) return false;
    float c = *reinterpret_cast<float*>(hm + 0x78);
    if (!std::isfinite(c)) return false;
    c = std::max(0.0f, c);

    // Verified in gamedll 0x005CFF70..0x005CFF96 (CHudEnemyHpItem::Update caller):
    //   hm + 0x78 = curHP, hm + 0x7C = decaying HUD displayHP (NOT maxHP!),
    //   enemy->vcall[+0x148](enemy, -1) = TRUE static maxHP!
    float trueMax = 0.0f;
    void** vtbl = *reinterpret_cast<void***>(enemy);
    if (IsReadablePtr(vtbl, 0x150) && IsValidPtr(vtbl[0x148 / 8])) {
        using FnGetMaxHP = float (__fastcall*)(void*, int32_t);
        float v = reinterpret_cast<FnGetMaxHP>(vtbl[0x148 / 8])(enemy, -1);
        if (std::isfinite(v) && v > 1.0f && v < 1e7f) {
            trueMax = v;
        }
    }

    float cachedMax = 0.0f;
    auto it = g_enemyTrueMaxHp.find(e);
    if (it != g_enemyTrueMaxHp.end()) {
        cachedMax = it->second;
    }

    float m = std::max(trueMax, std::max(cachedMax, c));
    if (m <= 1.0f) {
        float disp = *reinterpret_cast<float*>(hm + 0x7C);
        if (std::isfinite(disp) && disp > 1.0f) m = disp;
    }
    if (!std::isfinite(m) || m <= 0.0f) return false;

    if (g_enemyTrueMaxHp.size() > 512) {
        g_enemyTrueMaxHp.clear();
    }
    g_enemyTrueMaxHp[e] = m;

    curHP = c;
    maxHP = m;
    return true;
}

bool IsHostileToPlayer(void* player, void* cand) {
    if (!IsReadablePtr(player, 0x10) || !IsReadablePtr(cand, 0x10) || player == cand) return false;
    void** vtbl = *reinterpret_cast<void***>(player);
    if (!IsReadablePtr(vtbl, 0x158) || !IsValidPtr(vtbl[0x150 / 8])) return false;
    using FnHostile = uint8_t (__fastcall*)(void*, void*);
    return reinterpret_cast<FnHostile>(vtbl[0x150 / 8])(player, cand) != 0;
}

bool IsTargetRagdollActive(void* target) {
    // Verified in gamedll 0x002CC6FD..0x002CC748 + engine 0x00334450 / 0x00308950 / 0x003C32D0:
    //   target+0x18 -> PhysicsBind() -> vcall[+0xD8]() (IPhysicsRagdollConfig*)
    //   -> GetPhysicsRagdoll() (IPhysicsRagdoll*) -> vcall[+0x2A8](false) (any active ragdoll bone!)
    if (!IsReadablePtr(target, 0x28) || !g_fnCtrlPhysicsBind || !g_fnGetPhysicsRagdoll) return false;
    void* pb = g_fnCtrlPhysicsBind(reinterpret_cast<uint8_t*>(target) + 0x18);
    if (!IsReadablePtr(pb, 0x10)) return false;
    void** vtblPb = *reinterpret_cast<void***>(pb);
    if (!IsReadablePtr(vtblPb, 0xE0) || !IsValidPtr(vtblPb[0xD8 / 8])) return false;
    using FnGetRagCfg = void* (__fastcall*)(void*);
    void* ragCfg = reinterpret_cast<FnGetRagCfg>(vtblPb[0xD8 / 8])(pb);
    if (!IsReadablePtr(ragCfg, 0x30)) return false;
    void* rag = g_fnGetPhysicsRagdoll(ragCfg);
    if (!IsReadablePtr(rag, 0xD8)) return false;
    void** vtblRag = *reinterpret_cast<void***>(rag);
    if (!IsReadablePtr(vtblRag, 0x2B0) || !IsValidPtr(vtblRag[0x2A8 / 8])) return false;
    using FnRagActive = bool (__fastcall*)(void*, bool);
    return reinterpret_cast<FnRagActive>(vtblRag[0x2A8 / 8])(rag, false);
}

void* GetActorPhysicsWalk(void* actor) {
    if (!IsReadablePtr(actor, 0x28) || !g_fnCtrlPhysicsBind) return nullptr;
    void* pb = g_fnCtrlPhysicsBind(reinterpret_cast<uint8_t*>(actor) + 0x18);
    if (!IsReadablePtr(pb, 0x10)) return nullptr;
    void** vtblPb = *reinterpret_cast<void***>(pb);
    if (!IsReadablePtr(vtblPb, 0xB8) || !IsValidPtr(vtblPb[0xB0 / 8])) return nullptr;
    using FnGetWalk = void* (__fastcall*)(void*);
    void* pw = reinterpret_cast<FnGetWalk>(vtblPb[0xB0 / 8])(pb);
    return IsReadablePtr(pw, 0x3E0) ? pw : nullptr;
}

uint16_t GetActorPhysicsFlags(void* actor) {
    void* pw = GetActorPhysicsWalk(actor);
    if (!pw) return 0;
    void** vtbl = *reinterpret_cast<void***>(pw);
    if (IsReadablePtr(vtbl, 0x3E0) && IsValidPtr(vtbl[0x3D8 / 8])) {
        using FnGetFlags = uint16_t (__fastcall*)(void*);
        return reinterpret_cast<FnGetFlags>(vtbl[0x3D8 / 8])(pw);
    }
    return 0;
}

bool IsPlayerOnGround(void* player) {
    // Verified in gamedll CScriptConditionInAir::Evaluate (0x3FD745..0x3FD76B)
    // and engine CODEPhysicsWalkFly (0x3D37E0 & 0x3D6D8B..0x3D6DB3):
    // IPhysicsWalk::vcall[+0x468]() returns (BYTE[pw+0x2C0] >> 1) & 1 == IsInAir()!
    // Standing on ground -> IsInAir()==false (0) -> IsPlayerOnGround()==true (1).
    // Jumping / falling  -> IsInAir()==true  (1) -> IsPlayerOnGround()==false (0).
    void* pw = GetActorPhysicsWalk(player);
    if (!pw) return true;
    void** vtbl = *reinterpret_cast<void***>(pw);
    if (IsReadablePtr(vtbl, 0x470) && IsValidPtr(vtbl[0x468 / 8])) {
        using FnIsInAir = bool (__fastcall*)(void*);
        return !reinterpret_cast<FnIsInAir>(vtbl[0x468 / 8])(pw);
    }
    return true;
}

void ApplyActorImpulse(void* actor, const Vec3& vel) {
    void* pw = GetActorPhysicsWalk(actor);
    if (!pw) return;
    void** vtbl = *reinterpret_cast<void***>(pw);
    if (IsReadablePtr(vtbl, 0x420) && IsValidPtr(vtbl[0x418 / 8])) {
        using FnImp = void (__fastcall*)(void*, const Vec3*);
        reinterpret_cast<FnImp>(vtbl[0x418 / 8])(pw, &vel);
    }
}

bool HasLineOfSight(void* player, const Vec3& from, const Vec3& to) {
    if (!IsReadablePtr(player, 0x38) || !g_fnRaytest) return true;
    void* gsObj = reinterpret_cast<uint8_t*>(player) + 0x28;
    void* ignoreCtrl = reinterpret_cast<uint8_t*>(player) + 0x18;
    // Exact gamedll Raytest params (verified at 0x0B9484..0x0B94BC & 0x11E95D..0x11E98B: flags=0x37, mask=0, f1=0, f2=0x100, f3=0)
    // Raytest returns true if an obstacle blocks the segment!
    bool blocked = g_fnRaytest(gsObj, 0x37, &from, &to, 0, ignoreCtrl, 0, 0x100, 0);
    return !blocked;
}

bool QueryActiveCamera(Mtx44& outVP, Vec3& outPos, Vec3& outFwd, Vec3& outRight) {
    if (!g_gameBase || !g_fnGetCombinedMtx) return false;
    void* gGame = *reinterpret_cast<void**>(g_gameBase + RVA_GAME_GLOBAL_GAMEDI);
    if (!IsReadablePtr(gGame, 0x548)) return false;
    // gGame + 0x540 is CSessionDI* (NOT ILevel*!): read view (+0xC0) -> IBaseCamera* (+0x50)
    void* sess = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(gGame) + 0x540);
    if (!IsReadablePtr(sess, 0xC8)) return false;
    void* view = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(sess) + 0xC0);
    if (!IsReadablePtr(view, 0x58)) return false;
    void* cam = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(view) + 0x50);
    if (!IsReadablePtr(cam, 0x10)) return false;
    void* camInner = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(cam) + 0x08);
    if (!IsReadablePtr(camInner, 0x70)) return false;

    const Mtx44* vp = g_fnGetCombinedMtx(cam);
    if (!IsReadablePtr(vp, sizeof(Mtx44))) return false;
    std::memcpy(&outVP, vp, sizeof(Mtx44));

    Vec3 tmp{};
    if (g_fnGetCamPos && g_fnGetCamPos(cam, &tmp)) outPos = tmp;
    if (g_fnGetCamFwd && g_fnGetCamFwd(cam, &tmp)) outFwd = VNorm(tmp, {0, 0, 1});
    // Chrome Engine 6 camera frustum looks down -Z (verified at engine 0x7642BC), so GetForwardVector (+Z col) is -forward!
    // Auto-verify outFwd sign mathematically against viewProj clipW (> 0 means strictly in front of camera)!
    {
        Vec3 probeF = VAdd(outPos, VMul(outFwd, 4.0f));
        float cwF = outVP.m[3][0] * probeF.x + outVP.m[3][1] * probeF.y + outVP.m[3][2] * probeF.z + outVP.m[3][3];
        if (cwF < 0.0f) {
            outFwd = VMul(outFwd, -1.0f);
        }
    }
    if (g_fnGetCamLeft && g_fnGetCamLeft(cam, &tmp)) {
        outRight = VNorm(tmp, {1, 0, 0});
    } else {
        outRight = VNorm(VCross(outFwd, {0, 1, 0}), {1, 0, 0});
    }
    // Auto-verify outRight sign mathematically against viewProj clipX (> 0 means strictly screen-right)!
    {
        Vec3 probeR = VAdd(VAdd(outPos, VMul(outFwd, 4.0f)), outRight);
        float cxR = outVP.m[0][0] * probeR.x + outVP.m[0][1] * probeR.y + outVP.m[0][2] * probeR.z + outVP.m[0][3];
        if (cxR < 0.0f) {
            outRight = VMul(outRight, -1.0f);
        }
    }
    return true;
}

void* GetSpatialMgr() {
    if (!g_gameBase) return nullptr;
    void* gGame = *reinterpret_cast<void**>(g_gameBase + RVA_GAME_GLOBAL_GAMEDI);
    if (!IsReadablePtr(gGame, 0x548)) return nullptr;
    void* sess = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(gGame) + 0x540);
    if (!IsReadablePtr(sess, 0x10)) return nullptr;
    void** vtbl = *reinterpret_cast<void***>(sess);
    if (!IsReadablePtr(vtbl, 0x7A8) || !IsValidPtr(vtbl[0x7A0 / 8])) return nullptr;
    using FnWorld = void* (__fastcall*)(void*);
    void* world = reinterpret_cast<FnWorld>(vtbl[0x7A0 / 8])(sess);
    if (!IsReadablePtr(world, 0x9F8)) return nullptr;
    void* sm = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(world) + 0x9F0);
    return IsValidPtr(sm) ? sm : nullptr;
}

void FreeTtlVec(TtlPtrVec& v) {
    if (!v.data || !g_gameBase) return;
    auto fnFree = *reinterpret_cast<void(__cdecl**)(void*)>(g_gameBase + RVA_GAME_IAT_FREE);
    if (IsValidPtr(reinterpret_cast<void*>(fnFree))) {
        fnFree(v.data);
    }
    v.data = nullptr;
    v.count = 0;
}

uint32_t SpawnWorldFX(const char* fxShortName, const Vec3& pos, const Vec3& dir) {
    if (!g_gameBase || !g_fnGetFXManager || !fxShortName) return 0;
    void* player = GetLocalPlayer();
    void* engRes = *reinterpret_cast<void**>(g_gameBase + RVA_GAME_GLOBAL_ENGRES);
    if (!IsReadablePtr(player, 0x50) || !IsReadablePtr(engRes, 0x10)) return 0;
    // player + 0x28 is IGSObject* -> IGSObject::GetFXManager returns ILevelInternal + 0xB0 (IFXManager*)
    void* gsObj = reinterpret_cast<uint8_t*>(player) + 0x28;
    void* fxMgr = g_fnGetFXManager(gsObj);
    if (!IsReadablePtr(fxMgr, 0x10)) return 0;

    auto** vtblRes = *reinterpret_cast<void***>(engRes);
    if (!IsReadablePtr(vtblRes, 0xF18)) return 0;
    using FnAcquire = void* (__fastcall*)(void*, const TtlString*);
    using FnRelease = void  (__fastcall*)(void*, void**);
    auto fnAcq = reinterpret_cast<FnAcquire>(vtblRes[0xEF0 / 8]);
    auto fnRel = reinterpret_cast<FnRelease>(vtblRes[0xF10 / 8]);
    if (!IsValidPtr(reinterpret_cast<void*>(fnAcq)) || !IsValidPtr(reinterpret_cast<void*>(fnRel))) return 0;

    TtlString s{const_cast<char*>(fxShortName), static_cast<uint32_t>(std::strlen(fxShortName)),
                static_cast<uint32_t>(std::strlen(fxShortName) + 1)};
    void* fxDef = fnAcq(engRes, &s);
    if (!IsValidPtr(fxDef)) {
        char alt[96] = {};
        std::snprintf(alt, sizeof(alt), "%s.fx", fxShortName);
        TtlString s2{alt, static_cast<uint32_t>(std::strlen(alt)), static_cast<uint32_t>(std::strlen(alt) + 1)};
        fxDef = fnAcq(engRes, &s2);
    }
    if (!IsValidPtr(fxDef)) return 0;

    auto** vtblFx = *reinterpret_cast<void***>(fxMgr);
    if (!IsReadablePtr(vtblFx, 0x150)) {
        fnRel(engRes, &fxDef);
        return 0;
    }
    using FnCreateSeqDir = uint32_t (__fastcall*)(void*, void*, const Vec3*, const Vec3*, void*, int32_t);
    auto fnCreate = reinterpret_cast<FnCreateSeqDir>(vtblFx[0x148 / 8]);
    Vec3 nDir = VNorm(dir, {0.0f, 0.0f, 1.0f});
    uint32_t h = fnCreate(fxMgr, fxDef, &pos, &nDir, nullptr, -1);
    fnRel(engRes, &fxDef);
    return h;
}

// =========================================================================
// Devil Trigger (DT) Gauge Helpers
// =========================================================================
void AddDevilTrigger(float baseRunes, bool isNotoClick = false) {
    if (baseRunes <= 0.0f) return;
    float gain = baseRunes * g_cfg.styleRankMul;
    float maxR = static_cast<float>(g_cfg.dtMaxRunes);
    g_state.dtCurrentRunes = std::min(maxR, g_state.dtCurrentRunes + gain);
    if (isNotoClick) {
        g_state.dtFlashTimer = 0.45f;
    }
}

bool TrySpendDevilTrigger(float costRunes) {
    if (g_state.dtCurrentRunes + 1e-4f < costRunes) {
        SetStatusToast("NEED 1 DT RUNE (COMPLETE SHEATH CLICK TO RESTORE)", 1400);
        return false;
    }
    g_state.dtCurrentRunes = std::max(0.0f, g_state.dtCurrentRunes - costRunes);
    return true;
}

// =========================================================================
// Shockwave / Damage Dispatch Context (Supports Fixed Damage & Vertical/Radial Ragdoll)
// =========================================================================
struct HitOverrideScope {
    int   pass        = 0;     // 0=off, 1=Push(20) Ragdoll activator, 2=Cut(1) damage
    float forceVal    = 0.0f;
    float upLiftVal   = 0.0f;
    bool  fixedDmgOn  = false;
    float fixedDmgVal = 0.0f;
} g_hitCtx;

float GetCurrentYamatoPanelDamage(void* weaponDesc) {
    if (g_cfg.yamatoResonanceDmg > 1.0f) return g_cfg.yamatoResonanceDmg;
    if (IsValidPtr(weaponDesc) && g_detItemGetDamage.IsInstalled()) {
        float d = g_detItemGetDamage.Original<FnItemGetDamage>()(weaponDesc);
        if (std::isfinite(d) && d > 1.0f) return d;
    }
    return 1250.0f;
}

void ApplyCustomCutToEnemy(void* wmc, void* player, void* enemy, float dmgMultiplier,
                           bool fixedDamageMode, float fixedDamageAmount,
                           bool triggerRagdoll, float ragdollForce, float ragdollUpLift,
                           const Vec3& impulseOrigin, float dtRewardRunes) {
    if (!g_fnApplyShockwave || !IsValidPtr(wmc) || !IsValidPtr(player) || !IsValidPtr(enemy)) return;
    if (IsEnemyDead(enemy)) return;

    void* weaponDesc = GetEquippedWeapon(player);
    if (!IsValidPtr(weaponDesc)) return;

    float mulToPass = dmgMultiplier;
    if (fixedDamageMode) {
        float baseDmg = std::max(1.0f, GetCurrentYamatoPanelDamage(weaponDesc));
        float targetDmg = g_cfg.mirageScaleWithResonance
            ? (fixedDamageAmount * (baseDmg / 1250.0f))
            : fixedDamageAmount;
        mulToPass = std::max(0.02f, targetDmg / baseDmg);
    }

    if (triggerRagdoll) {
        // Pass 1: DamageType_Push (20) with 0 damage -> activates live zombie Ragdoll cleanly!
        g_hitCtx.pass      = 1;
        g_hitCtx.forceVal  = ragdollForce;
        g_hitCtx.upLiftVal = ragdollUpLift;
        g_fnApplyShockwave(wmc, enemy, weaponDesc, 0.0f, &impulseOrigin);

        // Pass 2: DamageType_Cut (1) with real damage & dismemberment (0 extra force if already ragdolled)
        bool inRag = IsTargetRagdollActive(enemy);
        g_hitCtx.pass      = 2;
        g_hitCtx.forceVal  = inRag ? 0.0f : ragdollForce;
        g_hitCtx.upLiftVal = 0.0f;
        g_fnApplyShockwave(wmc, enemy, weaponDesc, mulToPass, &impulseOrigin);
    } else {
        // Pure stagger / pin cut without blasting enemy out of JJC sphere!
        g_hitCtx.pass      = 2;
        g_hitCtx.forceVal  = ragdollForce; // 0.0f keeps enemy right inside sphere!
        g_hitCtx.upLiftVal = 0.0f;
        g_fnApplyShockwave(wmc, enemy, weaponDesc, mulToPass, &impulseOrigin);
    }

    g_hitCtx.pass = 0;
    AddDevilTrigger(dtRewardRunes, false);
}

// =========================================================================
// Enemy Crowd Control (Heavy Rain Pinning & Void Slash Time-Slow + Gather)
// =========================================================================
struct PinnedEnemyState {
    void*  enemy        = nullptr;
    double pinUntilSec  = 0.0;
    bool   animFrozen   = false;
    bool   hasPinnedPos = false;
    Vec3   pinnedPos    = {};
    bool   pullActive   = false;
    Vec3   pullTarget   = {};
    double pullUntilSec = 0.0;
};

std::unordered_map<uintptr_t, PinnedEnemyState> g_pinnedEnemies;

void ApplyPinOrPull(void* enemy, double nowSec, float pinDuration, bool pull, const Vec3& pullDest) {
    if (!IsReadablePtr(enemy, 0x360) || IsEnemyDead(enemy)) return;
    uintptr_t key = reinterpret_cast<uintptr_t>(enemy);
    bool wasFrozen = (g_pinnedEnemies.find(key) != g_pinnedEnemies.end()) && g_pinnedEnemies[key].animFrozen;
    auto& st = g_pinnedEnemies[key];
    st.enemy = enemy;
    if (pinDuration > 0.0f) {
        st.pinUntilSec = std::max(st.pinUntilSec, nowSec + double(pinDuration));
        if (!pull && !st.hasPinnedPos) {
            Vec3 cur{};
            if (GetActorPos(enemy, cur)) {
                st.pinnedPos    = cur;
                st.hasPinnedPos = true;
            }
        }
        if (g_fnSetDontApplyAnim && !IsTargetRagdollActive(enemy)) {
            // enemy + 0x18 is IModelObject* / IControlObject* (engine 0x001492F0 -> CModelObject+0x418 |= 0x8)!
            g_fnSetDontApplyAnim(reinterpret_cast<uint8_t*>(enemy) + 0x18, true);
            st.animFrozen = true;
            if (!wasFrozen) {
                LogMsg("Pin APPLIED: e=%p dur=%.2fs (SetDontApplyAnim=1) pull=%d",
                       enemy, pinDuration, pull ? 1 : 0);
            }
        }
    }
    if (pull) {
        st.pullActive   = true;
        st.pullTarget   = pullDest;
        st.pullUntilSec = nowSec + 0.28;
        st.hasPinnedPos = false;
    }
}

void UpdatePinnedEnemies(double nowSec, float dt) {
    for (auto it = g_pinnedEnemies.begin(); it != g_pinnedEnemies.end();) {
        PinnedEnemyState& st = it->second;
        bool deadOrInvalid = !IsReadablePtr(st.enemy, 0x360) || IsEnemyDead(st.enemy) || IsTargetRagdollActive(st.enemy);
        bool expired = (nowSec >= st.pinUntilSec) && (nowSec >= st.pullUntilSec);

        if (deadOrInvalid || expired) {
            if (st.animFrozen && IsReadablePtr(st.enemy, 0x360) && g_fnSetDontApplyAnim) {
                g_fnSetDontApplyAnim(reinterpret_cast<uint8_t*>(st.enemy) + 0x18, false);
                LogMsg("Pin RELEASED: e=%p reason=%s (SetDontApplyAnim=0)",
                       st.enemy, deadOrInvalid ? "dead_or_ragdoll" : "expired");
            }
            it = g_pinnedEnemies.erase(it);
            continue;
        }

        // Pull toward gather point during Void Slash
        if (st.pullActive && nowSec < st.pullUntilSec) {
            Vec3 cur{};
            if (GetActorPos(st.enemy, cur)) {
                Vec3 diff = VSub(st.pullTarget, cur);
                diff.y = 0.0f;
                float dist = VLen(diff);
                if (dist > 0.35f) {
                    Vec3 vel = VMul(VNorm(diff), std::min(16.0f, dist * 7.5f));
                    ApplyActorImpulse(st.enemy, vel);
                }
            }
        } else if (nowSec < st.pinUntilSec) {
            // Re-assert anim freeze & zero horizontal velocity during Heavy Rain / Void Slash stasis!
            if (st.animFrozen && g_fnSetDontApplyAnim) {
                g_fnSetDontApplyAnim(reinterpret_cast<uint8_t*>(st.enemy) + 0x18, true);
            }
            void* pw = GetActorPhysicsWalk(st.enemy);
            if (IsReadablePtr(pw, 0x3A8)) {
                auto* desired = reinterpret_cast<Vec3*>(reinterpret_cast<uint8_t*>(pw) + 0x370);
                auto* impulse = reinterpret_cast<Vec3*>(reinterpret_cast<uint8_t*>(pw) + 0x394);
                desired->x = 0.0f; desired->z = 0.0f;
                impulse->x = 0.0f; impulse->z = 0.0f;
                if (impulse->y < -0.5f) impulse->y = -0.5f;
            }
            if (st.hasPinnedPos && g_fnCtrlSetWorldPos) {
                Vec3 cur{};
                if (GetActorPos(st.enemy, cur) && std::hypot(cur.x - st.pinnedPos.x, cur.z - st.pinnedPos.z) > 0.04f) {
                    g_fnCtrlSetWorldPos(reinterpret_cast<uint8_t*>(st.enemy) + 0x18, &st.pinnedPos);
                }
            }
        }
        ++it;
    }
}

void ClearAllPinnedEnemies() {
    for (auto& kv : g_pinnedEnemies) {
        if (kv.second.animFrozen && IsReadablePtr(kv.second.enemy, 0x360) && g_fnSetDontApplyAnim) {
            g_fnSetDontApplyAnim(reinterpret_cast<uint8_t*>(kv.second.enemy) + 0x18, false);
        }
    }
    g_pinnedEnemies.clear();
}

// =========================================================================
// Hard Lock-On & DMC5 12-Segment EnemyGaugeGUI Tracker
// =========================================================================
struct LockOnTracker {
    void*  target            = nullptr;
    void*  recentTarget      = nullptr;
    double recentTargetSec   = 0.0;
    double lockedAtSec       = 0.0;
    double lastLosOkSec      = 0.0;
    float  lastRatio         = 1.0f;
    float  trailRatio        = 1.0f;
    double lastDamagedSec    = 0.0;
    double whiteFlashUntil   = 0.0;
    bool   shiftHeld         = false;
    bool   prevSwitchKeyDown = false;
} g_lock;

void* GetActiveOrRecentLockTarget(double nowSec) {
    if (g_lock.shiftHeld && IsValidPtr(g_lock.target) && !IsEnemyDead(g_lock.target)) {
        return g_lock.target;
    }
    if ((nowSec - g_lock.recentTargetSec) <= 0.14 && IsValidPtr(g_lock.recentTarget) && !IsEnemyDead(g_lock.recentTarget)) {
        return g_lock.recentTarget;
    }
    return nullptr;
}

void AcquireOrValidateLockTarget(void* player, const Vec3& camPos, const Vec3& camFwd, double nowSec, bool forceCycle) {
    if (!IsValidPtr(player) || !g_lock.shiftHeld) {
        if (IsValidPtr(g_lock.target) && !IsEnemyDead(g_lock.target)) {
            g_lock.recentTarget    = g_lock.target;
            g_lock.recentTargetSec = nowSec;
        }
        g_lock.target = nullptr;
        return;
    }

    // Validate existing target first unless cycling
    if (!forceCycle && IsValidPtr(g_lock.target) && !IsEnemyDead(g_lock.target)) {
        Vec3 head{};
        if (GetEnemyHeadPos(g_lock.target, head)) {
            Vec3 toE = VSub(head, camPos);
            float dist = VLen(toE);
            if (dist <= g_cfg.lockOnBreakRange) {
                Vec3 losPt = (dist > 0.7f) ? VSub(head, VMul(toE, 0.45f / dist)) : head;
                if (HasLineOfSight(player, camPos, losPt)) {
                    g_lock.lastLosOkSec = nowSec;
                }
                if (nowSec - g_lock.lastLosOkSec <= 1.05) {
                    g_lock.recentTarget    = g_lock.target;
                    g_lock.recentTargetSec = nowSec;
                    return; // Still valid!
                }
            }
        }
        g_lock.target = nullptr;
    }

    void* sm = GetSpatialMgr();
    if (!sm || !g_fnSpatialSphere) return;

    Vec3 pPos{};
    if (!GetActorPos(player, pPos)) pPos = camPos;
    float r = g_cfg.lockOnMaxRange;
    float sph[4] = {pPos.x, pPos.y, pPos.z, r * r};
    TtlPtrVec hits{};
    g_fnSpatialSphere(sm, 0, sph, &hits);

    struct Cand {
        void* enemy;
        float score;
        float angleX;
    };
    std::vector<Cand> cands;
    Vec3 camRight = VNorm(VCross({0.0f, 1.0f, 0.0f}, camFwd), {1.0f, 0.0f, 0.0f});

    if (IsValidPtr(hits.data) && hits.count > 0 && hits.count < 2048) {
        for (uint32_t i = 0; i < hits.count; ++i) {
            void* e = hits.data[i];
            if (!IsValidPtr(e) || e == player || IsEnemyDead(e)) continue;
            if (!IsHostileToPlayer(player, e)) continue;
            float chp = 0, mhp = 0;
            if (!ReadEnemyHealth(e, chp, mhp) || chp <= 0.0f) continue;

            Vec3 head{};
            if (!GetEnemyHeadPos(e, head)) continue;
            Vec3 toE = VSub(head, camPos);
            float dist = VLen(toE);
            if (dist < 0.2f || dist > r) continue;
            Vec3 dir = VMul(toE, 1.0f / dist);
            float cosA = VDot(dir, camFwd);
            // Must be in front hemisphere (or within 8m close range)
            if (cosA < 0.15f && dist > 8.0f) continue;
            Vec3 losPt = (dist > 0.7f) ? VSub(head, VMul(dir, 0.45f)) : head;
            if (!HasLineOfSight(player, camPos, losPt)) continue;

            float coneBonus = (cosA >= 0.819f) ? 0.0f : 12.0f; // +-35 deg priority
            float score = dist + (1.0f - cosA) * 18.0f + coneBonus;
            float angX = std::atan2(VDot(dir, camRight), std::max(0.01f, VDot(dir, camFwd)));
            cands.push_back({e, score, angX});
        }
    }
    FreeTtlVec(hits);

    if (cands.empty()) {
        g_lock.target = nullptr;
        return;
    }

    void* chosen = nullptr;
    if (forceCycle && IsValidPtr(g_lock.target) && cands.size() > 1) {
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.angleX < b.angleX; });
        size_t curIdx = cands.size();
        for (size_t i = 0; i < cands.size(); ++i) {
            if (cands[i].enemy == g_lock.target) { curIdx = i; break; }
        }
        chosen = cands[(curIdx + 1) % cands.size()].enemy;
    } else {
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score < b.score; });
        chosen = cands[0].enemy;
    }

    if (chosen != g_lock.target) {
        g_lock.target = chosen;
        g_lock.lockedAtSec = nowSec;
        g_lock.lastLosOkSec = nowSec;
        float c = 1.0f, m = 1.0f;
        if (ReadEnemyHealth(chosen, c, m) && m > 0.0f) {
            g_lock.lastRatio = g_lock.trailRatio = std::max(0.0f, std::min(1.0f, c / m));
        } else {
            g_lock.lastRatio = g_lock.trailRatio = 1.0f;
        }
        g_lock.whiteFlashUntil = 0.0;
        LogMsg("LockOn %s: target=%p hp=%.0f/%.0f cands=%zu",
               forceCycle ? "CYCLED" : "ACQUIRED", chosen, c, m, cands.size());
    }
}

void UpdateLockOnHudState(double nowSec, float dt, LockOnHudSnapshot& outHud) {
    outHud = {};
    if (!g_cfg.showLockOnReticle || !g_lock.shiftHeld || !IsValidPtr(g_lock.target)) return;
    if (IsEnemyDead(g_lock.target)) {
        g_lock.target = nullptr;
        return;
    }

    float curHP = 0.0f, maxHP = 0.0f;
    if (!ReadEnemyHealth(g_lock.target, curHP, maxHP) || maxHP <= 0.0f) return;
    float ratio = std::max(0.0f, std::min(1.0f, curHP / maxHP));

    if (ratio < g_lock.lastRatio - 0.002f) {
        bool crossedCrimson = (g_lock.lastRatio >= 0.25f && ratio < 0.25f);
        g_lock.lastDamagedSec  = nowSec;
        g_lock.whiteFlashUntil = nowSec + 0.055; // 2-3 frames crisp white flash
        if (crossedCrimson || (g_lock.lastRatio - ratio >= 0.06f)) {
            LogMsg("LockOn HP drop: target=%p hp=%.0f/%.0f (%.1f%%) trail=%.1f%%%s",
                   g_lock.target, curHP, maxHP, ratio * 100.0f, g_lock.trailRatio * 100.0f,
                   (ratio < 0.25f) ? " [CRIMSON]" : "");
        }
    }
    g_lock.lastRatio = ratio;

    if (g_lock.trailRatio > ratio) {
        if (nowSec - g_lock.lastDamagedSec > 0.60) {
            g_lock.trailRatio = std::max(ratio, g_lock.trailRatio - dt * 1.15f);
        }
    } else {
        g_lock.trailRatio = ratio;
    }

    Vec3 head{}, foot{};
    if (!GetEnemyHeadPos(g_lock.target, head)) return;
    if (!GetActorPos(g_lock.target, foot)) foot = {head.x, head.y - 1.6f, head.z};

    // Project onto torso/chest center of mass just like DMC5 LockOnMarkGUI!
    outHud.active          = true;
    outHud.targetChestPos  = {head.x * 0.65f + foot.x * 0.35f, head.y - 0.42f, head.z * 0.65f + foot.z * 0.35f};
    outHud.hpRatio         = ratio;
    outHud.trailRatio      = g_lock.trailRatio;
    outHud.whiteFlashAlpha = (nowSec < g_lock.whiteFlashUntil)
        ? static_cast<float>((g_lock.whiteFlashUntil - nowSec) / 0.055)
        : 0.0f;
    outHud.lockInAnimT     = static_cast<float>(std::min(1.0, (nowSec - g_lock.lockedAtSec) / 0.11));
}

// =========================================================================
// Yamato Iai State Machine, Noto Click & Judgement Cut / Triple JJC
// =========================================================================
enum class YamatoMove {
    None = 0,
    ComboA_1,
    ComboA_2,
    ComboA_3,
    RapidSlash,
    UpperSlash,
    VoidSlash,
    AerialRave_1,
    AerialRave_2,
    AerialCleave,
    JC_Normal,
    JJC_Cut,
    JJC_ChainCharge
};

struct ScheduledCutPulse {
    double fireAtSec     = 0.0;
    Vec3   center        = {};
    float  radius        = 2.8f;
    float  dmgMul        = 0.5f;
    bool   ragdollBurst  = false;
    float  ragdollForce  = 0.0f;
};

struct DelayedSlashWake {
    double fireAtSec = 0.0;
    Vec3   center    = {};
    float  radius    = 3.0f;
    float  dmgMul    = 0.35f;
};

struct YamatoSm {
    void*      lastWmc              = nullptr;
    YamatoMove move                 = YamatoMove::None;
    int        comboStep            = 0;     // 1..3
    int        pingPongNormal       = 0;     // alternates 1 (LR) <-> 0 (RL)
    int        pingPongIai          = 10;    // alternates 10 (CH_RL) <-> 11 (CH_LR)
    double     moveStartSec         = 0.0;
    double     moveEndSec           = 0.0;
    float      curMoveDur           = 0.75f;
    float      curAnimSpeed         = 1.25f;

    // Melee hit scheduling within current swing
    bool       hit1Pending          = false;
    double     hit1AtSec            = 0.0;
    bool       hit2Pending          = false;
    double     hit2AtSec            = 0.0;
    bool       upperJumpChecked     = false;
    bool       aerialCleaveLanded   = false;
    double     rapidDashUntilSec    = 0.0;
    Vec3       rapidDashDir         = {0.0f, 0.0f, 1.0f};

    // Complete Sheath ("Noto" click) DT reward
    bool       notoPending          = false;
    double     notoAtSec            = 0.0;
    float      notoRewardRunes      = 0.0f;
    bool       notoIsFull           = false;

    // Parallel LMB Hold -> Sheath Flash -> JC / Triple JJC
    bool       lmbHeld              = false;
    double     lmbPressedAtSec      = 0.0;
    double     flashAtSec           = 0.0;
    bool       flashPinged          = false;
    int        jjcChainCount        = 0;     // 0..3
    bool       normalJcUsedInChain  = false;
    double     jcChainAcceptUntil   = 0.0;

    // Back -> Forward (S -> W) 280ms motion buffer (shared by Void Slash & Heavy Rain!)
    bool       sWasDown             = false;
    double     sLastDownSec         = 0.0;
    bool       wWasDown             = false;
    double     backToFwdUntilSec    = 0.0;
    // 120ms simultaneous-release grace window for Shift + W/S + RMB (Blistering / Storm)
    double     shiftLastDownSec     = 0.0;
    double     shiftWLastDownSec    = 0.0;
    double     shiftSLastDownSec    = 0.0;

    std::vector<ScheduledCutPulse>  cutPulses;
    std::vector<DelayedSlashWake>   slashWakes;
    std::vector<DimensionalSphereVisual> activeSpheres;
} g_ymt;

void TriggerWmcSlot(void* wmc, int slot, float durSec, float animSpeed) {
    if (!IsReadablePtr(wmc, 0x330) || !g_fnSetCurrentAttack) return;
    g_ymt.lastWmc      = wmc;
    g_ymt.curMoveDur   = durSec;
    g_ymt.curAnimSpeed = animSpeed;
    // Clear bounce state (+0x278 = -1) & charge substate (+0x328 = 0 so slots 10/11 resolve cleanly to *_empty!)
    *reinterpret_cast<int32_t*>(reinterpret_cast<uint8_t*>(wmc) + 0x278) = -1;
    *reinterpret_cast<int32_t*>(reinterpret_cast<uint8_t*>(wmc) + 0x328) = 0;
    g_fnSetCurrentAttack(wmc, slot, false);
}

void CancelPendingNoto() {
    g_ymt.notoPending = false;
    g_ymt.notoRewardRunes = 0.0f;
}

Vec3 ResolveJudgementCutCenter(void* player, const Vec3& camPos, const Vec3& camFwd) {
    if (g_lock.shiftHeld && IsValidPtr(g_lock.target) && !IsEnemyDead(g_lock.target)) {
        Vec3 head{}, foot{};
        if (GetEnemyHeadPos(g_lock.target, head) && GetActorPos(g_lock.target, foot)) {
            return {foot.x, foot.y * 0.45f + head.y * 0.55f, foot.z};
        }
    }
    // Unlocked fallback: nearest hostile along aim ray up to 14m, else 6.2m ahead of camera
    void* sm = GetSpatialMgr();
    if (sm && g_fnSpatialSphere) {
        Vec3 probe = VAdd(camPos, VMul(camFwd, 6.5f));
        float sph[4] = {probe.x, probe.y, probe.z, 7.5f * 7.5f};
        TtlPtrVec hits{};
        g_fnSpatialSphere(sm, 0, sph, &hits);
        void* bestE = nullptr;
        float bestScore = 1e9f;
        if (IsValidPtr(hits.data) && hits.count > 0 && hits.count < 1024) {
            for (uint32_t i = 0; i < hits.count; ++i) {
                void* e = hits.data[i];
                if (!IsValidPtr(e) || e == player || IsEnemyDead(e) || !IsHostileToPlayer(player, e)) continue;
                Vec3 ep{};
                if (!GetActorPos(e, ep)) continue;
                Vec3 d = VSub(ep, camPos);
                float dist = VLen(d);
                if (dist > 15.0f || dist < 0.3f) continue;
                float cosA = VDot(VMul(d, 1.0f / dist), camFwd);
                if (cosA < 0.80f) continue;
                float sc = dist + (1.0f - cosA) * 12.0f;
                if (sc < bestScore) { bestScore = sc; bestE = e; }
            }
        }
        FreeTtlVec(hits);
        if (bestE) {
            Vec3 ep{};
            if (GetActorPos(bestE, ep)) return {ep.x, ep.y + 0.95f, ep.z};
        }
    }
    return VAdd(camPos, VMul(camFwd, 6.0f));
}

void FireJudgementCut(void* wmc, void* player, double nowSec, bool isPerfect) {
    Vec3 camPos{}, camFwd{0, 0, 1}, camRight{1, 0, 0};
    Mtx44 vp{};
    if (!QueryActiveCamera(vp, camPos, camFwd, camRight)) {
        GetActorPos(player, camPos);
        camPos.y += 1.6f;
    }

    CancelPendingNoto();
    g_ymt.hit1Pending = g_ymt.hit2Pending = false;

    // Ping-pong 10 <-> 11 so consecutive JJCs restart instantly from frame 0!
    g_ymt.pingPongIai = (g_ymt.pingPongIai == 10) ? 11 : 10;
    Vec3 center = ResolveJudgementCutCenter(player, camPos, camFwd);

    // Brief aerial micro-hover when firing JC/JJC in mid-air
    if (!IsPlayerOnGround(player)) {
        ApplyActorImpulse(player, {0.0f, 2.6f, 0.0f});
    }

    if (!isPerfect) {
        // Normal JC: 0.20s windup, 2.5m sphere, 3 hits (25% + 25% + 50% of NormalDamageMul)
        g_ymt.move = YamatoMove::JC_Normal;
        g_ymt.normalJcUsedInChain = true;
        g_ymt.moveStartSec = nowSec;
        g_ymt.moveEndSec   = nowSec + 0.72;
        TriggerWmcSlot(wmc, g_ymt.pingPongIai, 0.72f, 1.35f);
        PlaySfx(g_sfx.jcNormal, 1.0f);

        float tot = g_cfg.jcBaseDamageMul;
        float r   = g_cfg.jcNormalRadius;
        double t0 = nowSec + 0.18;
        g_ymt.cutPulses.push_back({t0 + 0.00, center, r, tot * 0.25f, false, 0.0f});
        g_ymt.cutPulses.push_back({t0 + 0.09, center, r, tot * 0.25f, false, 0.0f});
        g_ymt.cutPulses.push_back({t0 + 0.18, center, r, tot * 0.50f, false, 0.0f});
        g_ymt.activeSpheres.push_back({center, r, -0.04f, 0.46f, 0});
        uint32_t fxH = SpawnWorldFX("dmc5_jc_normal_sphere_seq", center, camFwd);
        float cw = vp.m[3][0] * center.x + vp.m[3][1] * center.y + vp.m[3][2] * center.z + vp.m[3][3];
        LogMsg("JC Normal fired: center=(%.1f,%.1f,%.1f) r=%.1f camPos=(%.1f,%.1f,%.1f) camFwd=(%.2f,%.2f,%.2f) clipW=%.2f fx=%u",
               center.x, center.y, center.z, r, camPos.x, camPos.y, camPos.z, camFwd.x, camFwd.y, camFwd.z, cw, fxH);

        // DMC5 authentic rule: Normal JC starter can STILL chain into up to 3 Perfect JJCs!
        g_ymt.jcChainAcceptUntil = nowSec + 0.34;
        g_ymt.notoPending        = true;
        g_ymt.notoAtSec          = nowSec + 0.88;
        g_ymt.notoRewardRunes    = g_cfg.dtGainNotoSkill;
        g_ymt.notoIsFull         = true;
        return;
    }

    // Perfect Just Judgement Cut (#1 -> #2 -> #3)!
    g_ymt.jjcChainCount = std::min(g_cfg.jjcMaxChain, g_ymt.jjcChainCount + 1);
    g_state.currentJjcChain = g_ymt.jjcChainCount;
    bool isFinisher = (g_ymt.jjcChainCount >= g_cfg.jjcMaxChain);

    g_ymt.move         = YamatoMove::JJC_Cut;
    g_ymt.moveStartSec = nowSec;
    g_ymt.moveEndSec   = nowSec + 0.58;
    TriggerWmcSlot(wmc, g_ymt.pingPongIai, 0.58f, 1.85f);

    if (g_ymt.jjcChainCount == 1) {
        PlaySfx(g_sfx.jjc00, 1.0f);
    } else if (g_ymt.jjcChainCount == 2) {
        PlaySfx(g_sfx.jjc01, 1.02f);
    } else {
        PlaySfx(g_sfx.jjc02, 1.08f);
        PlaySfx(g_sfx.spaceShatter, 0.95f);
    }

    float tot = isFinisher ? g_cfg.jjc3FinisherDamageMul : g_cfg.jjc12DamageMul;
    float r   = isFinisher ? g_cfg.jjc3Radius : g_cfg.jjc12Radius;
    double t0 = nowSec + 0.085; // 85ms instant burst (~5 frames @ 60fps)!

    // Hits 1 & 2 always Force=0 so enemies stay locked inside the sphere;
    // Hit 3 of JJC #3 Finisher unleashes full 2-pass Ragdoll burst & dismemberment!
    g_ymt.cutPulses.push_back({t0 + 0.00, center, r, tot * 0.25f, false, 0.0f});
    g_ymt.cutPulses.push_back({t0 + 0.08, center, r, tot * 0.25f, false, 0.0f});
    g_ymt.cutPulses.push_back({t0 + 0.16, center, r, tot * 0.50f, isFinisher, isFinisher ? g_cfg.jjcFinisherForce : 0.0f});

    g_ymt.activeSpheres.push_back({center, r, -0.02f, isFinisher ? 0.56f : 0.46f, isFinisher ? 2 : 1});
    uint32_t fxH = SpawnWorldFX(isFinisher ? "dmc5_jjc_finisher_sphere_seq" : "dmc5_jjc_sphere_seq", center, camFwd);

    AddDevilTrigger(g_cfg.dtGainPerfectJjc, false);
    float cw = vp.m[3][0] * center.x + vp.m[3][1] * center.y + vp.m[3][2] * center.z + vp.m[3][3];
    LogMsg("JJC #%d%s fired: center=(%.1f,%.1f,%.1f) r=%.1f clipW=%.2f dt=%.2f fx=%u",
           g_ymt.jjcChainCount, isFinisher ? " FINISHER" : "", center.x, center.y, center.z, r, cw, g_state.dtCurrentRunes, fxH);

    if (!isFinisher) {
        g_ymt.jcChainAcceptUntil = nowSec + 0.32;
    } else {
        g_ymt.jcChainAcceptUntil = 0.0;
    }
    g_ymt.notoPending     = true;
    g_ymt.notoAtSec       = nowSec + (isFinisher ? 0.95 : 0.82);
    g_ymt.notoRewardRunes = isFinisher ? g_cfg.dtGainNotoFull : g_cfg.dtGainNotoSkill;
    g_ymt.notoIsFull      = true;
}

void ExecuteArcSlashDamage(void* wmc, void* player, float range, float cosHalfCone, float dmgMul,
                           bool upwardLaunch, bool inwardPull, float slowSec) {
    void* sm = GetSpatialMgr();
    if (!sm || !g_fnSpatialSphere || !IsValidPtr(player)) return;

    Vec3 pPos{}, camPos{}, camFwd{0, 0, 1}, camRight{1, 0, 0};
    Mtx44 vp{};
    if (!GetActorPos(player, pPos)) return;
    if (!QueryActiveCamera(vp, camPos, camFwd, camRight)) {
        camPos = {pPos.x, pPos.y + 1.6f, pPos.z};
    }
    Vec3 flatFwd = VNorm({camFwd.x, 0.0f, camFwd.z}, {0.0f, 0.0f, 1.0f});
    Vec3 gatherPt = VAdd(pPos, VMul(flatFwd, 2.35f));
    double nowSec = GetNowSec();

    float sph[4] = {pPos.x, pPos.y + 0.9f, pPos.z, range * range};
    TtlPtrVec hits{};
    g_fnSpatialSphere(sm, 0, sph, &hits);

    if (IsValidPtr(hits.data) && hits.count > 0 && hits.count < 2048) {
        for (uint32_t i = 0; i < hits.count; ++i) {
            void* e = hits.data[i];
            if (!IsValidPtr(e) || e == player || IsEnemyDead(e) || !IsHostileToPlayer(player, e)) continue;
            Vec3 ep{};
            if (!GetActorPos(e, ep)) continue;
            if (std::fabs(ep.y - pPos.y) > 2.8f) continue;

            Vec3 toE = {ep.x - pPos.x, 0.0f, ep.z - pPos.z};
            float d = VLen(toE);
            if (d > range) continue;
            if (d > 0.65f && VDot(VMul(toE, 1.0f / d), flatFwd) < cosHalfCone) continue;

            if (upwardLaunch) {
                Vec3 vertOrig = {ep.x + flatFwd.x * 0.05f, ep.y - 2.50f, ep.z + flatFwd.z * 0.05f};
                ApplyCustomCutToEnemy(wmc, player, e, dmgMul, false, 0.0f, true, 215.0f, 3.5f, vertOrig, g_cfg.dtGainHitSlash);
            } else if (inwardPull) {
                Vec3 pullOrig = VAdd(ep, VMul(flatFwd, 2.2f));
                ApplyCustomCutToEnemy(wmc, player, e, dmgMul, false, 0.0f, false, 0.0f, 0.0f, pullOrig, g_cfg.dtGainHitSlash);
                ApplyPinOrPull(e, nowSec, slowSec, true, gatherPt);
            } else {
                ApplyCustomCutToEnemy(wmc, player, e, dmgMul, false, 0.0f, false, 28.0f, 0.0f, pPos, g_cfg.dtGainHitSlash);
            }
        }
    }
    FreeTtlVec(hits);
}

void OnYamatoMeleePress(void* wmc, void* player, double nowSec, bool wDown, bool sDown) {
    if (!IsValidPtr(wmc) || !IsValidPtr(player)) return;
    g_ymt.lmbHeld         = true;
    g_ymt.lmbPressedAtSec = nowSec;
    g_ymt.flashPinged     = false;

    // 1. Check consecutive Just Judgement Cut chain window!
    if (nowSec <= g_ymt.jcChainAcceptUntil && g_ymt.jjcChainCount < g_cfg.jjcMaxChain) {
        CancelPendingNoto();
        g_ymt.move = YamatoMove::JJC_ChainCharge;
        bool onGnd = IsPlayerOnGround(player);
        float intervalMs = !onGnd
            ? 460.0f
            : (g_ymt.jjcChainCount == 0 ? 480.0f : (g_ymt.jjcChainCount == 1 ? 450.0f : 420.0f));
        g_ymt.flashAtSec = nowSec + double(intervalMs * 0.001f);
        return;
    }

    // Starting a fresh move resets previous JC chain & cancels any unfinished Noto sheath click!
    g_ymt.jjcChainCount       = 0;
    g_ymt.normalJcUsedInChain = false;
    g_state.currentJjcChain   = 0;
    CancelPendingNoto();

    Vec3 camPos{}, camFwd{0, 0, 1}, camRight{1, 0, 0};
    Mtx44 vp{};
    QueryActiveCamera(vp, camPos, camFwd, camRight);
    Vec3 flatFwd = VNorm({camFwd.x, 0.0f, camFwd.z}, {0.0f, 0.0f, 1.0f});

    bool onGround = IsPlayerOnGround(player);
    bool backToFwd = g_lock.shiftHeld && (nowSec <= g_ymt.backToFwdUntilSec);

    // 2. Aerial Moves (Aerial Cleave / Aerial Rave)
    if (!onGround) {
        if (g_lock.shiftHeld && sDown) {
            g_ymt.move               = YamatoMove::AerialCleave;
            g_ymt.aerialCleaveLanded = false;
            g_ymt.moveStartSec       = nowSec;
            g_ymt.moveEndSec         = nowSec + 0.78;
            g_ymt.flashAtSec         = nowSec + 0.48;
            TriggerWmcSlot(wmc, 2 /*UD*/, 0.78f, 1.55f);
            PlaySfx(g_sfx.aerialCleave, 1.0f);
            ApplyActorImpulse(player, {0.0f, -14.5f, 0.0f});
            LogMsg("Yamato move: AerialCleave (onGnd=0 pwFlags=0x%X)", GetActorPhysicsFlags(player));
            g_ymt.hit1Pending     = true;
            g_ymt.hit1AtSec       = nowSec + 0.14;
            g_ymt.notoPending     = true;
            g_ymt.notoAtSec       = nowSec + 0.92;
            g_ymt.notoRewardRunes = g_cfg.dtGainNotoSkill;
            g_ymt.notoIsFull      = true;
        } else {
            g_ymt.pingPongNormal  = (g_ymt.pingPongNormal == 1) ? 0 : 1;
            g_ymt.move            = (g_ymt.pingPongNormal == 1) ? YamatoMove::AerialRave_1 : YamatoMove::AerialRave_2;
            g_ymt.moveStartSec    = nowSec;
            g_ymt.moveEndSec      = nowSec + 0.56;
            g_ymt.flashAtSec      = nowSec + 0.42;
            TriggerWmcSlot(wmc, g_ymt.pingPongNormal, 0.56f, 1.45f);
            PlaySfx((g_ymt.pingPongNormal == 1) ? g_sfx.slash1 : g_sfx.slash2, 0.95f);
            ApplyActorImpulse(player, {0.0f, 2.8f, 0.0f});
            LogMsg("Yamato move: AerialRave_%d (slot=%d onGnd=0 pwFlags=0x%X)",
                   (g_ymt.pingPongNormal == 1) ? 1 : 2, g_ymt.pingPongNormal, GetActorPhysicsFlags(player));
            g_ymt.hit1Pending     = true;
            g_ymt.hit1AtSec       = nowSec + 0.10;
            g_ymt.notoPending     = true;
            g_ymt.notoAtSec       = nowSec + 0.85;
            g_ymt.notoRewardRunes = g_cfg.dtGainNotoShort;
            g_ymt.notoIsFull      = false;
        }
        return;
    }

    // 3. Void Slash (Shift + S->W + LMB): dimensional rift time-slow & gather!
    if (backToFwd) {
        g_ymt.backToFwdUntilSec = 0.0;
        g_ymt.move              = YamatoMove::VoidSlash;
        g_ymt.moveStartSec      = nowSec;
        g_ymt.moveEndSec        = nowSec + 0.82;
        g_ymt.flashAtSec        = nowSec + 0.50;
        g_ymt.pingPongIai       = (g_ymt.pingPongIai == 10) ? 11 : 10;
        TriggerWmcSlot(wmc, g_ymt.pingPongIai, 0.82f, 1.25f);
        PlaySfx(g_sfx.voidSlash, 1.0f);

        Vec3 pPos{};
        GetActorPos(player, pPos);
        Vec3 riftPos = {pPos.x + flatFwd.x * 2.4f, pPos.y + 1.05f, pPos.z + flatFwd.z * 2.4f};
        uint32_t fxH = SpawnWorldFX("dmc5_void_slash_seq", riftPos, flatFwd);
        g_ymt.activeSpheres.push_back({riftPos, 2.6f, 0.0f, 0.44f, 3});
        LogMsg("Yamato move: VoidSlash fx=%u", fxH);

        g_ymt.hit1Pending     = true;
        g_ymt.hit1AtSec       = nowSec + 0.12;
        g_ymt.notoPending     = true;
        g_ymt.notoAtSec       = nowSec + 1.02;
        g_ymt.notoRewardRunes = 1.00f;
        g_ymt.notoIsFull      = true;
        return;
    }

    // 4. Rapid Slash (Shift + W + LMB): high-speed forward dash + delayed multi-hit wake!
    if (g_lock.shiftHeld && wDown) {
        g_ymt.move         = YamatoMove::RapidSlash;
        g_ymt.moveStartSec = nowSec;
        g_ymt.moveEndSec   = nowSec + 0.64;
        g_ymt.flashAtSec   = nowSec + 0.40;
        TriggerWmcSlot(wmc, 1 /*LR*/, 0.64f, 1.75f);
        PlaySfx(g_sfx.rapidSlash, 1.0f);

        // Verified: RVA 0x00D45B90 is camera look-angle restriction, NOT step-move!
        // Drive clean collision-safe forward dash strictly via engine AddVelocity (vcall[+0x418]).
        float dist = g_cfg.rapidSlashDashDist;
        g_ymt.rapidDashDir      = flatFwd;
        g_ymt.rapidDashUntilSec = nowSec + 0.22;
        ApplyActorImpulse(player, VMul(flatFwd, 15.5f));

        Vec3 pPos{};
        if (GetActorPos(player, pPos)) {
            LogMsg("Yamato move: RapidSlash (pos=(%.1f,%.1f,%.1f) fwd=(%.2f,%.2f))",
                   pPos.x, pPos.y, pPos.z, flatFwd.x, flatFwd.z);
            Vec3 mid1 = VAdd(pPos, VMul(flatFwd, dist * 0.45f));
            Vec3 mid2 = VAdd(pPos, VMul(flatFwd, dist * 0.85f));
            g_ymt.slashWakes.push_back({nowSec + 0.16, mid1, 2.8f, g_cfg.rapidSlashDamageMul * 0.45f});
            g_ymt.slashWakes.push_back({nowSec + 0.30, mid2, 3.0f, g_cfg.rapidSlashDamageMul * 0.55f});
        } else {
            LogMsg("Yamato move: RapidSlash");
        }

        g_ymt.hit1Pending     = true;
        g_ymt.hit1AtSec       = nowSec + 0.08;
        g_ymt.notoPending     = true;
        g_ymt.notoAtSec       = nowSec + 0.88;
        g_ymt.notoRewardRunes = g_cfg.dtGainNotoSkill;
        g_ymt.notoIsFull      = true;
        return;
    }

    // 5. Upper Slash (Shift + S + LMB): vertical upward Ragdoll launch + hold-to-jump!
    if (g_lock.shiftHeld && sDown) {
        g_ymt.move             = YamatoMove::UpperSlash;
        g_ymt.upperJumpChecked = false;
        g_ymt.moveStartSec     = nowSec;
        g_ymt.moveEndSec       = nowSec + 0.68;
        g_ymt.flashAtSec       = nowSec + 0.44;
        TriggerWmcSlot(wmc, 0 /*RL*/, 0.68f, 1.50f);
        PlaySfx(g_sfx.upperSlash, 1.0f);
        LogMsg("Yamato move: UpperSlash");

        g_ymt.hit1Pending     = true;
        g_ymt.hit1AtSec       = nowSec + 0.10;
        g_ymt.notoPending     = true;
        g_ymt.notoAtSec       = nowSec + 0.90;
        g_ymt.notoRewardRunes = g_cfg.dtGainNotoSkill;
        g_ymt.notoIsFull      = true;
        return;
    }

    // 6. Ground Neutral Yamato Combo A (1 -> 2 -> 3)
    if (nowSec > g_ymt.moveEndSec + 0.42 || g_ymt.comboStep >= 3 || g_ymt.comboStep < 0) {
        g_ymt.comboStep = 1;
    } else {
        g_ymt.comboStep += 1;
    }

    if (g_ymt.comboStep == 1) {
        g_ymt.move            = YamatoMove::ComboA_1;
        g_ymt.moveStartSec    = nowSec;
        g_ymt.moveEndSec      = nowSec + 0.54;
        g_ymt.flashAtSec      = nowSec + double(g_cfg.jcFlashChargeMs * 0.001f); // 440ms!
        TriggerWmcSlot(wmc, 1 /*LR*/, 0.54f, 1.42f);
        PlaySfx(g_sfx.slash1, 0.95f);
        LogMsg("Yamato move: ComboA_1 (slot=1 onGnd=1 pwFlags=0x%X wmc=%p)", GetActorPhysicsFlags(player), wmc);
        g_ymt.hit1Pending     = true;
        g_ymt.hit1AtSec       = nowSec + 0.10;
        g_ymt.notoPending     = true;
        g_ymt.notoAtSec       = nowSec + 0.88;
        g_ymt.notoRewardRunes = g_cfg.dtGainNotoShort;
        g_ymt.notoIsFull      = false;
    } else if (g_ymt.comboStep == 2) {
        g_ymt.move            = YamatoMove::ComboA_2;
        g_ymt.moveStartSec    = nowSec;
        g_ymt.moveEndSec      = nowSec + 0.56;
        g_ymt.flashAtSec      = nowSec + 0.45;
        TriggerWmcSlot(wmc, 0 /*RL*/, 0.56f, 1.42f);
        PlaySfx(g_sfx.slash2, 0.98f);
        LogMsg("Yamato move: ComboA_2 (slot=0 wmc=%p)", wmc);
        g_ymt.hit1Pending     = true;
        g_ymt.hit1AtSec       = nowSec + 0.11;
        g_ymt.notoPending     = true;
        g_ymt.notoAtSec       = nowSec + 0.90;
        g_ymt.notoRewardRunes = g_cfg.dtGainNotoShort;
        g_ymt.notoIsFull      = false;
    } else {
        g_ymt.move            = YamatoMove::ComboA_3;
        g_ymt.moveStartSec    = nowSec;
        g_ymt.moveEndSec      = nowSec + 0.76;
        g_ymt.flashAtSec      = nowSec + 0.52;
        g_ymt.pingPongIai     = (g_ymt.pingPongIai == 10) ? 11 : 10;
        TriggerWmcSlot(wmc, g_ymt.pingPongIai, 0.76f, 1.28f);
        PlaySfx(g_sfx.slash3, 1.0f);
        LogMsg("Yamato move: ComboA_3 (slot=%d wmc=%p)", g_ymt.pingPongIai, wmc);
        g_ymt.hit1Pending     = true;
        g_ymt.hit1AtSec       = nowSec + 0.10;
        g_ymt.hit2Pending     = true;
        g_ymt.hit2AtSec       = nowSec + 0.27;
        g_ymt.notoPending     = true;
        g_ymt.notoAtSec       = nowSec + 1.12;
        g_ymt.notoRewardRunes = g_cfg.dtGainNotoFull; // Full Chiburi + Noto click +1.20 DT!
        g_ymt.notoIsFull      = true;
    }
}

void OnYamatoMeleeRelease(void* wmc, void* player, double nowSec) {
    if (!g_ymt.lmbHeld) return;
    g_ymt.lmbHeld = false;
    if (!IsValidPtr(wmc) || !IsValidPtr(player) || g_ymt.flashAtSec <= 0.0) return;

    double delta = nowSec - g_ymt.flashAtSec;
    bool onGnd = IsPlayerOnGround(player);
    double justWin = double((onGnd ? g_cfg.jcJustWindowGroundMs : g_cfg.jcJustWindowAirMs) * 0.001f);
    bool inChainOnlyJust = (g_ymt.move == YamatoMove::JJC_ChainCharge) ||
                           (g_ymt.jjcChainCount > 0) || g_ymt.normalJcUsedInChain;

    if (delta >= -0.016 && delta <= justWin) {
        // Frame-perfect Just Judgement Cut!
        FireJudgementCut(wmc, player, nowSec, true);
    } else if (delta > justWin) {
        // Late release: 1st cut becomes Normal JC; 2nd+ cut strictly ends chain per DMC5 rules!
        if (!inChainOnlyJust) {
            FireJudgementCut(wmc, player, nowSec, false);
        } else {
            g_ymt.move = YamatoMove::None;
            g_ymt.jjcChainCount = 0;
            g_ymt.normalJcUsedInChain = false;
            g_state.currentJjcChain = 0;
        }
    } else if (g_ymt.move == YamatoMove::JJC_ChainCharge) {
        // Released too early during chain charge -> chain ends cleanly
        g_ymt.move = YamatoMove::None;
        g_ymt.jjcChainCount = 0;
        g_ymt.normalJcUsedInChain = false;
        g_state.currentJjcChain = 0;
    }
}

// =========================================================================
// Mirage Blades System (wp08_001 3D Pool — All 5 Skills)
// =========================================================================
enum class BladeState {
    Condensing = 0, // Hovering before launch (Single 50ms / Blistering 220ms+stagger / Storm 520ms)
    SpiralOrbit,    // Orbiting player waist (6 blades, 3 hits durability each, max 9s)
    Flying,         // High-speed linear flight with Raytest wall check + enemy sphere check
    StuckEnemy,     // Embedded in zombie, moves with zombie, vanishes on timeout OR IsDead()!
    StuckWall       // Embedded in wall/ground, vanishes strictly after 2.0s!
};

struct ActiveMirageBlade {
    BladeState state         = BladeState::Condensing;
    Vec3       pos           = {};
    Vec3       prevPos       = {};
    Vec3       dir           = {0, 0, 1};
    Vec3       up            = {0, 1, 0};
    Vec3       localOffset   = {};
    void*      targetEnemy   = nullptr;
    void*      stuckEnemy    = nullptr;
    double     spawnSec      = 0.0;
    double     launchAtSec   = 0.0;
    double     expireAtSec   = 0.0;
    float      speed         = 46.0f;
    float      orbitAngle    = 0.0f;
    int        hitsLeft      = 1;
    bool       isStormBlade  = false;
    bool       isRainBlade   = false;
    std::unordered_map<uintptr_t, double> hitCooldowns;
};

struct HeavyRainEmitter {
    bool   active       = false;
    Vec3   centerGround = {};
    void*  primaryEnemy = nullptr;
    int    spawned      = 0;
    int    totalToSpawn = 17;
    double nextSpawnSec = 0.0;
};

struct MirageCtrl {
    bool   rmbHeld                 = false;
    bool   rmbPressedWithBackToFwd = false;
    double rmbPressedAtSec         = 0.0;
    int    shoulderSide            = 0; // 0 = left, 1 = right
    double lastSingleSec           = 0.0;
    HeavyRainEmitter rain{};
    std::vector<ActiveMirageBlade> blades;
} g_mirage;

void SpawnSingleMirageBlade(void* player, double nowSec) {
    if (nowSec - g_mirage.lastSingleSec < 0.115) return;
    g_mirage.lastSingleSec = nowSec;

    Vec3 camPos{}, camFwd{0, 0, 1}, camRight{1, 0, 0};
    Mtx44 vp{};
    if (!QueryActiveCamera(vp, camPos, camFwd, camRight)) return;

    float sideSign = (g_mirage.shoulderSide == 0) ? -1.0f : 1.0f;
    g_mirage.shoulderSide ^= 1;

    // Spawn 0.62m forward & 0.34m beside shoulder so condensing blade is clearly visible in 1P FOV!
    Vec3 spawnPos = VAdd(VAdd(VAdd(camPos, VMul(camFwd, 0.62f)), VMul(camRight, sideSign * 0.34f)), {0.0f, -0.10f, 0.0f});
    void* tgt = GetActiveOrRecentLockTarget(nowSec);

    Vec3 aimPt = VAdd(camPos, VMul(camFwd, 28.0f));
    if (tgt) {
        Vec3 head{};
        if (GetEnemyHeadPos(tgt, head)) aimPt = {head.x, head.y - 0.35f, head.z};
    }

    ActiveMirageBlade b{};
    b.state       = BladeState::Condensing;
    b.pos         = spawnPos;
    b.prevPos     = spawnPos;
    b.dir         = VNorm(VSub(aimPt, spawnPos), camFwd);
    b.up          = {0.0f, 1.0f, 0.0f};
    b.targetEnemy = tgt;
    b.spawnSec    = nowSec;
    b.launchAtSec = nowSec + 0.050; // 50ms crisp condense then fire!
    b.expireAtSec = nowSec + 1.80;
    b.speed       = g_cfg.mirageProjectileSpeed;
    g_mirage.blades.push_back(b);

    PlaySfx(g_sfx.mirageShot, 0.88f, RandRange(0.96f, 1.05f));
    LogMsg("Mirage cast: SingleBlade (side=%s tgt=%p active=%zu)",
           sideSign < 0.0f ? "L" : "R", tgt, g_mirage.blades.size());
}

// Morph helper: consumes any active Spiral Blades if morphing into Blistering/Storm/Rain
void ClearExistingSpiralBlades() {
    g_mirage.blades.erase(
        std::remove_if(g_mirage.blades.begin(), g_mirage.blades.end(),
                       [](const ActiveMirageBlade& b) { return b.state == BladeState::SpiralOrbit; }),
        g_mirage.blades.end());
}

void CastSpiralBlades(void* wmc, void* player, double nowSec) {
    if (!TrySpendDevilTrigger(1.0f)) return;
    ClearExistingSpiralBlades();

    Vec3 pPos{};
    if (!GetActorPos(player, pPos)) return;
    for (int i = 0; i < 6; ++i) {
        float ang = (float(i) / 6.0f) * 6.2831853f;
        ActiveMirageBlade b{};
        b.state       = BladeState::SpiralOrbit;
        b.orbitAngle  = ang;
        b.pos         = {pPos.x + std::cos(ang) * g_cfg.spiralRadius, pPos.y + 1.02f, pPos.z + std::sin(ang) * g_cfg.spiralRadius};
        b.prevPos     = b.pos;
        b.dir         = {-std::sin(ang), 0.0f, std::cos(ang)}; // clockwise tangent!
        b.up          = {0.0f, 1.0f, 0.0f};
        b.spawnSec    = nowSec;
        b.expireAtSec = nowSec + double(g_cfg.spiralDurationSec);
        b.hitsLeft    = std::max(1, g_cfg.spiralHitsPerBlade);
        g_mirage.blades.push_back(b);
    }
    PlaySfx(g_sfx.spiralAppear, 1.0f);
    LogMsg("Mirage cast: SpiralBlades (6 blades, remDT=%.2f)", g_state.dtCurrentRunes);

    // Initial knockback stagger on adjacent贴身 zombies within 1.8m
    if (IsValidPtr(wmc)) {
        ExecuteArcSlashDamage(wmc, player, 1.85f, -1.0f, 0.25f, false, false, 0.0f);
    }
}

void CastBlisteringBlades(void* player, double nowSec) {
    if (!TrySpendDevilTrigger(1.0f)) return;
    ClearExistingSpiralBlades();

    Vec3 camPos{}, camFwd{0, 0, 1}, camRight{1, 0, 0};
    Mtx44 vp{};
    if (!QueryActiveCamera(vp, camPos, camFwd, camRight)) return;
    void* tgt = GetActiveOrRecentLockTarget(nowSec);

    Vec3 aimPt = VAdd(camPos, VMul(camFwd, 25.0f));
    if (tgt) {
        Vec3 head{};
        if (GetEnemyHeadPos(tgt, head)) aimPt = {head.x, head.y - 0.35f, head.z};
    }

    // 7 blades arranged in a crescent arch visibly in front of 1P FOV, firing every 55ms
    const float archAngles[7] = {-1.15f, 1.15f, -0.78f, 0.78f, -0.40f, 0.40f, 0.0f};
    for (int i = 0; i < 7; ++i) {
        float a = archAngles[i];
        Vec3 off = VAdd(VAdd(VMul(camFwd, 0.68f), VMul(camRight, std::sin(a) * 0.72f)),
                        {0.0f, std::cos(a) * 0.38f - 0.08f, 0.0f});
        ActiveMirageBlade b{};
        b.state       = BladeState::Condensing;
        b.localOffset = off;
        b.pos         = VAdd(camPos, off);
        b.prevPos     = b.pos;
        b.dir         = VNorm(VSub(aimPt, b.pos), camFwd);
        b.up          = {0.0f, 1.0f, 0.0f};
        b.targetEnemy = tgt;
        b.spawnSec    = nowSec;
        b.launchAtSec = nowSec + 0.22 + double(i) * 0.055;
        b.expireAtSec = b.launchAtSec + 1.80;
        b.speed       = g_cfg.mirageProjectileSpeed * 1.12f;
        g_mirage.blades.push_back(b);
    }
    PlaySfx(g_sfx.blisterAppear, 1.0f);
    LogMsg("Mirage cast: BlisteringBlades (7 blades, remDT=%.2f)", g_state.dtCurrentRunes);
}

void CastStormBlades(void* player, double nowSec) {
    if (!TrySpendDevilTrigger(1.0f)) return;
    ClearExistingSpiralBlades();

    Vec3 camPos{}, camFwd{0, 0, 1}, camRight{1, 0, 0};
    Mtx44 vp{};
    QueryActiveCamera(vp, camPos, camFwd, camRight);

    void* tgt = GetActiveOrRecentLockTarget(nowSec);
    Vec3 ringCenter = VAdd(camPos, VMul(VNorm({camFwd.x, 0.0f, camFwd.z}), 4.5f));
    ringCenter.y -= 0.55f;
    if (tgt) {
        Vec3 ep{};
        if (GetActorPos(tgt, ep)) ringCenter = {ep.x, ep.y + 0.95f, ep.z};
    }

    for (int i = 0; i < 6; ++i) {
        float ang = (float(i) / 6.0f) * 6.2831853f;
        Vec3 radial = {std::cos(ang) * g_cfg.stormRingRadius, 0.0f, std::sin(ang) * g_cfg.stormRingRadius};
        ActiveMirageBlade b{};
        b.state        = BladeState::Condensing;
        b.isStormBlade = true;
        b.orbitAngle   = ang;
        b.targetEnemy  = tgt;
        b.localOffset  = ringCenter; // fallback world anchor if unlocked
        b.pos          = VAdd(ringCenter, radial);
        b.prevPos      = b.pos;
        b.dir          = VNorm(VMul(radial, -1.0f)); // pointing inward at zombie waist!
        b.up           = {0.0f, 1.0f, 0.0f};
        b.spawnSec     = nowSec;
        b.launchAtSec  = nowSec + double(g_cfg.stormHoverSec);
        b.expireAtSec  = b.launchAtSec + 0.22;
        b.speed        = 28.0f;
        g_mirage.blades.push_back(b);
    }
    PlaySfx(g_sfx.stormAppear, 1.0f);
    LogMsg("Mirage cast: StormBlades (6 blades, tgt=%p, remDT=%.2f)", tgt, g_state.dtCurrentRunes);
}

void CastHeavyRainBlades(void* player, double nowSec) {
    if (!TrySpendDevilTrigger(1.0f)) return;
    ClearExistingSpiralBlades();

    Vec3 camPos{}, camFwd{0, 0, 1}, camRight{1, 0, 0};
    Mtx44 vp{};
    QueryActiveCamera(vp, camPos, camFwd, camRight);

    void* tgt = GetActiveOrRecentLockTarget(nowSec);
    Vec3 groundPt = VAdd(camPos, VMul(VNorm({camFwd.x, 0.0f, camFwd.z}), 5.5f));
    groundPt.y -= 1.5f;
    if (tgt) {
        Vec3 ep{};
        if (GetActorPos(tgt, ep)) groundPt = ep;
    }

    g_mirage.rain.active       = true;
    g_mirage.rain.centerGround = groundPt;
    g_mirage.rain.primaryEnemy = tgt;
    g_mirage.rain.spawned      = 0;
    g_mirage.rain.totalToSpawn = 17;
    g_mirage.rain.nextSpawnSec = nowSec + 0.24;
    PlaySfx(g_sfx.rainAppear, 1.0f);
    LogMsg("Mirage cast: HeavyRainBlades (17 blades, tgt=%p, remDT=%.2f)", tgt, g_state.dtCurrentRunes);
}

void OnMirageFirePress(void* player, double nowSec) {
    if (g_mirage.rmbHeld) return;
    g_mirage.rmbHeld                 = true;
    g_mirage.rmbPressedAtSec         = nowSec;
    g_mirage.rmbPressedWithBackToFwd = (g_lock.shiftHeld && nowSec <= g_ymt.backToFwdUntilSec);
    // 0ms instant free single Mirage Blade on press (100% concurrent, never interrupts Yamato or Noto!)
    SpawnSingleMirageBlade(player, nowSec);
}

void OnMirageFireRelease(void* wmc, void* player, double nowSec, bool wDown, bool sDown) {
    if (!g_mirage.rmbHeld) return;
    bool hadBackToFwd = g_mirage.rmbPressedWithBackToFwd;
    g_mirage.rmbHeld                 = false;
    g_mirage.rmbPressedWithBackToFwd = false;

    double heldMs = (nowSec - g_mirage.rmbPressedAtSec) * 1000.0;
    if (heldMs < double(g_cfg.mirageHoldThresholdMs)) {
        return; // Short tap -> already fired free single Mirage Blade!
    }

    // 120ms release-grace window so simultaneous Shift + W/S + RMB release reliably dispatches Blistering / Storm!
    bool shiftGrace = g_lock.shiftHeld || ((nowSec - g_ymt.shiftLastDownSec) <= 0.12);
    bool wGrace     = wDown || ((nowSec - g_ymt.shiftWLastDownSec) <= 0.12);
    bool sGrace     = sDown || ((nowSec - g_ymt.shiftSLastDownSec) <= 0.12);

    if (shiftGrace && (hadBackToFwd || nowSec <= g_ymt.backToFwdUntilSec)) {
        g_ymt.backToFwdUntilSec = 0.0;
        CastHeavyRainBlades(player, nowSec);
    } else if (shiftGrace && wGrace && (!sGrace || g_ymt.shiftWLastDownSec >= g_ymt.shiftSLastDownSec)) {
        CastBlisteringBlades(player, nowSec);
    } else if (shiftGrace && sGrace) {
        CastStormBlades(player, nowSec);
    } else {
        CastSpiralBlades(wmc, player, nowSec);
    }
}

void UpdateMirageBlades(void* wmc, void* player, double nowSec, float dt) {
    // 1. Update Heavy Rain overhead spawner
    if (g_mirage.rain.active && nowSec >= g_mirage.rain.nextSpawnSec) {
        if (IsValidPtr(g_mirage.rain.primaryEnemy) && !IsEnemyDead(g_mirage.rain.primaryEnemy)) {
            Vec3 ep{};
            if (GetActorPos(g_mirage.rain.primaryEnemy, ep)) g_mirage.rain.centerGround = ep;
        }
        if (g_mirage.rain.spawned == 0) {
            PlaySfx(g_sfx.rainVolley, 1.0f);
        }

        float rad = (g_mirage.rain.spawned == 0) ? 0.15f : std::sqrt(RandRange(0.0f, 1.0f)) * g_cfg.heavyRainRadius;
        float ang = RandRange(0.0f, 6.2831853f);
        Vec3 dropXZ = {g_mirage.rain.centerGround.x + std::cos(ang) * rad,
                       g_mirage.rain.centerGround.y + g_cfg.heavyRainHeight,
                       g_mirage.rain.centerGround.z + std::sin(ang) * rad};

        ActiveMirageBlade b{};
        b.state       = BladeState::Flying;
        b.isRainBlade = true;
        b.pos         = dropXZ;
        b.prevPos     = dropXZ;
        b.dir         = {0.0f, -1.0f, 0.0f}; // vertical rain!
        b.up          = {1.0f, 0.0f, 0.0f};
        b.localOffset = {dropXZ.x, g_mirage.rain.centerGround.y, dropXZ.z}; // ground floor Y
        b.spawnSec    = nowSec;
        b.launchAtSec = nowSec;
        b.expireAtSec = nowSec + 1.20;
        b.speed       = 42.0f;
        g_mirage.blades.push_back(b);

        g_mirage.rain.spawned += 1;
        g_mirage.rain.nextSpawnSec = nowSec + 0.125;
        if (g_mirage.rain.spawned >= g_mirage.rain.totalToSpawn) {
            g_mirage.rain.active = false;
        }
    }

    if (g_mirage.blades.empty()) return;

    Vec3 pPos{}, camPos{}, camFwd{0, 0, 1}, camRight{1, 0, 0};
    Mtx44 vp{};
    bool hasPlayer = IsValidPtr(player) && GetActorPos(player, pPos);
    QueryActiveCamera(vp, camPos, camFwd, camRight);
    void* sm = GetSpatialMgr();

    bool stormVolleySfxPlayed = false;
    bool blisterSfxPlayed     = false;

    for (size_t i = 0; i < g_mirage.blades.size();) {
        ActiveMirageBlade& b = g_mirage.blades[i];

        if (nowSec >= b.expireAtSec || b.hitsLeft <= 0) {
            if (b.state == BladeState::StuckWall) {
                LogMsg("Mirage vanished: state=StuckWall pos=(%.1f,%.1f,%.1f)",
                       b.pos.x, b.pos.y, b.pos.z);
            } else if (b.state == BladeState::StuckEnemy) {
                LogMsg("Mirage vanished: state=StuckEnemy (enemyDead=0 timeout) e=%p pos=(%.1f,%.1f,%.1f)",
                       b.stuckEnemy, b.pos.x, b.pos.y, b.pos.z);
            } else if (b.state == BladeState::Flying && !b.isRainBlade && !b.isStormBlade) {
                LogMsg("Mirage expired mid-air: dist=%.1fm pos=(%.1f,%.1f,%.1f)",
                       VLen(VSub(b.pos, camPos)), b.pos.x, b.pos.y, b.pos.z);
            }
            g_mirage.blades.erase(g_mirage.blades.begin() + static_cast<ptrdiff_t>(i));
            continue;
        }

        if (b.state == BladeState::StuckWall) {
            // Disappears strictly after mirageWallStickSec (2.0s)!
            ++i;
            continue;
        }

        if (b.state == BladeState::StuckEnemy) {
            // Immediately vanish if zombie dies (IsDead())! Otherwise follow zombie chest/torso!
            if (!IsValidPtr(b.stuckEnemy) || IsEnemyDead(b.stuckEnemy)) {
                LogMsg("Mirage vanished: state=StuckEnemy (enemyDead=1) e=%p pos=(%.1f,%.1f,%.1f)",
                       b.stuckEnemy, b.pos.x, b.pos.y, b.pos.z);
                g_mirage.blades.erase(g_mirage.blades.begin() + static_cast<ptrdiff_t>(i));
                continue;
            }
            Vec3 ep{};
            if (GetActorPos(b.stuckEnemy, ep)) {
                b.pos = VAdd(ep, b.localOffset);
                b.prevPos = b.pos;
            }
            ++i;
            continue;
        }

        if (b.state == BladeState::SpiralOrbit) {
            if (!hasPlayer) { ++i; continue; }
            b.prevPos     = b.pos;
            b.orbitAngle -= dt * 11.2f; // ~1.8 rev/sec clockwise
            b.pos = {pPos.x + std::cos(b.orbitAngle) * g_cfg.spiralRadius,
                     pPos.y + 1.02f,
                     pPos.z + std::sin(b.orbitAngle) * g_cfg.spiralRadius};
            b.dir = {-std::sin(b.orbitAngle), 0.0f, std::cos(b.orbitAngle)};

            // Check enemy contact around blade (query centered at feet-level pPos.y+0.5f with generous radius
            // because SpatialMgr indexes actors by feet origin ep.y!)
            if (sm && g_fnSpatialSphere && IsValidPtr(wmc)) {
                float sph[4] = {b.pos.x, pPos.y + 0.5f, b.pos.z, 2.15f * 2.15f};
                TtlPtrVec hits{};
                g_fnSpatialSphere(sm, 0, sph, &hits);
                if (IsValidPtr(hits.data) && hits.count > 0 && hits.count < 512) {
                    for (uint32_t k = 0; k < hits.count && b.hitsLeft > 0; ++k) {
                        void* e = hits.data[k];
                        if (!IsValidPtr(e) || e == player || IsEnemyDead(e) || !IsHostileToPlayer(player, e)) continue;
                        Vec3 ep{}, eh{};
                        if (!GetActorPos(e, ep)) continue;
                        if (!GetEnemyHeadPos(e, eh)) eh = {ep.x, ep.y + 1.65f, ep.z};
                        if (b.pos.y < ep.y - 0.45f || b.pos.y > eh.y + 0.45f) continue;
                        if (std::hypot(b.pos.x - ep.x, b.pos.z - ep.z) > 1.05f) continue;
                        uintptr_t ek = reinterpret_cast<uintptr_t>(e);
                        if (nowSec - b.hitCooldowns[ek] < 0.34) continue;
                        b.hitCooldowns[ek] = nowSec;
                        float hpBefore = 0.0f, hpMax = 0.0f, hpAfter = 0.0f;
                        ReadEnemyHealth(e, hpBefore, hpMax);
                        ApplyCustomCutToEnemy(wmc, player, e, 1.0f, true, g_cfg.mirageFixedDamage,
                                              false, 22.0f, 0.0f, pPos, g_cfg.dtGainHitMirage);
                        ReadEnemyHealth(e, hpAfter, hpMax);
                        PlaySfx(g_sfx.miragePierce, 0.75f, RandRange(0.95f, 1.06f));
                        b.hitsLeft -= 1;
                        LogMsg("Spiral hit ENEMY: e=%p hp=%.0f->%.0f dead=%d hitsLeft=%d",
                               e, hpBefore, hpAfter, IsEnemyDead(e) ? 1 : 0, b.hitsLeft);
                        if (b.hitsLeft <= 0) {
                            PlaySfx(g_sfx.spiralShatter, 0.85f);
                            LogMsg("Spiral blade SHATTERED (3/3 hits exhausted)");
                        }
                    }
                }
                FreeTtlVec(hits);
            }
            ++i;
            continue;
        }

        if (b.state == BladeState::Condensing) {
            if (b.isStormBlade) {
                Vec3 center = b.localOffset;
                if (IsValidPtr(b.targetEnemy) && !IsEnemyDead(b.targetEnemy)) {
                    Vec3 ep{};
                    if (GetActorPos(b.targetEnemy, ep)) {
                        center = {ep.x, ep.y + 0.95f, ep.z};
                        b.localOffset = center;
                    }
                }
                b.orbitAngle += dt * 4.2f;
                Vec3 rad = {std::cos(b.orbitAngle) * g_cfg.stormRingRadius, 0.0f, std::sin(b.orbitAngle) * g_cfg.stormRingRadius};
                b.pos     = VAdd(center, rad);
                b.prevPos = b.pos;
                b.dir     = VNorm(VMul(rad, -1.0f));
                if (nowSec >= b.launchAtSec) {
                    b.state = BladeState::Flying;
                    if (!stormVolleySfxPlayed) {
                        stormVolleySfxPlayed = true;
                        PlaySfx(g_sfx.stormVolley, 1.0f);
                    }
                }
            } else {
                // Single or Blistering shoulder-anchored condense
                if (VLen(b.localOffset) > 0.01f) {
                    b.pos = VAdd(camPos, b.localOffset);
                }
                if (IsValidPtr(b.targetEnemy) && !IsEnemyDead(b.targetEnemy)) {
                    Vec3 head{};
                    if (GetEnemyHeadPos(b.targetEnemy, head)) {
                        b.dir = VNorm(VSub({head.x, head.y - 0.35f, head.z}, b.pos), camFwd);
                    }
                }
                b.prevPos = b.pos;
                if (nowSec >= b.launchAtSec) {
                    b.state = BladeState::Flying;
                    if (VLen(b.localOffset) > 0.01f && !blisterSfxPlayed) {
                        blisterSfxPlayed = true;
                        PlaySfx(g_sfx.blisterVolley, 0.92f);
                    }
                }
            }
            ++i;
            continue;
        }

        // BladeState::Flying
        b.prevPos = b.pos;
        Vec3 stepVec = VMul(b.dir, b.speed * dt);
        float stepLen = VLen(stepVec);
        Vec3 nextPos = VAdd(b.pos, stepVec);

        // 1. Continuous swept-segment enemy collision along [b.pos, nextPos] BEFORE wall raytest!
        //    - Query centered slightly lower (mid.y - 0.85m) with radius = 0.5*stepLen + 2.35m (2.65m for rain)
        //      because SpatialMgr indexes actors at feet origin ep.y while chest-height blades fly ~1.3m higher!
        //    - Also always include b.targetEnemy directly so locked target can never slip between spatial cells.
        bool hitEnemy = false;
        if (sm && g_fnSpatialSphere && IsValidPtr(wmc) && hasPlayer) {
            Vec3 mid = VMul(VAdd(b.pos, nextPos), 0.5f);
            float qRad = 0.5f * stepLen + (b.isRainBlade ? 2.65f : 2.35f);
            float sph[4] = {mid.x, mid.y - 0.85f, mid.z, qRad * qRad};
            TtlPtrVec hits{};
            g_fnSpatialSphere(sm, 0, sph, &hits);

            struct SegHitCand {
                void* enemy;
                float t;
                Vec3  hitPt;
                Vec3  ep;
                Vec3  eh;
            };
            std::vector<SegHitCand> segHits;
            auto evalCand = [&](void* e) {
                if (!IsValidPtr(e) || e == player || IsEnemyDead(e) || !IsHostileToPlayer(player, e)) return;
                for (const auto& ex : segHits) {
                    if (ex.enemy == e) return;
                }
                Vec3 ep{}, eh{};
                if (!GetActorPos(e, ep)) return;
                if (!GetEnemyHeadPos(e, eh)) eh = {ep.x, ep.y + 1.65f, ep.z};

                // Closest point on segment [b.pos, nextPos] to zombie vertical trunk axis (ep.x, *, ep.z)
                float s2xz = stepVec.x * stepVec.x + stepVec.z * stepVec.z;
                float t = 0.0f;
                if (s2xz > 1e-6f) {
                    t = ((ep.x - b.pos.x) * stepVec.x + (ep.z - b.pos.z) * stepVec.z) / s2xz;
                } else if (std::fabs(stepVec.y) > 1e-5f) {
                    float midY = 0.5f * (ep.y + eh.y);
                    t = (midY - b.pos.y) / stepVec.y;
                }
                t = std::max(0.0f, std::min(1.0f, t));
                Vec3 hitPt = VAdd(b.pos, VMul(stepVec, t));

                float yMin = ep.y - 0.35f;
                float yMax = eh.y + 0.40f;
                if (b.isRainBlade) {
                    float segMinY = std::min(b.pos.y, nextPos.y);
                    float segMaxY = std::max(b.pos.y, nextPos.y);
                    if (segMaxY < yMin || segMinY > yMax) return;
                } else {
                    if (hitPt.y < yMin || hitPt.y > yMax) return;
                }
                float dxz = std::hypot(hitPt.x - ep.x, hitPt.z - ep.z);
                float hitR = b.isRainBlade ? 1.45f : 0.95f;
                if (dxz > hitR) return;
                segHits.push_back({e, t, hitPt, ep, eh});
            };

            if (IsValidPtr(hits.data) && hits.count > 0 && hits.count < 512) {
                for (uint32_t k = 0; k < hits.count; ++k) {
                    evalCand(hits.data[k]);
                }
            }
            FreeTtlVec(hits);
            if (IsValidPtr(b.targetEnemy)) {
                evalCand(b.targetEnemy);
            }

            if (!segHits.empty()) {
                std::sort(segHits.begin(), segHits.end(),
                          [](const SegHitCand& a, const SegHitCand& c) { return a.t < c.t; });
                for (const auto& cand : segHits) {
                    void* e = cand.enemy;
                    const Vec3& ep = cand.ep;
                    float hpBefore = 0.0f, hpMax = 0.0f, hpAfter = 0.0f;
                    ReadEnemyHealth(e, hpBefore, hpMax);

                    if (b.isStormBlade) {
                        // Storm Blades: launch zombie straight into sky in full Ragdoll!
                        Vec3 flatFwd = VNorm({camFwd.x, 0.0f, camFwd.z}, {0, 0, 1});
                        Vec3 vertOrig = {ep.x + flatFwd.x * 0.05f, ep.y - 2.50f, ep.z + flatFwd.z * 0.05f};
                        ApplyCustomCutToEnemy(wmc, player, e, 1.0f, true, g_cfg.mirageFixedDamage,
                                              true, g_cfg.stormLaunchForce, 3.5f, vertOrig, g_cfg.dtGainHitMirage);
                        ReadEnemyHealth(e, hpAfter, hpMax);
                        PlaySfx(g_sfx.miragePierce, 0.85f);
                        LogMsg("Mirage Storm hit ENEMY: e=%p hp=%.0f->%.0f dead=%d (Storm launch impulse force=%.1f upLift=3.5)",
                               e, hpBefore, hpAfter, IsEnemyDead(e) ? 1 : 0, g_cfg.stormLaunchForce);
                        b.hitsLeft = 0; // Storm blades pierce through and dissipate!
                        hitEnemy = true;
                        break;
                    } else if (b.isRainBlade) {
                        // Heavy Rain: once per enemy per blade -> fixed damage + 2.8s Pinning / Time-Freeze!
                        uintptr_t ek = reinterpret_cast<uintptr_t>(e);
                        if (b.hitCooldowns.find(ek) != b.hitCooldowns.end()) continue;
                        b.hitCooldowns[ek] = nowSec;
                        ApplyCustomCutToEnemy(wmc, player, e, 1.0f, true, g_cfg.mirageFixedDamage * 0.65f,
                                              false, 0.0f, 0.0f, b.pos, g_cfg.dtGainHitMirage * 0.5f);
                        ApplyPinOrPull(e, nowSec, g_cfg.heavyRainPinSec, false, {});
                        ReadEnemyHealth(e, hpAfter, hpMax);
                        bool animFroze = (g_pinnedEnemies.find(ek) != g_pinnedEnemies.end()) && g_pinnedEnemies[ek].animFrozen;
                        LogMsg("Mirage HeavyRain hit ENEMY: e=%p dmg=%.0f hp=%.0f->%.0f dead=%d pin=%.1fs (SetDontApplyAnim=%d)",
                               e, g_cfg.mirageFixedDamage * 0.65f, hpBefore, hpAfter,
                               IsEnemyDead(e) ? 1 : 0, g_cfg.heavyRainPinSec, animFroze ? 1 : 0);
                        // Rain blade continues straight into ground and sticks for 2.0s!
                    } else {
                        // Single / Blistering: fixed damage + stick visibly on chest surface until timeout or IsDead()!
                        ApplyCustomCutToEnemy(wmc, player, e, 1.0f, true, g_cfg.mirageFixedDamage,
                                              false, 18.0f, 0.0f, b.prevPos, g_cfg.dtGainHitMirage);
                        ReadEnemyHealth(e, hpAfter, hpMax);
                        bool deadNow = IsEnemyDead(e);
                        PlaySfx(g_sfx.miragePierce, 0.85f, RandRange(0.95f, 1.06f));
                        b.state       = BladeState::StuckEnemy;
                        b.stuckEnemy  = e;
                        // Anchor on torso surface slightly pulled back (-0.22m along flight dir) so blue hilt protrudes cleanly!
                        Vec3 surfPt   = VSub(cand.hitPt, VMul(b.dir, 0.22f));
                        b.localOffset = VSub(surfPt, ep);
                        float hLen    = std::hypot(b.localOffset.x, b.localOffset.z);
                        if (hLen > 0.42f) {
                            float sc = 0.42f / hLen;
                            b.localOffset.x *= sc;
                            b.localOffset.z *= sc;
                        }
                        b.localOffset.y = std::max(0.65f, std::min(1.48f, b.localOffset.y));
                        b.pos         = VAdd(ep, b.localOffset);
                        b.expireAtSec = nowSec + double(g_cfg.mirageEnemyStickSec);
                        Vec3 toCam    = VNorm(VSub(camPos, b.pos), {0.0f, 1.0f, 0.0f});
                        bool occ      = !HasLineOfSight(player, camPos, VAdd(b.pos, VMul(toCam, 0.55f)));
                        LogMsg("Mirage hit ENEMY: e=%p dmg=%.0f hp=%.0f->%.0f dead=%d dist=%.1fm occluded=%d",
                               e, g_cfg.mirageFixedDamage, hpBefore, hpAfter, deadNow ? 1 : 0,
                               VLen(VSub(b.pos, camPos)), occ ? 1 : 0);
                        hitEnemy = true;
                        break;
                    }
                }
            }
        }

        if (hitEnemy) {
            if (b.hitsLeft <= 0) {
                g_mirage.blades.erase(g_mirage.blades.begin() + static_cast<ptrdiff_t>(i));
            } else {
                ++i;
            }
            continue;
        }

        // 2. Check wall / ground impact -> stick visibly on surface for strictly 2.0s (g_cfg.mirageWallStickSec)!
        bool hitWall = false;
        if (b.isRainBlade && nextPos.y <= b.localOffset.y + 0.35f) {
            nextPos.y = b.localOffset.y + 0.56f; // Hilt/shaft proudly protruding above asphalt/grass!
            hitWall = true;
            PlaySfx(g_sfx.rainPin, 0.55f, RandRange(0.94f, 1.08f));
        } else if (hasPlayer && !HasLineOfSight(player, b.pos, nextPos)) {
            // Binary search exact impact point along [b.pos, nextPos] so blade embeds cleanly in surface instead of behind wall!
            Vec3 lo = b.pos, hi = nextPos;
            for (int iter = 0; iter < 6; ++iter) {
                Vec3 midPt = VMul(VAdd(lo, hi), 0.5f);
                if (HasLineOfSight(player, b.pos, midPt)) {
                    lo = midPt;
                } else {
                    hi = midPt;
                }
            }
            // Pull guard back 0.26m along -dir so blade tip (Z=+0.87m) sticks into wall while hilt protrudes cleanly!
            nextPos = VSub(lo, VMul(b.dir, 0.26f));
            hitWall = true;
        }

        b.pos = nextPos;
        if (hitWall) {
            if (b.isStormBlade) {
                g_mirage.blades.erase(g_mirage.blades.begin() + static_cast<ptrdiff_t>(i));
                continue;
            }
            b.state       = BladeState::StuckWall;
            b.expireAtSec = nowSec + double(g_cfg.mirageWallStickSec); // 2.0s!
            if (!b.isRainBlade) {
                Vec3 testPt = VSub(b.pos, VMul(b.dir, 0.25f));
                bool occ = hasPlayer ? !HasLineOfSight(player, camPos, testPt) : false;
                LogMsg("Mirage hit WALL: pos=(%.1f,%.1f,%.1f) dist=%.1fm occluded=%d",
                       b.pos.x, b.pos.y, b.pos.z, VLen(VSub(b.pos, camPos)), occ ? 1 : 0);
            }
        }
        ++i;
    }
}

// =========================================================================
// Main Per-Frame Combat Tick & Thread-Safe Render Snapshot Builder
// =========================================================================
SRWLOCK g_snapLock = SRWLOCK_INIT;
RenderFrameSnapshot g_latestSnap;
// Direct read-only query against gamedll's CMenuLevel singleton (+0x01C16470):
//   +0xA98 = active menu screen ID (-1 when in active gameplay, >=0 in MainMenu/Pause/Inventory/Blueprints/Map/Shop)
//   +0xAA0 = secondary/overlay menu screen ID (-1 when none)
//   +0xA8C = EMenuState (0=none, 1=common, 2=main, 3=ingame_sp, 4=ingame_mp)
//   +0xAA4 = m_menuMode (0 when closed)
// Pure read-only memory access -> safe from both main thread and DX11 Present even when single-player is paused!
bool QueryLiveGameMenuActive(int32_t* outScr = nullptr, int32_t* outSub = nullptr,
                             int32_t* outState = nullptr, int32_t* outMode = nullptr) {
    int32_t scr = -1, sub = -1, st = 0, md = 0;
    bool active = false;
    if (g_gameBase) {
        void* menuLvl = *reinterpret_cast<void**>(g_gameBase + RVA_GAME_GLOBAL_MENULEVEL);
        if (IsReadablePtr(menuLvl, 0xAB0)) {
            const auto* b = reinterpret_cast<const uint8_t*>(menuLvl);
            st  = *reinterpret_cast<const int32_t*>(b + 0xA8C);
            scr = *reinterpret_cast<const int32_t*>(b + 0xA98);
            sub = *reinterpret_cast<const int32_t*>(b + 0xAA0);
            md  = *reinterpret_cast<const int32_t*>(b + 0xAA4);
            active = (scr >= 0) || (sub >= 0);
        }
    }
    if (outScr)   *outScr   = scr;
    if (outSub)   *outSub   = sub;
    if (outState) *outState = st;
    if (outMode)  *outMode  = md;
    return active;
}

double g_prevTickSec = 0.0;
bool g_prevWinLmb = false;
bool g_prevWinRmb = false;
bool g_prevHoldingLog = false;
int  g_prevInputGateLog = -1;
int  g_prevMenuLog = -1;

struct AtomicTickGuard {
    std::atomic<bool>& flag;
    ~AtomicTickGuard() { flag.store(false, std::memory_order_release); }
};

void TickCombatFrame() {
    if (g_inTick.exchange(true, std::memory_order_acquire)) return;
    AtomicTickGuard tickGuard{g_inTick};

    double nowSec = GetNowSec();
    // Run at most once per game frame (~240Hz cap) when invoked from AnimTrackInstance::Update
    if (g_prevTickSec > 0.0 && (nowSec - g_prevTickSec) < 0.004) return;

    int32_t mScr = -1, mSub = -1, mSt = 0, mMd = 0;
    bool menuActive = QueryLiveGameMenuActive(&mScr, &mSub, &mSt, &mMd);
    g_state.uiMenuActive = menuActive;
    int menuNow = menuActive ? 1 : 0;
    if (menuNow != g_prevMenuLog) {
        g_prevMenuLog = menuNow;
        LogMsg("UI Menu state -> %s (CMenuLevel scr=%d sub=%d st=%d mode=%d)",
               menuActive ? "OPEN" : "CLOSED", mScr, mSub, mSt, mMd);
    }

    float dt = (g_prevTickSec > 0.0) ? static_cast<float>(nowSec - g_prevTickSec) : (1.0f / 60.0f);
    g_prevTickSec = nowSec;
    dt = std::max(0.0005f, std::min(0.10f, dt));

    if (g_state.dtFlashTimer > 0.0f) g_state.dtFlashTimer = std::max(0.0f, g_state.dtFlashTimer - dt);
    if (g_state.sheathFlashAlpha > 0.0f) g_state.sheathFlashAlpha = std::max(0.0f, g_state.sheathFlashAlpha - dt * 4.2f);

    void* player = GetLocalPlayer();
    void* eqWpn  = GetEquippedWeapon(player);
    bool holding = IsYamatoDesc(eqWpn);
    g_state.holdingYamato = holding;

    // Resolve player's WeaponMeleeController* (HumanPlayer + 0x0C10, verified in gamedll 0xBB83FA & 0xDBDA0B!)
    void* wmc = nullptr;
    if (IsReadablePtr(player, 0x0C18)) {
        void* cand = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(player) + 0x0C10);
        if (IsReadablePtr(cand, 0x330) && GetWmcOwnerPlayer(cand) == player) {
            wmc = cand;
            g_ymt.lastWmc = cand;
        }
    }
    if (!IsValidPtr(wmc) && IsValidPtr(g_ymt.lastWmc) && GetWmcOwnerPlayer(g_ymt.lastWmc) == player) {
        wmc = g_ymt.lastWmc;
    }

    if (holding != g_prevHoldingLog) {
        g_prevHoldingLog = holding;
        Mtx44 dbgVp{};
        Vec3 dbgPos{}, dbgFwd{}, dbgR{};
        bool camOk = QueryActiveCamera(dbgVp, dbgPos, dbgFwd, dbgR);
        bool onGnd = IsValidPtr(player) ? IsPlayerOnGround(player) : true;
        uint16_t pwFlags = IsValidPtr(player) ? GetActorPhysicsFlags(player) : 0;
        LogMsg("Yamato equip state -> %s (player=%p wmc=%p camOk=%d onGnd=%d pwFlags=0x%X uiMenu=%d dt=%.2f cam=(%.1f,%.1f,%.1f) fwd=(%.2f,%.2f,%.2f))",
               holding ? "EQUIPPED" : "UNEQUIPPED", player, wmc, camOk ? 1 : 0, onGnd ? 1 : 0, pwFlags,
               g_state.uiMenuActive ? 1 : 0, g_state.dtCurrentRunes,
               dbgPos.x, dbgPos.y, dbgPos.z, dbgFwd.x, dbgFwd.y, dbgFwd.z);
    }

    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    if (fg) GetWindowThreadProcessId(fg, &fgPid);
    bool fgOk = (fgPid == GetCurrentProcessId());
    bool appActive = fgOk && !YamatoCombat::IsInAnyGameMenu();
    bool readOk = IsReadablePtr(player, 0x2888);

    if (holding) {
        int gateNow = (appActive && readOk) ? 1 : 0;
        if (gateNow != g_prevInputGateLog) {
            g_prevInputGateLog = gateNow;
            LogMsg("Yamato input gate -> %s (fgOk=%d uiMenu=%d f9Menu=%d readOk=%d)",
                   gateNow ? "ACTIVE" : "BLOCKED", fgOk ? 1 : 0, g_state.uiMenuActive ? 1 : 0,
                   YamatoRenderer::IsMenuOpen() ? 1 : 0, readOk ? 1 : 0);
        }
    } else {
        g_prevInputGateLog = -1;
    }

    if (holding && readOk && appActive) {
        // Keep stamina full & right-click aim flag 0 while holding Yamato!
        float* stam = reinterpret_cast<float*>(reinterpret_cast<uint8_t*>(player) + 0x2884);
        if (*stam < 1.0f) *stam = 1.0f;
        *reinterpret_cast<uint8_t*>(reinterpret_cast<uint8_t*>(player) + 0xB22) = 0;

        bool shiftDown = (GetAsyncKeyState(g_cfg.lockOnKeyVK) & 0x8000) != 0 ||
                         (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        bool wDown     = (GetAsyncKeyState('W') & 0x8000) != 0;
        bool sDown     = (GetAsyncKeyState('S') & 0x8000) != 0;
        bool lmbDown   = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        bool rmbDown   = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        bool swDown    = ((GetAsyncKeyState(g_cfg.switchTargetKeyVK) & 0x8000) != 0) ||
                         ((GetAsyncKeyState(g_cfg.switchTargetAltKeyVK) & 0x8000) != 0);

        // Track S -> W (280ms) motion input & 120ms Shift+W/S release grace while holding Shift!
        if (shiftDown) {
            g_ymt.shiftLastDownSec = nowSec;
            if (wDown) {
                g_ymt.shiftWLastDownSec = nowSec;
            }
            if (sDown) {
                g_ymt.sLastDownSec      = nowSec;
                g_ymt.shiftSLastDownSec = nowSec;
            }
            if (wDown && !g_ymt.wWasDown && !sDown && (nowSec - g_ymt.sLastDownSec <= 0.28)) {
                g_ymt.backToFwdUntilSec = nowSec + 0.26;
            }
        } else {
            g_ymt.backToFwdUntilSec = 0.0;
        }
        g_ymt.sWasDown = sDown;
        g_ymt.wWasDown = wDown;

        // Hard Lock-On target management
        g_lock.shiftHeld = shiftDown;
        Mtx44 vpTmp{};
        Vec3 camPos{}, camFwd{0, 0, 1}, camRight{1, 0, 0};
        if (QueryActiveCamera(vpTmp, camPos, camFwd, camRight)) {
            bool cycleTrig = shiftDown && swDown && !g_lock.prevSwitchKeyDown;
            AcquireOrValidateLockTarget(player, camPos, camFwd, nowSec, cycleTrig);
        }
        g_lock.prevSwitchKeyDown = swDown;

        // Exact LMB / RMB press & release edge dispatch
        if (lmbDown && !g_prevWinLmb) {
            OnYamatoMeleePress(wmc, player, nowSec, wDown, sDown);
        } else if (!lmbDown && g_prevWinLmb) {
            OnYamatoMeleeRelease(wmc, player, nowSec);
        }

        if (rmbDown && !g_prevWinRmb) {
            OnMirageFirePress(player, nowSec);
        } else if (!rmbDown && g_prevWinRmb) {
            OnMirageFireRelease(wmc, player, nowSec, wDown, sDown);
        }

        g_prevWinLmb = lmbDown;
        g_prevWinRmb = rmbDown;

        // Check Sheath Flash ping while holding LMB!
        if (g_ymt.lmbHeld && !g_ymt.flashPinged && g_ymt.flashAtSec > 0.0 && nowSec >= g_ymt.flashAtSec) {
            g_ymt.flashPinged        = true;
            g_state.sheathFlashAlpha = 1.0f;
            PlaySfx(g_sfx.chargePing, 0.95f);
        }

        // Sustain Rapid Slash forward physics surge cleanly while clear of obstacles
        if (g_ymt.rapidDashUntilSec > 0.0 && nowSec < g_ymt.rapidDashUntilSec) {
            Vec3 pPos{};
            if (GetActorPos(player, pPos)) {
                Vec3 waist = {pPos.x, pPos.y + 0.95f, pPos.z};
                Vec3 ahead = VAdd(waist, VMul(g_ymt.rapidDashDir, 1.15f));
                if (HasLineOfSight(player, waist, ahead)) {
                    ApplyActorImpulse(player, VMul(g_ymt.rapidDashDir, 38.0f * dt));
                } else {
                    g_ymt.rapidDashUntilSec = 0.0;
                }
            }
        } else if (g_ymt.rapidDashUntilSec > 0.0) {
            g_ymt.rapidDashUntilSec = 0.0;
        }

        // Check Upper Slash hold-to-follow jump at +0.20s
        if (g_ymt.move == YamatoMove::UpperSlash && !g_ymt.upperJumpChecked && nowSec >= g_ymt.moveStartSec + 0.20) {
            g_ymt.upperJumpChecked = true;
            if (g_ymt.lmbHeld) {
                CancelPendingNoto(); // Following enemy into air cancels ground sheath click!
                ApplyActorImpulse(player, {0.0f, 8.4f, 0.0f});
                LogMsg("UpperSlash hold-to-follow jump applied (+8.4 Y impulse)");
            }
        }

        // Execute scheduled Yamato melee hit windows
        if (g_ymt.hit1Pending && nowSec >= g_ymt.hit1AtSec) {
            g_ymt.hit1Pending = false;
            if (g_ymt.move == YamatoMove::UpperSlash) {
                ExecuteArcSlashDamage(wmc, player, 3.5f, 0.35f, g_cfg.upperSlashDamageMul, true, false, 0.0f);
            } else if (g_ymt.move == YamatoMove::VoidSlash) {
                ExecuteArcSlashDamage(wmc, player, 6.2f, 0.25f, g_cfg.voidSlashDamageMul, false, true, g_cfg.voidSlashSlowSec);
            } else if (g_ymt.move == YamatoMove::RapidSlash) {
                ExecuteArcSlashDamage(wmc, player, 3.8f, -0.2f, g_cfg.rapidSlashDamageMul * 0.6f, false, false, 0.0f);
            } else if (g_ymt.move == YamatoMove::AerialCleave) {
                ExecuteArcSlashDamage(wmc, player, 3.8f, -1.0f, g_cfg.aerialCleaveDamageMul, false, false, 0.0f);
            } else if (g_ymt.move == YamatoMove::ComboA_2) {
                ExecuteArcSlashDamage(wmc, player, 3.4f, 0.30f, g_cfg.comboA2DamageMul, false, false, 0.0f);
            } else {
                ExecuteArcSlashDamage(wmc, player, 3.4f, 0.30f, g_cfg.comboA1DamageMul, false, false, 0.0f);
            }
        }
        if (g_ymt.hit2Pending && nowSec >= g_ymt.hit2AtSec) {
            g_ymt.hit2Pending = false;
            ExecuteArcSlashDamage(wmc, player, 3.8f, 0.15f, g_cfg.comboA3DamageMul * 0.75f, false, false, 0.0f);
        }

        // Complete Noto Sheath Click DT recovery (canceled if player jumped/dashed away!)
        if (g_ymt.notoPending && nowSec >= g_ymt.notoAtSec) {
            g_ymt.notoPending = false;
            PlaySfx(g_ymt.notoIsFull ? g_sfx.notoFull : g_sfx.notoShort, 1.0f);
            AddDevilTrigger(g_ymt.notoRewardRunes, true);
            LogMsg("Noto sheath click (%s): +%.2f DT -> %.2f/%.0f",
                   g_ymt.notoIsFull ? "FULL" : "SHORT", g_ymt.notoRewardRunes,
                   g_state.dtCurrentRunes, static_cast<float>(g_cfg.dtMaxRunes));
            g_ymt.jjcChainCount = 0;
            g_state.currentJjcChain = 0;
        }
    } else {
        g_lock.shiftHeld = false;
        g_lock.target    = nullptr;
        g_ymt.lmbHeld    = false;
        g_mirage.rmbHeld = false;
        g_mirage.rmbPressedWithBackToFwd = false;
        g_prevWinLmb     = false;
        g_prevWinRmb     = false;
    }

    // Process scheduled Judgement Cut 3-hit sphere pulses
    if (!g_ymt.cutPulses.empty() && IsValidPtr(wmc) && IsValidPtr(player)) {
        void* sm = GetSpatialMgr();
        for (size_t i = 0; i < g_ymt.cutPulses.size();) {
            const auto& cp = g_ymt.cutPulses[i];
            if (nowSec < cp.fireAtSec) { ++i; continue; }
            if (sm && g_fnSpatialSphere) {
                float qR = cp.radius + 1.0f;
                float sph[4] = {cp.center.x, cp.center.y - 0.85f, cp.center.z, qR * qR};
                TtlPtrVec hits{};
                g_fnSpatialSphere(sm, 0, sph, &hits);
                if (IsValidPtr(hits.data) && hits.count > 0 && hits.count < 2048) {
                    for (uint32_t k = 0; k < hits.count; ++k) {
                        void* e = hits.data[k];
                        if (!IsValidPtr(e) || e == player || IsEnemyDead(e) || !IsHostileToPlayer(player, e)) continue;
                        Vec3 ep{};
                        if (GetActorPos(e, ep)) {
                            if (std::hypot(ep.x - cp.center.x, ep.z - cp.center.z) > cp.radius + 0.55f) continue;
                            if (std::fabs((ep.y + 0.9f) - cp.center.y) > cp.radius + 0.65f) continue;
                        }
                        Vec3 orig = {cp.center.x, cp.center.y - 0.85f, cp.center.z};
                        ApplyCustomCutToEnemy(wmc, player, e, cp.dmgMul, false, 0.0f,
                                              cp.ragdollBurst, cp.ragdollForce, cp.ragdollBurst ? 1.8f : 0.0f,
                                              orig, g_cfg.dtGainHitSlash * 0.4f);
                    }
                }
                FreeTtlVec(hits);
            }
            g_ymt.cutPulses.erase(g_ymt.cutPulses.begin() + static_cast<ptrdiff_t>(i));
        }
    }

    // Process Rapid Slash delayed multi-hit wakes
    if (!g_ymt.slashWakes.empty() && IsValidPtr(wmc) && IsValidPtr(player)) {
        void* sm = GetSpatialMgr();
        for (size_t i = 0; i < g_ymt.slashWakes.size();) {
            const auto& wk = g_ymt.slashWakes[i];
            if (nowSec < wk.fireAtSec) { ++i; continue; }
            PlaySfx(g_sfx.rapidMulti, 0.85f);
            if (sm && g_fnSpatialSphere) {
                float sph[4] = {wk.center.x, wk.center.y + 0.9f, wk.center.z, wk.radius * wk.radius};
                TtlPtrVec hits{};
                g_fnSpatialSphere(sm, 0, sph, &hits);
                if (IsValidPtr(hits.data) && hits.count > 0 && hits.count < 1024) {
                    for (uint32_t k = 0; k < hits.count; ++k) {
                        void* e = hits.data[k];
                        if (!IsValidPtr(e) || e == player || IsEnemyDead(e) || !IsHostileToPlayer(player, e)) continue;
                        ApplyCustomCutToEnemy(wmc, player, e, wk.dmgMul, false, 0.0f,
                                              false, 12.0f, 0.0f, wk.center, g_cfg.dtGainHitSlash * 0.5f);
                    }
                }
                FreeTtlVec(hits);
            }
            g_ymt.slashWakes.erase(g_ymt.slashWakes.begin() + static_cast<ptrdiff_t>(i));
        }
    }

    // Update active 3D Judgement Cut / Void Slash sphere visuals
    for (size_t i = 0; i < g_ymt.activeSpheres.size();) {
        g_ymt.activeSpheres[i].ageSec += dt;
        if (g_ymt.activeSpheres[i].ageSec >= g_ymt.activeSpheres[i].durationSec) {
            g_ymt.activeSpheres.erase(g_ymt.activeSpheres.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }

    UpdatePinnedEnemies(nowSec, dt);
    UpdateMirageBlades(wmc, player, nowSec, dt);

    // Build thread-safe render snapshot
    RenderFrameSnapshot snap{};
    Vec3 camRight{};
    snap.hasCamera = QueryActiveCamera(snap.viewProj, snap.camPos, snap.camFwd, camRight);
    UpdateLockOnHudState(nowSec, dt, snap.lockOn);
    snap.spheres = g_ymt.activeSpheres;

    snap.blades.reserve(g_mirage.blades.size());
    for (const auto& b : g_mirage.blades) {
        MirageBladeVisual vis{};
        vis.pos      = b.pos;
        vis.fwd      = b.dir;
        vis.up       = b.up;
        vis.scale    = 1.0f;
        double rem   = b.expireAtSec - nowSec;
        float fadeIn = static_cast<float>(std::min(1.0, (nowSec - b.spawnSec) / 0.045));
        float fadeOut= (rem < 0.25) ? static_cast<float>(std::max(0.0, rem / 0.25)) : 1.0f;
        vis.alpha    = fadeIn * fadeOut;
        vis.glow     = (b.state == BladeState::Condensing) ? 1.35f : 1.0f;
        vis.trailOn  = (b.state == BladeState::Flying || b.state == BladeState::SpiralOrbit);
        vis.prevPos  = b.prevPos;
        if (!snap.hasCamera || !IsValidPtr(player) ||
            b.state == BladeState::SpiralOrbit ||
            (b.state == BladeState::Condensing && !b.isStormBlade)) {
            vis.occluded = false;
        } else if (b.state == BladeState::StuckWall) {
            Vec3 testPt = b.isRainBlade
                ? Vec3{b.pos.x, b.pos.y + 0.35f, b.pos.z}
                : VSub(b.pos, VMul(b.dir, 0.22f));
            vis.occluded = !HasLineOfSight(player, snap.camPos, testPt);
        } else if (b.state == BladeState::StuckEnemy) {
            Vec3 toCam = VNorm(VSub(snap.camPos, b.pos), {0.0f, 1.0f, 0.0f});
            Vec3 testPt = VAdd(b.pos, VMul(toCam, 0.55f));
            vis.occluded = !HasLineOfSight(player, snap.camPos, testPt);
        } else {
            vis.occluded = !HasLineOfSight(player, snap.camPos, b.pos);
        }
        snap.blades.push_back(vis);
    }

    AcquireSRWLockExclusive(&g_snapLock);
    g_latestSnap = std::move(snap);
    ReleaseSRWLockExclusive(&g_snapLock);
}

// =========================================================================
// Engine Detour Callbacks
// =========================================================================
void __fastcall Hook_WMC_OnAction(void* wmc, int actionId, float value) {
    void* owner = GetWmcOwnerPlayer(wmc);
    void* local = GetLocalPlayer();
    if (IsValidPtr(owner) && owner == local && IsYamatoDesc(GetEquippedWeapon(local))) {
        g_ymt.lastWmc = wmc;
        if (actionId == ACT_ATTACK_TRIGGER_R || actionId == ACT_ATTACK ||
            actionId == ACT_CHARGE_ATTACK || actionId == ACT_ATTACK_TRIGGER_L ||
            actionId == ACT_ZOMBIE_MELEE || actionId == ACT_GROUND_POUND ||
            actionId == 0x110) {
            static bool s_loggedWmcBlock = false;
            if (!s_loggedWmcBlock) {
                s_loggedWmcBlock = true;
                LogMsg("Hook_WMC_OnAction first Yamato block (act=0x%X wmc=%p)", actionId, wmc);
            }
            // 100% block vanilla light swing & vanilla heavy charge!
            return;
        }
        if (actionId == ACT_WEAPON_ZOOM || actionId == ACT_WEAPON_AIM_TOGGLE) {
            *reinterpret_cast<uint8_t*>(reinterpret_cast<uint8_t*>(local) + 0xB22) = 0;
            return;
        }
    }
    g_detWmcOnAction.Original<FnWmcOnAction>()(wmc, actionId, value);
}

void __fastcall Hook_WTC_OnAction(void* wtc, int actionId, float value) {
    void* owner = GetWmcOwnerPlayer(wtc);
    void* local = GetLocalPlayer();
    if (IsValidPtr(local) && (owner == local || !IsValidPtr(owner)) && IsYamatoDesc(GetEquippedWeapon(local))) {
        // WTC::OnAction (0xDD1120) handles 0xAB, 0xAC, 0xDA, 0xF1, 0x11E (throw/aim); also guard legacy throw/zoom IDs!
        if (actionId == 0xAB || actionId == 0xAC || actionId == 0xDA || actionId == 0xF1 || actionId == 0x11E ||
            actionId == ACT_WEAPON_THROW || actionId == ACT_ROPE_THROW ||
            actionId == ACT_WEAPON_ZOOM || actionId == ACT_WEAPON_AIM_TOGGLE) {
            static bool s_loggedWtcBlock = false;
            if (!s_loggedWtcBlock) {
                s_loggedWtcBlock = true;
                LogMsg("Hook_WTC_OnAction first Yamato block (act=0x%X wtc=%p)", actionId, wtc);
            }
            if (IsReadablePtr(local, 0xB24)) {
                *reinterpret_cast<uint8_t*>(reinterpret_cast<uint8_t*>(local) + 0xB22) = 0;
            }
            return;
        }
    }
    g_detWtcOnAction.Original<FnWtcOnAction>()(wtc, actionId, value);
}

float __fastcall Hook_WMC_GetAttackDuration(void* wmc) {
    float orig = g_detWmcAttackDur.Original<FnWmcGetAttackDur>()(wmc);
    void* owner = GetWmcOwnerPlayer(wmc);
    if (IsValidPtr(owner) && owner == GetLocalPlayer() && IsYamatoDesc(GetEquippedWeapon(owner))) {
        return (g_ymt.curMoveDur > 0.05f) ? g_ymt.curMoveDur : orig;
    }
    return orig;
}

void __fastcall Hook_WMC_SetupHitWindow(void* wmc, int attackType) {
    g_detWmcSetupHitWin.Original<FnWmcSetupHitWin>()(wmc, attackType);
    void* owner = GetWmcOwnerPlayer(wmc);
    if (IsValidPtr(owner) && owner == GetLocalPlayer() && IsYamatoDesc(GetEquippedWeapon(owner))) {
        // Disable vanilla ray-sweep hit window & permanently clear weapon bounce/clank (+0x278 = -1)!
        auto* b = reinterpret_cast<uint8_t*>(wmc);
        *reinterpret_cast<float*>(b + 0x2A8)   = 999.0f;
        *reinterpret_cast<float*>(b + 0x2AC)   = 999.0f;
        *reinterpret_cast<float*>(b + 0x720)   = 999.0f;
        *reinterpret_cast<float*>(b + 0x724)   = 999.0f;
        *reinterpret_cast<int32_t*>(b + 0x278) = -1;
    }
}

void __fastcall Hook_AnimTrackInstance_Update(AnimTrackInstance* self, float dt) {
    // Advance main combat tick on the real main game thread (100% safe for engine/physics/WMC/FX calls!)
    TickCombatFrame();

    if (IsValidPtr(self) && IsValidPtr(self->seqTrack) && IsValidPtr(self->seqTrack->name)) {
        const char* tn = self->seqTrack->name;
        if (std::strstr(tn, "_dmcyamato_melee_attack_") != nullptr) {
            self->speedMul = (g_ymt.curAnimSpeed > 0.1f) ? g_ymt.curAnimSpeed : 1.35f;
        }
    }
    g_detAnimUpdate.Original<FnAnimUpdate>()(self, dt);
}

void __fastcall Hook_HudEnemyHp_Update(void* item, void* enemy, float curHP, float maxHP,
                                       float curArmor, float maxArmor, int level) {
    // Cache engine's authoritative true static maxHP for Lock-On 12-segment ring!
    if (IsValidPtr(enemy) && std::isfinite(maxHP) && maxHP > 1.0f && maxHP < 1e7f) {
        uintptr_t eKey = reinterpret_cast<uintptr_t>(enemy);
        if (g_enemyTrueMaxHp.size() > 512) g_enemyTrueMaxHp.clear();
        float& slot = g_enemyTrueMaxHp[eKey];
        if (maxHP > slot) slot = maxHP;
    }
    g_detHudEnemyHp.Original<FnHudEnemyHpUpdate>()(item, enemy, curHP, maxHP, curArmor, maxArmor, level);
    // Hide vanilla rectangular enemy HP bar while holding Yamato + Shift Locked On!
    if (g_state.holdingYamato && g_lock.shiftHeld && IsValidPtr(g_lock.target) &&
        IsReadablePtr(item, 0x88) && g_fnSetVisible) {
        uintptr_t base = reinterpret_cast<uintptr_t>(item);
        void* wBar   = *reinterpret_cast<void**>(base + 0x48);
        void* wStam  = *reinterpret_cast<void**>(base + 0x58);
        void* wBg    = *reinterpret_cast<void**>(base + 0x80);
        void* wLevel = *reinterpret_cast<void**>(base + 0x40);
        if (IsValidPtr(wBar))   g_fnSetVisible(wBar, false);
        if (IsValidPtr(wStam))  g_fnSetVisible(wStam, false);
        if (IsValidPtr(wBg))    g_fnSetVisible(wBg, false);
        if (IsValidPtr(wLevel)) g_fnSetVisible(wLevel, false);
    }
}

float __fastcall Hook_PlayerDI_GetMeleeDamage(void* player, float baseDmg, void* weapon, void* unk3, float unk4) {
    // Exact 5-arg ABI verified in gamedll 0x00BB8330 (baseDmg is already synced via Hook_ItemDesc_GetDamage!)
    return g_detMeleeDmg.Original<FnGetMeleeDamage>()(player, baseDmg, weapon, unk3, unk4);
}

void __fastcall Hook_DecreaseCondition(void* invItem, float amount) {
    if (IsReadablePtr(invItem, 0x60) && IsYamatoDesc(reinterpret_cast<uint8_t*>(invItem) + 0x58)) {
        return;
    }
    g_detDecreaseCond.Original<FnDecreaseCondition>()(invItem, amount);
}

float __fastcall Hook_DurabilityLoss(void* player, void* itemInfo, float baseLoss) {
    if (IsReadablePtr(itemInfo, 0x20) && IsYamatoDesc(reinterpret_cast<uint8_t*>(itemInfo) + 0x18)) {
        return 0.0f;
    }
    return g_detDurabilityLoss.Original<FnDurabilityLoss>()(player, itemInfo, baseLoss);
}

int __fastcall Hook_GetCraftingSlots0(void* desc) {
    if (IsYamatoDesc(desc)) return 0;
    return g_detCraftingSlots0.Original<FnCraftingSlots0>()(desc);
}

float __fastcall Hook_ItemDesc_GetDamage(void* desc) {
    float d = g_detItemGetDamage.Original<FnItemGetDamage>()(desc);
    if (IsYamatoDesc(desc) && g_cfg.yamatoResonanceDmg > 1.0f) {
        return g_cfg.yamatoResonanceDmg;
    }
    return d;
}

float ComputeDonorWeaponDamage(void* donorItem) {
    if (!IsValidPtr(donorItem) || !g_detItemGetDamage.IsInstalled()) return 0.0f;
    float base = g_detItemGetDamage.Original<FnItemGetDamage>()(donorItem);
    if (!std::isfinite(base) || base <= 1.0f) return 0.0f;
    int col = g_origItemGetColor ? g_origItemGetColor(donorItem) : 0;
    float mult = 1.15f;
    if (col == 3) mult = 1.30f;      // Violet
    else if (col == 4) mult = 1.45f; // Orange
    else if (col >= 5) mult = 1.60f; // Platinum / Gold
    return std::round(base * mult);
}

int __fastcall Hook_CraftItem(void* a1, void* baseItem, void* planDesc, void* player,
                              void* a5, uint64_t a6, void** outCreated) {
    float donorScaled = 0.0f;
    const TtlString* pName = GetItemDescName(planDesc);
    if (pName && pName->len == 31 && std::strncmp(pName->ptr, "Craftplan_DMC5_Yamato_Resonance", 31) == 0 &&
        IsValidPtr(baseItem)) {
        void* baseDesc = reinterpret_cast<uint8_t*>(baseItem) + 0x58;
        donorScaled = ComputeDonorWeaponDamage(baseDesc);
    }
    int res = g_detCraftItem.Original<FnCraftItem>()(a1, baseItem, planDesc, player, a5, a6, outCreated);
    if (pName && pName->len >= 21 && std::strncmp(pName->ptr, "Craftplan_DMC5_Yamato", 21) == 0) {
        LogMsg("Hook_CraftItem: plan='%.*s' res=%d donorScaled=%.1f",
               static_cast<int>(pName->len), pName->ptr, res, donorScaled);
    }
    if (res == 0 && donorScaled > 1.0f) {
        // Floor protection: never lower Yamato below its default base panel damage (1250)!
        float finalDmg = std::max(donorScaled, 1250.0f);
        g_cfg.yamatoResonanceDmg = finalDmg;
        SaveConfig();
        char msg[96];
        std::snprintf(msg, sizeof(msg), "YAMATO RESONANCE IMPRINTED: %.0f DMG", finalDmg);
        SetStatusToast(msg, 2600);
        LogMsg("Yamato Resonance synced to %.1f (donorScaled=%.1f floor=1250.0)", finalDmg, donorScaled);
    }
    return res;
}

int __fastcall Hook_ItemDesc_GetColor(void* self) {
    if (IsYamatoDesc(self)) return 5; // Color_Platinum
    return g_origItemGetColor ? g_origItemGetColor(self) : 0;
}

int __fastcall Hook_ItemDesc_GetDamageType(void* self) {
    if (g_hitCtx.pass == 1) return 20; // DamageType_Push (live Ragdoll!)
    if (g_hitCtx.pass == 2) return 1;  // DamageType_Cut
    return g_origItemGetDmgType ? g_origItemGetDmgType(self) : 1;
}

float __fastcall Hook_ItemDesc_GetForce(void* self) {
    if (g_hitCtx.pass == 1 || g_hitCtx.pass == 2) return g_hitCtx.forceVal;
    return g_origItemGetForce ? g_origItemGetForce(self) : 0.0f;
}

float __fastcall Hook_ItemDesc_GetUpLift(void* self) {
    if (g_hitCtx.pass == 1 || g_hitCtx.pass == 2) return g_hitCtx.upLiftVal;
    return g_origItemGetUpLift ? g_origItemGetUpLift(self) : 0.0f;
}

bool ApplyBytesIfVanilla(uintptr_t addr, const uint8_t* expOrig, const uint8_t* alreadyPatched,
                         const uint8_t* patch, size_t len, bool& patchedByUs) {
    patchedByUs = false;
    if (!IsValidPtr(reinterpret_cast<const void*>(addr))) return false;
    if (std::memcmp(reinterpret_cast<const void*>(addr), alreadyPatched, len) == 0) {
        return true; // Already patched by avifil32.dll!
    }
    if (std::memcmp(reinterpret_cast<const void*>(addr), expOrig, len) != 0) {
        return false;
    }
    DWORD oldProt = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(addr), len, PAGE_EXECUTE_READWRITE, &oldProt)) return false;
    std::memcpy(reinterpret_cast<void*>(addr), patch, len);
    VirtualProtect(reinterpret_cast<void*>(addr), len, oldProt, &oldProt);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(addr), len);
    patchedByUs = true;
    return true;
}

} // namespace

namespace YamatoCombat {

bool IsGameMenuOpen() {
    bool open = QueryLiveGameMenuActive();
    g_state.uiMenuActive = open;
    return open;
}

bool IsInAnyGameMenu() {
    return IsGameMenuOpen() || YamatoRenderer::IsMenuOpen();
}

void CopyRenderSnapshot(RenderFrameSnapshot& outSnap) {
    // TickCombatFrame() runs strictly on the main game thread via Hook_AnimTrackInstance_Update;
    // DX11 Hook_Present only reads the latest snapshot under shared SRWLOCK!
    AcquireSRWLockShared(&g_snapLock);
    outSnap = g_latestSnap;
    ReleaseSRWLockShared(&g_snapLock);
}

void RefillDevilTriggerFull() {
    g_state.dtCurrentRunes = static_cast<float>(g_cfg.dtMaxRunes);
    g_state.dtFlashTimer   = 0.5f;
}

void ResetResonanceDamage() {
    g_cfg.yamatoResonanceDmg = 0.0f;
    SaveConfig();
    SetStatusToast("YAMATO PANEL DAMAGE RESET TO DEFAULT (1250)", 2000);
}

bool Install() {
    HMODULE hEng  = GetModuleHandleA("engine_x64_rwdi.dll");
    HMODULE hGame = GetModuleHandleA("gamedll_x64_rwdi.dll");
    if (!hEng || !hGame) {
        LogMsg("Missing engine or gamedll module!");
        return false;
    }
    g_engineBase = reinterpret_cast<uintptr_t>(hEng);
    g_gameBase   = reinterpret_cast<uintptr_t>(hGame);

    // Resolve exported engine procedures
    g_fnGetFXManager     = reinterpret_cast<FnLevelGetFXManager>(GetProcAddress(hEng, "?GetFXManager@IGSObject@@QEAAPEAVIFXManager@@XZ"));
    g_fnGetActiveCamera  = nullptr;
    g_fnGetCombinedMtx   = reinterpret_cast<FnGetCombinedMatrix>(GetProcAddress(hEng, "?GetCombinedMatrix@IBaseCamera@@QEAAAEBVmtx44@@XZ"));
    g_fnGetCamPos        = reinterpret_cast<FnGetCamVec>(GetProcAddress(hEng, "?GetPosition@IBaseCamera@@QEBA?BVvec3@@XZ"));
    g_fnGetCamFwd        = reinterpret_cast<FnGetCamVec>(GetProcAddress(hEng, "?GetForwardVector@IBaseCamera@@QEBA?BVvec3@@XZ"));
    g_fnGetCamLeft       = reinterpret_cast<FnGetCamVec>(GetProcAddress(hEng, "?GetLeftVector@IBaseCamera@@QEBA?BVvec3@@XZ"));
    g_fnCtrlGetWorldPos  = reinterpret_cast<FnCtrlGetWorldPos>(GetProcAddress(hEng, "?GetWorldPosition@IControlObject@@QEBA?AVvec3@@XZ"));
    g_fnCtrlSetWorldPos  = reinterpret_cast<FnCtrlSetWorldPos>(GetProcAddress(hEng, "?SetWorldPosition@IControlObject@@QEAAXAEBVvec3@@@Z"));
    g_fnCtrlPhysicsBind  = reinterpret_cast<FnCtrlPhysicsBind>(GetProcAddress(hEng, "?PhysicsBind@IControlObject@@QEAAPEAVIPhysicsBind@@XZ"));
    g_fnGetPhysicsRagdoll= reinterpret_cast<FnGetPhysicsRagdoll>(GetProcAddress(hEng, "?GetPhysicsRagdoll@IPhysicsRagdollConfig@@QEAAPEAVIPhysicsRagdoll@@XZ"));
    g_fnSetDontApplyAnim = reinterpret_cast<FnSetDontApplyAnim>(GetProcAddress(hEng, "?SetDontApplyAnim@IModelObject@@QEAAX_N@Z"));
    g_fnRaytest          = reinterpret_cast<FnRaytest>(GetProcAddress(hEng, "?Raytest@IGSObject@@QEAA_NEAEBVvec3@@0GPEAVIControlObject@@IIH@Z"));
    g_fnSetVisible       = *reinterpret_cast<FnSetVisible*>(g_gameBase + RVA_GAME_IAT_SET_VISIBLE);

    g_fnSpatialSphere    = reinterpret_cast<FnSpatialSphere>(g_gameBase + RVA_GAME_SPATIAL_SPHERE);
    g_fnApplyShockwave   = reinterpret_cast<FnApplyShockwaveHit>(g_gameBase + RVA_GAME_APPLY_SHOCKWAVE);
    g_fnStartStepMove    = reinterpret_cast<FnStartStepMove>(g_gameBase + RVA_GAME_START_STEP_MOVE);
    g_fnSetCurrentAttack = reinterpret_cast<FnWmcSetCurrentAttack>(g_gameBase + RVA_GAME_WMC_SET_CUR_ATK);
    g_fnGetEquippedItem  = reinterpret_cast<FnGetEquippedItem>(g_gameBase + RVA_GAME_GET_EQUIPPED_ITEM);

    // Verified prologues (and ChainDetour64 automatically chains if avifil32/winmm already detoured!)
    static const uint8_t sigWmcAct[16]   = {0x48,0x89,0x5C,0x24,0x10,0x57,0x48,0x83,0xEC,0x30,0x80,0x79,0x10,0x00,0x8B,0xDA};
    static const uint8_t sigWtcAct[16]   = {0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x30,0x80,0x79,0x10,0x00,0x8B,0xDA};
    static const uint8_t sigAnimUpd[16]  = {0x40,0x53,0x48,0x83,0xEC,0x70,0x48,0x8B,0x41,0x10,0x48,0x8B,0xD9,0x48,0x85,0xC0};
    static const uint8_t sigAtkDur[17]   = {0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x48,0x63,0xB9,0x10,0x01,0x00,0x00};
    static const uint8_t sigSetupHit[15] = {0x40,0x55,0x56,0x48,0x8D,0x6C,0x24,0xF8,0x48,0x81,0xEC,0x08,0x01,0x00,0x00};
    static const uint8_t sigMeleeDmg[18] = {0x40,0x53,0x55,0x41,0x57,0x48,0x81,0xEC,0x80,0x00,0x00,0x00,0x44,0x0F,0x29,0x4C,0x24,0x40};
    static const uint8_t sigDecCond[17]  = {0x48,0x8B,0xC4,0x55,0x41,0x55,0x48,0x8D,0x68,0xA1,0x48,0x81,0xEC,0xB8,0x00,0x00,0x00};
    static const uint8_t sigDurLoss[19]  = {0x48,0x89,0x5C,0x24,0x10,0x56,0x48,0x83,0xEC,0x50,0x48,0x8D,0x5A,0x18,0x0F,0x29,0x74,0x24,0x40};
    static const uint8_t sigSlots0[16]   = {0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0x48,0x8B,0x49,0x08,0x48,0x85,0xC9};
    static const uint8_t sigItemDmg[16]  = {0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x40,0x48,0x8B,0x01,0x48,0x8B,0xD9};
    static const uint8_t sigCraft[19]    = {0x48,0x89,0x4C,0x24,0x08,0x55,0x56,0x41,0x54,0x41,0x56,0x48,0x8D,0xAC,0x24,0x68,0xFF,0xFF,0xFF};

    g_state.hookWmcActionOk = g_detWmcOnAction.Install(
        reinterpret_cast<void*>(g_gameBase + RVA_GAME_WMC_ON_ACTION),
        reinterpret_cast<void*>(&Hook_WMC_OnAction), 16, sigWmcAct, sizeof(sigWmcAct));
    g_state.hookWtcActionOk = g_detWtcOnAction.Install(
        reinterpret_cast<void*>(g_gameBase + RVA_GAME_WTC_ON_ACTION),
        reinterpret_cast<void*>(&Hook_WTC_OnAction), 16, sigWtcAct, sizeof(sigWtcAct));

    g_state.hookAnimOk = g_detAnimUpdate.Install(
        reinterpret_cast<void*>(g_engineBase + RVA_ENGINE_ANIM_UPDATE),
        reinterpret_cast<void*>(&Hook_AnimTrackInstance_Update), 16, sigAnimUpd, sizeof(sigAnimUpd));

    bool durOk1 = g_detWmcAttackDur.Install(
        reinterpret_cast<void*>(g_gameBase + RVA_GAME_WMC_ATTACK_DUR),
        reinterpret_cast<void*>(&Hook_WMC_GetAttackDuration), 17, sigAtkDur, sizeof(sigAtkDur));
    bool hitOk1 = g_detWmcSetupHitWin.Install(
        reinterpret_cast<void*>(g_gameBase + RVA_GAME_WMC_SETUP_HITWIN),
        reinterpret_cast<void*>(&Hook_WMC_SetupHitWindow), 15, sigSetupHit, sizeof(sigSetupHit));

    g_detMeleeDmg.Install(
        reinterpret_cast<void*>(g_gameBase + RVA_GAME_GET_MELEE_DMG),
        reinterpret_cast<void*>(&Hook_PlayerDI_GetMeleeDamage), 18, sigMeleeDmg, sizeof(sigMeleeDmg));
    bool c1 = g_detDecreaseCond.Install(
        reinterpret_cast<void*>(g_gameBase + RVA_GAME_DECREASE_COND),
        reinterpret_cast<void*>(&Hook_DecreaseCondition), 17, sigDecCond, sizeof(sigDecCond));
    bool c2 = g_detDurabilityLoss.Install(
        reinterpret_cast<void*>(g_gameBase + RVA_GAME_DURABILITY_LOSS),
        reinterpret_cast<void*>(&Hook_DurabilityLoss), 19, sigDurLoss, sizeof(sigDurLoss));
    g_state.hookDurabilityOk = (c1 && c2);

    g_detCraftingSlots0.Install(
        reinterpret_cast<void*>(g_gameBase + RVA_GAME_CRAFTING_SLOTS0),
        reinterpret_cast<void*>(&Hook_GetCraftingSlots0), 16, sigSlots0, sizeof(sigSlots0));
    g_detItemGetDamage.Install(
        reinterpret_cast<void*>(g_gameBase + RVA_GAME_ITEM_GET_DAMAGE),
        reinterpret_cast<void*>(&Hook_ItemDesc_GetDamage), 16, sigItemDmg, sizeof(sigItemDmg));
    g_detCraftItem.Install(
        reinterpret_cast<void*>(g_gameBase + RVA_GAME_CRAFT_ITEM),
        reinterpret_cast<void*>(&Hook_CraftItem), 19, sigCraft, sizeof(sigCraft));

    // Hook CHudEnemyHpItem::Update (chains cleanly onto winmm.dll if installed!)
    g_detHudEnemyHp.Install(
        reinterpret_cast<void*>(g_gameBase + RVA_GAME_HUD_ENEMY_HP),
        reinterpret_cast<void*>(&Hook_HudEnemyHp_Update), 15, nullptr, 0, true);

    // Chainable VTable hooks on ItemDescWithContext (+0x150 Color, +0x988 DmgType, +0x9D8 Force, +0xA18 UpLift)
    g_ctxVtbl = reinterpret_cast<void**>(g_gameBase + RVA_GAME_CTX_VTABLE);
    if (IsValidPtr(g_ctxVtbl)) {
        DWORD oldProt = 0;
        if (VirtualProtect(&g_ctxVtbl[0x150 / 8], (0xA18 - 0x150) + sizeof(void*), PAGE_READWRITE, &oldProt)) {
            g_origItemGetColor   = reinterpret_cast<FnItemGetColor>(g_ctxVtbl[0x150 / 8]);
            g_origItemGetDmgType = reinterpret_cast<FnItemGetDmgType>(g_ctxVtbl[0x988 / 8]);
            g_origItemGetForce   = reinterpret_cast<FnItemGetForce>(g_ctxVtbl[0x9D8 / 8]);
            g_origItemGetUpLift  = reinterpret_cast<FnItemGetUpLift>(g_ctxVtbl[0xA18 / 8]);
            g_ctxVtbl[0x150 / 8] = reinterpret_cast<void*>(&Hook_ItemDesc_GetColor);
            g_ctxVtbl[0x988 / 8] = reinterpret_cast<void*>(&Hook_ItemDesc_GetDamageType);
            g_ctxVtbl[0x9D8 / 8] = reinterpret_cast<void*>(&Hook_ItemDesc_GetForce);
            g_ctxVtbl[0xA18 / 8] = reinterpret_cast<void*>(&Hook_ItemDesc_GetUpLift);
            VirtualProtect(&g_ctxVtbl[0x150 / 8], (0xA18 - 0x150) + sizeof(void*), oldProt, &oldProt);
            g_ctxVtblHooked = true;
        }
    }

    // Save Quickslot OOB Guard (coexists cleanly with avifil32.dll)
    ApplyBytesIfVanilla(g_gameBase + RVA_GAME_SLOT_BOUNDS_LOOP1, kOrigSlotBounds1, kPatchSlotBounds1,
                        kPatchSlotBounds1, sizeof(kOrigSlotBounds1), g_slotLoop1PatchedByUs);
    ApplyBytesIfVanilla(g_gameBase + RVA_GAME_SLOT_BOUNDS_LOOP2, kOrigSlotBounds2, kPatchSlotBounds2,
                        kPatchSlotBounds2, sizeof(kOrigSlotBounds2), g_slotLoop2PatchedByUs);

    LoadAllSfx();

    LogMsg("Hooks installed: wmcAct=%d wtcAct=%d dur=%d(chain=%d) hit=%d(chain=%d) anim=%d(chain=%d) vtbl=%d setDontApplyAnim=%d getPhysRag=%d menuProbe=CMenuLevel",
           g_state.hookWmcActionOk ? 1 : 0, g_state.hookWtcActionOk ? 1 : 0,
           durOk1 ? 1 : 0, g_detWmcAttackDur.IsChained() ? 1 : 0,
           hitOk1 ? 1 : 0, g_detWmcSetupHitWin.IsChained() ? 1 : 0,
           g_state.hookAnimOk ? 1 : 0, g_detAnimUpdate.IsChained() ? 1 : 0,
           g_ctxVtblHooked ? 1 : 0,
           g_fnSetDontApplyAnim ? 1 : 0, g_fnGetPhysicsRagdoll ? 1 : 0);

    g_state.hooksReady = g_state.hookWmcActionOk && g_state.hookWtcActionOk;
    return g_state.hooksReady;
}

void Uninstall() {
    ClearAllPinnedEnemies();
    g_enemyTrueMaxHp.clear();
    g_audio.Shutdown();

    if (g_ctxVtblHooked && g_ctxVtbl) {
        DWORD oldProt = 0;
        if (VirtualProtect(&g_ctxVtbl[0x150 / 8], (0xA18 - 0x150) + sizeof(void*), PAGE_READWRITE, &oldProt)) {
            g_ctxVtbl[0x150 / 8] = reinterpret_cast<void*>(g_origItemGetColor);
            g_ctxVtbl[0x988 / 8] = reinterpret_cast<void*>(g_origItemGetDmgType);
            g_ctxVtbl[0x9D8 / 8] = reinterpret_cast<void*>(g_origItemGetForce);
            g_ctxVtbl[0xA18 / 8] = reinterpret_cast<void*>(g_origItemGetUpLift);
            VirtualProtect(&g_ctxVtbl[0x150 / 8], (0xA18 - 0x150) + sizeof(void*), oldProt, &oldProt);
        }
        g_ctxVtblHooked = false;
    }

    g_detHudEnemyHp.Uninstall();
    g_detCraftItem.Uninstall();
    g_detItemGetDamage.Uninstall();
    g_detCraftingSlots0.Uninstall();
    g_detDurabilityLoss.Uninstall();
    g_detDecreaseCond.Uninstall();
    g_detMeleeDmg.Uninstall();
    g_detWmcSetupHitWin.Uninstall();
    g_detWmcAttackDur.Uninstall();
    g_detAnimUpdate.Uninstall();
    g_detWtcOnAction.Uninstall();
    g_detWmcOnAction.Uninstall();
}

} // namespace YamatoCombat
