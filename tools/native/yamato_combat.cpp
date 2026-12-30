// SRWLOCK / GetTickCount64 / SleepConditionVariableSRW require Vista+ targets.
// The build system already passes -D_WIN32_WINNT=0x0601; this guard keeps a
// standalone `g++ -fsyntax-only` of this translation unit self-contained.
// It must precede every include because audio_mixer.h pulls <windows.h> in.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include "yamato_addresses.h"
#include "yamato_combat.h"
#include "audio_mixer.h"
#include "chain_detour.h"
#include "config.h"
#include "yamato_progression.h"
#include "yamato_renderer.h"
#include "yamato_scabbard.h"
#include "yamato_shrine.h"
#include "yamato_portal.h"
#include "yamato_portal_engine.h"
#include "yamato_vfs_coexist.h"

#include <algorithm>
#include <atomic>
#include <type_traits>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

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
using FnGsGetLevel          = void*       (__fastcall*)(void* iGsObj);
using FnLevelGetFXManager   = void*       (__fastcall*)(void* level);
using FnGetActiveCamera     = void*       (__fastcall*)(void* level);
using FnGetCombinedMatrix   = const Mtx44*(__fastcall*)(void* cam);
using FnGetCamVec           = Vec3*       (__fastcall*)(void* cam, Vec3* out);
using FnCamUpdate           = void        (__fastcall*)(void* cam);
using FnCamGetFov           = float       (__fastcall*)(void* cam);
using FnCamSetFov           = void        (__fastcall*)(void* cam, float fovDeg);
using FnCamForceFrame       = void        (__fastcall*)(void* cam);
using FnModelGetElemID      = int         (__fastcall*)(void* modelObj, const char* name);
using FnModelIsHidden       = bool        (__fastcall*)(void* modelObj, int elemId);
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
using FnCalcFallDmg         = void        (__fastcall*)(void* player, float fallMetric);
using FnGetMaxHealth        = float       (__fastcall*)(void* player, int32_t param);
using FnArmorDamage         = float       (__fastcall*)(void* module, void* source, float damage, float other,
                                                        int type, uint32_t flags, int bone, int arg8,
                                                        uint8_t front, uint8_t arg10, uint8_t preview, void* out);

using FnSpatialSphere       = void        (__fastcall*)(void* spatialMgr, int mask, const float* sphere4, TtlPtrVec* out);
using FnApplyShockwaveHit   = void        (__fastcall*)(void* wmc, void* target, void* desc, float dmgMul, const Vec3* origin);
using FnStartStepMove       = void        (__fastcall*)(void* moveCtrl, const float spd[2], const float dist[2],
                                                        float dur, uint8_t forceRestart, const Vec3* dir);
using FnWmcSetCurrentAttack   = void        (__fastcall*)(void* wmc, int32_t attackType, bool flagR8);
using FnWmcCheckWeaponChanged = void        (__fastcall*)(void* wmc);
using FnWmcUpdateThrowAim   = void        (__fastcall*)(void* wmc);
using FnWmcExecuteThrow     = void        (__fastcall*)(void* wmc);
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
using FnFsExists            = bool        (__cdecl*)(const char* path); // filesystem_x64_rwdi.dll!fs::exists (RVA 0x14020)

// Module bases, PE image bounds, _purecall sentinel & cached concrete engine physics vtables
uintptr_t   g_engineBase         = 0;
uintptr_t   g_gameBase           = 0;
size_t      g_engineImageSize    = 0;
size_t      g_gameImageSize      = 0;
void*       g_fnPurecall         = nullptr;
const void* g_vtblCPhysicsBind   = nullptr;
const void* g_vtblPhysicsRagdoll = nullptr;
const void* g_vtblPhysicsWalkFly = nullptr;

FnGsGetLevel          g_fnGsGetLevel       = nullptr;

FnFsExists            g_fnFsExists         = nullptr;
SRWLOCK               g_vfsProbeLock       = SRWLOCK_INIT;
std::atomic<ULONGLONG> g_installDoneTickMs{0};
bool                  g_vfsCheckDone       = false;
bool                  g_vfsYamatoMissing   = false;
bool                  g_vfsMgrrMissing     = false;
bool                  g_vfsLocked          = false;
bool                  g_vfsLogged          = false;
int                   g_vfsProbeAttempts   = 0;
ULONGLONG             g_vfsLastProbeMs     = 0;

// Return true ONLY when a local proxy avifil32.dll is loaded from the game root directory
// (same folder as DyingLightGame.exe), NOT Windows' system C:\Windows\System32\avifil32.dll
// which engine_x64_rwdi.dll always imports on vanilla installations.
bool IsLocalMgrrProxyDllLoaded() {
    wchar_t exePath[1024] = {};
    const DWORD exeLen = GetModuleFileNameW(nullptr, exePath, 1024);
    if (exeLen == 0 || exeLen >= 1024) {
        return false;
    }

    auto extractNormDir = [](wchar_t* path) -> const wchar_t* {
        for (wchar_t* p = path; *p; ++p) {
            if (*p == L'/') *p = L'\\';
        }
        wchar_t* slash = wcsrchr(path, L'\\');
        if (!slash) return nullptr;
        *slash = L'\0';
        const wchar_t* s = path;
        if (wcsncmp(s, L"\\\\?\\", 4) == 0) {
            s += 4;
        }
        return (*s != L'\0') ? s : nullptr;
    };

    const wchar_t* exeDir = extractNormDir(exePath);
    if (!exeDir) {
        return false;
    }

    std::wstring localAviPath(exeDir);
    localAviPath += L"\\avifil32.dll";
    if (GetModuleHandleW(localAviPath.c_str()) != nullptr) {
        return true;
    }

    HMODULE hAvi = GetModuleHandleW(L"avifil32.dll");
    if (!hAvi) {
        return false;
    }
    wchar_t aviPath[1024] = {};
    const DWORD aviLen = GetModuleFileNameW(hAvi, aviPath, 1024);
    if (aviLen == 0 || aviLen >= 1024) {
        return false;
    }
    const wchar_t* aviDir = extractNormDir(aviPath);
    return (aviDir != nullptr && _wcsicmp(exeDir, aviDir) == 0);
}

FnLevelGetFXManager   g_fnGetFXManager     = nullptr;
FnGetActiveCamera     g_fnGetActiveCamera  = nullptr;
FnGetCombinedMatrix   g_fnGetCombinedMtx   = nullptr;
FnGetCamVec           g_fnGetCamPos        = nullptr;
FnGetCamVec           g_fnGetCamFwd        = nullptr;
FnGetCamVec           g_fnGetCamLeft       = nullptr;
FnCamGetFov           g_fnCamGetFov        = nullptr;
FnCamSetFov           g_fnCamSetFov        = nullptr;
FnCamForceFrame       g_fnCamForceFrame    = nullptr;
FnModelGetElemID      g_fnModelGetElemID   = nullptr;
FnModelIsHidden       g_fnModelIsHidden    = nullptr;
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
FnWmcSetCurrentAttack   g_fnSetCurrentAttack      = nullptr;
FnWmcCheckWeaponChanged g_fnWmcCheckWeaponChanged = nullptr;
FnGetEquippedItem     g_fnGetEquippedItem  = nullptr;

// Chainable detours
ChainDetour64 g_detWmcOnAction;
ChainDetour64 g_detWtcOnAction;
ChainDetour64 g_detWmcThrowAim;
ChainDetour64 g_detWmcSetCurAtk;
ChainDetour64 g_detWmcExecThrow;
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
ChainDetour64 g_detArmorDamage;
ChainDetour64 g_detFppCamUpdate;
ChainDetour64 g_detLoadSavedState;
ChainDetour64 g_detCalcFallDmg;
ChainDetour64 g_detGetMaxHealth;
SRWLOCK       g_hookedSaveLock = SRWLOCK_INIT;
char          g_hookedLoadSaveKey[128] = {};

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

// Vanilla engine+0x3C2450 PABlender ragdoll stand-up NULL-guard state
uint8_t* g_ragdollGuardStub          = nullptr;
uint8_t  g_ragdollGuardOrigBytes[14] = {};
bool     g_ragdollGuardInstalled     = false;

static const uint8_t kSigEngineRagdollLoop[21] = {
    0x48, 0x8B, 0x83, 0xC0, 0x01, 0x00, 0x00, // 0x3C2450: mov rax, [rbx+0x1C0]
    0x48, 0x8B, 0x88, 0xA8, 0x00, 0x00, 0x00, // 0x3C2457: mov rcx, [rax+0xA8]
    0x8B, 0xBC, 0x31, 0x90, 0x00, 0x00, 0x00  // 0x3C245E: mov edi, [rcx+rsi+0x90]
};
static const uint8_t kSigEngineRagdollExit[13] = {
    0x4C, 0x8B, 0x6C, 0x24, 0x50,             // 0x3C25A6: mov r13, [rsp+0x50]
    0x8B, 0x74, 0x24, 0x40,                   // 0x3C25AB: mov esi, [rsp+0x40]
    0x4C, 0x8B, 0x7D, 0xD0                    // 0x3C25AF: mov r15, [rbp-0x30]
};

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

size_t ReadModuleSizeOfImage(uintptr_t base) {
    if (!IsReadablePtr(reinterpret_cast<const void*>(base), sizeof(IMAGE_DOS_HEADER))) return 0;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > 0x1000) return 0;
    const uintptr_t ntAddr = base + static_cast<uintptr_t>(dos->e_lfanew);
    if (!IsReadablePtr(reinterpret_cast<const void*>(ntAddr), sizeof(IMAGE_NT_HEADERS64))) return 0;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(ntAddr);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return 0;
    }
    return static_cast<size_t>(nt->OptionalHeader.SizeOfImage);
}

inline bool IsInGameImage(const void* p) {
    const uintptr_t a = reinterpret_cast<uintptr_t>(p);
    return g_gameBase != 0 && g_gameImageSize != 0 &&
           a >= g_gameBase && (a - g_gameBase) < g_gameImageSize;
}

inline bool IsInEngineImage(const void* p) {
    const uintptr_t a = reinterpret_cast<uintptr_t>(p);
    return g_engineBase != 0 && g_engineImageSize != 0 &&
           a >= g_engineBase && (a - g_engineBase) < g_engineImageSize;
}

inline bool IsInEngineOrGameImage(const void* p) {
    return IsInGameImage(p) || IsInEngineImage(p);
}

inline bool IsPurecallTarget(const void* fn) {
    if (!fn) return true;
    if (g_fnPurecall && fn == g_fnPurecall) return true;
    if (g_fnPurecall && IsInEngineOrGameImage(fn) && IsReadablePtr(fn, 6)) {
        const auto* b = reinterpret_cast<const uint8_t*>(fn);
        // Reject MSVC import thunks: jmp QWORD PTR [rip + disp32] (FF 25 xx xx xx xx) -> VCRUNTIME140!_purecall
        if (b[0] == 0xFF && b[1] == 0x25) {
            const int32_t disp = *reinterpret_cast<const int32_t*>(b + 2);
            const uintptr_t iatSlot = static_cast<uintptr_t>(
                static_cast<intptr_t>(reinterpret_cast<uintptr_t>(fn) + 6) + static_cast<intptr_t>(disp));
            if (IsReadablePtr(reinterpret_cast<const void*>(iatSlot), sizeof(void*)) &&
                *reinterpret_cast<void* const*>(iatSlot) == g_fnPurecall) {
                return true;
            }
        }
    }
    return false;
}

// Validates that an object's vtable and target virtual function pointer reside inside
// engine_x64_rwdi.dll or gamedll_x64_rwdi.dll PE image bounds and are NOT _purecall thunks
// (prevents UAF jumps into driver/heap memory and __fastfail abort on abstract vtable slots).
inline bool ReadValidEngineOrGameVfn(const void* obj, size_t minObjBytes, size_t slotByteOffset, void*& outFn) {
    outFn = nullptr;
    if (!IsReadablePtr(obj, minObjBytes)) return false;
    void* const* vtbl = *reinterpret_cast<void* const* const*>(obj);
    if (!IsInEngineOrGameImage(vtbl) || !IsReadablePtr(vtbl, slotByteOffset + sizeof(void*))) return false;
    void* fn = vtbl[slotByteOffset / sizeof(void*)];
    if (!IsInEngineOrGameImage(fn) || IsPurecallTarget(fn)) return false;
    outFn = fn;
    return true;
}

// Fast cached MSVC x64 RTTI CompleteObjectLocator check for concrete engine physics interfaces.
// Verified in engine_x64_rwdi.dll (Steam 1.55):
//   - CPhysicsBind primary interface:            voff == 0x0   (COL 0x8E0D90, vtbl 0x831BB8)
//   - CODEPhysicsRagdoll IPhysicsRagdoll subobj: voff == 0x700 (COL 0x8EF908, vtbl 0x86B090; +0x0 is CODEPhysics base)
//   - CODEPhysicsWalkFly IPhysicsWalk subobj:    voff == 0x700 (COL 0x8EFE10, vtbl 0x86D618; +0x0 is CODEPhysics base)
// Rejects ABA-reallocated unrelated engine objects such as CThreadContextData<SCOFrameData>.
bool HasConcreteEngineRtti(const void* obj, size_t minObjBytes,
                           const char* expectedMangled, uint32_t expectedVoff,
                           const void*& cachedVtbl) {
    if (!IsReadablePtr(obj, minObjBytes)) return false;
    const void* vtbl = *reinterpret_cast<const void* const*>(obj);
    if (cachedVtbl != nullptr) {
        return vtbl == cachedVtbl;
    }
    if (!IsInEngineImage(vtbl) ||
        reinterpret_cast<uintptr_t>(vtbl) < g_engineBase + sizeof(void*)) {
        return false;
    }
    const void* const* colSlot = reinterpret_cast<const void* const*>(vtbl) - 1;
    if (!IsReadablePtr(colSlot, sizeof(void*))) return false;
    const void* colPtr = *colSlot;
    struct MsvcRttiCol64 {
        uint32_t signature;
        uint32_t offset;
        uint32_t cdOffset;
        uint32_t typeDescRva;
        uint32_t classHierRva;
        uint32_t selfRva;
    };
    if (!IsInEngineImage(colPtr) || !IsReadablePtr(colPtr, sizeof(MsvcRttiCol64))) return false;
    const auto* col = reinterpret_cast<const MsvcRttiCol64*>(colPtr);
    if (col->signature != 1 || col->offset != expectedVoff || col->cdOffset != 0) return false;
    if (static_cast<uintptr_t>(col->selfRva) != (reinterpret_cast<uintptr_t>(colPtr) - g_engineBase)) {
        return false;
    }
    if (static_cast<size_t>(col->typeDescRva) + 24 >= g_engineImageSize) return false;
    const char* mangled = reinterpret_cast<const char*>(g_engineBase + col->typeDescRva + 16);
    if (!IsReadablePtr(mangled, 48) || std::strcmp(mangled, expectedMangled) != 0) return false;
    cachedVtbl = vtbl;
    return true;
}

inline bool IsLiveGameControlActor(const void* actor) {
    if (!IsReadablePtr(actor, 0x360)) return false;
    const void* mainVtbl = *reinterpret_cast<const void* const*>(actor);
    const void* ctrlVtbl = *reinterpret_cast<const void* const*>(
        reinterpret_cast<const uint8_t*>(actor) + 0x18);
    const void* lifeVtbl = *reinterpret_cast<const void* const*>(
        reinterpret_cast<const uint8_t*>(actor) + 0x350);
    return IsInEngineOrGameImage(mainVtbl) &&
           IsInEngineOrGameImage(ctrlVtbl) &&
           IsInEngineOrGameImage(lifeVtbl);
}

void* GetSpatialMgr();
void* ResolveLiveRegisteredHumanAi(uintptr_t actorId, uintptr_t expectedHealthMod = 0);
// JCE-specific safe re-resolution helpers (defined below, right after
// ResolveLiveRegisteredHumanAi). They re-acquire a captured zombie that the engine keeps
// out of AIManager's registered-AI vectors (28-AI active pool overflow) WITHOUT ever
// dereferencing an unverified pointer.
void* ResolveJceCapturedEnemyIdentity(uintptr_t actorId, uintptr_t expectedHealthMod);
void* ResolveJceCapturedEnemyFallback(uintptr_t actorId, uintptr_t expectedHealthMod);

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
    // Optional progression / UI SFX WAVs (cleanly fall back to existing Vergil clips if absent)
    PolyAudioPool::SoundClip uiMove, uiConfirm, uiDeny;
    PolyAudioPool::SoundClip orbRed, orbPurple;
    // Judgement Cut End (JCE, v0.4.0) 6-phase audio suite
    PolyAudioPool::SoundClip jceVoYouShallDie;
    PolyAudioPool::SoundClip jceChargeStart, jceChargeLoop;
    PolyAudioPool::SoundClip jceBurstStart, jceDashVanish, jceDarkVoid;
    PolyAudioPool::SoundClip jceSlashStorm, jceLandingSpark;
    PolyAudioPool::SoundClip jceSheathClick, jceGlassCrack, jceShatterFin;
    // Classic default DMC5 Stylish Rank announcer voice clips (D..SSS, 2 variants each)
    PolyAudioPool::SoundClip styleRank[7][2];
} g_sfx;

constexpr int kTagStyleAnnouncer = 804;
double   g_styleAnnounceAt[8]    = {};
int      g_styleLastAnnouncedRank = 0;
uint32_t g_styleVarIdx[8]        = {};
bool     g_styleActive            = false;

std::atomic<ULONGLONG> g_lastOrbSfxTickMs{0};

void LoadAllSfx() {
    g_audio.SetLogCallback([](const char* msg) {
        if (msg && msg[0]) LogMsg("%s", msg);
    });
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
    int uiOptOk = 0;
    uiOptOk += loadOne("yamato_ui_move.wav",      g_sfx.uiMove) ? 1 : 0;
    uiOptOk += loadOne("yamato_ui_confirm.wav",   g_sfx.uiConfirm) ? 1 : 0;
    uiOptOk += loadOne("yamato_ui_deny.wav",      g_sfx.uiDeny) ? 1 : 0;
    uiOptOk += loadOne("yamato_orb_red.wav",      g_sfx.orbRed) ? 1 : 0;
    uiOptOk += loadOne("yamato_orb_purple.wav",   g_sfx.orbPurple) ? 1 : 0;
    int jceOk = 0;
    jceOk += loadOne("jce_vo_you_shall_die.wav",  g_sfx.jceVoYouShallDie) ? 1 : 0;
    jceOk += loadOne("jce_charge_start.wav",      g_sfx.jceChargeStart) ? 1 : 0;
    jceOk += loadOne("jce_charge_loop.wav",       g_sfx.jceChargeLoop) ? 1 : 0;
    jceOk += loadOne("jce_burst_start.wav",       g_sfx.jceBurstStart) ? 1 : 0;
    jceOk += loadOne("jce_dash_vanish.wav",       g_sfx.jceDashVanish) ? 1 : 0;
    jceOk += loadOne("jce_dark_void.wav",         g_sfx.jceDarkVoid) ? 1 : 0;
    jceOk += loadOne("jce_slash_storm.wav",       g_sfx.jceSlashStorm) ? 1 : 0;
    jceOk += loadOne("jce_landing_spark.wav",     g_sfx.jceLandingSpark) ? 1 : 0;
    jceOk += loadOne("jce_sheath_click.wav",      g_sfx.jceSheathClick) ? 1 : 0;
    jceOk += loadOne("jce_glass_crack.wav",       g_sfx.jceGlassCrack) ? 1 : 0;
    jceOk += loadOne("jce_shatter_fin.wav",       g_sfx.jceShatterFin) ? 1 : 0;
    static constexpr const char* kStyleSlugs[7] = {"d", "c", "b", "a", "s", "ss", "sss"};
    int styleOk = 0;
    for (int ri = 0; ri < 7; ++ri) {
        for (int vi = 0; vi < 2; ++vi) {
            char fname[64] = {};
            std::snprintf(fname, sizeof(fname), "style_rank_%s_%02d.wav", kStyleSlugs[ri], vi);
            styleOk += loadOne(fname, g_sfx.styleRank[ri][vi]) ? 1 : 0;
        }
    }
    LogMsg("PolyAudioPool initialized [%s]: %d/28 Vergil SFX WAVs loaded (+%d/5 UI/Orb, +%d/11 JCE, +%d/14 Style WAVs)",
           g_audio.GetBackendStatus(), ok, uiOptOk, jceOk, styleOk);

    // YamatoPortal runtime: reuse the exact same "<g_modDir>\sfx" narrow-char directory.
    char sfxDir[MAX_PATH] = {};
    std::snprintf(sfxDir, sizeof(sfxDir), "%s\\sfx", g_modDir);
    YamatoPortal::Init(&g_audio, sfxDir);
}

inline void PlaySfx(const PolyAudioPool::SoundClip& clip, float relVol = 1.0f, float pitch = 1.0f, int tag = 0) {
    // Keep ~4.2 dB headroom so concurrent JC / Noto / Mirage voices never clip [-1, 1]
    constexpr float kHeadroomMul = 0.62f;
    float vol = g_cfg.masterSfxVolume * std::min(1.0f, relVol) * kHeadroomMul;
    g_audio.Play(clip, vol, pitch, tag);
}

void ResetStyleAnnouncerState() {
    g_audio.StopByTag(kTagStyleAnnouncer);
    g_styleLastAnnouncedRank = 0;
    for (int i = 0; i < 8; ++i) g_styleAnnounceAt[i] = 0.0;
}

void TryPlayStyleRankPromotion(int newRank, double nowSec) {
    if (newRank < 1 || newRank > 7 || !g_styleActive) return;
    const double lastAt = g_styleAnnounceAt[newRank];
    if (newRank <= g_styleLastAnnouncedRank && lastAt > 0.0 && (nowSec - lastAt) < 2.5) {
        return;
    }
    const int ri = newRank - 1;
    const uint32_t pref = g_styleVarIdx[newRank] & 1u;
    const PolyAudioPool::SoundClip* clip = nullptr;
    if (!g_sfx.styleRank[ri][pref].pcmStereo.empty()) {
        clip = &g_sfx.styleRank[ri][pref];
        g_styleVarIdx[newRank] = pref ^ 1u;
    } else if (!g_sfx.styleRank[ri][pref ^ 1u].pcmStereo.empty()) {
        clip = &g_sfx.styleRank[ri][pref ^ 1u];
    }
    if (!clip) return;
    g_audio.StopByTag(kTagStyleAnnouncer);
    PlaySfx(*clip, 0.95f, 1.0f, kTagStyleAnnouncer);
    g_styleAnnounceAt[newRank] = nowSec;
    g_styleLastAnnouncedRank = newRank;
}

// ---------------------------------------------------------------------------
// Main-thread SFX throttles (anti-clipping)
// Burst sources (Mirage Pierce multi-hit, Rapid Slash delayed wakes) can fire
// many voices inside a few frames. Stacking the very same WAV at the same phase
// produces audible crackle/clipping, so every burst source is rate-limited here.
// ---------------------------------------------------------------------------
double g_lastMiragePierceSfxSec = -10.0;
double g_lastRapidMultiSfxSec   = -10.0;

inline void PlayMiragePierceSfx(double nowSec, float relVol, double minIntervalSec = 0.055) {
    if ((nowSec - g_lastMiragePierceSfxSec) < minIntervalSec) return;
    g_lastMiragePierceSfxSec = nowSec;
    PlaySfx(g_sfx.miragePierce, relVol, RandRange(0.95f, 1.06f));
}

inline void PlayRapidMultiSfx(double nowSec, float relVol = 0.42f, double minIntervalSec = 0.075) {
    if ((nowSec - g_lastRapidMultiSfxSec) < minIntervalSec) return;
    g_lastRapidMultiSfxSec = nowSec;
    PlaySfx(g_sfx.rapidMulti, relVol, RandRange(0.96f, 1.05f));
}

// =========================================================================
// Engine Object Inspection Helpers
// =========================================================================
const TtlString* GetItemDescName(void* desc) {
    void* fnPtr = nullptr;
    if (!ReadValidEngineOrGameVfn(desc, 0x10, 0x198, fnPtr)) return nullptr;
    // Mandatory null guard on ItemDescWithContext->m_InnerDesc (+0x8) per MOD-12!
    if (g_gameBase && reinterpret_cast<uintptr_t>(fnPtr) == (g_gameBase + YamatoProfile::RVA_GAME_CTX_GET_NAME.get())) {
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

bool IsLegacyYamatoCraftplanName(const TtlString* s) {
    if (!s || !s->ptr) return false;
    if (s->len == 21 && std::strncmp(s->ptr, "Craftplan_DMC5_Yamato", 21) == 0) return true;
    if (s->len == 31 && std::strncmp(s->ptr, "Craftplan_DMC5_Yamato_Resonance", 31) == 0) return true;
    return false;
}

void*  g_lastPurgedPlayer  = nullptr;
int    g_purgePassCount    = 0;
double g_lastPurgeCheckSec = 0.0;

void FreeTtlVec(TtlPtrVec& v);

void MaybePurgeLegacyYamatoCraftplans(void* player, double nowSec) {
    if (!IsReadablePtr(player, 0x940) || !g_gameBase) return;
    if (player != g_lastPurgedPlayer) {
        g_lastPurgedPlayer  = player;
        g_purgePassCount    = 0;
        g_lastPurgeCheckSec = 0.0;
    }
    if (g_purgePassCount >= 2) return;
    // Pass 0 immediately upon entering world; Pass 1 after 2.0s in case save restore finishes late
    if (g_purgePassCount > 0 && (nowSec - g_lastPurgeCheckSec) < 2.0) return;
    g_lastPurgeCheckSec = nowSec;
    g_purgePassCount++;

    void* inv = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(player) + 0x938);
    void* rawGetAll = nullptr;
    void* rawRemoveOne = nullptr;
    if (!ReadValidEngineOrGameVfn(inv, 0x90, 0x78, rawGetAll) ||
        !ReadValidEngineOrGameVfn(inv, 0x90, 0x48, rawRemoveOne)) {
        return;
    }
    using FnGetAllItems = TtlPtrVec* (__fastcall*)(void*, TtlPtrVec*, int);
    using FnRemoveOne   = uint8_t    (__fastcall*)(void*, void*, int);
    auto fnGetAll    = reinterpret_cast<FnGetAllItems>(rawGetAll);
    auto fnRemoveOne = reinterpret_cast<FnRemoveOne>(rawRemoveOne);

    struct LegacyHit {
        void*       item;
        std::string name;
    };
    std::vector<LegacyHit> toPurge;

    TtlPtrVec vec{};
    fnGetAll(inv, &vec, 10 /*all 10 inventory subcontainers incl. CategoryType_Collectable*/);
    if (IsValidPtr(vec.data) && vec.count > 0 && vec.count < 8192) {
        for (uint32_t i = 0; i < vec.count; ++i) {
            void* item = vec.data[i];
            if (!IsReadablePtr(item, 0x68)) continue;
            void* desc = reinterpret_cast<uint8_t*>(item) + 0x58;
            const TtlString* nm = GetItemDescName(desc);
            if (IsLegacyYamatoCraftplanName(nm)) {
                toPurge.push_back({item, std::string(nm->ptr, nm->len)});
            }
        }
    }
    FreeTtlVec(vec);

    for (const auto& hit : toPurge) {
        uint8_t ok = fnRemoveOne(inv, hit.item, 0);
        LogMsg("Legacy blueprint cleanup (pass=%d): removed '%s' (%p) ok=%u",
               g_purgePassCount, hit.name.c_str(), hit.item, static_cast<unsigned>(ok));
    }
    if (toPurge.empty() && g_purgePassCount == 1) {
        LogMsg("Legacy blueprint cleanup (pass=1): no Craftplan_DMC5_Yamato entries in player inventory");
    }
}

void*  g_lastOwnedCheckPlayer = nullptr;
double g_lastOwnedCheckSec    = 0.0;
bool   g_cachedYamatoOwned    = false;

bool RefreshYamatoOwnedState(void* player, bool holding, double nowSec) {
    if (!IsValidPtr(player)) {
        g_lastOwnedCheckPlayer = nullptr;
        g_cachedYamatoOwned    = false;
        return false;
    }
    if (holding) {
        g_lastOwnedCheckPlayer = player;
        g_cachedYamatoOwned    = true;
        return true;
    }
    if (player == g_lastOwnedCheckPlayer && (nowSec - g_lastOwnedCheckSec) < 0.50) {
        return g_cachedYamatoOwned;
    }
    g_lastOwnedCheckPlayer = player;
    g_lastOwnedCheckSec    = nowSec;

    bool found = false;
    if (IsReadablePtr(player, 0x940)) {
        void* inv = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(player) + 0x938);
        void* rawGetAll = nullptr;
        if (ReadValidEngineOrGameVfn(inv, 0x90, 0x78, rawGetAll)) {
            using FnGetAllItems = TtlPtrVec* (__fastcall*)(void*, TtlPtrVec*, int);
            auto fnGetAll = reinterpret_cast<FnGetAllItems>(rawGetAll);
            TtlPtrVec vec{};
            fnGetAll(inv, &vec, 10);
            if (IsValidPtr(vec.data) && vec.count > 0 && vec.count < 8192) {
                for (uint32_t i = 0; i < vec.count; ++i) {
                    void* item = vec.data[i];
                    if (!IsReadablePtr(item, 0x68)) continue;
                    void* desc = reinterpret_cast<uint8_t*>(item) + 0x58;
                    if (IsYamatoDesc(desc)) {
                        found = true;
                        break;
                    }
                }
            }
            FreeTtlVec(vec);
        }
    }
    g_cachedYamatoOwned = found;
    return found;
}

void* GetLocalPlayer() {
    if (!g_gameBase) return nullptr;
    void* gGame = *reinterpret_cast<void**>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_GAMEDI.get());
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
    if (!IsReadablePtr(wmc, 0x40)) return nullptr;
    void* const* vtbl = *reinterpret_cast<void* const* const*>(wmc);
    if (!IsInGameImage(vtbl) || !IsReadablePtr(vtbl, 0x28) || !IsInGameImage(vtbl[4])) {
        return nullptr;
    }
    using FnGetOwner = void* (__fastcall*)(void*);
    return reinterpret_cast<FnGetOwner>(vtbl[4])(wmc);
}

bool GetActorPos(void* actor, Vec3& out) {
    void* fn = nullptr;
    if (!ReadValidEngineOrGameVfn(actor, 0x20, 0x270, fn)) return false;
    using FnPos = Vec3* (__fastcall*)(void*, Vec3*);
    Vec3 tmp{};
    Vec3* r = reinterpret_cast<FnPos>(fn)(actor, &tmp);
    if (!r || !std::isfinite(r->x)) return false;
    out = *r;
    return true;
}

bool GetEnemyHeadPos(void* enemy, Vec3& out) {
    if (!IsReadablePtr(enemy, 0x28)) return false;
    void* sub = reinterpret_cast<uint8_t*>(enemy) + 0x18;
    void* fn  = nullptr;
    if (!ReadValidEngineOrGameVfn(sub, 0x10, 0x1C8, fn)) return GetActorPos(enemy, out);
    using FnHead = Vec3* (__fastcall*)(void*, Vec3*);
    Vec3 tmp{};
    Vec3* r = reinterpret_cast<FnHead>(fn)(sub, &tmp);
    if (!r || !std::isfinite(r->x)) return GetActorPos(enemy, out);
    out = *r;
    return true;
}

bool IsEnemyDead(void* enemy) {
    if (!IsReadablePtr(enemy, 0x360)) return true;
    void* sub = reinterpret_cast<uint8_t*>(enemy) + 0x350;
    void* fn  = nullptr;
    if (!ReadValidEngineOrGameVfn(sub, 0x10, 0x40, fn)) return true;
    using FnDead = bool (__fastcall*)(void*);
    return reinterpret_cast<FnDead>(fn)(sub);
}

// =========================================================================
// BalanceRevision=3 — Player Health Helpers, DT Auto-Heal, Enemy Level & NG+
// =========================================================================
// SAFETY POLICY: this translation unit is compiled with MinGW-w64 g++ (see
// tools/native/build_plugin.ps1), which does NOT support the MSVC __try/__except
// extension. Every access below is therefore guarded by IsReadablePtr() (which is
// backed by the SEH-based IsBadReadPtr) plus ReadValidEngineOrGameVfn() vtable
// validation — the exact same policy the rest of this file already uses.

// Current player HP: preferred player->vcall[+0x638](player), fallback to the raw
// player field at +0x125C. Returns false whenever the value cannot be trusted.
bool ReadPlayerHealthSafe(void* player, float& outCurHp) {
    outCurHp = 0.0f;
    if (!IsValidPtr(player)) return false;

    float hp   = 0.0f;
    bool  read = false;

    void* fn = nullptr;
    if (ReadValidEngineOrGameVfn(player, 0x10, 0x638, fn)) {
        using FnGetCurHp = float (__fastcall*)(void*);
        hp   = reinterpret_cast<FnGetCurHp>(fn)(player);
        read = true;
    }
    if (!read) {
        const void* hpField = reinterpret_cast<const uint8_t*>(player) + 0x125C;
        if (IsReadablePtr(hpField, sizeof(float))) {
            hp   = *reinterpret_cast<const float*>(hpField);
            read = true;
        }
    }
    if (!read) return false;
    if (!std::isfinite(hp) || hp < 0.0f || hp >= 1e7f) return false;
    outCurHp = hp;
    return true;
}

// Player MaxHP: player->vcall[+0x148](player, -1) routes through
// PlayerDI::GetMaxHealth, therefore it already includes the Blue Orb +HP bonus.
bool ReadPlayerMaxHealthSafe(void* player, float& outMaxHp) {
    outMaxHp = 0.0f;
    if (!IsValidPtr(player)) return false;
    void* fn = nullptr;
    if (!ReadValidEngineOrGameVfn(player, 0x10, 0x148, fn)) return false;
    using FnGetMaxHp = float (__fastcall*)(void*, int32_t);
    float maxHp = reinterpret_cast<FnGetMaxHp>(fn)(player, -1);
    if (!std::isfinite(maxHp) || maxHp <= 1.0f || maxHp >= 1e7f) return false;
    outMaxHp = maxHp;
    return true;
}

// Absolute HP setter. The HealthModule is EMBEDDED at player + 0x8F8 (it is NOT a
// secondary pointer!). Slot +0x28 takes (targetAbsHp, flag) and sets the ABSOLUTE
// target HP (not a delta).
bool SetPlayerHealthAbsSafe(void* player, float targetAbsHp) {
    if (!IsValidPtr(player)) return false;
    if (!std::isfinite(targetAbsHp) || targetAbsHp < 0.0f) return false;
    void* healthMod = reinterpret_cast<void*>(reinterpret_cast<uint8_t*>(player) + 0x8F8);
    void* fn = nullptr;
    if (!ReadValidEngineOrGameVfn(healthMod, 0x28, 0x20, fn)) return false;
    using FnSetHealthAbs = void (__fastcall*)(void* healthMod, float targetAbsHp, int32_t flag);
    reinterpret_cast<FnSetHealthAbs>(fn)(healthMod, targetAbsHp, 0);
    return true;
}

// DT -> HP steady auto-heal (BalanceRevision=3). Burns DT runes at a fixed rate and
// restores a fraction of MaxHP per second. Never heals past the HP threshold and
// never spends below the configured DT reserve floor.
void TickDtAutoHeal(void* player, float dt, bool canHealNow) {
    if (!g_cfg.dtAutoHealEnable || !canHealNow || !(dt > 0.0f)) return;
    if (!IsValidPtr(player)) return;
    if (!(g_state.dtCurrentRunes > g_cfg.dtAutoHealMinReserveDt + 1e-4f)) return;

    float curHp = 0.0f, maxHp = 0.0f;
    if (!ReadPlayerHealthSafe(player, curHp)) return;
    if (!ReadPlayerMaxHealthSafe(player, maxHp)) return;
    if (!(curHp > 0.01f)) return;

    const float targetCapHp = maxHp * g_cfg.dtAutoHealHpThreshold;
    if (!(curHp < targetCapHp - 0.05f)) return;

    const float availDt = std::max(0.0f, g_state.dtCurrentRunes - g_cfg.dtAutoHealMinReserveDt);
    if (!(availDt > 0.0f)) return;

    const float hpPerDt = maxHp * g_cfg.dtAutoHealHpFracPerSec /
                          std::max(1e-4f, g_cfg.dtAutoHealDtPerSec);
    const float dtSpend = std::min(availDt,
                                   std::min(g_cfg.dtAutoHealDtPerSec * dt,
                                            (targetCapHp - curHp) / std::max(1e-4f, hpPerDt)));
    if (!(dtSpend > 1e-6f)) return;

    const float nextAbsHp = std::min(targetCapHp, curHp + dtSpend * hpPerDt);
    if (!SetPlayerHealthAbsSafe(player, nextAbsHp)) return;
    g_state.dtCurrentRunes = std::max(g_cfg.dtAutoHealMinReserveDt,
                                      g_state.dtCurrentRunes - dtSpend);
}

// Enemy level read from the live CAI vtable slot +0x710 (int16 level; -1 = current).
// MUST only ever be called on a LIVE enemy — never on a dead / destroyed object.
int ReadLiveEnemyLevelSafe(void* liveEnemy) {
    if (!IsValidPtr(liveEnemy)) return 0;
    void* fn = nullptr;
    if (!ReadValidEngineOrGameVfn(liveEnemy, 0x10, 0x710, fn)) return 0;
    using FnGetEnemyLevel = int16_t (__fastcall*)(void*, int32_t);
    int16_t lv = reinterpret_cast<FnGetEnemyLevel>(fn)(liveEnemy, -1);
    if (lv < 0) return 0;
    if (lv > 100) return 100;
    return static_cast<int>(lv);
}

// New Game Plus detection (never crashes).
// Primary : CGame* -> Session* -> int32 NG+ counter at +0x2C00 (> 0 => NG+ active)
// Fallback: gamedll+0x01C11F8F byte flag (only when the primary chain breaks).
bool IsNewGamePlusActiveSafe() {
    if (!g_gameBase) return false;

    void* gGame = nullptr;
    if (IsReadablePtr(reinterpret_cast<const void*>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_GAMEDI.get()),
                      sizeof(void*))) {
        gGame = *reinterpret_cast<void**>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_GAMEDI.get());
    }
    if (gGame && IsReadablePtr(reinterpret_cast<const uint8_t*>(gGame) + 0x540, sizeof(void*))) {
        void* sess = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(gGame) + 0x540);
        if (sess && IsReadablePtr(reinterpret_cast<const uint8_t*>(sess) + 0x2C00, sizeof(int32_t))) {
            return (*reinterpret_cast<int32_t*>(reinterpret_cast<uint8_t*>(sess) + 0x2C00) > 0);
        }
    }

    const void* flagAddr = reinterpret_cast<const void*>(g_gameBase + YamatoProfile::RVA_GAME_NGPLUS_FLAG.get());
    if (IsReadablePtr(flagAddr, 1)) {
        return (*reinterpret_cast<const uint8_t*>(flagAddr) != 0);
    }
    return false;
}

// PlayerDI::GetMaxHealth hook (gamedll+0x00BA7170, 16B non-RIP prologue):
// grants the Blue Orb max-HP bonus to the LOCAL player only.
float __fastcall Hook_PlayerDI_GetMaxHealth(void* player, int32_t param) {
    FnGetMaxHealth orig = g_detGetMaxHealth.Original<FnGetMaxHealth>();
    if (!orig) return 0.0f;
    const float baseMax = orig(player, param);
    if (player != nullptr && player == GetLocalPlayer() &&
        std::isfinite(baseMax) && baseMax > 1.0f) {
        return baseMax + YamatoProgression::GetCurrentBlueBonusMaxHp();
    }
    return baseMax;
}

// Cache true static maxHP per enemy (populated from enemy->vcall[+0x148](-1) and Hook_HudEnemyHp_Update).
// Keyed by CAI* and validated/overwritten with HealthModule* so recycled heap slots never retain stale maxHP.
struct CachedEnemyMaxHp {
    uintptr_t healthMod = 0;
    float     maxHp     = 0.0f;
};
SRWLOCK                                         g_maxHpCacheLock = SRWLOCK_INIT;
std::unordered_map<uintptr_t, CachedEnemyMaxHp> g_enemyTrueMaxHp;

void EraseCachedEnemyMaxHp(uintptr_t eKey) {
    AcquireSRWLockExclusive(&g_maxHpCacheLock);
    g_enemyTrueMaxHp.erase(eKey);
    ReleaseSRWLockExclusive(&g_maxHpCacheLock);
}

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
    void* fnMaxHp = nullptr;
    if (ReadValidEngineOrGameVfn(enemy, 0xCF0, 0x148, fnMaxHp)) {
        using FnGetMaxHP = float (__fastcall*)(void*, int32_t);
        float v = reinterpret_cast<FnGetMaxHP>(fnMaxHp)(enemy, -1);
        if (std::isfinite(v) && v > 1.0f && v < 1e7f) {
            trueMax = v;
        }
    }

    float m = 0.0f;
    if (trueMax > 1.0f) {
        // Authoritative static maxHP: overwrite cache directly (never std::max with stale prior occupant!)
        m = std::max(trueMax, c);
        AcquireSRWLockExclusive(&g_maxHpCacheLock);
        if (g_enemyTrueMaxHp.size() > 512) {
            g_enemyTrueMaxHp.clear();
        }
        g_enemyTrueMaxHp[e] = { hm, m };
        ReleaseSRWLockExclusive(&g_maxHpCacheLock);
    } else {
        float cachedMax = 0.0f;
        AcquireSRWLockExclusive(&g_maxHpCacheLock);
        auto it = g_enemyTrueMaxHp.find(e);
        if (it != g_enemyTrueMaxHp.end() && it->second.healthMod == hm) {
            cachedMax = it->second.maxHp;
        }
        m = std::max(cachedMax, c);
        if (m <= 1.0f) {
            float disp = *reinterpret_cast<float*>(hm + 0x7C);
            if (std::isfinite(disp) && disp > 1.0f) m = disp;
        }
        if (!std::isfinite(m) || m <= 0.0f) {
            ReleaseSRWLockExclusive(&g_maxHpCacheLock);
            return false;
        }
        if (g_enemyTrueMaxHp.size() > 512) {
            g_enemyTrueMaxHp.clear();
        }
        g_enemyTrueMaxHp[e] = { hm, m };
        ReleaseSRWLockExclusive(&g_maxHpCacheLock);
    }

    if (!std::isfinite(m) || m <= 0.0f) return false;
    curHP = c;
    maxHP = m;
    return true;
}

bool IsHostileToPlayer(void* player, void* cand) {
    if (!IsReadablePtr(cand, 0x10) || player == cand) return false;
    if (!IsInEngineOrGameImage(*reinterpret_cast<const void* const*>(cand))) return false;
    void* fn = nullptr;
    if (!ReadValidEngineOrGameVfn(player, 0x10, 0x150, fn)) return false;
    using FnHostile = uint8_t (__fastcall*)(void*, void*);
    return reinterpret_cast<FnHostile>(fn)(player, cand) != 0;
}

bool IsTargetRagdollActive(void* target) {
    // Verified in gamedll 0x002CC6FD..0x002CC748 + engine 0x00334450 / 0x00308950 / 0x003C32D0:
    //   target+0x18 -> PhysicsBind() (CPhysicsBind voff==0) -> vcall[+0xD8]() (IPhysicsRagdollConfig*)
    //   -> GetPhysicsRagdoll() (CODEPhysicsRagdoll IPhysicsRagdoll subobj voff==0x700) -> vcall[+0x2A8](false)
    if (!IsLiveGameControlActor(target) || !g_fnCtrlPhysicsBind || !g_fnGetPhysicsRagdoll) return false;
    void* pb = g_fnCtrlPhysicsBind(reinterpret_cast<uint8_t*>(target) + 0x18);
    if (!HasConcreteEngineRtti(pb, 0x10, ".?AVCPhysicsBind@@", 0x0u, g_vtblCPhysicsBind)) return false;
    void* fnRagCfg = nullptr;
    if (!ReadValidEngineOrGameVfn(pb, 0x10, 0xD8, fnRagCfg)) return false;
    using FnGetRagCfg = void* (__fastcall*)(void*);
    void* ragCfg = reinterpret_cast<FnGetRagCfg>(fnRagCfg)(pb);
    if (!IsReadablePtr(ragCfg, 0x30)) return false;
    void* rag = g_fnGetPhysicsRagdoll(ragCfg);
    if (!HasConcreteEngineRtti(rag, 0xD8, ".?AVCODEPhysicsRagdoll@@", 0x700u, g_vtblPhysicsRagdoll)) return false;
    void* fnRagAct = nullptr;
    if (!ReadValidEngineOrGameVfn(rag, 0xD8, 0x2A8, fnRagAct)) return false;
    using FnRagActive = bool (__fastcall*)(void*, bool);
    return reinterpret_cast<FnRagActive>(fnRagAct)(rag, false);
}

void* GetActorPhysicsWalk(void* actor) {
    if (!IsReadablePtr(actor, 0x28) || !g_fnCtrlPhysicsBind) return nullptr;
    void* ctrl = reinterpret_cast<uint8_t*>(actor) + 0x18;
    if (!IsInEngineOrGameImage(*reinterpret_cast<const void* const*>(actor)) ||
        !IsInEngineOrGameImage(*reinterpret_cast<const void* const*>(ctrl))) {
        return nullptr;
    }
    void* pb = g_fnCtrlPhysicsBind(ctrl);
    if (!HasConcreteEngineRtti(pb, 0x10, ".?AVCPhysicsBind@@", 0x0u, g_vtblCPhysicsBind)) return nullptr;
    void* fnGetWalk = nullptr;
    if (!ReadValidEngineOrGameVfn(pb, 0x10, 0xB0, fnGetWalk)) return nullptr;
    using FnGetWalk = void* (__fastcall*)(void*);
    void* pw = reinterpret_cast<FnGetWalk>(fnGetWalk)(pb);
    return HasConcreteEngineRtti(pw, 0x3E0, ".?AVCODEPhysicsWalkFly@@", 0x700u, g_vtblPhysicsWalkFly)
        ? pw
        : nullptr;
}

uint16_t GetActorPhysicsFlags(void* actor) {
    void* pw = GetActorPhysicsWalk(actor);
    void* fn = nullptr;
    if (pw && ReadValidEngineOrGameVfn(pw, 0x3E0, 0x3D8, fn)) {
        using FnGetFlags = uint16_t (__fastcall*)(void*);
        return reinterpret_cast<FnGetFlags>(fn)(pw);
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
    void* fn = nullptr;
    if (pw && ReadValidEngineOrGameVfn(pw, 0x3E0, 0x468, fn)) {
        using FnIsInAir = bool (__fastcall*)(void*);
        return !reinterpret_cast<FnIsInAir>(fn)(pw);
    }
    return true;
}

void ApplyActorImpulse(void* actor, const Vec3& vel) {
    void* pw = GetActorPhysicsWalk(actor);
    void* fn = nullptr;
    if (pw && ReadValidEngineOrGameVfn(pw, 0x3E0, 0x418, fn)) {
        using FnImp = void (__fastcall*)(void*, const Vec3*);
        reinterpret_cast<FnImp>(fn)(pw, &vel);
    }
}

bool HasLineOfSight(void* player, const Vec3& from, const Vec3& to) {
    if (!IsReadablePtr(player, 0x38) || !g_fnRaytest) return true;
    void* gsObj = reinterpret_cast<uint8_t*>(player) + 0x28;
    void* ignoreCtrl = reinterpret_cast<uint8_t*>(player) + 0x18;
    // Exclude bit 0x02 (dynamic CControlObject/CModelObject tree at CLevel::Raytest 0x1802AD79F):
    // bit 0x02 tests attached 1P models (fppModel/wpnModel/scabbard != ignoreCtrl) via CModelObject::Raytest
    // -> GetWorldBBox (0x180135FA8) -> UpdateBoneWorldMtx (0x1804862F0), which clears player skeleton
    // dirtyFlags & 0x02 prematurely and triggers 16ms CameraFPPDI vertical eye-height jitter!
    // flags=0x35 preserves terrain (0x01) + static map geometry (0x04) + 0x10 + 0x20 with zero 0x1804862F0 calls.
    bool blocked = g_fnRaytest(gsObj, 0x35, &from, &to, 0, ignoreCtrl, 0, 0x100, 0);
    return !blocked;
}

bool QueryActiveCamera(Mtx44& outVP, Vec3& outPos, Vec3& outFwd, Vec3& outRight) {
    if (!g_gameBase || !g_fnGetCombinedMtx) return false;
    void* gGame = *reinterpret_cast<void**>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_GAMEDI.get());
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

bool IsSteadyYamatoGuard();

Vec3 ComputeCameraTsubaAnchor(const Mtx44& vp, const Vec3& camPos, const Vec3& camFwd,
                              const Vec3& camRight, float targetNdcX, float targetNdcY, float depth) {
    Vec3 camUp = VNorm(VCross(camRight, camFwd), {0.0f, 1.0f, 0.0f});
    Vec3 probeU = VAdd(VAdd(camPos, VMul(camFwd, 4.0f)), camUp);
    Vec3 probeF = VAdd(camPos, VMul(camFwd, 4.0f));
    float cyU = vp.m[1][0] * probeU.x + vp.m[1][1] * probeU.y + vp.m[1][2] * probeU.z + vp.m[1][3];
    float cyF = vp.m[1][0] * probeF.x + vp.m[1][1] * probeF.y + vp.m[1][2] * probeF.z + vp.m[1][3];
    if ((cyU - cyF) < 0.0f) {
        camUp = VMul(camUp, -1.0f);
    }
    Vec3 base   = VAdd(camPos, VMul(camFwd, depth));
    float bx    = vp.m[0][0] * base.x + vp.m[0][1] * base.y + vp.m[0][2] * base.z + vp.m[0][3];
    float by    = vp.m[1][0] * base.x + vp.m[1][1] * base.y + vp.m[1][2] * base.z + vp.m[1][3];
    float dClipX = vp.m[0][0] * camRight.x + vp.m[0][1] * camRight.y + vp.m[0][2] * camRight.z;
    float dClipY = vp.m[1][0] * camUp.x    + vp.m[1][1] * camUp.y    + vp.m[1][2] * camUp.z;
    float bw    = vp.m[3][0] * base.x + vp.m[3][1] * base.y + vp.m[3][2] * base.z + vp.m[3][3];
    float rx    = (std::fabs(dClipX) > 1e-4f) ? ((targetNdcX * bw - bx) / dClipX) : 0.0f;
    float uy    = (std::fabs(dClipY) > 1e-4f) ? ((targetNdcY * bw - by) / dClipY) : 0.0f;
    return VAdd(base, VAdd(VMul(camRight, rx), VMul(camUp, uy)));
}

inline void MulMtx34(const float a[3][4], const float b[3][4], float out[3][4]) {
    for (int r = 0; r < 3; ++r) {
        out[r][0] = a[r][0] * b[0][0] + a[r][1] * b[1][0] + a[r][2] * b[2][0];
        out[r][1] = a[r][0] * b[0][1] + a[r][1] * b[1][1] + a[r][2] * b[2][1];
        out[r][2] = a[r][0] * b[0][2] + a[r][1] * b[1][2] + a[r][2] * b[2][2];
        out[r][3] = a[r][0] * b[0][3] + a[r][1] * b[1][3] + a[r][2] * b[2][3] + a[r][3];
    }
}

inline Vec3 TransformMtx34(const float m[3][4], const Vec3& p) {
    return {
        m[0][0] * p.x + m[0][1] * p.y + m[0][2] * p.z + m[0][3],
        m[1][0] * p.x + m[1][1] * p.y + m[1][2] * p.z + m[1][3],
        m[2][0] * p.x + m[2][1] * p.y + m[2][2] * p.z + m[2][3],
    };
}

// Pure read-only bone world matrix reader supporting cross-object BoneEntry parent chains
// (zero writes to engine dirtyFlags/worldMats; strictly avoids engine local-to-world helpers).
bool TryReadBoneWorldMtxReadOnly(void* modelObj, int elemId, float outM[3][4]) {
    if (!IsReadablePtr(modelObj, 0x10) || elemId < 0) return false;
    const uint8_t* cModel = *reinterpret_cast<const uint8_t* const*>(
        reinterpret_cast<const uint8_t*>(modelObj) + 0x08);
    if (!IsReadablePtr(cModel, 0x3A0)) return false;

    const uint8_t* stateObj = *reinterpret_cast<const uint8_t* const*>(cModel + 0x398);
    if (!IsReadablePtr(stateObj, 0x2C)) return false;

    const uint16_t numBones = *reinterpret_cast<const uint16_t*>(stateObj + 0x28);
    if (elemId >= static_cast<int>(numBones)) return false;

    const uint8_t* tbl = *reinterpret_cast<const uint8_t* const*>(stateObj + 0x20);
    if (!IsReadablePtr(tbl, 0x48)) return false;

    const uint8_t* entries = *reinterpret_cast<const uint8_t* const*>(tbl + 0x38);
    if (!IsReadablePtr(entries, static_cast<size_t>(numBones) * 48)) return false;

    struct ChainStep {
        const uint8_t* entry;
        const uint8_t* tbl;
        uint32_t       bIdx;
    };
    ChainStep stack[32]{};
    ChainStep cleanStep{};
    bool hitCleanAncestor = false;
    int depth = 0;

    const uint8_t* curEntry = entries + static_cast<size_t>(elemId) * 48;
    while (depth < 32 && curEntry != nullptr) {
        if (!IsReadablePtr(curEntry, 0x30)) return false;
        const uint8_t* curTbl = *reinterpret_cast<const uint8_t* const*>(curEntry + 0x20);
        if (!IsReadablePtr(curTbl, 0x48)) return false;

        const uint32_t bIdx = *reinterpret_cast<const uint32_t*>(curEntry + 0x28) & 0xFFFU;
        const float*   localMats  = *reinterpret_cast<const float* const*>(curTbl + 0x20);
        const float*   worldMats  = *reinterpret_cast<const float* const*>(curTbl + 0x30);
        const uint8_t* dirtyFlags = *reinterpret_cast<const uint8_t* const*>(curTbl + 0x40);

        if (!IsReadablePtr(dirtyFlags + bIdx, 1) ||
            !IsReadablePtr(localMats + static_cast<size_t>(bIdx) * 12, 48) ||
            !IsReadablePtr(worldMats + static_cast<size_t>(bIdx) * 12, 48)) {
            return false;
        }
        if ((dirtyFlags[bIdx] & 0x02U) == 0) {
            cleanStep = {curEntry, curTbl, bIdx};
            hitCleanAncestor = true;
            break;
        }
        stack[depth++] = {curEntry, curTbl, bIdx};
        const uint8_t* parent = *reinterpret_cast<const uint8_t* const*>(curEntry + 0x00);
        if (parent == curEntry) return false;
        curEntry = parent;
    }
    if (!hitCleanAncestor && depth == 32) return false;

    float acc[3][4]{};
    if (depth == 0) {
        const float* worldMats = *reinterpret_cast<const float* const*>(cleanStep.tbl + 0x30);
        std::memcpy(acc, worldMats + static_cast<size_t>(cleanStep.bIdx) * 12, sizeof(acc));
    } else {
        int startIdx = depth - 1;
        if (hitCleanAncestor) {
            const float* worldMats = *reinterpret_cast<const float* const*>(cleanStep.tbl + 0x30);
            std::memcpy(acc, worldMats + static_cast<size_t>(cleanStep.bIdx) * 12, sizeof(acc));
        } else {
            const float* localMats = *reinterpret_cast<const float* const*>(stack[startIdx].tbl + 0x20);
            std::memcpy(acc, localMats + static_cast<size_t>(stack[startIdx].bIdx) * 12, sizeof(acc));
            --startIdx;
        }
        for (int k = startIdx; k >= 0; --k) {
            const float* localMats = *reinterpret_cast<const float* const*>(stack[k].tbl + 0x20);
            float localM[3][4]{};
            std::memcpy(localM, localMats + static_cast<size_t>(stack[k].bIdx) * 12, sizeof(localM));
            float nextM[3][4]{};
            MulMtx34(acc, localM, nextM);
            std::memcpy(acc, nextM, sizeof(acc));
        }
    }

    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
            if (!std::isfinite(acc[r][c])) return false;
            outM[r][c] = acc[r][c];
        }
    }
    return true;
}

void*       g_cachedWpnProbeModel   = nullptr;
void*       g_cachedFppModel        = nullptr;
int         g_cachedFppHandElemId   = -1;
const char* g_cachedFppHandBoneName = "none";
bool        g_loggedFppProbe        = false;

bool ResolveYamatoWeaponModel(void* player, void*& outWpnModel, int& outBodyId,
                              int& outEnd1Id, bool& outHidden) {
    outWpnModel = nullptr;
    outBodyId   = -1;
    outEnd1Id   = -1;
    outHidden   = false;
    if (!IsReadablePtr(player, 0x340) || !g_fnModelGetElemID) return false;

    void* animOwner = reinterpret_cast<uint8_t*>(player) + 0x330;
    void* fnOwner = nullptr;
    if (!ReadValidEngineOrGameVfn(animOwner, 0x10, 0x08, fnOwner)) return false;
    using FnGetPlayerAnim = void* (__fastcall*)(void*);
    void* playerAnim = reinterpret_cast<FnGetPlayerAnim>(fnOwner)(animOwner);
    if (!IsReadablePtr(playerAnim, 0x1038)) return false;

    auto findElem2 = [](void* mdl, const char* a, const char* b) -> int {
        int id = g_fnModelGetElemID(mdl, a);
        return (id >= 0) ? id : g_fnModelGetElemID(mdl, b);
    };

    void* slots[2] = {
        *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(playerAnim) + 0x1020),
        *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(playerAnim) + 0x1028),
    };
    void* foundWpn  = nullptr;
    int   foundEnd1 = -1;
    int   foundBody = -1;
    for (void* cand : slots) {
        if (!IsReadablePtr(cand, 0x18) || !IsInEngineOrGameImage(*reinterpret_cast<const void* const*>(cand))) continue;
        int e1 = findElem2(cand, "dtrailend1", "DTrailEnd1");
        if (e1 >= 0) {
            foundWpn  = cand;
            foundEnd1 = e1;
            foundBody = findElem2(cand, "body", "Body");
            break;
        }
    }
    if (!foundWpn) return false;

    bool hidden = (foundBody >= 0 && g_fnModelIsHidden)
        ? g_fnModelIsHidden(foundWpn, foundBody)
        : (g_fnModelIsHidden ? g_fnModelIsHidden(foundWpn, foundEnd1) : false);

    if (foundWpn != g_cachedWpnProbeModel) {
        g_cachedWpnProbeModel = foundWpn;
        float mtx[3][4]{};
        Vec3 worldEnd{};
        float logScale = 1.0f;
        if (TryReadBoneWorldMtxReadOnly(foundWpn, foundEnd1, mtx)) {
            worldEnd = {mtx[0][3], mtx[1][3], mtx[2][3]};
            Vec3 rawY{mtx[0][1], mtx[1][1], mtx[2][1]};
            float s = VLen(rawY);
            if (std::isfinite(s) && s > 1e-4f) logScale = std::max(0.25f, std::min(2.5f, s));
        }
        YAMATO_TRACE("WpnModelProbe: player=%p playerAnim=%p wpnModel=%p bodyId=%d end1Id=%d hidden=%d scale=%.3f worldEnd=(%.2f,%.2f,%.2f)",
               player, playerAnim, foundWpn, foundBody, foundEnd1,
               hidden ? 1 : 0, logScale, worldEnd.x, worldEnd.y, worldEnd.z);
    }

    outWpnModel = foundWpn;
    outBodyId   = foundBody;
    outEnd1Id   = foundEnd1;
    outHidden   = hidden;
    return true;
}

bool ResolveFppHandHolderModel(void* player, void*& outModel, int& outElemId, bool& outHidden) {
    outModel  = nullptr;
    outElemId = -1;
    outHidden = false;
    if (!IsReadablePtr(player, 0x340) || !g_fnModelGetElemID) return false;

    // Verified in gamedll 0x180dc93d8..0x180dc9433:
    //   player + 0x330 is an EMBEDDED subobject (lea), whose vtbl[1] returns playerAnim;
    //   playerAnim + 0x40 is an EMBEDDED subobject (lea), whose vtbl[2] returns 1P IModelObject* fppModel!
    void* animOwner = reinterpret_cast<uint8_t*>(player) + 0x330;
    void* fnOwner = nullptr;
    if (!ReadValidEngineOrGameVfn(animOwner, 0x10, 0x08, fnOwner)) return false;
    using FnGetPlayerAnim = void* (__fastcall*)(void*);
    void* playerAnim = reinterpret_cast<FnGetPlayerAnim>(fnOwner)(animOwner);
    if (!IsReadablePtr(playerAnim, 0x48)) return false;

    void* fppBind = reinterpret_cast<uint8_t*>(playerAnim) + 0x40;
    void* fnBind = nullptr;
    if (!ReadValidEngineOrGameVfn(fppBind, 0x10, 0x10, fnBind)) return false;
    using FnGetFppModel = void* (__fastcall*)(void*);
    void* fppModel = reinterpret_cast<FnGetFppModel>(fnBind)(fppBind);
    if (!IsReadablePtr(fppModel, 0x18) || !IsInEngineOrGameImage(*reinterpret_cast<const void* const*>(fppModel))) {
        return false;
    }

    static const char* const kBoneCands[] = {
        "r_handholder", "R_HandHolder", "Bip01 R Hand", "r_hand", "weapon_r"
    };

    if (fppModel != g_cachedFppModel || g_cachedFppHandElemId < 0) {
        g_cachedFppModel        = fppModel;
        g_cachedFppHandElemId   = -1;
        g_cachedFppHandBoneName = "none";
        for (const char* bname : kBoneCands) {
            int id = g_fnModelGetElemID(fppModel, bname);
            if (id >= 0) {
                g_cachedFppHandElemId   = id;
                g_cachedFppHandBoneName = bname;
                break;
            }
        }
        g_loggedFppProbe = false;
    }

    bool hidden = (g_cachedFppHandElemId >= 0 && g_fnModelIsHidden)
        ? g_fnModelIsHidden(fppModel, g_cachedFppHandElemId)
        : false;
    if (!g_loggedFppProbe && g_cachedFppHandElemId >= 0) {
        g_loggedFppProbe = true;
        const Vec3 localTsuba = {0.0f, 0.152f, 0.022f};
        float mtx[3][4]{};
        Vec3 worldPos{};
        if (TryReadBoneWorldMtxReadOnly(fppModel, g_cachedFppHandElemId, mtx)) {
            worldPos = TransformMtx34(mtx, localTsuba);
        }
        YAMATO_TRACE("HiltModelProbe: player=%p animOwner=%p playerAnim=%p fppBind=%p fppModel=%p bone=%s elemId=%d hidden=%d world=(%.2f,%.2f,%.2f)",
               player, animOwner, playerAnim, fppBind, fppModel, g_cachedFppHandBoneName, g_cachedFppHandElemId,
               hidden ? 1 : 0, worldPos.x, worldPos.y, worldPos.z);
    }
    if (g_cachedFppHandElemId < 0) return false;

    outModel  = fppModel;
    outElemId = g_cachedFppHandElemId;
    outHidden = hidden;
    return true;
}

bool TryGetYamatoHiltWorldPos(void* player, const Mtx44& vp, const Vec3& camPos,
                               const Vec3& camFwd, const Vec3& camRight,
                               Vec3& outHiltWorld, Vec3* outNdc, bool trackedOnly) {
    if (outNdc) *outNdc = {0.0f, 0.0f, 0.0f};
    Vec3 worldPos{};
    bool gotWorld = false;

    void* wpnModel = nullptr;
    int   bodyId   = -1;
    int   end1Id   = -1;
    bool  wpnHidden = false;
    if (ResolveYamatoWeaponModel(player, wpnModel, bodyId, end1Id, wpnHidden)) {
        if (wpnHidden) return false;
        float mtx[3][4]{};
        if (TryReadBoneWorldMtxReadOnly(wpnModel, end1Id, mtx)) {
            worldPos = {mtx[0][3], mtx[1][3], mtx[2][3]};
            gotWorld = true;
        }
    }
    if (!gotWorld) {
        void* fppModel = nullptr;
        int   elemId   = -1;
        bool  hidden   = false;
        if (!ResolveFppHandHolderModel(player, fppModel, elemId, hidden) || hidden) return false;
        float mtx[3][4]{};
        if (!TryReadBoneWorldMtxReadOnly(fppModel, elemId, mtx)) return false;
        const Vec3 localTsuba = {0.0f, 0.152f, 0.022f};
        worldPos = TransformMtx34(mtx, localTsuba);
    }
    if (!std::isfinite(worldPos.x) || !std::isfinite(worldPos.y) || !std::isfinite(worldPos.z)) return false;

    auto projectNdc = [&](const Vec3& wp, float& ox, float& oy, float& ow) -> bool {
        float cx = vp.m[0][0] * wp.x + vp.m[0][1] * wp.y + vp.m[0][2] * wp.z + vp.m[0][3];
        float cy = vp.m[1][0] * wp.x + vp.m[1][1] * wp.y + vp.m[1][2] * wp.z + vp.m[1][3];
        float cw = vp.m[3][0] * wp.x + vp.m[3][1] * wp.y + vp.m[3][2] * wp.z + vp.m[3][3];
        ow = cw;
        if (!std::isfinite(cw) || cw <= 0.03f) { ox = 0.0f; oy = 0.0f; return false; }
        ox = cx / cw;
        oy = cy / cw;
        return std::isfinite(ox) && std::isfinite(oy);
    };

    float ndcX = 0.0f, ndcY = 0.0f, clipW = 0.0f;
    bool projOk = projectNdc(worldPos, ndcX, ndcY, clipW);

    // During calm ground lower-left iaido guard (m_fpp_dmc5_yamato_idle solved in true M_eff space,
    // red-line +26.8 deg diagonal: baseline dtrailend1 NDC = (-0.473, -0.522), clipW = 0.177),
    // reject pre-camera/TPP bone outliers while passing normal 1P lower-left projections unmodified.
    if (!trackedOnly && IsSteadyYamatoGuard()) {
        bool inSteadyBand = projOk && clipW >= 0.08f && clipW <= 0.85f &&
                            ndcX >= -0.85f && ndcX <= 0.05f && ndcY >= -0.90f && ndcY <= -0.12f;
        if (!inSteadyBand) {
            worldPos = ComputeCameraTsubaAnchor(vp, camPos, camFwd, camRight, -0.473f, -0.522f, 0.22f);
            projOk   = projectNdc(worldPos, ndcX, ndcY, clipW);
        }
    }

    if (!projOk || clipW <= 0.04f) {
        if (outNdc) *outNdc = {0.0f, 0.0f, clipW};
        return false;
    }
    if (outNdc) *outNdc = {ndcX, ndcY, clipW};
    if (std::fabs(ndcX) > 0.98f || std::fabs(ndcY) > 0.98f) return false;

    outHiltWorld = worldPos;
    return true;
}

void* GetSpatialMgr() {
    if (!g_gameBase) return nullptr;
    void* gGame = *reinterpret_cast<void**>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_GAMEDI.get());
    if (!IsReadablePtr(gGame, 0x548)) return nullptr;
    void* sess = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(gGame) + 0x540);
    void* fnWorld = nullptr;
    if (!ReadValidEngineOrGameVfn(sess, 0x10, 0x7A0, fnWorld)) return nullptr;
    using FnWorld = void* (__fastcall*)(void*);
    void* world = reinterpret_cast<FnWorld>(fnWorld)(sess);
    if (!IsReadablePtr(world, 0x9F8)) return nullptr;
    void* sm = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(world) + 0x9F0);
    return IsValidPtr(sm) ? sm : nullptr;
}

// Zero-UAF authoritative lookup against AIManager's registered CAI* vectors
// (gamedll AIManager::RegisterAI 0x1B30C0 / UnregisterAI 0x1B3670: +0x178 master, +0x1A8/+0x190 active).
// Never dereferences actorId's memory unless AIManager confirms it is still currently registered!
void* ResolveLiveRegisteredHumanAi(uintptr_t actorId, uintptr_t expectedHealthMod) {
    if (actorId < 0x10000ULL || actorId >= 0x00007FFFFFFFFFFFULL) return nullptr;
    void* aiMgr = GetSpatialMgr();
    if (!IsReadablePtr(aiMgr, 0x1C0)) return nullptr;

    auto inAiVec = [&](size_t dataOff, size_t cntOff) -> bool {
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(
            reinterpret_cast<const uint8_t*>(aiMgr) + cntOff);
        if (cnt == 0 || cnt > 4096) return false;
        const uintptr_t* arr = *reinterpret_cast<const uintptr_t* const*>(
            reinterpret_cast<const uint8_t*>(aiMgr) + dataOff);
        if (!IsReadablePtr(arr, static_cast<size_t>(cnt) * sizeof(uintptr_t))) return false;
        for (uint32_t i = 0; i < cnt; ++i) {
            if (arr[i] == actorId) return true;
        }
        return false;
    };

    if (!inAiVec(0x178, 0x180) && !inAiVec(0x1A8, 0x1B0) && !inAiVec(0x190, 0x198)) {
        return nullptr;
    }

    void* e = reinterpret_cast<void*>(actorId);
    if (!IsReadablePtr(e, 0x15E0) || !IsLiveGameControlActor(e)) return nullptr;
    if (*reinterpret_cast<const uint8_t*>(actorId + 0xBF9) == 0) return nullptr;

    const uintptr_t hm = *reinterpret_cast<const uintptr_t*>(actorId + 0xCE8);
    if (!IsReadablePtr(reinterpret_cast<const void*>(hm), 0x80)) return nullptr;
    if (*reinterpret_cast<const uintptr_t*>(hm + 0x40) != actorId) return nullptr;
    if (expectedHealthMod != 0 && hm != expectedHealthMod) return nullptr;
    return e;
}

// =========================================================================
// JCE safe re-resolution helpers (zero-UAF by construction)
// =========================================================================
// AIManager only keeps a limited number of HumanAI actors "registered" (the 28-AI active
// pool). When the bridge horde is bigger than that pool the engine temporarily UNREGISTERS
// the surplus actors: the CAI object itself is NOT destroyed, it is only removed from
// AIManager's registered-AI vectors (+0x178 master / +0x1A8 / +0x190 active). A zombie that
// was already captured by the JCE can therefore be alive, frozen and perfectly hittable while
// ResolveLiveRegisteredHumanAi() refuses to hand the pointer out — which used to make the
// Phase 5 settlement silently skip it (captured=38 but only targets=32 were hit).
//
// The helpers below re-acquire such an actor WITHOUT ever dereferencing an unverified pointer:
//   * every field access is guarded by IsReadablePtr() (SEH-backed IsBadReadPtr),
//   * IsLiveGameControlActor() proves the three vtable pointers still live inside the
//     engine/game image (a recycled heap chunk cannot keep them),
//   * the HealthModule self back-pointer (actor+0xCE8 -> hm, hm+0x40 -> actor) proves that
//     the actor and its HealthModule still belong together, and that the object was not
//     recycled for something else in the meantime.
// Only when ALL of those hold is the actor touched.

// Identity-only proof that `actorId` still refers to the very same HumanAI object that was
// captured (no aliveness requirement — used to detect "dead but still identifiable" actors).
void* ResolveJceCapturedEnemyIdentity(uintptr_t actorId, uintptr_t expectedHealthMod) {
    if (actorId < 0x10000ULL || actorId >= 0x00007FFFFFFFFFFFULL) return nullptr;
    if (expectedHealthMod == 0) return nullptr;

    void* e = reinterpret_cast<void*>(actorId);
    // 0x15E0 covers +0xBF9 (alive flag), +0xCE8 (HealthModule*) and +0x15DD (m_IsVIP).
    if (!IsReadablePtr(e, 0x15E0)) return nullptr;
    if (!IsLiveGameControlActor(e)) return nullptr;
    if (*reinterpret_cast<const uint8_t*>(actorId + 0xBF9) == 0) return nullptr;

    const uintptr_t hm = *reinterpret_cast<const uintptr_t*>(actorId + 0xCE8);
    if (!IsReadablePtr(reinterpret_cast<const void*>(hm), 0x80)) return nullptr;
    if (*reinterpret_cast<const uintptr_t*>(hm + 0x40) != actorId) return nullptr;
    if (hm != expectedHealthMod) return nullptr;
    return e;
}

// Identity + alive + positive HP: the gate used right before a JCE damage settlement.
void* ResolveJceCapturedEnemyFallback(uintptr_t actorId, uintptr_t expectedHealthMod) {
    void* e = ResolveJceCapturedEnemyIdentity(actorId, expectedHealthMod);
    if (!e) return nullptr;
    if (IsEnemyDead(e)) return nullptr;
    float hp = 0.0f, maxHp = 0.0f;
    if (!ReadEnemyHealth(e, hp, maxHp)) return nullptr;
    if (hp <= 0.0f) return nullptr;
    return e;
}

void FreeTtlVec(TtlPtrVec& v) {
    if (!v.data || !g_gameBase) return;
    auto fnFree = *reinterpret_cast<void(__cdecl**)(void*)>(g_gameBase + YamatoProfile::RVA_GAME_IAT_FREE.get());
    if (IsValidPtr(reinterpret_cast<void*>(fnFree))) {
        fnFree(v.data);
    }
    v.data = nullptr;
    v.count = 0;
}

uint32_t SpawnWorldFX(const char* fxShortName, const Vec3& pos, const Vec3& dir) {
    if (!g_gameBase || !g_fnGetFXManager || !fxShortName) return 0;
    void* player = GetLocalPlayer();
    void* engRes = *reinterpret_cast<void**>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_ENGRES.get());
    if (!IsReadablePtr(player, 0x50) || !IsReadablePtr(engRes, 0x10)) return 0;
    // player + 0x28 is IGSObject* -> IGSObject::GetFXManager returns ILevelInternal + 0xB0 (IFXManager*)
    void* gsObj = reinterpret_cast<uint8_t*>(player) + 0x28;
    void* fxMgr = g_fnGetFXManager(gsObj);
    if (!IsReadablePtr(fxMgr, 0x10)) return 0;

    void* rawAcq = nullptr;
    void* rawRel = nullptr;
    if (!ReadValidEngineOrGameVfn(engRes, 0x10, 0xEF0, rawAcq) ||
        !ReadValidEngineOrGameVfn(engRes, 0x10, 0xF10, rawRel)) {
        return 0;
    }
    using FnAcquire = void* (__fastcall*)(void*, const TtlString*);
    using FnRelease = void  (__fastcall*)(void*, void**);
    auto fnAcq = reinterpret_cast<FnAcquire>(rawAcq);
    auto fnRel = reinterpret_cast<FnRelease>(rawRel);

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

    void* rawCreate = nullptr;
    if (!ReadValidEngineOrGameVfn(fxMgr, 0x10, 0x148, rawCreate)) {
        fnRel(engRes, &fxDef);
        return 0;
    }
    using FnCreateSeqDir = uint32_t (__fastcall*)(void*, void*, const Vec3*, const Vec3*, void*, int32_t);
    auto fnCreate = reinterpret_cast<FnCreateSeqDir>(rawCreate);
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
    int32_t capRunes = YamatoProgression::GetCurrentDtMaxRunes();
    g_cfg.dtMaxRunes = capRunes;
    float maxR = static_cast<float>(capRunes);
    g_state.dtCurrentRunes = std::min(maxR, g_state.dtCurrentRunes + gain);
    if (isNotoClick) {
        g_state.dtFlashTimer      = 0.45f;
        g_state.jcClickFlashAlpha = 1.0f;
    }
}

bool TrySpendDevilTrigger(float costRunes) {
    if (g_state.dtCurrentRunes + 1e-4f < costRunes) {
        SetStatusToast(UiText(u8"需要 1 格魔人槽，完整收刀后恢复", "NEED 1 DT RUNE (COMPLETE SHEATH CLICK TO RESTORE)"), 1400);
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

// ---------------------------------------------------------------------------
// Per-part armor redirect (Demolisher / armored family)
// ---------------------------------------------------------------------------
// Original gamedll bone->slot mapping table (gamedll+0x139DBB0): int[52].
// The ORIGINAL index order is  table[front * 26 + bone]  (NOT bone*2+front).
//   front : 0..1      (attack direction selector)
//   bone  : 0..25     (body bone index)
//   value : armor slot 0..12, or -1 when that bone carries no armor plate.
constexpr int      kArmorBoneTableStride      = 26;
constexpr int      kArmorSlotMin               = 0;
constexpr int      kArmorSlotMax               = 12;
// Bone indices of the three armor parts the Yamato can aim at.
constexpr int      kArmorBoneHead              = 8;   // head
constexpr int      kArmorBoneChest             = 4;   // chest
constexpr int      kArmorBoneAbdomen           = 2;   // abdomen
// ArmorHealthModule layout: +0x40 owner enemy, +0x120 total armor,
// +0x158 float[13] per-slot armor (slots 0..12).
constexpr size_t   kArmorModuleOwnerOff        = 0x40;
constexpr size_t   kArmorModuleTotalOff        = 0x120;
constexpr size_t   kArmorModuleSlotArrayOff    = 0x158;
constexpr size_t   kArmorModuleReadBytes       =
    kArmorModuleSlotArrayOff + (kArmorSlotMax + 1) * sizeof(float);   // 0x18C

// One synchronous Yamato hit owns one exact target. The binding is thread-local
// and strictly scoped: it lives for exactly one damage event.
enum class ArmorHitKind : uint8_t { CustomCut, NativeMelee };
enum class ArmorBindMode : uint8_t {
    Publish,   // arm the binding (only when no binding is live yet)
    Inherit,   // keep the live binding untouched (re-entrant call inside the same cut)
    Suspend,   // drop the live binding (nested NON-Yamato damage event on the same target)
};
struct ArmorHitBinding {
    void*        enemy = nullptr;   // nullptr => no binding is live
    ArmorHitKind kind = ArmorHitKind::CustomCut;
    bool         hasHitPoint = false;
    Vec3         hitPoint = {};
};
thread_local ArmorHitBinding g_armorHit;

class ScopedArmorHitBinding {
public:
    ScopedArmorHitBinding(ArmorBindMode mode, void* enemy, ArmorHitKind kind,
                          bool hasHitPoint, const Vec3& hitPoint)
        : prev_(g_armorHit) {
        if (mode == ArmorBindMode::Inherit) {
            return;                                     // outer binding stays live
        }
        if (mode == ArmorBindMode::Suspend) {
            g_armorHit = ArmorHitBinding{};              // nested non-Yamato hit: no redirect
            return;
        }
        // Publish: never overwrite a live binding, so a re-entrant event can not hijack it.
        if (prev_.enemy != nullptr || !IsReadablePtr(enemy, 0x20)) return;
        g_armorHit.enemy = enemy;
        g_armorHit.kind = kind;
        g_armorHit.hasHitPoint = hasHitPoint;
        g_armorHit.hitPoint = hitPoint;
    }
    ~ScopedArmorHitBinding() { g_armorHit = prev_; }
private:
    ArmorHitBinding prev_;
};

// =========================================================================
// Progression Engine Probes (Survivor Level, Legend Cancellation, Enemy AI,
// Kill Attribution <= 0.25s, Cutscene/Freeze Gate — Verified DL1 Steam 1.55)
// =========================================================================
void* ResolvePlayerProgress(void* player) {
    if (!g_gameBase || !IsReadablePtr(player, 0x0E60)) return nullptr;
    auto* p = reinterpret_cast<uint8_t*>(player);
    bool useGlobal = false;
    if (*(p + 0x50) != 0) {
        void* fnSpec = nullptr;
        if (ReadValidEngineOrGameVfn(player, 0x0E60, 0x9C8, fnSpec)) {
            using FnIsSpecial = bool(__fastcall*)(void*);
            bool isSpecial = reinterpret_cast<FnIsSpecial>(fnSpec)(player);
            useGlobal = !isSpecial;
        }
    }
    void* prog = useGlobal
        ? *reinterpret_cast<void**>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_LOCAL_PROG.get())
        : *reinterpret_cast<void**>(p + 0x0E58);
    return IsReadablePtr(prog, 0xD8) ? prog : nullptr;
}

int32_t ReadSurvivorLevelSafe(void* player, uint16_t* outRaw = nullptr) {
    void* prog = ResolvePlayerProgress(player);
    if (!prog) return 1;
    void* expTable = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(prog) + 0x40);
    if (!IsReadablePtr(expTable, 0xC0)) return 1;
    uint16_t raw = *reinterpret_cast<const uint16_t*>(reinterpret_cast<const uint8_t*>(expTable) + 0x74);
    if (outRaw) *outRaw = raw;
    if (raw < 1 || raw > 250) return 1;
    return (raw > 25) ? 25 : static_cast<int32_t>(raw);
}

// Pure read-only fallback (zero vcalls) safe for DX11 Present thread while single-player is paused
int32_t ReadSurvivorLevelPureReadOnly(int32_t fallbackLv) {
    if (!g_gameBase) return fallbackLv;
    void* prog = *reinterpret_cast<void**>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_LOCAL_PROG.get());
    if (!IsReadablePtr(prog, 0x48)) return fallbackLv;
    void* expTable = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(prog) + 0x40);
    if (!IsReadablePtr(expTable, 0x78)) return fallbackLv;
    uint16_t raw = *reinterpret_cast<const uint16_t*>(reinterpret_cast<const uint8_t*>(expTable) + 0x74);
    if (raw < 1 || raw > 250) return fallbackLv;
    return (raw > 25) ? 25 : static_cast<int32_t>(raw);
}

float ReadPlayerVarFloat(void* player, uint32_t statId, float fallback = 0.0f) {
    if (statId >= 0x269) return fallback;
    void* prog = ResolvePlayerProgress(player);
    if (!prog) return fallback;
    void* pVars = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(prog) + 0xD0);
    if (!IsReadablePtr(pVars, 0x10)) return fallback;
    void** arr = *reinterpret_cast<void***>(pVars);
    if (!IsReadablePtr(arr, (statId + 1) * sizeof(void*))) return fallback;
    void* entry = arr[statId];
    if (!IsReadablePtr(entry, 0x10)) return fallback;
    float v = *reinterpret_cast<const float*>(reinterpret_cast<const uint8_t*>(entry) + 0x08);
    return std::isfinite(v) ? v : fallback;
}

// Mirrors gamedll+0x006FD53A..0x006FD598: dynamically branches on desc->GetItemType()
// (DMC5_Yamato uses ItemType_TwoHandedCloseStick = 0x10 -> LegendSkillTwoHandedDamageMul 0x84!)
float GetWeaponLegendDisplayMul(void* player, void* desc) {
    if (!IsValidPtr(player)) return 1.0f;
    void* fnType = nullptr;
    if (!ReadValidEngineOrGameVfn(desc, 0x10, 0x1C0, fnType)) return 1.0f;
    using FnGetItemType = int(__fastcall*)(void*);
    int itemType = reinterpret_cast<FnGetItemType>(fnType)(desc);

    uint32_t statId = 0;
    if (itemType == 0x0C || itemType == 0x0D) {
        statId = 0x083; // LegendSkillOneHandedDamageMul (Knife / Stick)
    } else if (itemType == 0x0F || itemType == 0x10 || itemType == 0x11) {
        statId = 0x084; // LegendSkillTwoHandedDamageMul (DMC5_Yamato = 0x10)
    } else {
        return 1.0f;
    }
    float bonus = ReadPlayerVarFloat(player, statId, 0.0f);
    return std::max(1.0f, std::min(10.0f, 1.0f + bonus));
}

bool ContainsICase(const char* hay, const char* needle) {
    if (!hay || !needle || !hay[0] || !needle[0]) return false;
    size_t nLen = std::strlen(needle);
    for (const char* p = hay; *p; ++p) {
        size_t i = 0;
        while (i < nLen && p[i] &&
               std::tolower(static_cast<unsigned char>(p[i])) ==
               std::tolower(static_cast<unsigned char>(needle[i]))) {
            ++i;
        }
        if (i == nLen) return true;
    }
    return false;
}

bool StartsWithICase(const char* hay, const char* prefix) {
    if (!hay || !prefix || !hay[0] || !prefix[0]) return false;
    while (*prefix) {
        if (!*hay) return false;
        if (std::tolower(static_cast<unsigned char>(*hay)) !=
            std::tolower(static_cast<unsigned char>(*prefix))) {
            return false;
        }
        ++hay;
        ++prefix;
    }
    return true;
}

const char* SafeReadTtlStringAt(void* baseObj, size_t offset, uint32_t* outLen = nullptr) {
    if (outLen) *outLen = 0;
    if (!IsReadablePtr(baseObj, offset + 0x10)) return "";
    const auto* s = reinterpret_cast<const TtlString*>(reinterpret_cast<const uint8_t*>(baseObj) + offset);
    if (!IsValidPtr(s->ptr) || s->len == 0 || s->len > 256 || s->cap < s->len || s->cap > 4096) return "";
    if (!IsReadablePtr(s->ptr, s->len + 1)) return "";
    if (outLen) *outLen = s->len;
    return s->ptr;
}

const char* SafeReadMeshName(void* enemy) {
    if (!IsReadablePtr(enemy, 0x28)) return "";
    uintptr_t inner = *reinterpret_cast<const uintptr_t*>(reinterpret_cast<const uint8_t*>(enemy) + 0x20);
    if (!IsReadablePtr(reinterpret_cast<const void*>(inner), 0x3D8)) return "";
    const char* name = *reinterpret_cast<const char* const*>(inner + 0x3D0);
    return (IsValidPtr(name) && IsReadablePtr(name, 2)) ? name : "";
}

int32_t SafeReadEAIHudType(void* enemy) {
    if (!IsReadablePtr(enemy, 0xD68)) return 0;
    void* aiData = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(enemy) + 0xD60);
    if (!IsReadablePtr(aiData, 0x340)) return 0;
    int32_t t = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(aiData) + 0x33C);
    return (t >= 0 && t <= 32) ? t : 0;
}

// Verified gamedll_x64_rwdi.dll (Steam 1.55) AI::m_pLogicModule (+0x0D58) RTTI vtable RVAs:
// NOTE: enemy + 0x0D58 is AI::m_pLogicModule (non-null on ALL HumanAI zombies, Demolishers, and humans!).
// Distinguish real human enemies vs zombie/special logic families strictly by vtable RVA.

bool SafeHasAIModule(void* enemy, size_t cachedSlotOffset) {
    if (!IsReadablePtr(enemy, cachedSlotOffset + 8)) return false;
    void* mod = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(enemy) + cachedSlotOffset);
    return IsValidPtr(mod);
}

uint32_t SafeReadAIModuleVtblRva(void* enemy, size_t cachedSlotOffset) {
    if (!g_gameBase || !IsReadablePtr(enemy, cachedSlotOffset + 8)) return 0;
    void* mod = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(enemy) + cachedSlotOffset);
    if (!IsReadablePtr(mod, 8)) return 0;
    const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(mod);
    if (!IsInGameImage(reinterpret_cast<const void*>(vt))) return 0;
    return static_cast<uint32_t>(vt - g_gameBase);
}

uintptr_t SafeReadHealthModPtr(void* enemy) {
    if (!IsReadablePtr(enemy, 0xCF0)) return 0;
    return *reinterpret_cast<const uintptr_t*>(reinterpret_cast<const uint8_t*>(enemy) + 0xCE8);
}

// Demolisher (armored) family detection. Single source of truth for BOTH the orb
// attribution table and the per-part armor hook, so the two can never drift apart.
// Mirrors the family rules verified for gamedll_x64_rwdi.dll (Steam 1.55).
bool IsDemolisherFamilyEnemy(void* enemy, uint32_t logicRva, int32_t hudType,
                              const char* preset, const char* modPreset) {
    if (logicRva == YamatoProfile::RVA_VTBL_HUMAN_LOGIC_MOD.get()) return false; // real humans never carry armor
    if (logicRva == YamatoProfile::RVA_VTBL_ARMORED_LOGIC_MOD.get()) return true;
    if (hudType == 11) return true;
    if (StartsWithICase(preset, "armored")) return true;
    if (SafeHasAIModule(enemy, 0x0D90)) return true;
    if (!modPreset) return false;
    return std::strcmp(modPreset, "7") == 0 || std::strcmp(modPreset, "14") == 0;
}

bool IsDemolisherArmorTarget(void* enemy) {
    if (!IsReadablePtr(enemy, 0xD98)) return false;
    const uint32_t logicRva = SafeReadAIModuleVtblRva(enemy, 0x0D58);
    const int32_t  hudType  = SafeReadEAIHudType(enemy);
    const char*    preset   = SafeReadTtlStringAt(enemy, 0x0B18, nullptr);
    const char*    modPreset= SafeReadTtlStringAt(enemy, 0x0B28, nullptr);
    return IsDemolisherFamilyEnemy(enemy, logicRva, hudType, preset, modPreset);
}

using StyleMove = YamatoStyle::Move;
YamatoStyle::Meter g_style;
// Damage callbacks enqueue under g_killAttribLock. Only the game thread touches the meter.
std::vector<YamatoStyle::Cast> g_pendingStyleKills;
float g_styleLastHp = -1.0f;

struct YamatoHitAttribRecord {
    int styleRank = 0;
    YamatoStyle::Cast styleCast = 0;
    double                              lastYamatoHitSec = 0.0;
    uintptr_t                           healthMod        = 0;
    YamatoProgression::EnemyOrbCategory category         = YamatoProgression::EnemyOrbCategory::BiterLow;
    int32_t                             baseRedOrbs      = 25;
    int32_t                             basePurpleOrbs   = 0;
    int32_t                             baseBlueOrbs     = 0;
    int                                 enemyLevel       = 0; // Live CAI level, cached at hit time (0..100)
    float                               cachedMaxHp      = 0.0f;
    int32_t                             hudType          = 0;
    uint32_t                            logicRva         = 0;
    char                                preset[64]       = {};
    char                                modPreset[32]    = {};
    char                                loot[64]         = {};
    char                                skin[48]         = {};
    char                                mesh[64]         = {};
};

struct DeadAwardLockEntry {
    double    diedAtSec = 0.0;
    uintptr_t healthMod = 0;
};

SRWLOCK                                              g_killAttribLock = SRWLOCK_INIT;
std::unordered_map<uintptr_t, YamatoHitAttribRecord> g_yamatoAttrib;
std::unordered_map<uintptr_t, DeadAwardLockEntry>    g_awardedDeadEnemies;
thread_local bool                                    g_inYamatoCustomCut = false;

struct ScopedYamatoCutFlag {
    bool prev;
    ScopedYamatoCutFlag() : prev(g_inYamatoCustomCut) { g_inYamatoCustomCut = true; }
    ~ScopedYamatoCutFlag() { g_inYamatoCustomCut = prev; }
};

void CopyTruncStr(char* dst, size_t cap, const char* src, uint32_t len = 0) {
    if (!dst || cap == 0) return;
    if (!src || !src[0]) { dst[0] = '\0'; return; }
    if (len > 0) {
        size_t n = std::min(static_cast<size_t>(len), cap - 1);
        std::memcpy(dst, src, n);
        dst[n] = '\0';
    } else {
        std::snprintf(dst, cap, "%s", src);
    }
}

YamatoHitAttribRecord BuildEnemyAttributionRecord(void* enemy, float maxHP, double nowSec) {
    YamatoHitAttribRecord rec{};
    rec.lastYamatoHitSec = nowSec;
    rec.healthMod        = SafeReadHealthModPtr(enemy);
    rec.cachedMaxHp      = maxHP;
    rec.hudType          = SafeReadEAIHudType(enemy);
    rec.logicRva         = SafeReadAIModuleVtblRva(enemy, 0x0D58);

    uint32_t pLen = 0, mLen = 0, lLen = 0, sLen = 0;
    const char* presetRaw = SafeReadTtlStringAt(enemy, 0x0B18, &pLen);
    const char* modRaw    = SafeReadTtlStringAt(enemy, 0x0B28, &mLen);
    const char* skinRaw   = SafeReadTtlStringAt(enemy, 0x0BE8, &sLen);
    const char* lootRaw   = SafeReadTtlStringAt(enemy, 0x1840, &lLen);
    const char* meshRaw   = SafeReadMeshName(enemy);

    CopyTruncStr(rec.preset,    sizeof(rec.preset),    presetRaw, pLen);
    CopyTruncStr(rec.modPreset, sizeof(rec.modPreset), modRaw,    mLen);
    CopyTruncStr(rec.skin,      sizeof(rec.skin),      skinRaw,   sLen);
    CopyTruncStr(rec.loot,      sizeof(rec.loot),      lootRaw,   lLen);
    CopyTruncStr(rec.mesh,      sizeof(rec.mesh),      meshRaw);

    const uint32_t logicRva = rec.logicRva;

    const bool isHumanAI = (logicRva == YamatoProfile::RVA_VTBL_HUMAN_LOGIC_MOD.get()) ||
        (logicRva == 0 &&
         (ContainsICase(rec.preset, "melee_fighter") || ContainsICase(rec.preset, "shooter") ||
          ContainsICase(rec.preset, "bandit") || ContainsICase(rec.preset, "rais") ||
          ContainsICase(rec.preset, "tahir") || ContainsICase(rec.preset, "enc_npc")) &&
         !StartsWithICase(rec.preset, "armored"));

    const bool isDemolisherFamily = !isHumanAI &&
        IsDemolisherFamilyEnemy(enemy, rec.logicRva, rec.hudType, rec.preset, rec.modPreset);

    const bool isVolatileFamily = !isHumanAI &&
        (logicRva == YamatoProfile::RVA_VTBL_VOLATILE_MOD.get() || rec.hudType == 5 ||
         StartsWithICase(rec.preset, "volatile") || SafeHasAIModule(enemy, 0x0D80));

    using Cat = YamatoProgression::EnemyOrbCategory;
    Cat cat = Cat::BiterLow;

    if (isDemolisherFamily) {
        // Spec §3.4: ONLY Demolisher (armored family) drops Purple Orbs (1=Normal, 2=Elite, 3=Freak/Giant).
        // No raw maxHP promotion (Hard normal Demolisher is already 5039 HP; Nightmare >12000 HP).
        if (ContainsICase(rec.preset, "_ultra") || ContainsICase(rec.preset, "zombie_hunt") ||
            StartsWithICase(rec.loot, "Ultra_Bundle_") || ContainsICase(rec.loot, "Holler") ||
            ContainsICase(rec.loot, "Behemoth") || ContainsICase(rec.skin, "holler") ||
            _stricmp(rec.skin, "Behemot_b") == 0) {
            cat = Cat::DemolisherFreak;   // 2000 Red + 3 Purple
        } else if (ContainsICase(rec.preset, "arena") || ContainsICase(rec.preset, "stadium") ||
                   ContainsICase(rec.preset, "random_ram") || ContainsICase(rec.preset, "tough") ||
                   ContainsICase(rec.preset, "prison") || ContainsICase(rec.preset, "_special") ||
                   ContainsICase(rec.preset, "radioboy") || ContainsICase(rec.preset, "electrician") ||
                   ContainsICase(rec.preset, "wasteland") || ContainsICase(rec.preset, "deathrow") ||
                   ContainsICase(rec.preset, "boss") || _stricmp(rec.skin, "armored_heavy_armor") == 0 ||
                   _stricmp(rec.skin, "Prison") == 0 || _stricmp(rec.skin, "mask_on_black") == 0 ||
                   std::strcmp(rec.modPreset, "14") == 0) {
            cat = Cat::DemolisherElite;   // 2000 Red + 2 Purple
        } else {
            cat = Cat::DemolisherNormal;  // 1000 Red + 1 Purple (covers armored, armored_hard, Demolisher_Wasteland)
        }
    } else if (ContainsICase(rec.preset, "tahir") || ContainsICase(rec.preset, "_boss") ||
               ContainsICase(rec.preset, "bossfight_") || ContainsICase(rec.preset, "wasteland_final") ||
               ContainsICase(rec.mesh, "mother.msh") || ContainsICase(rec.preset, "zombie_hunt") ||
               StartsWithICase(rec.loot, "Ultra_Bundle_") || ContainsICase(rec.preset, "_ultra")) {
        // Non-Demolisher story/bounty/freak boss: 2000 base Red Orbs, 0 Purple Orbs per spec §3.3 & §3.4
        cat = Cat::StoryBoss;
    } else if (isVolatileFamily) {
        if (ContainsICase(rec.preset, "volatile_super") || ContainsICase(rec.loot, "Volatile_Super") ||
            ContainsICase(rec.mesh, "volatile_super") || ContainsICase(rec.mesh, "volatile_alpha") ||
            std::strcmp(rec.modPreset, "13") == 0) {
            cat = Cat::AlphaVolatile;     // 1500 Red
        } else {
            cat = Cat::Volatile;          // 600 Red
        }
    } else if (logicRva == YamatoProfile::RVA_VTBL_PRIME_LOGIC_MOD.get() || StartsWithICase(rec.preset, "prime") ||
               _stricmp(rec.modPreset, "prime") == 0 || ContainsICase(rec.mesh, "bolter") ||
               ContainsICase(rec.mesh, "prime")) {
        // DL1 internal name for Bolter is "prime*"
        cat = Cat::Bolter;                // 250 Red
    } else if (logicRva == YamatoProfile::RVA_VTBL_THUG_LOGIC_MOD.get() || rec.hudType == 1 || StartsWithICase(rec.preset, "thug")) {
        if (ContainsICase(rec.preset, "hard") || ContainsICase(rec.preset, "gaas2") ||
            ContainsICase(rec.preset, "special") || ContainsICase(rec.skin, "fireman") ||
            ContainsICase(rec.skin, "military") || maxHP >= 3500.0f) {
            cat = Cat::GoonHigh;          // 500 Red
        } else {
            cat = Cat::GoonNormal;        // 350 Red
        }
    } else if (logicRva == YamatoProfile::RVA_VTBL_SPITTER_LOGIC_MOD.get() || rec.hudType == 12 ||
               StartsWithICase(rec.preset, "spitter") || std::strcmp(rec.modPreset, "8") == 0) {
        cat = Cat::Toad;                  // 100 Red
    } else if (rec.hudType == 14 || ContainsICase(rec.preset, "screamer") || std::strcmp(rec.modPreset, "10") == 0) {
        cat = Cat::Screamer;              // 80 Red (checked BEFORE InfectedLogicModule!)
    } else if (logicRva == YamatoProfile::RVA_VTBL_BTZ_SUICIDER_LOGIC_MOD.get() || rec.hudType == 3 || rec.hudType == 8 ||
               ContainsICase(rec.preset, "suicider") || ContainsICase(rec.preset, "bomber") ||
               std::strcmp(rec.modPreset, "2") == 0 || std::strcmp(rec.modPreset, "4") == 0 ||
               std::strcmp(rec.modPreset, "11") == 0) {
        cat = Cat::Bomber;                // 60 Red (checked BEFORE InfectedLogicModule for RunningBomber!)
    } else if (isHumanAI) {
        if (ContainsICase(rec.preset, "hard") || ContainsICase(rec.preset, "armored") ||
            ContainsICase(rec.preset, "armor") || ContainsICase(rec.preset, "vest") ||
            ContainsICase(rec.preset, "heavy") || ContainsICase(rec.preset, "headhunter") ||
            ContainsICase(rec.preset, "ghost") || ContainsICase(rec.preset, "leader") ||
            ContainsICase(rec.skin, "leader") || ContainsICase(rec.loot, "Leader")) {
            cat = Cat::HumanElite;        // 180 Red
        } else {
            cat = Cat::Human;             // 90 Red
        }
    } else if (logicRva == YamatoProfile::RVA_VTBL_INFECTED_LOGIC_MOD.get() || ContainsICase(rec.preset, "infected") ||
               ContainsICase(rec.preset, "viral") || ContainsICase(rec.preset, "nightwalker") ||
               _stricmp(rec.modPreset, "infected_humanity") == 0 || _stricmp(rec.modPreset, "night_walker") == 0) {
        cat = Cat::Viral;                 // 75 Red (covers Viral_Man, infected_humanity_*, NightWalker_*)
    } else if (maxHP >= 500.0f || ContainsICase(rec.preset, "police") || ContainsICase(rec.preset, "military") ||
               ContainsICase(rec.preset, "gastank") || ContainsICase(rec.skin, "police") ||
               ContainsICase(rec.skin, "military") || ContainsICase(rec.skin, "hazmat") ||
               ContainsICase(rec.mesh, "police") || ContainsICase(rec.mesh, "military")) {
        cat = Cat::BiterHigh;             // 40 Red
    } else {
        cat = Cat::BiterLow;              // 25 Red
    }

    auto baseReward    = YamatoProgression::GetBaseRewardForCategory(cat);
    rec.category       = cat;
    rec.baseRedOrbs    = baseReward.baseRedOrbs;
    rec.basePurpleOrbs = baseReward.basePurpleOrbs;
    rec.baseBlueOrbs   = baseReward.baseBlueOrbs;

    // LIVE STATE ONLY: the CAI level vcall MUST NOT run on a dead / destroyed enemy,
    // so it is guarded by an explicit alive check and executed exactly once per record.
    rec.enemyLevel = 0;
    if (IsValidPtr(enemy) && !IsEnemyDead(enemy)) {
        rec.enemyLevel = ReadLiveEnemyLevelSafe(enemy);
    }
    return rec;
}

// Strict allowlist for delayed (!g_inYamatoCustomCut) TakeDamage deaths within <=0.25s:
// Only Cut (1) and Bleeding (27) are eligible; all external/environmental/vehicle/elemental/blunt/kick/
// firearm/explosive/fire/poison/electric/drowning/impact/slide/finisher types are rejected!
bool IsAllowedDelayedYamatoDamageType(int32_t dmgType) {
    return (dmgType == 1 /*Cut*/) || (dmgType == 27 /*Bleeding*/);
}

std::atomic<ULONGLONG> g_lastCombatTickMs{0};

// Pure read-only (zero-vcall) live probe safe from DX11 Present thread during loading / quit-to-menu transitions
void ProbeLiveGatePureReadOnly(bool& outHasLocalPlayer, bool& outFadeOrMovieActive) {
    outHasLocalPlayer    = false;
    outFadeOrMovieActive = true;
    if (!g_gameBase) return;

    void* gGame = *reinterpret_cast<void**>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_GAMEDI.get());
    if (!IsReadablePtr(gGame, 0xC60)) return;

    void* player = GetLocalPlayer();
    outHasLocalPlayer = IsValidPtr(player);

    bool fadeActive = false;
    void* fadeMgr = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(gGame) + 0xC50);
    if (IsReadablePtr(fadeMgr, 0x58)) {
        void* fadeSub = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(fadeMgr) + 0x50);
        if (IsReadablePtr(fadeSub, 0x50) && *(reinterpret_cast<const uint8_t*>(fadeSub) + 0x48) != 0) {
            fadeActive = true;
        }
    }

    bool movieActive = false;
    void* sess = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(gGame) + 0x540);
    if (!IsReadablePtr(sess, 0x7D50)) {
        outFadeOrMovieActive = true;
        return;
    }
    if (*reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(sess) + 0x7D48) != 0) {
        movieActive = true;
    }

    bool playerCutscene = false;
    if (outHasLocalPlayer && IsReadablePtr(player, 0xD00)) {
        if (*reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(player) + 0xCFC) == 0x0B) {
            playerCutscene = true;
        }
    }

    outFadeOrMovieActive = fadeActive || movieActive || playerCutscene;
}

void RecordYamatoHitAttribution(void* enemy, float hpBefore, float maxHp, double nowSec, YamatoStyle::Cast styleCast) {
    if (!IsValidPtr(enemy) || IsEnemyDead(enemy) || hpBefore <= 0.01f) return;
    uintptr_t key = reinterpret_cast<uintptr_t>(enemy);
    uintptr_t hm  = SafeReadHealthModPtr(enemy);
    YamatoHitAttribRecord rec = BuildEnemyAttributionRecord(enemy, maxHp, nowSec);
    rec.styleCast = styleCast;
    rec.styleRank = styleCast ? g_style.rewardRank(styleCast) : 0;

    AcquireSRWLockExclusive(&g_killAttribLock);
    auto deadIt = g_awardedDeadEnemies.find(key);
    if (deadIt != g_awardedDeadEnemies.end()) {
        // Enemy is proven ALIVE right now (!IsEnemyDead && hpBefore > 0.01f).
        // Unlock if >0.25s since prior corpse award OR HealthModule* changed (recycled heap slot at any HP!).
        if ((nowSec - deadIt->second.diedAtSec) > 0.25 ||
            (hm != 0 && deadIt->second.healthMod != 0 && hm != deadIt->second.healthMod)) {
            g_awardedDeadEnemies.erase(deadIt);
        }
    }
    if (g_yamatoAttrib.size() > 512) {
        for (auto it = g_yamatoAttrib.begin(); it != g_yamatoAttrib.end();) {
            if ((nowSec - it->second.lastYamatoHitSec) > 0.50) it = g_yamatoAttrib.erase(it);
            else ++it;
        }
    }
    g_yamatoAttrib[key] = rec;
    ReleaseSRWLockExclusive(&g_killAttribLock);
}

void RejectNonYamatoKill(uintptr_t enemyKey, double nowSec) {
    uintptr_t hm = SafeReadHealthModPtr(reinterpret_cast<void*>(enemyKey));
    AcquireSRWLockExclusive(&g_killAttribLock);
    g_yamatoAttrib.erase(enemyKey);
    g_awardedDeadEnemies[enemyKey] = { nowSec, hm };
    if (g_awardedDeadEnemies.size() > 512) {
        for (auto dit = g_awardedDeadEnemies.begin(); dit != g_awardedDeadEnemies.end();) {
            if ((nowSec - dit->second.diedAtSec) > 10.0) dit = g_awardedDeadEnemies.erase(dit);
            else ++dit;
        }
    }
    ReleaseSRWLockExclusive(&g_killAttribLock);
    EraseCachedEnemyMaxHp(enemyKey);
}

void TryAwardYamatoKill(uintptr_t enemyKey, double nowSec, const char* source, bool allowSyncBypassWindow) {
    YamatoHitAttribRecord rec{};
    bool shouldAward = false;
    uintptr_t hm = SafeReadHealthModPtr(reinterpret_cast<void*>(enemyKey));

    AcquireSRWLockExclusive(&g_killAttribLock);
    if (g_awardedDeadEnemies.find(enemyKey) == g_awardedDeadEnemies.end()) {
        auto it = g_yamatoAttrib.find(enemyKey);
        if (it != g_yamatoAttrib.end()) {
            double age = nowSec - it->second.lastYamatoHitSec;
            if (allowSyncBypassWindow || (age >= -0.05 && age <= 0.25)) {
                rec = it->second;
                g_yamatoAttrib.erase(it);
                g_awardedDeadEnemies[enemyKey] = { nowSec, hm };
                shouldAward = true;
                if (rec.styleCast) g_pendingStyleKills.push_back(rec.styleCast);
                if (g_awardedDeadEnemies.size() > 512) {
                    for (auto dit = g_awardedDeadEnemies.begin(); dit != g_awardedDeadEnemies.end();) {
                        if ((nowSec - dit->second.diedAtSec) > 10.0) dit = g_awardedDeadEnemies.erase(dit);
                        else ++dit;
                    }
                }
            }
        }
    }
    ReleaseSRWLockExclusive(&g_killAttribLock);

    if (!shouldAward) return;

    EraseCachedEnemyMaxHp(enemyKey);

    // BalanceRevision=3: Red Orbs scale by the enemy-orb multiplier
    // (enemy level / NG+ / over-tuned max-HP). Survivor Level no longer feeds the Red Orb chain.
    const bool   isNgPlus = IsNewGamePlusActiveSafe();
    const float  orbMul   = YamatoProgression::ComputeEnemyOrbMultiplier(
        rec.enemyLevel, isNgPlus, rec.category, rec.cachedMaxHp);
    const int64_t baseRedGain = YamatoProgression::ComputeScaledRedOrbsV3(
        rec.baseRedOrbs, rec.enemyLevel, isNgPlus, rec.category, rec.cachedMaxHp);
    const int64_t redGain = YamatoStyle::reward(baseRedGain, rec.styleRank);

    int32_t purpleGain = rec.basePurpleOrbs; // Strictly NO multiplier on Purple Orbs!
    if (rec.category == YamatoProgression::EnemyOrbCategory::Volatile &&
        YamatoProgression::ConsumeVolatilePurplePity()) {
        purpleGain += 1;
    }
    const int32_t blueGain = rec.baseBlueOrbs; // Strictly NO multiplier on Blue Orbs!

    if (redGain <= 0 && purpleGain <= 0 && blueGain <= 0) return;

    YamatoProgression::AddOrbs(redGain, purpleGain, blueGain);
    YamatoCombat::PlayOrbGainSfx(purpleGain > 0 || blueGain > 0);

    YAMATO_TRACE("OrbKill[%s]: cat=%d eLv=%d ng+=%d mul=%.2f style=%d +%lld Red (base=%d) +%d Purple +%d Blue | EnemyKillProbe: ptr=%p hud=%d logic=0x%X preset='%s' mod='%s' loot='%s' skin='%s' mesh='%s' maxHP=%.0f",
           source ? source : "?",
           static_cast<int>(rec.category),
           static_cast<int>(rec.enemyLevel),
           isNgPlus ? 1 : 0,
           static_cast<double>(orbMul),
           rec.styleRank,
           static_cast<long long>(redGain),
           static_cast<int>(rec.baseRedOrbs),
           static_cast<int>(purpleGain),
           static_cast<int>(blueGain),
           reinterpret_cast<void*>(enemyKey),
           static_cast<int>(rec.hudType),
           static_cast<unsigned>(rec.logicRva),
           rec.preset, rec.modPreset, rec.loot, rec.skin, rec.mesh, rec.cachedMaxHp);
}

void UpdateYamatoKillAttributionWindow(double nowSec) {
    std::vector<uintptr_t> newlyDead;
    AcquireSRWLockExclusive(&g_killAttribLock);
    for (auto it = g_yamatoAttrib.begin(); it != g_yamatoAttrib.end();) {
        uintptr_t ek = it->first;
        double age = nowSec - it->second.lastYamatoHitSec;
        if (age > 0.25 || g_awardedDeadEnemies.find(ek) != g_awardedDeadEnemies.end()) {
            it = g_yamatoAttrib.erase(it);
            continue;
        }
        void* ePtr = ResolveLiveRegisteredHumanAi(ek, it->second.healthMod);
        if (!ePtr || !IsReadablePtr(ePtr, 0xD68)) {
            it = g_yamatoAttrib.erase(it);
            continue;
        }
        if (IsEnemyDead(ePtr)) {
            newlyDead.push_back(ek);
        }
        ++it;
    }
    ReleaseSRWLockExclusive(&g_killAttribLock);

    for (uintptr_t ek : newlyDead) {
        TryAwardYamatoKill(ek, nowSec, "tick_window", false);
    }
}

bool ResolveEnemyFromControlObj(void* controlObj, uintptr_t& outEnemy, float& outCurHP, float& outMaxHP) {
    if (!IsValidPtr(controlObj)) return false;
    uintptr_t ctrl = reinterpret_cast<uintptr_t>(controlObj);
    uintptr_t candidates[5] = {};
    int count = 0;

    if (IsReadablePtr(controlObj, 0x10)) {
        uintptr_t inner = *reinterpret_cast<const uintptr_t*>(ctrl + 0x08);
        if (IsReadablePtr(reinterpret_cast<const void*>(inner), 0xA8)) {
            uintptr_t gameObj = *reinterpret_cast<const uintptr_t*>(inner + 0xA0);
            if (gameObj > 0x10000ULL) {
                candidates[count++] = gameObj;
                if (gameObj > 0x28ULL) candidates[count++] = gameObj - 0x28ULL;
            }
        }
    }
    if (ctrl > 0x18ULL) candidates[count++] = ctrl - 0x18ULL;
    if (ctrl > 0x28ULL) candidates[count++] = ctrl - 0x28ULL;
    candidates[count++] = ctrl;

    void* localPlayer = GetLocalPlayer();
    uintptr_t playerAddr = reinterpret_cast<uintptr_t>(localPlayer);

    for (int i = 0; i < count; ++i) {
        uintptr_t cand = candidates[i];
        if (!cand || cand == playerAddr) continue;
        float c = 0.0f, m = 0.0f;
        if (ReadEnemyHealth(reinterpret_cast<void*>(cand), c, m)) {
            outEnemy = cand;
            outCurHP = c;
            outMaxHP = m;
            return true;
        }
    }
    return false;
}

bool ProbeCutsceneOrFreezeMainThread(void* localPlayer) {
    if (!g_gameBase) return true;
    void* gGame = *reinterpret_cast<void**>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_GAMEDI.get());
    if (!IsReadablePtr(gGame, 0xC60)) return true;

    int32_t pState = 0;
    uint8_t fadeByte = 0;
    uint32_t movieLen = 0;
    bool isCut = false;
    bool isHudBlk = false;

    if (IsReadablePtr(localPlayer, 0xD00)) {
        pState = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(localPlayer) + 0xCFC);
    }

    void* fadeMgr = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(gGame) + 0xC50);
    if (IsReadablePtr(fadeMgr, 0x58)) {
        void* fadeSub = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(fadeMgr) + 0x50);
        if (IsReadablePtr(fadeSub, 0x50)) {
            fadeByte = *(reinterpret_cast<const uint8_t*>(fadeSub) + 0x48);
        }
    }

    void* sess = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(gGame) + 0x540);
    if (!IsReadablePtr(sess, 0x7D50)) {
        return true;
    }
    movieLen = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(sess) + 0x7D48);

    using FnIsInCutscene = bool(__fastcall*)(void*);
    isCut = reinterpret_cast<FnIsInCutscene>(g_gameBase + YamatoProfile::RVA_GAME_IS_IN_CUTSCENE.get())(gGame);

    void* fnHudBlk = nullptr;
    if (ReadValidEngineOrGameVfn(sess, 0x7D50, 0xD48, fnHudBlk)) {
        using FnIsHudBlocked = bool(__fastcall*)(void*, bool);
        isHudBlk = reinterpret_cast<FnIsHudBlocked>(fnHudBlk)(sess, true);
    }

    bool frozen = (pState == 0x0B) || (fadeByte != 0) || (movieLen != 0) || isCut || isHudBlk;
    static int s_prevFreezeLog = -1;
    int fNow = frozen ? 1 : 0;
    if (fNow != s_prevFreezeLog) {
        s_prevFreezeLog = fNow;
        YAMATO_TRACE("FreezeProbe: frozen=%d pState=%d fade=%u movieLen=%u cut=%d hudBlk=%d",
               fNow, static_cast<int>(pState), static_cast<unsigned>(fadeByte),
               static_cast<unsigned>(movieLen), isCut ? 1 : 0, isHudBlk ? 1 : 0);
    }
    return frozen;
}

float GetCurrentYamatoPanelDamage(void* weaponDesc) {
    (void)weaponDesc;
    return YamatoProgression::GetCurrentBodyDamage();
}

// Applies one Yamato cut to `enemy`.
// Returns TRUE only when the damage pass was actually executed against the target (so the
// JCE Phase 5 settlement can count real hits instead of attempts).
// `expectedHealthMod` + `allowUnregisteredFallback` let the JCE settlement reach a captured
// zombie that the engine currently keeps out of AIManager's registered-AI vectors: instead of
// the plain registry lookup the actor is re-acquired through the SEH-guarded identity check
// (ResolveJceCapturedEnemyFallback). Every internal resolve step repeats the full validation,
// so the pointer can never become a stale/UAF reference.
bool ApplyCustomCutToEnemy(YamatoStyle::Cast styleCast, void* wmc, void* player, void* enemy, float dmgMultiplier,
                           bool fixedDamageMode, float fixedDamageAmount,
                           bool triggerRagdoll, float ragdollForce, float ragdollUpLift,
                           const Vec3& impulseOrigin, float dtRewardRunes,
                           uintptr_t expectedHealthMod = 0, bool allowUnregisteredFallback = false,
                           const Vec3* armorHitPoint = nullptr) {
    if (!g_fnApplyShockwave || !IsValidPtr(wmc) || !IsValidPtr(player) || !IsValidPtr(enemy)) return false;

    // Single re-resolution policy for every internal resolve step (registry first; the safe
    // back-pointer fallback is only used when the caller explicitly opted in).
    auto resolveLive = [&](uintptr_t id, uintptr_t hm) -> void* {
        void* p = ResolveLiveRegisteredHumanAi(id, hm);
        if (!p && allowUnregisteredFallback && hm != 0) {
            p = ResolveJceCapturedEnemyFallback(id, hm);
        }
        return p;
    };

    const uintptr_t enemyId = reinterpret_cast<uintptr_t>(enemy);
    enemy = resolveLive(enemyId, expectedHealthMod);
    if (!enemy || enemy == player || IsEnemyDead(enemy)) return false;
    const uintptr_t enemyHm = SafeReadHealthModPtr(enemy);

    void* weaponDesc = GetEquippedWeapon(player);
    if (!IsValidPtr(weaponDesc)) return false;

    double nowSec = GetNowSec();
    float hpBefore = 0.0f, maxHp = 0.0f;
    bool hasHp = ReadEnemyHealth(enemy, hpBefore, maxHp);
    bool wasDeadBefore = (!hasHp || hpBefore <= 0.01f);

    // Pre-classify and record Yamato hit attribution BEFORE applying shockwave (zero dangling deref if killed)
    if (!wasDeadBefore) {
        RecordYamatoHitAttribution(enemy, hpBefore, maxHp, nowSec, g_styleActive ? styleCast : 0);
    }

    // Verified 4-pipeline Legend multiplier cancellation (DL1 Steam 1.55):
    //   [wmc+0x110] == 0x11 -> ApplyShockwaveHit routes through PlayerDI::GetMeleeDamage (locked to targetBody)
    //   [wmc+0x110] != 0x11 -> ApplyShockwaveHit uses desc->GetDamage() * mulToPass directly (NO legendMul!)
    bool isAtk17 = (IsReadablePtr(wmc, 0x118) &&
                    *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(wmc) + 0x110) == 0x11);
    float targetBody = YamatoProgression::GetCurrentBodyDamage();
    float legendMul  = GetWeaponLegendDisplayMul(player, weaponDesc);
    float rawPanel   = std::max(1.0f, targetBody / legendMul);

    float mulToPass = 1.0f;
    if (fixedDamageMode) {
        // Mirage Blade exact damage (BalanceRevision=3 tables):
        //   min clamp 1e-4f  <=  Lv.1 Mirage 3 / Lv.12 Body 10000 = 0.0003   (unclamped, covered)
        //   max clamp 2000.0f >= Lv.12 Blistering 6800 / (Lv.1 Body 30 / Legend 2.0x = 15) = 453.33 (unclamped, covered)
        float denom = isAtk17 ? std::max(1.0f, targetBody) : rawPanel;
        mulToPass   = std::max(1e-4f, std::min(2000.0f, std::max(1.0f, fixedDamageAmount) / denom));
    } else {
        // Yamato melee / JC / JJC / Void / Rapid: multiply back legendMul when !isAtk17 to cancel Hook_ItemDesc_GetDamage
        mulToPass   = isAtk17 ? dmgMultiplier : (dmgMultiplier * legendMul);
        mulToPass   = std::max(1e-4f, std::min(2000.0f, mulToPass));
    }

    bool applied = false;
    const bool armorBindingEligible = IsYamatoDesc(weaponDesc);
    {
        ScopedYamatoCutFlag cutGuard;
        if (triggerRagdoll) {
            // Pass 1: zero-damage Push (20) activates ragdoll. It is a PUSH, not a Cut:
            // it never carries damage and must never inherit or publish an armor binding.
            if (!IsTargetRagdollActive(enemy)) {
                g_hitCtx.pass      = 1;
                g_hitCtx.forceVal  = ragdollForce;
                g_hitCtx.upLiftVal = ragdollUpLift;
                {
                    ScopedArmorHitBinding armorSuspend(ArmorBindMode::Suspend, nullptr,
                                                        ArmorHitKind::CustomCut, false, {});
                    g_fnApplyShockwave(wmc, enemy, weaponDesc, 0.0f, &impulseOrigin);
                }
            }

            // Re-validate against AIManager in case Pass 1 synchronously destroyed the enemy!
            enemy = resolveLive(enemyId, enemyHm);
            if (enemy) {
                // Pass 2: DamageType_Cut (1) with real damage & dismemberment (0 extra force if already ragdolled)
                bool inRag = IsTargetRagdollActive(enemy);
                g_hitCtx.pass      = 2;
                g_hitCtx.forceVal  = inRag ? 0.0f : ragdollForce;
                g_hitCtx.upLiftVal = 0.0f;
                {
                    ScopedArmorHitBinding armorGuard(
                        armorBindingEligible ? ArmorBindMode::Publish : ArmorBindMode::Suspend,
                        enemy, ArmorHitKind::CustomCut,
                        armorHitPoint != nullptr, armorHitPoint ? *armorHitPoint : Vec3{});
                    g_fnApplyShockwave(wmc, enemy, weaponDesc, mulToPass, &impulseOrigin);
                }
                applied = true;
            }
        } else {
            // Pure stagger / pin cut without blasting enemy out of JJC sphere!
            g_hitCtx.pass      = 2;
            g_hitCtx.forceVal  = ragdollForce; // 0.0f keeps enemy right inside sphere!
            g_hitCtx.upLiftVal = 0.0f;
            {
                ScopedArmorHitBinding armorGuard(
                    armorBindingEligible ? ArmorBindMode::Publish : ArmorBindMode::Suspend,
                    enemy, ArmorHitKind::CustomCut,
                    armorHitPoint != nullptr, armorHitPoint ? *armorHitPoint : Vec3{});
                g_fnApplyShockwave(wmc, enemy, weaponDesc, mulToPass, &impulseOrigin);
            }
            applied = true;
        }
        g_hitCtx.pass = 0;
    }

    // Immediate sync kill fallback (idempotent if Hook_TakeDamage already awarded; zero dangling deref if destroyed)
    if (!wasDeadBefore) {
        void* liveAfter = resolveLive(enemyId, enemyHm);
        float hpAfter = hpBefore, maxHpAfter = maxHp;
        bool deadNow = (liveAfter == nullptr) || IsEnemyDead(liveAfter) ||
                       (ReadEnemyHealth(liveAfter, hpAfter, maxHpAfter) && hpAfter <= 0.01f);
        if (applied && g_styleActive && (deadNow || hpAfter < hpBefore)) {
            g_style.hit(styleCast, enemyId);
        }
        if (deadNow) {
            TryAwardYamatoKill(enemyId, nowSec, "sync_cut", true);
        }
    }

    AddDevilTrigger(dtRewardRunes, false);
    return applied;
}

// =========================================================================
// Enemy Crowd Control (Heavy Rain Pinning & Void Slash Time-Slow + Gather)
// =========================================================================
struct PinnedEnemyState {
    void*     enemy        = nullptr;
    uintptr_t healthMod    = 0;
    double    pinUntilSec  = 0.0;
    bool      animFrozen   = false;
    bool      hasPinnedPos = false;
    Vec3      pinnedPos    = {};
    bool      pullActive   = false;
    Vec3      pullTarget   = {};
    double    pullUntilSec = 0.0;
    bool      jceOwned      = false; // JCE pins survive the AIManager eviction gap
};

std::unordered_map<uintptr_t, PinnedEnemyState> g_pinnedEnemies;

// JCE-only close-range escape: a JCE-pinned verified target within ~3m of the player stays
// animation-frozen but may ease horizontally outward at this capped speed.
constexpr float kJceCloseOutwardRadius = 3.0f;
constexpr float kJceCloseOutwardSpeed  = 1.6f;

void ApplyPinOrPull(void* enemy, double nowSec, float pinDuration, bool pull, const Vec3& pullDest,
                    bool jceOwned = false) {
    uintptr_t key = reinterpret_cast<uintptr_t>(enemy);
    enemy = ResolveLiveRegisteredHumanAi(key);
    if (!enemy || IsEnemyDead(enemy)) return;
    const uintptr_t hm = SafeReadHealthModPtr(enemy);
    bool wasFrozen = (g_pinnedEnemies.find(key) != g_pinnedEnemies.end()) && g_pinnedEnemies[key].animFrozen;
    auto& st = g_pinnedEnemies[key];
    st.enemy     = enemy;
    st.healthMod = hm;
    st.jceOwned  = st.jceOwned || jceOwned;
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
                YAMATO_TRACE("Pin APPLIED: e=%p dur=%.2fs (SetDontApplyAnim=1) pull=%d",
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
    (void)dt;
    for (auto it = g_pinnedEnemies.begin(); it != g_pinnedEnemies.end();) {
        PinnedEnemyState& st = it->second;
        void* liveEnemy = ResolveLiveRegisteredHumanAi(it->first, st.healthMod);
        if (!liveEnemy) {
            // AIManager evicted the actor from its registered-AI vectors (28-AI active pool
            // overflow). The actor object itself is NOT destroyed — it is only unregistered —
            // so a JCE owned pin MUST survive this gap: dropping the entry here would let the
            // zombie walk away in the middle of the cinematic and would expire the pin long
            // before the Phase 5 settlement. Keep the entry but NEVER dereference the pointer.
            const bool expired = (nowSec >= st.pinUntilSec) && (nowSec >= st.pullUntilSec);
            if (st.jceOwned && !expired) {
                st.enemy = nullptr; // stale pointer must never be used again
                ++it;
                continue;
            }
            // Evicted/destroyed by AIManager: drop entry immediately WITHOUT dereferencing freed heap pointer!
            if (st.animFrozen) {
                YAMATO_TRACE("Pin RELEASED: e=%p reason=unregistered_evicted (no_deref)",
                       reinterpret_cast<void*>(it->first));
            }
            it = g_pinnedEnemies.erase(it);
            continue;
        }
        st.enemy = liveEnemy;
        bool deadOrInvalid = IsEnemyDead(liveEnemy) || IsTargetRagdollActive(liveEnemy);
        bool expired = (nowSec >= st.pinUntilSec) && (nowSec >= st.pullUntilSec);

        if (deadOrInvalid || expired) {
            if (st.animFrozen && g_fnSetDontApplyAnim) {
                g_fnSetDontApplyAnim(reinterpret_cast<uint8_t*>(liveEnemy) + 0x18, false);
                YAMATO_TRACE("Pin RELEASED: e=%p reason=%s (SetDontApplyAnim=0)",
                       liveEnemy, deadOrInvalid ? "dead_or_ragdoll" : "expired");
            }
            it = g_pinnedEnemies.erase(it);
            continue;
        }

        // Pull toward gather point during Void Slash
        if (st.pullActive && nowSec < st.pullUntilSec) {
            Vec3 cur{};
            if (GetActorPos(liveEnemy, cur)) {
                Vec3 diff = VSub(st.pullTarget, cur);
                diff.y = 0.0f;
                float dist = VLen(diff);
                if (dist > 0.35f) {
                    Vec3 vel = VMul(VNorm(diff), std::min(16.0f, dist * 7.5f));
                    ApplyActorImpulse(liveEnemy, vel);
                }
            }
        } else if (nowSec < st.pinUntilSec) {
            // Re-assert anim freeze & zero horizontal velocity during Heavy Rain / Void Slash stasis!
            if (st.animFrozen && g_fnSetDontApplyAnim) {
                g_fnSetDontApplyAnim(reinterpret_cast<uint8_t*>(liveEnemy) + 0x18, true);
            }
            // JCE-only point-blank escape: a pinned target close to the player must not stay
            // glued in grab range. Keep its animation frozen, but let it ease HORIZONTALLY
            // outward at a capped speed and move the anchor with it (never teleport it).
            // All other pin owners (Heavy Rain / Void Slash) keep the original lock behaviour.
            bool jceCloseOutward = false;
            Vec3 jceOutDir{0.0f, 0.0f, 0.0f};
            if (st.jceOwned && st.healthMod != 0) {
                void* lp = GetLocalPlayer();
                Vec3 pp{}, cur{};
                if (lp && GetActorPos(lp, pp) && GetActorPos(liveEnemy, cur)) {
                    float ox = cur.x - pp.x;
                    float oz = cur.z - pp.z;
                    const float limitSq = kJceCloseOutwardRadius * kJceCloseOutwardRadius;
                    const float ax = st.pinnedPos.x - pp.x, az = st.pinnedPos.z - pp.z;
                    if (ox * ox + oz * oz < limitSq) {
                        jceCloseOutward = true;
                        jceOutDir = VNorm(Vec3{ox, 0.0f, oz}, Vec3{1.0f, 0.0f, 0.0f});
                    }
                    // Keep the first safe position instead of snapping back inside on crossing.
                    if (jceCloseOutward || (st.hasPinnedPos && ax * ax + az * az < limitSq)) {
                        st.pinnedPos    = cur;
                        st.hasPinnedPos = true;
                    }
                }
            }
            void* pw = GetActorPhysicsWalk(liveEnemy);
            if (IsReadablePtr(pw, 0x3A8)) {
                auto* desired = reinterpret_cast<Vec3*>(reinterpret_cast<uint8_t*>(pw) + 0x370);
                auto* impulse = reinterpret_cast<Vec3*>(reinterpret_cast<uint8_t*>(pw) + 0x394);
                if (jceCloseOutward) {
                    // Write the desired velocity (not an impulse) each frame; the impulse stays
                    // zeroed so repeated frames can never accumulate a push.
                    desired->x = jceOutDir.x * kJceCloseOutwardSpeed;
                    desired->z = jceOutDir.z * kJceCloseOutwardSpeed;
                } else {
                    desired->x = 0.0f; desired->z = 0.0f;
                }
                impulse->x = 0.0f; impulse->z = 0.0f;
                if (impulse->y < -0.5f) impulse->y = -0.5f;
            }
            if (!jceCloseOutward && st.hasPinnedPos && g_fnCtrlSetWorldPos) {
                Vec3 cur{};
                if (GetActorPos(liveEnemy, cur) && std::hypot(cur.x - st.pinnedPos.x, cur.z - st.pinnedPos.z) > 0.04f) {
                    g_fnCtrlSetWorldPos(reinterpret_cast<uint8_t*>(liveEnemy) + 0x18, &st.pinnedPos);
                }
            }
        }
        ++it;
    }
}

void ClearAllPinnedEnemies() {
    for (auto& kv : g_pinnedEnemies) {
        void* liveEnemy = ResolveLiveRegisteredHumanAi(kv.first, kv.second.healthMod);
        if (kv.second.animFrozen && liveEnemy && g_fnSetDontApplyAnim) {
            g_fnSetDontApplyAnim(reinterpret_cast<uint8_t*>(liveEnemy) + 0x18, false);
        }
    }
    g_pinnedEnemies.clear();
}

// =========================================================================
// Judgement Cut End (JCE, v0.4.0+) — 6-Phase Spatial Freeze & Micro-Batch Shatter
// =========================================================================
constexpr int    kTagJceCharge            = 801;
constexpr int    kTagJceVoice             = 802;
constexpr int    kTagJceStorm             = 803;
constexpr size_t kJceShatterBatchPerFrame = 6; // Micro-batch live ragdoll+cut wave (~50ms for 21+ enemies)

// --- JCE timeline / pin budget -------------------------------------------------
// Phase 2 (0.50s) -> Phase 3 (1.23s) -> Phase 4 (1.53s) -> Phase 5 (0.75s) -> Phase 6 (0.40s)
// The whole cinematic therefore lasts ~4.01s from the Phase 2 capture until the Phase 5
// settlement is over. Every capture pass installs a pin that is long enough to still hold the
// zombie when Phase 5 fires (ApplyPinOrPull keeps the LONGEST pin via std::max, so a later
// shorter pass can never shorten an already installed one).
constexpr float kJcePinDurPhase2 = 5.0f;   // BurstVoid initial capture
constexpr float kJcePinDurPhase3 = 4.0f;   // SlashStorm tick re-capture
constexpr float kJcePinDurPhase4 = 3.6f;   // FreezeSheath throttled re-capture
constexpr float kJcePinDurPhase5 = 2.4f;   // ShatterFin final re-capture

// --- JCE capture gap fix -------------------------------------------------------
constexpr double kJcePhase4RecaptureIntervalSec = 0.10; // throttled re-capture during Phase 4
constexpr double kJceP5RecaptureWindowSec       = 0.35; // last 0.35s of Phase 5
constexpr double kJceP5RecaptureIntervalSec     = 0.15; // throttle inside that window
constexpr double kJceShatterGraceSec            = 0.35; // extra settle time before giving up

// Per-target release delay: a target may only be finished kJceShatterFinalDelaySec after its
// OWN successful first hit. The final flush waives the delay so nothing survives the cinematic.
constexpr double kJceShatterFinalDelaySec       = 0.15;

// Deferred cleanup window for actors that could not be resolved at the end of the JCE.
constexpr double kJcePendingRestoreSec = 6.0;

struct JceCapturedEntry {
    uintptr_t actorId   = 0;
    uintptr_t healthMod = 0;
    float     distSq    = 0.0f;
    uint8_t   origVip   = 0;
    bool      vipLocked = false;
    bool      firstStrikeDone = false; // Shatter-onset hit LANDED (a landed first hit is never repeated).
    double    firstStrikeSec  = -1.0;  // nowSec of the landed first hit; the finisher waits >= 0.15s.
    bool      shattered = false;       // Finisher: landed, retired as corpse, or given up by the final flush.
};

struct JcePinnedRef {
    uintptr_t actorId   = 0;
    uintptr_t healthMod = 0;
};

struct JceController {
    YamatoStyle::Cast styleCast = 0;
    JcePhase phase             = JcePhase::Idle;
    double   startSec          = 0.0;
    double   phaseStartSec     = 0.0;
    Vec3     originWorld       = {0.0f, 0.0f, 0.0f};
    Vec3     moveAnchorPos     = {0.0f, 0.0f, 0.0f};
    bool     hasMoveAnchor     = false;
    void*    lockedPlayer      = nullptr;
    uint32_t seed              = 0x517CC1B7u;
    int      stormHitsDone     = 0;
    bool     landingPlayed     = false;
    bool     silenceTriggered  = false;
    bool     shatterStarted    = false;
    bool     shatterExecuted   = false;
    bool     shatterLogged     = false; // DOUBLE SHATTER summary is written only once per JCE run
    size_t   shatterCursor     = 0;
    int      shatterTargetsHit = 0;
    int      shatterBatchesRun = 0;
    int      shatterDeadPre    = 0;   // entries confirmed dead before the original finisher
    int      shatterMissed     = 0;   // entries that could never receive the original finisher
    int      firstStrikeTargetsHit = 0;
    int      firstStrikeDeadPre = 0;
    int      firstStrikeMissed  = 0;
    double   lastPhase4RecaptureSec = 0.0;
    double   lastPhase5RecaptureSec = 0.0;
    bool     prevHoldKeyDown   = false;
    float    pressHoldSec      = 0.0f;  // Anti-tap hold accumulator before entering ChargeDomain
    bool     requireRelease    = false; // Must release Z once after cancel/completion before next trigger
    float    flashAlpha        = 0.0f;
    float    clickFlash        = 0.0f;
    std::vector<JceCapturedEntry> capturedEnemies;
    std::vector<JcePinnedRef>     chargeShieldPinned;
} g_jce;

inline bool IsJceActionLocked() {
    return g_jce.phase == JcePhase::BurstVoid ||
           g_jce.phase == JcePhase::SlashStorm ||
           g_jce.phase == JcePhase::FreezeSheath ||
           g_jce.phase == JcePhase::ShatterFin;
}

inline bool IsJcePlayerInvulnerable() {
    // Super-armor & full damage immunity from the moment ChargeDomain officially begins ("You shall die") through Phase 5!
    return g_jce.phase == JcePhase::ChargeDomain || IsJceActionLocked();
}

inline bool IsJcePlayerMoveLocked() {
    // Lock horizontal movement & jumping from official ChargeDomain start until Phase 5 shatter execution starts (+60ms)
    return g_jce.phase == JcePhase::ChargeDomain ||
           g_jce.phase == JcePhase::BurstVoid ||
           g_jce.phase == JcePhase::SlashStorm ||
           g_jce.phase == JcePhase::FreezeSheath ||
           (g_jce.phase == JcePhase::ShatterFin && !g_jce.shatterStarted);
}

// Safe, stateless per-frame movement anchor for player during JCE (zero input hooks, zero animation/FSM flag mutation):
// Uses verified engine vcalls IPhysicsWalk::SetDesiredVelocity (+0x2D0), GetImpulse (+0x420) & SetWorldPosition.
// Allows natural gravity landing if triggered slightly off-ground while blocking XZ movement & upward jump.
static void JceEnforcePlayerMoveLock(void* player) {
    if (!IsJcePlayerMoveLocked() || !g_jce.hasMoveAnchor) return;
    if (g_state.uiMenuActive || g_state.inCutsceneOrFreeze) return;
    if (!player || player != g_jce.lockedPlayer) return;
    if (!IsReadablePtr(player, 0x940) || !IsInGameImage(*reinterpret_cast<const void* const*>(player))) return;

    // 1. Zero horizontal desired velocity & upward jump impulse via verified IPhysicsWalk vtable slots
    void* pw = GetActorPhysicsWalk(player);
    if (pw) {
        void* fnSetDes = nullptr;
        void* fnGetDes = nullptr;
        void* fnGetImp = nullptr;
        bool onGnd = IsPlayerOnGround(player);

        if (ReadValidEngineOrGameVfn(pw, 0x3E0, 0x2D0, fnSetDes)) {
            Vec3 desZero = {0.0f, 0.0f, 0.0f};
            if (!onGnd && ReadValidEngineOrGameVfn(pw, 0x3E0, 0x2D8, fnGetDes)) {
                using FnGetVec = const Vec3* (__fastcall*)(void*);
                const Vec3* curDes = reinterpret_cast<FnGetVec>(fnGetDes)(pw);
                if (IsReadablePtr(curDes, sizeof(Vec3)) && curDes->y < 0.0f) {
                    desZero.y = curDes->y; // Preserve downward gravity if airborne
                }
            }
            using FnSetVec = void (__fastcall*)(void*, const Vec3*);
            reinterpret_cast<FnSetVec>(fnSetDes)(pw, &desZero);
        }
        if (ReadValidEngineOrGameVfn(pw, 0x3E0, 0x420, fnGetImp)) {
            using FnGetVecMut = Vec3* (__fastcall*)(void*);
            Vec3* imp = reinterpret_cast<FnGetVecMut>(fnGetImp)(pw);
            if (IsReadablePtr(imp, sizeof(Vec3))) {
                imp->x = 0.0f;
                imp->z = 0.0f;
                if (onGnd || imp->y > 0.0f) {
                    imp->y = 0.0f; // Block Spacebar jump lift while allowing natural downward landing
                }
            }
        }
    }

    // 2. Gently clamp residual XZ drift & jump lift to anchor (with 3.5m teleport/cutscene safety circuit-breaker)
    Vec3 curPos{};
    if (!GetActorPos(player, curPos)) return;

    float dx = curPos.x - g_jce.moveAnchorPos.x;
    float dy = curPos.y - g_jce.moveAnchorPos.y;
    float dz = curPos.z - g_jce.moveAnchorPos.z;
    float horizErrSq = dx * dx + dz * dz;

    if (horizErrSq > (3.5f * 3.5f) || std::fabs(dy) > 3.5f) {
        // Safety circuit-breaker: external teleport or physics reposition -> resync anchor instead of snapping into walls
        g_jce.moveAnchorPos = curPos;
        return;
    }

    // If player settled downward onto ground naturally, follow the safe floor height (never hover or push underground)
    if (curPos.y < g_jce.moveAnchorPos.y) {
        g_jce.moveAnchorPos.y = curPos.y;
        dy = 0.0f;
    }

    if ((horizErrSq > (0.0015f * 0.0015f) || dy > 0.01f) && g_fnCtrlSetWorldPos) {
        Vec3 lockPos = {
            g_jce.moveAnchorPos.x,
            std::min(curPos.y, g_jce.moveAnchorPos.y),
            g_jce.moveAnchorPos.z
        };
        g_fnCtrlSetWorldPos(reinterpret_cast<uint8_t*>(player) + 0x18, &lockPos);
    }
}

// Deferred cleanup for captured actors that could not be resolved at the very end of the JCE
// (AIManager eviction gap). The restore (m_IsVIP + anim freeze) is retried for a few seconds;
// if the actor never becomes resolvable again it was destroyed in the meantime and the entry
// is dropped without ever touching the pointer.
struct JcePendingRestore {
    uintptr_t actorId      = 0;
    uintptr_t healthMod    = 0;
    uint8_t   origVip      = 0;
    bool      needUnfreeze = false;
    double    deadline     = 0.0;
    bool      restoreVip   = true;  // false for charge-guard pins: we never touched m_IsVIP
};
static std::vector<JcePendingRestore> g_jcePendingRestores;

static void JceQueuePendingRestore(uintptr_t actorId, uintptr_t healthMod, uint8_t origVip,
                                   bool needUnfreeze, bool restoreVip = true) {
    const double nowSec = GetNowSec();
    for (JcePendingRestore& p : g_jcePendingRestores) {
        if (p.actorId == actorId && p.healthMod == healthMod) {
            if (restoreVip) p.origVip = origVip;
            p.needUnfreeze = p.needUnfreeze || needUnfreeze;
            p.restoreVip   = p.restoreVip || restoreVip;
            p.deadline     = nowSec + kJcePendingRestoreSec;
            return;
        }
    }
    if (g_jcePendingRestores.size() >= 128) return;
    g_jcePendingRestores.push_back({actorId, healthMod, origVip, needUnfreeze,
                                     nowSec + kJcePendingRestoreSec, restoreVip});
}

static void JceFlushPendingRestores(double nowSec) {
    if (g_jcePendingRestores.empty()) return;
    for (auto it = g_jcePendingRestores.begin(); it != g_jcePendingRestores.end();) {
        void* e = ResolveLiveRegisteredHumanAi(it->actorId, it->healthMod);
        if (!e) e = ResolveJceCapturedEnemyIdentity(it->actorId, it->healthMod);
        if (e && IsReadablePtr(e, 0x15E0)) {
            if (it->needUnfreeze && g_fnSetDontApplyAnim) {
                g_fnSetDontApplyAnim(reinterpret_cast<uint8_t*>(e) + 0x18, false);
            }
            if (it->restoreVip) {
                *reinterpret_cast<uint8_t*>(reinterpret_cast<uint8_t*>(e) + 0x15DD) = it->origVip;
            }
            it = g_jcePendingRestores.erase(it);
            continue;
        }
        if (nowSec >= it->deadline) {
            LogMsg("JCE restore dropped: e=%p (unresolvable for %.1fs)",
                   reinterpret_cast<void*>(it->actorId), kJcePendingRestoreSec);
            it = g_jcePendingRestores.erase(it);
            continue;
        }
        ++it;
    }
}

// Restores the native m_IsVIP (+0x15DD) of a captured actor.
// Returns false when the actor could not be resolved (the caller then queues a deferred
// restore instead of silently leaving a stale VIP lock behind).
static bool JceReleaseCapturedEntryVip(JceCapturedEntry& ent, bool forceClearIfDead) {
    if (!ent.vipLocked) return true;
    void* e = ResolveLiveRegisteredHumanAi(ent.actorId, ent.healthMod);
    if (!e) e = ResolveJceCapturedEnemyIdentity(ent.actorId, ent.healthMod);
    if (!e || !IsReadablePtr(e, 0x15E0)) return false;
    uint8_t restoreVal = ent.origVip;
    if (forceClearIfDead && IsEnemyDead(e)) {
        restoreVal = 0;
    }
    *reinterpret_cast<uint8_t*>(reinterpret_cast<uint8_t*>(e) + 0x15DD) = restoreVal;
    ent.vipLocked = false;
    return true;
}

// Removes the JCE anim-freeze from an actor. Returns false when the actor could not be
// resolved (the caller then queues a deferred restore).
static bool JceUnfreezeEnemyById(uintptr_t actorId, uintptr_t expectedHm = 0) {
    void* liveEnemy = ResolveLiveRegisteredHumanAi(actorId, expectedHm);
    if (!liveEnemy && expectedHm != 0) {
        // Safe identity fallback: the actor may be temporarily evicted from AIManager.
        liveEnemy = ResolveJceCapturedEnemyIdentity(actorId, expectedHm);
    }
    auto it = g_pinnedEnemies.find(actorId);
    if (it != g_pinnedEnemies.end()) {
        if (it->second.animFrozen && liveEnemy && g_fnSetDontApplyAnim) {
            g_fnSetDontApplyAnim(reinterpret_cast<uint8_t*>(liveEnemy) + 0x18, false);
        }
        g_pinnedEnemies.erase(it);
        return liveEnemy != nullptr;
    }
    if (liveEnemy && g_fnSetDontApplyAnim) {
        g_fnSetDontApplyAnim(reinterpret_cast<uint8_t*>(liveEnemy) + 0x18, false);
    }
    return liveEnemy != nullptr;
}

static void JceClearCapturedEnemies(bool restoreLiveActors) {
    if (restoreLiveActors) {
        for (JceCapturedEntry& ent : g_jce.capturedEnemies) {
            const bool unfrozen = JceUnfreezeEnemyById(ent.actorId, ent.healthMod);
            const bool vipOk    = JceReleaseCapturedEntryVip(ent, true);
            if (!unfrozen || !vipOk) {
                JceQueuePendingRestore(ent.actorId, ent.healthMod, ent.origVip, !unfrozen);
            }
        }
    }
    g_jce.capturedEnemies.clear();
}

static void JceReleaseChargeShieldPins(bool restoreLiveActors = true) {
    if (restoreLiveActors) {
        for (const JcePinnedRef& ref : g_jce.chargeShieldPinned) {
            // A target still owned by the JCE settlement list must stay frozen: its own
            // release path (JceClearCapturedEnemies / shatter settlement) handles it.
            bool inSettlement = false;
            for (const JceCapturedEntry& ent : g_jce.capturedEnemies) {
                if (ent.actorId == ref.actorId && ent.healthMod == ref.healthMod) { inSettlement = true; break; }
            }
            if (inSettlement) continue;

            const auto pin = g_pinnedEnemies.find(ref.actorId);
            if (pin != g_pinnedEnemies.end() &&
                (!pin->second.jceOwned || pin->second.healthMod != ref.healthMod)) continue;
            const bool unfrozen = JceUnfreezeEnemyById(ref.actorId, ref.healthMod);
            if (!unfrozen) {
                // Lost contact (temporary AIManager eviction): reuse the existing deferred
                // restore queue. A charge-guard pin never touched m_IsVIP -> restoreVip=false.
                JceQueuePendingRestore(ref.actorId, ref.healthMod, 0, /*needUnfreeze=*/true,
                                       /*restoreVip=*/false);
            }
        }
    }
    g_jce.chargeShieldPinned.clear();
}

void ResetJceStateForLevelChange(bool restoreLiveActors = false) {
    g_audio.StopByTag(kTagJceCharge);
    g_audio.StopByTag(kTagJceVoice);
    g_audio.StopByTag(kTagJceStorm);
    JceClearCapturedEnemies(restoreLiveActors);
    JceReleaseChargeShieldPins(restoreLiveActors);
    g_jce.phase             = JcePhase::Idle;
    g_jce.hasMoveAnchor     = false;
    g_jce.lockedPlayer      = nullptr;
    g_jce.stormHitsDone     = 0;
    g_jce.landingPlayed     = false;
    g_jce.silenceTriggered  = false;
    g_jce.shatterStarted    = false;
    g_jce.shatterExecuted   = false;
    g_jce.shatterLogged     = false;
    g_jce.shatterCursor     = 0;
    g_jce.shatterTargetsHit = 0;
    g_jce.shatterBatchesRun = 0;
    g_jce.shatterDeadPre    = 0;
    g_jce.shatterMissed     = 0;
    g_jce.firstStrikeTargetsHit = 0;
    g_jce.firstStrikeDeadPre = 0;
    g_jce.firstStrikeMissed  = 0;
    g_jce.lastPhase4RecaptureSec = 0.0;
    g_jce.lastPhase5RecaptureSec = 0.0;
    g_jce.prevHoldKeyDown   = false;
    g_jce.pressHoldSec      = 0.0f;
    g_jce.requireRelease    = false;
    g_jce.flashAlpha        = 0.0f;
    g_jce.clickFlash        = 0.0f;
    g_jcePendingRestores.clear();
}

// Captures every hostile HumanAI inside the JCE domain sphere and freezes it.
// Candidate sources are UNIONed so a target that the SpatialManager sphere query misses (over-budget
// result set, actor not yet in the spatial hash, ...) is still picked up through AIManager's own
// registered-AI vectors:
//   Source 1: SpatialManager::Sphere query (hits.data / hits.count)
//   Source 2: AIManager registered-AI vectors (+0x178 master, +0x1A8 / +0x190 active)
// The union is deduplicated before the (expensive, UAF-sensitive) live-resolution pass.
static void JceCaptureAndFreezeInSphere(void* player, double nowSec, float pinDurSec, bool logDiag = false) {
    void* sm = GetSpatialMgr();
    if (!sm || !g_fnSpatialSphere || !IsValidPtr(player)) return;

    float r = g_cfg.jceAttackRadius;
    float sph[4] = {g_jce.originWorld.x, g_jce.originWorld.y + 1.0f, g_jce.originWorld.z, r * r};

    std::vector<uintptr_t> cands;
    cands.reserve(256);

    // --- Source 1: SpatialManager sphere query ---
    uint32_t spatialHits = 0;
    {
        TtlPtrVec hits{};
        g_fnSpatialSphere(sm, 0, sph, &hits);
        if (IsValidPtr(hits.data) && hits.count > 0) {
            spatialHits = hits.count;
            // Never drop the whole query any more: iterate up to 4096 entries even when the result set
            // is over budget (the old code silently discarded everything at >= 2048 hits).
            const uint32_t n = std::min<uint32_t>(hits.count, 4096u);
            for (uint32_t i = 0; i < n; ++i) {
                cands.push_back(reinterpret_cast<uintptr_t>(hits.data[i]));
            }
        }
        FreeTtlVec(hits);
    }

    // --- Source 2: AIManager registered-AI vectors (same guards as ResolveLiveRegisteredHumanAi) ---
    uint32_t vec178 = 0, vec1A8 = 0, vec190 = 0;
    if (IsReadablePtr(sm, 0x1C0)) {
        auto appendAiVec = [&](size_t dataOff, size_t cntOff, uint32_t& counter) {
            const uint32_t cnt = *reinterpret_cast<const uint32_t*>(
                reinterpret_cast<const uint8_t*>(sm) + cntOff);
            if (cnt == 0 || cnt > 4096) return;
            const uintptr_t* arr = *reinterpret_cast<const uintptr_t* const*>(
                reinterpret_cast<const uint8_t*>(sm) + dataOff);
            if (!IsReadablePtr(arr, static_cast<size_t>(cnt) * sizeof(uintptr_t))) return;
            counter = cnt;
            for (uint32_t i = 0; i < cnt; ++i) {
                cands.push_back(arr[i]);
            }
        };
        appendAiVec(0x178, 0x180, vec178);
        appendAiVec(0x1A8, 0x1B0, vec1A8);
        appendAiVec(0x190, 0x198, vec190);
    }

    // Deduplicate the union before running the live-resolution / capture pass.
    std::sort(cands.begin(), cands.end());
    cands.erase(std::unique(cands.begin(), cands.end()), cands.end());
    const size_t uniqueCands = cands.size();

    uint32_t rejNotLive = 0, rejDead = 0, rejNotHostile = 0, rejRange = 0, rejDy = 0;
    size_t captured = 0;

    for (uintptr_t eid : cands) {
        void* e = ResolveLiveRegisteredHumanAi(eid);
        if (!e) { ++rejNotLive; continue; }
        if (e == player) { ++rejNotLive; continue; }
        if (IsEnemyDead(e)) { ++rejDead; continue; }
        if (!IsHostileToPlayer(player, e)) { ++rejNotHostile; continue; }
        Vec3 ep{};
        if (!GetActorPos(e, ep)) { ++rejNotLive; continue; }
        float dx = ep.x - g_jce.originWorld.x;
        float dy = ep.y - g_jce.originWorld.y;
        float dz = ep.z - g_jce.originWorld.z;
        float distSq = dx * dx + dz * dz;
        if (distSq > (r * r)) { ++rejRange; continue; }
        if (std::fabs(dy) > 8.0f) { ++rejDy; continue; }

        const uintptr_t hm = SafeReadHealthModPtr(e);
        bool already = false;
        bool alreadyShattered = false;
        for (JceCapturedEntry& prev : g_jce.capturedEnemies) {
            if (prev.actorId == eid && prev.healthMod == hm) {
                prev.distSq = distSq;
                already = true;
                alreadyShattered = prev.shattered;
                break;
            }
        }
        if (alreadyShattered) continue;
        if (!already) {
            // Layer 2: lock native HumanAI::m_IsVIP (+0x15DD = 1) during JCE domain so AIManager's
            // 28-AI pool cap & relevance decay cannot evict frozen targets mid-sheath!
            uint8_t origVip = 0;
            bool vipApplied = false;
            if (IsReadablePtr(e, 0x15E0)) {
                auto* vipByte = reinterpret_cast<uint8_t*>(e) + 0x15DD;
                origVip = *vipByte;
                *vipByte = 1;
                vipApplied = true;
            }
            g_jce.capturedEnemies.push_back({eid, hm, distSq, origVip, vipApplied, false, -1.0, false});
            // Supplemental capture: a NEW target joins the settlement, so the Phase 5 exit must not
            // fire before this target got its own first hit and its own finisher.
            g_jce.shatterExecuted = false;
        }
        // Pin (freeze only — the JCE never deals damage outside the Phase 5 settlement).
        // jceOwned=true keeps the pin alive across a temporary AIManager eviction.
        ApplyPinOrPull(e, nowSec, pinDurSec, false, {}, /*jceOwned=*/true);
        ++captured;
    }

    if (logDiag) {
        YAMATO_TRACE("JCE CaptureDiag: r=%.1fm spatial=%u aiVec=(%u,%u,%u) uniq=%zu captured=%zu rej(notLive=%u dead=%u notHost=%u range=%u dy=%u)",
               r, spatialHits, vec178, vec1A8, vec190, uniqueCands, captured,
               rejNotLive, rejDead, rejNotHostile, rejRange, rejDy);
    }
}

// Initial shockwave push on entering ChargeDomain: shoves close-range zombies out of grab/interrupt range
static void JceChargeKnockbackPulse(void* player) {
    void* sm = GetSpatialMgr();
    if (!sm || !g_fnSpatialSphere || !IsValidPtr(player)) return;

    constexpr float kPushR = 4.2f;
    float sph[4] = {g_jce.originWorld.x, g_jce.originWorld.y + 1.0f, g_jce.originWorld.z, kPushR * kPushR};
    TtlPtrVec hits{};
    g_fnSpatialSphere(sm, 0, sph, &hits);

    // Never discard the whole query on a large result set: cap the iteration instead.
    if (IsValidPtr(hits.data) && hits.count > 0) {
        const uint32_t n = std::min<uint32_t>(hits.count, 4096u);
        for (uint32_t i = 0; i < n; ++i) {
            void* e = ResolveLiveRegisteredHumanAi(reinterpret_cast<uintptr_t>(hits.data[i]));
            if (!e || e == player || IsEnemyDead(e) || !IsHostileToPlayer(player, e)) {
                continue;
            }
            Vec3 ep{};
            if (!GetActorPos(e, ep)) continue;
            Vec3 diff = {ep.x - g_jce.originWorld.x, 0.0f, ep.z - g_jce.originWorld.z};
            float distSq = diff.x * diff.x + diff.z * diff.z;
            if (distSq > kPushR * kPushR || std::fabs(ep.y - g_jce.originWorld.y) > 3.5f) continue;

            Vec3 dir = (distSq > 1e-4f) ? VNorm(diff) : Vec3{1.0f, 0.0f, 0.0f};
            ApplyActorImpulse(e, {dir.x * 11.0f, 1.6f, dir.z * 11.0f});
        }
    }
    FreeTtlVec(hits);
}

// Continuous anti-grab/anti-pounce aura for the whole JCE timeline (ChargeDomain through Recover).
// Radius 7m: a Night Walker pounce can start from up to 6m away. It only installs a short
// 0.30s stasis pin (chargeShieldPinned is an independent list): it never pre-captures, never
// touches m_IsVIP and never joins the Phase 5 damage/settlement list.
static void JceChargeProximityGuard(void* player, double nowSec) {
    void* sm = GetSpatialMgr();
    if (!sm || !g_fnSpatialSphere || !IsValidPtr(player)) return;

    constexpr float kGuardR = 7.0f;
    float sph[4] = {g_jce.originWorld.x, g_jce.originWorld.y + 1.0f, g_jce.originWorld.z, kGuardR * kGuardR};
    TtlPtrVec hits{};
    g_fnSpatialSphere(sm, 0, sph, &hits);

    // Never discard the whole query on a large result set: cap the iteration instead.
    if (IsValidPtr(hits.data) && hits.count > 0) {
        const uint32_t n = std::min<uint32_t>(hits.count, 4096u);
        for (uint32_t i = 0; i < n; ++i) {
            const uintptr_t eid = reinterpret_cast<uintptr_t>(hits.data[i]);
            void* e = ResolveLiveRegisteredHumanAi(eid);
            if (!e || e == player || IsEnemyDead(e) || !IsHostileToPlayer(player, e)) {
                continue;
            }
            Vec3 ep{};
            if (!GetActorPos(e, ep)) continue;
            float dx = ep.x - g_jce.originWorld.x;
            float dy = ep.y - g_jce.originWorld.y;
            float dz = ep.z - g_jce.originWorld.z;
            if ((dx * dx + dz * dz) > (kGuardR * kGuardR) || std::fabs(dy) > 3.0f) continue;

            const uintptr_t hm = SafeReadHealthModPtr(e);
            if (!hm || ResolveLiveRegisteredHumanAi(eid, hm) != e) continue; // keep the identity check
            // A target already owned by the JCE settlement list (captured/settled) is never
            // re-frozen here: the settlement pin is authoritative and the damage list stays untouched.
            bool inSettlement = false;
            for (const JceCapturedEntry& ent : g_jce.capturedEnemies) {
                if (ent.actorId == eid && ent.healthMod == hm) { inSettlement = true; break; }
            }
            if (inSettlement) continue;

            bool already = false;
            for (const JcePinnedRef& prev : g_jce.chargeShieldPinned) {
                if (prev.actorId == eid && prev.healthMod == hm) { already = true; break; }
            }
            const auto pin = g_pinnedEnemies.find(eid);
            if (pin != g_pinnedEnemies.end() &&
                (!already || !pin->second.jceOwned || pin->second.healthMod != hm)) continue;
            if (!already) {
                g_jce.chargeShieldPinned.push_back({eid, hm});
            }
            // Brief 0.30s stasis barrier prevents zombie Grab QTE & melee interruption without permanently freezing
            ApplyPinOrPull(e, nowSec, 0.30f, false, {}, /*jceOwned=*/true);
        }
    }
    FreeTtlVec(hits);
}

// Phase 3 storm tick — CAPTURE ONLY.
// The 8 slash hits keep their full visual / SFX / camera演出 (they are driven by the phase
// timeline inside yamato_jce_vfx.cpp) and the tick still performs the re-capture, but the
// storm no longer deals ANY damage and no longer locks the target at 1.5 HP: every captured
// zombie is settled exactly once, in Phase 5, with the combined total damage multiplier.
static void JceApplyStormTickCaptureOnly(void* player, double nowSec) {
    JceCaptureAndFreezeInSphere(player, nowSec, kJcePinDurPhase3, /*logDiag=*/false);
}

// Layer 3: Micro-batched inner-to-outer shatter wave.
//
// Both the additional shatter-onset hit and the retained original finisher use this exact
// native settlement helper, with the same combined damage multiplier and zero extra DT reward.
// The two queues are independent and BOTH run every frame: a target leaves the first queue as
// soon as its own first hit landed, and its finisher is released kJceShatterFinalDelaySec
// (0.15s) later through the per-target timestamp (ent.firstStrikeSec). The final flush waives
// that delay so that nothing survives the cinematic.
//
// Per-target rules:
//   * first hit -> slash only, no ragdoll push and no launch: the victim stays inside the JCE
//                  sphere and takes the same damage as the finisher.
//   * finisher  -> unchanged: the original unfreeze -> ragdoll -> cut -> VIP release sequence
//                  and the original force (g_cfg.jceFinisherForce).
//   * a target that cannot be resolved right now (temporary AIManager eviction) or whose cut
//     did not land stays PENDING and is retried on the next frame. A single stale target never
//     blocks the other targets of its queue; only the final flush gives up on it.
static bool JceExecuteShatterSettlementBatch(void* wmc, void* player, bool finalStrike,
                                             size_t maxLiveTargets, bool finalFlush,
                                             double nowSec) {
    // Revalidate both external pointers at every batch boundary. Every per-target operation
    // below also uses the existing registry / identity-checked fallback instead of stale refs.
    if (!IsValidPtr(wmc) || !IsValidPtr(player)) {
        JceClearCapturedEnemies(true);
        if (finalStrike) g_jce.shatterExecuted = true;
        return true;
    }

    const float totalDmgMul = g_cfg.jceStormTotalDmgMul + g_cfg.jceFinisherDmgMul;
    size_t processedLive = 0;
    bool batchDidWork = false;

    for (JceCapturedEntry& ent : g_jce.capturedEnemies) {
        if (processedLive >= maxLiveTargets) break;
        bool& strikeDone = finalStrike ? ent.shattered : ent.firstStrikeDone;
        if (strikeDone) continue;

        if (finalStrike) {
            // A finisher needs this target's OWN landed first hit ...
            if (!ent.firstStrikeDone) continue;
            // ... and must stay kJceShatterFinalDelaySec behind it. The final flush waives both
            // conditions so that nothing survives the cinematic.
            if (!finalFlush) {
                if (ent.firstStrikeSec < 0.0) continue;
                if ((nowSec - ent.firstStrikeSec) < kJceShatterFinalDelaySec) continue;
            }
        }

        // The registry is authoritative; the fallback repeats full pointer/vtable/health-module
        // identity validation for temporarily evicted actors. No persistent enemy pointer is used.
        void* e = ResolveLiveRegisteredHumanAi(ent.actorId, ent.healthMod);
        if (!e) e = ResolveJceCapturedEnemyFallback(ent.actorId, ent.healthMod);

        if (!e) {
            // Temporarily evicted from AIManager: keep the entry PENDING and retry it on the
            // next frame. A single stale target never blocks the other targets of this queue.
            if (finalFlush) {
                strikeDone = true;
                ++(finalStrike ? g_jce.shatterMissed : g_jce.firstStrikeMissed);
                batchDidWork = true;
                // The first pass must never unfreeze a live survivor or end its VIP protection.
                if (finalStrike) {
                    JceUnfreezeEnemyById(ent.actorId, ent.healthMod);
                    if (!JceReleaseCapturedEntryVip(ent, true)) {
                        JceQueuePendingRestore(ent.actorId, ent.healthMod, ent.origVip, true);
                    }
                }
            }
            continue;
        }

        if (IsEnemyDead(e)) {
            // Includes targets killed by the additional first hit: no duplicate damage or reward.
            strikeDone = true;
            ++(finalStrike ? g_jce.shatterDeadPre : g_jce.firstStrikeDeadPre);
            batchDidWork = true;
            if (finalStrike) {
                JceUnfreezeEnemyById(ent.actorId, ent.healthMod);
                if (!JceReleaseCapturedEntryVip(ent, true)) {
                    JceQueuePendingRestore(ent.actorId, ent.healthMod, ent.origVip, false);
                }
            } else if (ent.firstStrikeSec < 0.0) {
                // Already dead before the first hit: stamp the entry so the finisher queue is
                // not held back by the 0.15s gate (it only has to retire the corpse).
                ent.firstStrikeSec = nowSec;
            }
            continue;
        }

        if (finalStrike) {
            // Retain the original final-hit ragdoll blend. The first-hit queue deliberately skips this.
            JceUnfreezeEnemyById(ent.actorId, ent.healthMod);
        }
        // First hit: slash only (triggerRagdoll=false + zero force) -> the victim is NOT
        // launched out of the JCE sphere and takes the same damage as the finisher.
        // Finisher: unchanged, the original ragdoll blend and the original force.
        // The JCE sphere has no per-target landing point (the victim is frozen inside the
        // sphere), so no armor hit point is passed and the armor redirect uses the chest.
        const bool applied = finalStrike
            ? ApplyCustomCutToEnemy(g_jce.styleCast, wmc, player, e, totalDmgMul, false, 0.0f,
                                    true, g_cfg.jceFinisherForce, 115.0f,
                                    g_jce.originWorld, 0.0f,
                                    ent.healthMod, /*allowUnregisteredFallback=*/true)
            : ApplyCustomCutToEnemy(g_jce.styleCast, wmc, player, e, totalDmgMul, false, 0.0f,
                                    false, 0.0f, 0.0f,
                                    g_jce.originWorld, 0.0f,
                                    ent.healthMod, /*allowUnregisteredFallback=*/true);
        if (!applied) {
            // The cut did not land (the actor vanished mid-cut): stay PENDING and retry it on the
            // next frame. Only the final flush gives up on this target.
            if (finalFlush) {
                strikeDone = true;
                ++(finalStrike ? g_jce.shatterMissed : g_jce.firstStrikeMissed);
                batchDidWork = true;
                if (finalStrike && !JceReleaseCapturedEntryVip(ent, true)) {
                    JceQueuePendingRestore(ent.actorId, ent.healthMod, ent.origVip, false);
                }
            }
            continue;
        }
        strikeDone = true;                        // A landed cut retires this queue for this target.
        if (!finalStrike) ent.firstStrikeSec = nowSec; // releases the finisher of this target
        ++processedLive;
        batchDidWork = true;
        ++(finalStrike ? g_jce.shatterTargetsHit : g_jce.firstStrikeTargetsHit);

        if (finalStrike) {
            if (!JceReleaseCapturedEntryVip(ent, true)) {
                JceQueuePendingRestore(ent.actorId, ent.healthMod, ent.origVip, false);
            }
        } else {
            // Re-resolve after the native cut (it may have destroyed the actor). Only a live
            // survivor is pinned again, extending the existing JCE pin through the final pass.
            void* survivor = ResolveLiveRegisteredHumanAi(ent.actorId, ent.healthMod);
            if (!survivor) survivor = ResolveJceCapturedEnemyFallback(ent.actorId, ent.healthMod);
            if (survivor && !IsEnemyDead(survivor)) {
                ApplyPinOrPull(survivor, nowSec, kJcePinDurPhase5, false, {}, /*jceOwned=*/true);
            }
        }
    }

    if (batchDidWork) ++g_jce.shatterBatchesRun;

    // The queue is only drained when EVERY entry retired (landed cut, confirmed death or the
    // final flush). A pending entry keeps the JCE alive so it can still be retried.
    for (const JceCapturedEntry& ent : g_jce.capturedEnemies) {
        if (finalStrike ? !ent.shattered : !ent.firstStrikeDone) return false;
    }
    if (finalStrike) {
        // The finisher queue drained: the Phase 5 exit may fire now. A later supplemental
        // capture clears the flag again (see JceCaptureAndFreezeInSphere).
        g_jce.shatterExecuted = true;
        if (!g_jce.shatterLogged) {
            g_jce.shatterLogged = true;
            YAMATO_TRACE("JCE Phase 5 DOUBLE SHATTER EXECUTED: first(targets=%d deadPre=%d missed=%d) final(targets=%d deadPre=%d missed=%d) captured=%zu batches=%d origin=(%.1f,%.1f,%.1f) r=%.1fm dmgMulPerHit=%.1fx (storm=%.1fx+finisher=%.1fx)",
                   g_jce.firstStrikeTargetsHit, g_jce.firstStrikeDeadPre, g_jce.firstStrikeMissed,
                   g_jce.shatterTargetsHit, g_jce.shatterDeadPre, g_jce.shatterMissed,
                   g_jce.capturedEnemies.size(), g_jce.shatterBatchesRun,
                   g_jce.originWorld.x, g_jce.originWorld.y, g_jce.originWorld.z,
                   g_cfg.jceAttackRadius, totalDmgMul,
                   g_cfg.jceStormTotalDmgMul, g_cfg.jceFinisherDmgMul);
        }
    }
    return true;
}

void UpdateJudgementCutEnd(void* wmc, void* player, double nowSec, float dt,
                           bool holdingYamato, bool menuActive, bool appActive) {
    g_jce.flashAlpha = std::max(0.0f, g_jce.flashAlpha - dt * 2.8f);
    g_jce.clickFlash = std::max(0.0f, g_jce.clickFlash - dt * 3.6f);

    if (!IsValidPtr(player)) {
        if (g_jce.phase != JcePhase::Idle) ResetJceStateForLevelChange(true);
        return;
    }

    // Deferred restore of m_IsVIP / anim-freeze for actors that were still unresolvable when
    // the JCE ended (AIManager eviction gap). Runs every frame, independent of the phase.
    JceFlushPendingRestores(nowSec);

    int vk = (g_cfg.jceHoldKeyVK > 0) ? g_cfg.jceHoldKeyVK : 0x5A;
    bool holdDown = appActive && !menuActive && holdingYamato && ((GetAsyncKeyState(vk) & 0x8000) != 0);
    g_jce.prevHoldKeyDown = holdDown;

    // Abort Phase 1 charge cleanly if player unequipped, opened menu, or released Z early
    if (g_jce.phase == JcePhase::ChargeDomain) {
        if (!holdDown) {
            g_audio.StopByTag(kTagJceCharge);
            g_audio.StopByTag(kTagJceVoice);
            JceReleaseChargeShieldPins(true);
            g_jce.phase         = JcePhase::Idle;
            g_jce.hasMoveAnchor = false;
            g_jce.lockedPlayer  = nullptr;
            g_jce.pressHoldSec  = 0.0f;
            YAMATO_TRACE("JCE ChargeDomain canceled early (el=%.2fs < %.2fs)",
                   nowSec - g_jce.phaseStartSec, g_cfg.jceChargeSec);
            return;
        }
        JceEnforcePlayerMoveLock(player);
        if (g_jce.hasMoveAnchor) {
            g_jce.originWorld = g_jce.moveAnchorPos;
        } else {
            Vec3 pPos{};
            if (GetActorPos(player, pPos)) {
                g_jce.originWorld = pPos;
            }
        }
        double el = nowSec - g_jce.phaseStartSec;
        // No 0.18s gap: the guard is active from the very first frame after the KnockbackPulse.
        JceChargeProximityGuard(player, nowSec);
        if (el >= static_cast<double>(g_cfg.jceChargeSec)) {
            // Auto-release into locked Phase 2..6 cinematic! Consume full 10 DT runes.
            g_state.dtCurrentRunes = 0.0f;
            g_state.dtFlashTimer   = 1.0f;
            g_audio.StopByTag(kTagJceCharge);

            JceClearCapturedEnemies(true);
            JceReleaseChargeShieldPins(true);
            g_jce.phase             = JcePhase::BurstVoid;
            g_jce.phaseStartSec     = nowSec;
            g_jce.stormHitsDone     = 0;
            g_jce.landingPlayed     = false;
            g_jce.silenceTriggered  = false;
            g_jce.shatterStarted    = false;
            g_jce.shatterExecuted   = false;
            g_jce.shatterLogged     = false;
            g_jce.shatterCursor     = 0;
            g_jce.shatterTargetsHit = 0;
            g_jce.shatterBatchesRun = 0;
            g_jce.shatterDeadPre    = 0;
            g_jce.shatterMissed     = 0;
            g_jce.firstStrikeTargetsHit = 0;
            g_jce.firstStrikeDeadPre = 0;
            g_jce.firstStrikeMissed  = 0;
            g_jce.lastPhase4RecaptureSec = 0.0;
            g_jce.lastPhase5RecaptureSec = 0.0;
            g_jce.flashAlpha        = 1.0f;

            PlaySfx(g_sfx.jceBurstStart, 1.0f, 1.0f, kTagJceStorm);
            PlaySfx(g_sfx.jceDashVanish, 0.92f, 1.0f, kTagJceStorm);
            PlaySfx(g_sfx.jceDarkVoid,   0.95f, 1.0f, kTagJceStorm);
            // Phase 2 Burst Lock: capture with diagnostics ON (one concise CaptureDiag line).
            // The pin must still hold when Phase 5 settles (~4.0s later) -> kJcePinDurPhase2.
            JceCaptureAndFreezeInSphere(player, nowSec, kJcePinDurPhase2, /*logDiag=*/true);
            YAMATO_TRACE("JCE Phase 2 BURST LOCKED: consumed 10 DT, captured=%zu (VIP-locked) origin=(%.1f,%.1f,%.1f)",
                   g_jce.capturedEnemies.size(), g_jce.originWorld.x, g_jce.originWorld.y, g_jce.originWorld.z);
        }
        return;
    }

    // Idle -> Phase 1 start only after continuous Z hold passes anti-tap PressDelaySec filter (no voice/VFX on quick taps!)
    if (g_jce.phase == JcePhase::Idle) {
        if (!holdDown) {
            g_jce.pressHoldSec   = 0.0f;
            g_jce.requireRelease = false;
            return;
        }
        if (g_jce.requireRelease || !holdingYamato || menuActive) {
            g_jce.pressHoldSec = 0.0f;
            return;
        }
        bool maxOk = (g_cfg.dtMaxRunes >= static_cast<int>(std::round(g_cfg.jceRequiredDtRunes)));
        bool dtOk  = (g_state.dtCurrentRunes + 0.01f >= g_cfg.jceRequiredDtRunes);
        if (!maxOk || !dtOk) {
            g_jce.pressHoldSec = 0.0f;
            return;
        }

        g_jce.pressHoldSec += dt;
        if (g_jce.pressHoldSec < g_cfg.jcePressDelaySec) {
            return;
        }

        Vec3 pPos{};
        if (!GetActorPos(player, pPos)) return;

        JceClearCapturedEnemies(true);
        JceReleaseChargeShieldPins(true);
        g_jce.phase             = JcePhase::ChargeDomain;
        g_jce.styleCast = g_style.begin(StyleMove::End);
        g_jce.startSec          = nowSec;
        g_jce.phaseStartSec     = nowSec;
        g_jce.originWorld       = pPos;
        g_jce.moveAnchorPos     = pPos;
        g_jce.hasMoveAnchor     = true;
        g_jce.lockedPlayer      = player;
        g_jce.seed              = static_cast<uint32_t>(GetTickCount64() ^ 0xA53C9E17ULL);
        g_jce.pressHoldSec      = 0.0f;
        g_jce.requireRelease    = true;
        g_jce.shatterStarted    = false;
        g_jce.shatterExecuted   = false;
        g_jce.shatterLogged     = false;
        g_jce.shatterCursor     = 0;
        g_jce.shatterTargetsHit = 0;
        g_jce.shatterBatchesRun = 0;
        g_jce.shatterDeadPre    = 0;
        g_jce.shatterMissed     = 0;
        g_jce.firstStrikeTargetsHit = 0;
        g_jce.firstStrikeDeadPre = 0;
        g_jce.firstStrikeMissed  = 0;
        g_jce.lastPhase4RecaptureSec = 0.0;
        g_jce.lastPhase5RecaptureSec = 0.0;
        g_jce.flashAlpha        = 0.85f;
        g_jce.clickFlash        = 0.0f;

        // Anchor player movement immediately and repel nearby zombies upon starting voice/charge!
        JceEnforcePlayerMoveLock(player);
        JceChargeKnockbackPulse(player);
        // First frame: immediately follow the pulse with the 7m guard (no 0.18s window).
        JceChargeProximityGuard(player, nowSec);

        PlaySfx(g_sfx.jceChargeStart,   1.0f, 1.0f, kTagJceCharge);
        PlaySfx(g_sfx.jceChargeLoop,    0.78f, 1.0f, kTagJceCharge);
        PlaySfx(g_sfx.jceVoYouShallDie, 1.0f, 1.0f, kTagJceVoice);
        YAMATO_TRACE("JCE Phase 1 CHARGE START: origin=(%.1f,%.1f,%.1f) dt=%.2f/%d pressDelay=%.2fs",
               pPos.x, pPos.y, pPos.z, g_state.dtCurrentRunes, g_cfg.dtMaxRunes, g_cfg.jcePressDelaySec);
        return;
    }

    // Locked cinematic timeline: Phase 2 -> 3 -> 4 -> 5 -> 6 -> Idle
    if (IsJcePlayerMoveLocked()) {
        JceEnforcePlayerMoveLock(player);
    }
    const double el = nowSec - g_jce.phaseStartSec;
    constexpr double kDurP2 = 0.50;
    constexpr double kDurP3 = 1.23;
    constexpr double kDurP4 = 1.53;
    constexpr double kDurP5 = 0.75;
    constexpr double kDurP6 = 0.40;

    if (g_jce.phase == JcePhase::BurstVoid) {
        if (el >= kDurP2) {
            g_jce.phase         = JcePhase::SlashStorm;
            g_jce.phaseStartSec = nowSec;
            g_jce.stormHitsDone = 0;
            g_jce.landingPlayed = false;
            PlaySfx(g_sfx.jceSlashStorm, 1.0f, 1.0f, kTagJceStorm);
        }
    } else if (g_jce.phase == JcePhase::SlashStorm) {
        int nHits = std::max(1, g_cfg.jceStormHits);
        double stepSec = (kDurP3 - 0.16) / static_cast<double>(nHits);
        while (g_jce.stormHitsDone < nHits && el >= 0.08 + stepSec * static_cast<double>(g_jce.stormHitsDone)) {
            ++g_jce.stormHitsDone;
            // Visual / SFX / camera演出 is driven by the phase timeline in yamato_jce_vfx.cpp;
            // this tick only re-captures (freeze) — NO damage, NO 1.5 HP lock any more.
            JceApplyStormTickCaptureOnly(player, nowSec);
        }
        if (!g_jce.landingPlayed && el >= 1.05) {
            g_jce.landingPlayed = true;
            PlaySfx(g_sfx.jceLandingSpark, 0.90f, 1.0f, kTagJceStorm);
        }
        if (el >= kDurP3) {
            g_jce.phase            = JcePhase::FreezeSheath;
            g_jce.phaseStartSec    = nowSec;
            g_jce.silenceTriggered = false;
            g_jce.lastPhase4RecaptureSec = nowSec;
        }
    } else if (g_jce.phase == JcePhase::FreezeSheath) {
        // Throttled re-capture (every 0.10s) — closes the multi-second capture gap of the old
        // Phase 3/4 behaviour: zombies that walked into the domain or that were just promoted
        // into the active AI pool are frozen (and therefore added to the final settlement
        // list) instead of surviving the cinematic. Freeze only — never any damage here.
        if ((nowSec - g_jce.lastPhase4RecaptureSec) >= kJcePhase4RecaptureIntervalSec) {
            g_jce.lastPhase4RecaptureSec = nowSec;
            JceCaptureAndFreezeInSphere(player, nowSec, kJcePinDurPhase4, /*logDiag=*/false);
        }
        // Last 0.65s of Phase 4: stop mod SFX loops for dramatic pre-click silence
        if (!g_jce.silenceTriggered && el >= (kDurP4 - 0.65)) {
            g_jce.silenceTriggered = true;
            g_audio.StopByTag(kTagJceStorm);
            g_audio.StopByTag(kTagJceCharge);
        }
        if (el >= kDurP4) {
            g_jce.phase             = JcePhase::ShatterFin;
            g_jce.phaseStartSec     = nowSec;
            g_jce.shatterStarted    = false;
            g_jce.shatterExecuted   = false;
            g_jce.shatterLogged     = false;
            g_jce.shatterCursor     = 0;
            g_jce.shatterTargetsHit = 0;
            g_jce.shatterBatchesRun = 0;
            g_jce.shatterDeadPre    = 0;
            g_jce.shatterMissed     = 0;
            g_jce.firstStrikeTargetsHit = 0;
            g_jce.firstStrikeDeadPre = 0;
            g_jce.firstStrikeMissed  = 0;
            g_jce.lastPhase5RecaptureSec = nowSec;
            g_jce.clickFlash        = 1.0f;
            // JCE draws its own glint. Do not stack the ordinary JC lens ring.
            PlaySfx(g_sfx.jceSheathClick, 1.0f);
            // FINAL capture sweep at the very instant Phase 5 starts: everything that walked
            // into the domain during Phase 4 (or was just re-activated in the 28-AI pool) is
            // frozen and joins the one-shot settlement list before the shatter starts.
            JceCaptureAndFreezeInSphere(player, nowSec, kJcePinDurPhase5, /*logDiag=*/false);
        }
    } else if (g_jce.phase == JcePhase::ShatterFin) {
        if (!g_jce.shatterStarted && el >= 0.060) {
            g_jce.shatterStarted    = true;
            g_jce.shatterLogged     = false;
            g_jce.shatterCursor     = 0;
            g_jce.shatterTargetsHit = 0;
            g_jce.shatterBatchesRun = 0;
            g_jce.shatterDeadPre    = 0;
            g_jce.shatterMissed     = 0;
            g_jce.firstStrikeTargetsHit = 0;
            g_jce.firstStrikeDeadPre = 0;
            g_jce.firstStrikeMissed  = 0;
            g_jce.hasMoveAnchor     = false; // Release player movement lock immediately upon shatter onset!
            g_jce.lockedPlayer      = nullptr;
            g_jce.flashAlpha        = 0.92f;
            PlaySfx(g_sfx.jceGlassCrack, 0.95f);
            PlaySfx(g_sfx.jceShatterFin, 1.0f);
            // Sort inner-to-outer so the micro-batch wave shatters radially from Vergil's position
            std::sort(g_jce.capturedEnemies.begin(), g_jce.capturedEnemies.end(),
                      [](const JceCapturedEntry& a, const JceCapturedEntry& b) {
                          return a.distSq < b.distSq;
                      });
        }
        if (g_jce.shatterStarted) {
            // While the shatter wave is running, the surrounding zombies keep dying and free
            // 28-AI slots; the engine promotes fresh zombies from the Crowd pool into the
            // active AI set. In the last 0.35s of Phase 5 a throttled re-capture (every
            // 0.15s) picks those up as well. Strictly bounded to el < kDurP5 so the cinematic
            // can never be stretched indefinitely.
            if (el >= (kDurP5 - kJceP5RecaptureWindowSec) && el < kDurP5) {
                if ((nowSec - g_jce.lastPhase5RecaptureSec) >= kJceP5RecaptureIntervalSec) {
                    g_jce.lastPhase5RecaptureSec = nowSec;
                    JceCaptureAndFreezeInSphere(player, nowSec, kJcePinDurPhase5, /*logDiag=*/false);
                }
            }
            // Both settlement queues run EVERY frame: the finisher of a target is released by its
            // own 0.15s gap after its successful first hit, so neither queue has to wait for the
            // other one to drain. The first queue always runs before the finisher queue, so the
            // final flush of the first queue can still release the finisher in the same frame.
            // finalFlush allows both bounded queues to drain on one low-FPS frame, in order.
            const bool graceOver = (el >= (kDurP5 + kJceShatterGraceSec));
            const size_t budget = graceOver ? static_cast<size_t>(-1) : kJceShatterBatchPerFrame;
            JceExecuteShatterSettlementBatch(
                wmc, player, /*finalStrike=*/false, budget, graceOver, nowSec);
            JceExecuteShatterSettlementBatch(
                wmc, player, /*finalStrike=*/true, budget, graceOver, nowSec);
        }
        if (el >= kDurP5 && g_jce.shatterExecuted) {
            g_jce.phase         = JcePhase::Recover;
            g_jce.phaseStartSec = nowSec;
        }
    } else if (g_jce.phase == JcePhase::Recover) {
        if (el >= kDurP6) {
            g_jce.phase = JcePhase::Idle;
            JceReleaseChargeShieldPins(true);
            JceClearCapturedEnemies(true);
        }
    }

    // P2..Recover: keep the 7m anti-grab/anti-pounce guard live every frame (includes
    // BurstVoid and ShatterFin; it stays on through Recover until the phase is back to Idle).
    if (g_jce.phase != JcePhase::Idle && g_jce.phase != JcePhase::ChargeDomain) {
        JceChargeProximityGuard(player, nowSec);
    }
}

JceRenderState BuildJceRenderState(double nowSec) {
    JceRenderState st{};
    st.phase        = g_jce.phase;
    st.originWorld  = g_jce.originWorld;
    st.attackRadius = g_cfg.jceAttackRadius;
    st.fieldRadius  = g_cfg.jceFieldRadius;
    st.seed         = g_jce.seed;
    st.flashAlpha   = g_jce.flashAlpha;
    st.clickFlash   = g_jce.clickFlash;
    if (g_jce.phase == JcePhase::Idle) return st;

    double dur = 1.0;
    switch (g_jce.phase) {
        case JcePhase::ChargeDomain: dur = static_cast<double>(g_cfg.jceChargeSec); break;
        case JcePhase::BurstVoid:    dur = 0.50; break;
        case JcePhase::SlashStorm:   dur = 1.23; break;
        case JcePhase::FreezeSheath: dur = 1.53; break;
        case JcePhase::ShatterFin:   dur = 0.75; break;
        case JcePhase::Recover:      dur = 0.40; break;
        default: dur = 1.0; break;
    }
    double pEl = std::max(0.0, nowSec - g_jce.phaseStartSec);
    st.phaseElSec = static_cast<float>(pEl);
    st.totalElSec = static_cast<float>(std::max(0.0, nowSec - g_jce.startSec));
    st.phaseT     = static_cast<float>(std::max(0.0, std::min(1.0, pEl / std::max(0.05, dur))));
    return st;
}

// =========================================================================
// Hard Lock-On & DMC5 ui1008 Enemy_HP_Target_V2 Tracker
// =========================================================================
struct LockOnTracker {
    void*     target            = nullptr;
    uintptr_t targetHm          = 0;
    void*     recentTarget      = nullptr;
    uintptr_t recentTargetHm    = 0;
    double    recentTargetSec   = 0.0;
    double    lockedAtSec       = 0.0;
    double    lastLosOkSec      = 0.0;
    float     lastRatio         = 1.0f;
    float     displayRatio      = 1.0f;
    float     trailRatio        = 1.0f;
    double    lastDamagedSec    = 0.0;
    double    whiteFlashUntil   = 0.0;
    bool      shiftHeld         = false;
    bool      prevSwitchKeyDown = false;
    bool      inputGateActive   = false;
    bool      pendingCycle      = false;
    double    prevPostCamSec    = 0.0;
    bool      wasRingActive     = false;
    bool      hasFadeOut        = false;
    bool      fadeOutFromDeath  = false;
    double    fadeOutStartSec   = 0.0;
    Vec3      lastChestPos      = {0.0f, 0.0f, 0.0f};
    float     fadeOutHpRatio    = 1.0f;
} g_lock;

inline void* ResolveLiveLockTarget() {
    if (!g_lock.target) return nullptr;
    void* live = ResolveLiveRegisteredHumanAi(reinterpret_cast<uintptr_t>(g_lock.target), g_lock.targetHm);
    if (!live) {
        g_lock.target   = nullptr;
        g_lock.targetHm = 0;
    }
    return live;
}

inline void* ResolveLiveRecentLockTarget() {
    if (!g_lock.recentTarget) return nullptr;
    void* live = ResolveLiveRegisteredHumanAi(reinterpret_cast<uintptr_t>(g_lock.recentTarget), g_lock.recentTargetHm);
    if (!live) {
        g_lock.recentTarget   = nullptr;
        g_lock.recentTargetHm = 0;
    }
    return live;
}

void* GetActiveOrRecentLockTarget(double nowSec) {
    if (g_lock.shiftHeld) {
        void* liveTgt = ResolveLiveLockTarget();
        if (liveTgt && !IsEnemyDead(liveTgt)) {
            return liveTgt;
        }
    }
    if ((nowSec - g_lock.recentTargetSec) <= 0.14) {
        void* liveRec = ResolveLiveRecentLockTarget();
        if (liveRec && !IsEnemyDead(liveRec)) {
            return liveRec;
        }
    }
    return nullptr;
}

void AcquireOrValidateLockTarget(void* player, const Vec3& camPos, const Vec3& camFwd, double nowSec, bool forceCycle) {
    if (!IsValidPtr(player)) {
        g_lock.target          = nullptr;
        g_lock.targetHm        = 0;
        g_lock.recentTarget    = nullptr;
        g_lock.recentTargetHm  = 0;
        g_lock.recentTargetSec = 0.0;
        return;
    }
    if (!g_lock.shiftHeld) {
        void* liveTgt = ResolveLiveLockTarget();
        if (liveTgt && !IsEnemyDead(liveTgt)) {
            g_lock.recentTarget    = liveTgt;
            g_lock.recentTargetHm  = g_lock.targetHm;
            g_lock.recentTargetSec = nowSec;
        }
        g_lock.target   = nullptr;
        g_lock.targetHm = 0;
        return;
    }

    // Validate existing target first unless cycling
    void* curLiveTarget = ResolveLiveLockTarget();
    if (!forceCycle && curLiveTarget && !IsEnemyDead(curLiveTarget)) {
        Vec3 head{};
        if (GetEnemyHeadPos(curLiveTarget, head)) {
            Vec3 toE = VSub(head, camPos);
            float dist = VLen(toE);
            if (dist <= g_cfg.lockOnBreakRange) {
                Vec3 losPt = (dist > 0.7f) ? VSub(head, VMul(toE, 0.45f / dist)) : head;
                if (HasLineOfSight(player, camPos, losPt)) {
                    g_lock.lastLosOkSec = nowSec;
                }
                if (nowSec - g_lock.lastLosOkSec <= 1.05) {
                    g_lock.recentTarget    = curLiveTarget;
                    g_lock.recentTargetHm  = g_lock.targetHm;
                    g_lock.recentTargetSec = nowSec;
                    return; // Still valid!
                }
            }
        }
        g_lock.target   = nullptr;
        g_lock.targetHm = 0;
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
            void* e = ResolveLiveRegisteredHumanAi(reinterpret_cast<uintptr_t>(hits.data[i]));
            if (!e || e == player || IsEnemyDead(e)) continue;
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
        g_lock.target   = nullptr;
        g_lock.targetHm = 0;
        return;
    }

    void* chosen = nullptr;
    if (forceCycle && curLiveTarget && cands.size() > 1) {
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.angleX < b.angleX; });
        size_t curIdx = cands.size();
        for (size_t i = 0; i < cands.size(); ++i) {
            if (cands[i].enemy == curLiveTarget) { curIdx = i; break; }
        }
        chosen = cands[(curIdx + 1) % cands.size()].enemy;
    } else {
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score < b.score; });
        chosen = cands[0].enemy;
    }

    const uintptr_t chosenHm = SafeReadHealthModPtr(chosen);
    if (chosen != g_lock.target || chosenHm != g_lock.targetHm) {
        g_lock.target      = chosen;
        g_lock.targetHm    = chosenHm;
        g_lock.lockedAtSec = nowSec;
        g_lock.lastLosOkSec = nowSec;
        float c = 1.0f, m = 1.0f;
        if (ReadEnemyHealth(chosen, c, m) && m > 0.0f) {
            g_lock.lastRatio = g_lock.displayRatio = g_lock.trailRatio = std::max(0.0f, std::min(1.0f, c / m));
        } else {
            g_lock.lastRatio = g_lock.displayRatio = g_lock.trailRatio = 1.0f;
        }
        g_lock.whiteFlashUntil = 0.0;
        g_lock.hasFadeOut      = false;
        g_lock.fadeOutFromDeath = false;
        YAMATO_TRACE("LockOn %s: target=%p hp=%.0f/%.0f cands=%zu",
               forceCycle ? "CYCLED" : "ACQUIRED", chosen, c, m, cands.size());
    }
}

void UpdateLockOnHudState(double nowSec, float dt, LockOnHudSnapshot& outHud) {
    outHud = {};
    outHud.animTimeSec = static_cast<float>(std::fmod(nowSec, 3600.0));
    if (!g_cfg.showLockOnReticle) {
        g_lock.wasRingActive = false;
        g_lock.hasFadeOut    = false;
        return;
    }

    auto emitFadeOut = [&](bool fromDeath) {
        if (g_lock.wasRingActive) {
            g_lock.wasRingActive    = false;
            g_lock.hasFadeOut       = true;
            g_lock.fadeOutFromDeath = fromDeath;
            g_lock.fadeOutStartSec  = nowSec;
        }
        if (g_lock.hasFadeOut) {
            constexpr double kFadeOutDurSec = 0.25; // Exact DMC5 ui1008 FADE_OUT = 15 frames @ 60fps
            double elapsed = nowSec - g_lock.fadeOutStartSec;
            if (elapsed >= 0.0 && elapsed < kFadeOutDurSec) {
                float ft = static_cast<float>(elapsed / kFadeOutDurSec);
                outHud.active         = false;
                outHud.fadingOut      = true;
                outHud.targetChestPos = g_lock.lastChestPos;
                outHud.hpRatio        = g_lock.fadeOutFromDeath
                    ? g_lock.fadeOutHpRatio * std::max(0.0f, 1.0f - ft * 2.2f)
                    : g_lock.fadeOutHpRatio;
                outHud.trailRatio     = outHud.hpRatio;
                outHud.lockInAnimT    = 1.0f;
                outHud.fadeOutAnimT   = ft;
            } else {
                g_lock.hasFadeOut = false;
            }
        }
    };

    void* liveTarget = g_lock.shiftHeld ? ResolveLiveLockTarget() : nullptr;
    if (!g_lock.shiftHeld || !liveTarget) {
        emitFadeOut(false);
        return;
    }
    if (IsEnemyDead(liveTarget)) {
        g_lock.target   = nullptr;
        g_lock.targetHm = 0;
        emitFadeOut(true);
        return;
    }

    float curHP = 0.0f, maxHP = 0.0f;
    if (!ReadEnemyHealth(liveTarget, curHP, maxHP) || maxHP <= 0.0f) {
        emitFadeOut(false);
        return;
    }
    float ratio = std::max(0.0f, std::min(1.0f, curHP / maxHP));

    if (ratio < g_lock.lastRatio - 0.002f) {
        bool crossedCrimson = (g_lock.lastRatio >= 0.25f && ratio < 0.25f);
        g_lock.lastDamagedSec  = nowSec;
        g_lock.whiteFlashUntil = nowSec + 0.11; // ~6-7f crisp cyan-white impact pulse
        if (crossedCrimson || (g_lock.lastRatio - ratio >= 0.06f)) {
            YAMATO_TRACE("LockOn HP drop: target=%p hp=%.0f/%.0f (%.1f%%) trail=%.1f%%%s",
                   g_lock.target, curHP, maxHP, ratio * 100.0f, g_lock.trailRatio * 100.0f,
                   (ratio < 0.25f) ? " [CRIMSON]" : "");
        }
    }
    g_lock.lastRatio = ratio;

    // Smoothly track HP drop (~90-125ms exponential damp) for silky DMC5 crescent arc retraction
    if (g_lock.displayRatio > ratio) {
        float damp = 1.0f - std::exp(-std::max(0.0f, dt) * 18.0f);
        g_lock.displayRatio = std::max(ratio, g_lock.displayRatio + (ratio - g_lock.displayRatio) * damp);
        if (g_lock.displayRatio - ratio < 0.001f) g_lock.displayRatio = ratio;
    } else {
        g_lock.displayRatio = ratio;
    }

    if (g_lock.trailRatio > ratio) {
        if (nowSec - g_lock.lastDamagedSec > 0.60) {
            g_lock.trailRatio = std::max(ratio, g_lock.trailRatio - dt * 1.15f);
        }
    } else {
        g_lock.trailRatio = ratio;
    }

    Vec3 head{}, foot{};
    if (!GetEnemyHeadPos(liveTarget, head)) {
        emitFadeOut(false);
        return;
    }
    if (!GetActorPos(liveTarget, foot)) foot = {head.x, head.y - 1.6f, head.z};

    // Project onto torso/chest center of mass just like DMC5 EnemyGaugeGUI (ui1008)!
    Vec3 chest = {head.x * 0.65f + foot.x * 0.35f, head.y - 0.42f, head.z * 0.65f + foot.z * 0.35f};
    g_lock.lastChestPos    = chest;
    g_lock.fadeOutHpRatio  = g_lock.displayRatio;
    g_lock.wasRingActive   = true;
    g_lock.hasFadeOut      = false;

    outHud.active          = true;
    outHud.fadingOut       = false;
    outHud.targetChestPos  = chest;
    outHud.hpRatio         = g_lock.displayRatio;
    outHud.trailRatio      = g_lock.trailRatio;
    outHud.whiteFlashAlpha = (nowSec < g_lock.whiteFlashUntil)
        ? static_cast<float>((g_lock.whiteFlashUntil - nowSec) / 0.11)
        : 0.0f;
    // Exact DMC5 ui1008 FADE_IN duration = 10 frames @ 60fps (166.7ms)
    outHud.lockInAnimT     = static_cast<float>(std::min(1.0, std::max(0.0, (nowSec - g_lock.lockedAtSec) / 0.1667)));
    outHud.fadeOutAnimT    = 0.0f;
}

// =========================================================================
// Yamato Iai State Machine, Noto Click & DMC5 1:1 Judgement Cut / Triple JJC
// (Dual-Track Decoupled Architecture: Background ChargeTracker + MoveTimeline/AttackBuffer)
// =========================================================================
enum class YamatoMove {
    None = 0,
    IaiSlash,           // Single-stroke Iai quick-draw (1.0x body dmg, ground & air unified, WMC slot 1)
    RapidSlash,         // Ground Shift + W + LMB dash + delayed wakes (1.35x, WMC slot 1 unified)
    JC_Normal_Ground,   // Mot 400+401+402 T0 (796.7ms draw, 830.0ms shell, 3 hits, JR [1280,1380)ms)
    JC_Normal_Air,      // Mot 410+411+412 T0 (83.3ms draw, 116.7ms shell, 3 hits, JR [600,700)ms)
    JJC_Ground,         // Mot 403+404+402 T1 (100.0ms draw, 109.5ms shell, 9 hits, JR [526.2,626.2)ms)
    JJC_Ground_Max,     // Mot 403+404 T1+402 T2 (Filter=64: NO flash, NO JR, NO charge; AR 442.9 / AS 509.5ms)
    JJC_Air,            // Mot 413+414+412 T1 (83.3ms draw, 95.0ms shell, 9 hits, JR [624.3,724.3)ms)
    JJC_Air_Max         // Mot 413+414 T1+412 T2 (Filter=64: NO flash, NO JR, NO charge; AR 457.6 / AS 524.3ms)
};

struct MoveSpec {
    const char* name;
    bool   isJcMove;
    bool   isMaxCap;
    bool   isAir;
    double drawMs;         // <0 for non-JC moves
    double shellMs;        // <0 for non-JC moves
    double sheathFlashMs;  // <0 when disabled (MAX)
    double jrStartMs;      // [jrStartMs, jrEndMs)
    double jrEndMs;
    double jcStartMs;      // [jcStartMs, jcEndMs] (<0 for JC/JJC chain moves)
    double jcEndMs;
    double chargeEndMs;    // <0 when forbidden (MAX Filter=64)
    double arStartMs;      // AttackReserve start
    double asMs;           // AttackStart (cancel into next attack)
    double jsMs;           // JumpStart (jump cancel)
    double moveEndMs;      // Logical timeline end
    float  wmcDurMs;       // Visual WMC 1P animation duration
    double notoMs;         // Noto sheath click offset from moveStartSec
};

const MoveSpec& GetMoveSpec(YamatoMove m) {
    // Exact FPS-independent millisecond constants @ 60fps = 16.6667ms/f
    static const MoveSpec kNone          = {"None",             false, false, false,   -1.0,   -1.0,    -1.0,    -1.0,    -1.0,   -1.0,    -1.0,    -1.0,    0.0,    0.0,    0.0,    0.0, 500.0f,    0.0};
    static const MoveSpec kIaiSlash      = {"IaiSlash",         false, false, false,   -1.0,   -1.0,   516.7,   533.3,   583.3,  583.3,  1383.3,  1383.3,  380.0,  560.0,  360.0, 1383.3, 560.0f,  880.0};
    static const MoveSpec kRapid         = {"RapidSlash",       false, false, false,   -1.0,   -1.0,   500.0,   516.7,   616.7,  616.7,  1100.0,  1100.0,  450.0,  640.0,  500.0, 1100.0, 640.0f,  880.0};
    static const MoveSpec kJcNormGnd     = {"JC_Normal_Ground", true,  false, false,  796.7,  830.0,  1263.3,  1280.0,  1380.0,   -1.0,    -1.0,  1446.7, 1446.7, 1530.0, 1446.7, 2230.0, 720.0f, 1280.0};
    static const MoveSpec kJcNormAir     = {"JC_Normal_Air",    true,  false, true,    83.3,  116.7,   583.3,   600.0,   700.0,   -1.0,    -1.0,   700.0,  683.3,  766.7,  683.3, 1133.3, 600.0f,  950.0};
    static const MoveSpec kJjcGnd        = {"JJC_Ground",       true,  false, false,  100.0,  109.5,   509.5,   526.2,   626.2,   -1.0,    -1.0,   709.5,  526.2,  609.5,  526.2, 1476.2, 560.0f, 1050.0};
    static const MoveSpec kJjcGndMax     = {"JJC_Ground_Max",   true,  true,  false,  100.0,  109.5,    -1.0,    -1.0,    -1.0,   -1.0,    -1.0,    -1.0,  442.9,  509.5,  442.9, 1476.2, 560.0f, 1120.0};
    static const MoveSpec kJjcAir        = {"JJC_Air",          true,  false, true,    83.3,   95.0,   607.6,   624.3,   724.3,   -1.0,    -1.0,   724.3,  541.0,  624.3,  541.0, 1157.7, 540.0f, 1020.0};
    static const MoveSpec kJjcAirMax     = {"JJC_Air_Max",      true,  true,  true,    83.3,   95.0,    -1.0,    -1.0,    -1.0,   -1.0,    -1.0,    -1.0,  457.6,  524.3,  457.6, 1157.7, 540.0f, 1080.0};

    switch (m) {
        case YamatoMove::IaiSlash:         return kIaiSlash;
        case YamatoMove::RapidSlash:       return kRapid;
        case YamatoMove::JC_Normal_Ground: return kJcNormGnd;
        case YamatoMove::JC_Normal_Air:    return kJcNormAir;
        case YamatoMove::JJC_Ground:       return kJjcGnd;
        case YamatoMove::JJC_Ground_Max:   return kJjcGndMax;
        case YamatoMove::JJC_Air:          return kJjcAir;
        case YamatoMove::JJC_Air_Max:      return kJjcAirMax;
        default:                           return kNone;
    }
}

struct ScheduledCutPulse {
    double fireAtSec       = 0.0;
    Vec3   center          = {};
    float  radius          = 2.8f;
    float  dmgMul          = 0.5f;
    bool   isFinisherFinal = false; // Visual vignette + 45ms hitstop trigger ONLY (never triggers ragdoll!)
    float  impactForce     = 12.0f; // Vanilla DL1 animated small impact force (DamageType_Cut, upLift=0)
    YamatoStyle::Cast styleCast = 0;
};

struct DelayedSlashWake {
    double fireAtSec = 0.0;
    Vec3   center    = {};
    float  radius    = 3.0f;
    float  dmgMul    = 0.35f;
    YamatoStyle::Cast styleCast = 0;
};

struct YamatoSm {
    YamatoStyle::Cast styleCast = 0;
    void*      lastWmc               = nullptr;
    YamatoMove move                  = YamatoMove::None;
    int        pingPongIai           = 10;    // alternates 10 (CH_RL) <-> 11 (CH_LR) for JC/JJC peek
    double     moveStartSec          = 0.0;
    double     moveEndSec            = 0.0;
    float      curMoveDur            = 0.75f;
    float      curAnimSpeed          = 1.25f;

    // Melee hit scheduling & closed-loop ground RapidSlash dash state
    bool       hit1Pending           = false;
    double     hit1AtSec             = 0.0;
    bool       rapidMidCutPending    = false;
    double     rapidMidCutAtSec      = 0.0;
    double     rapidDashStartedAtSec = 0.0;
    double     rapidDashUntilSec     = 0.0;
    Vec3       rapidDashDir          = {0.0f, 0.0f, 1.0f};
    Vec3       rapidDashStartPos          = {0.0f, 0.0f, 0.0f};
    Vec3       rapidDashPrevPos           = {0.0f, 0.0f, 0.0f};
    float      rapidDashTargetDist        = 15.0f;
    float      rapidDashStuckSec          = 0.0f;
    int        rapidDashAirFrames         = 0;
    int        rapidWakeStage             = 0;
    double     rapidSlashCooldownUntilSec = 0.0;
    double     lastOnGroundSec            = -10.0;

    // 1P coaxial scabbard drive timestamps
    double     meleeSwingStartedAtSec = -10.0;
    double     jcAnimFiredAtSec       = -10.0;
    bool       jcAnimIsPerfect        = false;

    // Complete Sheath ("Noto" click) DT reward
    bool       notoPending           = false;
    bool       notoSuppressVisual    = false; // True on JJC_Max so no phantom 5th glint/SFX fires!
    double     notoAtSec             = 0.0;
    float      notoRewardRunes       = 0.0f;
    bool       notoIsFull            = false;

    // Track A: Decoupled Background ChargeTracker (equivalent to app.ChargeChecker, 500.0ms hard threshold)
    bool       lmbHeld               = false;
    double     lmbPressedAtSec       = 0.0;
    double     chargeAccumMs         = 0.0;
    bool       chargeCompletePinged  = false;
    bool       sheathFlashPinged     = false;
    bool       silentAirPreCharge    = false;

    // Track B: Deferred JC PreRoll / Draw / Shell / Shatter stages & AttackReserve Buffer
    bool       jcPreRollPending      = false;
    double     jcPreRollAtSec        = 0.0;
    bool       jcDrawPending         = false;
    double     jcDrawAtSec           = 0.0;
    bool       jcShellPending        = false;
    double     jcShellAtSec          = 0.0;
    bool       jcShatterPending      = false;
    double     jcShatterAtSec        = 0.0;
    Vec3       jcShatterCenter       = {0.0f, 0.0f, 0.0f};
    bool       jcDrawAnchorValid     = false;
    Vec3       jcDrawAnchorWorld     = {0.0f, 0.0f, 0.0f};
    bool       jcPendingPerfect      = false;
    bool       jcPendingFinisher     = false;
    bool       jcPendingAir          = false;
    int        jcPendingChain        = 0;
    float      jcPendingWmcDurMs     = 600.0f;
    float      fovPunchDeg           = 0.0f;
    float      jcBurstVignette       = 0.0f;
    double     worldHitstopUntilSec  = 0.0;
    double     lastWmcSwingUntilSec  = 0.0;
    char       lastAnimTrack[96]     = "none";
    struct PendingHiltLog {
        char eventTag[32]{};
        char moveName[64]{};
    };
    PendingHiltLog pendingHiltLogs[4]{};
    int        pendingHiltLogCount   = 0;

    bool       bufferedMeleeAttack   = false;
    double     bufferedAtSec         = 0.0;
    bool       bufferedWDown         = false;
    bool       bufferedShiftDown     = false;
    bool       prevSpaceDown         = false;
    double     spacePressedAtSec     = -10.0;

    // Perfect JJC chain counter (0..3; ONLY incremented on Perfect JJC, NOT on Normal JC!)
    int        jjcChainCount         = 0;

    // Back -> Forward (S -> W) 280ms motion buffer (for RMB Heavy Rain Mirage Blades!)
    bool       sWasDown              = false;
    double     sLastDownSec          = 0.0;
    bool       wWasDown              = false;
    double     backToFwdUntilSec     = 0.0;
    // 120ms simultaneous-release grace window for Shift + W/S + RMB (Blistering / Storm)
    double     shiftLastDownSec      = 0.0;
    double     shiftWLastDownSec     = 0.0;
    double     shiftSLastDownSec     = 0.0;

    std::vector<ScheduledCutPulse>  cutPulses;
    std::vector<DelayedSlashWake>   slashWakes;
    std::vector<DimensionalSphereVisual> activeSpheres;
} g_ymt;
bool g_jcStressActive = false;

bool IsSteadyYamatoGuard() {
    if (GetNowSec() < g_ymt.lastWmcSwingUntilSec) return false;
    const char* tn = g_ymt.lastAnimTrack;
    if (std::strstr(tn, "_jump_") != nullptr || std::strstr(tn, "ballance") != nullptr) {
        return false;
    }
    if (std::strstr(tn, "_melee_attack_") != nullptr &&
        std::strstr(tn, "_rest") == nullptr &&
        std::strstr(tn, "_begin") == nullptr &&
        std::strstr(tn, "_loop") == nullptr) {
        return false;
    }
    return true;
}

void TriggerWmcSlot(void* wmc, int slot, float durSec, float animSpeed) {
    if (!IsReadablePtr(wmc, 0x330) || !g_fnSetCurrentAttack) return;
    const double now = GetNowSec();
    g_ymt.lastWmc              = wmc;
    g_ymt.curMoveDur           = durSec;
    g_ymt.curAnimSpeed         = animSpeed;
    g_ymt.lastWmcSwingUntilSec = now + static_cast<double>(durSec) + 0.14;
    // Clear bounce state (+0x278 = -1) & charge substate (+0x328 = 0 so slots 10/11 resolve cleanly to *_empty!)
    *reinterpret_cast<int32_t*>(reinterpret_cast<uint8_t*>(wmc) + 0x278) = -1;
    *reinterpret_cast<int32_t*>(reinterpret_cast<uint8_t*>(wmc) + 0x328) = 0;
    g_fnSetCurrentAttack(wmc, slot, false);
}

void CancelPendingNoto() {
    g_ymt.notoPending        = false;
    g_ymt.notoSuppressVisual = false;
    g_ymt.notoRewardRunes    = 0.0f;
}

void QueueHiltProbeLog(const char* eventTag, const char* moveName) {
    if (!kTraceYamatoCombat) return;
    if (g_ymt.pendingHiltLogCount >= 4) return;
    auto& slot = g_ymt.pendingHiltLogs[g_ymt.pendingHiltLogCount++];
    std::snprintf(slot.eventTag, sizeof(slot.eventTag), "%s", eventTag ? eventTag : "Event");
    std::snprintf(slot.moveName, sizeof(slot.moveName), "%s", moveName ? moveName : "None");
}

bool CanAccumulateCharge(double nowSec) {
    if (g_ymt.move == YamatoMove::None) return true;
    const MoveSpec& sp = GetMoveSpec(g_ymt.move);
    if (sp.isMaxCap || sp.chargeEndMs < 0.0) return false;
    double elMs = (nowSec - g_ymt.moveStartSec) * 1000.0;
    return elMs <= sp.chargeEndMs;
}

Vec3 ResolveJudgementCutCenter(void* player, const Vec3& camPos, const Vec3& camFwd) {
    void* liveLockTgt = g_lock.shiftHeld ? ResolveLiveLockTarget() : nullptr;
    if (liveLockTgt && !IsEnemyDead(liveLockTgt)) {
        Vec3 head{}, foot{};
        if (GetEnemyHeadPos(liveLockTgt, head) && GetActorPos(liveLockTgt, foot)) {
            return {foot.x, foot.y * 0.45f + head.y * 0.55f, foot.z};
        }
    }
    // Unlocked fallback: nearest hostile along aim ray up to 14m, else 6.0m ahead of camera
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
    // Unlocked aim fallback: ~4.8m forward standoff clamped by wall raytest with min safe standoff >= 2.8m
    constexpr float kDesiredStandoff = 4.8f;
    constexpr float kMinSafeStandoff = 2.8f;
    float standoff = kDesiredStandoff;
    Vec3 target = VAdd(camPos, VMul(camFwd, kDesiredStandoff));
    if (IsValidPtr(player) && !HasLineOfSight(player, camPos, target)) {
        float lo = 0.8f;
        float hi = kDesiredStandoff;
        for (int it = 0; it < 6; ++it) {
            float mid = 0.5f * (lo + hi);
            Vec3 probe = VAdd(camPos, VMul(camFwd, mid));
            if (HasLineOfSight(player, camPos, probe)) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        standoff = std::max(kMinSafeStandoff, lo - 0.65f);
    }
    return VAdd(camPos, VMul(camFwd, standoff));
}

void LimitRapidDashImpulse(void* player, const Vec3& dir, float limit);

void FireJudgementCut(void* wmc, void* player, double nowSec, bool isPerfect, bool forceAir = false) {
    CancelPendingNoto();
    g_ymt.hit1Pending           = false;
    g_ymt.bufferedMeleeAttack   = false;
    g_ymt.sheathFlashPinged     = false;
    g_ymt.chargeCompletePinged  = false;
    g_ymt.silentAirPreCharge    = false;

    // Immediately clear prior glints so no star/sheath/click glint ever bleeds across consecutive cuts
    g_state.sheathFlashAlpha    = 0.0f;
    g_state.jcClickFlashAlpha   = 0.0f;
    g_state.jcDrawFlashAlpha    = 0.0f;

    bool onGnd = forceAir ? false : IsPlayerOnGround(player);
    bool isAir = !onGnd;

    if (isPerfect) {
        g_ymt.jjcChainCount = std::min(g_cfg.jjcMaxChain, g_ymt.jjcChainCount + 1);
    }
    g_state.currentJjcChain = g_ymt.jjcChainCount;
    bool isFinisher = isPerfect && (g_ymt.jjcChainCount >= g_cfg.jjcMaxChain);

    YamatoMove nextMove = YamatoMove::JC_Normal_Ground;
    if (!isPerfect) {
        nextMove = isAir ? YamatoMove::JC_Normal_Air : YamatoMove::JC_Normal_Ground;
    } else if (isFinisher) {
        nextMove = isAir ? YamatoMove::JJC_Air_Max : YamatoMove::JJC_Ground_Max;
    } else {
        nextMove = isAir ? YamatoMove::JJC_Air : YamatoMove::JJC_Ground;
    }

    const MoveSpec& spec = GetMoveSpec(nextMove);
    g_ymt.move           = nextMove;
    const auto styleMove = isFinisher ? (isAir ? StyleMove::AirFinal : StyleMove::FinalCut)
                         : isPerfect ? (isAir ? StyleMove::AirPerfect : StyleMove::Perfect)
                                     : (isAir ? StyleMove::AirCut : StyleMove::Cut);
    g_ymt.styleCast = g_style.begin(styleMove);
    g_ymt.moveStartSec   = nowSec;
    g_ymt.moveEndSec     = nowSec + spec.moveEndMs * 0.001;

    // Cancel any active ground RapidSlash surge before starting JC/JJC
    if (g_ymt.rapidDashUntilSec > 0.0) {
        LimitRapidDashImpulse(player, g_ymt.rapidDashDir, 0.0f);
        g_ymt.rapidDashUntilSec = 0.0;
        if (g_cfg.rapidSlashCooldownSec > 0.0f) {
            g_ymt.rapidSlashCooldownUntilSec = nowSec + double(g_cfg.rapidSlashCooldownSec);
        }
    }
    g_ymt.rapidMidCutPending = false;

    // Schedule 1P animation pre-roll so blade crosses center-screen at exact drawMs (~86ms JJC / ~94ms Normal)
    double preRollLeadMs    = isPerfect ? 86.0 : 94.0;
    g_ymt.jcPendingWmcDurMs = isPerfect ? 115.0f : 135.0f;
    if (spec.drawMs <= preRollLeadMs + 5.0) {
        g_ymt.jcPreRollPending = false;
        g_ymt.pingPongIai = (g_ymt.pingPongIai == 10) ? 11 : 10;
        g_ymt.jcAnimFiredAtSec = nowSec;
        g_ymt.jcAnimIsPerfect  = isPerfect;
        TriggerWmcSlot(wmc, g_ymt.pingPongIai, g_ymt.jcPendingWmcDurMs * 0.001f,
                       isPerfect ? 1.48f : 1.22f);
    } else {
        g_ymt.jcPreRollPending = true;
        g_ymt.jcPreRollAtSec   = nowSec + (spec.drawMs - preRollLeadMs) * 0.001;
    }

    // Schedule exact DMC5 deferred DrawFlash & ShellSpawn stages (keep log contracts untouched!)
    g_ymt.jcDrawPending     = true;
    g_ymt.jcDrawAtSec       = nowSec + spec.drawMs * 0.001;
    g_ymt.jcShellPending    = true;
    g_ymt.jcShellAtSec      = nowSec + spec.shellMs * 0.001;
    g_ymt.jcShatterPending  = false;
    g_ymt.jcDrawAnchorValid = false;
    g_ymt.jcPendingPerfect  = isPerfect;
    g_ymt.jcPendingFinisher = isFinisher;
    g_ymt.jcPendingAir      = isAir;
    g_ymt.jcPendingChain    = g_ymt.jjcChainCount;

    // Ground Normal JC: subtle DMC5 Mot=400 backstep windup at T_fire=0ms (sphere & draw fire at +796.7/+830ms!)
    if (nextMove == YamatoMove::JC_Normal_Ground && !g_jcStressActive) {
        Vec3 camPos{}, camFwd{0, 0, 1}, camRight{1, 0, 0};
        Mtx44 vp{};
        if (QueryActiveCamera(vp, camPos, camFwd, camRight)) {
            Vec3 flatFwd = VNorm({camFwd.x, 0.0f, camFwd.z}, {0.0f, 0.0f, 1.0f});
            Vec3 pPos{};
            if (GetActorPos(player, pPos)) {
                Vec3 waist = {pPos.x, pPos.y + 0.95f, pPos.z};
                Vec3 behind = VSub(waist, VMul(flatFwd, 1.4f));
                if (HasLineOfSight(player, waist, behind)) {
                    ApplyActorImpulse(player, VMul(flatFwd, -4.5f));
                }
            }
        }
    }

    // Air JC/JJC strictly obeys vanilla gravity (zero upward lift or suspension impulse).
    if (isPerfect) {
        AddDevilTrigger(g_cfg.dtGainPerfectJjc, false);
    }

    // Suppress visual/audio 5th phantom glint on JJC_Max finisher while preserving DT reward cleanly
    g_ymt.notoPending        = true;
    g_ymt.notoSuppressVisual = isFinisher;
    g_ymt.notoAtSec          = nowSec + spec.notoMs * 0.001;
    g_ymt.notoRewardRunes    = isFinisher ? g_cfg.dtGainNotoFull : g_cfg.dtGainNotoSkill;
    g_ymt.notoIsFull         = true;

    int numPulses = isPerfect ? g_cfg.jjcPerfectHitCount : g_cfg.jcNormalHitCount;
    YAMATO_TRACE("JC_Fire: kind=%s onGnd=%d chain=%d drawAt=+%.1fms shellAt=+%.1fms pulses=%d",
           spec.name, onGnd ? 1 : 0, g_ymt.jjcChainCount, spec.drawMs, spec.shellMs, numPulses);
}

void ProcessPendingJcStages(void* wmc, void* player, double nowSec) {
    if (!IsValidPtr(wmc) || !IsValidPtr(player)) return;

    auto fireIaiWmc = [&]() {
        g_ymt.jcPreRollPending = false;
        // Ping-pong 10 (CH_RL) <-> 11 (CH_LR) so consecutive draws alternate strokes & restart from frame 0!
        g_ymt.pingPongIai = (g_ymt.pingPongIai == 10) ? 11 : 10;
        g_ymt.jcAnimFiredAtSec = nowSec;
        g_ymt.jcAnimIsPerfect  = g_ymt.jcPendingPerfect;
        TriggerWmcSlot(wmc, g_ymt.pingPongIai, g_ymt.jcPendingWmcDurMs * 0.001f,
                       g_ymt.jcPendingPerfect ? 1.48f : 1.22f);
    };

    if (g_ymt.jcPreRollPending && nowSec >= g_ymt.jcPreRollAtSec) {
        fireIaiWmc();
    }

    if (g_ymt.jcDrawPending && nowSec >= g_ymt.jcDrawAtSec) {
        g_ymt.jcDrawPending = false;
        if (g_ymt.jcPreRollPending) {
            fireIaiWmc();
        }

        Vec3 drawCamPos{}, drawCamFwd{0, 0, 1}, drawCamRight{1, 0, 0};
        Mtx44 drawVp{};
        if (!QueryActiveCamera(drawVp, drawCamPos, drawCamFwd, drawCamRight)) {
            GetActorPos(player, drawCamPos);
            drawCamPos.y += 1.6f;
        }
        g_ymt.jcDrawAnchorWorld = ResolveJudgementCutCenter(player, drawCamPos, drawCamFwd);
        g_ymt.jcDrawAnchorValid = true;

        if (!g_ymt.jcPendingPerfect) {
            PlaySfx(g_sfx.jcNormal, 0.92f);
            g_ymt.jcBurstVignette = std::max(g_ymt.jcBurstVignette, 0.45f);
        } else if (g_ymt.jcPendingChain <= 1) {
            PlaySfx(g_sfx.jjc00, 0.94f);
            g_ymt.jcBurstVignette = std::max(g_ymt.jcBurstVignette, 0.65f);
        } else if (g_ymt.jcPendingChain == 2) {
            PlaySfx(g_sfx.jjc01, 0.96f);
            g_ymt.jcBurstVignette = std::max(g_ymt.jcBurstVignette, 0.72f);
        } else {
            PlaySfx(g_sfx.jjc02, 0.98f);
            g_ymt.jcBurstVignette = std::max(g_ymt.jcBurstVignette, 0.90f);
        }

        g_state.jcDrawFlashAlpha   = 1.0f;
        g_state.jcDrawFlashPerfect = g_ymt.jcPendingPerfect;
    }

    if (g_ymt.jcShellPending && nowSec >= g_ymt.jcShellAtSec) {
        g_ymt.jcShellPending = false;

        Vec3 camPos{}, camFwd{0, 0, 1}, camRight{1, 0, 0};
        Mtx44 vp{};
        if (!QueryActiveCamera(vp, camPos, camFwd, camRight)) {
            GetActorPos(player, camPos);
            camPos.y += 1.6f;
        }
        Vec3 center = ResolveJudgementCutCenter(player, camPos, camFwd);
        g_ymt.jcDrawAnchorWorld = center;
        g_ymt.jcDrawAnchorValid = true;
        bool isPerfect  = g_ymt.jcPendingPerfect;
        bool isFinisher = g_ymt.jcPendingFinisher;

        static const float kCycleWeights[3] = {0.25f, 0.25f, 0.50f};
        float r = !isPerfect ? g_cfg.jcNormalRadius : (isFinisher ? g_cfg.jjc3Radius : g_cfg.jjc12Radius);

        if (!isPerfect) {
            // Normal JC: 3 hits (21f = 350ms, +66.7ms first hit, +116.7ms step, 25/25/50%)
            // Zero ragdoll: crisp vanilla DL1 small hit-flinch (10 / 10 / 18 force)
            int nHits = std::max(1, g_cfg.jcNormalHitCount);
            float tot = g_cfg.jcBaseDamageMul;
            double t0 = nowSec + double(g_cfg.jcNormalPulseWaitMs * 0.001f);
            double stepSec = double(g_cfg.jcNormalPulseStepMs * 0.001f);
            for (int p = 0; p < nHits; ++p) {
                float w = (nHits == 3) ? kCycleWeights[p] : (1.0f / float(nHits));
                float impForce = (p == nHits - 1) ? 18.0f : 10.0f;
                g_ymt.cutPulses.push_back({t0 + double(p) * stepSec, center, r, tot * w, false, impForce, g_ymt.styleCast});
            }
            static uint32_t s_sphereSeed = 100u;
            g_ymt.activeSpheres.push_back({center, r, 0.0f, 0.74f, 0, ++s_sphereSeed, 0});
            uint32_t fxH = SpawnWorldFX("dmc5_jc_normal_sphere_seq", center, camFwd);
            float cw = vp.m[3][0] * center.x + vp.m[3][1] * center.y + vp.m[3][2] * center.z + vp.m[3][3];
            YAMATO_TRACE("JC Normal shell spawned: center=(%.1f,%.1f,%.1f) r=%.1f clipW=%.2f pulses=%d fx=%u",
                   center.x, center.y, center.z, r, cw, nHits, fxH);
        } else {
            // Perfect JJC: 9 hits (45f = 750ms, +50.0ms first hit, +83.3ms step, >=2.5x Normal total dmg!)
            // Zero ragdoll across all 9 hits (micro-flinch 8.0 on hits 1..8, vanilla small impact 18.0 / 22.0 on hit 9)
            int nHits = std::max(1, g_cfg.jjcPerfectHitCount);
            // BalanceRevision=3: the hidden 2.5x floor is relaxed to 2.0x so the configured
            // JJC multipliers (jjc12DamageMul / jjc3FinisherDamageMul) are no longer clamped.
            float tot = isFinisher
                ? std::max(g_cfg.jjc3FinisherDamageMul, g_cfg.jcBaseDamageMul * 2.0f)
                : std::max(g_cfg.jjc12DamageMul, g_cfg.jcBaseDamageMul * 2.0f);
            double t0 = nowSec + double(g_cfg.jjcPerfectPulseWaitMs * 0.001f);
            double stepSec = double(g_cfg.jjcPerfectPulseStepMs * 0.001f);
            float weightSum = 0.0f;
            for (int p = 0; p < nHits; ++p) weightSum += kCycleWeights[p % 3];
            for (int p = 0; p < nHits; ++p) {
                float w = (weightSum > 0.0f) ? (kCycleWeights[p % 3] / weightSum) : (1.0f / float(nHits));
                bool isLast   = (p == nHits - 1);
                bool finFinal = isFinisher && isLast;
                float impForce = isLast ? (isFinisher ? 22.0f : 18.0f) : 8.0f;
                g_ymt.cutPulses.push_back({t0 + double(p) * stepSec, center, r, tot * w, finFinal, impForce, g_ymt.styleCast});
            }
            if (isFinisher) {
                g_ymt.jcShatterPending = true;
                g_ymt.jcShatterAtSec   = nowSec + 0.44;
                g_ymt.jcShatterCenter  = center;
            }
            static uint32_t s_jjcSphereSeed = 500u;
            uint8_t stepVal = isFinisher ? 3 : static_cast<uint8_t>(std::max(1, std::min(2, g_ymt.jcPendingChain)));
            g_ymt.activeSpheres.push_back({center, r, 0.0f, isFinisher ? 0.88f : 0.78f,
                                           isFinisher ? 2 : 1, ++s_jjcSphereSeed, stepVal});
            uint32_t fxH = SpawnWorldFX(isFinisher ? "dmc5_jjc_finisher_sphere_seq" : "dmc5_jjc_sphere_seq",
                                        center, camFwd);
            float cw = vp.m[3][0] * center.x + vp.m[3][1] * center.y + vp.m[3][2] * center.z + vp.m[3][3];
            YAMATO_TRACE("JJC #%d%s shell spawned: center=(%.1f,%.1f,%.1f) r=%.1f clipW=%.2f pulses=%d dt=%.2f fx=%u",
                   g_ymt.jcPendingChain, isFinisher ? " FINISHER" : "",
                   center.x, center.y, center.z, r, cw, nHits, g_state.dtCurrentRunes, fxH);
        }
        static uint32_t serial = 0;
        auto& created = g_ymt.activeSpheres.back();
        created.auditId = ++serial;
        YAMATO_TRACE("JCCheck spawn id=%u step=%u test=%d", created.auditId, unsigned(created.chainStep), int(g_jcStressActive));
    }

    if (g_ymt.jcShatterPending && nowSec >= g_ymt.jcShatterAtSec) {
        g_ymt.jcShatterPending = false;
        PlaySfx(g_sfx.spaceShatter, 0.88f);
        Vec3 camPos{}, camFwd{0, 0, 1}, camRight{1, 0, 0};
        Mtx44 vp{};
        QueryActiveCamera(vp, camPos, camFwd, camRight);
        SpawnWorldFX("dmc5_jc_shatter_shake_seq", g_ymt.jcShatterCenter, camFwd);
        g_ymt.jcBurstVignette = 1.0f;
    }
}

void ExecuteArcSlashDamage(void* wmc, void* player, float range, float cosHalfCone, float dmgMul) {
    void* sm = GetSpatialMgr();
    if (!sm || !g_fnSpatialSphere || !IsValidPtr(player)) return;

    Vec3 pPos{}, camPos{}, camFwd{0, 0, 1}, camRight{1, 0, 0};
    Mtx44 vp{};
    if (!GetActorPos(player, pPos)) return;
    if (!QueryActiveCamera(vp, camPos, camFwd, camRight)) {
        camPos = {pPos.x, pPos.y + 1.6f, pPos.z};
    }
    Vec3 flatFwd = VNorm({camFwd.x, 0.0f, camFwd.z}, {0.0f, 0.0f, 1.0f});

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

            ApplyCustomCutToEnemy(g_ymt.styleCast, wmc, player, e, dmgMul, false, 0.0f, false, 28.0f, 0.0f, pPos, g_cfg.dtGainHitSlash);
        }
    }
    FreeTtlVec(hits);
}

float g_rapidTickSec = 1.0f / 60.0f;

// Reserve a body margin plus normal running speed on top of the dash impulse.
// A distant waist hit can be an uphill slope. Approach it slowly and retest.
float RapidDashSpeedLimit(void* player, const Vec3& pos, const Vec3& dir, float speed) {
    if (!g_fnRaytest || !IsReadablePtr(player, 0x38)) return 0.0f;
    const Vec3 right{dir.z, 0.0f, -dir.x};
    const auto clear = [&](float length) {
        for (float side : {0.0f, -0.28f, 0.28f}) {
            Vec3 from = VAdd(pos, VMul(right, side));
            for (float height : {0.78f, 1.40f}) {
                from.y = pos.y + height;
                if (!HasLineOfSight(player, from, VAdd(from, VMul(dir, length)))) return false;
            }
        }
        return true;
    };
    const float horizon = std::max(1.0f / 30.0f, g_rapidTickSec * 1.25f);
    constexpr float margin = 0.40f, runSpeed = 8.0f;
    float farLen = margin + (speed + runSpeed) * horizon;
    if (clear(farLen)) return speed;
    float safeLen = 0.85f;
    if (!clear(safeLen)) return 0.0f;
    for (int i = 0; i < 3; ++i) {
        const float mid = (safeLen + farLen) * 0.5f;
        if (clear(mid)) safeLen = mid;
        else farLen = mid;
    }
    return std::max(0.0f, (safeLen - margin) / horizon - runSpeed);
}

// Limit accumulated impulse, preserving gravity, lateral motion and knockback away from walls.
void LimitRapidDashImpulse(void* player, const Vec3& dir, float limit) {
    void* pw = GetActorPhysicsWalk(player);
    void* fn = nullptr;
    if (!pw || !ReadValidEngineOrGameVfn(pw, 0x3E0, 0x420, fn)) return;
    using FnGetVecMut = Vec3* (__fastcall*)(void*);
    Vec3* imp = reinterpret_cast<FnGetVecMut>(fn)(pw);
    if (!IsReadablePtr(imp, sizeof(Vec3))) return;
    const float excess = VDot(*imp, dir) - limit;
    if (excess > 0.0f) {
        imp->x -= excess * dir.x;
        imp->z -= excess * dir.z;
    }
}

// Nudges live hostile enemies directly blocking the narrow center corridor when player speed drops mid-dash,
// keeping them well inside Rapid Slash's 3.8m arc & 2.4m delayed wakes while preventing capsule dead-stops.
void PartBlockingEnemiesInRapidDash(void* player, const Vec3& pPos, const Vec3& dashDir) {
    void* sm = GetSpatialMgr();
    if (!sm || !g_fnSpatialSphere || !IsValidPtr(player)) return;
    Vec3 rightDir = VNorm({dashDir.z, 0.0f, -dashDir.x}, {1.0f, 0.0f, 0.0f});
    Vec3 probeCenter = VAdd(pPos, VMul(dashDir, 1.05f));
    float sph[4] = {probeCenter.x, pPos.y + 0.8f, probeCenter.z, 1.95f * 1.95f};
    TtlPtrVec hits{};
    g_fnSpatialSphere(sm, 0, sph, &hits);
    if (IsValidPtr(hits.data) && hits.count > 0 && hits.count < 512) {
        for (uint32_t i = 0; i < hits.count; ++i) {
            void* e = ResolveLiveRegisteredHumanAi(reinterpret_cast<uintptr_t>(hits.data[i]));
            if (!e || e == player || IsEnemyDead(e) || !IsHostileToPlayer(player, e)) continue;
            Vec3 ep{};
            if (!GetActorPos(e, ep)) continue;
            if (std::fabs(ep.y - pPos.y) > 1.6f) continue;
            float rx = ep.x - pPos.x;
            float rz = ep.z - pPos.z;
            float fwdDist  = rx * dashDir.x + rz * dashDir.z;
            float sideDist = rx * rightDir.x + rz * rightDir.z;
            if (fwdDist >= -0.25f && fwdDist <= 1.85f && std::fabs(sideDist) <= 0.90f) {
                float sideSign = (sideDist >= 0.0f) ? 1.0f : -1.0f;
                ApplyActorImpulse(e, {
                    rightDir.x * sideSign * 10.5f + dashDir.x * 3.0f,
                    0.8f,
                    rightDir.z * sideSign * 10.5f + dashDir.z * 3.0f
                });
            }
        }
    }
    FreeTtlVec(hits);
}

void StartMeleeMove(void* wmc, void* player, double nowSec, bool wDown,
                    bool shiftDown, bool fromBuffer, double prevElapsedMs) {
    if (!IsValidPtr(wmc) || !IsValidPtr(player)) return;

    // Starting any fresh melee move resets any prior JC chain & cancels pending Noto/JC stages!
    g_ymt.jjcChainCount         = 0;
    g_state.currentJjcChain     = 0;
    g_ymt.jcPreRollPending      = false;
    g_ymt.jcDrawPending         = false;
    g_ymt.jcShellPending        = false;
    g_ymt.jcShatterPending      = false;
    g_ymt.jcDrawAnchorValid     = false;
    g_ymt.sheathFlashPinged     = false;
    g_ymt.chargeCompletePinged  = false;
    g_ymt.silentAirPreCharge    = false;
    g_ymt.hit1Pending           = false;
    g_ymt.rapidMidCutPending    = false;
    if (g_ymt.rapidDashUntilSec > 0.0) {
        LimitRapidDashImpulse(player, g_ymt.rapidDashDir, 0.0f);
        g_ymt.rapidDashUntilSec = 0.0;
        if (g_cfg.rapidSlashCooldownSec > 0.0f) {
            g_ymt.rapidSlashCooldownUntilSec = nowSec + double(g_cfg.rapidSlashCooldownSec);
        }
    }
    g_ymt.rapidWakeStage        = 0;
    g_ymt.jcAnimFiredAtSec      = -10.0;
    g_ymt.meleeSwingStartedAtSec = nowSec;
    g_state.sheathFlashAlpha    = 0.0f;
    g_state.jcClickFlashAlpha   = 0.0f;
    CancelPendingNoto();

    Vec3 camPos{}, camFwd{0, 0, 1}, camRight{1, 0, 0};
    Mtx44 vp{};
    QueryActiveCamera(vp, camPos, camFwd, camRight);
    Vec3 flatFwd = VNorm({camFwd.x, 0.0f, camFwd.z}, {0.0f, 0.0f, 1.0f});
    flatFwd.y = 0.0f;

    bool onGround = IsPlayerOnGround(player);
    const bool recentJump = (nowSec - g_ymt.spacePressedAtSec) < 0.25;
    const bool onGroundCoyote = onGround || (!recentJump && (nowSec - g_ymt.lastOnGroundSec) <= 0.10);

    // 1. Ground Rapid Slash (Shift + W + LMB on ground or <=100ms uneven-terrain coyote window, gated by cooldown):
    //    15.0m default closed-loop all-terrain terrain-hugging surge + slope-aware wall detection +
    //    natural ledge carry-off + path-dropped delayed multi-hit wakes + 1.0s post-dash cooldown.
    const bool rapidReady = (nowSec >= g_ymt.rapidSlashCooldownUntilSec);
    if (onGroundCoyote && shiftDown && wDown && rapidReady) {
        const MoveSpec& sp = GetMoveSpec(YamatoMove::RapidSlash);
        g_ymt.move         = YamatoMove::RapidSlash;
        g_ymt.styleCast = g_style.begin(StyleMove::Rapid);
        g_ymt.moveStartSec = nowSec;
        g_ymt.moveEndSec   = nowSec + sp.moveEndMs * 0.001;
        TriggerWmcSlot(wmc, 1 /*LR forehand Iai draw*/, 0.28f, 1.18f);
        PlaySfx(g_sfx.rapidSlash, 0.58f);

        constexpr double kMaxRapidDashSec = 0.58;
        float targetDist = std::min(32.0f, std::max(6.0f, g_cfg.rapidSlashDashDist));
        g_ymt.rapidDashDir          = flatFwd;
        g_ymt.rapidDashTargetDist   = targetDist;
        g_ymt.rapidDashStartedAtSec = nowSec;
        g_ymt.rapidDashUntilSec     = nowSec + kMaxRapidDashSec;
        g_ymt.rapidDashStuckSec     = 0.0f;
        g_ymt.rapidDashAirFrames    = 0;
        g_ymt.rapidWakeStage        = 0;
        g_ymt.rapidSlashCooldownUntilSec = (g_cfg.rapidSlashCooldownSec > 0.0f)
            ? (nowSec + kMaxRapidDashSec + double(g_cfg.rapidSlashCooldownSec))
            : 0.0;

        YAMATO_TRACE("YamatoAttack: move=%s step=0 onGnd=%d coyote=%d buffered=%d elapsed=%.1fms",
               sp.name, onGround ? 1 : 0, onGroundCoyote ? 1 : 0, fromBuffer ? 1 : 0, prevElapsedMs);
        Vec3 pPos{};
        if (GetActorPos(player, pPos)) {
            g_ymt.rapidDashStartPos = pPos;
            g_ymt.rapidDashPrevPos  = pPos;
            const float launch = RapidDashSpeedLimit(player, pPos, flatFwd, 40.0f);
            if (launch > 0.0f) {
                ApplyActorImpulse(player, VMul(flatFwd, launch));
                LimitRapidDashImpulse(player, flatFwd, launch);
            } else {
                YAMATO_TRACE("Yamato RapidSlash END: traveled=0 reason=wall at launch");
                g_ymt.rapidDashUntilSec = 0.0;
                if (g_cfg.rapidSlashCooldownSec > 0.0f) {
                    g_ymt.rapidSlashCooldownUntilSec = nowSec + double(g_cfg.rapidSlashCooldownSec);
                }
            }
            YAMATO_TRACE("Yamato move: RapidSlash (slot=1 onGnd=%d targetDist=%.1fm cd=%.2fs pos=(%.1f,%.1f,%.1f) fwd=(%.2f,%.2f))",
                   onGround ? 1 : 0, targetDist, g_cfg.rapidSlashCooldownSec,
                   pPos.x, pPos.y, pPos.z, flatFwd.x, flatFwd.z);
        } else {
            g_ymt.rapidDashUntilSec = 0.0;
            if (g_cfg.rapidSlashCooldownSec > 0.0f) {
                g_ymt.rapidSlashCooldownUntilSec = nowSec + double(g_cfg.rapidSlashCooldownSec);
            }
            YAMATO_TRACE("Yamato move: RapidSlash (slot=1 onGnd=%d cd=%.2fs)", onGround ? 1 : 0, g_cfg.rapidSlashCooldownSec);
        }

        g_ymt.hit1Pending        = true;
        g_ymt.hit1AtSec          = nowSec + 0.07;
        g_ymt.rapidMidCutPending = true;
        g_ymt.rapidMidCutAtSec   = nowSec + 0.24;
        g_ymt.notoPending        = true;
        g_ymt.notoAtSec          = nowSec + sp.notoMs * 0.001;
        g_ymt.notoRewardRunes    = g_cfg.dtGainNotoSkill;
        g_ymt.notoIsFull         = true;
        return;
    }

    // 2. Single-Stroke Iai Quick-Draw (IaiSlash — unified for ground & air, zero vertical impulse!):
    //    1.0x body damage (g_cfg.comboA1DamageMul), balanced 560ms cadence, JR [533.3, 583.3)ms,
    //    JC [583.3, 1383.3]ms, Noto +DT.
    const MoveSpec& sp  = GetMoveSpec(YamatoMove::IaiSlash);
    g_ymt.move          = YamatoMove::IaiSlash;
    g_ymt.styleCast = g_style.begin(onGround ? StyleMove::Iai : StyleMove::AirIai);
    g_ymt.moveStartSec  = nowSec;
    g_ymt.moveEndSec    = nowSec + sp.moveEndMs * 0.001;
    TriggerWmcSlot(wmc, 1 /*LR forehand Iai draw*/, 0.28f, 1.18f);
    PlaySfx(g_sfx.slash1, 0.95f);
    YAMATO_TRACE("YamatoAttack: move=%s step=1 onGnd=%d buffered=%d elapsed=%.1fms",
           sp.name, onGround ? 1 : 0, fromBuffer ? 1 : 0, prevElapsedMs);
    if (onGround && shiftDown && wDown && !rapidReady) {
        YAMATO_TRACE("Yamato move: IaiSlash (RapidSlash on CD remain=%.2fs, slot=1 onGnd=1 pwFlags=0x%X wmc=%p)",
               g_ymt.rapidSlashCooldownUntilSec - nowSec, GetActorPhysicsFlags(player), wmc);
    } else {
        YAMATO_TRACE("Yamato move: IaiSlash (slot=1 onGnd=%d pwFlags=0x%X wmc=%p)",
               onGround ? 1 : 0, GetActorPhysicsFlags(player), wmc);
    }
    g_ymt.hit1Pending     = true;
    g_ymt.hit1AtSec       = nowSec + 0.15;
    g_ymt.notoPending     = true;
    g_ymt.notoAtSec       = nowSec + sp.notoMs * 0.001;
    g_ymt.notoRewardRunes = g_cfg.dtGainNotoShort;
    g_ymt.notoIsFull      = false;
}

void OnYamatoMeleePress(void* wmc, void* player, double nowSec, bool wDown) {
    if (!IsValidPtr(wmc) || !IsValidPtr(player)) return;

    // Track A: Always begin fresh background charge hold on LMB positive edge (unless MAX Filter=64 forbids it)
    g_ymt.lmbHeld              = true;
    g_ymt.lmbPressedAtSec      = nowSec;
    g_ymt.chargeAccumMs        = 0.0;
    g_ymt.chargeCompletePinged = false;

    bool shiftDown = g_lock.shiftHeld;

    // Jump_Startup silent pre-charge grace: hold LMB right after Space jump without swinging IaiSlash!
    if (g_ymt.move == YamatoMove::None) {
        double sinceJumpMs = (nowSec - g_ymt.spacePressedAtSec) * 1000.0;
        if (sinceJumpMs >= 0.0 && sinceJumpMs <= double(g_cfg.jumpPreChargeGraceMs)) {
            g_ymt.silentAirPreCharge = true;
            g_ymt.sheathFlashPinged  = false;
            LogMsg("YamatoInput: JUMP_PRECHARGE elapsed=%.1fms (<= %.1fms)",
                   sinceJumpMs, g_cfg.jumpPreChargeGraceMs);
            return;
        }
        // Neutral idle -> fire melee move immediately!
        StartMeleeMove(wmc, player, nowSec, wDown, shiftDown, false, 0.0);
        return;
    }

    // Active move: enforce strict startup protection (< AR) vs AttackReserve buffer ([AR, AS)) vs cancel (>= AS)!
    const MoveSpec& sp = GetMoveSpec(g_ymt.move);
    double elapsedMs   = (nowSec - g_ymt.moveStartSec) * 1000.0;

    if (elapsedMs >= sp.asMs) {
        StartMeleeMove(wmc, player, nowSec, wDown, shiftDown, false, elapsedMs);
    } else if (elapsedMs >= sp.arStartMs) {
        // Inside AttackReserve window: buffer cleanly (never interrupt active swing or drop hit!)
        g_ymt.bufferedMeleeAttack = true;
        g_ymt.bufferedAtSec       = nowSec;
        g_ymt.bufferedWDown       = wDown;
        g_ymt.bufferedShiftDown   = shiftDown;
    } else {
        // Inside startup/active protection (< AR): ignore new attack trigger (Track A still charges silently!)
        if (!sp.isJcMove || sp.isMaxCap) {
            LogMsg("YamatoInput: IGNORED_IN_STARTUP move=%s elapsed=%.1fms (< reserve=%.1fms)",
                   sp.name, elapsedMs, sp.arStartMs);
        }
    }
}

void OnYamatoMeleeRelease(void* wmc, void* player, double nowSec) {
    if (!g_ymt.lmbHeld) return;
    g_ymt.lmbHeld = false;

    double holdMs    = (nowSec - g_ymt.lmbPressedAtSec) * 1000.0;
    double chargeMs  = g_ymt.chargeAccumMs;
    g_ymt.chargeAccumMs = 0.0;

    if (!IsValidPtr(wmc) || !IsValidPtr(player)) return;

    YamatoMove curMove = g_ymt.move;
    const MoveSpec& sp = GetMoveSpec(curMove);
    double elapsedMs   = (curMove == YamatoMove::None) ? 0.0 : (nowSec - g_ymt.moveStartSec) * 1000.0;
    bool onGnd         = IsPlayerOnGround(player);
    double threshMs    = double(g_cfg.jcChargeThresholdMs);

    auto logRel = [&](const char* verdict, int chainOut) {
        YAMATO_TRACE("YamatoRelease: move=%s onGnd=%d hold=%.1fms charge=%.1fms elapsed=%.1fms verdict=%s chain=%d",
               sp.name, onGnd ? 1 : 0, holdMs, chargeMs, elapsedMs, verdict, chainOut);
    };

    // Case 1: Inside any Judgement Cut / JJC move timeline (400..414)
    if (sp.isJcMove) {
        // 1a. MAX Cap (JJC #3 Filter=64): NO 4th JJC possible!
        if (sp.isMaxCap) {
            if (holdMs >= threshMs && !g_ymt.bufferedMeleeAttack) {
                logRel("CHAIN_MAX_CAP", g_ymt.jjcChainCount);
            } else {
                logRel("NONE_SUB500", g_ymt.jjcChainCount);
            }
            return;
        }
        // 1b. Non-MAX JC/JJC: if user tapped in [AR, AS) to queue neutral slash, preserve buffer & never misfire JC!
        if (g_ymt.bufferedMeleeAttack) {
            logRel("NONE_SUB500", g_ymt.jjcChainCount);
            return;
        }
        // 1c. Inside JR window [jrStartMs, jrEndMs)
        if (elapsedMs >= sp.jrStartMs && elapsedMs < sp.jrEndMs) {
            if (chargeMs >= threshMs) {
                int nextChain = std::min(g_cfg.jjcMaxChain, g_ymt.jjcChainCount + 1);
                logRel("JJC_PERFECT", nextChain);
                FireJudgementCut(wmc, player, nowSec, true, !onGnd);
            } else {
                // E7: Re-press gap was too wide (e.g. ground gap > 126.2ms) -> charge < 500ms!
                logRel("CHAIN_CHARGE_SHORT", g_ymt.jjcChainCount);
            }
            return;
        }
        // 1d. Released BEFORE JR window opened (E6)
        if (elapsedMs < sp.jrStartMs) {
            if (holdMs >= 150.0) {
                logRel("CHAIN_TOO_EARLY", g_ymt.jjcChainCount);
            } else {
                logRel("NONE_SUB500", g_ymt.jjcChainCount);
            }
            return;
        }
        // 1e. Released AFTER JR window closed (E8): NEVER downgrade Cut #2/#3/#4 to Normal JC!
        if (chargeMs >= threshMs || holdMs >= 200.0) {
            logRel("CHAIN_TOO_LATE", g_ymt.jjcChainCount);
        } else {
            logRel("NONE_SUB500", g_ymt.jjcChainCount);
        }
        return;
    }

    // Case 2: Neutral idle / Jump_Startup silent pre-charge / non-JC melee move
    if (chargeMs < threshMs) {
        logRel("NONE_SUB500", 0);
        return;
    }

    // Charged >= 500.0ms while idle / Jump_Startup silent pre-charge (E5)
    if (curMove == YamatoMove::None) {
        bool useAir = !onGnd || (g_ymt.silentAirPreCharge && (nowSec - g_ymt.spacePressedAtSec) <= 0.85);
        logRel("JC_NORMAL", 0);
        FireJudgementCut(wmc, player, nowSec, false, useAir);
        return;
    }

    // Charged >= 500.0ms during neutral melee move (IaiSlash or RapidSlash)
    if (sp.jrStartMs >= 0.0 && elapsedMs >= sp.jrStartMs && elapsedMs < sp.jrEndMs) {
        // E3: Frame-perfect Just Release -> Perfect JJC #1!
        logRel("JJC_PERFECT", 1);
        FireJudgementCut(wmc, player, nowSec, true, !onGnd);
    } else if (sp.jcStartMs >= 0.0 && elapsedMs >= sp.jcStartMs && elapsedMs <= sp.jcEndMs) {
        // E4: After JR window -> Normal JC (chain stays 0, still allows +3 JJCs!)
        logRel("JC_NORMAL", 0);
        FireJudgementCut(wmc, player, nowSec, false, !onGnd);
    } else if (sp.jrStartMs >= 0.0 && elapsedMs < sp.jrStartMs) {
        // Released before JR window opened -> no JC!
        logRel("CHAIN_TOO_EARLY", 0);
    } else {
        // Past move timeline end while still holding charged LMB -> fallback Normal JC!
        logRel("JC_NORMAL", 0);
        FireJudgementCut(wmc, player, nowSec, false, !onGnd);
    }
}

// =========================================================================
// Mirage Blades System (wp08_001 3D Pool — All 5 Skills)
// =========================================================================
enum class BladeState {
    Condensing = 0, // Hovering before launch (Single 50ms / Blistering 220ms+stagger / Storm 520ms)
    SpiralOrbit,    // Orbiting player waist (8 blades, 3 hits durability each, max 9s)
    Flying,         // High-speed linear flight with Raytest wall check + enemy sphere check
    StuckEnemy,     // Embedded in zombie, moves with zombie, vanishes on timeout OR IsDead()!
    StuckWall       // Embedded in wall/ground, vanishes strictly after 2.0s!
};

struct ActiveMirageBlade {
    YamatoStyle::Cast styleCast = 0;
    BladeState state         = BladeState::Condensing;
    Vec3       pos           = {};
    Vec3       prevPos       = {};
    Vec3       dir           = {0, 0, 1};
    Vec3       up            = {0, 1, 0};
    Vec3       localOffset   = {};
    float      stuckSpineT   = 0.68f;
    void*      targetEnemy   = nullptr;
    uintptr_t  targetEnemyHm = 0;
    void*      stuckEnemy    = nullptr;
    uintptr_t  stuckEnemyHm  = 0;
    double     spawnSec      = 0.0;
    double     launchAtSec   = 0.0;
    double     expireAtSec   = 0.0;
    float      speed         = 46.0f;
    float      orbitAngle    = 0.0f;
    int        hitsLeft      = 1;
    bool       isStormBlade  = false;
    bool       isRainBlade   = false;
    // STANDBY: RMB is still held -> the blade hovers in formation, deals NO damage and does not
    // launch until the RMB release edge fires (see OnMirageFireHoldTick / OnMirageFireRelease).
    bool       waitForRmbRelease = false;
    // Blistering "/ \" formation slot index 0..7 (row 0 = top .. row 3 = bottom, even = left, odd = right).
    int        formationSlot = -1;
    float      dmgMul        = YamatoProgression::kMirageNormalDmgMul;
    int        skillIdx      = -1; // -1=normal shot, 0=Spiral, 1=Blistering, 2=Storm, 3=HeavyRain
    std::unordered_map<uintptr_t, double> hitCooldowns;
};

struct HeavyRainEmitter {
    YamatoStyle::Cast styleCast = 0;
    bool      active         = false;
    Vec3      centerGround   = {};
    void*     primaryEnemy   = nullptr;
    uintptr_t primaryEnemyHm = 0;
    int       spawned        = 0;
    int       totalToSpawn   = 17;
    double    nextSpawnSec   = 0.0;
};

struct MirageCtrl {
    YamatoStyle::Cast spiralCast = 0;
    bool   rmbHeld                 = false;
    bool   rmbPressedWithBackToFwd = false;
    double rmbPressedAtSec         = 0.0;
    int    shoulderSide            = 0; // 0 = left, 1 = right
    double lastSingleSec           = 0.0;
    // -1 = nothing charged; kSkillSpiral / kSkillBlistering = blades materialized as STANDBY and
    // waiting for the RMB release edge to actually launch them.
    int    chargedSkill            = -1;
    // One-shot guard: the charge check runs every frame, so this stops repeated DT spend attempts
    // (and repeated "NEED 1 DT RUNE" toasts) when the skill is unlearned or the DT pool is empty.
    bool   chargeAttempted         = false;
    HeavyRainEmitter rain{};
    std::vector<ActiveMirageBlade> blades;
} g_mirage;

void SpawnSingleMirageBlade(void* player, double nowSec) {
    double cdSec = static_cast<double>(std::max(0.05f, g_cfg.mirageNormalCooldownSec));
    if (nowSec - g_mirage.lastSingleSec < cdSec) return;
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
    b.styleCast = g_style.begin(StyleMove::Shot);
    b.state       = BladeState::Condensing;
    b.pos         = spawnPos;
    b.prevPos     = spawnPos;
    b.dir           = VNorm(VSub(aimPt, spawnPos), camFwd);
    b.up            = {0.0f, 1.0f, 0.0f};
    b.targetEnemy   = tgt;
    b.targetEnemyHm = tgt ? SafeReadHealthModPtr(tgt) : 0;
    b.spawnSec      = nowSec;
    b.launchAtSec = nowSec + 0.050; // 50ms crisp condense then fire!
    b.expireAtSec = nowSec + 1.80;
    b.speed       = g_cfg.mirageProjectileSpeed;
    b.dmgMul      = YamatoProgression::kMirageNormalDmgMul;
    b.skillIdx    = -1;
    g_mirage.blades.push_back(b);

    // DMC5 original "weng" (mirage_spawn.wav / SND_DF_WP08_000_GENEIKEN_AP) plays the moment the
    // blade materializes; the air-cutting whoosh (mirageShot) is played when it launches.
    PlaySfx(g_sfx.mirageSpawn, 0.86f, RandRange(0.97f, 1.04f));
    YAMATO_TRACE("Mirage cast: SingleBlade (side=%s tgt=%p active=%zu)",
           sideSign < 0.0f ? "L" : "R", tgt, g_mirage.blades.size());
}

// Morph helper: consumes any active Spiral Blades if morphing into Blistering/Storm/Rain
void ClearExistingSpiralBlades() {
    g_mirage.blades.erase(
        std::remove_if(g_mirage.blades.begin(), g_mirage.blades.end(),
                       [](const ActiveMirageBlade& b) { return b.state == BladeState::SpiralOrbit; }),
        g_mirage.blades.end());
}

// Initial close-range knockback stagger on adjacent zombies within 1.85m
// Strictly scaled from Mirage Blade damage (0.5x M) with 0 DT gain per Spec 1.3 / 5.2
// Shared by the direct cast AND by the RMB-release start of a STANDBY Spiral formation.
void TriggerSpiralInitialStagger(void* wmc, void* player, const Vec3& pPos) {
    if (!IsValidPtr(wmc) || !IsValidPtr(player)) return;
    void* sm = GetSpatialMgr();
    if (!sm || !g_fnSpatialSphere) return;
    const float staggerDmg = std::max(1.0f, YamatoProgression::GetCurrentMirageBaseDamage() * 0.5f);
    float sph[4] = {pPos.x, pPos.y + 0.9f, pPos.z, 1.85f * 1.85f};
    TtlPtrVec hits{};
    g_fnSpatialSphere(sm, 0, sph, &hits);
    if (IsValidPtr(hits.data) && hits.count > 0 && hits.count < 512) {
        for (uint32_t i = 0; i < hits.count; ++i) {
            void* e = hits.data[i];
            if (!IsValidPtr(e) || e == player || IsEnemyDead(e) || !IsHostileToPlayer(player, e)) continue;
            Vec3 ep{};
            if (!GetActorPos(e, ep)) continue;
            if (std::fabs(ep.y - pPos.y) > 2.4f) continue;
            if (std::hypot(ep.x - pPos.x, ep.z - pPos.z) > 1.85f) continue;
            ApplyCustomCutToEnemy(g_mirage.spiralCast, wmc, player, e, 1.0f, true, staggerDmg,
                                  false, 24.0f, 0.0f, pPos, g_cfg.dtGainHitMirage);
        }
    }
    FreeTtlVec(hits);
}

// holdUntilRelease = true -> the 8 blades are materialized as a STANDBY formation (hovering,
// NO rotation, NO damage) that only starts orbiting on the RMB release edge.
bool CastSpiralBlades(void* wmc, void* player, double nowSec, bool holdUntilRelease = false) {
    if (!YamatoProgression::IsSkillUnlocked(YamatoProgression::kSkillSpiral)) {
        return false; // Silent no-op when unlearned (no screen toast, no deny SFX, no DT spent)
    }
    if (!TrySpendDevilTrigger(1.0f)) return false;
    ClearExistingSpiralBlades();

    Vec3 pPos{};
    if (!GetActorPos(player, pPos)) return false;
    const float spiralMul = YamatoProgression::GetMirageSkillDamageMul(YamatoProgression::kSkillSpiral);
    g_mirage.spiralCast = g_style.begin(StyleMove::Spiral);
    for (int i = 0; i < 8; ++i) {
        float ang = (float(i) / 8.0f) * 6.2831853f;
        ActiveMirageBlade b{};
        b.state       = BladeState::SpiralOrbit;
        b.orbitAngle  = ang;
        b.pos         = {pPos.x + std::cos(ang) * g_cfg.spiralRadius, pPos.y + 1.02f, pPos.z + std::sin(ang) * g_cfg.spiralRadius};
        b.prevPos     = b.pos;
        b.dir         = {std::cos(ang), 0.0f, std::sin(ang)}; // radial outward (tip at +Z)
        b.up          = {0.0f, 1.0f, 0.0f};
        b.spawnSec    = nowSec;
        // STANDBY: hover far past any sane lifetime so the formation never expires while RMB is held.
        b.expireAtSec = holdUntilRelease ? (nowSec + 3600.0)
                                         : (nowSec + double(g_cfg.spiralDurationSec));
        b.hitsLeft    = std::max(1, g_cfg.spiralHitsPerBlade);
        b.dmgMul      = spiralMul;
        b.skillIdx    = YamatoProgression::kSkillSpiral;
        b.styleCast = g_mirage.spiralCast;
        b.waitForRmbRelease = holdUntilRelease;
        g_mirage.blades.push_back(b);
    }
    PlaySfx(g_sfx.spiralAppear, 1.0f);
    YAMATO_TRACE("Mirage cast: SpiralBlades (8 blades, mul=%.1fx, remDT=%.2f, standby=%d)",
           spiralMul, g_state.dtCurrentRunes, holdUntilRelease ? 1 : 0);

    if (!holdUntilRelease) {
        TriggerSpiralInitialStagger(wmc, player, pPos);
    }
    return true;
}

// holdUntilRelease = true -> the 8 blades are materialized as a STANDBY "/ \" formation that hovers
// (re-anchored to the live camera heading every frame) and only launches on the RMB release edge.
bool CastBlisteringBlades(void* player, double nowSec, bool holdUntilRelease = false) {
    if (!YamatoProgression::IsSkillUnlocked(YamatoProgression::kSkillBlistering)) {
        return false; // Silent no-op when unlearned
    }
    if (!TrySpendDevilTrigger(1.0f)) return false;
    ClearExistingSpiralBlades();

    Vec3 camPos{}, camFwd{0, 0, 1}, camRight{1, 0, 0};
    Mtx44 vp{};
    if (!QueryActiveCamera(vp, camPos, camFwd, camRight)) return false;

    // Anchor the formation to the PLAYER BODY (not the camera) so it keeps its shape while strafing.
    Vec3 pPos{};
    if (!GetActorPos(player, pPos)) return false;

    // Horizontal camera basis: pitching the view up/down must never flip the formation upside down.
    const Vec3 fwdFlat  = VNorm({camFwd.x, 0.0f, camFwd.z}, {0.0f, 0.0f, 1.0f});
    const Vec3 rightFlat = VNorm({camRight.x, 0.0f, camRight.z}, {1.0f, 0.0f, 0.0f});

    void* tgt = GetActiveOrRecentLockTarget(nowSec);
    Vec3 head{};
    const bool hasHead = (tgt != nullptr) && GetEnemyHeadPos(tgt, head);

    // 8 blades in a 4x2 "/ \" diagonal formation (narrow at top, wide at bottom),
    // fired strictly top -> bottom and left -> right (i=0 top-left .. i=7 bottom-right).
    const float blisterMul = YamatoProgression::GetMirageSkillDamageMul(YamatoProgression::kSkillBlistering);
    const auto cast = g_style.begin(StyleMove::Blister);
    for (int i = 0; i < 8; ++i) {
        int   row  = i / 2;                       // 0 = top row .. 3 = bottom row
        float side = (i % 2 == 0) ? -1.0f : 1.0f; // even = left, odd = right
        float t      = float(row) / 3.0f;         // 0 (top) .. 1 (bottom)
        float sideX  = 0.36f + t * 0.52f;         // 0.36m -> 0.88m tight lateral spread
        float heightY = 1.88f - t * 1.11f;        // 1.88m -> 0.77m above the feet
        Vec3 off = VAdd(VAdd(VMul(fwdFlat, 0.72f), VMul(rightFlat, side * sideX)),
                        {0.0f, heightY, 0.0f});
        ActiveMirageBlade b{};
        b.state       = BladeState::Condensing;
        b.localOffset = off;
        b.pos         = VAdd(pPos, off);
        b.prevPos     = b.pos;
        // Locked target -> aim at its head; otherwise all 8 blades stay parallel & forward (no vanishing-point pinch).
        b.dir           = hasHead ? VNorm(VSub({head.x, head.y - 0.35f, head.z}, b.pos), camFwd)
                                : VNorm(camFwd, fwdFlat);
        b.up            = {0.0f, 1.0f, 0.0f};
        b.targetEnemy   = tgt;
        b.targetEnemyHm = tgt ? SafeReadHealthModPtr(tgt) : 0;
        b.spawnSec      = nowSec;
        b.formationSlot = i; // "/ \" slot 0..7 (top->bottom, left->right)
        if (holdUntilRelease) {
            // STANDBY: never launches while RMB is held, and never expires early.
            b.launchAtSec = nowSec + 3600.0;
            b.expireAtSec = nowSec + 3610.0;
        } else {
            b.launchAtSec = nowSec + 0.22 + double(i) * 0.050;
            b.expireAtSec = b.launchAtSec + 1.80;
        }
        b.speed       = g_cfg.mirageProjectileSpeed * 1.12f;
        b.dmgMul      = blisterMul;
        b.skillIdx    = YamatoProgression::kSkillBlistering;
        b.styleCast = cast;
        b.waitForRmbRelease = holdUntilRelease;
        g_mirage.blades.push_back(b);
    }
    PlaySfx(g_sfx.blisterAppear, 1.0f);
    YAMATO_TRACE("Mirage cast: BlisteringBlades (8 blades /\\ formation, mul=%.1fx, remDT=%.2f, standby=%d)",
           blisterMul, g_state.dtCurrentRunes, holdUntilRelease ? 1 : 0);
    return true;
}

void CastStormBlades(void* player, double nowSec) {
    if (!YamatoProgression::IsSkillUnlocked(YamatoProgression::kSkillStorm)) {
        return; // Silent no-op when unlearned
    }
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

    const float stormMul = YamatoProgression::GetMirageSkillDamageMul(YamatoProgression::kSkillStorm);
    const auto cast = g_style.begin(StyleMove::Storm);
    for (int i = 0; i < 6; ++i) {
        float ang = (float(i) / 6.0f) * 6.2831853f;
        Vec3 radial = {std::cos(ang) * g_cfg.stormRingRadius, 0.0f, std::sin(ang) * g_cfg.stormRingRadius};
        ActiveMirageBlade b{};
        b.state        = BladeState::Condensing;
        b.isStormBlade  = true;
        b.orbitAngle    = ang;
        b.targetEnemy   = tgt;
        b.targetEnemyHm = tgt ? SafeReadHealthModPtr(tgt) : 0;
        b.localOffset   = ringCenter; // fallback world anchor if unlocked
        b.pos          = VAdd(ringCenter, radial);
        b.prevPos      = b.pos;
        b.dir          = VNorm(VMul(radial, -1.0f)); // pointing inward at zombie waist!
        b.up           = {0.0f, 1.0f, 0.0f};
        b.spawnSec     = nowSec;
        b.launchAtSec  = nowSec + double(g_cfg.stormHoverSec);
        b.expireAtSec  = b.launchAtSec + 0.22;
        b.speed        = 28.0f;
        b.dmgMul       = stormMul;
        b.skillIdx     = YamatoProgression::kSkillStorm;
        b.styleCast = cast;
        g_mirage.blades.push_back(b);
    }
    PlaySfx(g_sfx.stormAppear, 0.80f);
    YAMATO_TRACE("Mirage cast: StormBlades (6 blades, mul=%.1fx, tgt=%p, remDT=%.2f)",
           stormMul, tgt, g_state.dtCurrentRunes);
}

void CastHeavyRainBlades(void* player, double nowSec) {
    if (!YamatoProgression::IsSkillUnlocked(YamatoProgression::kSkillHeavyRain)) {
        return; // Silent no-op when unlearned
    }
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

    g_mirage.rain.active         = true;
    g_mirage.rain.styleCast = g_style.begin(StyleMove::Rain);
    g_mirage.rain.centerGround   = groundPt;
    g_mirage.rain.primaryEnemy   = tgt;
    g_mirage.rain.primaryEnemyHm = tgt ? SafeReadHealthModPtr(tgt) : 0;
    g_mirage.rain.spawned        = 0;
    g_mirage.rain.totalToSpawn = 17;
    g_mirage.rain.nextSpawnSec = nowSec + 0.24;
    PlaySfx(g_sfx.rainAppear, 1.0f);
    YAMATO_TRACE("Mirage cast: HeavyRainBlades (17 blades, mul=%.1fx, tgt=%p, remDT=%.2f)",
           YamatoProgression::GetMirageSkillDamageMul(YamatoProgression::kSkillHeavyRain),
           tgt, g_state.dtCurrentRunes);
}

void OnMirageFirePress(void* player, double nowSec) {
    if (g_mirage.rmbHeld) return;
    g_mirage.rmbHeld                 = true;
    g_mirage.rmbPressedAtSec         = nowSec;
    g_mirage.rmbPressedWithBackToFwd = (g_lock.shiftHeld && nowSec <= g_ymt.backToFwdUntilSec);
    // A fresh press always starts from a clean charge state (no stale standby from a previous hold).
    g_mirage.chargedSkill            = -1;
    g_mirage.chargeAttempted         = false;
    // 0ms instant free single Mirage Blade on press (100% concurrent, never interrupts Yamato or Noto!)
    SpawnSingleMirageBlade(player, nowSec);
}

// Per-frame RMB hold detection.
// Once the hold threshold is reached the Blistering / Spiral blades are materialized as a STANDBY
// formation (hovering, harmless) and only actually launch when the RMB is RELEASED.
// Heavy Rain (S -> W motion) and Storm (Shift + S) keep their release-time dispatch behavior:
// they are never materialized early, chargedSkill stays -1 until the release edge.
void OnMirageFireHoldTick(void* wmc, void* player, double nowSec, bool wDown, bool sDown) {
    if (!g_mirage.rmbHeld) return;
    if (g_mirage.chargedSkill != -1) return;      // already charging a standby formation
    if (g_mirage.chargeAttempted) return;          // one-shot guard: never re-spend DT every frame

    const double heldMs = (nowSec - g_mirage.rmbPressedAtSec) * 1000.0;
    if (heldMs < double(g_cfg.mirageHoldThresholdMs)) return;

    // Heavy Rain (Shift + S->W back-to-forward) -> dispatched on release, no early materialization.
    const bool rainCond = g_lock.shiftHeld &&
                          (g_mirage.rmbPressedWithBackToFwd || nowSec <= g_ymt.backToFwdUntilSec);
    if (rainCond) return;

    // Storm (Shift + S) -> dispatched on release, no early materialization.
    const bool stormCond = g_lock.shiftHeld && sDown &&
                           (!wDown || g_ymt.shiftSLastDownSec > g_ymt.shiftWLastDownSec);
    if (stormCond) return;

    // Blistering (Shift + W) -> materialize the standby "/ \" formation now.
    const bool blisterCond = g_lock.shiftHeld && wDown;
    if (blisterCond) {
        g_mirage.chargeAttempted = true;
        if (CastBlisteringBlades(player, nowSec, /*holdUntilRelease=*/true)) {
            g_mirage.chargedSkill = YamatoProgression::kSkillBlistering;
            YAMATO_TRACE("Mirage charge: Blistering STANDBY armed (RMB held %.0fms)", heldMs);
        } else {
            YAMATO_TRACE("Mirage charge aborted: Blistering (skill locked or not enough DT)");
        }
        return;
    }

    // Plain long RMB hold -> Spiral formation standby.
    // Guard: never arm the Spiral standby while the release path would still pick Storm / Heavy
    // Rain (Shift released inside the 120ms grace window) -- otherwise the Spiral standby would
    // swallow a Storm that the player is still holding the modifier for.
    {
        const bool shiftGrace = g_lock.shiftHeld || ((nowSec - g_ymt.shiftLastDownSec) <= 0.12);
        const bool wGrace     = wDown || ((nowSec - g_ymt.shiftWLastDownSec) <= 0.12);
        const bool sGrace     = sDown || ((nowSec - g_ymt.shiftSLastDownSec) <= 0.12);
        if (shiftGrace && (g_mirage.rmbPressedWithBackToFwd || nowSec <= g_ymt.backToFwdUntilSec)) return;
        if (shiftGrace && sGrace && (!wGrace || g_ymt.shiftWLastDownSec >= g_ymt.shiftSLastDownSec)) return;
    }

    g_mirage.chargeAttempted = true;
    if (CastSpiralBlades(wmc, player, nowSec, /*holdUntilRelease=*/true)) {
        g_mirage.chargedSkill = YamatoProgression::kSkillSpiral;
        YAMATO_TRACE("Mirage charge: Spiral STANDBY armed (RMB held %.0fms)", heldMs);
    } else {
        YAMATO_TRACE("Mirage charge aborted: Spiral (skill locked or not enough DT)");
    }
}

void OnMirageFireRelease(void* wmc, void* player, double nowSec, bool wDown, bool sDown) {
    if (!g_mirage.rmbHeld) return;
    bool hadBackToFwd = g_mirage.rmbPressedWithBackToFwd;
    g_mirage.rmbHeld                 = false;
    g_mirage.rmbPressedWithBackToFwd = false;
    g_mirage.chargeAttempted         = false;

    // ---- STANDBY LAUNCH (RMB released) -------------------------------------
    if (g_mirage.chargedSkill == YamatoProgression::kSkillBlistering) {
        g_mirage.chargedSkill = -1;
        Vec3 pPos{};
        const bool hasPlayer = IsValidPtr(player) && GetActorPos(player, pPos);
        int armed = 0;
        for (auto& b : g_mirage.blades) {
            if (b.skillIdx != YamatoProgression::kSkillBlistering) continue;
            if (b.state != BladeState::Condensing || !b.waitForRmbRelease) continue;
            b.waitForRmbRelease = false;
            const int slot = (b.formationSlot >= 0) ? b.formationSlot : armed;
            // Slot 0 fires on the release frame, the remaining 7 follow at 50ms intervals.
            b.launchAtSec = nowSec + double(std::max(0, slot)) * 0.050;
            b.expireAtSec = b.launchAtSec + 1.80;
            // Freeze the offset so the not-yet-fired blades keep hugging the player for the next 0.35s.
            if (hasPlayer) b.localOffset = VSub(b.pos, pPos);
            ++armed;
        }
        YAMATO_TRACE("Mirage release: Blistering STANDBY launched (%d blades, 50ms stagger)", armed);
        return;
    }

    if (g_mirage.chargedSkill == YamatoProgression::kSkillSpiral) {
        g_mirage.chargedSkill = -1;
        int armed = 0;
        for (auto& b : g_mirage.blades) {
            if (b.skillIdx != YamatoProgression::kSkillSpiral) continue;
            if (b.state != BladeState::SpiralOrbit || !b.waitForRmbRelease) continue;
            b.waitForRmbRelease = false;
            // The 9s orbit lifetime only starts counting NOW (on release).
            b.expireAtSec = nowSec + double(g_cfg.spiralDurationSec);
            ++armed;
        }
        Vec3 pPos{};
        if (IsValidPtr(player) && GetActorPos(player, pPos)) {
            TriggerSpiralInitialStagger(wmc, player, pPos);
        }
        YAMATO_TRACE("Mirage release: Spiral STANDBY started (%d blades, dur=%.1fs)",
               armed, static_cast<double>(g_cfg.spiralDurationSec));
        return;
    }

    // ---- ORIGINAL RELEASE DISPATCH (short tap / Heavy Rain / Storm / plain cast) ----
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
    // 0. If player refunded/reset a Mirage skill while paused, cleanly cancel any now-locked active formations
    if (g_mirage.rain.active && !YamatoProgression::IsSkillUnlocked(YamatoProgression::kSkillHeavyRain)) {
        g_mirage.rain.active = false;
    }
    if (!g_mirage.blades.empty()) {
        g_mirage.blades.erase(
            std::remove_if(g_mirage.blades.begin(), g_mirage.blades.end(),
                           [](const ActiveMirageBlade& b) {
                               return (b.skillIdx >= 0) && !YamatoProgression::IsSkillUnlocked(b.skillIdx);
                           }),
            g_mirage.blades.end());
    }

    // 1. Update Heavy Rain overhead spawner
    if (g_mirage.rain.active && nowSec >= g_mirage.rain.nextSpawnSec) {
        void* liveRainEnemy = ResolveLiveRegisteredHumanAi(
            reinterpret_cast<uintptr_t>(g_mirage.rain.primaryEnemy), g_mirage.rain.primaryEnemyHm);
        if (!liveRainEnemy) {
            g_mirage.rain.primaryEnemy   = nullptr;
            g_mirage.rain.primaryEnemyHm = 0;
        } else if (!IsEnemyDead(liveRainEnemy)) {
            Vec3 ep{};
            if (GetActorPos(liveRainEnemy, ep)) g_mirage.rain.centerGround = ep;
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
        b.dmgMul      = YamatoProgression::GetMirageSkillDamageMul(YamatoProgression::kSkillHeavyRain);
        b.skillIdx    = YamatoProgression::kSkillHeavyRain;
        b.styleCast = g_mirage.rain.styleCast;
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
    bool stormPierceSfxPlayed = false;
    bool blisterSfxPlayed     = false;

    for (size_t i = 0; i < g_mirage.blades.size();) {
        ActiveMirageBlade& b = g_mirage.blades[i];

        if (nowSec >= b.expireAtSec || b.hitsLeft <= 0) {
            if (b.state == BladeState::StuckWall) {
                YAMATO_TRACE("Mirage vanished: state=StuckWall pos=(%.1f,%.1f,%.1f)",
                       b.pos.x, b.pos.y, b.pos.z);
            } else if (b.state == BladeState::StuckEnemy) {
                YAMATO_TRACE("Mirage vanished: state=StuckEnemy (enemyDead=0 timeout) e=%p pos=(%.1f,%.1f,%.1f)",
                       b.stuckEnemy, b.pos.x, b.pos.y, b.pos.z);
            } else if (b.state == BladeState::Flying && !b.isRainBlade && !b.isStormBlade) {
                YAMATO_TRACE("Mirage expired mid-air: dist=%.1fm pos=(%.1f,%.1f,%.1f)",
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
            // Immediately vanish if zombie dies or AIManager evicts it! Otherwise follow zombie chest/torso!
            void* liveStuck = ResolveLiveRegisteredHumanAi(
                reinterpret_cast<uintptr_t>(b.stuckEnemy), b.stuckEnemyHm);
            if (!liveStuck || IsEnemyDead(liveStuck)) {
                YAMATO_TRACE("Mirage vanished: state=StuckEnemy (enemyDead=1) e=%p pos=(%.1f,%.1f,%.1f)",
                       b.stuckEnemy, b.pos.x, b.pos.y, b.pos.z);
                g_mirage.blades.erase(g_mirage.blades.begin() + static_cast<ptrdiff_t>(i));
                continue;
            }
            b.stuckEnemy = liveStuck;
            Vec3 ep{}, eh{};
            if (GetActorPos(liveStuck, ep)) {
                if (!GetEnemyHeadPos(liveStuck, eh)) eh = {ep.x, ep.y + 1.65f, ep.z};
                Vec3 spinePt = {
                    ep.x + (eh.x - ep.x) * b.stuckSpineT,
                    ep.y + (eh.y - ep.y) * b.stuckSpineT,
                    ep.z + (eh.z - ep.z) * b.stuckSpineT
                };
                b.pos = VAdd(spinePt, b.localOffset);
                b.prevPos = b.pos;
            }
            ++i;
            continue;
        }

        // =========================================================================
        // STANDBY (RMB still held): hover in formation, NO launch / NO rotation /
        // NO damage. The blades are released by OnMirageFireRelease (or by the
        // ghost-standby failsafe below when the RMB state was lost).
        // =========================================================================
        if (b.waitForRmbRelease) {
            if (!g_mirage.rmbHeld) {
                // Failsafe: the RMB was released (or the input state was lost) without the
                // release edge ever reaching us -> auto-arm the formation so no blade can
                // stay stuck in standby forever (level change / menu / focus loss / sheath).
                b.waitForRmbRelease = false;
                if (b.state == BladeState::Condensing && b.skillIdx == YamatoProgression::kSkillBlistering) {
                    const int slot = (b.formationSlot >= 0) ? b.formationSlot : 0;
                    b.launchAtSec = nowSec + double(std::max(0, slot)) * 0.050;
                    b.expireAtSec = b.launchAtSec + 1.80;
                } else if (b.state == BladeState::SpiralOrbit && b.skillIdx == YamatoProgression::kSkillSpiral) {
                    b.expireAtSec = nowSec + double(g_cfg.spiralDurationSec);
                }
                g_mirage.chargedSkill    = -1;
                g_mirage.chargeAttempted = false;
                continue; // re-processed by the normal path below (no ++i on purpose)
            }

            if (b.state == BladeState::Condensing && b.skillIdx == YamatoProgression::kSkillBlistering) {
                // Blistering STANDBY: re-anchor the 4x2 "/ \" formation to the LIVE camera
                // heading every frame so the 8 blades stay neatly ranked beside the player
                // while the RMB is held (turning the camera or strafing keeps the shape).
                const int   slot = (b.formationSlot >= 0) ? b.formationSlot : 0;
                const int   row  = slot / 2;                       // 0 = top row .. 3 = bottom row
                const float side = (slot % 2 == 0) ? -1.0f : 1.0f; // even = left, odd = right
                const float t      = float(row) / 3.0f;
                const float sideX  = 0.36f + t * 0.52f;
                const float heightY = 1.88f - t * 1.11f;
                const Vec3 fwdFlat  = VNorm({camFwd.x, 0.0f, camFwd.z}, {0.0f, 0.0f, 1.0f});
                const Vec3 rightFlat = VNorm({camRight.x, 0.0f, camRight.z}, {1.0f, 0.0f, 0.0f});
                Vec3 off = VAdd(VAdd(VMul(fwdFlat, 0.72f), VMul(rightFlat, side * sideX)),
                                {0.0f, heightY, 0.0f});
                if (hasPlayer) {
                    b.pos         = VAdd(pPos, off);
                    b.localOffset = off;
                }
                b.prevPos = b.pos;
                void* liveTgt = ResolveLiveRegisteredHumanAi(
                    reinterpret_cast<uintptr_t>(b.targetEnemy), b.targetEnemyHm);
                if (liveTgt && !IsEnemyDead(liveTgt)) {
                    Vec3 head{};
                    if (GetEnemyHeadPos(liveTgt, head)) {
                        b.dir = VNorm(VSub({head.x, head.y - 0.35f, head.z}, b.pos), camFwd);
                    }
                } else {
                    b.dir = VNorm(camFwd, b.dir); // no lock target -> keep all 8 blades parallel & forward
                }
                ++i;
                continue; // NO launch while the RMB is held
            }

            if (b.state == BladeState::SpiralOrbit && b.skillIdx == YamatoProgression::kSkillSpiral) {
                // Spiral STANDBY: the 8 blades hover on their 8 radial angles around the player.
                // b.orbitAngle is NOT advanced and the enemy contact loop is skipped entirely.
                if (hasPlayer) {
                    b.pos = {pPos.x + std::cos(b.orbitAngle) * g_cfg.spiralRadius,
                             pPos.y + 1.02f,
                             pPos.z + std::sin(b.orbitAngle) * g_cfg.spiralRadius};
                    b.dir = {std::cos(b.orbitAngle), 0.0f, std::sin(b.orbitAngle)}; // radial outward
                }
                b.prevPos = b.pos;
                ++i;
                continue; // NO rotation / NO damage while the RMB is held
            }

            // Any other standby blade state: just drop the flag and let the normal path run.
            b.waitForRmbRelease = false;
            ++i;
            continue;
        }

        if (b.state == BladeState::SpiralOrbit) {
            if (!hasPlayer) { ++i; continue; }
            b.prevPos     = b.pos;
            b.orbitAngle -= dt * 2.8f; // ~0.45 rev/sec clockwise (0.25x of original 11.2)
            b.pos = {pPos.x + std::cos(b.orbitAngle) * g_cfg.spiralRadius,
                     pPos.y + 1.02f,
                     pPos.z + std::sin(b.orbitAngle) * g_cfg.spiralRadius};
            b.dir = {std::cos(b.orbitAngle), 0.0f, std::sin(b.orbitAngle)}; // radial outward (tip at +Z)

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
                        float spiralDmg = YamatoProgression::GetCurrentMirageBaseDamage() * b.dmgMul;
                        // The orbiting blade position IS the landing point of this cut, so the
                        // per-part armor can pick head / chest / abdomen from the blade height.
                        ApplyCustomCutToEnemy(b.styleCast, wmc, player, e, 1.0f, true, spiralDmg,
                                              false, 22.0f, 0.0f, pPos, g_cfg.dtGainHitMirage,
                                              0, false, &b.pos);
                        void* liveAfter = ResolveLiveRegisteredHumanAi(ek);
                        if (liveAfter) ReadEnemyHealth(liveAfter, hpAfter, hpMax);
                        PlayMiragePierceSfx(nowSec, 0.62f, 0.050);
                        b.hitsLeft -= 1;
                        YAMATO_TRACE("Spiral hit ENEMY: e=%p dmg=%.1f hp=%.0f->%.0f dead=%d hitsLeft=%d",
                               e, spiralDmg, hpBefore, hpAfter,
                               (!liveAfter || IsEnemyDead(liveAfter)) ? 1 : 0, b.hitsLeft);
                        if (b.hitsLeft <= 0) {
                            PlaySfx(g_sfx.spiralShatter, 0.85f);
                            YAMATO_TRACE("Spiral blade SHATTERED (3/3 hits exhausted)");
                        }
                    }
                }
                FreeTtlVec(hits);
            }
            ++i;
            continue;
        }

        if (b.state == BladeState::Condensing) {
            void* liveTgt = ResolveLiveRegisteredHumanAi(
                reinterpret_cast<uintptr_t>(b.targetEnemy), b.targetEnemyHm);
            if (!liveTgt) {
                b.targetEnemy   = nullptr;
                b.targetEnemyHm = 0;
            }
            if (b.isStormBlade) {
                Vec3 center = b.localOffset;
                if (liveTgt && !IsEnemyDead(liveTgt)) {
                    Vec3 ep{};
                    if (GetActorPos(liveTgt, ep)) {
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
                        PlaySfx(g_sfx.stormVolley, 0.78f);
                    }
                }
            } else {
                const bool isBlistering = (b.skillIdx == YamatoProgression::kSkillBlistering);
                if (isBlistering) {
                    // Blistering: keep the 4x2 "/ \" formation glued to the PLAYER BODY (NOT the camera!)
                    // so strafing keeps the volley shape intact.
                    if (hasPlayer) {
                        b.pos = VAdd(pPos, b.localOffset);
                    }
                    if (liveTgt && !IsEnemyDead(liveTgt)) {
                        Vec3 head{};
                        if (GetEnemyHeadPos(liveTgt, head)) {
                            b.dir = VNorm(VSub({head.x, head.y - 0.35f, head.z}, b.pos), camFwd);
                        }
                    } else {
                        b.dir = VNorm(camFwd, b.dir); // no lock target -> keep all 8 blades parallel & forward
                    }
                } else {
                    // Single: original camera-anchored condense + lock-on aim (unchanged)
                    if (VLen(b.localOffset) > 0.01f) {
                        b.pos = VAdd(camPos, b.localOffset);
                    }
                    if (liveTgt && !IsEnemyDead(liveTgt)) {
                        Vec3 head{};
                        if (GetEnemyHeadPos(liveTgt, head)) {
                            b.dir = VNorm(VSub({head.x, head.y - 0.35f, head.z}, b.pos), camFwd);
                        }
                    }
                }
                b.prevPos = b.pos;
                if (nowSec >= b.launchAtSec) {
                    b.state = BladeState::Flying;
                    if (isBlistering && VLen(b.localOffset) > 0.01f && !blisterSfxPlayed) {
                        blisterSfxPlayed = true;
                        PlaySfx(g_sfx.blisterVolley, 0.92f);
                    } else if (b.skillIdx < 0 && !b.isRainBlade) {
                        // Normal single shot ONLY (skillIdx == -1). Blistering carries
                        // kSkillBlistering, Storm is routed through the isStormBlade branch above,
                        // Spiral never enters Condensing and HeavyRain spawns straight into Flying,
                        // so no skill blade can reach this whoosh.
                        PlaySfx(g_sfx.mirageShot, 0.88f, RandRange(0.96f, 1.05f));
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
            if (b.targetEnemy) {
                void* liveTgt = ResolveLiveRegisteredHumanAi(
                    reinterpret_cast<uintptr_t>(b.targetEnemy), b.targetEnemyHm);
                if (liveTgt) {
                    evalCand(liveTgt);
                } else {
                    b.targetEnemy   = nullptr;
                    b.targetEnemyHm = 0;
                }
            }

            if (!segHits.empty()) {
                std::sort(segHits.begin(), segHits.end(),
                          [](const SegHitCand& a, const SegHitCand& c) { return a.t < c.t; });
                for (const auto& cand : segHits) {
                    void* e = cand.enemy;
                    const uintptr_t ek = reinterpret_cast<uintptr_t>(e);
                    const uintptr_t eHm = SafeReadHealthModPtr(e);
                    const Vec3& ep = cand.ep;
                    float hpBefore = 0.0f, hpMax = 0.0f, hpAfter = 0.0f;
                    ReadEnemyHealth(e, hpBefore, hpMax);

                    const float bladeDmg = YamatoProgression::GetCurrentMirageBaseDamage() * b.dmgMul;
                    if (b.isStormBlade) {
                        // Storm Blades: launch zombie straight into sky in full Ragdoll!
                        Vec3 flatFwd = VNorm({camFwd.x, 0.0f, camFwd.z}, {0, 0, 1});
                        Vec3 vertOrig = {ep.x + flatFwd.x * 0.05f, ep.y - 2.50f, ep.z + flatFwd.z * 0.05f};
                        ApplyCustomCutToEnemy(b.styleCast, wmc, player, e, 1.0f, true, bladeDmg,
                                              true, g_cfg.stormLaunchForce, 3.5f, vertOrig, g_cfg.dtGainHitMirage,
                                              0, false, &cand.hitPt);
                        void* liveAfter = ResolveLiveRegisteredHumanAi(ek, eHm);
                        if (liveAfter) ReadEnemyHealth(liveAfter, hpAfter, hpMax);
                        if (!stormPierceSfxPlayed) {
                            stormPierceSfxPlayed = true;
                            PlayMiragePierceSfx(nowSec, 0.75f, 0.070);
                        }
                        YAMATO_TRACE("Mirage Storm hit ENEMY: e=%p dmg=%.1f hp=%.0f->%.0f dead=%d (Storm launch impulse force=%.1f upLift=3.5)",
                               e, bladeDmg, hpBefore, hpAfter,
                               (!liveAfter || IsEnemyDead(liveAfter)) ? 1 : 0, g_cfg.stormLaunchForce);
                        b.hitsLeft = 0; // Storm blades pierce through and dissipate!
                        hitEnemy = true;
                        break;
                    } else if (b.isRainBlade) {
                        // Heavy Rain: once per enemy per blade -> fixed damage (2.0x M) + 2.8s Pinning / Time-Freeze!
                        if (b.hitCooldowns.find(ek) != b.hitCooldowns.end()) continue;
                        b.hitCooldowns[ek] = nowSec;
                        ApplyCustomCutToEnemy(b.styleCast, wmc, player, e, 1.0f, true, bladeDmg,
                                              false, 0.0f, 0.0f, b.pos, g_cfg.dtGainHitMirage,
                                              0, false, &cand.hitPt);
                        void* liveAfter = ResolveLiveRegisteredHumanAi(ek, eHm);
                        if (liveAfter) {
                            ApplyPinOrPull(liveAfter, nowSec, g_cfg.heavyRainPinSec, false, {});
                            ReadEnemyHealth(liveAfter, hpAfter, hpMax);
                        }
                        bool animFroze = (g_pinnedEnemies.find(ek) != g_pinnedEnemies.end()) && g_pinnedEnemies[ek].animFrozen;
                        YAMATO_TRACE("Mirage HeavyRain hit ENEMY: e=%p dmg=%.1f hp=%.0f->%.0f dead=%d pin=%.1fs (SetDontApplyAnim=%d)",
                               e, bladeDmg, hpBefore, hpAfter,
                               (!liveAfter || IsEnemyDead(liveAfter)) ? 1 : 0, g_cfg.heavyRainPinSec, animFroze ? 1 : 0);
                        // Rain blade continues straight into ground and sticks for 2.0s!
                    } else {
                        // Single (1.0x M) / Blistering (8.5x M): fixed damage + stick visibly on chest until timeout or IsDead()!
                        // Blistering adds a heavy stagger knockback (48.0f) instead of the light 18.0f flinch.
                        const float hitForce = (b.skillIdx == YamatoProgression::kSkillBlistering) ? 48.0f : 18.0f;
                        ApplyCustomCutToEnemy(b.styleCast, wmc, player, e, 1.0f, true, bladeDmg,
                                              false, hitForce, 0.0f, b.prevPos, g_cfg.dtGainHitMirage,
                                              0, false, &cand.hitPt);
                        void* liveAfter = ResolveLiveRegisteredHumanAi(ek, eHm);
                        if (liveAfter) ReadEnemyHealth(liveAfter, hpAfter, hpMax);
                        bool deadNow = (!liveAfter || IsEnemyDead(liveAfter));
                        PlayMiragePierceSfx(nowSec, 0.72f, 0.040);
                        b.state        = BladeState::StuckEnemy;
                        b.stuckEnemy   = liveAfter;
                        b.stuckEnemyHm = liveAfter ? eHm : 0;
                        // Embed deeply along live foot->head spine axis so the blade physically pierces the torso
                        // (wp08_001 mesh spans Z=[-0.218, +0.867] with guard at Z=0).
                        const Vec3& eh = cand.eh;
                        float bodyH   = std::max(0.95f, eh.y - ep.y);
                        float spineT  = std::max(0.42f, std::min(0.92f, (cand.hitPt.y - ep.y) / bodyH));
                        b.stuckSpineT = spineT;
                        Vec3 spinePt  = {
                            ep.x + (eh.x - ep.x) * spineT,
                            ep.y + (eh.y - ep.y) * spineT,
                            ep.z + (eh.z - ep.z) * spineT
                        };
                        Vec3 rel      = VSub(cand.hitPt, spinePt);
                        float along   = rel.x * b.dir.x + rel.y * b.dir.y + rel.z * b.dir.z;
                        Vec3 lat      = VSub(rel, VMul(b.dir, along));
                        float maxLat  = (spineT > 0.84f) ? 0.07f : 0.11f;
                        float latLen  = VLen(lat);
                        if (latLen > maxLat) {
                            lat = VMul(lat, maxLat / latLen);
                        }
                        float guardBack = (spineT > 0.84f) ? 0.38f : 0.42f;
                        b.localOffset = VSub(lat, VMul(b.dir, guardBack));
                        b.pos         = VAdd(spinePt, b.localOffset);
                        b.expireAtSec = nowSec + double(g_cfg.mirageEnemyStickSec);
                        Vec3 toCam    = VNorm(VSub(camPos, b.pos), {0.0f, 1.0f, 0.0f});
                        bool occ      = !HasLineOfSight(player, camPos, VAdd(b.pos, VMul(toCam, 0.55f)));
                        YAMATO_TRACE("Mirage hit ENEMY (skill=%d mul=%.1fx): e=%p dmg=%.1f hp=%.0f->%.0f dead=%d dist=%.1fm occluded=%d",
                               b.skillIdx, b.dmgMul, e, bladeDmg, hpBefore, hpAfter, deadNow ? 1 : 0,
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
                YAMATO_TRACE("Mirage hit WALL: pos=(%.1f,%.1f,%.1f) dist=%.1fm occluded=%d",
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
    if (g_gameBase &&
        IsReadablePtr(reinterpret_cast<const void*>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_MENULEVEL.get()), sizeof(void*))) {
        void* menuLvl = *reinterpret_cast<void**>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_MENULEVEL.get());
        if (IsReadablePtr(menuLvl, 0xAB0)) {
            const auto* b = reinterpret_cast<const uint8_t*>(menuLvl);
            st  = *reinterpret_cast<const int32_t*>(b + 0xA8C);
            scr = *reinterpret_cast<const int32_t*>(b + 0xA98);
            sub = *reinterpret_cast<const int32_t*>(b + 0xAA0);
            md  = *reinterpret_cast<const int32_t*>(b + 0xAA4);
            active = (scr >= 0) || (sub >= 0) || (md != 0);
        }
    }
    if (outScr)   *outScr   = scr;
    if (outSub)   *outSub   = sub;
    if (outState) *outState = st;
    if (outMode)  *outMode  = md;
    return active;
}

bool QueryLiveGameMainMenu(int32_t* outScr, int32_t* outSub, int32_t* outMode) {
    int32_t scr = -1, sub = -1, st = 0, md = 0;
    QueryLiveGameMenuActive(&scr, &sub, &st, &md);
    if (outScr) *outScr = scr;
    if (outSub) *outSub = sub;
    if (outMode) *outMode = md;
    // Only EMenuState::main identifies the title/main menu. ESC pause is state 3/4,
    // so neither pausing gameplay nor a level-load transition can clear the slot.
    return st == 2;
}

// ttl::string layout: +0x00 const char* data, +0x08 uint32_t length (+0x0C capacity).
// Validate the length field AND the actual bytes before copying (MinGW-safe, no SEH).
bool ReadTtlStringKey(const void* object, size_t dataOffset, char* outKey, size_t outCap) {
    if (!outKey || outCap < 2 || !IsReadablePtr(object, dataOffset + 0x0C)) return false;
    const auto* bytes = reinterpret_cast<const uint8_t*>(object);
    const char* ptr = *reinterpret_cast<const char* const*>(bytes + dataOffset);
    const uint32_t len = *reinterpret_cast<const uint32_t*>(bytes + dataOffset + 0x08);
    if (!ptr || len == 0 || len >= 128 || !IsReadablePtr(ptr, static_cast<size_t>(len))) return false;
    if (std::memchr(ptr, '\0', len) != nullptr) return false;

    char raw[128] = {};
    std::memcpy(raw, ptr, len);
    return YamatoProgression::NormalizeSaveSlotKey(raw, outKey, outCap);
}

// SessionDI::LoadSavedGameState(this, const ttl::string* saveName, ...)
// The hook captures the EXACT save slot the player just loaded, which is the only
// reliable source when a slot switch happens without a preceding save.
using FnSessionLoadSavedState = uint8_t(__fastcall*)(
    void* self, const void* saveNameTtl, uintptr_t a3, uintptr_t a4,
    uintptr_t a5, uintptr_t a6, uintptr_t a7, uintptr_t a8, uintptr_t a9);

uint8_t __fastcall Hook_SessionLoadSavedState(
    void* self, const void* saveNameTtl, uintptr_t a3, uintptr_t a4,
    uintptr_t a5, uintptr_t a6, uintptr_t a7, uintptr_t a8, uintptr_t a9) {
    char keyBuf[128] = {};
    if (ReadTtlStringKey(saveNameTtl, 0, keyBuf, sizeof(keyBuf)) && keyBuf[0]) {
        AcquireSRWLockExclusive(&g_hookedSaveLock);
        std::snprintf(g_hookedLoadSaveKey, sizeof(g_hookedLoadSaveKey), "%s", keyBuf);
        ReleaseSRWLockExclusive(&g_hookedSaveLock);
        LogMsg("Hook LoadSavedGameState: captured save_key='%s'", keyBuf);
    }
    return g_detLoadSavedState.Original<FnSessionLoadSavedState>()(
        self, saveNameTtl, a3, a4, a5, a6, a7, a8, a9);
}

// Active save-slot resolution with explicit source priority.
// Rationale: profile+0x1C0 is "LastUsedSave" and stays on the OLD slot name when a
// slot switch happens without a preceding save, so it is only a last-resort fallback.
// Priority: 1) hook-captured key  2) SaveGameManager+0x10 (loaded save name)
//           3) SaveGameManager+0x48 (save name)  4) CGame+0x50 -> profile+0x1C0.
bool QueryActiveSaveSlotKey(char* outKey, size_t outCap, bool logSources = false) {
    if (!outKey || outCap < 2) return false;
    outKey[0] = '\0';
    if (!g_gameBase) return false;

    char hookKey[128]  = {};
    char sg10Key[128]  = {};
    char sg48Key[128]  = {};
    char profKey[128]  = {};

    // Priority 1: key captured by the LoadSavedGameState hook (authoritative).
    AcquireSRWLockShared(&g_hookedSaveLock);
    std::snprintf(hookKey, sizeof(hookKey), "%s", g_hookedLoadSaveKey);
    ReleaseSRWLockShared(&g_hookedSaveLock);

    // Priority 2/3: SaveGameManager (g_SgManager) +0x10 then +0x48.
    if (IsReadablePtr(reinterpret_cast<const void*>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_SAVEGAME.get()), sizeof(void*))) {
        void* sgMgr = *reinterpret_cast<void**>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_SAVEGAME.get());
        if (IsReadablePtr(sgMgr, 0x50)) {
            ReadTtlStringKey(sgMgr, 0x10, sg10Key, sizeof(sg10Key));
            ReadTtlStringKey(sgMgr, 0x48, sg48Key, sizeof(sg48Key));
        }
    }

    // Priority 4 (fallback only): CGame+0x50 profile -> profile+0x1C0 ttl::string.
    if (IsReadablePtr(reinterpret_cast<const void*>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_GAMEDI.get()), sizeof(void*))) {
        void* gGame = *reinterpret_cast<void**>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_GAMEDI.get());
        if (IsReadablePtr(gGame, 0x58)) {
            void* profile = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(gGame) + 0x50);
            ReadTtlStringKey(profile, 0x1C0, profKey, sizeof(profKey));
        }
    }

    const char* chosen = nullptr;
    const char* src    = "none";
    if (hookKey[0])      { chosen = hookKey; src = "hook"; }
    else if (sg10Key[0]) { chosen = sg10Key; src = "sg10"; }
    else if (sg48Key[0]) { chosen = sg48Key; src = "sg48"; }
    else if (profKey[0]) { chosen = profKey; src = "prof1C0"; }

    if (logSources) {
        LogMsg("SaveSlot probe: chosen='%s' (src=%s) | hook='%s' sg10='%s' sg48='%s' prof='%s'",
               chosen ? chosen : "", src, hookKey, sg10Key, sg48Key, profKey);
    }

    if (!chosen) {
        outKey[0] = '\0';
        return false;
    }
    std::snprintf(outKey, outCap, "%s", chosen);
    return true;
}

double g_prevTickSec = 0.0;
bool g_prevWinLmb = false;
bool g_prevWinRmb = false;
bool g_prevHoldingLog = false;
bool  g_wmcHoldingSynced  = false;
bool  g_wmcLastHolding    = false;
void* g_wmcLastPtr        = nullptr;
int  g_prevInputGateLog = -1;
int  g_prevMenuLog = -1;

// =========================================================================
// Opt-in In-Process QPC Preset Player (strictly disabled unless EnableTestPresetPlayback=1)
// =========================================================================
enum class PresetEvtType {
    LmbDown, LmbUp, RmbDown, RmbUp,
    SpaceDown, SpaceUp, ShiftDown, ShiftUp,
    WDown, WUp, SDown, SUp
};

struct PresetEvent {
    double        tMs  = 0.0;
    PresetEvtType type = PresetEvtType::LmbDown;
};

struct PresetBlock {
    std::string              name;
    double                   postWaitMs = 1200.0;
    std::vector<PresetEvent> events;
};

struct PresetPlayerState {
    double                   lastPollSec   = 0.0;
    std::vector<PresetBlock> queue;
    size_t                   curBlockIdx   = 0;
    bool                     active        = false;
    bool                     inBlock       = false;
    double                   waitStartSec  = 0.0;
    double                   blockStartSec = 0.0;
    size_t                   nextEventIdx  = 0;
    double                   lastEventMs   = 0.0;

    bool vLmb   = false;
    bool vRmb   = false;
    bool vSpace = false;
    bool vShift = false;
    bool vW     = false;
    bool vS     = false;

    void ClearVirtualButtons() {
        vLmb = vRmb = vSpace = vShift = vW = vS = false;
    }
} g_presetPlayer;

// One auto-reset event signal authorizes one T06 combo. Never hold the event
// across frames: closing the controller stops virtual input even after a crash.
void TickJcStress(double now, bool allowed, bool& down) {
    static ULONGLONG pollAt = 0;
    static double start = 0;
    static int released = 0;
    const auto tick = GetTickCount64();
    if (!g_jcStressActive && tick < pollAt) return;
    if (tick >= pollAt || !allowed) {
        pollAt = tick + (g_jcStressActive ? 50 : 250);
        wchar_t name[80];
        std::swprintf(name, 80, L"Local\\YamatoJcT06_%lu", GetCurrentProcessId());
        HANDLE event = OpenEventW(SYNCHRONIZE, FALSE, name);
        if (!g_jcStressActive && event && allowed && !g_prevWinLmb &&
            !g_ymt.lmbHeld && g_ymt.move == YamatoMove::None && g_ymt.activeSpheres.empty() &&
            WaitForSingleObject(event, 0) == WAIT_OBJECT_0) {
            g_jcStressActive = true;
            start = now;
            released = 0;
            pollAt = tick + 50;
            YAMATO_TRACE("JCCheck begin");
        }
        if (event) CloseHandle(event);
        else allowed = false;
    }
    if (!g_jcStressActive) return;
    if (!allowed || now - start > 7.0 || (GetAsyncKeyState(VK_F12) & 0x8000)) {
        g_jcStressActive = false;
        g_prevWinLmb = g_ymt.lmbHeld = false;
        g_ymt.chargeAccumMs = 0;
        down = false;
        YAMATO_TRACE("JCCheck abort released=%d", released);
        return;
    }
    down = false;
    if (released == 4) {
        if (g_ymt.move == YamatoMove::None && g_ymt.activeSpheres.empty()) {
            g_jcStressActive = false;
            YAMATO_TRACE("JCCheck end");
        }
        return;
    }
    // Measure from the real press/release edges, so frame rounding does not
    // accumulate across the three Just Release windows.
    const double target[] = {0.6833, 1.330, 0.582, 0.582};
    if (!g_prevWinLmb || now - start < target[released]) {
        down = true;
    } else {
        ++released;
        start = now;
    }
}

bool ParsePresetEventToken(const char* tok, PresetEvtType& outType) {
    if (!tok || !tok[0]) return false;
    if (_stricmp(tok, "LMB_DOWN")   == 0) { outType = PresetEvtType::LmbDown;   return true; }
    if (_stricmp(tok, "LMB_UP")     == 0) { outType = PresetEvtType::LmbUp;     return true; }
    if (_stricmp(tok, "RMB_DOWN")   == 0) { outType = PresetEvtType::RmbDown;   return true; }
    if (_stricmp(tok, "RMB_UP")     == 0) { outType = PresetEvtType::RmbUp;     return true; }
    if (_stricmp(tok, "SPACE_DOWN") == 0) { outType = PresetEvtType::SpaceDown; return true; }
    if (_stricmp(tok, "SPACE_UP")   == 0) { outType = PresetEvtType::SpaceUp;   return true; }
    if (_stricmp(tok, "SHIFT_DOWN") == 0) { outType = PresetEvtType::ShiftDown; return true; }
    if (_stricmp(tok, "SHIFT_UP")   == 0) { outType = PresetEvtType::ShiftUp;   return true; }
    if (_stricmp(tok, "W_DOWN")     == 0) { outType = PresetEvtType::WDown;     return true; }
    if (_stricmp(tok, "W_UP")       == 0) { outType = PresetEvtType::WUp;       return true; }
    if (_stricmp(tok, "S_DOWN")     == 0) { outType = PresetEvtType::SDown;     return true; }
    if (_stricmp(tok, "S_UP")       == 0) { outType = PresetEvtType::SUp;       return true; }
    return false;
}

void TryPollPresetQueue(double nowSec) {
    if (!g_cfg.enableTestPresetPlayback || g_presetPlayer.active || !g_modDir[0]) return;
    if (g_presetPlayer.lastPollSec > 0.0 && (nowSec - g_presetPlayer.lastPollSec) < 0.25) return;
    g_presetPlayer.lastPollSec = nowSec;

    char qPath[MAX_PATH] = {};
    char donePath[MAX_PATH] = {};
    std::snprintf(qPath, sizeof(qPath), "%s\\preset_queue.txt", g_modDir);
    DWORD attr = GetFileAttributesA(qPath);
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) return;

    FILE* fp = std::fopen(qPath, "rb");
    if (!fp) return;

    std::vector<PresetBlock> parsed;
    bool inCur = false;
    PresetBlock cur{};
    char lineBuf[512] = {};
    while (std::fgets(lineBuf, sizeof(lineBuf), fp)) {
        char* p = lineBuf;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        // Strip UTF-8 BOM if present on first line
        if (static_cast<unsigned char>(p[0]) == 0xEF &&
            static_cast<unsigned char>(p[1]) == 0xBB &&
            static_cast<unsigned char>(p[2]) == 0xBF) {
            p += 3;
        }
        if (*p == '\0' || *p == '#' || *p == ';') continue;

        char tok1[128] = {};
        char tok2[128] = {};
        double val3 = 1200.0;
        int n = std::sscanf(p, "%127s %127s %lf", tok1, tok2, &val3);
        if (n <= 0) continue;

        if (_stricmp(tok1, "PRESET") == 0 && n >= 2) {
            if (inCur) {
                std::stable_sort(cur.events.begin(), cur.events.end(),
                                 [](const PresetEvent& a, const PresetEvent& b) { return a.tMs < b.tMs; });
                parsed.push_back(std::move(cur));
            }
            cur = PresetBlock{};
            cur.name = tok2;
            cur.postWaitMs = (n >= 3 && val3 >= 0.0) ? val3 : 1200.0;
            inCur = true;
        } else if (_stricmp(tok1, "END") == 0) {
            if (inCur) {
                std::stable_sort(cur.events.begin(), cur.events.end(),
                                 [](const PresetEvent& a, const PresetEvent& b) { return a.tMs < b.tMs; });
                parsed.push_back(std::move(cur));
                cur = PresetBlock{};
                inCur = false;
            }
        } else if (inCur && n >= 2) {
            char* endPtr = nullptr;
            double tMs = std::strtod(tok1, &endPtr);
            PresetEvtType evtType{};
            if (endPtr != tok1 && ParsePresetEventToken(tok2, evtType)) {
                cur.events.push_back({std::max(0.0, tMs), evtType});
            }
        }
    }
    std::fclose(fp);

    if (inCur && !cur.name.empty()) {
        std::stable_sort(cur.events.begin(), cur.events.end(),
                         [](const PresetEvent& a, const PresetEvent& b) { return a.tMs < b.tMs; });
        parsed.push_back(std::move(cur));
    }

    std::snprintf(donePath, sizeof(donePath), "%s\\preset_queue.done.txt", g_modDir);
    MoveFileExA(qPath, donePath, MOVEFILE_REPLACE_EXISTING);

    if (parsed.empty()) {
        LogMsg("PresetQueue: preset_queue.txt contained 0 valid blocks (moved to preset_queue.done.txt)");
        return;
    }

    g_presetPlayer.queue        = std::move(parsed);
    g_presetPlayer.curBlockIdx  = 0;
    g_presetPlayer.active       = true;
    g_presetPlayer.inBlock      = false;
    g_presetPlayer.waitStartSec = nowSec;
    g_presetPlayer.ClearVirtualButtons();
    LogMsg("PresetQueue: loaded %zu preset(s) from preset_queue.txt", g_presetPlayer.queue.size());
}

void TickPresetPlayer(double nowSec, bool onGndNow) {
    if (!g_presetPlayer.active) return;
    if (g_presetPlayer.curBlockIdx >= g_presetPlayer.queue.size()) {
        g_presetPlayer.ClearVirtualButtons();
        g_presetPlayer.active = false;
        g_presetPlayer.inBlock = false;
        g_presetPlayer.queue.clear();
        return;
    }

    const PresetBlock& blk = g_presetPlayer.queue[g_presetPlayer.curBlockIdx];

    if (!g_presetPlayer.inBlock) {
        bool ready = (g_ymt.move == YamatoMove::None && onGndNow) ||
                     ((nowSec - g_presetPlayer.waitStartSec) >= 3.0);
        if (!ready) {
            g_presetPlayer.ClearVirtualButtons();
            return;
        }

        // Start preset block from pristine idle grounded state
        g_presetPlayer.ClearVirtualButtons();
        g_ymt.jjcChainCount       = 0;
        g_state.currentJjcChain   = 0;
        g_ymt.bufferedMeleeAttack = false;

        g_presetPlayer.inBlock       = true;
        g_presetPlayer.blockStartSec = nowSec;
        g_presetPlayer.nextEventIdx  = 0;
        g_presetPlayer.lastEventMs   = blk.events.empty() ? 0.0 : blk.events.back().tMs;
        LogMsg("PresetStart: %s events=%zu postWaitMs=%.1f",
               blk.name.c_str(), blk.events.size(), blk.postWaitMs);
    }

    double elMs = (nowSec - g_presetPlayer.blockStartSec) * 1000.0;
    bool lmbChg = false, rmbChg = false, spcChg = false, shfChg = false, wChg = false, sChg = false;
    while (g_presetPlayer.nextEventIdx < blk.events.size() &&
           blk.events[g_presetPlayer.nextEventIdx].tMs <= elMs) {
        const PresetEvent& ev = blk.events[g_presetPlayer.nextEventIdx];
        // Prevent opposite edges of the same button from cancelling each other inside a single frame
        bool conflict = false;
        switch (ev.type) {
            case PresetEvtType::LmbDown:   case PresetEvtType::LmbUp:   conflict = lmbChg; break;
            case PresetEvtType::RmbDown:   case PresetEvtType::RmbUp:   conflict = rmbChg; break;
            case PresetEvtType::SpaceDown: case PresetEvtType::SpaceUp: conflict = spcChg; break;
            case PresetEvtType::ShiftDown: case PresetEvtType::ShiftUp: conflict = shfChg; break;
            case PresetEvtType::WDown:     case PresetEvtType::WUp:     conflict = wChg;   break;
            case PresetEvtType::SDown:     case PresetEvtType::SUp:     conflict = sChg;   break;
        }
        if (conflict) break;

        switch (ev.type) {
            case PresetEvtType::LmbDown:   g_presetPlayer.vLmb   = true;  lmbChg = true; break;
            case PresetEvtType::LmbUp:     g_presetPlayer.vLmb   = false; lmbChg = true; break;
            case PresetEvtType::RmbDown:   g_presetPlayer.vRmb   = true;  rmbChg = true; break;
            case PresetEvtType::RmbUp:     g_presetPlayer.vRmb   = false; rmbChg = true; break;
            case PresetEvtType::SpaceDown: g_presetPlayer.vSpace = true;  spcChg = true; break;
            case PresetEvtType::SpaceUp:   g_presetPlayer.vSpace = false; spcChg = true; break;
            case PresetEvtType::ShiftDown: g_presetPlayer.vShift = true;  shfChg = true; break;
            case PresetEvtType::ShiftUp:   g_presetPlayer.vShift = false; shfChg = true; break;
            case PresetEvtType::WDown:     g_presetPlayer.vW     = true;  wChg   = true; break;
            case PresetEvtType::WUp:       g_presetPlayer.vW     = false; wChg   = true; break;
            case PresetEvtType::SDown:     g_presetPlayer.vS     = true;  sChg   = true; break;
            case PresetEvtType::SUp:       g_presetPlayer.vS     = false; sChg   = true; break;
        }
        g_presetPlayer.nextEventIdx += 1;
    }

    if (g_presetPlayer.nextEventIdx >= blk.events.size() &&
        elMs >= (g_presetPlayer.lastEventMs + blk.postWaitMs)) {
        g_presetPlayer.ClearVirtualButtons();
        LogMsg("PresetEnd: %s elapsedMs=%.1f", blk.name.c_str(), elMs);
        g_presetPlayer.inBlock      = false;
        g_presetPlayer.curBlockIdx += 1;
        g_presetPlayer.waitStartSec = nowSec;
        if (g_presetPlayer.curBlockIdx >= g_presetPlayer.queue.size()) {
            g_presetPlayer.active = false;
            g_presetPlayer.queue.clear();
            LogMsg("PresetQueue: all presets completed.");
        }
    }
}

struct AtomicTickGuard {
    std::atomic<bool>& flag;
    ~AtomicTickGuard() { flag.store(false, std::memory_order_release); }
};

inline bool IsWmcMeleeThrowAttackType(int32_t atk) {
    return atk >= 0x10 && atk <= 0x13; // 16=ThrowHold, 17=ThrowRelease, 18=ThrowCancel, 19=ThrowPrep
}

void ClearYamatoWmcThrowState(void* wmc, void* player) {
    if (IsReadablePtr(wmc, 0x850)) {
        auto* b = reinterpret_cast<uint8_t*>(wmc);
        b[0x38]  = 0; // m_bAimToggle
        *reinterpret_cast<float*>(b + 0x2E0) = 0.0f; // RMB zoom/throw hold timer (0xDC04C0)
        b[0x314] = 0; // m_bMeleeThrowAim (gates reticle, target lock & 0x10..0x13 selection)
        *reinterpret_cast<float*>(b + 0x778) = 0.0f; // throw-aim charge timer (+0xDB205D)
        b[0x77C] = 0; // throw-aim ready flag (+0xDB2082)
        b[0x840] = 0; // auto-throw 0xDA gate (+0xDB2135)
        b[0x841] = 0;
        int32_t queuedAtk = *reinterpret_cast<const int32_t*>(b + 0x11C);
        if (IsWmcMeleeThrowAttackType(queuedAtk)) {
            *reinterpret_cast<int32_t*>(b + 0x11C) = -1;
        }
    }
    if (IsReadablePtr(player, 0xB24)) {
        *reinterpret_cast<uint8_t*>(reinterpret_cast<uint8_t*>(player) + 0xB22) = 0;
    }
}

void* g_lastTickPlayer = nullptr;
void* g_lastTickLevel  = nullptr;

// Force WeaponMeleeController::CheckWeaponChanged (Steam 0x00DC1450 / Epic 0x00DC08F0)
// to rebuild its per-slot duration/begin/rest/event510 cache tables (+0x32C/+0x388/+0x3E4/+0x440).
// The engine only compares cached ItemType (+0x138), so switching between DMC5_Yamato and any
// other ItemType_TwoHandedCloseStick (0x10) weapon leaves Yamato's trimmed JC/swing durations live.
void InvalidateWmcWeaponCache(void* wmc, const char* reason, bool resetActiveAttack) {
    if (!IsReadablePtr(wmc, 0x400)) return;
    auto* b = reinterpret_cast<uint8_t*>(wmc);
    const int32_t prevType = *reinterpret_cast<const int32_t*>(b + 0x138);
    const int32_t prevAtk  = *reinterpret_cast<const int32_t*>(b + 0x110);
    const float   s0       = *reinterpret_cast<const float*>(b + 0x32C + 0 * sizeof(float));
    const float   s1       = *reinterpret_cast<const float*>(b + 0x32C + 1 * sizeof(float));
    const float   s10      = *reinterpret_cast<const float*>(b + 0x32C + 10 * sizeof(float));

    if (resetActiveAttack) {
        *reinterpret_cast<int32_t*>(b + 0x328) = 0;  // charge substate
        *reinterpret_cast<int32_t*>(b + 0x278) = -1; // bounce state
        *reinterpret_cast<int32_t*>(b + 0x11C) = -1; // queued attack
        if (prevAtk != -1) {
            if (g_detWmcSetCurAtk.Original<FnWmcSetCurrentAttack>()) {
                g_detWmcSetCurAtk.Original<FnWmcSetCurrentAttack>()(wmc, -1, false);
            } else if (g_fnSetCurrentAttack) {
                g_fnSetCurrentAttack(wmc, -1, false);
            }
        }
    }

    *reinterpret_cast<int32_t*>(b + 0x138) = 0; // WMC ctor default; forces InitForWeapon on check
    if (g_fnWmcCheckWeaponChanged) {
        g_fnWmcCheckWeaponChanged(wmc);
    }
    const int32_t newType  = *reinterpret_cast<const int32_t*>(b + 0x138);
    const float   newS0    = *reinterpret_cast<const float*>(b + 0x32C + 0 * sizeof(float));
    const float   newS1    = *reinterpret_cast<const float*>(b + 0x32C + 1 * sizeof(float));
    const float   newS10   = *reinterpret_cast<const float*>(b + 0x32C + 10 * sizeof(float));
    const float   newChBeg = *reinterpret_cast<const float*>(b + 0x388 + 10 * sizeof(float));
    LogMsg("WMC weapon cache refreshed (%s): type 0x%X->0x%X prevAtk=%d dur(s0=%.3f->%.3f s1=%.3f->%.3f s10=%.3f->%.3f ch_begin=%.3f)",
           reason ? reason : "unknown", prevType, newType, prevAtk,
           s0, newS0, s1, newS1, s10, newS10, newChBeg);
}

// Purges all cross-frame raw engine pointers & level-scoped combat state WITHOUT dereferencing
// any potentially destroyed old-level objects (prevents UAF on Level OnDestroy / map teleport / respawn).
void PurgeCrossLevelCombatState(const char* reason, void* prevPlayer, void* newPlayer,
                                void* prevLevel, void* newLevel) {
    g_style.reset();
    ResetStyleAnnouncerState();
    g_styleActive = false;
    g_styleLastHp = -1.0f;
    if (g_jcStressActive) {
        bool unused = false;
        TickJcStress(0, false, unused);
    }
    g_ymt.lastWmc                = nullptr;
    g_wmcHoldingSynced           = false;
    g_wmcLastHolding             = false;
    g_wmcLastPtr                 = nullptr;
    g_ymt.move                   = YamatoMove::None;
    g_ymt.hit1Pending                = false;
    g_ymt.rapidMidCutPending         = false;
    g_ymt.rapidDashUntilSec          = 0.0;
    g_ymt.rapidDashAirFrames         = 0;
    g_ymt.rapidSlashCooldownUntilSec = 0.0;
    g_ymt.lastOnGroundSec            = -10.0;
    g_ymt.meleeSwingStartedAtSec = -10.0;
    g_ymt.jcAnimFiredAtSec       = -10.0;
    CancelPendingNoto();
    g_ymt.lmbHeld                = false;
    g_ymt.chargeAccumMs          = 0.0;
    g_ymt.chargeCompletePinged   = false;
    g_ymt.sheathFlashPinged      = false;
    g_ymt.silentAirPreCharge     = false;
    g_ymt.jcPreRollPending       = false;
    g_ymt.jcDrawPending          = false;
    g_ymt.jcShellPending         = false;
    g_ymt.jcShatterPending       = false;
    g_ymt.jcDrawAnchorValid      = false;
    g_ymt.fovPunchDeg            = 0.0f;
    g_ymt.jcBurstVignette        = 0.0f;
    g_ymt.worldHitstopUntilSec   = 0.0;
    g_ymt.lastWmcSwingUntilSec   = 0.0;
    g_ymt.pendingHiltLogCount    = 0;
    g_ymt.bufferedMeleeAttack    = false;
    g_ymt.prevSpaceDown          = false;
    g_ymt.jjcChainCount          = 0;
    g_state.currentJjcChain      = 0;
    g_ymt.cutPulses.clear();
    g_ymt.slashWakes.clear();
    g_ymt.activeSpheres.clear();

    // Reset the main-thread SFX throttles so a level change cannot swallow the
    // first Mirage Pierce / Rapid Multi burst of the new level.
    g_lastMiragePierceSfxSec = -10.0;
    g_lastRapidMultiSfxSec   = -10.0;

    g_lock.target          = nullptr;
    g_lock.targetHm        = 0;
    g_lock.recentTarget    = nullptr;
    g_lock.recentTargetHm  = 0;
    g_lock.recentTargetSec = 0.0;
    g_lock.shiftHeld       = false;
    g_lock.inputGateActive = false;
    g_lock.pendingCycle    = false;
    g_lock.prevPostCamSec  = 0.0;
    g_lock.wasRingActive   = false;
    g_lock.hasFadeOut      = false;
    g_lock.fadeOutFromDeath= false;

    // CRITICAL: drop pinned enemy map directly without calling SetDontApplyAnim on freed old-level actors!
    g_pinnedEnemies.clear();
    ResetJceStateForLevelChange();
    YamatoPortal::ResetCrossLevel();

    g_mirage.rmbHeld                 = false;
    g_mirage.rmbPressedWithBackToFwd = false;
    g_mirage.chargedSkill            = -1;
    g_mirage.chargeAttempted         = false;
    g_mirage.rain.active             = false;
    g_mirage.rain.primaryEnemy       = nullptr;
    g_mirage.rain.primaryEnemyHm     = 0;
    g_mirage.rain.spawned            = 0;
    g_mirage.blades.clear();

    AcquireSRWLockExclusive(&g_maxHpCacheLock);
    g_enemyTrueMaxHp.clear();
    ReleaseSRWLockExclusive(&g_maxHpCacheLock);

    AcquireSRWLockExclusive(&g_killAttribLock);
    g_yamatoAttrib.clear();
    g_pendingStyleKills.clear();
    g_awardedDeadEnemies.clear();
    ReleaseSRWLockExclusive(&g_killAttribLock);

    g_lastOwnedCheckPlayer  = nullptr;
    g_cachedYamatoOwned     = false;
    g_cachedWpnProbeModel   = nullptr;
    g_cachedFppModel        = nullptr;
    g_cachedFppHandElemId   = -1;
    g_cachedFppHandBoneName = "none";
    g_loggedFppProbe        = false;

    LogMsg("CombatStateReset [%s]: player=%p->%p level=%p->%p (all cross-level pointers purged)",
           reason ? reason : "transition", prevPlayer, newPlayer, prevLevel, newLevel);
}

// YamatoPortal FnTriggerWmc adapter (slot 2 = vertical, 1 = horizontal).
static void PortalTriggerWmc(void* wmc, int slot, float durSec, float animSpeed) {
    TriggerWmcSlot(wmc, slot, durSec, animSpeed);
}

void TickCombatFrame() {
    if (g_inTick.exchange(true, std::memory_order_acquire)) return;
    AtomicTickGuard tickGuard{g_inTick};

    g_lastCombatTickMs.store(GetTickCount64(), std::memory_order_release);

    double nowSec = GetNowSec();
    // Run at most once per game frame (~240Hz cap) when invoked from AnimTrackInstance::Update
    if (g_prevTickSec > 0.0 && (nowSec - g_prevTickSec) < 0.004) return;

    int32_t mScr = -1, mSub = -1, mSt = 0, mMd = 0;
    bool menuActive = QueryLiveGameMenuActive(&mScr, &mSub, &mSt, &mMd);
    g_state.uiMenuActive = menuActive;
    int menuNow = menuActive ? 1 : 0;
    if (menuNow != g_prevMenuLog) {
        g_prevMenuLog = menuNow;
        YAMATO_TRACE("UI Menu state -> %s (CMenuLevel scr=%d sub=%d st=%d mode=%d)",
               menuActive ? "OPEN" : "CLOSED", mScr, mSub, mSt, mMd);
    }

    float dt = (g_prevTickSec > 0.0) ? static_cast<float>(nowSec - g_prevTickSec) : (1.0f / 60.0f);
    g_prevTickSec = nowSec;
    dt = std::max(0.0005f, std::min(0.10f, dt));
    g_rapidTickSec = dt;

    if (g_state.dtFlashTimer > 0.0f) g_state.dtFlashTimer = std::max(0.0f, g_state.dtFlashTimer - dt);
    if (g_state.sheathFlashAlpha > 0.0f) g_state.sheathFlashAlpha = std::max(0.0f, g_state.sheathFlashAlpha - dt * 9.0f);
    if (g_state.jcDrawFlashAlpha > 0.0f) g_state.jcDrawFlashAlpha = std::max(0.0f, g_state.jcDrawFlashAlpha - dt * 10.0f);
    if (g_state.jcClickFlashAlpha > 0.0f) g_state.jcClickFlashAlpha = std::max(0.0f, g_state.jcClickFlashAlpha - dt * 9.0f);
    g_ymt.fovPunchDeg = 0.0f;
    if (g_ymt.jcBurstVignette > 0.0f) {
        g_ymt.jcBurstVignette = std::max(0.0f, g_ymt.jcBurstVignette - dt * 4.5f);
    }

    void* player = GetLocalPlayer();
    bool hasPlayerPtr = IsReadablePtr(player, 0x940) &&
                        IsInGameImage(*reinterpret_cast<const void* const*>(player));
    if (!hasPlayerPtr) {
        player = nullptr;
    }
    void* curLevel = (hasPlayerPtr && g_fnGsGetLevel)
        ? g_fnGsGetLevel(reinterpret_cast<uint8_t*>(player) + 0x28)
        : nullptr;
    if (player != g_lastTickPlayer || curLevel != g_lastTickLevel) {
        if (g_lastTickPlayer != nullptr || g_lastTickLevel != nullptr) {
            PurgeCrossLevelCombatState(
                hasPlayerPtr ? "player_or_level_changed" : "level_unload_no_player",
                g_lastTickPlayer, player, g_lastTickLevel, curLevel);
        }
        g_lastTickPlayer = player;
        g_lastTickLevel  = curLevel;
    }
    const bool mainMenuActive = QueryLiveGameMainMenu(&mScr, &mSub, &mMd);
    if (mainMenuActive && YamatoProgression::HasActiveSaveSlot()) {
        // The hooked load key belongs to the session that just ended: drop it first,
        // otherwise the stale key would re-bind the old slot on the next gameplay tick.
        AcquireSRWLockExclusive(&g_hookedSaveLock);
        g_hookedLoadSaveKey[0] = '\0';
        ReleaseSRWLockExclusive(&g_hookedSaveLock);
        YamatoProgression::ClearActiveSaveSlot();
    }

    // Save-slot scoping is evaluated only in live gameplay, never in main/ESC menus.
    // Player/level transitions bypass the throttle so a new save binds immediately.
    static void* s_slotPlayer = nullptr;
    static void* s_slotLevel = nullptr;
    static ULONGLONG s_lastSlotProbeMs = 0;
    const bool liveGameplay = hasPlayerPtr && curLevel != nullptr && !mainMenuActive;
    if (liveGameplay) {
        const bool bindingChanged = player != s_slotPlayer || curLevel != s_slotLevel;
        const ULONGLONG nowSlotMs = GetTickCount64();
        if (bindingChanged || !YamatoProgression::HasActiveSaveSlot() ||
            s_lastSlotProbeMs == 0 || nowSlotMs >= s_lastSlotProbeMs + 250ULL) {
            s_slotPlayer = player;
            s_slotLevel = curLevel;
            s_lastSlotProbeMs = nowSlotMs;
            char saveKey[128] = {};
            if (QueryActiveSaveSlotKey(saveKey, sizeof(saveKey)) && saveKey[0] &&
                std::strcmp(saveKey, YamatoProgression::GetActiveSaveSlotKey()) != 0) {
                // Re-probe with source logging so the slot switch can be diagnosed.
                char diagKey[128] = {};
                QueryActiveSaveSlotKey(diagKey, sizeof(diagKey), true);
                YamatoProgression::SetActiveSaveSlot(saveKey);
                g_style.reset();
                ResetStyleAnnouncerState();
                g_styleLastHp = -1.0f;
                // SetActiveSaveSlot loads the new DT cap; clamp here on the same frame
                // so a high-DT slot can never overflow a low-DT slot during transition.
                YamatoCombat::SyncDtCapFromProgression(false);
            }
        }
    }

    if (hasPlayerPtr && !menuActive) {
        MaybePurgeLegacyYamatoCraftplans(player, nowSec);

        // Wash-point overflow clamp: spending Blue Orbs raises MaxHP, so the current HP can
        // end up ABOVE the new maximum. Pull it straight back down to MaxHP.
        {
            float curHp = 0.0f, maxHp = 0.0f;
            if (ReadPlayerHealthSafe(player, curHp) && ReadPlayerMaxHealthSafe(player, maxHp) &&
                curHp > maxHp + 0.5f) {
                SetPlayerHealthAbsSafe(player, maxHp);
            }
        }
    }
    void* eqWpn  = GetEquippedWeapon(player);
    bool holding = IsYamatoDesc(eqWpn);
    bool owned   = RefreshYamatoOwnedState(player, holding, nowSec);
    g_state.holdingYamato       = holding;
    g_state.hasYamatoOwned      = owned;
    g_state.hasValidLocalPlayer = hasPlayerPtr;
    if (hasPlayerPtr) {
        int32_t survLv  = ReadSurvivorLevelSafe(player);
        float   survMul = static_cast<float>(YamatoProgression::GetSurvivorOrbMultiplier(survLv));
        if (survLv != g_state.survivorLevel) {
            LogMsg("SurvivorLevel updated -> Lv.%d (RedOrbMul=%.2fx)", static_cast<int>(survLv), survMul);
        }
        g_state.survivorLevel  = survLv;
        g_state.survivorOrbMul = survMul;
    }
    g_state.inCutsceneOrFreeze = ProbeCutsceneOrFreezeMainThread(player);
    {
        bool extPurpGain = false, extAnyGain = false;
        bool inGameplayForHud = !menuActive && !g_upgradeUiOpen.load(std::memory_order_acquire) &&
                                hasPlayerPtr && !g_state.inCutsceneOrFreeze;
        if (YamatoProgression::PollExternalOrbCommand(inGameplayForHud, false, &extPurpGain, &extAnyGain) &&
            inGameplayForHud && extAnyGain) {
            YamatoCombat::PlayOrbGainSfx(extPurpGain);
        }
    }
    g_cfg.dtMaxRunes           = YamatoProgression::GetCurrentDtMaxRunes();
    if (g_state.dtCurrentRunes > static_cast<float>(g_cfg.dtMaxRunes)) {
        g_state.dtCurrentRunes = static_cast<float>(g_cfg.dtMaxRunes);
    }

    // Resolve player's WeaponMeleeController* strictly from live HumanPlayer + 0x0C10
    // (never fall back to cross-frame g_ymt.lastWmc: old WMC heap blocks can be reused on level unload!)
    void* wmc = nullptr;
    if (hasPlayerPtr && IsReadablePtr(player, 0x0C18)) {
        void* cand = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(player) + 0x0C10);
        if (IsReadablePtr(cand, 0x330) && GetWmcOwnerPlayer(cand) == player) {
            wmc = cand;
        }
    }
    g_ymt.lastWmc = wmc;

    if (IsValidPtr(wmc)) {
        if (!g_wmcHoldingSynced || g_wmcLastPtr != wmc) {
            g_wmcHoldingSynced = true;
            g_wmcLastPtr       = wmc;
            g_wmcLastHolding   = holding;
        } else if (holding != g_wmcLastHolding) {
            const bool wasHolding = g_wmcLastHolding;
            g_wmcLastHolding      = holding;
            InvalidateWmcWeaponCache(wmc, wasHolding ? "unequip_yamato" : "equip_yamato", wasHolding);
        }
    }

    if (holding && IsValidPtr(wmc)) {
        ClearYamatoWmcThrowState(wmc, player);
        if (IsReadablePtr(wmc, 0x120)) {
            int32_t curAtk = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(wmc) + 0x110);
            if (IsWmcMeleeThrowAttackType(curAtk)) {
                if (g_detWmcSetCurAtk.Original<FnWmcSetCurrentAttack>()) {
                    g_detWmcSetCurAtk.Original<FnWmcSetCurrentAttack>()(wmc, -1, false);
                } else if (g_fnSetCurrentAttack) {
                    g_fnSetCurrentAttack(wmc, -1, false);
                }
            }
        }
    }

    if (holding != g_prevHoldingLog) {
        g_prevHoldingLog = holding;
        Mtx44 dbgVp{};
        Vec3 dbgPos{}, dbgFwd{}, dbgR{};
        bool camOk = QueryActiveCamera(dbgVp, dbgPos, dbgFwd, dbgR);
        bool onGnd = IsValidPtr(player) ? IsPlayerOnGround(player) : true;
        uint16_t pwFlags = IsValidPtr(player) ? GetActorPhysicsFlags(player) : 0;
        YAMATO_TRACE("Yamato equip state -> %s (player=%p wmc=%p camOk=%d onGnd=%d pwFlags=0x%X uiMenu=%d dt=%.2f cam=(%.1f,%.1f,%.1f) fwd=(%.2f,%.2f,%.2f))",
               holding ? "EQUIPPED" : "UNEQUIPPED", player, wmc, camOk ? 1 : 0, onGnd ? 1 : 0, pwFlags,
               g_state.uiMenuActive ? 1 : 0, g_state.dtCurrentRunes,
               dbgPos.x, dbgPos.y, dbgPos.z, dbgFwd.x, dbgFwd.y, dbgFwd.z);
    }

    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    if (fg) GetWindowThreadProcessId(fg, &fgPid);
    bool fgOk = (fgPid == GetCurrentProcessId());
    bool menuBlocked = YamatoCombat::IsInAnyGameMenu();
    bool readOk = IsReadablePtr(player, 0x2888);
    if (g_cfg.enableTestPresetPlayback && holding && readOk && !menuBlocked) {
        TryPollPresetQueue(nowSec);
    }
    bool appActive = (fgOk || (g_cfg.enableTestPresetPlayback && g_presetPlayer.active)) && !menuBlocked;
    g_styleActive = holding && readOk && appActive && !g_state.inCutsceneOrFreeze &&
                    !g_upgradeUiOpen.load(std::memory_order_acquire) && !YamatoRenderer::IsMenuOpen();
    if (!hasPlayerPtr || mainMenuActive || (!holding && !menuBlocked)) {
        g_style.reset();
        ResetStyleAnnouncerState();
    }
    if (!g_styleActive) {
        g_styleLastHp = -1.0f;
    } else {
        // Sample actual HP before DT recovery. Blocked damage never costs a rank.
        float hp = 0;
        if (ReadPlayerHealthSafe(player, hp)) {
            if (hp <= 0.01f) {
                g_style.reset();
                ResetStyleAnnouncerState();
                g_styleActive = false;
            } else if (g_styleLastHp > hp + 0.01f) {
                g_style.hurt();
                g_styleLastAnnouncedRank = g_style.rank();
            }
            g_styleLastHp = hp;
        }
        // Pause decay during the locked cinematic.
        // Charging is cancellable and must not let players park the meter.
        if (!IsJcePlayerMoveLocked() || g_jce.phase == JcePhase::ChargeDomain)
            g_style.tick(dt);
        if (g_style.score() == 0 && g_styleLastAnnouncedRank != 0)
            ResetStyleAnnouncerState();
    }
    if (g_jcStressActive && !(holding && readOk && appActive && fgOk)) {
        bool unused = false;
        TickJcStress(nowSec, false, unused);
    }

    // YamatoPortal drive: camPos doubles as the player eye position (pure 1P, never 3P).
    {
        Mtx44 portalVp{};
        Vec3 portalPos{}, portalFwd{0.0f, 0.0f, 1.0f}, portalRight{1.0f, 0.0f, 0.0f};
        if (!QueryActiveCamera(portalVp, portalPos, portalFwd, portalRight) && IsValidPtr(player)) {
            GetActorPos(player, portalPos);
            portalPos.y += 1.6f;
        }
        const float pCamPos[3]   = { portalPos.x,   portalPos.y,   portalPos.z   };
        const float pCamFwd[3]   = { portalFwd.x,   portalFwd.y,   portalFwd.z   };
        const float pCamRight[3] = { portalRight.x, portalRight.y, portalRight.z };
        YamatoPortal::Tick(player, wmc, g_state.holdingYamato, menuActive, appActive,
                           pCamPos, pCamFwd, pCamRight, dt, nowSec, &PortalTriggerWmc);
    }

    if (holding) {
        int gateNow = (appActive && readOk) ? 1 : 0;
        if (gateNow != g_prevInputGateLog) {
            g_prevInputGateLog = gateNow;
            YAMATO_TRACE("Yamato input gate -> %s (fgOk=%d uiMenu=%d f9Menu=%d readOk=%d)",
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
        uint8_t* aimFlag = reinterpret_cast<uint8_t*>(reinterpret_cast<uint8_t*>(player) + 0xB22);
        if (*aimFlag != 0) *aimFlag = 0;

        // BalanceRevision=3: DT -> HP steady auto-heal.
        // Never heals during cutscenes / freeze frames and never while the JCE super-armor window is open.
        TickDtAutoHeal(player, dt, !g_state.inCutsceneOrFreeze && !IsJcePlayerInvulnerable());

        // 1. Mandatory Move Expiration Cleanup (fixes D4 stale state residue!)
        if (g_ymt.move != YamatoMove::None && nowSec >= g_ymt.moveEndSec) {
            bool wasJc = GetMoveSpec(g_ymt.move).isJcMove;
            g_ymt.move = YamatoMove::None;
            if (wasJc) {
                g_ymt.jjcChainCount     = 0;
                g_state.currentJjcChain = 0;
            }
        }

        // 2. Landing Reset & Space Jump_Startup / Jump Cancel tracking (strictly vanilla gravity, zero air lift)
        bool onGndNow = IsPlayerOnGround(player);
        if (onGndNow) {
            g_ymt.lastOnGroundSec = nowSec;
        }
        double sinceSpaceSec = nowSec - g_ymt.spacePressedAtSec;
        if (onGndNow && (!g_ymt.lmbHeld || sinceSpaceSec > 0.85)) {
            g_ymt.silentAirPreCharge = false;
        }
        bool presetOverride = g_cfg.enableTestPresetPlayback && g_presetPlayer.active;
        if (presetOverride) {
            TickPresetPlayer(nowSec, onGndNow);
        }

        bool spaceDown = presetOverride ? g_presetPlayer.vSpace
                                        : ((GetAsyncKeyState(VK_SPACE) & 0x8000) != 0);
        if (spaceDown && !g_ymt.prevSpaceDown) {
            g_ymt.spacePressedAtSec = nowSec;
            g_ymt.lastOnGroundSec   = -10.0;
            if (g_ymt.rapidDashUntilSec > 0.0) {
                LimitRapidDashImpulse(player, g_ymt.rapidDashDir, 0.0f);
                Vec3 pPos{};
                float traveled = 0.0f;
                if (GetActorPos(player, pPos)) {
                    Vec3 d = VSub(pPos, g_ymt.rapidDashStartPos);
                    traveled = VDot({d.x, 0.0f, d.z}, g_ymt.rapidDashDir);
                }
                YAMATO_TRACE("Yamato RapidSlash END: traveled=%.1f/%.1fm reason=jump onGnd=%d airFrames=%d",
                       traveled, g_ymt.rapidDashTargetDist, onGndNow ? 1 : 0, g_ymt.rapidDashAirFrames);
                g_ymt.rapidDashUntilSec = 0.0;
                if (g_cfg.rapidSlashCooldownSec > 0.0f) {
                    g_ymt.rapidSlashCooldownUntilSec = nowSec + double(g_cfg.rapidSlashCooldownSec);
                }
            }
            if (presetOverride && onGndNow) {
                ApplyActorImpulse(player, {0.0f, 7.6f, 0.0f});
            }
            if (g_ymt.move != YamatoMove::None) {
                const MoveSpec& sp = GetMoveSpec(g_ymt.move);
                double elMs = (nowSec - g_ymt.moveStartSec) * 1000.0;
                if (sp.jsMs >= 0.0 && elMs >= sp.jsMs) {
                    CancelPendingNoto();
                    g_ymt.hit1Pending         = false;
                    g_ymt.bufferedMeleeAttack = false;
                    g_ymt.jcDrawPending       = false;
                    g_ymt.jcShellPending      = false;
                    g_ymt.move                = YamatoMove::None;
                    g_ymt.jjcChainCount       = 0;
                    g_state.currentJjcChain   = 0;
                }
            }
        }
        g_ymt.prevSpaceDown = spaceDown;

        // 3. Track A: Accumulate background charge BEFORE release edge so final frame dt is counted accurately!
        if (g_ymt.lmbHeld) {
            const MoveSpec& sp = GetMoveSpec(g_ymt.move);
            if (sp.isMaxCap) {
                g_ymt.chargeAccumMs = 0.0; // Filter=64 strictly forbids charging!
            } else if (CanAccumulateCharge(nowSec)) {
                g_ymt.chargeAccumMs += double(dt) * 1000.0;
            }
        } else {
            g_ymt.chargeAccumMs = 0.0;
        }

        bool shiftDown = presetOverride ? g_presetPlayer.vShift
                                        : ((GetAsyncKeyState(g_cfg.lockOnKeyVK) & 0x8000) != 0 ||
                                           (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0);
        bool wDown     = presetOverride ? g_presetPlayer.vW   : ((GetAsyncKeyState('W') & 0x8000) != 0);
        bool sDown     = presetOverride ? g_presetPlayer.vS   : ((GetAsyncKeyState('S') & 0x8000) != 0);
        bool lmbDown   = presetOverride ? g_presetPlayer.vLmb : ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
        bool rmbDown   = presetOverride ? g_presetPlayer.vRmb : ((GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
        TickJcStress(nowSec, fgOk && !presetOverride && onGndNow && !g_state.inCutsceneOrFreeze &&
            !lmbDown && !rmbDown && !shiftDown && !wDown && !sDown && !spaceDown &&
            !IsJceActionLocked() && g_jce.phase != JcePhase::ChargeDomain &&
            !YamatoPortal::IsInputLocked() && g_cfg.jjcMaxChain == 3 && g_cfg.enableOverlay, lmbDown);
        bool swDown    = presetOverride ? false
                                        : (((GetAsyncKeyState(g_cfg.switchTargetKeyVK) & 0x8000) != 0) ||
                                           ((GetAsyncKeyState(g_cfg.switchTargetAltKeyVK) & 0x8000) != 0));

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

        // Hard Lock-On input capture (target acquisition & LOS raytest deferred to Hook_CameraFPPDI_Update
        // after Original(cam) so no spatial/raytest query ever runs before CameraFPPDI builds this frame's view!)
        g_lock.inputGateActive = true;
        g_lock.shiftHeld       = shiftDown;
        if (shiftDown && swDown && !g_lock.prevSwitchKeyDown) {
            g_lock.pendingCycle = true;
        }
        g_lock.prevSwitchKeyDown = swDown;
        if (!shiftDown) {
            void* liveTgt = ResolveLiveLockTarget();
            if (liveTgt && !IsEnemyDead(liveTgt)) {
                g_lock.recentTarget    = liveTgt;
                g_lock.recentTargetHm  = g_lock.targetHm;
                g_lock.recentTargetSec = nowSec;
            }
            g_lock.target       = nullptr;
            g_lock.targetHm     = 0;
            g_lock.pendingCycle = false;
        }

        // Judgement Cut End (JCE): Hold Z (>0.22s anti-tap filter) -> 1.80s auto-release, full 10 DT, 6-phase spatial shatter
        UpdateJudgementCutEnd(wmc, player, nowSec, dt, true, false, appActive);
        if (IsJcePlayerMoveLocked()) {
            if (g_ymt.rapidDashUntilSec > 0.0) {
                LimitRapidDashImpulse(player, g_ymt.rapidDashDir, 0.0f);
                g_ymt.rapidDashUntilSec = 0.0;
                if (g_cfg.rapidSlashCooldownSec > 0.0f) {
                    g_ymt.rapidSlashCooldownUntilSec = nowSec + double(g_cfg.rapidSlashCooldownSec);
                }
            }
        }

        // Exact LMB / RMB press & release edge dispatch (blocked during JCE Phase 1 charge & Phase 2..5 cinematic lock,
        // and during the YamatoPortal ritual / warp; OpenStable releases the player automatically)
        if (!IsJceActionLocked() && g_jce.phase != JcePhase::ChargeDomain &&
            !YamatoPortal::IsInputLocked()) {
            if (lmbDown && !g_prevWinLmb) {
                OnYamatoMeleePress(wmc, player, nowSec, wDown);
            } else if (!lmbDown && g_prevWinLmb) {
                OnYamatoMeleeRelease(wmc, player, nowSec);
            }

            if (rmbDown && !g_prevWinRmb) {
                OnMirageFirePress(player, nowSec);
            } else if (!rmbDown && g_prevWinRmb) {
                OnMirageFireRelease(wmc, player, nowSec, wDown, sDown);
            }

            // Per-frame RMB hold check: once the hold threshold is reached the Blistering /
            // Spiral blades are materialized as a STANDBY formation that only launches on release.
            OnMirageFireHoldTick(wmc, player, nowSec, wDown, sDown);
        }

        // Safety net: the RMB was physically released while the input was locked (JCE charge /
        // portal ritual / weapon switch), so the release edge above never ran. Force the release
        // so no STANDBY formation can stay stuck waiting for a key that is already up.
        if (g_mirage.rmbHeld && !rmbDown) {
            OnMirageFireRelease(wmc, player, nowSec, wDown, sDown);
        }

        g_prevWinLmb = lmbDown;
        g_prevWinRmb = rmbDown;

        // 4. Consume AttackReserve input buffer cleanly on reaching AS (zero stuttering, zero swallowed taps!)
        if (g_ymt.bufferedMeleeAttack) {
            double bufAgeMs = (nowSec - g_ymt.bufferedAtSec) * 1000.0;
            if (bufAgeMs > double(g_cfg.attackBufferMaxAgeMs)) {
                g_ymt.bufferedMeleeAttack = false;
            } else {
                const MoveSpec& sp = GetMoveSpec(g_ymt.move);
                double elMs = (g_ymt.move == YamatoMove::None) ? 0.0 : (nowSec - g_ymt.moveStartSec) * 1000.0;
                if (g_ymt.move == YamatoMove::None || elMs >= sp.asMs) {
                    g_ymt.bufferedMeleeAttack = false;
                    StartMeleeMove(wmc, player, nowSec, g_ymt.bufferedWDown,
                                   g_ymt.bufferedShiftDown, true, elMs);
                }
            }
        }

        // 5. Execute deferred JC DrawFlash & ShellSpawn stages on exact DMC5 timeline (zero air suspension!)
        ProcessPendingJcStages(wmc, player, nowSec);

        // 6. Sheath-Flash Visual + Audio Cue (§3.6: strictly charge-gated, 2-stage on JJC_Ground, silent on MAX!)
        if (g_ymt.lmbHeld) {
            double threshMs = double(g_cfg.jcChargeThresholdMs);
            if (g_ymt.move == YamatoMove::None) {
                if (g_ymt.silentAirPreCharge && !g_ymt.chargeCompletePinged && g_ymt.chargeAccumMs >= threshMs) {
                    g_ymt.chargeCompletePinged = true;
                    g_state.sheathFlashAlpha   = 1.0f;
                    PlaySfx(g_sfx.chargePing, 0.85f);
                    QueueHiltProbeLog("SheathFlash", "SilentAirPreCharge");
                }
            } else {
                const MoveSpec& sp = GetMoveSpec(g_ymt.move);
                if (!sp.isMaxCap && sp.sheathFlashMs > 0.0 && sp.jrEndMs > 0.0) {
                    double elMs = (nowSec - g_ymt.moveStartSec) * 1000.0;
                    double remToJrEnd = std::max(0.0, sp.jrEndMs - elMs);
                    bool canReach500 = (g_ymt.chargeAccumMs + remToJrEnd) >= threshMs;
                    if (g_ymt.move == YamatoMove::JJC_Ground) {
                        // Sync visual glint + charge-ready ping tightly at sheathFlashMs (509.5ms) -> jrStartMs (526.2ms)
                        if (!g_ymt.chargeCompletePinged && elMs >= sp.sheathFlashMs && elMs < sp.jrEndMs && g_ymt.chargeAccumMs >= threshMs) {
                            g_ymt.sheathFlashPinged    = true;
                            g_ymt.chargeCompletePinged = true;
                            g_state.sheathFlashAlpha   = 1.0f;
                            PlaySfx(g_sfx.chargePing, 0.85f);
                            QueueHiltProbeLog("SheathFlash", sp.name);
                        }
                    } else if (!g_ymt.sheathFlashPinged && elMs >= sp.sheathFlashMs && elMs < sp.jrEndMs && canReach500) {
                        bool normalReady = sp.isJcMove || (g_ymt.chargeAccumMs >= (threshMs - 16.7));
                        if (normalReady) {
                            g_ymt.sheathFlashPinged  = true;
                            g_state.sheathFlashAlpha = 1.0f;
                            PlaySfx(g_sfx.chargePing, 0.85f);
                            QueueHiltProbeLog("SheathFlash", sp.name);
                        }
                    }
                }
            }
        }

        // Sustain All-Terrain Rapid Slash closed-loop surge (default 15.0m):
        // - Never aborts on 1-frame micro-airborne detachment over uneven roofs, curbs, or slopes!
        // - Hugs downhill slopes/stairs when terrain is within 1.35m below feet (capped at safe non-lethal -7.5 m/s).
        // - Carries full horizontal surge naturally off short rooftops/ledges while vanilla gravity pulls downward.
        if (g_ymt.rapidDashUntilSec > 0.0 && nowSec < g_ymt.rapidDashUntilSec) {
            Vec3 pPos{};
            if (nowSec == g_ymt.rapidDashStartedAtSec) {
                // Launch has already applied this tick's impulse.
            } else if (!GetActorPos(player, pPos)) {
                LimitRapidDashImpulse(player, g_ymt.rapidDashDir, 0.0f);
                g_ymt.rapidDashUntilSec = 0.0;
            } else {
                const bool dashOnGnd = IsPlayerOnGround(player);
                if (!dashOnGnd) {
                    ++g_ymt.rapidDashAirFrames;
                }
                Vec3 deltaFromStart = VSub(pPos, g_ymt.rapidDashStartPos);
                float traveled = VDot({deltaFromStart.x, 0.0f, deltaFromStart.z}, g_ymt.rapidDashDir);
                Vec3 deltaStep = VSub(pPos, g_ymt.rapidDashPrevPos);
                float curSpeed = (dt > 1e-4f)
                    ? (VDot({deltaStep.x, 0.0f, deltaStep.z}, g_ymt.rapidDashDir) / dt)
                    : 0.0f;
                g_ymt.rapidDashPrevPos = pPos;

                // Spawn path-verified delayed sword wakes proportionally along traveled corridor (zero behind-wall leaks!)
                static constexpr float kWakeFracs[3] = {0.20f, 0.48f, 0.76f};
                while (g_ymt.rapidWakeStage < 3 &&
                       traveled >= g_ymt.rapidDashTargetDist * kWakeFracs[g_ymt.rapidWakeStage]) {
                    g_ymt.slashWakes.push_back({nowSec + 0.14, pPos, 2.4f, g_cfg.rapidSlashDamageMul * 0.20f, g_ymt.styleCast});
                    ++g_ymt.rapidWakeStage;
                }

                float stopDist = std::max(1.0f, g_ymt.rapidDashTargetDist - 0.75f);
                const float speedLimit = RapidDashSpeedLimit(player, pPos, g_ymt.rapidDashDir, 52.0f);
                const bool pathClear = speedLimit > 0.0f;

                if ((nowSec - g_ymt.rapidDashStartedAtSec) > 0.070 && curSpeed < 3.0f) {
                    g_ymt.rapidDashStuckSec += dt;
                } else {
                    g_ymt.rapidDashStuckSec = 0.0f;
                }

                if (traveled >= stopDist || !pathClear || g_ymt.rapidDashStuckSec >= 0.110f) {
                    LimitRapidDashImpulse(player, g_ymt.rapidDashDir, 0.0f);
                    const char* endReason = (traveled >= stopDist) ? "dist" : (!pathClear ? "wall" : "stuck");
                    if (!pathClear && traveled >= 0.35f && g_ymt.rapidMidCutPending) {
                        g_ymt.rapidMidCutPending = false;
                        ExecuteArcSlashDamage(wmc, player, 3.8f, -0.2f, g_cfg.rapidSlashDamageMul * 0.30f);
                    }
                    if (g_ymt.rapidWakeStage == 0 && traveled >= 0.9f) {
                        g_ymt.slashWakes.push_back({nowSec + 0.12, pPos, 2.4f, g_cfg.rapidSlashDamageMul * 0.25f, g_ymt.styleCast});
                        g_ymt.rapidWakeStage = 1;
                    }
                    YAMATO_TRACE("Yamato RapidSlash END: traveled=%.1f/%.1fm reason=%s onGnd=%d airFrames=%d",
                           traveled, g_ymt.rapidDashTargetDist, endReason,
                           dashOnGnd ? 1 : 0, g_ymt.rapidDashAirFrames);
                    g_ymt.rapidDashUntilSec = 0.0;
                    if (g_cfg.rapidSlashCooldownSec > 0.0f) {
                        g_ymt.rapidSlashCooldownUntilSec = nowSec + double(g_cfg.rapidSlashCooldownSec);
                    }
                } else {
                    float prog = std::max(0.0f, std::min(1.0f, traveled / std::max(1.0f, g_ymt.rapidDashTargetDist)));
                    float desiredSpeed = (prog < 0.72f)
                        ? (52.0f - 6.0f * (prog / 0.72f))
                        : (46.0f - 24.0f * ((prog - 0.72f) / 0.28f));
                    desiredSpeed = std::min(desiredSpeed, speedLimit);

                    // If dynamic zombie capsules are slowing the dash despite clear static path, part blocking enemies sideways
                    if (curSpeed < desiredSpeed * 0.55f) {
                        PartBlockingEnemiesInRapidDash(player, pPos, g_ymt.rapidDashDir);
                    }

                    // Terrain-hugging vertical control:
                    // - If ground/downhill slope/stairs exist within 1.35m below feet and capsule momentarily detached,
                    //   clamp downward velocity to gentle non-lethal -7.5 m/s so player hugs bumps/slopes cleanly.
                    // - If off a true rooftop/ledge (>1.35m drop), leave natural gravity untouched so player flies off cleanly.
                    void* pw = GetActorPhysicsWalk(player);
                    if (pw) {
                        void* fnGetImp = nullptr;
                        if (ReadValidEngineOrGameVfn(pw, 0x3E0, 0x420, fnGetImp)) {
                            using FnGetVecMut = Vec3* (__fastcall*)(void*);
                            Vec3* imp = reinterpret_cast<FnGetVecMut>(fnGetImp)(pw);
                            if (IsReadablePtr(imp, sizeof(Vec3))) {
                                if (imp->y > 1.5f) {
                                    imp->y = 1.5f; // Prevent unintentional ramp ski-jump launch on small bumps
                                }
                                if (!dashOnGnd) {
                                    const bool groundCloseBelow = !HasLineOfSight(
                                        player,
                                        {pPos.x, pPos.y + 0.50f, pPos.z},
                                        {pPos.x, pPos.y - 1.35f, pPos.z});
                                    if (groundCloseBelow && imp->y > -7.5f) {
                                        imp->y = -7.5f;
                                    }
                                }
                            }
                        }
                    }

                    float deficit = std::max(0.0f, desiredSpeed - std::max(0.0f, curSpeed));
                    float addVel = std::min(34.0f, deficit * 0.90f);
                    if (addVel > 0.05f) {
                        ApplyActorImpulse(player, VMul(g_ymt.rapidDashDir, addVel));
                    }
                    LimitRapidDashImpulse(player, g_ymt.rapidDashDir, desiredSpeed);
                }
            }
        } else if (g_ymt.rapidDashUntilSec > 0.0) {
            LimitRapidDashImpulse(player, g_ymt.rapidDashDir, 0.0f);
            Vec3 pPos{};
            float traveled = 0.0f;
            if (GetActorPos(player, pPos)) {
                Vec3 d = VSub(pPos, g_ymt.rapidDashStartPos);
                traveled = VDot({d.x, 0.0f, d.z}, g_ymt.rapidDashDir);
            }
            YAMATO_TRACE("Yamato RapidSlash END: traveled=%.1f/%.1fm reason=timeout onGnd=%d airFrames=%d",
                   traveled, g_ymt.rapidDashTargetDist, IsPlayerOnGround(player) ? 1 : 0, g_ymt.rapidDashAirFrames);
            g_ymt.rapidDashUntilSec = 0.0;
            if (g_cfg.rapidSlashCooldownSec > 0.0f) {
                g_ymt.rapidSlashCooldownUntilSec = nowSec + double(g_cfg.rapidSlashCooldownSec);
            }
        }

        // Execute scheduled Yamato melee hit windows (IaiSlash / RapidSlash)
        if (g_ymt.hit1Pending && nowSec >= g_ymt.hit1AtSec) {
            g_ymt.hit1Pending = false;
            if (g_ymt.move == YamatoMove::RapidSlash) {
                ExecuteArcSlashDamage(wmc, player, 3.8f, -0.2f, g_cfg.rapidSlashDamageMul * 0.30f);
            } else {
                ExecuteArcSlashDamage(wmc, player, 3.5f, 0.30f, g_cfg.comboA1DamageMul);
            }
        }
        if (g_ymt.rapidMidCutPending && nowSec >= g_ymt.rapidMidCutAtSec) {
            g_ymt.rapidMidCutPending = false;
            if (g_ymt.move == YamatoMove::RapidSlash) {
                ExecuteArcSlashDamage(wmc, player, 3.8f, -0.2f, g_cfg.rapidSlashDamageMul * 0.30f);
            }
        }

        // Complete Noto Sheath Click DT recovery (canceled if player jumped/dashed away!)
        if (g_ymt.notoPending && nowSec >= g_ymt.notoAtSec) {
            g_ymt.notoPending = false;
            bool quiet = g_ymt.notoSuppressVisual;
            g_ymt.notoSuppressVisual = false;
            if (!quiet) {
                g_state.jcClickFlashAlpha = 1.0f;
                PlaySfx(g_ymt.notoIsFull ? g_sfx.notoFull : g_sfx.notoShort, 0.90f);
                QueueHiltProbeLog("Noto", GetMoveSpec(g_ymt.move).name);
            }
            AddDevilTrigger(g_ymt.notoRewardRunes, true);
            if (g_styleActive && g_ymt.notoIsFull) g_style.sheath(g_ymt.styleCast);
            YAMATO_TRACE("Noto sheath click (%s): +%.2f DT -> %.2f/%.0f",
                   g_ymt.notoIsFull ? "FULL" : "SHORT", g_ymt.notoRewardRunes,
                   g_state.dtCurrentRunes, static_cast<float>(g_cfg.dtMaxRunes));
            g_ymt.jjcChainCount     = 0;
            g_state.currentJjcChain = 0;
        }
    } else {
        // E11: Menu open / weapon switch / focus lost -> full clean reset (zero ghost JC on resume!)
        g_lock.shiftHeld                = false;
        g_lock.inputGateActive          = false;
        g_lock.pendingCycle             = false;
        g_lock.prevPostCamSec           = 0.0;
        g_lock.target                   = nullptr;
        g_lock.targetHm                 = 0;
        g_lock.wasRingActive            = false;
        g_lock.hasFadeOut               = false;
        g_lock.fadeOutFromDeath         = false;
        g_ymt.lmbHeld                   = false;
        g_ymt.chargeAccumMs             = 0.0;
        g_ymt.chargeCompletePinged      = false;
        g_ymt.sheathFlashPinged         = false;
        g_ymt.silentAirPreCharge        = false;
        g_ymt.bufferedMeleeAttack       = false;
        g_ymt.jcPreRollPending          = false;
        g_ymt.jcDrawPending             = false;
        g_ymt.jcShellPending            = false;
        g_ymt.jcShatterPending          = false;
        g_ymt.jcDrawAnchorValid         = false;
        g_ymt.fovPunchDeg          = 0.0f;
        g_ymt.jcBurstVignette      = 0.0f;
        g_ymt.worldHitstopUntilSec = 0.0;
        if (g_ymt.rapidDashUntilSec > 0.0) {
            g_ymt.rapidDashUntilSec = 0.0;
            if (g_cfg.rapidSlashCooldownSec > 0.0f) {
                g_ymt.rapidSlashCooldownUntilSec = nowSec + double(g_cfg.rapidSlashCooldownSec);
            }
        }
        g_ymt.rapidMidCutPending   = false;
        g_ymt.meleeSwingStartedAtSec = -10.0;
        g_ymt.jcAnimFiredAtSec       = -10.0;
        g_ymt.pendingHiltLogCount  = 0;
        g_ymt.jjcChainCount             = 0;
        g_state.currentJjcChain         = 0;
        if (GetMoveSpec(g_ymt.move).isJcMove) {
            g_ymt.move = YamatoMove::None;
            CancelPendingNoto();
        }
        g_mirage.rmbHeld                = false;
        g_mirage.rmbPressedWithBackToFwd = false;
        g_mirage.chargedSkill           = -1;
        g_mirage.chargeAttempted        = false;
        g_prevWinLmb                    = false;
        g_prevWinRmb                    = false;
        g_ymt.prevSpaceDown             = false;
        if (g_presetPlayer.active) {
            LogMsg("PresetQueue: aborted (holding=%d readOk=%d menu=%d)",
                   holding ? 1 : 0, readOk ? 1 : 0, menuBlocked ? 1 : 0);
            g_presetPlayer.ClearVirtualButtons();
            g_presetPlayer.active  = false;
            g_presetPlayer.inBlock = false;
            g_presetPlayer.queue.clear();
        }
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
                        Vec3 ep = {cp.center.x, cp.center.y - 0.85f, cp.center.z};
                        if (GetActorPos(e, ep)) {
                            if (std::hypot(ep.x - cp.center.x, ep.z - cp.center.z) > cp.radius + 0.55f) continue;
                            if (std::fabs((ep.y + 0.9f) - cp.center.y) > cp.radius + 0.65f) continue;
                        }
                        // Horizontal impulse origin at enemy feet Y + triggerRagdoll=false + upLift=0.0f
                        // -> 100% vanilla DL1 animated small impact/stagger with zero live physics ragdoll!
                        // The JC sphere pulse has no blade contact point, so the armor redirect
                        // uses the chest.
                        Vec3 orig = {cp.center.x, ep.y, cp.center.z};
                        ApplyCustomCutToEnemy(cp.styleCast, wmc, player, e, cp.dmgMul, false, 0.0f,
                                              false, cp.impactForce, 0.0f,
                                              orig, g_cfg.dtGainHitSlash * 0.4f);
                    }
                }
                FreeTtlVec(hits);
            }
            if (cp.isFinisherFinal) {
                g_ymt.jcBurstVignette      = std::max(g_ymt.jcBurstVignette, 0.90f);
                g_ymt.worldHitstopUntilSec = nowSec + 0.045;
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
            PlayRapidMultiSfx(nowSec, 0.42f, 0.075);
            if (sm && g_fnSpatialSphere) {
                float sph[4] = {wk.center.x, wk.center.y + 0.9f, wk.center.z, wk.radius * wk.radius};
                TtlPtrVec hits{};
                g_fnSpatialSphere(sm, 0, sph, &hits);
                if (IsValidPtr(hits.data) && hits.count > 0 && hits.count < 1024) {
                    for (uint32_t k = 0; k < hits.count; ++k) {
                        void* e = hits.data[k];
                        if (!IsValidPtr(e) || e == player || IsEnemyDead(e) || !IsHostileToPlayer(player, e)) continue;
                        ApplyCustomCutToEnemy(wk.styleCast, wmc, player, e, wk.dmgMul, false, 0.0f,
                                              false, 12.0f, 0.0f, wk.center, g_cfg.dtGainHitSlash * 0.5f);
                    }
                }
                FreeTtlVec(hits);
            }
            g_ymt.slashWakes.erase(g_ymt.slashWakes.begin() + static_cast<ptrdiff_t>(i));
        }
    }

    // Keep JCE state machine safe if player unequipped Yamato or opened menu mid-charge/cinematic
    if ((!holding || menuActive) &&
        (g_jce.phase != JcePhase::Idle || g_jce.pressHoldSec > 0.0f || g_jce.requireRelease)) {
        UpdateJudgementCutEnd(wmc, player, nowSec, dt, holding, menuActive, appActive);
    }

    // Update active 3D Judgement Cut / Void Slash sphere visuals
    for (size_t i = 0; i < g_ymt.activeSpheres.size();) {
        g_ymt.activeSpheres[i].ageSec += dt;
        if (g_ymt.activeSpheres[i].ageSec >= g_ymt.activeSpheres[i].durationSec) {
            const auto& done = g_ymt.activeSpheres[i];
            if (done.auditId) YAMATO_TRACE("JCCheck expire id=%u age=%.3f", done.auditId, done.ageSec);
            g_ymt.activeSpheres.erase(g_ymt.activeSpheres.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }

    UpdatePinnedEnemies(nowSec, dt);
    UpdateMirageBlades(wmc, player, nowSec, dt);
    UpdateYamatoKillAttributionWindow(nowSec);
    AcquireSRWLockExclusive(&g_killAttribLock);
    for (auto cast : g_pendingStyleKills) g_style.confirmedKill(cast);
    g_pendingStyleKills.clear();
    ReleaseSRWLockExclusive(&g_killAttribLock);
    if (g_styleActive) {
        const int promo = g_style.takePromotion();
        if (promo > 0) TryPlayStyleRankPromotion(promo, nowSec);
    } else {
        (void)g_style.takePromotion();
    }

    // Build thread-safe render snapshot
    RenderFrameSnapshot snap{};
    snap.hasCamera           = QueryActiveCamera(snap.viewProj, snap.camPos, snap.camFwd, snap.camRight);
    snap.hasValidWorldCamera = snap.hasCamera;
    snap.hasValidLocalPlayer = hasPlayerPtr;
    snap.hasYamatoOwned      = owned;
    snap.holdingYamato       = holding;
    snap.menuState           = mSt;
    snap.activeMenuScreenId  = mScr;
    snap.overlayMenuScreenId = mSub;
    snap.menuMode            = mMd;
    snap.isGameMenuOpen      = menuActive;
    snap.isEscPauseMainPage  = YamatoCombat::IsEscPauseMainPage();
    snap.upgradeUiOpen       = g_upgradeUiOpen.load(std::memory_order_acquire);
    snap.inCutsceneOrFreeze  = g_state.inCutsceneOrFreeze;
    snap.survivorLevel       = g_state.survivorLevel;
    snap.survivorOrbMul      = g_state.survivorOrbMul;
    snap.dtMaxRunes          = g_cfg.dtMaxRunes;
    snap.dtCurrentRunes      = g_state.dtCurrentRunes;
    snap.style = g_style.view();
    snap.dtFlashTimer        = g_state.dtFlashTimer;

    g_state.hasValidWorldCamera = snap.hasCamera;
    g_state.isEscPauseMainPage  = snap.isEscPauseMainPage;
    g_state.upgradeUiOpen       = snap.upgradeUiOpen;
    YamatoShrine::Tick(
        player, holding, snap.hasCamera, snap.camPos, snap.camFwd,
        menuBlocked, fgOk, nowSec,
        snap.shrinePromptActive, snap.shrinePromptWorldPos,
        []() { PlaySfx(g_sfx.notoFull, 1.0f, 1.0f, 0); });
    {
        void* wpnModel = nullptr;
        int   bodyId   = -1;
        int   end1Id   = -1;
        bool  wpnHid   = false;
        const bool canShow1PScabbard =
            holding && hasPlayerPtr && snap.hasCamera &&
            !menuActive && !snap.upgradeUiOpen && !snap.inCutsceneOrFreeze &&
            ResolveYamatoWeaponModel(player, wpnModel, bodyId, end1Id, wpnHid) &&
            bodyId >= 0 && !wpnHid;

        float scabSlideOut  = 0.0f;
        bool  scabHideSwing = false;
        if (canShow1PScabbard) {
            if (g_jce.phase == JcePhase::ChargeDomain) {
                scabSlideOut = 0.035f;
            } else if (g_jce.phase == JcePhase::BurstVoid || g_jce.phase == JcePhase::SlashStorm) {
                scabHideSwing = true;
            } else if (g_jce.phase == JcePhase::FreezeSheath) {
                double pEl = std::max(0.0, nowSec - g_jce.phaseStartSec);
                float u = static_cast<float>(std::max(0.0, std::min(1.0, pEl / 1.48)));
                // Slow dramatic coaxial blade push back into scabbard culminating at Phase 5 click!
                scabSlideOut = 0.180f * (1.0f - u * u * (3.0f - 2.0f * u));
            } else if (g_ymt.jcAnimFiredAtSec > 0.0) {
                // Coaxial +10.00cm counter-slide along +Y_wpn during m_fpp_dmc5_yamato_jc_peek:
                // cancels wpnModel's -10.00cm forward-right draw 1:1 so scabbard stays stationary
                // on the lower-left red line while bright steel peeks out and snaps back!
                const double jcEl    = nowSec - g_ymt.jcAnimFiredAtSec;
                const double holdEnd = g_ymt.jcAnimIsPerfect ? 0.048 : 0.058;
                const double snapEnd = holdEnd + 0.042;
                if (jcEl >= 0.0 && jcEl < 0.030) {
                    float t = static_cast<float>(jcEl / 0.030);
                    scabSlideOut = 0.100f * (t * t * (3.0f - 2.0f * t));
                } else if (jcEl >= 0.030 && jcEl < holdEnd) {
                    scabSlideOut = 0.100f;
                } else if (jcEl >= holdEnd && jcEl < snapEnd) {
                    float u = static_cast<float>((jcEl - holdEnd) / 0.042);
                    scabSlideOut = 0.100f * (1.0f - u * u * (3.0f - 2.0f * u));
                }
            } else if (g_ymt.meleeSwingStartedAtSec > 0.0) {
                // Full forehand Iai draw (slot=1, 282ms slash + 210ms lr_empty_rest -> ~492ms lock):
                // 0..38ms slide out -> 38..430ms hide during center-screen slash -> 430..505ms
                // coaxial sheath slide-in completing right before 516.7ms tsuba star-glint!
                const double swEl = nowSec - g_ymt.meleeSwingStartedAtSec;
                if (swEl >= 0.0 && swEl < 0.038) {
                    float t = static_cast<float>(swEl / 0.038);
                    scabSlideOut = 0.240f * (t * (2.0f - t));
                } else if (swEl >= 0.038 && swEl < 0.430) {
                    scabHideSwing = true;
                } else if (swEl >= 0.430 && swEl < 0.505) {
                    float u = static_cast<float>((swEl - 0.430) / 0.075);
                    scabSlideOut = 0.160f * (1.0f - u * u * (3.0f - 2.0f * u));
                }
            }

            // Extra track-level safety: never render scabbard across center-screen during full melee tracks
            const char* tn = g_ymt.lastAnimTrack;
            if (std::strstr(tn, "_melee_attack_") != nullptr &&
                std::strstr(tn, "_rest") == nullptr &&
                std::strstr(tn, "_begin") == nullptr &&
                std::strstr(tn, "_loop") == nullptr &&
                std::strstr(tn, "_ch_rl_empty") == nullptr &&
                std::strstr(tn, "_ch_lr_empty") == nullptr) {
                if (g_ymt.meleeSwingStartedAtSec <= 0.0 ||
                    (nowSec - g_ymt.meleeSwingStartedAtSec) >= 0.038) {
                    scabHideSwing = true;
                }
            }
        }
        YamatoScabbard::Tick(player, wpnModel, canShow1PScabbard, scabSlideOut, scabHideSwing, nowSec);
    }
    snap.spheres  = g_ymt.activeSpheres;
    snap.scabbard = YamatoScabbardVisual{}; // Legacy DX11 scabbard retired (visible = false)
    snap.jce      = BuildJceRenderState(nowSec);

    snap.hiltPosValid = false;

    snap.jrWindowActive   = false;
    snap.jrWindowProgress = 0.0f;
    if (holding && readOk && appActive && g_ymt.move != YamatoMove::None) {
        const MoveSpec& curSp = GetMoveSpec(g_ymt.move);
        if (!curSp.isMaxCap && curSp.jrStartMs >= 0.0 && curSp.jrEndMs > curSp.jrStartMs) {
            double elMs = (nowSec - g_ymt.moveStartSec) * 1000.0;
            if (elMs >= curSp.jrStartMs && elMs < curSp.jrEndMs) {
                double tNorm = (elMs - curSp.jrStartMs) / (curSp.jrEndMs - curSp.jrStartMs);
                snap.jrWindowActive   = true;
                snap.jrWindowProgress = static_cast<float>(std::max(0.0, std::min(1.0, tNorm)));
            }
        }
    }

    if (!g_ymt.activeSpheres.empty()) {
        snap.drawAnchorValid = true;
        snap.drawAnchorWorld = g_ymt.activeSpheres.back().center;
    } else if (g_ymt.jcDrawAnchorValid && (g_state.jcDrawFlashAlpha > 0.01f || g_ymt.jcShellPending)) {
        snap.drawAnchorValid = true;
        snap.drawAnchorWorld = g_ymt.jcDrawAnchorWorld;
    } else {
        snap.drawAnchorValid    = false;
        g_ymt.jcDrawAnchorValid = false;
    }
    snap.jcBurstVignette = std::max(0.0f, std::min(1.0f, g_ymt.jcBurstVignette));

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
    if (holding && readOk && !menuBlocked) {
        snap.scabbard     = g_latestSnap.scabbard;
        snap.hiltPosValid = g_latestSnap.hiltPosValid;
        snap.hiltWorldPos = g_latestSnap.hiltWorldPos;
        if (appActive && !g_state.inCutsceneOrFreeze) {
            snap.lockOn   = g_latestSnap.lockOn;
        }
    }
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
        if (actionId == ACT_WEAPON_ZOOM || actionId == ACT_WEAPON_AIM_TOGGLE ||
            actionId == ACT_WEAPON_THROW || actionId == ACT_ROPE_THROW || actionId == 0xDA) {
            ClearYamatoWmcThrowState(wmc, local);
            return;
        }
    }
    g_detWmcOnAction.Original<FnWmcOnAction>()(wmc, actionId, value);
}

// Layer 1 (Primary): Blocks per-frame RMB (0x8B) hold polling in WMC::Update -> 0x00DC04C0.
// Matches vanilla 0x00DC07BA early-out when MeleeThrow skill is locked; non-Yamato weapons pass straight through!
void __fastcall Hook_WMC_UpdateMeleeThrowAim(void* wmc) {
    void* owner = GetWmcOwnerPlayer(wmc);
    void* local = GetLocalPlayer();
    if (IsValidPtr(owner) && owner == local && IsYamatoDesc(GetEquippedWeapon(local))) {
        g_ymt.lastWmc = wmc;
        ClearYamatoWmcThrowState(wmc, local);
        return;
    }
    g_detWmcThrowAim.Original<FnWmcUpdateThrowAim>()(wmc);
}

// Layer 2 (State Gate): Blocks ANY entry into WMC melee-throw attack states (0x10..0x13) from any caller.
void __fastcall Hook_WMC_SetCurrentAttack(void* wmc, int32_t attackType, bool flagR8) {
    void* owner = GetWmcOwnerPlayer(wmc);
    void* local = GetLocalPlayer();
    if (IsValidPtr(owner) && owner == local && IsYamatoDesc(GetEquippedWeapon(local))) {
        ClearYamatoWmcThrowState(wmc, local);
        if (IsWmcMeleeThrowAttackType(attackType)) {
            static bool s_loggedThrowAtkBlock = false;
            if (!s_loggedThrowAtkBlock) {
                s_loggedThrowAtkBlock = true;
                LogMsg("Hook_WMC_SetCurrentAttack blocked Yamato throw state (atk=0x%X wmc=%p)", attackType, wmc);
            }
            return;
        }
    }
    g_detWmcSetCurAtk.Original<FnWmcSetCurrentAttack>()(wmc, attackType, flagR8);
}

// Layer 3 (Hard Safety Net): Physically prevents spawning thrown projectile / deleting Yamato in 0x00DC6F30.
void __fastcall Hook_WMC_ExecuteMeleeThrow(void* wmc) {
    void* owner = GetWmcOwnerPlayer(wmc);
    void* local = GetLocalPlayer();
    if (IsValidPtr(owner) && owner == local && IsYamatoDesc(GetEquippedWeapon(local))) {
        ClearYamatoWmcThrowState(wmc, local);
        if (IsReadablePtr(wmc, 0x120) &&
            *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(wmc) + 0x110) == 0x11) {
            if (g_detWmcSetCurAtk.Original<FnWmcSetCurrentAttack>()) {
                g_detWmcSetCurAtk.Original<FnWmcSetCurrentAttack>()(wmc, -1, false);
            } else if (g_fnSetCurrentAttack) {
                g_fnSetCurrentAttack(wmc, -1, false);
            }
        }
        return;
    }
    g_detWmcExecThrow.Original<FnWmcExecuteThrow>()(wmc);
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

    float animDt = dt;
    if (IsReadablePtr(self, sizeof(AnimTrackInstance)) &&
        IsReadablePtr(self->seqTrack, sizeof(SeqTrack)) &&
        IsReadablePtr(self->seqTrack->name, 16)) {
        const char* tn = self->seqTrack->name;
        if (std::strncmp(tn, "fpp_dmcyamato_", 14) == 0 && std::strstr(tn, "noise") == nullptr) {
            std::snprintf(g_ymt.lastAnimTrack, sizeof(g_ymt.lastAnimTrack), "%s", tn);
        }
        if (std::strstr(tn, "_dmcyamato_melee_attack_") != nullptr &&
            std::strstr(tn, "_rest") == nullptr) {
            self->speedMul = (g_ymt.curAnimSpeed > 0.1f) ? g_ymt.curAnimSpeed : 1.35f;
        } else if (g_state.holdingYamato && g_ymt.worldHitstopUntilSec > 0.0 &&
                   std::strncmp(tn, "fpp_", 4) != 0 &&
                   std::strstr(tn, "_dmcyamato_") == nullptr) {
            if (GetNowSec() < g_ymt.worldHitstopUntilSec) {
                animDt = dt * 0.08f;
            }
        }
    }
    g_detAnimUpdate.Original<FnAnimUpdate>()(self, animDt);
}

void __fastcall Hook_CameraFPPDI_Update(void* cam) {
    // Re-assert JCE player movement lock right before camera builds this frame's view matrix (eliminates 1-frame WASD micro-jitter)
    if (IsJcePlayerMoveLocked() && !g_state.uiMenuActive && !g_state.inCutsceneOrFreeze) {
        JceEnforcePlayerMoveLock(GetLocalPlayer());
    }
    g_detFppCamUpdate.Original<FnCamUpdate>()(cam);
    if (!g_state.holdingYamato || YamatoCombat::IsInAnyGameMenu()) return;

    if (g_gameBase) {
        void* gGame = *reinterpret_cast<void**>(g_gameBase + YamatoProfile::RVA_GAME_GLOBAL_GAMEDI.get());
        void* sess  = IsReadablePtr(gGame, 0x548) ? *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(gGame) + 0x540) : nullptr;
        void* view  = IsReadablePtr(sess, 0xC8) ? *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(sess) + 0xC0) : nullptr;
        void* act   = IsReadablePtr(view, 0x58) ? *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(view) + 0x50) : nullptr;
        if (act != cam) return;
    }

    // Read-only post-animation snapshot sync (zero g_fnCamSetFov / g_fnCamForceFrame camera shake,
    // zero engine bone dirty-flag writes): keeps camera and hilt glint anchor frame-locked to wpnModel.
    Mtx44 vp{};
    Vec3 cPos{}, cFwd{}, cRight{};
    if (!QueryActiveCamera(vp, cPos, cFwd, cRight)) return;

    const bool jceHilt = g_jce.phase == JcePhase::FreezeSheath || g_jce.clickFlash > 0.001f;
    const bool needHiltSync = (g_state.sheathFlashAlpha > 0.001f ||
                               g_state.jcClickFlashAlpha > 0.001f ||
                               jceHilt ||
                               g_ymt.lmbHeld ||
                               g_ymt.move != YamatoMove::None);
    const bool wantHiltProbeLog = (g_ymt.pendingHiltLogCount > 0);
    Vec3 hiltW{}, hiltNdc{};
    bool hiltOk = false;
    LockOnHudSnapshot lockOnHud{};
    bool syncLockOn = false;
    void* player = GetLocalPlayer();
    if (player && IsReadablePtr(player, 0x340) && IsYamatoDesc(GetEquippedWeapon(player))) {
        if (g_lock.inputGateActive && !g_state.inCutsceneOrFreeze) {
            double camNowSec = GetNowSec();
            float camDt = (g_lock.prevPostCamSec > 0.0)
                ? static_cast<float>(camNowSec - g_lock.prevPostCamSec)
                : (1.0f / 60.0f);
            g_lock.prevPostCamSec = camNowSec;
            camDt = std::max(0.0005f, std::min(0.10f, camDt));

            bool cycleTrig = g_lock.pendingCycle;
            g_lock.pendingCycle = false;
            AcquireOrValidateLockTarget(player, cPos, cFwd, camNowSec, cycleTrig);
            UpdateLockOnHudState(camNowSec, camDt, lockOnHud);
            syncLockOn = true;
        }
        if (needHiltSync || wantHiltProbeLog) {
            hiltOk = TryGetYamatoHiltWorldPos(player, vp, cPos, cFwd, cRight, hiltW, &hiltNdc, jceHilt);
        }
        if (wantHiltProbeLog) {
            for (int i = 0; i < g_ymt.pendingHiltLogCount; ++i) {
                YAMATO_TRACE("HiltProbe [%s]: move=%s hiltValid=%d hiltNDC=(%.3f,%.3f) clipW=%.2f animTrack=%s",
                       g_ymt.pendingHiltLogs[i].eventTag,
                       g_ymt.pendingHiltLogs[i].moveName,
                       hiltOk ? 1 : 0, hiltNdc.x, hiltNdc.y, hiltNdc.z,
                       g_ymt.lastAnimTrack);
            }
            g_ymt.pendingHiltLogCount = 0;
        }
    } else {
        g_ymt.pendingHiltLogCount = 0;
    }

    AcquireSRWLockExclusive(&g_snapLock);
    g_latestSnap.hasCamera    = true;
    g_latestSnap.viewProj     = vp;
    g_latestSnap.camPos       = cPos;
    g_latestSnap.camFwd       = cFwd;
    g_latestSnap.camRight     = cRight;
    g_latestSnap.hiltPosValid = hiltOk;
    g_latestSnap.hiltWorldPos = hiltW;
    g_latestSnap.scabbard     = YamatoScabbardVisual{};
    if (syncLockOn) {
        g_latestSnap.lockOn   = lockOnHud;
    }
    ReleaseSRWLockExclusive(&g_snapLock);
}

void __fastcall Hook_HudEnemyHp_Update(void* item, void* enemy, float curHP, float maxHP,
                                       float curArmor, float maxArmor, int level) {
    // Cache engine's authoritative true static maxHP for Lock-On 12-segment ring (overwrite, never monotonic max!)
    if (IsValidPtr(enemy) && std::isfinite(maxHP) && maxHP > 1.0f && maxHP < 1e7f) {
        uintptr_t eKey = reinterpret_cast<uintptr_t>(enemy);
        uintptr_t hm   = SafeReadHealthModPtr(enemy);
        float     auth = std::isfinite(curHP) ? std::max(maxHP, curHP) : maxHP;
        AcquireSRWLockExclusive(&g_maxHpCacheLock);
        if (g_enemyTrueMaxHp.size() > 512) g_enemyTrueMaxHp.clear();
        g_enemyTrueMaxHp[eKey] = { hm, auth };
        ReleaseSRWLockExclusive(&g_maxHpCacheLock);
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

// PlayerDI::CalcFallDmg detour: while the portal engine holds a fall-immunity
// grant for this player, mirror the game's early state clear (+0x1025/+0x1020)
// and skip the damage roll entirely (kills the player on a streamed 100m drop).
void __fastcall Hook_Player_CalcFallDmg(void* player, float fallMetric) {
    if (YamatoPortalEngine::IsFallImmune(player)) {
        return;
    }
    auto orig = g_detCalcFallDmg.Original<FnCalcFallDmg>();
    if (orig) orig(player, fallMetric);
}

// Damage type of the Yamato cut pipeline (see Hook_ItemDesc_GetDamageType).
// DamageType_Cut (1) is the only redirectable type; DamageType_Push (20) is the
// zero-damage ragdoll activator and never redirects a body part.
constexpr int kDmgTypeCut  = 1;

// Chooses the armor bone that matches a custom-cut landing point:
// head (8) above 84% of the body height, abdomen (2) below 48%, chest (4) in between.
// When the body height can not be measured the chest is used.
int SelectArmorBoneByHeight(void* enemy, const Vec3& hitPoint) {
    Vec3 foot{}, head{};
    if (!GetActorPos(enemy, foot) || !GetEnemyHeadPos(enemy, head)) return kArmorBoneChest;
    const float height = std::max(0.95f, head.y - foot.y);
    const float rel    = (hitPoint.y - foot.y) / height;
    if (rel >= 0.84f) return kArmorBoneHead;
    if (rel <  0.48f) return kArmorBoneAbdomen;
    return kArmorBoneChest;
}

float __fastcall Hook_ArmorDamage(void* module, void* source, float damage, float other,
                                  int type, uint32_t flags, int bone, int arg8,
                                  uint8_t front, uint8_t arg10, uint8_t preview, void* out) {
    auto orig = g_detArmorDamage.Original<FnArmorDamage>();
    if (!orig) {
        LogMsg("ERROR: ArmorHealthModule::Damage original unavailable; hit dropped safely");
        return 0.0f;
    }
    // Untouched passthrough: original bone, original flags, original front.
    const auto passthrough = [&](int b, uint32_t f) {
        return orig(module, source, damage, other, type, f, b, arg8, front, arg10, preview, out);
    };

    const ArmorHitBinding hit = g_armorHit;

    // ---- Exclusions ---------------------------------------------------------
    // preview != 0 : the gamedll+0x2CAEEC preview path is never settled damage.
    // type != Cut  : the zero-damage Push (20) and every other damage type stay untouched.
    // no binding   : the hit did not come from a confirmed Yamato cut.
    if (preview != 0 || type != kDmgTypeCut || hit.enemy == nullptr ||
        !IsReadablePtr(module, kArmorModuleOwnerOff + sizeof(void*))) {
        return passthrough(bone, flags);
    }
    // front > 1 is outside the front range of the original table -> pass through as-is.
    if (front > 1) return passthrough(bone, flags);

    const auto* moduleBytes = reinterpret_cast<const uint8_t*>(module);
    void* enemy = *reinterpret_cast<void* const*>(moduleBytes + kArmorModuleOwnerOff);
    if (!IsReadablePtr(enemy, 0x20) || enemy != hit.enemy ||
        !IsDemolisherArmorTarget(enemy)) {
        return passthrough(bone, flags);
    }
    if (hit.kind == ArmorHitKind::CustomCut) {
        // A custom cut only redirects inside its own Cut pass (pass 2). Pass 1 is the
        // zero-damage Push and is excluded here and additionally suspended at the call site.
        if (!g_inYamatoCustomCut || g_hitCtx.pass != 2) return passthrough(bone, flags);
    }

    // ---- Original bone -> armor slot ----------------------------------------
    const auto* table = reinterpret_cast<const int*>(g_gameBase + YamatoProfile::RVA_GAME_ARMOR_BONE_TABLE.get());
    if (!IsReadablePtr(table, kArmorBoneTableStride * 2 * sizeof(int))) {
        return passthrough(bone, flags);
    }
    int nativeSlot   = -1;
    bool hasNativeSlot = false;
    if (bone >= 0 && bone < kArmorBoneTableStride) {
        nativeSlot    = table[front * kArmorBoneTableStride + bone];
        hasNativeSlot = (nativeSlot >= kArmorSlotMin && nativeSlot <= kArmorSlotMax);
    }

    int redirectBone = bone;
    if (hit.kind == ArmorHitKind::NativeMelee) {
        // Native hit: keep the original body part; only a missing part falls back to the chest.
        if (!hasNativeSlot) redirectBone = kArmorBoneChest;
    } else if (hit.hasHitPoint) {
        // Custom cut with a reliable landing point: aim at head / chest / abdomen.
        redirectBone = SelectArmorBoneByHeight(enemy, hit.hitPoint);
    } else {
        // No reliable landing point (JC sphere, JCE strikes, area pulses): chest.
        redirectBone = kArmorBoneChest;
    }

    int selectedSlot = table[front * kArmorBoneTableStride + redirectBone];
    if (selectedSlot < kArmorSlotMin || selectedSlot > kArmorSlotMax) {
        // The aimed part carries no armor plate -> fall back to the chest.
        redirectBone  = kArmorBoneChest;
        selectedSlot  = table[front * kArmorBoneTableStride + kArmorBoneChest];
        if (selectedSlot < kArmorSlotMin || selectedSlot > kArmorSlotMax) {
            return passthrough(bone, flags);  // no per-part armor at all -> vanilla behavior
        }
    }

    // The per-slot float is only addressed for a slot that really exists (0..12).
    const bool  hasSlot     = (selectedSlot >= kArmorSlotMin && selectedSlot <= kArmorSlotMax);
    const void* slotAddress  = hasSlot
        ? (moduleBytes + kArmorModuleSlotArrayOff + 4 * static_cast<size_t>(selectedSlot))
        : nullptr;
    const bool  hasSlotData = hasSlot && IsReadablePtr(slotAddress, sizeof(float));
    const bool  hasTotal    = IsReadablePtr(moduleBytes + kArmorModuleTotalOff, sizeof(float));
    const float totalBefore = hasTotal
        ? *reinterpret_cast<const float*>(moduleBytes + kArmorModuleTotalOff) : 0.0f;
    const float slotBefore  = hasSlotData
        ? *reinterpret_cast<const float*>(slotAddress) : 0.0f;

    // ---- Exactly one original call ------------------------------------------
    // No armor/health/IgnoreArmor write is performed here: only the resolved body part
    // and the native 0x500 skip bits are changed. The original front value is kept.
    const float result = orig(module, source, damage, other, type, flags & ~uint32_t(0x500),
                              redirectBone, arg8, front, arg10, preview, out);

    // ---- Logging --------------------------------------------------------------
    // Include unchanged chest hits so a zero armor delta can be diagnosed in game.
    if (hasTotal && hasSlotData) {
        static std::atomic<uint32_t> s_armorLogCount{0};   // thread-safe budget
        const uint32_t seq = s_armorLogCount.fetch_add(1, std::memory_order_relaxed);
        if (seq < 256 && IsReadablePtr(module, kArmorModuleReadBytes) &&
            *reinterpret_cast<void* const*>(moduleBytes + kArmorModuleOwnerOff) == enemy) {
            const float totalAfter = *reinterpret_cast<const float*>(moduleBytes + kArmorModuleTotalOff);
            const float slotAfter = *reinterpret_cast<const float*>(slotAddress);
            YAMATO_TRACE("Yamato armor: enemy=%p kind=%d bone=%d->%d front=%u slot=%d part=%.2f->%.2f total=%.2f->%.2f flags=%X preview=%u",
                   enemy, static_cast<int>(hit.kind), bone, redirectBone, static_cast<unsigned>(front),
                   selectedSlot, slotBefore, slotAfter, totalBefore, totalAfter, flags,
                   static_cast<unsigned>(preview));
        }
    }
    return result;
}

void __fastcall Hook_TakeDamage(void* controlObj, const void* dmgInfo) {
    if (IsJcePlayerInvulnerable()) {
        void* lp = GetLocalPlayer();
        if (IsValidPtr(lp)) {
            uintptr_t cAddr = reinterpret_cast<uintptr_t>(controlObj);
            uintptr_t pAddr = reinterpret_cast<uintptr_t>(lp);
            if (cAddr == pAddr || cAddr == pAddr + 0x18 || cAddr == pAddr + 0x28) {
                return; // Player invulnerable during JCE Phase 1..5 charge & spatial dimension cut
            }
        }
    }
    uintptr_t enemy = 0;
    float hpBefore = 0.0f, maxHpBefore = 0.0f;
    bool isEnemyAI = ResolveEnemyFromControlObj(controlObj, enemy, hpBefore, maxHpBefore);

    void*   attackerGSObj = nullptr;
    int32_t dmgType       = -1;
    if (IsReadablePtr(dmgInfo, 0x50)) {
        const auto* di = reinterpret_cast<const uint8_t*>(dmgInfo);
        attackerGSObj  = *reinterpret_cast<void* const*>(di + 0x08);
        dmgType        = *reinterpret_cast<const int32_t*>(di + 0x3C);
    }

    void* localPlayerForHit = GetLocalPlayer();
    void* localPlayerGsForHit = IsValidPtr(localPlayerForHit)
        ? reinterpret_cast<void*>(reinterpret_cast<uint8_t*>(localPlayerForHit) + 0x28)
        : nullptr;
    // A custom cut already owns the binding (armed by ApplyCustomCutToEnemy): a re-entrant
    // damage event inside that cut must inherit it and must never arm a second one.
    const bool insideYamatoCustomCut = g_inYamatoCustomCut && g_hitCtx.pass == 2;
    const bool nativeYamatoCut = !insideYamatoCustomCut && isEnemyAI && hpBefore > 0.01f &&
        dmgType == kDmgTypeCut && attackerGSObj != nullptr && attackerGSObj == localPlayerGsForHit &&
        IsYamatoDesc(GetEquippedWeapon(localPlayerForHit));
    {
        // Native Yamato cut   -> arm the binding for this damage event.
        // Inside a custom cut -> keep the live binding untouched.
        // Any other damage    -> suspend the binding, so a nested NON-Yamato hit on the
        //                         same target can not inherit the Yamato armor redirect.
        const ArmorBindMode mode = nativeYamatoCut ? ArmorBindMode::Publish
                             : insideYamatoCustomCut ? ArmorBindMode::Inherit
                                                     : ArmorBindMode::Suspend;
        ScopedArmorHitBinding armorGuard(mode,
                                         nativeYamatoCut ? reinterpret_cast<void*>(enemy) : nullptr,
                                         ArmorHitKind::NativeMelee, false, {});
        g_detTakeDamage.Original<FnTakeDamage>()(controlObj, dmgInfo);
    }

    if (!isEnemyAI || hpBefore <= 0.01f) return;

    void* enemyPtr = reinterpret_cast<void*>(enemy);
    float hpAfter = hpBefore, maxHpAfter = maxHpBefore;
    bool deadNow = IsEnemyDead(enemyPtr);
    if (!deadNow) {
        if (!ReadEnemyHealth(enemyPtr, hpAfter, maxHpAfter) || hpAfter <= 0.01f) {
            deadNow = true;
        }
    }
    if (!deadNow) return;

    double nowSec = GetNowSec();
    if (g_inYamatoCustomCut) {
        TryAwardYamatoKill(enemy, nowSec, "takedamage_sync", true);
        return;
    }

    // Strict non-Yamato exclusion: buggy/vehicle, spikes/fall, firearms, explosives, molotov, NPC, or non-Yamato weapon
    void* localPlayer   = GetLocalPlayer();
    void* localPlayerGS = IsValidPtr(localPlayer)
        ? reinterpret_cast<void*>(reinterpret_cast<uint8_t*>(localPlayer) + 0x28)
        : nullptr;

    bool disallowedType = !IsAllowedDelayedYamatoDamageType(dmgType);
    bool externalAttacker = (attackerGSObj != nullptr && localPlayerGS != nullptr && attackerGSObj != localPlayerGS);
    bool nonYamatoPlayerWeapon = (attackerGSObj != nullptr && attackerGSObj == localPlayerGS &&
                                  !IsYamatoDesc(GetEquippedWeapon(localPlayer)));

    if (disallowedType || externalAttacker || nonYamatoPlayerWeapon) {
        RejectNonYamatoKill(enemy, nowSec);
        return;
    }

    // Within <=0.25s Yamato attribution window with Cut/Bleeding finishing tick only
    TryAwardYamatoKill(enemy, nowSec, "takedamage_window", false);
}

float __fastcall Hook_PlayerDI_GetMeleeDamage(void* player, float baseDmg, void* weapon, void* unk3, float unk4) {
    // Verified DL1 Steam 1.55 (gamedll 0xC4DD03..0xC4E791):
    //   - On [wmc+0x110] == 0x11 inside ApplyCustomCutToEnemy, engine passes baseDmg = (rawPanel * mulToPass)
    //     and forwards our return value straight to DealDamage! Returning baseDmg * legendMul preserves exact
    //     Pass 1 (0.0f), fixed Mirage damage, and targetBody * dmgMultiplier with zero Legend scaling.
    //   - Outside ApplyCustomCutToEnemy (e.g. inventory green-bonus query 0xBB80DE), return exact kBodyDmg.
    if (IsValidPtr(player) && player == GetLocalPlayer() && IsYamatoDesc(weapon)) {
        if (!std::isfinite(baseDmg) || baseDmg <= 0.0f) return 0.0f;
        if (g_inYamatoCustomCut) {
            return baseDmg * GetWeaponLegendDisplayMul(player, weapon);
        }
        return YamatoProgression::GetCurrentBodyDamage();
    }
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
    if (IsYamatoDesc(desc)) {
        // Independent damage sovereignty: cancel vanilla Legend melee display multiplier
        // (gamedll+0x006FD598 multiplies GetDamage() by legendMul; Yamato ItemType=0x10 uses statId 0x84)
        float targetBody = YamatoProgression::GetCurrentBodyDamage();
        void* player     = GetLocalPlayer();
        float legendMul  = GetWeaponLegendDisplayMul(player, desc);
        return std::max(1.0f, targetBody / legendMul);
    }
    return g_detItemGetDamage.Original<FnItemGetDamage>()(desc);
}

int __fastcall Hook_CraftItem(void* a1, void* baseItem, void* planDesc, void* player,
                              void* a5, uint64_t a6, void** outCreated) {
    // Legacy Craftplan_DMC5_Yamato_Resonance donor imprinting & 1250 floor removed per 2026-12-06 spec;
    // keep hook passive for clean logging if an older save somehow triggers a legacy craftplan.
    const TtlString* pName = GetItemDescName(planDesc);
    int res = g_detCraftItem.Original<FnCraftItem>()(a1, baseItem, planDesc, player, a5, a6, outCreated);
    if (pName && pName->len >= 21 && std::strncmp(pName->ptr, "Craftplan_DMC5_Yamato", 21) == 0) {
        LogMsg("Hook_CraftItem: legacy plan='%.*s' res=%d (resonance imprinting deprecated)",
               static_cast<int>(pName->len), pName->ptr, res);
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
    int32_t scr = -1, sub = -1, st = 0, md = 0;
    bool open = QueryLiveGameMenuActive(&scr, &sub, &st, &md);
    g_state.menuState           = st;
    g_state.activeMenuScreenId  = scr;
    g_state.overlayMenuScreenId = sub;
    g_state.menuMode            = md;
    g_state.isGameMenuOpen      = open;
    g_state.uiMenuActive        = open;
    return open;
}

bool IsInAnyGameMenu() {
    bool upgOpen = g_upgradeUiOpen.load(std::memory_order_acquire);
    g_state.upgradeUiOpen = upgOpen;
    return IsGameMenuOpen() || YamatoRenderer::IsMenuOpen() || upgOpen;
}

bool IsEscPauseMainPage() {
    int32_t scr = -1, sub = -1, st = 0, md = 0;
    QueryLiveGameMenuActive(&scr, &sub, &st, &md);
    if (!g_gameBase) return false;

    int32_t menuInGameId = *reinterpret_cast<const int32_t*>(g_gameBase + YamatoProfile::RVA_GAME_SCREENID_INGAME.get());
    int32_t expectedId   = (g_cfg.escPauseMainScreenIdOverride >= 0)
        ? g_cfg.escPauseMainScreenIdOverride
        : menuInGameId;

    static int32_t s_prevSt = -99, s_prevScr = -99, s_prevSub = -99;
    if ((scr >= 0 || sub >= 0) && (st != s_prevSt || scr != s_prevScr || sub != s_prevSub)) {
        s_prevSt = st; s_prevScr = scr; s_prevSub = sub;
        int32_t menuMainId = *reinterpret_cast<const int32_t*>(g_gameBase + YamatoProfile::RVA_GAME_SCREENID_MAIN.get());
        YAMATO_TRACE("EscMenuProbe: state=%d active=%d overlay=%d mode=%d menuInGameId=%d menuMainId=%d",
               static_cast<int>(st), static_cast<int>(scr), static_cast<int>(sub),
               static_cast<int>(md), static_cast<int>(menuInGameId), static_cast<int>(menuMainId));
    }

    return (st == 3 || st == 4) && expectedId >= 0 && scr == expectedId && sub == -1;
}

bool CanShowGameplayHud() {
    bool upgOpen = g_upgradeUiOpen.load(std::memory_order_acquire);
    g_state.upgradeUiOpen = upgOpen;
    if (IsGameMenuOpen() || upgOpen) return false;
    bool liveHasPlayer = false, liveFadeOrMovie = true;
    ProbeLiveGatePureReadOnly(liveHasPlayer, liveFadeOrMovie);
    ULONGLONG nowMs = GetTickCount64();
    ULONGLONG lastTickMs = g_lastCombatTickMs.load(std::memory_order_acquire);
    bool tickStale = (lastTickMs == 0) || (nowMs >= lastTickMs && (nowMs - lastTickMs) > 400ULL);
    if (!liveHasPlayer || !g_state.hasValidWorldCamera || tickStale) return false;
    if (g_state.inCutsceneOrFreeze || liveFadeOrMovie) return false;
    return true;
}

void SyncDtCapFromProgression(bool grantExpandedRune) {
    int32_t maxR = YamatoProgression::GetCurrentDtMaxRunes();
    g_cfg.dtMaxRunes = maxR;
    float maxF = static_cast<float>(maxR);
    if (grantExpandedRune) {
        g_state.dtCurrentRunes = std::min(maxF, g_state.dtCurrentRunes + 1.0f);
        g_state.dtFlashTimer   = 0.65f;
    } else {
        g_state.dtCurrentRunes = std::max(0.0f, std::min(maxF, g_state.dtCurrentRunes));
    }
}

void PlayUiMoveSfx() {
    if (!g_sfx.uiMove.pcmStereo.empty()) {
        PlaySfx(g_sfx.uiMove, 0.70f, 1.0f);
    } else {
        PlaySfx(g_sfx.chargePing, 0.36f, 1.32f);
    }
}

void PlayUiConfirmSfx() {
    if (!g_sfx.uiConfirm.pcmStereo.empty()) {
        PlaySfx(g_sfx.uiConfirm, 0.90f, 1.0f);
    } else {
        PlaySfx(g_sfx.notoFull, 0.78f, 1.15f);
    }
}

void PlayUiDenySfx() {
    if (!g_sfx.uiDeny.pcmStereo.empty()) {
        PlaySfx(g_sfx.uiDeny, 0.80f, 1.0f);
    } else {
        PlaySfx(g_sfx.notoShort, 0.52f, 0.68f);
    }
}

void PlayOrbGainSfx(bool hasPurple) {
    if (!g_cfg.enableOrbDropSfx) return;
    ULONGLONG nowMs = GetTickCount64();
    ULONGLONG prevMs = g_lastOrbSfxTickMs.load(std::memory_order_acquire);
    if (!hasPurple && nowMs >= prevMs && (nowMs - prevMs) < 90ULL) return;
    g_lastOrbSfxTickMs.store(nowMs, std::memory_order_release);

    if (hasPurple) {
        if (!g_sfx.orbPurple.pcmStereo.empty()) {
            PlaySfx(g_sfx.orbPurple, 0.88f, 1.0f);
        } else {
            PlaySfx(g_sfx.chargePing, 0.72f, 1.40f);
        }
    } else {
        if (!g_sfx.orbRed.pcmStereo.empty()) {
            PlaySfx(g_sfx.orbRed, 0.65f, RandRange(0.96f, 1.06f));
        } else {
            PlaySfx(g_sfx.mirageSpawn, 0.34f, RandRange(1.38f, 1.52f));
        }
    }
}

// YamatoPortal render snapshot glue: RenderFrameSnapshot::portal is added to engine_types.h by a
// concurrent task; until that member exists keep a file-local mirror so this TU compiles either way.
namespace {
template <typename S, typename = void>
struct SnapHasPortal : std::false_type {};
template <typename S>
struct SnapHasPortal<S, std::void_t<decltype(S::portal)>> : std::true_type {};

template <typename S>
void FillPortalSnap(S& s) {
    if constexpr (SnapHasPortal<S>::value) {
        YamatoPortal::FillRenderState(s.portal);
    } else {
        static YamatoPortalVfx::PortalRenderState s_portalFallback{};
        YamatoPortal::FillRenderState(s_portalFallback);
    }
}
} // namespace

void CopyRenderSnapshot(RenderFrameSnapshot& outSnap) {
    // TickCombatFrame() runs strictly on the main game thread via Hook_AnimTrackInstance_Update;
    // DX11 Hook_Present only reads the latest snapshot under shared SRWLOCK!
    AcquireSRWLockShared(&g_snapLock);
    outSnap = g_latestSnap;
    ReleaseSRWLockShared(&g_snapLock);

    // Always refresh live read-only CMenuLevel, LocalPlayer, Fade/Movie, Tick freshness, SurvivorLevel & DT fields
    // even while single-player is paused or transitioning through loading / quit-to-menu screens!
    int32_t scr = -1, sub = -1, st = 0, md = 0;
    bool menuOpen = QueryLiveGameMenuActive(&scr, &sub, &st, &md);
    bool upgOpen  = g_upgradeUiOpen.load(std::memory_order_acquire);
    bool escMain  = IsEscPauseMainPage();
    int32_t dtMax = YamatoProgression::GetCurrentDtMaxRunes();
    int32_t survLv = ReadSurvivorLevelPureReadOnly(std::max<int32_t>(1, g_state.survivorLevel));
    float survMul  = static_cast<float>(YamatoProgression::GetSurvivorOrbMultiplier(survLv));

    bool liveHasPlayer = false, liveFadeOrMovie = true;
    ProbeLiveGatePureReadOnly(liveHasPlayer, liveFadeOrMovie);

    ULONGLONG nowMs = GetTickCount64();
    ULONGLONG lastTickMs = g_lastCombatTickMs.load(std::memory_order_acquire);
    bool tickStale = (lastTickMs == 0) || (nowMs >= lastTickMs && (nowMs - lastTickMs) > 400ULL);

    bool validWorldCam = outSnap.hasCamera && liveHasPlayer;
    if (!menuOpen && tickStale) {
        // Combat tick stopped while no menu is open -> loading screen / level transition -> suppress HUD immediately!
        validWorldCam = false;
    }

    bool inCutsceneNow = outSnap.inCutsceneOrFreeze || liveFadeOrMovie;
    {
        bool extPurpGain = false, extAnyGain = false;
        bool inGameplayForHud = !menuOpen && !upgOpen && liveHasPlayer && validWorldCam && !inCutsceneNow;
        if (YamatoProgression::PollExternalOrbCommand(inGameplayForHud, false, &extPurpGain, &extAnyGain) &&
            inGameplayForHud && extAnyGain) {
            PlayOrbGainSfx(extPurpGain);
        }
    }

    outSnap.menuState           = st;
    outSnap.activeMenuScreenId  = scr;
    outSnap.overlayMenuScreenId = sub;
    outSnap.menuMode            = md;
    outSnap.isGameMenuOpen      = menuOpen;
    outSnap.isEscPauseMainPage  = escMain;
    outSnap.upgradeUiOpen       = upgOpen;
    outSnap.hasValidLocalPlayer = liveHasPlayer;
    outSnap.hasValidWorldCamera = validWorldCam;
    outSnap.inCutsceneOrFreeze  = inCutsceneNow;
    outSnap.hasYamatoOwned      = liveHasPlayer && (outSnap.hasYamatoOwned || g_state.hasYamatoOwned);
    outSnap.holdingYamato       = liveHasPlayer && g_state.holdingYamato;
    outSnap.survivorLevel       = survLv;
    outSnap.survivorOrbMul      = survMul;
    outSnap.dtMaxRunes          = dtMax;
    outSnap.dtCurrentRunes      = std::max(0.0f, std::min(static_cast<float>(dtMax), g_state.dtCurrentRunes));
    outSnap.dtFlashTimer        = g_state.dtFlashTimer;
    FillPortalSnap(outSnap);

    // Plan C Read-Only VFS Mount Self-Check (never runs in DllMain; waits >2.5s after Install()
    // AND until CMenuLevel menuState >= 1 or LocalPlayer is valid so InitializeGameScript is done).
    {
        AcquireSRWLockExclusive(&g_vfsProbeLock);
        if (!g_vfsLocked && g_state.hooksReady) {
            ULONGLONG instMs = g_installDoneTickMs.load(std::memory_order_acquire);
            if (instMs != 0 && nowMs >= instMs && (nowMs - instMs) >= 2500ULL && (st >= 1 || liveHasPlayer)) {
                if (g_vfsProbeAttempts == 0 ||
                    (nowMs >= g_vfsLastProbeMs && (nowMs - g_vfsLastProbeMs) >= 2000ULL)) {
                    const bool mgrrLoaded = IsLocalMgrrProxyDllLoaded();
                    const YamatoVfsCoexist::LiveScriptProbe probe = YamatoVfsCoexist::ProbeLiveVfs(mgrrLoaded);
                    if (!probe.checked) {
                        g_vfsLocked = true;
                        LogMsg("VfsMountCheck: skipped (filesystem_x64_rwdi.dll APIs unavailable)");
                    } else {
                        ++g_vfsProbeAttempts;
                        g_vfsLastProbeMs = nowMs;

                        const bool yamatoMounted = probe.yamatoSndGrp && probe.yamatoInvDef && probe.yamatoValidId;
                        const bool mgrrMounted   = mgrrLoaded
                            ? (probe.mgrrSndGrp && probe.mgrrInvDef && probe.mgrrValidId)
                            : false;
                        const bool yamatoMissing = !yamatoMounted;
                        const bool mgrrMissing   = mgrrLoaded && !mgrrMounted;

                        g_vfsCheckDone     = true;
                        g_vfsYamatoMissing = yamatoMissing;
                        g_vfsMgrrMissing   = mgrrMissing;

                        if (!yamatoMissing && !mgrrMissing) {
                            g_vfsLocked = true;
                            LogMsg("VfsMountCheck: yamatoMounted=%d (snd=%d inv=%d ids=%d) mgrrLoaded=%d mgrrMounted=%d (snd=%d inv=%d ids=%d) coexistHook=%d fired=%d overlay=%d",
                                   yamatoMounted ? 1 : 0, probe.yamatoSndGrp ? 1 : 0, probe.yamatoInvDef ? 1 : 0, probe.yamatoValidId ? 1 : 0,
                                   mgrrLoaded ? 1 : 0,
                                   mgrrMounted ? 1 : 0, probe.mgrrSndGrp ? 1 : 0, probe.mgrrInvDef ? 1 : 0, probe.mgrrValidId ? 1 : 0,
                                   probe.hookInstalled ? 1 : 0, probe.hookFired ? 1 : 0, probe.overlayMounted ? 1 : 0);
                            g_vfsLogged = true;
                        } else {
                            if (!g_vfsLogged) {
                                LogMsg("VfsMountCheck: yamatoMounted=%d (snd=%d inv=%d ids=%d) mgrrLoaded=%d mgrrMounted=%d (snd=%d inv=%d ids=%d) coexistHook=%d fired=%d overlay=%d",
                                       yamatoMounted ? 1 : 0, probe.yamatoSndGrp ? 1 : 0, probe.yamatoInvDef ? 1 : 0, probe.yamatoValidId ? 1 : 0,
                                       mgrrLoaded ? 1 : 0,
                                       mgrrMounted ? 1 : 0, probe.mgrrSndGrp ? 1 : 0, probe.mgrrInvDef ? 1 : 0, probe.mgrrValidId ? 1 : 0,
                                       probe.hookInstalled ? 1 : 0, probe.hookFired ? 1 : 0, probe.overlayMounted ? 1 : 0);
                                g_vfsLogged = true;
                            }
                            if (g_vfsProbeAttempts >= 3) {
                                g_vfsLocked = true;
                            }
                        }
                    }
                }
            }
        }
        outSnap.vfsCheckDone     = g_vfsCheckDone;
        outSnap.vfsYamatoMissing = g_vfsYamatoMissing;
        outSnap.vfsMgrrMissing   = g_vfsMgrrMissing;
        ReleaseSRWLockExclusive(&g_vfsProbeLock);
    }

    g_state.menuState           = st;
    g_state.activeMenuScreenId  = scr;
    g_state.overlayMenuScreenId = sub;
    g_state.menuMode            = md;
    g_state.isGameMenuOpen      = menuOpen;
    g_state.uiMenuActive        = menuOpen;
    g_state.isEscPauseMainPage  = escMain;
    g_state.upgradeUiOpen       = upgOpen;
    g_state.hasValidLocalPlayer = liveHasPlayer;
    g_state.hasValidWorldCamera = validWorldCam;
    g_state.inCutsceneOrFreeze  = outSnap.inCutsceneOrFreeze;
    g_state.survivorLevel       = survLv;
    g_state.survivorOrbMul      = survMul;
}

void RefillDevilTriggerFull() {
    int32_t maxR = YamatoProgression::GetCurrentDtMaxRunes();
    g_cfg.dtMaxRunes       = maxR;
    g_state.dtCurrentRunes = static_cast<float>(maxR);
    g_state.dtFlashTimer   = 0.5f;
}

void ResetResonanceDamage() {
    g_cfg.yamatoResonanceDmg = 0.0f;
    SetStatusToast(UiText(u8"请在 ESC 菜单中选择「阎魔刀强化」", "UPGRADE YAMATO VIA ESC -> YAMATO UPGRADE"), 2000);
}

bool Install() {
    HMODULE hEng  = GetModuleHandleA("engine_x64_rwdi.dll");
    HMODULE hGame = GetModuleHandleA("gamedll_x64_rwdi.dll");
    if (!hEng || !hGame) {
        LogMsg("Missing engine or gamedll module!");
        return false;
    }
    g_engineBase      = reinterpret_cast<uintptr_t>(hEng);
    g_gameBase        = reinterpret_cast<uintptr_t>(hGame);
    g_engineImageSize = ReadModuleSizeOfImage(g_engineBase);
    g_gameImageSize   = ReadModuleSizeOfImage(g_gameBase);
    if (g_engineImageSize == 0 || g_gameImageSize == 0) {
        LogMsg("WARN: PE SizeOfImage fallback activated (eng=0x%llX game=0x%llX)",
               static_cast<unsigned long long>(g_engineImageSize),
               static_cast<unsigned long long>(g_gameImageSize));
        if (g_engineImageSize == 0) g_engineImageSize = 0x01800000ULL;
        if (g_gameImageSize   == 0) g_gameImageSize   = 0x02800000ULL;
    }

    // Resolve VCRUNTIME140!_purecall sentinel & clear cached concrete engine physics vtables
    g_fnPurecall         = nullptr;
    g_vtblCPhysicsBind   = nullptr;
    g_vtblPhysicsRagdoll = nullptr;
    g_vtblPhysicsWalkFly = nullptr;
    if (HMODULE hVcr = GetModuleHandleW(L"VCRUNTIME140.dll")) {
        g_fnPurecall = reinterpret_cast<void*>(GetProcAddress(hVcr, "_purecall"));
    }

    // Resolve exported engine procedures
    g_fnGsGetLevel       = reinterpret_cast<FnGsGetLevel>(reinterpret_cast<void*>(GetProcAddress(hEng, "?GetLevel@IGSObject@@QEBAPEAVILevel@@XZ")));
    g_fnGetFXManager     = reinterpret_cast<FnLevelGetFXManager>(GetProcAddress(hEng, "?GetFXManager@IGSObject@@QEAAPEAVIFXManager@@XZ"));
    g_fnGetActiveCamera  = nullptr;
    g_fnGetCombinedMtx   = reinterpret_cast<FnGetCombinedMatrix>(GetProcAddress(hEng, "?GetCombinedMatrix@IBaseCamera@@QEAAAEBVmtx44@@XZ"));
    g_fnGetCamPos        = reinterpret_cast<FnGetCamVec>(GetProcAddress(hEng, "?GetPosition@IBaseCamera@@QEBA?BVvec3@@XZ"));
    g_fnGetCamFwd        = reinterpret_cast<FnGetCamVec>(GetProcAddress(hEng, "?GetForwardVector@IBaseCamera@@QEBA?BVvec3@@XZ"));
    g_fnGetCamLeft       = reinterpret_cast<FnGetCamVec>(GetProcAddress(hEng, "?GetLeftVector@IBaseCamera@@QEBA?BVvec3@@XZ"));
    g_fnCamGetFov        = reinterpret_cast<FnCamGetFov>(GetProcAddress(hEng, "?GetFOV@IBaseCamera@@QEAAMXZ"));
    g_fnCamSetFov        = reinterpret_cast<FnCamSetFov>(GetProcAddress(hEng, "?SetFOV@IBaseCamera@@QEAAXM@Z"));
    g_fnCamForceFrame    = reinterpret_cast<FnCamForceFrame>(GetProcAddress(hEng, "?ForceFrame@IBaseCamera@@QEAAXXZ"));
    g_fnModelGetElemID   = reinterpret_cast<FnModelGetElemID>(GetProcAddress(hEng, "?GetElementID@IModelObject@@QEBAHPEBD@Z"));
    g_fnModelIsHidden    = reinterpret_cast<FnModelIsHidden>(GetProcAddress(hEng, "?IsElementHidden@IModelObject@@QEBA_NH@Z"));
    g_fnCtrlGetWorldPos  = reinterpret_cast<FnCtrlGetWorldPos>(GetProcAddress(hEng, "?GetWorldPosition@IControlObject@@QEBA?AVvec3@@XZ"));
    g_fnCtrlSetWorldPos  = reinterpret_cast<FnCtrlSetWorldPos>(GetProcAddress(hEng, "?SetWorldPosition@IControlObject@@QEAAXAEBVvec3@@@Z"));
    g_fnCtrlPhysicsBind  = reinterpret_cast<FnCtrlPhysicsBind>(GetProcAddress(hEng, "?PhysicsBind@IControlObject@@QEAAPEAVIPhysicsBind@@XZ"));
    g_fnGetPhysicsRagdoll= reinterpret_cast<FnGetPhysicsRagdoll>(GetProcAddress(hEng, "?GetPhysicsRagdoll@IPhysicsRagdollConfig@@QEAAPEAVIPhysicsRagdoll@@XZ"));
    g_fnSetDontApplyAnim = reinterpret_cast<FnSetDontApplyAnim>(GetProcAddress(hEng, "?SetDontApplyAnim@IModelObject@@QEAAX_N@Z"));
    g_fnRaytest          = reinterpret_cast<FnRaytest>(GetProcAddress(hEng, "?Raytest@IGSObject@@QEAA_NEAEBVvec3@@0GPEAVIControlObject@@IIH@Z"));
    g_fnSetVisible       = *reinterpret_cast<FnSetVisible*>(g_gameBase + YamatoProfile::RVA_GAME_IAT_SET_VISIBLE.get());

    g_fnSpatialSphere    = reinterpret_cast<FnSpatialSphere>(g_gameBase + YamatoProfile::RVA_GAME_SPATIAL_SPHERE.get());
    g_fnApplyShockwave   = reinterpret_cast<FnApplyShockwaveHit>(g_gameBase + YamatoProfile::RVA_GAME_APPLY_SHOCKWAVE.get());
    g_fnStartStepMove    = reinterpret_cast<FnStartStepMove>(g_gameBase + YamatoProfile::RVA_GAME_START_STEP_MOVE.get());
    g_fnSetCurrentAttack = reinterpret_cast<FnWmcSetCurrentAttack>(g_gameBase + YamatoProfile::RVA_GAME_WMC_SET_CUR_ATK.get());
    {
        static const uint8_t sigWmcCheckWpn[15] = {
            0x48,0x89,0x5C,0x24,0x10, 0x48,0x89,0x74,0x24,0x18, 0x57, 0x48,0x83,0xEC,0x20
        };
        const auto* pCheckWpn = reinterpret_cast<const uint8_t*>(
            g_gameBase + YamatoProfile::RVA_GAME_WMC_CHECK_WPN_CHANGED.get());
        if (IsReadablePtr(pCheckWpn, sizeof(sigWmcCheckWpn)) &&
            std::memcmp(pCheckWpn, sigWmcCheckWpn, sizeof(sigWmcCheckWpn)) == 0) {
            g_fnWmcCheckWeaponChanged = reinterpret_cast<FnWmcCheckWeaponChanged>(
                const_cast<uint8_t*>(pCheckWpn));
        } else {
            g_fnWmcCheckWeaponChanged = nullptr;
            LogMsg("WARN: WMC::CheckWeaponChanged signature mismatch, falling back to cache-zero only");
        }
    }
    g_fnGetEquippedItem  = reinterpret_cast<FnGetEquippedItem>(g_gameBase + YamatoProfile::RVA_GAME_GET_EQUIPPED_ITEM.get());

    // Verified prologues (and ChainDetour64 automatically chains if avifil32/winmm already detoured!)
    static const uint8_t sigWmcAct[16]      = {0x48,0x89,0x5C,0x24,0x10,0x57,0x48,0x83,0xEC,0x30,0x80,0x79,0x10,0x00,0x8B,0xDA};
    static const uint8_t sigWtcAct[16]      = {0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x30,0x80,0x79,0x10,0x00,0x8B,0xDA};
    static const uint8_t sigWmcThrowAim[17] = {0x40,0x53,0x48,0x83,0xEC,0x40,0x48,0x8B,0x01,0x48,0x8B,0xD9,0x0F,0x29,0x74,0x24,0x30};
    static const uint8_t sigWmcSetAtk[15]   = {0x40,0x53,0x55,0x48,0x83,0xEC,0x78,0x48,0x63,0xEA,0x48,0x8B,0xD9,0x8B,0xD5};
    static const uint8_t sigWmcExecThrow[16]= {0x40,0x53,0x48,0x83,0xEC,0x70,0x80,0xB9,0x25,0x03,0x00,0x00,0x00,0x48,0x8B,0xD9};
    static const uint8_t sigAnimUpd[16]     = {0x40,0x53,0x48,0x83,0xEC,0x70,0x48,0x8B,0x41,0x10,0x48,0x8B,0xD9,0x48,0x85,0xC0};
    static const uint8_t sigAtkDur[17]   = {0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x48,0x63,0xB9,0x10,0x01,0x00,0x00};
    static const uint8_t sigSetupHit[15] = {0x40,0x55,0x56,0x48,0x8D,0x6C,0x24,0xF8,0x48,0x81,0xEC,0x08,0x01,0x00,0x00};
    static const uint8_t sigMeleeDmg[18] = {0x40,0x53,0x55,0x41,0x57,0x48,0x81,0xEC,0x80,0x00,0x00,0x00,0x44,0x0F,0x29,0x4C,0x24,0x40};
    static const uint8_t sigDecCond[17]  = {0x48,0x8B,0xC4,0x55,0x41,0x55,0x48,0x8D,0x68,0xA1,0x48,0x81,0xEC,0xB8,0x00,0x00,0x00};
    static const uint8_t sigDurLoss[19]  = {0x48,0x89,0x5C,0x24,0x10,0x56,0x48,0x83,0xEC,0x50,0x48,0x8D,0x5A,0x18,0x0F,0x29,0x74,0x24,0x40};
    static const uint8_t sigSlots0[16]   = {0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0x48,0x8B,0x49,0x08,0x48,0x85,0xC9};
    static const uint8_t sigItemDmg[16]  = {0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x40,0x48,0x8B,0x01,0x48,0x8B,0xD9};
    static const uint8_t sigCraft[19]    = {0x48,0x89,0x4C,0x24,0x08,0x55,0x56,0x41,0x54,0x41,0x56,0x48,0x8D,0xAC,0x24,0x68,0xFF,0xFF,0xFF};

    g_state.hookWmcActionOk = g_detWmcOnAction.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_WMC_ON_ACTION.get()),
        reinterpret_cast<void*>(&Hook_WMC_OnAction), 16, sigWmcAct, sizeof(sigWmcAct));
    g_state.hookWtcActionOk = g_detWtcOnAction.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_WTC_ON_ACTION.get()),
        reinterpret_cast<void*>(&Hook_WTC_OnAction), 16, sigWtcAct, sizeof(sigWtcAct));

    bool throwAimOk = g_detWmcThrowAim.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_WMC_UPD_THROW_AIM.get()),
        reinterpret_cast<void*>(&Hook_WMC_UpdateMeleeThrowAim), 17, sigWmcThrowAim, sizeof(sigWmcThrowAim));
    bool setAtkOk = g_detWmcSetCurAtk.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_WMC_SET_CUR_ATK.get()),
        reinterpret_cast<void*>(&Hook_WMC_SetCurrentAttack), 15, sigWmcSetAtk, sizeof(sigWmcSetAtk));
    bool execThrowOk = g_detWmcExecThrow.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_WMC_EXEC_THROW.get()),
        reinterpret_cast<void*>(&Hook_WMC_ExecuteMeleeThrow), 16, sigWmcExecThrow, sizeof(sigWmcExecThrow));

    g_state.hookAnimOk = g_detAnimUpdate.Install(
        reinterpret_cast<void*>(g_engineBase + YamatoProfile::RVA_ENGINE_ANIM_UPDATE.get()),
        reinterpret_cast<void*>(&Hook_AnimTrackInstance_Update), 16, sigAnimUpd, sizeof(sigAnimUpd));

    bool durOk1 = g_detWmcAttackDur.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_WMC_ATTACK_DUR.get()),
        reinterpret_cast<void*>(&Hook_WMC_GetAttackDuration), 17, sigAtkDur, sizeof(sigAtkDur));
    bool hitOk1 = g_detWmcSetupHitWin.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_WMC_SETUP_HITWIN.get()),
        reinterpret_cast<void*>(&Hook_WMC_SetupHitWindow), 15, sigSetupHit, sizeof(sigSetupHit));

    g_detMeleeDmg.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_GET_MELEE_DMG.get()),
        reinterpret_cast<void*>(&Hook_PlayerDI_GetMeleeDamage), 18, sigMeleeDmg, sizeof(sigMeleeDmg));
    bool c1 = g_detDecreaseCond.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_DECREASE_COND.get()),
        reinterpret_cast<void*>(&Hook_DecreaseCondition), 17, sigDecCond, sizeof(sigDecCond));
    bool c2 = g_detDurabilityLoss.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_DURABILITY_LOSS.get()),
        reinterpret_cast<void*>(&Hook_DurabilityLoss), 19, sigDurLoss, sizeof(sigDurLoss));
    g_state.hookDurabilityOk = (c1 && c2);

    g_detCraftingSlots0.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_CRAFTING_SLOTS0.get()),
        reinterpret_cast<void*>(&Hook_GetCraftingSlots0), 16, sigSlots0, sizeof(sigSlots0));
    g_detItemGetDamage.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_ITEM_GET_DAMAGE.get()),
        reinterpret_cast<void*>(&Hook_ItemDesc_GetDamage), 16, sigItemDmg, sizeof(sigItemDmg));
    g_detCraftItem.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_CRAFT_ITEM.get()),
        reinterpret_cast<void*>(&Hook_CraftItem), 19, sigCraft, sizeof(sigCraft));

    // Hook CHudEnemyHpItem::Update (chains cleanly onto winmm.dll if installed!)
    g_detHudEnemyHp.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_HUD_ENEMY_HP.get()),
        reinterpret_cast<void*>(&Hook_HudEnemyHp_Update), 15, nullptr, 0, true);

    // Hook IControlObject::TakeDamage (17B prologue; chains cleanly onto winmm.dll / dl1-hp-damage-numbers!)
    void* pTakeDmg = reinterpret_cast<void*>(
        GetProcAddress(hEng, "?TakeDamage@IControlObject@@UEAAXAEBUSDamageInfo@@@Z"));
    if (!IsValidPtr(pTakeDmg)) {
        pTakeDmg = reinterpret_cast<void*>(g_engineBase + YamatoProfile::RVA_ENGINE_TAKE_DAMAGE.get());
    }
    static const uint8_t sigTakeDmg[17] = {
        0x40,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0x41,0x08,0x48,0x8B,0xF9,0x48,0x8B,0x48,0x40
    };
    bool takeDmgOk = g_detTakeDamage.Install(
        pTakeDmg, reinterpret_cast<void*>(&Hook_TakeDamage), 17, sigTakeDmg, sizeof(sigTakeDmg), true);

    // ArmorHealthModule::Damage: exact 15-byte, whole-instruction, non-RIP prologue.
    static const uint8_t sigArmorDamage[15] = {
        0x48,0x8B,0xC4,0x48,0x89,0x58,0x10,0xF3,0x0F,0x11,0x50,0x18,0x55,0x56,0x57
    };
    bool armorDmgOk = g_detArmorDamage.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_ARMOR_DAMAGE.get()),
        reinterpret_cast<void*>(&Hook_ArmorDamage), 15, sigArmorDamage, sizeof(sigArmorDamage), true);
    LogMsg("Hook ArmorHealthModule::Damage -> ok=%d chained=%d (gamedll+0x00279AF0)",
           armorDmgOk ? 1 : 0, g_detArmorDamage.IsChained() ? 1 : 0);
    if (!armorDmgOk) {
        LogMsg("ERROR: ArmorHealthModule::Damage hook failed (signature/target); per-part armor disabled, vanilla behavior retained");
    }

    // Hook CameraFPPDI::Update (chainable so dl1-agent-debug if present coexists cleanly!)
    static const uint8_t sigFppCamUpd[14] = {0x48,0x8B,0xC4,0x57,0x48,0x81,0xEC,0xE0,0x00,0x00,0x00,0x48,0x8B,0xF9};
    bool fppCamOk = g_detFppCamUpdate.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_FPP_CAM_UPDATE.get()),
        reinterpret_cast<void*>(&Hook_CameraFPPDI_Update), 14, sigFppCamUpd, sizeof(sigFppCamUpd), true);

    // Hook SessionDI::LoadSavedGameState (15B prologue, 0 RIP-relative insns) to capture exact active save slot name.
    static const uint8_t sigLoadSavedState[15] = {
        0x48,0x89,0x5C,0x24,0x10, 0x44,0x88,0x4C,0x24,0x20, 0x44,0x88,0x44,0x24,0x18
    };
    bool loadSaveOk = g_detLoadSavedState.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_LOAD_SAVED_STATE.get()),
        reinterpret_cast<void*>(&Hook_SessionLoadSavedState), 15, sigLoadSavedState, sizeof(sigLoadSavedState), true);
    LogMsg("Hook SessionDI::LoadSavedGameState -> ok=%d chained=%d", loadSaveOk ? 1 : 0, g_detLoadSavedState.IsChained() ? 1 : 0);

    // Hook PlayerDI::CalcFallDmg (20B non-RIP prologue; chains cleanly onto dl1-agent-debug if present)
    static const uint8_t sigCalcFallDmg[20] = {
        0x40,0x55, 0x57, 0x41,0x57,
        0x48,0x8D,0xAC,0x24,0x30,0xFF,0xFF,0xFF,
        0x48,0x81,0xEC,0xD0,0x01,0x00,0x00
    };
    bool fallDmgOk = g_detCalcFallDmg.Install(
        reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_CALC_FALL_DMG.get()),
        reinterpret_cast<void*>(&Hook_Player_CalcFallDmg),
        20, sigCalcFallDmg, sizeof(sigCalcFallDmg), true);
    LogMsg("Hook PlayerDI::CalcFallDmg -> ok=%d chained=%d", fallDmgOk ? 1 : 0, g_detCalcFallDmg.IsChained() ? 1 : 0);

    // Hook PlayerDI::GetMaxHealth (gamedll+0x00BA7170; 16B non-RIP prologue, stolenLen MUST be 16)
    // -> grants the Blue Orb max-HP bonus to the LOCAL player only.
    static const uint8_t sigGetMaxHealth[16] = {
        0x48,0x89,0x5C,0x24,0x08, 0x57, 0x48,0x83,0xEC,0x20, 0x48,0x8B,0x01, 0x48,0x8B,0xF9
    };
    bool maxHpOk = false;
    {
        const uint8_t* target = reinterpret_cast<const uint8_t*>(g_gameBase + YamatoProfile::RVA_GAME_PLAYER_MAX_HEALTH.get());
        if (!IsReadablePtr(target, sizeof(sigGetMaxHealth))) {
            LogMsg("WARN: PlayerDI::GetMaxHealth is not readable, max-HP hook skipped");
        } else {
            // Another mod may already own this target with an absolute jump -> chain onto it instead of skipping.
            const bool alreadyDetoured = (target[0] == 0xFF && target[1] == 0x25);
            if (!alreadyDetoured && std::memcmp(target, sigGetMaxHealth, sizeof(sigGetMaxHealth)) != 0) {
                LogMsg("WARN: PlayerDI::GetMaxHealth signature mismatch, max-HP hook skipped");
            } else {
                maxHpOk = g_detGetMaxHealth.Install(
                    reinterpret_cast<void*>(g_gameBase + YamatoProfile::RVA_GAME_PLAYER_MAX_HEALTH.get()),
                    reinterpret_cast<void*>(&Hook_PlayerDI_GetMaxHealth),
                    16, sigGetMaxHealth, sizeof(sigGetMaxHealth));
                LogMsg("Hook PlayerDI::GetMaxHealth -> ok=%d chained=%d",
                       maxHpOk ? 1 : 0, g_detGetMaxHealth.IsChained() ? 1 : 0);
            }
        }
    }

    // Chainable VTable hooks on ItemDescWithContext (+0x150 Color, +0x988 DmgType, +0x9D8 Force, +0xA18 UpLift)
    g_ctxVtbl = reinterpret_cast<void**>(g_gameBase + YamatoProfile::RVA_GAME_CTX_VTABLE.get());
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
    ApplyBytesIfVanilla(g_gameBase + YamatoProfile::RVA_GAME_SLOT_BOUNDS_LOOP1.get(), kOrigSlotBounds1, kPatchSlotBounds1,
                        kPatchSlotBounds1, sizeof(kOrigSlotBounds1), g_slotLoop1PatchedByUs);
    ApplyBytesIfVanilla(g_gameBase + YamatoProfile::RVA_GAME_SLOT_BOUNDS_LOOP2.get(), kOrigSlotBounds2, kPatchSlotBounds2,
                        kPatchSlotBounds2, sizeof(kOrigSlotBounds2), g_slotLoop2PatchedByUs);

    // Vanilla engine+0x003C2450 PABlender Ragdoll NULL-Guard (prevents NULL [rbx+0x1C0] / [rax+0xA8] AV
    // when CODEPhysicsRagdoll::vtable[+0x270] runs after ClearPABlendData; jumps to 0x3C25A6 preserving r13/esi/r15)
    if (!g_ragdollGuardInstalled && g_engineBase != 0) {
        auto* ragTarget     = reinterpret_cast<uint8_t*>(g_engineBase + YamatoProfile::RVA_ENGINE_RAGDOLL_LOOP.get());
        const auto* ragExit = reinterpret_cast<const uint8_t*>(g_engineBase + YamatoProfile::RVA_ENGINE_RAGDOLL_LOOP_EXIT.get());
        if (IsReadablePtr(ragTarget, sizeof(kSigEngineRagdollLoop)) &&
            IsReadablePtr(ragExit, sizeof(kSigEngineRagdollExit)) &&
            std::memcmp(ragTarget, kSigEngineRagdollLoop, sizeof(kSigEngineRagdollLoop)) == 0 &&
            std::memcmp(ragExit, kSigEngineRagdollExit, sizeof(kSigEngineRagdollExit)) == 0) {
            uint8_t* stub = reinterpret_cast<uint8_t*>(
                VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
            if (stub) {
                static const uint8_t kStubTemplate[52] = {
                    0x48, 0x8B, 0x83, 0xC0, 0x01, 0x00, 0x00, // 0x00: mov  rax, QWORD PTR [rbx+0x1C0]
                    0x48, 0x85, 0xC0,                         // 0x07: test rax, rax
                    0x74, 0x1A,                               // 0x0A: je   0x26 (exit_null)
                    0x48, 0x8B, 0x88, 0xA8, 0x00, 0x00, 0x00, // 0x0C: mov  rcx, QWORD PTR [rax+0xA8]
                    0x48, 0x85, 0xC9,                         // 0x13: test rcx, rcx
                    0x74, 0x0E,                               // 0x16: je   0x26 (exit_null)
                    0xFF, 0x25, 0x00, 0x00, 0x00, 0x00,       // 0x18: jmp  QWORD PTR [rip+0] -> contAddr
                    0,0,0,0,0,0,0,0,                          // 0x1E: contAddr
                    0xFF, 0x25, 0x00, 0x00, 0x00, 0x00,       // 0x26: jmp  QWORD PTR [rip+0] -> exitAddr
                    0,0,0,0,0,0,0,0                           // 0x2C: exitAddr
                };
                uint64_t contAddr = static_cast<uint64_t>(g_engineBase + YamatoProfile::RVA_ENGINE_RAGDOLL_LOOP_CONT.get());
                uint64_t exitAddr = static_cast<uint64_t>(g_engineBase + YamatoProfile::RVA_ENGINE_RAGDOLL_LOOP_EXIT.get());
                std::memcpy(stub, kStubTemplate, sizeof(kStubTemplate));
                std::memcpy(stub + 0x1E, &contAddr, sizeof(uint64_t));
                std::memcpy(stub + 0x2C, &exitAddr, sizeof(uint64_t));
                FlushInstructionCache(GetCurrentProcess(), stub, 64);

                std::memcpy(g_ragdollGuardOrigBytes, ragTarget, 14);
                DWORD oldProt = 0;
                if (VirtualProtect(ragTarget, 14, PAGE_EXECUTE_READWRITE, &oldProt)) {
                    uint8_t jmpPatch[14] = {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00};
                    uint64_t stubAddr = reinterpret_cast<uint64_t>(stub);
                    std::memcpy(jmpPatch + 6, &stubAddr, sizeof(uint64_t));
                    std::memcpy(ragTarget, jmpPatch, 14);
                    VirtualProtect(ragTarget, 14, oldProt, &oldProt);
                    FlushInstructionCache(GetCurrentProcess(), ragTarget, 14);
                    g_ragdollGuardStub      = stub;
                    g_ragdollGuardInstalled = true;
                } else {
                    VirtualFree(stub, 0, MEM_RELEASE);
                }
            }
        } else {
            LogMsg("WARN: Ragdoll loop signature mismatch, skipped ragdoll NULL guard");
        }
    }

    LoadAllSfx();
    YamatoShrine::Init(g_engineBase, g_gameBase);
    YamatoScabbard::Init(g_engineBase, g_gameBase);

    {
        HMODULE hFs = GetModuleHandleA("filesystem_x64_rwdi.dll");
        g_fnFsExists = hFs
            ? reinterpret_cast<FnFsExists>(reinterpret_cast<void*>(GetProcAddress(hFs, "?exists@fs@@YA_NPEBD@Z")))
            : nullptr;
        AcquireSRWLockExclusive(&g_vfsProbeLock);
        g_vfsCheckDone     = false;
        g_vfsYamatoMissing = false;
        g_vfsMgrrMissing   = false;
        g_vfsLocked        = false;
        g_vfsLogged        = false;
        g_vfsProbeAttempts = 0;
        g_vfsLastProbeMs   = 0;
        ReleaseSRWLockExclusive(&g_vfsProbeLock);
        g_installDoneTickMs.store(GetTickCount64(), std::memory_order_release);
    }

    LogMsg("Hooks installed: wmcAct=%d wtcAct=%d throwAim=%d setAtk=%d execThrow=%d dur=%d(chain=%d) hit=%d(chain=%d) anim=%d(chain=%d) takeDmg=%d(chain=%d) fppCam=%d(chain=%d) vtbl=%d ragGuard=%d setDontApplyAnim=%d getPhysRag=%d hiltApi=%d engImg=0x%llX gameImg=0x%llX menuProbe=CMenuLevel",
           g_state.hookWmcActionOk ? 1 : 0, g_state.hookWtcActionOk ? 1 : 0,
           throwAimOk ? 1 : 0, setAtkOk ? 1 : 0, execThrowOk ? 1 : 0,
           durOk1 ? 1 : 0, g_detWmcAttackDur.IsChained() ? 1 : 0,
           hitOk1 ? 1 : 0, g_detWmcSetupHitWin.IsChained() ? 1 : 0,
           g_state.hookAnimOk ? 1 : 0, g_detAnimUpdate.IsChained() ? 1 : 0,
           takeDmgOk ? 1 : 0, g_detTakeDamage.IsChained() ? 1 : 0,
           fppCamOk ? 1 : 0, g_detFppCamUpdate.IsChained() ? 1 : 0,
           g_ctxVtblHooked ? 1 : 0,
           g_ragdollGuardInstalled ? 1 : 0,
           g_fnSetDontApplyAnim ? 1 : 0, g_fnGetPhysicsRagdoll ? 1 : 0,
           g_fnModelGetElemID ? 1 : 0,
           static_cast<unsigned long long>(g_engineImageSize),
           static_cast<unsigned long long>(g_gameImageSize));

    g_state.hooksReady = g_state.hookWmcActionOk && g_state.hookWtcActionOk;
    return g_state.hooksReady;
}

void Uninstall() {
    YamatoProgression::FlushPendingAsync();
    YamatoScabbard::Shutdown();
    YamatoShrine::Shutdown();
    g_lastPurgedPlayer      = nullptr;
    g_purgePassCount        = 0;
    g_lastPurgeCheckSec     = 0.0;
    g_lastTickPlayer        = nullptr;
    g_lastTickLevel         = nullptr;
    g_ymt.lastWmc           = nullptr;
    g_lock.target           = nullptr;
    g_lock.targetHm         = 0;
    g_lock.recentTarget     = nullptr;
    g_lock.recentTargetHm   = 0;
    g_mirage.rain.active    = false;
    g_mirage.rain.primaryEnemy   = nullptr;
    g_mirage.rain.primaryEnemyHm = 0;
    g_mirage.blades.clear();
    g_cachedWpnProbeModel   = nullptr;
    g_cachedFppModel        = nullptr;
    g_cachedFppHandElemId   = -1;
    g_cachedFppHandBoneName = "none";
    g_loggedFppProbe        = false;
    // Process exit / DLL unload: drop tracking containers directly without calling engine methods on torn-down objects
    g_pinnedEnemies.clear();
    ResetJceStateForLevelChange(false);
    AcquireSRWLockExclusive(&g_maxHpCacheLock);
    g_enemyTrueMaxHp.clear();
    ReleaseSRWLockExclusive(&g_maxHpCacheLock);
    AcquireSRWLockExclusive(&g_killAttribLock);
    g_yamatoAttrib.clear();
    g_pendingStyleKills.clear();
    g_awardedDeadEnemies.clear();
    ReleaseSRWLockExclusive(&g_killAttribLock);
    g_lastOwnedCheckPlayer = nullptr;
    g_cachedYamatoOwned    = false;
    g_lastCombatTickMs.store(0, std::memory_order_release);
    g_installDoneTickMs.store(0, std::memory_order_release);
    AcquireSRWLockExclusive(&g_vfsProbeLock);
    g_vfsCheckDone     = false;
    g_vfsYamatoMissing = false;
    g_vfsMgrrMissing   = false;
    g_vfsLocked        = false;
    g_vfsLogged        = false;
    g_vfsProbeAttempts = 0;
    g_vfsLastProbeMs   = 0;
    ReleaseSRWLockExclusive(&g_vfsProbeLock);
    YamatoPortal::Shutdown();
    g_audio.Shutdown();

    if (g_ragdollGuardInstalled && g_engineBase != 0) {
        auto* ragTarget = reinterpret_cast<uint8_t*>(g_engineBase + YamatoProfile::RVA_ENGINE_RAGDOLL_LOOP.get());
        DWORD oldProt = 0;
        if (VirtualProtect(ragTarget, 14, PAGE_EXECUTE_READWRITE, &oldProt)) {
            std::memcpy(ragTarget, g_ragdollGuardOrigBytes, 14);
            VirtualProtect(ragTarget, 14, oldProt, &oldProt);
            FlushInstructionCache(GetCurrentProcess(), ragTarget, 14);
        }
        if (g_ragdollGuardStub) {
            VirtualFree(g_ragdollGuardStub, 0, MEM_RELEASE);
            g_ragdollGuardStub = nullptr;
        }
        g_ragdollGuardInstalled = false;
    }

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

    g_detLoadSavedState.Uninstall();
    g_detGetMaxHealth.Uninstall();
    g_detCalcFallDmg.Uninstall();
    g_detFppCamUpdate.Uninstall();
    g_detArmorDamage.Uninstall();
    g_detTakeDamage.Uninstall();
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
    g_detWmcExecThrow.Uninstall();
    g_detWmcSetCurAtk.Uninstall();
    g_detWmcThrowAim.Uninstall();
    g_detWtcOnAction.Uninstall();
    g_detWmcOnAction.Uninstall();
    g_engineImageSize = 0;
    g_gameImageSize   = 0;
}

} // namespace YamatoCombat
