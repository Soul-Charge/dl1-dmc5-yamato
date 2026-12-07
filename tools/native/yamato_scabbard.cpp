#include "yamato_scabbard.h"
#include "config.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace YamatoScabbard {
namespace {

// Verified Dying Light 1 (Steam 1.55 x64) gamedll_x64_rwdi.dll RVAs
constexpr uintptr_t kRvaModelObjectRtti = 0x01CC50C0; // CRTTI global for "ModelObject"
constexpr uintptr_t kRvaGameIatMalloc   = 0x0137A3D8; // gamedll CRT malloc
constexpr uintptr_t kRvaGameIatFree     = 0x0137A3D0; // gamedll CRT free

// Verified engine_x64_rwdi.dll exported signatures & x64 calling conventions
using FnGetLevel           = void*        (__fastcall*)(void* iGsObj);
using FnIsLoading          = bool         (__fastcall*)(void* iLevel);
using FnIsDestroyed        = bool         (__fastcall*)(const void* iGsObj);
using FnIsDestroying       = bool         (__fastcall*)(const void* iGsObj);
using FnCreateObject       = void*        (__fastcall*)(void* parentGs, const void* rtti, bool replicated, const TtlString* name);
using FnSetSerializable    = void         (__fastcall*)(void* iGsObj, bool serializable);
using FnInitObject         = void         (__fastcall*)(void* iGsObj, void* parentGs);
using FnActivateOnModule   = void         (__fastcall*)(void* iGsObj);

using FnSetMeshName        = void         (__fastcall*)(void* iModel, const TtlString* meshName);
using FnGetElementsNumber  = int          (__fastcall*)(const void* iModel);
using FnEnableRendering    = void         (__fastcall*)(void* iModel, bool enable);
using FnEnableShadows      = void         (__fastcall*)(void* iModel, bool enable);
using FnEnableCollElem     = bool         (__fastcall*)(void* iModel, int elemIdx, bool enable);
using FnEnableTraceColl    = bool         (__fastcall*)(void* iModel, int elemIdx, bool enable);
using FnEnableElemPhysics  = bool         (__fastcall*)(void* iModel, int elemIdx, bool enable, bool reset);
using FnGetMeshColor       = const float* (__fastcall*)(const void* iModel, uint32_t idx);
using FnSetMeshColor       = void         (__fastcall*)(void* iModel, uint32_t idx, const float* vec4Ptr);

using FnAttachChild        = void         (__fastcall*)(void* parentCtrl, void* childCtrl, bool keepWorld);
using FnDetachFromParent   = void         (__fastcall*)(void* iCtrl, bool keepWorld);
using FnGetParent          = void*        (__fastcall*)(const void* iCtrl);
using FnGetFlags           = uint32_t     (__fastcall*)(const void* iCtrl);
using FnSetFlag            = void         (__fastcall*)(void* iCtrl, uint32_t flags);
using FnClearFlag          = void         (__fastcall*)(void* iCtrl, uint32_t flags);
using FnSetLocalXform      = void         (__fastcall*)(void* iCtrl, const float* mtx34Ptr);
using FnSetLocalPosition   = void         (__fastcall*)(void* iCtrl, const Vec3* pos);
using FnSetLocalScale      = void         (__fastcall*)(void* iCtrl, const Vec3* scale);

using FnGameMalloc         = void*        (__cdecl*)(size_t);
using FnGameFree           = void         (__cdecl*)(void*);

struct ScabbardApi {
    uintptr_t          engineBase        = 0;
    uintptr_t          gameBase          = 0;
    bool               ready             = false;

    const void*        modelRtti         = nullptr;
    FnGameMalloc       gameMalloc        = nullptr;
    FnGameFree         gameFree          = nullptr;

    FnGetLevel          getLevel          = nullptr;
    FnIsLoading         isLoading         = nullptr;
    FnIsDestroyed       isDestroyed       = nullptr;
    FnIsDestroying      isDestroying      = nullptr;
    FnCreateObject      createObject      = nullptr;
    FnSetSerializable   setSerializable   = nullptr;
    FnInitObject        initObject        = nullptr;
    FnActivateOnModule  activateOnModule  = nullptr;

    FnSetMeshName       setMeshName       = nullptr;
    FnGetElementsNumber getElementsNumber = nullptr;
    FnEnableRendering   enableRendering   = nullptr;
    FnEnableShadows     enableShadows     = nullptr;
    FnEnableCollElem    enableCollElem    = nullptr;
    FnEnableTraceColl   enableTraceColl   = nullptr;
    FnEnableElemPhysics enableElemPhysics = nullptr;
    FnGetMeshColor      getMeshColor      = nullptr;
    FnSetMeshColor      setMeshColor      = nullptr;

    FnAttachChild       attachChild       = nullptr;
    FnDetachFromParent  detachFromParent  = nullptr;
    FnGetParent         getParent         = nullptr;
    FnGetFlags          getFlags          = nullptr;
    FnSetFlag           setFlag           = nullptr;
    FnClearFlag         clearFlag         = nullptr;
    FnSetLocalXform     setLocalXform     = nullptr;
    FnSetLocalPosition  setLocalPosition  = nullptr;
    FnSetLocalScale     setLocalScale     = nullptr;
};

struct ScabbardState {
    void*    spawnedLevel       = nullptr;
    void*    scabbardGs         = nullptr;
    void*    attachedWpnModel   = nullptr;
    bool     renderingEnabled   = false;
    bool     spawnFailedOnLevel = false;
    double   levelReadySinceSec = 0.0;

    bool     hasIdentityXform   = false;
    float    lastSlideOutMeters = -999.0f;
    uint32_t lastFlags          = 0;
    bool     hasSyncedColor     = false;
    float    lastMeshColor[4]   = {1.0f, 1.0f, 1.0f, 1.0f};
};

ScabbardApi   g_api;
ScabbardState g_st;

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

// Multiple inheritance layout verified in gamedll_x64_rwdi.dll:
//   base + 0x00 = IModelObject*
//   base + 0x18 = IControlObject*
//   base + 0x28 = IGSObject* (returned by CreateObject)
inline void* GsToModel(void* gsObj)   { return reinterpret_cast<uint8_t*>(gsObj) - 0x28; }
inline void* GsToCtrl(void* gsObj)    { return reinterpret_cast<uint8_t*>(gsObj) - 0x10; }
inline void* ModelToCtrl(void* model) { return reinterpret_cast<uint8_t*>(model) + 0x18; }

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

void ResetLevelHandles(void* newLevel) {
    g_st.spawnedLevel       = newLevel;
    g_st.scabbardGs         = nullptr;
    g_st.attachedWpnModel   = nullptr;
    g_st.renderingEnabled   = false;
    g_st.spawnFailedOnLevel = false;
    g_st.levelReadySinceSec = 0.0;
    g_st.hasIdentityXform   = false;
    g_st.lastSlideOutMeters = -999.0f;
    g_st.lastFlags          = 0;
    g_st.hasSyncedColor     = false;
}

bool IsScabbardAlive() {
    if (!IsValidPtr(g_st.scabbardGs)) return false;
    void* iModel = GsToModel(g_st.scabbardGs);
    if (!IsReadablePtr(iModel, 0x38)) return false;
    void* engGs = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(g_st.scabbardGs) + 0x08);
    if (!IsReadablePtr(engGs, 0x20)) return false;
    if (g_api.isDestroyed && g_api.isDestroyed(g_st.scabbardGs)) return false;
    if (g_api.isDestroying && g_api.isDestroying(g_st.scabbardGs)) return false;
    return true;
}

void HideAndDetachIfAlive() {
    if (!IsScabbardAlive()) {
        if (g_st.scabbardGs != nullptr) {
            g_st.scabbardGs       = nullptr;
            g_st.attachedWpnModel = nullptr;
            g_st.renderingEnabled = false;
        }
        return;
    }

    void* scModel = GsToModel(g_st.scabbardGs);
    void* scCtrl  = GsToCtrl(g_st.scabbardGs);
    if (g_st.renderingEnabled) {
        g_api.enableRendering(scModel, false);
        g_api.enableShadows(scModel, false);
        g_st.renderingEnabled = false;
    }
    if (g_st.attachedWpnModel != nullptr && g_api.detachFromParent) {
        void* curParent = g_api.getParent ? g_api.getParent(scCtrl) : nullptr;
        if (IsReadablePtr(curParent, 0x20)) {
            g_api.detachFromParent(scCtrl, false);
        }
        g_st.attachedWpnModel   = nullptr;
        g_st.hasIdentityXform   = false;
        g_st.lastSlideOutMeters = -999.0f;
    }
}

bool SpawnScabbardForLevel(void* level) {
    if (!g_api.ready || !IsValidPtr(level)) return false;

    void* levelGs = reinterpret_cast<uint8_t*>(level) + 0x10;
    void* gsObj = g_api.createObject(levelGs, g_api.modelRtti, false, nullptr);
    if (!IsValidPtr(gsObj)) {
        LogMsg("[Scabbard1P] CreateObject(ModelObject) failed");
        return false;
    }

    void* scModel = GsToModel(gsObj);
    // CRITICAL: mark non-serializable so runtime 1P scabbard NEVER touches .sav!
    g_api.setSerializable(gsObj, false);

    ScopedGameTtlString ttlMesh("dmc5_yamato_scabbard.msh");
    if (!ttlMesh.Valid()) {
        LogMsg("[Scabbard1P] GameMalloc failed for mesh name");
        return false;
    }
    g_api.setMeshName(scModel, &ttlMesh.str);

    g_api.initObject(gsObj, levelGs);
    g_api.activateOnModule(gsObj);

    // Start hidden and shadow-free with zero physics/raycast collision across all elements
    g_api.enableRendering(scModel, false);
    g_api.enableShadows(scModel, false);
    int numElems = g_api.getElementsNumber ? g_api.getElementsNumber(scModel) : 1;
    if (numElems <= 0 || numElems > 64) numElems = 1;
    for (int i = 0; i < numElems; ++i) {
        if (g_api.enableElemPhysics) g_api.enableElemPhysics(scModel, i, false, false);
        if (g_api.enableCollElem)    g_api.enableCollElem(scModel, i, false);
        if (g_api.enableTraceColl)   g_api.enableTraceColl(scModel, i, false);
    }

    g_st.scabbardGs         = gsObj;
    g_st.attachedWpnModel   = nullptr;
    g_st.renderingEnabled   = false;
    g_st.hasIdentityXform   = false;
    g_st.lastSlideOutMeters = -999.0f;
    g_st.lastFlags          = 0;
    g_st.hasSyncedColor     = false;
    LogMsg("[Scabbard1P] Spawned native non-serializable ModelObject=%p (gs=%p elems=%d)",
           scModel, gsObj, numElems);
    return true;
}

bool FloatArrayNearEqual(const float* a, const float* b, int n, float eps = 1e-4f) {
    for (int i = 0; i < n; ++i) {
        if (!std::isfinite(a[i]) || !std::isfinite(b[i]) || std::fabs(a[i] - b[i]) > eps) {
            return false;
        }
    }
    return true;
}

void ApplyCoaxialLocalTransform(void* scCtrl, float slideOutMeters, bool forceResetBasis) {
    float clampedSlide = std::isfinite(slideOutMeters)
        ? std::max(-0.05f, std::min(0.45f, slideOutMeters))
        : 0.0f;

    // In both dmc5_yamato_hq.msh and dmc5_yamato_scabbard.msh, node[0] * body == Identity,
    // and +Y is the exact coaxial sword/scabbard axis (Tsuba +0.15m -> Kojiri tip +1.16m).
    // When parented directly to wpnCtrl via AttachChild(..., keepWorld=false), LocalScale=(1,1,1)
    // and LocalXform = translation(0, +clampedSlide, 0) locks the scabbard 1:1 onto the blade!
    if (forceResetBasis || !g_st.hasIdentityXform) {
        const float identMtx34[12] = {
            1.0f, 0.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f, clampedSlide,
            0.0f, 0.0f, 1.0f, 0.0f,
        };
        if (g_api.setLocalXform) {
            g_api.setLocalXform(scCtrl, identMtx34);
        }
        if (g_api.setLocalScale) {
            const Vec3 unitScale{1.0f, 1.0f, 1.0f};
            g_api.setLocalScale(scCtrl, &unitScale);
        }
        g_st.hasIdentityXform   = true;
        g_st.lastSlideOutMeters = clampedSlide;
        return;
    }

    if (std::fabs(clampedSlide - g_st.lastSlideOutMeters) > 1e-4f) {
        if (g_api.setLocalPosition) {
            const Vec3 localPos{0.0f, clampedSlide, 0.0f};
            g_api.setLocalPosition(scCtrl, &localPos);
        } else if (g_api.setLocalXform) {
            const float slideMtx34[12] = {
                1.0f, 0.0f, 0.0f, 0.0f,
                0.0f, 1.0f, 0.0f, clampedSlide,
                0.0f, 0.0f, 1.0f, 0.0f,
            };
            g_api.setLocalXform(scCtrl, slideMtx34);
        }
        g_st.lastSlideOutMeters = clampedSlide;
    }
}

void SyncRenderFlagsAndColorFromWeapon(void* scModel, void* scCtrl, void* wpnModel, bool forceApply) {
    if (!IsReadablePtr(wpnModel, 0x30)) return;
    void* wpnCtrl = ModelToCtrl(wpnModel);

    // 1. Copy 1P FPP COFlags bitmask (0x80 FPP pass | 0x58000 | 0x100000, clearing world shadow/cull bits)
    if (g_api.getFlags && g_api.setFlag && g_api.clearFlag) {
        constexpr uint32_t kSafeFlagMask = ~(1u << 29);
        uint32_t wpnFlags = g_api.getFlags(wpnCtrl) & kSafeFlagMask;
        if (forceApply || wpnFlags != g_st.lastFlags) {
            uint32_t curFlags = g_api.getFlags(scCtrl) & kSafeFlagMask;
            uint32_t toClear  = curFlags & (~wpnFlags);
            uint32_t toSet    = wpnFlags & (~curFlags);
            if (toClear != 0) g_api.clearFlag(scCtrl, toClear);
            if (toSet != 0)   g_api.setFlag(scCtrl, toSet);
            g_st.lastFlags = wpnFlags;
        }
    }

    // 2. Copy MeshColor[0] so indoor/night/tint modulation matches main-hand Yamato 1:1
    if (g_api.getMeshColor && g_api.setMeshColor) {
        const float* wc = g_api.getMeshColor(wpnModel, 0);
        if (IsReadablePtr(wc, sizeof(float) * 4)) {
            if (forceApply || !g_st.hasSyncedColor || !FloatArrayNearEqual(wc, g_st.lastMeshColor, 4, 1e-3f)) {
                g_api.setMeshColor(scModel, 0, wc);
                std::memcpy(g_st.lastMeshColor, wc, sizeof(float) * 4);
                g_st.hasSyncedColor = true;
            }
        }
    }
}

} // namespace

void Init(uintptr_t engineBase, uintptr_t gameBase) {
    g_api = {};
    g_st  = {};
    g_api.engineBase = engineBase;
    g_api.gameBase   = gameBase;
    if (!engineBase || !gameBase) return;

    HMODULE hEng = reinterpret_cast<HMODULE>(engineBase);
    auto bindEng = [hEng](const char* sym) -> void* {
        return reinterpret_cast<void*>(GetProcAddress(hEng, sym));
    };
    g_api.getLevel          = reinterpret_cast<FnGetLevel>(bindEng("?GetLevel@IGSObject@@QEBAPEAVILevel@@XZ"));
    g_api.isLoading         = reinterpret_cast<FnIsLoading>(bindEng("?IsLoading@ILevel@@QEBA_NXZ"));
    g_api.isDestroyed       = reinterpret_cast<FnIsDestroyed>(bindEng("?IsDestroyed@IGSObject@@QEBA_NXZ"));
    g_api.isDestroying      = reinterpret_cast<FnIsDestroying>(bindEng("?IsDestroying@IGSObject@@QEBA_NXZ"));
    g_api.createObject      = reinterpret_cast<FnCreateObject>(bindEng("?CreateObject@IGSObject@@QEAAPEAV1@AEBVCRTTI@@_NPEBV?$string_base@D@ttl@@@Z"));
    g_api.setSerializable   = reinterpret_cast<FnSetSerializable>(bindEng("?SetSerializable@IGSObject@@UEAAX_N@Z"));
    g_api.initObject        = reinterpret_cast<FnInitObject>(bindEng("?InitObject@IGSObject@@QEAAXPEAV1@@Z"));
    g_api.activateOnModule  = reinterpret_cast<FnActivateOnModule>(bindEng("?ActivateOnModule@IGSObject@@QEAAXXZ"));

    g_api.setMeshName       = reinterpret_cast<FnSetMeshName>(bindEng("?SetMeshName@IModelObject@@QEAAXAEBV?$string_base@D@ttl@@@Z"));
    g_api.getElementsNumber = reinterpret_cast<FnGetElementsNumber>(bindEng("?GetElementsNumber@IModelObject@@QEBAHXZ"));
    g_api.enableRendering   = reinterpret_cast<FnEnableRendering>(bindEng("?EnableRendering@IModelObject@@QEAAX_N@Z"));
    g_api.enableShadows     = reinterpret_cast<FnEnableShadows>(bindEng("?EnableRenderingShadows@IModelObject@@QEAAX_N@Z"));
    g_api.enableCollElem    = reinterpret_cast<FnEnableCollElem>(bindEng("?EnableCollisionsElement@IModelObject@@QEAA_NH_N@Z"));
    g_api.enableTraceColl   = reinterpret_cast<FnEnableTraceColl>(bindEng("?EnableElementTraceColl@IModelObject@@QEAA_NH_N@Z"));
    g_api.enableElemPhysics = reinterpret_cast<FnEnableElemPhysics>(bindEng("?EnableElementPhysics@IModelObject@@QEAA_NH_N0@Z"));
    g_api.getMeshColor      = reinterpret_cast<FnGetMeshColor>(bindEng("?GetMeshColor@IModelObject@@QEBAAEBVvec4@@I@Z"));
    g_api.setMeshColor      = reinterpret_cast<FnSetMeshColor>(bindEng("?SetMeshColor@IModelObject@@QEAAXIAEBVvec4@@@Z"));

    g_api.attachChild       = reinterpret_cast<FnAttachChild>(bindEng("?AttachChild@IControlObject@@QEAAXPEAV1@_N@Z"));
    g_api.detachFromParent  = reinterpret_cast<FnDetachFromParent>(bindEng("?DetachFromParent@IControlObject@@QEAAX_N@Z"));
    g_api.getParent         = reinterpret_cast<FnGetParent>(bindEng("?GetParent@IControlObject@@QEBAPEAV1@XZ"));
    g_api.getFlags          = reinterpret_cast<FnGetFlags>(bindEng("?GetFlags@IControlObject@@QEBA?AW4TYPE@COFlags@@XZ"));
    g_api.setFlag           = reinterpret_cast<FnSetFlag>(bindEng("?SetFlag@IControlObject@@QEAAXW4TYPE@COFlags@@@Z"));
    g_api.clearFlag         = reinterpret_cast<FnClearFlag>(bindEng("?ClearFlag@IControlObject@@QEAAXW4TYPE@COFlags@@@Z"));
    g_api.setLocalXform     = reinterpret_cast<FnSetLocalXform>(bindEng("?SetLocalXform@IControlObject@@QEAAXAEBVmtx34@@@Z"));
    g_api.setLocalPosition  = reinterpret_cast<FnSetLocalPosition>(bindEng("?SetLocalPosition@IControlObject@@QEAAXAEBVvec3@@@Z"));
    g_api.setLocalScale     = reinterpret_cast<FnSetLocalScale>(bindEng("?SetLocalScale@IControlObject@@QEAAXAEBVvec3@@@Z"));

    g_api.modelRtti  = reinterpret_cast<const void*>(gameBase + kRvaModelObjectRtti);
    g_api.gameMalloc = *reinterpret_cast<FnGameMalloc*>(gameBase + kRvaGameIatMalloc);
    g_api.gameFree   = *reinterpret_cast<FnGameFree*>(gameBase + kRvaGameIatFree);

    g_api.ready = (g_api.getLevel && g_api.isLoading && g_api.createObject &&
                   g_api.setSerializable && g_api.initObject && g_api.activateOnModule &&
                   g_api.setMeshName && g_api.enableRendering && g_api.enableShadows &&
                   g_api.attachChild && g_api.detachFromParent &&
                   g_api.getFlags && g_api.setFlag && g_api.clearFlag &&
                   g_api.setLocalXform && g_api.modelRtti && g_api.gameMalloc && g_api.gameFree);

    LogMsg("[Scabbard1P] Init (same-origin wpnModel lock): ready=%d localPos=%d localScale=%d meshColor=%d",
           g_api.ready ? 1 : 0,
           g_api.setLocalPosition ? 1 : 0,
           g_api.setLocalScale ? 1 : 0,
           (g_api.getMeshColor && g_api.setMeshColor) ? 1 : 0);
}

void Tick(void* player,
          void* wpnModel,
          bool shouldRender1P,
          float slideOutMeters,
          bool hideForFullSwing,
          double nowSec) {
    if (!g_api.ready) return;

    if (!IsReadablePtr(player, 0x60)) {
        if (g_st.spawnedLevel != nullptr) {
            ResetLevelHandles(nullptr);
        }
        return;
    }

    void* level = g_api.getLevel(reinterpret_cast<uint8_t*>(player) + 0x28);
    if (level != g_st.spawnedLevel) {
        ResetLevelHandles(level);
    }
    if (!IsValidPtr(level) || g_api.isLoading(level)) {
        g_st.levelReadySinceSec = 0.0;
        return;
    }

    if (!shouldRender1P || !IsReadablePtr(wpnModel, 0x30)) {
        HideAndDetachIfAlive();
        return;
    }

    if (g_st.levelReadySinceSec <= 0.0) {
        g_st.levelReadySinceSec = nowSec;
    }
    if ((nowSec - g_st.levelReadySinceSec) < 0.12) {
        return;
    }

    if (!IsScabbardAlive()) {
        g_st.scabbardGs       = nullptr;
        g_st.attachedWpnModel = nullptr;
        if (g_st.spawnFailedOnLevel) return;
        if (!SpawnScabbardForLevel(level)) {
            g_st.spawnFailedOnLevel = true;
            return;
        }
    }

    void* scModel = GsToModel(g_st.scabbardGs);
    void* scCtrl  = GsToCtrl(g_st.scabbardGs);
    void* wpnCtrl = ModelToCtrl(wpnModel);

    bool needAttach = (g_st.attachedWpnModel != wpnModel);
    if (!needAttach && g_api.getParent && g_api.getParent(scCtrl) != wpnCtrl) {
        needAttach = true;
    }

    if (needAttach) {
        if (g_st.attachedWpnModel != nullptr && g_api.detachFromParent) {
            void* curParent = g_api.getParent ? g_api.getParent(scCtrl) : nullptr;
            if (IsReadablePtr(curParent, 0x20)) {
                g_api.detachFromParent(scCtrl, false);
            }
        }
        ApplyCoaxialLocalTransform(scCtrl, slideOutMeters, true);
        g_api.attachChild(wpnCtrl, scCtrl, false);
        ApplyCoaxialLocalTransform(scCtrl, slideOutMeters, true);
        SyncRenderFlagsAndColorFromWeapon(scModel, scCtrl, wpnModel, true);

        g_st.attachedWpnModel = wpnModel;
        LogMsg("[Scabbard1P] Locked onto 1P wpnModel=%p (ctrl=%p) wpnFlags=0x%08X",
               wpnModel, wpnCtrl, g_st.lastFlags);
    } else {
        ApplyCoaxialLocalTransform(scCtrl, slideOutMeters, false);
        SyncRenderFlagsAndColorFromWeapon(scModel, scCtrl, wpnModel, false);
    }

    const bool wantVisible = !hideForFullSwing;
    if (wantVisible != g_st.renderingEnabled) {
        g_api.enableRendering(scModel, wantVisible);
        g_api.enableShadows(scModel, false);
        g_st.renderingEnabled = wantVisible;
    }
}

void ForceHideAndReset() {
    HideAndDetachIfAlive();
}

void Shutdown() {
    HideAndDetachIfAlive();
    g_st  = {};
    g_api = {};
}

} // namespace YamatoScabbard
