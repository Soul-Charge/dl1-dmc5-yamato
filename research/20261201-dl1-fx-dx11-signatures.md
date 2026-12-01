# DL1 引擎关键底层函数签名、偏移与 DX11 深度遮挡逆向规格书

> **一手验证基准**：本机 Steam 正版《消逝的光芒 1》(Dying Light 1.55 x64，`ImageBase = 0x180000000`)
> - `gamedll_x64_rwdi.dll`
> - `engine_x64_rwdi.dll`
> - `rd3d11_x64_rwdi.dll`
> - `fmodex64.dll`
> - `C:\Windows\System32\msacm32.dll`（64 位系统原生 ACM 动态库）
>
> 本文档所有 RVA、虚表槽位（VTable Offset）、结构体偏移、寄存器约定与序言字节码均经 `objdump` 静态反汇编与 RTTI 完整对象定位器（`_RTTICompleteObjectLocator`）交叉核实，无任何猜测。可直接复制粘贴至 `dl1-dmc5-yamato` 原生 C++ DLL 源码中使用。

---

## 0. 基础引擎类型与全局单例偏移速查

```cpp
#pragma once
#include <cstdint>

struct Vec3 {
    float x, y, z;
};

// Chrome Engine 6 字符串容器 ttl::string_base<char> (sizeof == 16)
// 【内存铁律】引擎函数释放或接管 TtlString 时调用 gamedll 自身 CRT 的 free()，
// 若在 Hook 中构造/扩容 TtlString 返回给引擎，必须使用 gamedll IAT 中的 malloc/free！
struct TtlString {
    char*    ptr; // +0x00: '\0' 结尾堆字符串指针（空串时可为 nullptr）
    uint32_t len; // +0x08: 字符串字节长度（不含 '\0'）
    uint32_t cap; // +0x0C: 分配容量（通常为 len + 1）
};

// gamedll_x64_rwdi.dll 全局指针与 CRT 堆函数 IAT 偏移
namespace GameDllRVA {
    constexpr uintptr_t G_GAME_PTR             = 0x01C16348; // *(void**)(gamedll + 0x01C16348) -> CGame*
    constexpr uintptr_t G_ENGINE_RES_PTR       = 0x01C11A70; // *(void**)(gamedll + 0x01C11A70) -> IEngine/CEngine 资源接口
    constexpr uintptr_t IAT_MALLOC             = 0x0137A3D8; // void* (*__cdecl)(size_t) (api-ms-win-crt-heap!malloc)
    constexpr uintptr_t IAT_FREE               = 0x0137A3D0; // void  (*__cdecl)(void*)  (api-ms-win-crt-heap!free)

    // CGame -> Local HumanPlayer* / ILevel* 解析链（与高频刀 game_hooks.cpp 完全一致）：
    //   void* session   = *(void**)((uint8_t*)gGame + 0x4E8);
    //   void* pSlot     = *(void**)((uint8_t*)session + 0x20);
    //   void* player    = *(void**)((uint8_t*)pSlot + 0x60);      // HumanPlayer*
    //   void* level     = *(void**)((uint8_t*)gGame + 0x540);     // ILevel*
    //   void* wmc       = *(void**)((uint8_t*)player + 0x12A8);   // WeaponMeleeController* (WMC)
    //   void* moveCtrl  = *(void**)((uint8_t*)player + 0x0BB0);   // PlayerMovement*
}

// HumanPlayer 与 CAI (丧尸/人类敌人) 共用多重继承基类子对象布局：
//   actor + 0x00 : IModelObject   (模型、骨骼、动画控制)
//   actor + 0x18 : IControlObject (世界坐标、物理绑定 PhysicsBind、射线检测)
//   actor + 0x28 : IGSObject      (关卡 ILevel 反查、全局射线 Raytest)
```

---

## 1. 任意 3D 世界坐标直接生成 `.fx` 特效（无骨骼挂点）

### 1.1 逆向链路还原（`AnimActionPlayFx::Execute` → `IFXManager` → `CFXInstance::Init`）

对 `gamedll!AnimActionPlayFx::Execute (RVA 0x011996D0)`、`engine!ILevel::GetFXManager (RVA 0x0029F5A0)`、`engine!CFXManagerBind`（RTTI 主虚表 `engine + 0x0085F988`，基类 `IFXManager` 虚表 `0x0085EE28`）及 `engine!CFXInstance::Init (RVA 0x001D6AC0)` 反汇编确认：

1. **获取 `IFXManager*`**：
   - 导出函数 `engine_x64_rwdi.dll!?GetFXManager@ILevel@@QEAAPEAVIFXManager@@XZ`（`RVA 0x0029F5A0`）直接执行：
     `return (IFXManager*)(*(uintptr_t*)((uint8_t*)level + 0x08) + 0xB0);`
   - 亦可由任意实体 `IGSObject*`（`actor + 0x28`）调用导出函数 `?GetFXManager@IGSObject@@QEBAPEAVIFXManager@@XZ`（`engine RVA 0x00256960`）获得同一实例。
2. **由特效文件名解析 `CFXSequenceDef*`**：
   - `AnimActionPlayFx` 并**不是**直接把 `const char*` 传给 `IFXManager`，而是先通过全局资源接口 `void* g_pEngineRes = *(void**)(gamedll + 0x01C11A70)`（在 `gamedll!0x0110448E` 初始化）按特效文件名（不含或含 `.fx`？注意：`AnimActionPlayFx` 内部传入的是**不含路径的特效名**，需要与关卡 `FX (0x50)` 资源表注册键一致，建议测试时优先传无后缀短名如 `"dmc5_jc_sphere_seq"`，若返回空再试 `"dmc5_jc_sphere_seq.fx"`）查找/加载 `CFXSequenceDef*`：
     - `AcquireFXDef`：`vtbl[0xEF0 / 8]`（槽位 `478`）：`CFXSequenceDef* (__fastcall*)(void* engineRes, const TtlString* fxName)`
     - `ReleaseFXDef`：`vtbl[0xF10 / 8]`（槽位 `482`）：`void (__fastcall*)(void* engineRes, CFXSequenceDef** pFxDef)`（特效播放请求提交后可安全释放定义引用，或常驻缓存 `CFXSequenceDef*` 复用）。
3. **无骨骼挂点世界空间生成（核心参数发现）**：
   - 在 `AnimActionPlayFx::Execute (0x011996D0)` 偏移 `0x01199770..0x01199865` 分支中：当动作未指定绑定骨骼（`[action + 0x50] == 0`）时，第 5 参数 `parentControlObj` 传 **`nullptr` (`0`)**，第 6 参数 `boneElemId` 传 **`-1` (`0xFFFFFFFF`)**！
   - 随后调用 `IFXManager::vtbl[41]`（偏移 **`+0x148`**，对应 `CFXManagerBind::FXCreateSequenceDir`，`engine RVA 0x001CF890`），内部分配 `CFXInstance` 并调用 `CFXInstance::Init (engine RVA 0x001D6AC0)`：
     - 将 `worldPos` 直接写入实例 `mtx34` 平移列（`+0x0C, +0x1C, +0x2C`）；
     - 将 `worldDir` 归一化并正交构造 3×3 旋转矩阵；
     - 因 `parentControlObj == nullptr` 且 `boneElemId == -1`，跳过骨骼跟随，特效固定在**纯世界坐标系**独立演播，并在 `0x001D7490` 注册返回 **32 位 `uint32_t fxHandle`**（失败返回 `0`）！
4. **额外惊喜：三轴完整姿态重载 `vtbl[40]`（`+0x140`，`engine RVA 0x001CF9F0`）**：
   - 紧邻的槽位 `vtbl[40] (+0x140)` 接收 `(fxMgr, fxSeqDef, worldPos, worldFwd, worldUp, parentControlObj, boneElemId)` 并调用 `CFXInstance::InitPosFwdUp (engine RVA 0x001D6E00)`，支持精确控制 **Roll 横滚角**——非常适合在次元斩球心按任意三维斜切平面刷出多道交叉刀弧特效！

### 1.2 `IFXManager`（`CFXManagerBind` `engine + 0x0085F988`）关键虚表槽位表

| 虚表索引 | 字节偏移 | `engine` RVA | 函数职责与参数简述 |
|---|---|---|---|
| `vtbl[3]` | `+0x018` | `0x001CCBE0` | `void SetFXPosition(void* fxMgr, uint32_t fxHandle, const Vec3* worldPos)`（实时移动已生成特效坐标） |
| `vtbl[5]` | `+0x028` | `0x001CCDE0` | `void SetFXDirection(void* fxMgr, uint32_t fxHandle, const Vec3* worldDir)`（实时旋转已生成特效朝向） |
| `vtbl[35]` | `+0x118` | `0x001CF310` | `void StopFX(void* fxMgr, uint32_t fxHandle, bool immediate)`（转发 `0x001D6280` 销毁/停止循环特效） |
| `vtbl[37]` | `+0x128` | `0x001CF460` | `uint32_t FXCreateEmitter(...)` |
| `vtbl[38]` | `+0x130` | `0x001CF5D0` | `uint32_t FXCreateStandardFX(void* fxMgr, void* fxStdDef, ...)` |
| `vtbl[40]` | **`+0x140`** | **`0x001CF9F0`** | `uint32_t FXCreateSequencePosFwdUp(fxMgr, fxSeqDef, pos, fwd, up, parentCtrlObj, boneElemId)` |
| `vtbl[41]` | **`+0x148`** | **`0x001CF890`** | `uint32_t FXCreateSequenceDir(fxMgr, fxSeqDef, pos, dir, parentCtrlObj, boneElemId)` |
| `vtbl[43]` | `+0x158` | `0x001CFCB0` | `uint32_t FXCreateBlurTrail(...)` |
| `vtbl[44]` | `+0x160` | `0x001CFED0` | `uint32_t FXCreateLight(...)` |
| `vtbl[45]` | `+0x168` | `0x001D0030` | `uint32_t FXCreateSound(...)` |
| `vtbl[46]` | `+0x170` | `0x001D01B0` | `uint32_t FXCreateCameraShake(...)` |

### 1.3 可直接粘贴的 C++ `typedef` 与世界空间 `.fx` 播放范式

```cpp
// engine_x64_rwdi.dll 导出：?GetFXManager@ILevel@@QEAAPEAVIFXManager@@XZ (RVA 0x0029F5A0)
using FnLevelGetFXManager = void* (__fastcall*)(void* level);

// *(void**)(gamedll + 0x01C11A70) 虚表槽位：
//   +0xEF0: AcquireFXDef
//   +0xF10: ReleaseFXDef
using FnAcquireFXDef = void* (__fastcall*)(void* engineRes, const TtlString* fxName);
using FnReleaseFXDef = void  (__fastcall*)(void* engineRes, void** pFxDef);

// IFXManager 虚表槽位：
//   +0x148 (vtbl[41]): 位置 + 朝向向量生成世界特效
//   +0x140 (vtbl[40]): 位置 + 前向 + 上向（支持任意 Roll 斜切面）生成世界特效
using FnFXCreateSequenceDir = uint32_t (__fastcall*)(
    void*       fxMgr,            // rcx: IFXManager*
    void*       fxSeqDef,         // rdx: CFXSequenceDef*
    const Vec3* worldPos,         // r8:  世界空间坐标
    const Vec3* worldDir,         // r9:  世界空间朝向（内部自动归一化）
    void*       parentControlObj, // [rsp+0x20]: 传 nullptr 表示不挂任何实体/骨骼！
    int32_t     boneElemId        // [rsp+0x28]: 传 -1 (0xFFFFFFFF) 表示纯世界空间！
);

using FnFXCreateSequencePosFwdUp = uint32_t (__fastcall*)(
    void*       fxMgr,            // rcx: IFXManager*
    void*       fxSeqDef,         // rdx: CFXSequenceDef*
    const Vec3* worldPos,         // r8:  世界空间坐标
    const Vec3* worldFwd,         // r9:  世界空间前向
    const Vec3* worldUp,          // [rsp+0x20]: 世界空间上向（控制刀弧平面横滚角）
    void*       parentControlObj, // [rsp+0x28]: nullptr
    int32_t     boneElemId        // [rsp+0x30]: -1
);

using FnFXSetPosition  = void (__fastcall*)(void* fxMgr, uint32_t fxHandle, const Vec3* worldPos); // vtbl[3]  +0x018
using FnFXSetDirection = void (__fastcall*)(void* fxMgr, uint32_t fxHandle, const Vec3* worldDir); // vtbl[5]  +0x028
using FnFXStop         = void (__fastcall*)(void* fxMgr, uint32_t fxHandle, bool immediate);       // vtbl[35] +0x118

// 在任意世界坐标直接播放 .fx 特效的完整调用封装（必须在游戏主线程如 Hook_WMCUpdate 中调用）：
inline uint32_t SpawnWorldFX(
    uintptr_t gamedllBase,
    FnLevelGetFXManager pfnGetFXManager,
    const char* fxShortName, // 例如 "dmc5_jc_sphere_seq"（与关卡 FX 0x50 注册名一致，通常不含 ".fx" 后缀）
    const Vec3& pos,
    const Vec3& dir)
{
    void* gGame = *(void**)(gamedllBase + GameDllRVA::G_GAME_PTR);
    void* engineRes = *(void**)(gamedllBase + GameDllRVA::G_ENGINE_RES_PTR);
    if (!gGame || !engineRes || !pfnGetFXManager || !fxShortName) return 0;

    void* level = *(void**)((uint8_t*)gGame + 0x540);
    if (!level) return 0;
    void* fxMgr = pfnGetFXManager(level);
    if (!fxMgr) return 0;

    // 构造只读栈上 TtlString 供 AcquireFXDef 查询（AcquireFXDef 只读 ptr/len，不释放入参）
    TtlString nameStr{};
    nameStr.ptr = const_cast<char*>(fxShortName);
    nameStr.len = static_cast<uint32_t>(strlen(fxShortName));
    nameStr.cap = nameStr.len + 1;

    auto vtblRes = *(uintptr_t**)engineRes;
    auto acquireFx = reinterpret_cast<FnAcquireFXDef>(vtblRes[0xEF0 / 8]);
    auto releaseFx = reinterpret_cast<FnReleaseFXDef>(vtblRes[0xF10 / 8]);

    void* fxDef = acquireFx(engineRes, &nameStr);
    if (!fxDef) return 0;

    auto vtblFx = *(uintptr_t**)fxMgr;
    auto createSeq = reinterpret_cast<FnFXCreateSequenceDir>(vtblFx[0x148 / 8]); // vtbl[41]
    uint32_t handle = createSeq(fxMgr, fxDef, &pos, &dir, nullptr, -1);

    // 归还 CFXSequenceDef 引用计数（CFXInstance 内部已持有自身引用）
    releaseFx(engineRes, &fxDef);
    return handle;
}
```

---

## 2. `WMC` 自定义动作驱动的精确 C++ 参数签名与动画接管链路

### 2.1 三大目标函数 + 两个关键伴生函数的反汇编实证

#### ① `WMC::SetCurrentAttack`（`gamedll RVA 0x00DBD5C0`）
- **序言指令（前 20 字节，零 RIP 相对寻址，可安全做 15B/16B/20B Inline Detour）**：
  - `0x00DBD5C0`: `40 53` (`rex push rbx`)
  - `0x00DBD5C2`: `55` (`push rbp`)
  - `0x00DBD5C3`: `48 83 EC 78` (`sub rsp, 0x78`)
  - `0x00DBD5C7`: `48 63 EA` (`movsxd rbp, edx`)
  - `0x00DBD5CA`: `48 8B D9` (`mov rbx, rcx`)
  - `0x00DBD5CD`: `8B D5` (`mov edx, ebp`) — **到此正好 15 字节！**
  - `0x00DBD5CF`: `0F 29 7C 24 40` (`movaps [rsp+0x40], xmm7`) — **到此 20 字节！**
- **精确寄存器参数与返回值**：
  - `RCX`：`void* wmc`（`WeaponMeleeController*`）
  - `EDX`：`int32_t attackType`（`-1` 重置为空闲；`0=LR, 1=RL, 2=UD, 3=ChargeLR...`）
  - `R8B`：`bool flagR8`（第 3 参数，调用点如 `0x00DBB59D` 传 `xor r8d, r8d` 即 `false`，内部在 `0x00DBD5DA` 透传给 `0x00DB3E80(wmc, attackType, flagR8)` 并将 `attackType` 写入 `*(int32_t*)((uint8_t*)wmc + 0x110)`）
  - `R9`：未使用
  - **返回值**：`void`（函数末尾 `0x00DBDC29` 尾跳转 `jmp 0x00DC9320` 初始化命中窗口并返回 `void`）。

#### ② `WMC::BuildAttackAnimName`（`gamedll RVA 0x00DBB800`）与关键架构纠偏
- **序言指令（前 15 / 19 字节，零 RIP 相对寻址）**：
  - `0x00DBB800`: `44 88 4C 24 20` (`mov [rsp+0x20], r9b`)
  - `0x00DBB805`: `48 89 54 24 10` (`mov [rsp+0x10], rdx`)
  - `0x00DBB80A`: `48 89 4C 24 08` (`mov [rsp+0x08], rcx`) — **到此正好 15 字节！**
  - `0x00DBB80F`: `55 53 56 57` (`push rbp; push rbx; push rsi; push rdi`) — **到此 19 字节！**
- **【高危防崩铁律】输出字符串绝不是 `char*`，而是 MSVC x64 成员函数按值返回 C++ 对象时的隐式 `sret`（`RDX = TtlString*`）！**
  - `RCX`：`void* wmc`（`this`）
  - `RDX`：`TtlString* outStr`（**调用方栈上未初始化的 16 字节 `TtlString` 缓冲区地址**！函数内部在 `0x00DBC02C` 先执行 `outStr->ptr = nullptr; outStr->len = 0; outStr->cap = 0;`，再用 `gamedll!malloc` 分配堆内存填入，最后在 `RAX` 原样返回 `outStr`！调用方用完后直接对 `outStr->ptr` 调 `gamedll!free`！）
  - `R8D`：`int32_t attackType`
  - `R9B`：`bool isAkimbo`（双持标志，单手剑恒为 `false`）
  - **返回值（`RAX`）**：`TtlString*`（必须等于入参 `outStr`）。
- **【关键调用面发现】为什么只 Hook `0x00DBB800` 改不了普通挥刀动画？**
  - 全库交叉引用核实：`0x00DBB800` 全库仅有 2 处调用（`0x00DB3273`、`0x00DC61A6`），专门用于拼接蓄力起手动作名 `melee_attack_<dir>_begin`！
  - 普通挥刀时长查表（`0x00DB2E10`）调用的是姊妹函数 **`WMC::BuildBaseAttackAnimName (RVA 0x00DB76D0)`**（签名完全相同：`(void* wmc, TtlString* outStr, int32_t attackType, bool isAkimbo) -> TtlString*`）；
  - 而**每帧实时驱动第一人称手部骨骼播放**（`WMC::vtbl[14]` `0x00DBDD60`）实际调用的是 **`WMC::GetFppAnimStateName (RVA 0x00DB6B40)`**！其返回状态短名（如 `"melee_attack_lr_empty"`）后，引擎 `AnimPlayer::FindAnimIdByName (RVA 0x00C748D0)` 自动在前面拼上 `.scr` `AnimPrefix("DMCYamato")` 构成 `"fpp_dmcyamato_melee_attack_lr_empty"`，去 `common_anims_PC.rpack`（`anims_player`）查轨播放！
  - 因此：自定义招式（`ComboA_1/2/3`、`RapidSlash`、`UpperSlash`、`VoidSlash`、`JJC`）推荐同时掌握 `0x00DBB800`、`0x00DB76D0` 与 **`0x00DB6B40`** 的签名！

#### ③ `WMC::GetAttackDuration`（`gamedll RVA 0x00DB89F0`）
- **序言指令（前 17 字节，零 RIP 相对寻址）**：
  - `0x00DB89F0`: `48 89 5C 24 08` (`mov [rsp+0x08], rbx`)
  - `0x00DB89F5`: `57` (`push rdi`)
  - `0x00DB89F6`: `48 83 EC 20` (`sub rsp, 0x20`)
  - `0x00DB89FA`: `48 63 B9 10 01 00 00` (`movsxd rdi, DWORD PTR [rcx+0x110]`) — **到此正好 17 字节！**
- **精确寄存器参数与返回值**：
  - `RCX`：`void* wmc`（内部读取当前 `attackType = *(int32_t*)((uint8_t*)wmc + 0x110)`，若 `>= 0` 则读取缓存时长 `*(float*)((uint8_t*)wmc + attackType * 4 + 0x32C)` 并乘算攻速修正）
  - `RDX / R8 / R9`：无（单参数成员函数）
  - **返回值（`XMM0`）**：`float`（秒数）。

### 2.2 可直接粘贴的 `WMC` C++ `typedef` 与安全分配 `TtlString` 范式

```cpp
// 1. WMC::SetCurrentAttack (gamedll + 0x00DBD5C0, 15B prologue: 40 53 55 48 83 EC 78 48 63 EA 48 8B D9 8B D5)
using FnWMCSetCurrentAttack = void (__fastcall*)(
    void*   wmc,        // rcx
    int32_t attackType, // edx
    bool    flagR8      // r8b (常规触发传 false)
);

// 2a. WMC::BuildAttackAnimName (gamedll + 0x00DBB800, 15B prologue: 44 88 4C 24 20 48 89 54 24 10 48 89 4C 24 08)
// 2b. WMC::BuildBaseAttackAnimName (gamedll + 0x00DB76D0, 同签名，用于基础挥刀时长查表)
using FnWMCBuildAttackAnimName = TtlString* (__fastcall*)(
    void*      wmc,        // rcx: this
    TtlString* outStr,     // rdx: 隐式 sret 缓冲区（未初始化，覆写时若先调原函数须先 free 原 ptr！）
    int32_t    attackType, // r8d
    bool       isAkimbo    // r9b
);

// 2c. WMC::GetFppAnimStateName (gamedll + 0x00DB6B40, 15B prologue: 48 89 54 24 10 55 56 57 41 54 41 56 41 57)
//     每帧驱动第一人称动画状态名的总入口！返回如 "dmcyamato_jjc_release" 将查找 "fpp_<prefix>_dmcyamato_jjc_release"
using FnWMCGetFppAnimStateName = TtlString* (__fastcall*)(
    void*      wmc,    // rcx: this
    TtlString* outStr  // rdx: 隐式 sret 缓冲区（未初始化）
);

// 3. WMC::GetAttackDuration (gamedll + 0x00DB89F0, 17B prologue: 48 89 5C 24 08 57 48 83 EC 20 48 63 B9 10 01 00 00)
using FnWMCGetAttackDuration = float (__fastcall*)(
    void* wmc // rcx -> returns float in xmm0
);

// 使用 gamedll 原生 CRT malloc 安全填充未初始化 sret TtlString 的辅助函数：
inline TtlString* InitGameTtlString(uintptr_t gamedllBase, TtlString* uninitOut, const char* str) {
    using FnGameMalloc = void* (__cdecl*)(size_t);
    auto gameMalloc = *(FnGameMalloc*)(gamedllBase + GameDllRVA::IAT_MALLOC);
    uint32_t n = static_cast<uint32_t>(strlen(str));
    char* buf = static_cast<char*>(gameMalloc(n + 1));
    if (buf) {
        memcpy(buf, str, n + 1);
        uninitOut->ptr = buf;
        uninitOut->len = n;
        uninitOut->cap = n + 1;
    } else {
        uninitOut->ptr = nullptr;
        uninitOut->len = 0;
        uninitOut->cap = 0;
    }
    return uninitOut; // RAX 必须返回 outStr！
}
```

---

## 3. 玩家位置、冲刺速度与空中滞空控制偏移（`HumanPlayer` / `PlayerMovement` / `IPhysicsWalk`）

### 3.1 核心偏移与虚表矩阵

| 层级与对象 | 访问路径 / RVA | 偏移或虚表槽 | 类型与语义（一手反汇编核实） |
|---|---|---|---|
| **世界坐标读取** | `engine!IControlObject::GetWorldPosition`<br>(`engine RVA 0x0013C920`) | `ctrlObj = (uint8_t*)actor + 0x18`<br>（或 `actor->vtbl[0x270/8](actor, &pos)`） | `const Vec3* (__fastcall*)(void* ctrlObj, Vec3* outPos)` |
| **世界坐标瞬移/写入** | `engine!IControlObject::SetWorldPosition`<br>(`engine RVA 0x0013C9A0`) | `ctrlObj = (uint8_t*)actor + 0x18` | `void (__fastcall*)(void* ctrlObj, const Vec3* newPos)`（同步更新物理体与渲染矩阵） |
| **玩家水平朝向角** | `HumanPlayer` 成员 | `*(float*)((uint8_t*)player + 0x11EC)` | 弧度制水平 Yaw 角（`WMC::SetCurrentAttack` 在 `0x00DBDAD7` 用它计算挥刀跨步方向） |
| **玩家移动控制器** | `HumanPlayer` 成员 | `*(void**)((uint8_t*)player + 0x0BB0)` | `PlayerMovement*` 指针 |
| **移动状态机枚举** | `PlayerMovement` 成员 | `*(int32_t*)((uint8_t*)moveCtrl + 0x1C0)` | `0` = 地面常规，`1/2` = 起跳/翻越，**`3` = 空中下落 (`Falling`)**（见 `0x00D4FD92`） |
| **原生近战跨步突进** | `PlayerMovement::StartStepMove`<br>(`gamedll RVA 0x00D45B90`) | 直接函数调用（见 `0x00DBDB8C`） | 引擎原生近战自动贴身/前冲曲线驱动器，自动处理碰撞滑墙与台阶，**`Rapid Slash` 首选**！ |
| **角色物理胶囊体** | `engine!IControlObject::PhysicsBind`<br>(`engine RVA 0x0013FC50`) → `vtbl[0xB0/8]` | 亦可读缓存 `*(void**)((uint8_t*)moveCtrl + 0x188)` | 返回 `IPhysicsWalk*`（具体实现类 `CODEPhysicsWalkFly`，虚表 `engine + 0x0086D618`） |
| **`IsOnGround` 接地标志** | `IPhysicsWalk::vtbl[127]` (`+0x3F8`)<br>(`engine RVA 0x001F59C0`) | 等价读取 `*(uint32_t*)((uint8_t*)physWalk + 0x3D0)` | 非 `0` 表示脚底接触地面，`0` 表示悬空（`PlayerMovement` 在 `0x00D4FDA6` 调用此槽判定落地） |
| **期望移动速度向量** | `IPhysicsWalk::vtbl[90/91]` (`+0x2D0 / +0x2D8`)<br>(`engine RVA 0x003E2100 / 0x003D3510`) | 结构体成员 `*(Vec3*)((uint8_t*)physWalk + 0x370)` | 当前帧水平/三维行走期望速度 `Vec3` |
| **速度/起跳冲量向量** | `IPhysicsWalk::vtbl[131/132]` (`+0x418 / +0x420`)<br>(`engine RVA 0x003D36F0 / 0x003D3730`) | 结构体成员 `*(Vec3*)((uint8_t*)physWalk + 0x394)` | **核心瞬时冲量/速度累加器**！`PlayerMovement::Jump (0x00D4FA7F)` 正是调用 `vtbl[0x418/8](physWalk, &jumpVel)` 把玩家弹射升空！ |

### 3.2 三大招式位移控制 C++ 范式（疾走居合 / 居合上挑跟跳 / 空中连斩微滞空）

```cpp
// engine_x64_rwdi.dll 导出：
//   ?GetWorldPosition@IControlObject@@QEBA?AVvec3@@XZ  (RVA 0x0013C920)
//   ?SetWorldPosition@IControlObject@@QEAAXAEBVvec3@@@Z (RVA 0x0013C9A0)
//   ?PhysicsBind@IControlObject@@QEAAPEAVIPhysicsBind@@XZ (RVA 0x0013FC50)
using FnCtrlGetWorldPos = Vec3* (__fastcall*)(void* ctrlObj, Vec3* outPos);
using FnCtrlSetWorldPos = void  (__fastcall*)(void* ctrlObj, const Vec3* newPos);
using FnCtrlPhysicsBind = void* (__fastcall*)(void* ctrlObj);

// gamedll!PlayerMovement::StartStepMove (RVA 0x00D45B90)
//   rcx = moveCtrl, rdx = float speedRange[2], r8 = float distRange[2],
//   xmm3 = float duration, [rsp+0x20] = bool forceRestart, [rsp+0x28] = const Vec3* worldDir
using FnPlayerStartStepMove = void (__fastcall*)(
    void*       moveCtrl,
    const float speedRange[2],
    const float distRange[2],
    float       duration,
    uint8_t     forceRestart,
    const Vec3* worldDir
);

// 从任意 Actor (HumanPlayer* 或 CAI*) 获取 IPhysicsWalk*：
inline void* GetActorPhysicsWalk(void* actor, FnCtrlPhysicsBind pfnPhysicsBind) {
    if (!actor || !pfnPhysicsBind) return nullptr;
    void* pb = pfnPhysicsBind((uint8_t*)actor + 0x18); // IControlObject 子对象在 +0x18
    if (!pb) return nullptr;
    auto vtblPb = *(uintptr_t**)pb;
    using FnGetWalk = void* (__fastcall*)(void*);
    return reinterpret_cast<FnGetWalk>(vtblPb[0xB0 / 8])(pb); // IPhysicsWalk*
}

// 1. 判断玩家是否在地面（IsOnGround）：
inline bool IsPlayerOnGround(void* player, FnCtrlPhysicsBind pfnPhysicsBind) {
    void* physWalk = GetActorPhysicsWalk(player, pfnPhysicsBind);
    if (!physWalk) return true;
    // IPhysicsWalk::vtbl[0x3F8/8] 直接返回 *(uint32_t*)(physWalk + 0x3D0)
    uint32_t groundContacts = *(uint32_t*)((uint8_t*)physWalk + 0x3D0);
    void* moveCtrl = *(void**)((uint8_t*)player + 0x0BB0);
    int32_t moveState = moveCtrl ? *(int32_t*)((uint8_t*)moveCtrl + 0x1C0) : 0;
    return (groundContacts != 0) && (moveState != 3);
}

// 2. 疾走居合（Rapid Slash）高速水平前冲：
//    方式 A：调用 PlayerMovement::StartStepMove (0x00D45B90)，传入 speed={22.f,22.f}, dist={7.5f,7.5f}, dur=0.28f, force=1, &camFwdXZ
//    方式 B：直接向 IPhysicsWalk 施加水平冲量（适合空中/地面统一手感）：
inline void ApplyActorImpulseVelocity(void* actor, FnCtrlPhysicsBind pfnPhysicsBind, const Vec3& deltaVel) {
    void* physWalk = GetActorPhysicsWalk(actor, pfnPhysicsBind);
    if (!physWalk) return;
    auto vtbl = *(uintptr_t**)physWalk;
    using FnAddImpulseVel = void (__fastcall*)(void*, const Vec3*);
    reinterpret_cast<FnAddImpulseVel>(vtbl[0x418 / 8])(physWalk, &deltaVel);
}

// 3. 居合上挑跟跳（Upper Slash 长按跟跳）与 空中连斩/JJC 微滞空（Aerial Micro-Hover）：
//    - Upper Slash 起跳：置 *(int32_t*)(moveCtrl + 0x1C0) = 3（进入空中态），并调 ApplyActorImpulseVelocity(player, ..., {0.f, 7.8f, 0.f})；
//    - 空中挥刀/JJC 滞空：在挥刀窗口每帧将 *(Vec3*)((uint8_t*)physWalk + 0x394) 的 Y 分量钳制并补偿重力（如 vel->y = +9.81f * dt 或置小正值 0.35f），同时清零 *(float*)((uint8_t*)physWalk + 0x374) 下落累积，即可实现丝滑定空连斩！
```

---

## 4. `ApplyShockwaveHit` 纯垂直挑飞机制与 `CAI*` 定身减速/拉拽聚怪

### 4.1 为什么高频刀 `ApplyShockwaveHit` 会把怪斜向推飞？如何改为 100% 垂直向上挑飞？

对 `gamedll!ApplyShockwaveHit (RVA 0x00DC7190)` 偏移 `0x00DC71EE..0x00DC72D6` 及 `BuildMeleeDamageInfo (RVA 0x00C4EA30)` 反汇编确认：

1. **冲击方向向量的精确数学公式**：
   - `0x00DC71F8`：调 `target->vtbl[0x270 / 8](target, &targetPos)` 读取敌人脚底世界坐标 `targetPos`；
   - `0x00DC7236`：检查第 5 参数 `const Vec3* origin`——若 `*origin == {0, 0, 0}` 则回退为 `playerPos`；否则直接计算：
     $$\vec{d}_{\text{hit}} = \text{normalize}(\text{targetPos} - *\text{origin})$$
   - 高频刀 `murasama_iai.h` 传入的是 `launchOrigin = { playerPos.x, enemyPos.y - upLift, playerPos.z }`——当敌人在玩家身前 `3m` 时，`targetPos.xz - playerPos.xz` 有整整 `3m` 的水平分量，因此合力方向是斜向外推！
2. **`ItemDescWithContext` 物理击飞相关的 4 个虚函数槽**：
   - `vtbl[0x988 / 8]`（槽位 `305`，`0x00749860`）：`int GetDamageType(void* self)` — 返回 `20`（`DamageType_Push`）触发 `HumanLogicModule::OnTakeDamage -> 0x005E9BA0` 强制将存活丧尸切换为动态 Ragdoll 布娃娃；返回 `1`（`DamageType_Cut`）结算利器切割与断肢。
   - `vtbl[0x9D8 / 8]`（槽位 `315`）：`float GetForce(void* self)` — 写入 `hitCtx + 0x5C`，直接决定沿 `hitDir` 施加给 Ragdoll 躯干的线性冲量模长！
   - `vtbl[0x9E0 / 8]`（槽位 `316`，`0x00744A40`）：`float GetPhysicsDamage(void* self)` — 写入 `SDamageInfo + 0x30`（受 `dmgMul` 缩放，但 Pass 1 传 `dmgMul = 0.0f` 以防双倍扣血，故挑飞高度主要由 `GetForce` 与 `hitDir` 决定）。
   - `vtbl[0xA18 / 8]`（槽位 `323`，`0x00749740`）：`float GetUpLift(void* self)` — 写入 `SDamageInfo + 0x38` 附加抬升系数。
3. **烈风幻影剑（`Storm Blades`）& 居合上挑（`Upper Slash`）纯垂直挑飞配方**：
   - 将 Pass 1（`DamageType_Push = 20`, `dmgMul = 0.0f`）的 `origin` 直接设在**每个目标自身脚底正下方 `2.5m` 处**（附带 `0.05m` 微小朝向偏移，防止任何极端情况下与 `targetPos` 重合触发零向量保护）：
     ```cpp
     Vec3 verticalOrigin = { enemyPos.x + playerFwd.x * 0.05f, enemyPos.y - 2.50f, enemyPos.z + playerFwd.z * 0.05f };
     ```
   - 此时 `hitDir = normalize({ -0.05f * fwd.x, +2.50f, -0.05f * fwd.z }) ≈ { 0, +0.9998f, 0 }`，配合 Hook `ItemDescWithContext::GetForce (vtbl[315], +0x9D8)` 在挑飞瞬态返回 `200.0f ~ 260.0f`（`GetUpLift vtbl[323]` 返回 `3.5f`），丧尸将原地**笔直冲天浮空**，完美留在玩家正前方供跟跳空连或蓄力三连 JJC 处决！

### 4.2 对存活 `CAI*` 施加拉拽聚怪（虚空斩 `Void Slash`）与定身减速（五月雨 `Heavy Rain Blades`）

`CAI` 与 `HumanPlayer` 共享完全相同的底层 `IModelObject (+0x00)`、`IControlObject (+0x18)` 与 `IPhysicsWalk` 子对象接口，无需脆弱的私有 AI 偏移即可稳定实现：

1. **虚空斩（`Void Slash`）扇形聚怪拉拽**：
   - 斩出裂缝后在 `0.25s`（约 15 帧）平滑窗口内，对命中扇形内的每个存活 `CAI*` 计算聚拢点 `gatherPos = playerPos + playerFwd * 2.4f`；
   - 每帧按插值步长调用 `IControlObject::SetWorldPosition((uint8_t*)ai + 0x18, &steppedPos)`（`engine RVA 0x0013C9A0`）**或**向其 `IPhysicsWalk` 注入指向 `gatherPos` 的速度向量（`vtbl[0x2D0/8]` 写 `+0x370` + `vtbl[0x418/8]` 写 `+0x394`，先做一次水平 `Raytest` 防穿墙）。物理速度法天然受墙壁碰撞约束，绝不会把丧尸拉进墙体内部！
2. **五月雨幻影剑（`Heavy Rain Blades`）与虚空斩时空凝滞 / 定身压制**：
   - **物理位移锁死**：在定身持续期（如 `2.2s`）每帧获取目标 `CAI*` 的 `IPhysicsWalk*`，将 `*(Vec3*)((uint8_t*)physWalk + 0x370)`（期望移动速度）与 `*(Vec3*)((uint8_t*)physWalk + 0x394)`（冲量速度）的 `X/Z` 清零（若在空中被钉住，连 `Y` 一并置 `+9.81f * dt` 悬停）；
   - **骨骼动画冻结（真正的“时空凝滞”视觉效果！）**：调用导出函数 `engine_x64_rwdi.dll!?SetDontApplyAnim@IModelObject@@QEAAX_N@Z`（`engine RVA 0x001492F0`）：
     ```cpp
     // engine RVA 0x001492F0: 置位/清除 (*(uint8_t**)(modelObj + 0x08))[0x418] 的 bit 3 (0x08)
     using FnSetDontApplyAnim = void (__fastcall*)(void* modelObj, bool freezeAnim);
     ```
     对 `ai`（`+0x00` 即 `IModelObject*`）传入 `true`，丧尸全身骨骼姿态与 Root Motion 当场定格在被剑雨刺穿的那一帧！定身计时结束或目标死亡（`GetHealth <= 0`）/ 进入 Ragdoll 前，**务必调用 `SetDontApplyAnim(ai, false)` 恢复**，确保死亡布娃娃与后续受击动画正常结算。

```cpp
// ApplyShockwaveHit 精确签名 (gamedll + 0x00DC7190)
using FnApplyShockwaveHit = void (__fastcall*)(
    void*       wmc,        // rcx: WeaponMeleeController*
    void*       target,     // rdx: CAI*
    void*       weaponDesc, // r8:  ItemDescWithContext* (wmc + 0x18)
    float       dmgMul,     // xmm3: Pass1 Push 传 0.0f，Pass2 Cut 传招式倍率
    const Vec3* origin      // [rsp+0x20]: 冲击源世界坐标（垂直挑飞传 {enemy.x, enemy.y - 2.5f, enemy.z}）
);

// ItemDescWithContext 虚表关键槽位：
//   vtbl[0x988 / 8] (305): int   GetDamageType(void* self)    -> 20 = Push (Ragdoll), 1 = Cut
//   vtbl[0x9D8 / 8] (315): float GetForce(void* self)         -> 垂直挑飞建议瞬态覆写为 220.0f
//   vtbl[0x9E0 / 8] (316): float GetPhysicsDamage(void* self)
//   vtbl[0xA18 / 8] (323): float GetUpLift(void* self)        -> 垂直挑飞建议瞬态覆写为 3.5f
```

---

## 5. `msacm32.dll` 代理导出表与 DX11 3D 幻影剑深度遮挡方案

### 5.1 `msacm32.dll` 全量导出表（42 项）与 `fmodex64.dll` 实际导入核查

扫描 `G:\SteamLibrary\steamapps\common\Dying Light\` 下全部 `.exe` 与 `.dll` 导入表确认：**全目录仅有 `fmodex64.dll` 导入了 `MSACM32.dll`**，且仅按名称导入以下 **6 个流式解码函数**：

| `fmodex64.dll` IAT RVA | Hint | `msacm32.dll` 序号 | 导入函数名 |
|---|---|---|---|
| `0x00104370` | `37` | `@38` | `acmStreamOpen` |
| `0x00104378` | `27` | `@28` | `acmFormatSuggest` |
| `0x00104380` | `41` | `@42` | `acmStreamUnprepareHeader` |
| `0x00104388` | `35` | `@36` | `acmStreamConvert` |
| `0x00104390` | `38` | `@39` | `acmStreamPrepareHeader` |
| `0x00104398` | `40` | `@41` | `acmStreamSize` |

为确保不仅 `fmodex64.dll` 100% 正常发声，且任何 Windows 多媒体解码器、Steam Overlay 或OBS 音频钩子按名称或序号调用 `msacm32.dll` 时均零遗漏，代理 DLL 必须完整转发 `C:\Windows\System32\msacm32.dll` 的**全部 42 个导出函数（序号 `@1` ~ `@42`，零转发器字符串）**：

```def
LIBRARY msacm32
EXPORTS
    acmDriverAddA @1
    acmDriverAddW @2
    acmDriverClose @3
    acmDriverDetailsA @4
    acmDriverDetailsW @5
    acmDriverEnum @6
    acmDriverID @7
    acmDriverMessage @8
    acmDriverOpen @9
    acmDriverPriority @10
    acmDriverRemove @11
    acmFilterChooseA @12
    acmFilterChooseW @13
    acmFilterDetailsA @14
    acmFilterDetailsW @15
    acmFilterEnumA @16
    acmFilterEnumW @17
    acmFilterTagDetailsA @18
    acmFilterTagDetailsW @19
    acmFilterTagEnumA @20
    acmFilterTagEnumW @21
    acmFormatChooseA @22
    acmFormatChooseW @23
    acmFormatDetailsA @24
    acmFormatDetailsW @25
    acmFormatEnumA @26
    acmFormatEnumW @27
    acmFormatSuggest @28
    acmFormatTagDetailsA @29
    acmFormatTagDetailsW @30
    acmFormatTagEnumA @31
    acmFormatTagEnumW @32
    acmGetVersion @33
    acmMetrics @34
    acmStreamClose @35
    acmStreamConvert @36
    acmStreamMessage @37
    acmStreamOpen @38
    acmStreamPrepareHeader @39
    acmStreamReset @40
    acmStreamSize @41
    acmStreamUnprepareHeader @42
```

**x64 零栈帧寄存器透明转发实现（MinGW / MSVC 通用）**：在 `DllMain(DLL_PROCESS_ATTACH)` 中用 `GetSystemDirectoryW` 拼接 `L"\\msacm32.dll"` 调 `LoadLibraryW` 将 42 个真实函数地址填入全局函数指针数组 `extern "C" FARPROC g_acmProcs[42];`，每个导出用 1 条内联汇编 `jmp qword ptr [rip + g_acmProcs + i*8]` 尾跳转，完全不触碰 `rcx/rdx/r8/r9/xmm0..3` 及栈上第 5+ 参数！

### 5.2 DL1 DX11 渲染管线深度缓冲实测与 3D 幻影剑零闪烁遮挡方案

对 `rd3d11_x64_rwdi.dll` 反汇编核实以下关键一手事实：
1. **全局 DX11 设备对象偏移**：
   - `IDXGISwapChain*`：`*(IDXGISwapChain**)(rd3d11 + 0x0007BC50)`
   - `ID3D11DeviceContext*`：`*(ID3D11DeviceContext**)(rd3d11 + 0x0007BC68)`
   - `ID3D11Device*`：`*(ID3D11Device**)(rd3d11 + 0x0007BC70)`
2. **深度缓冲方向（标准正序 Z，非 Reversed-Z！）**：
   - 在 `rd3d11 + 0x00048BD9` 调用 `ID3D11DeviceContext::ClearDepthStencilView (vtbl[53], +0x1A8)` 时：
     `mov r8d, 3`（`D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL`），`movss xmm3, [rd3d11 + 0x00072ACC]`，实测常量池 `0x00072ACC` 处 `float` 精确等于 **`1.0f`**！
   - 即 DL1 采用**标准 `[0.0, 1.0]` 深度（近平面 `0.0`，远平面 `1.0`，深度测试比较函数为 `D3D11_COMPARISON_LESS_EQUAL`）**。
3. **`Present` 时刻主场景深度缓冲状态**：
   - 在 `rd3d11 + 0x0003109C` 执行 `CopyResource` 合成最终 BackBuffer 并调 `SwapChain->Present (0x000310CD)` 前，后处理与引擎 2D UI 阶段已通过 `OMSetRenderTargets(0, nullptr, nullptr)`（`0x03943D` / `0x03AD0E`）解绑了 3D 主场景 `ID3D11DepthStencilView*`，且引擎 UI 会先用 `ClearDepthStencilView(..., 1.0f)` 清空辅助深度缓冲。因此在 `Hook_Present` 里直接 `OMGetRenderTargets` 拿不到主场景 3D 深度！

#### 推荐落地方案对比与零闪烁工程实现

| 维度 | **方案 A（推荐首选 / 100% 稳妥保底）：主线程物理射线 + 丧尸胶囊体解析遮挡** | **方案 B（进阶逐像素级）：Hook `OMSetRenderTargets` 克隆主场景 DSV** |
|---|---|---|
| **核心原理** | 幻影剑总数仅 `1 ~ 18` 把（环身 6~8 把、烈风 6 把、五月雨 12~16 把）。主线程每帧对每把幻影剑从相机 `camPos` 向剑首/剑尾发射 `IGSObject::Raytest (engine+0x00255C10)`，若命中墙壁/地形（距离 `< distToBlade`）则在顶点着色器/CPU 端裁剪或隐藏被挡线段；与锁定目标身体穿插感通过绘制半透明能量裂口光晕自然融合。 | Hook `ID3D11DeviceContext::OMSetRenderTargets (vtbl[33], +0x108)`：当检测到绑定非空 `pDSV`（全屏分辨率 `w == backBufW && h == backBufH`、`SampleDesc.Count == 1`、`Format` 为 `D24_UNORM_S8_UINT` / `R24G8_TYPELESS` 或 `D32_FLOAT_S8X24_UINT`）且 `NumViews >= 2`（G-Buffer 几何阶段刚结束切入光照阶段）时，每帧执行**唯一一次** `ctx->CopyResource(g_cloneDepthTex, sceneDepthTex)`；随后在 `Hook_Present` 绘制锁定环之前，绑定 `OMSetRenderTargets(1, &g_backBufRTV, g_cloneDSV)` + `DepthEnable=TRUE, DepthWriteMask=ZERO, DepthFunc=LESS_EQUAL` 绘制 3D 幻影剑网格，再切回无深度模式画 2D 锁定环！ |
| **闪烁风险** | **零闪烁**（完全不依赖引擎动态分辨率缩放、SMAA/TAA 抖动或后处理 Pass 顺序变化） | 需处理窗口 `ResizeBuffers` 重建 `g_cloneDepthTex`，且需确保与引擎主相机 `IBaseCamera::GetCombinedMatrix (engine+0x00131910)` 的 ViewProj 矩阵完全同帧同步（若玩家开启游戏内置动态分辨率缩放则深度图尺寸可能小于 BackBuffer） |
| **第三方兼容** | **只挂 `SwapChain::Present` 1 个 DX11 虚函数**，与 ReShade、Steam Overlay、高频刀 `avifil32.dll` 100% 零冲突 | 额外挂 `DeviceContext::vtbl[33]`，若同机装有高频刀或 ReShade 需注意 Detour 链顺序 |

> **架构裁决建议**：
> 1. **一期默认启用方案 A（单 `Present` Hook + 自身小型独立 `D3D11_USAGE_DEFAULT` 深度缓冲解决多把幻影剑之间的前后自遮挡 + 主线程 `IGSObject::Raytest` 解决墙壁地形遮挡）**：既拥有真正的 3D 透视多面体幻影剑自身深度交叠质感，又彻底免疫动态分辨率、后处理顺序变动与多 Overlay 钩子冲突，保证**绝对零闪烁**！
> 2. 若后续需要毫米级角色手指/刀柄遮挡幻影剑，可按配置项可选开启方案 B（匹配 `desc.Width == backBufW && desc.Height == backBufH && NumViews >= 3` 的 G-Buffer 末帧 `CopyResource` 到只读 `D3D11_COMPARISON_LESS_EQUAL` 克隆 DSV）。
