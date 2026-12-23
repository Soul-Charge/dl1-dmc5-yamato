#include "yamato_shrine.h"
#include "config.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace YamatoShrine {
namespace {

constexpr float kPi = 3.14159265358979323846f;

// Verified Dying Light 1 (Steam 1.55 x64) gamedll_x64_rwdi.dll RVAs
constexpr uintptr_t kRvaModelObjectRtti = 0x01CC50C0; // CRTTI global for "ModelObject"
constexpr uintptr_t kRvaGiveItem        = 0x00BAE930; // IPlayerCheat::GiveItem
constexpr uintptr_t kRvaGameIatMalloc   = 0x0137A3D8; // gamedll CRT malloc
constexpr uintptr_t kRvaGameIatFree     = 0x0137A3D0; // gamedll CRT free
constexpr uintptr_t kRvaCtxGetName      = 0x0074AA60; // ItemDescWithContext::GetName (requires +0x8 non-null)

// Engine exported function signatures (verified in engine_x64_rwdi.dll)
using FnGetLevel           = void* (__fastcall*)(void* iGsObj);
using FnGetLevelName       = const char* (__fastcall*)(void* iLevel);
using FnIsLoading          = bool  (__fastcall*)(void* iLevel);
using FnCreateObject       = void* (__fastcall*)(void* parentGs, const void* rtti, bool replicated, const TtlString* name);
using FnSetSerializable    = void  (__fastcall*)(void* iGsObj, bool serializable);
using FnSetMeshName        = void  (__fastcall*)(void* iModel, const TtlString* meshName);
using FnGetElementsNumber  = int   (__fastcall*)(const void* iModel);
using FnFromUpForwardPos   = void  (__fastcall*)(void* iCtrl, const Vec3* up, const Vec3* fwd, const Vec3* pos);
using FnInitObject         = void  (__fastcall*)(void* iGsObj, void* parentGs);
using FnActivateOnModule   = void  (__fastcall*)(void* iGsObj);
using FnEnableRendering    = void  (__fastcall*)(void* iModel, bool enable);
using FnEnableShadows      = void  (__fastcall*)(void* iModel, bool enable);
using FnEnableCollElem     = bool  (__fastcall*)(void* iModel, int elemIdx, bool enable);
using FnEnableTraceColl    = bool  (__fastcall*)(void* iModel, int elemIdx, bool enable);
using FnEnableElemPhysics  = bool  (__fastcall*)(void* iModel, int elemIdx, bool enable, bool reset);
using FnIsDestroyed        = bool  (__fastcall*)(const void* iGsObj);
using FnGetWorldPosition   = Vec3* (__fastcall*)(const void* iCtrl, Vec3* outPos);
using FnPhysicsBind        = void* (__fastcall*)(void* iCtrl);
using FnStopPhysics        = void  (__fastcall*)(void* iPhysCfg);
using FnGetPhysics         = void* (__fastcall*)(const void* iPhysCfg);

using FnGiveItem           = void* (__fastcall*)(void* iPlayerCheat, const TtlString* itemName, int32_t count);
using FnGameMalloc         = void* (__cdecl*)(size_t);
using FnGameFree           = void  (__cdecl*)(void*);

struct ShrineApi {
    uintptr_t          engineBase         = 0;
    size_t             engineImageSize    = 0;
    uintptr_t          gameBase           = 0;
    bool               ready              = false;

    const void*        modelRtti          = nullptr;
    FnGameMalloc       gameMalloc         = nullptr;
    FnGameFree         gameFree           = nullptr;
    FnGiveItem         giveItem           = nullptr;

    FnGetLevel         getLevel           = nullptr;
    FnGetLevelName     getLevelName       = nullptr;
    FnIsLoading        isLoading          = nullptr;
    FnCreateObject     createObject       = nullptr;
    FnSetSerializable   setSerializable   = nullptr;
    FnSetMeshName       setMeshName       = nullptr;
    FnGetElementsNumber getElementsNumber = nullptr;
    FnFromUpForwardPos  fromUpForwardPos  = nullptr;
    FnInitObject       initObject         = nullptr;
    FnActivateOnModule activateOnModule   = nullptr;
    FnEnableRendering  enableRendering    = nullptr;
    FnEnableShadows    enableShadows      = nullptr;
    FnEnableCollElem    enableCollElem    = nullptr;
    FnEnableTraceColl   enableTraceColl   = nullptr;
    FnEnableElemPhysics enableElemPhysics = nullptr;
    FnIsDestroyed       isDestroyed       = nullptr;
    FnGetWorldPosition  getWorldPosition  = nullptr;
    FnPhysicsBind       physicsBind       = nullptr;
    FnStopPhysics       stopPhysics       = nullptr;
    FnGetPhysics        getPhysics        = nullptr;
};

struct ShrineState {
    void*     spawnedLevel       = nullptr;
    void*     chairGs            = nullptr;
    void*     swordGs            = nullptr;
    double    levelReadySinceSec = 0.0;
    double    spawnedAtSec       = 0.0;
    bool      spawnAttempted     = false;
    bool      postSpawnLogged    = false;
    bool      ownsYamato         = false;
    bool      swordVisible       = false;
    double    lastInvCheckSec    = 0.0;
    double    lastIniCheckSec    = 0.0;
    FILETIME  lastIniWriteTime{};
    bool      hasIniWriteTime    = false;
    bool      prevInteractDown   = false;
    double    lastPickupSec      = 0.0;
};

ShrineApi   g_api;
ShrineState g_st;

// =========================================================================
// Safe memory / math helpers
// =========================================================================
inline bool IsValidPtr(const void* p) {
    uintptr_t v = reinterpret_cast<uintptr_t>(p);
    return v >= 0x10000ull && v < 0x00007FFFFFFFFFFFull;
}

inline bool IsReadablePtr(const void* p, size_t bytes = sizeof(void*)) {
    if (!IsValidPtr(p)) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(p, &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT) return false;
    DWORD prot = mbi.Protect & 0xFFu;
    if (prot == PAGE_NOACCESS || (mbi.Protect & PAGE_GUARD)) return false;
    uintptr_t endReq = reinterpret_cast<uintptr_t>(p) + bytes;
    uintptr_t endReg = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return endReq <= endReg;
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

inline bool IsInEngineImage(const void* p) {
    const uintptr_t a = reinterpret_cast<uintptr_t>(p);
    return g_api.engineBase != 0 && g_api.engineImageSize != 0 &&
           a >= g_api.engineBase && (a - g_api.engineBase) < g_api.engineImageSize;
}

inline Vec3 VAdd(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 VSub(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 VMul(const Vec3& a, float s)       { return {a.x * s, a.y * s, a.z * s}; }
inline float VDot(const Vec3& a, const Vec3& b){ return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 VCross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y,
            a.z * b.x - a.x * b.z,
            a.x * b.y - a.y * b.x};
}
inline float VLen(const Vec3& a) { return std::sqrt(VDot(a, a)); }
inline Vec3 VNorm(const Vec3& a, const Vec3& fallback) {
    float l = VLen(a);
    return (l > 1e-5f) ? VMul(a, 1.0f / l) : fallback;
}

struct ScopedGameTtlString {
    TtlString str{nullptr, 0, 0};

    explicit ScopedGameTtlString(const char* s) {
        if (!s || !g_api.gameMalloc) return;
        size_t len = std::strlen(s);
        char* buf = static_cast<char*>(g_api.gameMalloc(len + 1));
        if (!buf) return;
        std::memcpy(buf, s, len + 1);
        str.ptr = buf;
        str.len = static_cast<uint32_t>(len);
        str.cap = static_cast<uint32_t>(len + 1);
    }

    ~ScopedGameTtlString() {
        if (str.ptr && g_api.gameFree) {
            g_api.gameFree(str.ptr);
        }
        str = {nullptr, 0, 0};
    }

    bool Valid() const { return str.ptr != nullptr; }
};

void FreeTtlVec(TtlPtrVec& v) {
    if (v.data && g_api.gameFree) {
        g_api.gameFree(v.data);
    }
    v = {};
}

bool EqualsIgnoreCase(const char* a, const char* b) {
    if (!a || !b) return false;
    return _stricmp(a, b) == 0;
}

// =========================================================================
// Inventory ownership check for DMC5_Yamato
// =========================================================================
const TtlString* ReadItemDescName(void* desc) {
    if (!IsReadablePtr(desc, 0x10)) return nullptr;
    void** vtbl = *reinterpret_cast<void***>(desc);
    if (!IsReadablePtr(vtbl, 0x1A0)) return nullptr;
    void* fnPtr = vtbl[0x198 / 8];
    if (!IsValidPtr(fnPtr)) return nullptr;
    if (g_api.gameBase && reinterpret_cast<uintptr_t>(fnPtr) == (g_api.gameBase + kRvaCtxGetName)) {
        void* inner = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(desc) + 0x8);
        if (!IsValidPtr(inner)) return nullptr;
    }
    using FnGetName = const TtlString* (__fastcall*)(void*);
    const TtlString* s = reinterpret_cast<FnGetName>(fnPtr)(desc);
    if (!IsValidPtr(s) || !IsValidPtr(s->ptr) || s->len == 0 || s->len > 256) return nullptr;
    return s;
}

bool PlayerHasYamatoInInventory(void* player, bool holdingYamato) {
    if (holdingYamato) return true;
    if (!IsReadablePtr(player, 0x940)) return false;

    void* inv = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(player) + 0x938);
    if (!IsReadablePtr(inv, 0x90)) return false;
    void** vtbl = *reinterpret_cast<void***>(inv);
    if (!IsReadablePtr(vtbl, 0x80)) return false;

    using FnGetAllItems = TtlPtrVec* (__fastcall*)(void*, TtlPtrVec*, int);
    auto fnGetAll = reinterpret_cast<FnGetAllItems>(vtbl[0x78 / 8]);
    if (!IsValidPtr(reinterpret_cast<void*>(fnGetAll))) return false;

    bool found = false;
    TtlPtrVec vec{};
    fnGetAll(inv, &vec, 10 /*all 10 subcontainers*/);
    if (IsValidPtr(vec.data) && vec.count > 0 && vec.count < 8192) {
        for (uint32_t i = 0; i < vec.count; ++i) {
            void* item = vec.data[i];
            if (!IsReadablePtr(item, 0x68)) continue;
            void* desc = reinterpret_cast<uint8_t*>(item) + 0x58;
            const TtlString* nm = ReadItemDescName(desc);
            if (nm && nm->len == 11 && std::strncmp(nm->ptr, "DMC5_Yamato", 11) == 0) {
                found = true;
                break;
            }
        }
    }
    FreeTtlVec(vec);
    return found;
}

// =========================================================================
// Chair & Leaning Sheathed Yamato Transform Math
// Matches engine IControlObject::FromUpForwardPos(up, fwd, pos):
//   axisY = normalize(up)
//   axisX = normalize(axisY x fwd)   // chair-local +X = LEFT side of chair
//   axisZ = normalize(axisX x axisY) // chair-local +Z = front (facing direction)
// =========================================================================
struct ShrinePose {
    Vec3 chairPos;
    Vec3 chairUp;
    Vec3 chairFwd;

    Vec3 swordPos;
    Vec3 swordUp;
    Vec3 swordFwd;
    Vec3 promptPos;
};

ShrinePose ComputeShrinePose() {
    ShrinePose p{};
    float yawRad = g_cfg.shrineChairYawDeg * (kPi / 180.0f);
    p.chairPos = {g_cfg.shrineChairX, g_cfg.shrineChairY, g_cfg.shrineChairZ};
    p.chairUp  = {0.0f, 1.0f, 0.0f};
    p.chairFwd = VNorm({std::sin(yawRad), 0.0f, std::cos(yawRad)}, {0.0f, 0.0f, 1.0f});

    // Chair basis in world space
    Vec3 chairLeft = VNorm(VCross(p.chairUp, p.chairFwd), {1.0f, 0.0f, 0.0f}); // +X_local
    Vec3 chairBackToFront = p.chairFwd;                                         // +Z_local

    auto chairLocalDirToWorld = [&](const Vec3& v) -> Vec3 {
        return VAdd(VAdd(VMul(chairLeft, v.x), VMul(p.chairUp, v.y)), VMul(chairBackToFront, v.z));
    };

    // Sheathed Yamato origin (Kojiri tip) resting on ground to the LEFT (+X) of the chair
    Vec3 swordOffLocal{g_cfg.shrineSwordOffX, g_cfg.shrineSwordOffY, g_cfg.shrineSwordOffZ};
    p.swordPos = VAdd(p.chairPos, chairLocalDirToWorld(swordOffLocal));

    // Leaning axis along scabbard (Kojiri -> Hilt = +Y_local of dmc5_yamato_sheathed.msh)
    Vec3 tiltLocal = VNorm({g_cfg.shrineSwordTiltX, g_cfg.shrineSwordTiltY, g_cfg.shrineSwordTiltZ},
                           {-0.19f, 0.96f, -0.20f});
    p.swordUp = VNorm(chairLocalDirToWorld(tiltLocal), {0.0f, 1.0f, 0.0f});

    // Spin around scabbard axis so curve & sageo face naturally outward/forward
    float spinRad = g_cfg.shrineSwordSpinDeg * (kPi / 180.0f);
    Vec3 fwdLocal{std::sin(spinRad), 0.0f, std::cos(spinRad)};
    Vec3 refFwd = VNorm(chairLocalDirToWorld(fwdLocal), p.chairFwd);
    // Guard against degeneracy if refFwd nearly parallel to swordUp
    if (std::fabs(VDot(refFwd, p.swordUp)) > 0.98f) {
        refFwd = chairLeft;
    }
    p.swordFwd = refFwd;

    // Prompt anchor at ~72cm up the scabbard (near Tsuba / armrest height)
    p.promptPos = VAdd(p.swordPos, VMul(p.swordUp, 0.72f));
    return p;
}

// =========================================================================
// Native ModelObject Spawn & Update Helpers
// Multiple inheritance layout verified in gamedll_x64_rwdi.dll:
//   base + 0x00 = IModelObject*
//   base + 0x18 = IControlObject*
//   base + 0x28 = IGSObject*  (returned by CreateObject)
// =========================================================================
inline void* GsToModel(void* gsObj) { return reinterpret_cast<uint8_t*>(gsObj) - 0x28; }
inline void* GsToCtrl(void* gsObj)  { return reinterpret_cast<uint8_t*>(gsObj) - 0x10; }

void ReadModelDiag(void* gsObj, int& outElems, void*& outMeshHier, uint32_t& outFlags40) {
    outElems    = -1;
    outMeshHier = nullptr;
    outFlags40  = 0;
    if (!IsValidPtr(gsObj)) return;

    void* iModel = GsToModel(gsObj);
    if (!IsReadablePtr(iModel, 0x10)) return;
    if (g_api.getElementsNumber) {
        outElems = g_api.getElementsNumber(iModel);
    }

    void* cModel = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(iModel) + 0x08);
    if (!IsReadablePtr(cModel, 0x48)) return;
    void* const* cVtbl = *reinterpret_cast<void* const* const*>(cModel);
    if (!IsInEngineImage(cVtbl)) return;

    outFlags40 = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(cModel) + 0x40);
    const void* hierSlot = reinterpret_cast<const uint8_t*>(cModel) + 0x388;
    if (IsReadablePtr(hierSlot, sizeof(void*))) {
        outMeshHier = *reinterpret_cast<void* const*>(hierSlot);
    }
}

// Stops any whole-object ODE rigid-body simulation safely:
//   IControlObject::PhysicsBind(iCtrl) returns IPhysicsBind* (CPhysicsBind at cCtrl+0x248, NOT IPhysicsConfig*!).
//   CPhysicsBind::vtbl[+0xD0] (engine+0x334260) returns the true IPhysicsConfig* (cCtrl->m_pPhysicsConfig at +0x258).
//   On stripped static shrine props (no m_CollTree1), physCfg is nullptr and we return false with zero dereferences.
bool StopDynamicPhysicsOnCtrl(void* iCtrl, void** outPhysCfg = nullptr, void** outRemPhys = nullptr) {
    if (outPhysCfg) *outPhysCfg = nullptr;
    if (outRemPhys) *outRemPhys = nullptr;
    if (!IsReadablePtr(iCtrl, 0x10) || !g_api.physicsBind || !g_api.stopPhysics) return false;

    void* physBind = g_api.physicsBind(iCtrl);
    if (!IsReadablePtr(physBind, 0x10)) return false;

    void* const* vtblBind = *reinterpret_cast<void* const* const*>(physBind);
    if (!IsInEngineImage(vtblBind) || !IsReadablePtr(vtblBind, 0xD8)) return false;
    void* fnGetCfgRaw = vtblBind[0xD0 / sizeof(void*)];
    if (!IsInEngineImage(fnGetCfgRaw)) return false;

    using FnBindGetPhysicsCfg = void* (__fastcall*)(void*);
    void* physCfg = reinterpret_cast<FnBindGetPhysicsCfg>(fnGetCfgRaw)(physBind);
    if (outPhysCfg) *outPhysCfg = physCfg;
    if (physCfg == nullptr) return false;

    if (!IsReadablePtr(physCfg, 0x38)) return false;
    void* const* vtblCfg = *reinterpret_cast<void* const* const*>(physCfg);
    if (!IsInEngineImage(vtblCfg)) return false;

    void* innerPhys = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(physCfg) + 0x28);
    if (innerPhys != nullptr && !IsReadablePtr(innerPhys, 0x10)) return false;

    bool stopped = false;
    if (!g_api.getPhysics || g_api.getPhysics(physCfg) != nullptr) {
        g_api.stopPhysics(physCfg);
        stopped = true;
    }
    if (outRemPhys && g_api.getPhysics) {
        void* postInner = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(physCfg) + 0x28);
        if (postInner == nullptr || IsReadablePtr(postInner, 0x10)) {
            *outRemPhys = g_api.getPhysics(physCfg);
        }
    }
    return stopped;
}

void* SpawnStaticModelObject(void* level,
                             const char* meshName,
                             const Vec3& pos,
                             const Vec3& up,
                             const Vec3& fwd,
                             bool visible,
                             bool enableCollision) {
    if (!g_api.ready || !IsValidPtr(level) || !meshName) return nullptr;

    void* levelGs = reinterpret_cast<uint8_t*>(level) + 0x10;
    void* gsObj = g_api.createObject(levelGs, g_api.modelRtti, false, nullptr);
    if (!IsValidPtr(gsObj)) {
        LogMsg("[Shrine] CreateObject(ModelObject) failed for '%s'", meshName);
        return nullptr;
    }

    void* iModel = GsToModel(gsObj);
    void* iCtrl  = GsToCtrl(gsObj);

    // CRITICAL: mark non-serializable so the runtime shrine props NEVER write into .sav!
    g_api.setSerializable(gsObj, false);

    ScopedGameTtlString ttlMesh(meshName);
    if (!ttlMesh.Valid()) {
        LogMsg("[Shrine] GameMalloc failed for mesh name '%s'", meshName);
        return nullptr;
    }
    g_api.setMeshName(iModel, &ttlMesh.str);
    g_api.fromUpForwardPos(iCtrl, &up, &fwd, &pos);

    g_api.initObject(gsObj, levelGs);
    g_api.activateOnModule(gsObj);

    // Disable per-element dynamic physics & stop any whole-object ODE IPhysicsConfig if present,
    // then re-lock exact world transform so OnPhysicsSynchroMesh can NEVER drag the chair down!
    if (g_api.enableElemPhysics) {
        g_api.enableElemPhysics(iModel, 0, false, false);
    }
    StopDynamicPhysicsOnCtrl(iCtrl);
    g_api.fromUpForwardPos(iCtrl, &up, &fwd, &pos);

    if (g_api.enableCollElem) {
        g_api.enableCollElem(iModel, 0, enableCollision);
    }
    if (g_api.enableTraceColl) {
        g_api.enableTraceColl(iModel, 0, enableCollision);
    }
    if (visible) {
        g_api.enableRendering(iModel, false);
        g_api.enableRendering(iModel, true);
    } else {
        g_api.enableRendering(iModel, false);
    }
    g_api.enableShadows(iModel, visible);

    return gsObj;
}

bool IsGsObjectAlive(void* gsObj) {
    if (!IsValidPtr(gsObj)) return false;
    void* iModel = GsToModel(gsObj);
    if (!IsReadablePtr(iModel, 0x38)) return false;
    void* engGs = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(gsObj) + 0x08);
    if (!IsReadablePtr(engGs, 0x20)) return false;
    if (g_api.isDestroyed && g_api.isDestroyed(gsObj)) return false;
    return true;
}

void ApplyPoseToSpawned(const ShrinePose& pose) {
    if (IsValidPtr(g_st.chairGs)) {
        g_api.fromUpForwardPos(GsToCtrl(g_st.chairGs), &pose.chairUp, &pose.chairFwd, &pose.chairPos);
    }
    if (IsValidPtr(g_st.swordGs)) {
        g_api.fromUpForwardPos(GsToCtrl(g_st.swordGs), &pose.swordUp, &pose.swordFwd, &pose.swordPos);
    }
}

void SetSwordVisible(bool vis) {
    if (!IsValidPtr(g_st.swordGs)) return;
    void* iModel = GsToModel(g_st.swordGs);
    g_api.enableRendering(iModel, vis);
    g_api.enableShadows(iModel, vis);
    g_st.swordVisible = vis;
}

void ResetLevelState(void* newLevel) {
    // Level-parented ModelObjects are destroyed by the engine on level unload; just clear handles.
    g_st.spawnedLevel       = newLevel;
    g_st.chairGs            = nullptr;
    g_st.swordGs            = nullptr;
    g_st.levelReadySinceSec = 0.0;
    g_st.spawnedAtSec       = 0.0;
    g_st.spawnAttempted     = false;
    g_st.postSpawnLogged    = false;
    g_st.swordVisible       = false;
    g_st.lastInvCheckSec    = 0.0;
}

void PollIniHotReload(double nowSec) {
    if (!g_iniPath[0] || (nowSec - g_st.lastIniCheckSec) < 1.0) return;
    g_st.lastIniCheckSec = nowSec;

    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExA(g_iniPath, GetFileExInfoStandard, &fad)) return;
    if (!g_st.hasIniWriteTime) {
        g_st.lastIniWriteTime = fad.ftLastWriteTime;
        g_st.hasIniWriteTime  = true;
        return;
    }
    if (CompareFileTime(&fad.ftLastWriteTime, &g_st.lastIniWriteTime) != 0) {
        g_st.lastIniWriteTime = fad.ftLastWriteTime;
        ReloadShrineConfig();
        ShrinePose pose = ComputeShrinePose();
        ApplyPoseToSpawned(pose);
        LogMsg("[Shrine] Hot-reloaded [Shrine] from INI: chair=(%.3f,%.3f,%.3f) yaw=%.2f swordOff=(%.3f,%.3f,%.3f) tilt=(%.3f,%.3f,%.3f) spin=%.1f",
               g_cfg.shrineChairX, g_cfg.shrineChairY, g_cfg.shrineChairZ, g_cfg.shrineChairYawDeg,
               g_cfg.shrineSwordOffX, g_cfg.shrineSwordOffY, g_cfg.shrineSwordOffZ,
               g_cfg.shrineSwordTiltX, g_cfg.shrineSwordTiltY, g_cfg.shrineSwordTiltZ,
               g_cfg.shrineSwordSpinDeg);
    }
}

} // namespace

void Init(uintptr_t engineBase, uintptr_t gameBase) {
    g_api = {};
    g_st  = {};
    g_api.engineBase      = engineBase;
    g_api.engineImageSize = ReadModuleSizeOfImage(engineBase);
    if (g_api.engineImageSize == 0) {
        g_api.engineImageSize = 0x01800000ULL;
    }
    g_api.gameBase        = gameBase;
    if (!engineBase || !gameBase) return;

    HMODULE hEng = reinterpret_cast<HMODULE>(engineBase);
    auto bindEng = [hEng](const char* sym) -> void* {
        return reinterpret_cast<void*>(GetProcAddress(hEng, sym));
    };
    g_api.getLevel         = reinterpret_cast<FnGetLevel>(bindEng("?GetLevel@IGSObject@@QEBAPEAVILevel@@XZ"));
    g_api.getLevelName     = reinterpret_cast<FnGetLevelName>(bindEng("?GetLevelName@ILevel@@QEAAPEBDXZ"));
    g_api.isLoading        = reinterpret_cast<FnIsLoading>(bindEng("?IsLoading@ILevel@@QEBA_NXZ"));
    g_api.createObject     = reinterpret_cast<FnCreateObject>(bindEng("?CreateObject@IGSObject@@QEAAPEAV1@AEBVCRTTI@@_NPEBV?$string_base@D@ttl@@@Z"));
    g_api.setSerializable   = reinterpret_cast<FnSetSerializable>(bindEng("?SetSerializable@IGSObject@@UEAAX_N@Z"));
    g_api.setMeshName       = reinterpret_cast<FnSetMeshName>(bindEng("?SetMeshName@IModelObject@@QEAAXAEBV?$string_base@D@ttl@@@Z"));
    g_api.getElementsNumber = reinterpret_cast<FnGetElementsNumber>(bindEng("?GetElementsNumber@IModelObject@@QEBAHXZ"));
    g_api.fromUpForwardPos  = reinterpret_cast<FnFromUpForwardPos>(bindEng("?FromUpForwardPos@IControlObject@@QEAAXAEBVvec3@@00@Z"));
    g_api.initObject       = reinterpret_cast<FnInitObject>(bindEng("?InitObject@IGSObject@@QEAAXPEAV1@@Z"));
    g_api.activateOnModule = reinterpret_cast<FnActivateOnModule>(bindEng("?ActivateOnModule@IGSObject@@QEAAXXZ"));
    g_api.enableRendering  = reinterpret_cast<FnEnableRendering>(bindEng("?EnableRendering@IModelObject@@QEAAX_N@Z"));
    g_api.enableShadows    = reinterpret_cast<FnEnableShadows>(bindEng("?EnableRenderingShadows@IModelObject@@QEAAX_N@Z"));
    g_api.enableCollElem    = reinterpret_cast<FnEnableCollElem>(bindEng("?EnableCollisionsElement@IModelObject@@QEAA_NH_N@Z"));
    g_api.enableTraceColl   = reinterpret_cast<FnEnableTraceColl>(bindEng("?EnableElementTraceColl@IModelObject@@QEAA_NH_N@Z"));
    g_api.enableElemPhysics = reinterpret_cast<FnEnableElemPhysics>(bindEng("?EnableElementPhysics@IModelObject@@QEAA_NH_N0@Z"));
    g_api.isDestroyed       = reinterpret_cast<FnIsDestroyed>(bindEng("?IsDestroyed@IGSObject@@QEBA_NXZ"));
    g_api.getWorldPosition  = reinterpret_cast<FnGetWorldPosition>(bindEng("?GetWorldPosition@IControlObject@@QEBA?AVvec3@@XZ"));
    g_api.physicsBind       = reinterpret_cast<FnPhysicsBind>(bindEng("?PhysicsBind@IControlObject@@QEAAPEAVIPhysicsBind@@XZ"));
    g_api.stopPhysics       = reinterpret_cast<FnStopPhysics>(bindEng("?StopPhysics@IPhysicsConfig@@QEAAXXZ"));
    g_api.getPhysics        = reinterpret_cast<FnGetPhysics>(bindEng("?GetPhysics@IPhysicsConfig@@QEBAPEAVIPhysics@@XZ"));

    g_api.modelRtti  = reinterpret_cast<const void*>(gameBase + kRvaModelObjectRtti);
    g_api.gameMalloc = *reinterpret_cast<FnGameMalloc*>(gameBase + kRvaGameIatMalloc);
    g_api.gameFree   = *reinterpret_cast<FnGameFree*>(gameBase + kRvaGameIatFree);

    // Verify IPlayerCheat::GiveItem prologue bytes before binding
    static const uint8_t kSigGiveItem[24] = {
        0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,
        0x83,0xEC,0x30,0x48,0x8B,0x41,0x38,0x48,0x8D,0x59,0x38,0x45
    };
    const uint8_t* giveAddr = reinterpret_cast<const uint8_t*>(gameBase + kRvaGiveItem);
    if (IsReadablePtr(giveAddr, sizeof(kSigGiveItem)) &&
        std::memcmp(giveAddr, kSigGiveItem, sizeof(kSigGiveItem)) == 0) {
        g_api.giveItem = reinterpret_cast<FnGiveItem>(gameBase + kRvaGiveItem);
    }

    g_api.ready = (g_api.getLevel && g_api.getLevelName && g_api.isLoading &&
                   g_api.createObject && g_api.setSerializable && g_api.setMeshName &&
                   g_api.fromUpForwardPos && g_api.initObject && g_api.activateOnModule &&
                   g_api.enableRendering && g_api.enableShadows &&
                   g_api.modelRtti && g_api.gameMalloc && g_api.gameFree);

    LogMsg("[Shrine] Init: ready=%d giveItem=%d enabled=%d map='%s' chair=(%.3f,%.3f,%.3f) yaw=%.2f",
           g_api.ready ? 1 : 0, g_api.giveItem ? 1 : 0,
           g_cfg.shrineEnabled ? 1 : 0, g_cfg.shrineMap,
           g_cfg.shrineChairX, g_cfg.shrineChairY, g_cfg.shrineChairZ, g_cfg.shrineChairYawDeg);
}

void Tick(void* player,
          bool holdingYamato,
          bool hasCamera,
          const Vec3& camPos,
          const Vec3& camFwd,
          bool menuBlocked,
          bool fgOk,
          double nowSec,
          bool& outPromptActive,
          Vec3& outPromptWorldPos,
          void (*onPickupSfx)()) {
    outPromptActive = false;
    outPromptWorldPos = {0.0f, 0.0f, 0.0f};

    bool keyDown = (fgOk && g_cfg.shrineInteractKeyVK > 0)
        ? ((GetAsyncKeyState(g_cfg.shrineInteractKeyVK) & 0x8000) != 0)
        : false;
    bool keyJustPressed = keyDown && !g_st.prevInteractDown;
    g_st.prevInteractDown = keyDown;

    if (!g_api.ready || !g_cfg.shrineEnabled) return;

    if (!IsReadablePtr(player, 0x940)) {
        if (g_st.spawnedLevel != nullptr) {
            ResetLevelState(nullptr);
        }
        return;
    }

    void* level = g_api.getLevel(reinterpret_cast<uint8_t*>(player) + 0x28);
    if (level != g_st.spawnedLevel) {
        ResetLevelState(level);
    }
    if (!IsValidPtr(level) || g_api.isLoading(level)) {
        g_st.levelReadySinceSec = 0.0;
        return;
    }

    const char* lvlName = g_api.getLevelName(level);
    if (!IsValidPtr(lvlName) || !EqualsIgnoreCase(lvlName, g_cfg.shrineMap)) {
        return;
    }

    if (menuBlocked) return;

    if (g_st.levelReadySinceSec <= 0.0) {
        g_st.levelReadySinceSec = nowSec;
        return;
    }

    // Spawn chair + sheathed Yamato once the level is settled and active world camera is ready.
    if (!g_st.spawnAttempted) {
        if ((nowSec - g_st.levelReadySinceSec) < 0.6) return;
        if (!hasCamera || g_state.inCutsceneOrFreeze) return;
        g_st.spawnAttempted  = true;
        g_st.spawnedAtSec    = nowSec;
        g_st.postSpawnLogged = false;

        g_st.ownsYamato      = PlayerHasYamatoInInventory(player, holdingYamato);
        g_st.lastInvCheckSec = nowSec;

        ShrinePose pose = ComputeShrinePose();
        g_st.chairGs = SpawnStaticModelObject(
            level, "dmc5_plastic_chair.msh",
            pose.chairPos, pose.chairUp, pose.chairFwd,
            /*visible=*/true, /*enableCollision=*/true);

        bool showSword = !g_st.ownsYamato;
        g_st.swordGs = SpawnStaticModelObject(
            level, "dmc5_yamato_sheathed.msh",
            pose.swordPos, pose.swordUp, pose.swordFwd,
            /*visible=*/showSword, /*enableCollision=*/false);
        g_st.swordVisible = (g_st.swordGs != nullptr) && showSword;

        void* chairPhysCfg = nullptr;
        void* remPhys      = nullptr;
        bool  stoppedPhys  = IsValidPtr(g_st.chairGs)
            ? StopDynamicPhysicsOnCtrl(GsToCtrl(g_st.chairGs), &chairPhysCfg, &remPhys)
            : false;
        int      chairElems = -1, swordElems = -1;
        void*    chairHier  = nullptr;
        void*    swordHier  = nullptr;
        uint32_t chairFl40  = 0, swordFl40 = 0;
        ReadModelDiag(g_st.chairGs, chairElems, chairHier, chairFl40);
        ReadModelDiag(g_st.swordGs, swordElems, swordHier, swordFl40);

        LogMsg("[Shrine] Spawned on '%s': chair=%p sword=%p physCfg=%p stopped=%d chairPhys=%p elemPhysApi=%d ownsYamato=%d swordVis=%d cam=(%.1f,%.1f,%.1f) chairPos=(%.3f,%.3f,%.3f) swordPos=(%.3f,%.3f,%.3f) chairDiag=(elems=%d hier=%p fl=0x%x) swordDiag=(elems=%d hier=%p fl=0x%x)",
               lvlName, g_st.chairGs, g_st.swordGs,
               chairPhysCfg, stoppedPhys ? 1 : 0, remPhys,
               g_api.enableElemPhysics ? 1 : 0,
               g_st.ownsYamato ? 1 : 0, g_st.swordVisible ? 1 : 0,
               camPos.x, camPos.y, camPos.z,
               pose.chairPos.x, pose.chairPos.y, pose.chairPos.z,
               pose.swordPos.x, pose.swordPos.y, pose.swordPos.z,
               chairElems, chairHier, static_cast<unsigned int>(chairFl40),
               swordElems, swordHier, static_cast<unsigned int>(swordFl40));
        return;
    }

    // Hot-reload [Shrine] from dmc5_yamato.ini for live pose adjustment
    PollIniHotReload(nowSec);

    // Refresh ownership & verify immovable chair integrity periodically (~0.8s)
    if ((nowSec - g_st.lastInvCheckSec) >= 0.8) {
        g_st.lastInvCheckSec = nowSec;
        ShrinePose pose = ComputeShrinePose();
        if (!IsGsObjectAlive(g_st.chairGs)) {
            if (hasCamera && !g_state.inCutsceneOrFreeze) {
                float pdx = camPos.x - pose.chairPos.x;
                float pdz = camPos.z - pose.chairPos.z;
                float pdy = std::fabs(camPos.y - pose.chairPos.y);
                if ((pdx * pdx + pdz * pdz) <= (32.0f * 32.0f) && pdy <= 7.5f) {
                    g_st.chairGs = SpawnStaticModelObject(
                        level, "dmc5_plastic_chair.msh",
                        pose.chairPos, pose.chairUp, pose.chairFwd,
                        /*visible=*/true, /*enableCollision=*/true);
                    LogMsg("[Shrine] Respawned missing chairGs -> %p", g_st.chairGs);
                }
            }
        } else {
            void* chairModel   = GsToModel(g_st.chairGs);
            void* chairCtrl    = GsToCtrl(g_st.chairGs);
            void* chairPhysCfg = nullptr;
            void* remPhys      = nullptr;
            bool  stoppedPhys  = StopDynamicPhysicsOnCtrl(chairCtrl, &chairPhysCfg, &remPhys);
            g_api.enableRendering(chairModel, true);
            g_api.enableShadows(chairModel, true);
            Vec3 curPos = pose.chairPos;
            float drift = 0.0f;
            if (g_api.getWorldPosition) {
                g_api.getWorldPosition(chairCtrl, &curPos);
                drift = VLen(VSub(curPos, pose.chairPos));
                if (drift > 0.02f) {
                    g_api.fromUpForwardPos(chairCtrl, &pose.chairUp, &pose.chairFwd, &pose.chairPos);
                    LogMsg("[Shrine] Re-pinned drifted chairGs (drift=%.3fm from (%.2f,%.2f,%.2f))",
                           drift, curPos.x, curPos.y, curPos.z);
                }
            }
            if (!g_st.postSpawnLogged && (nowSec - g_st.spawnedAtSec) >= 1.0) {
                g_st.postSpawnLogged = true;
                int      chairElems = -1, swordElems = -1;
                void*    chairHier  = nullptr;
                void*    swordHier  = nullptr;
                uint32_t chairFl40  = 0, swordFl40 = 0;
                ReadModelDiag(g_st.chairGs, chairElems, chairHier, chairFl40);
                if (IsGsObjectAlive(g_st.swordGs)) {
                    ReadModelDiag(g_st.swordGs, swordElems, swordHier, swordFl40);
                }
                LogMsg("[Shrine] PostSpawnCheck @+1.0s: chairAlive=1 chairPos=(%.3f,%.3f,%.3f) drift=%.4fm physCfg=%p stopped=%d phys=%p swordAlive=%d chairDiag=(elems=%d hier=%p fl=0x%x) swordDiag=(elems=%d hier=%p fl=0x%x)",
                       curPos.x, curPos.y, curPos.z, drift, chairPhysCfg, stoppedPhys ? 1 : 0, remPhys,
                       IsGsObjectAlive(g_st.swordGs) ? 1 : 0,
                       chairElems, chairHier, static_cast<unsigned int>(chairFl40),
                       swordElems, swordHier, static_cast<unsigned int>(swordFl40));
            }
        }
        bool nowOwns = PlayerHasYamatoInInventory(player, holdingYamato);
        if (!IsGsObjectAlive(g_st.swordGs)) {
            bool showSword = !nowOwns;
            g_st.swordGs = SpawnStaticModelObject(
                level, "dmc5_yamato_sheathed.msh",
                pose.swordPos, pose.swordUp, pose.swordFwd,
                /*visible=*/showSword, /*enableCollision=*/false);
            g_st.swordVisible = (g_st.swordGs != nullptr) && showSword;
        } else if (nowOwns != g_st.ownsYamato) {
            SetSwordVisible(!nowOwns);
            LogMsg("[Shrine] Ownership changed -> ownsYamato=%d swordVis=%d",
                   nowOwns ? 1 : 0, g_st.swordVisible ? 1 : 0);
        }
        g_st.ownsYamato = nowOwns;
    }

    // Interact prompt & [F] pickup when player does not own Yamato
    if (g_st.ownsYamato || !IsValidPtr(g_st.swordGs) || !g_st.swordVisible || !hasCamera) {
        return;
    }

    ShrinePose pose = ComputeShrinePose();
    Vec3 toPrompt = VSub(pose.promptPos, camPos);
    float dist = VLen(toPrompt);
    float dx = camPos.x - pose.chairPos.x;
    float dz = camPos.z - pose.chairPos.z;
    float horizDist = std::sqrt(dx * dx + dz * dz);
    float dy = std::fabs((camPos.y - 1.5f) - pose.chairPos.y);

    if (horizDist <= g_cfg.shrineInteractRadius && dy <= 2.6f && dist <= (g_cfg.shrineInteractRadius + 1.2f)) {
        Vec3 dirToPrompt = VNorm(toPrompt, camFwd);
        float lookDot = VDot(dirToPrompt, VNorm(camFwd, {0.0f, 0.0f, 1.0f}));
        if (lookDot >= 0.72f) {
            outPromptActive   = true;
            outPromptWorldPos = pose.promptPos;

            if (keyJustPressed && g_api.giveItem && (nowSec - g_st.lastPickupSec) >= 1.0) {
                g_st.lastPickupSec = nowSec;
                ScopedGameTtlString ttlYamato("DMC5_Yamato");
                if (ttlYamato.Valid()) {
                    void* iPlayerCheat = reinterpret_cast<uint8_t*>(player) + 0x8F8;
                    void* given = g_api.giveItem(iPlayerCheat, &ttlYamato.str, 1);
                    if (IsValidPtr(given)) {
                        g_st.ownsYamato = true;
                        SetSwordVisible(false);
                        outPromptActive = false;
                        if (onPickupSfx) onPickupSfx();
                        SetStatusToast(UiText(u8"已获得阎魔刀", "YAMATO OBTAINED"), 3200);
                        LogMsg("[Shrine] Pickup SUCCESS: GiveItem('DMC5_Yamato', 1) -> item=%p", given);
                    } else {
                        SetStatusToast(UiText(u8"拾取阎魔刀失败，请检查模组和背包空位", "YAMATO PICKUP FAILED - CHECK MODS AND FREE SLOTS"), 2600);
                        LogMsg("[Shrine] Pickup FAILED: GiveItem('DMC5_Yamato', 1) returned no valid item; check inventory definitions, mount order and capacity");
                    }
                }
            }
        }
    }
}

void Shutdown() {
    g_st  = {};
    g_api = {};
}

} // namespace YamatoShrine
