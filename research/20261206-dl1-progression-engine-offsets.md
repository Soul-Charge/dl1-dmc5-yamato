# Dying Light 1 (Steam 1.55) — 阎魔刀成长 / 红紫魂 / 升级 UI 引擎逆向验证报告

> **用途**：为 `dl1-dmc5-yamato` 的成长数值体系、原版传奇倍率抵消、敌人类型精确分级、阎魔刀专属击杀归因、`CMenuLevel` ESC 暂停主界面探测、过场/对话/睡眠门禁与 DirectInput/WndProc 输入隔离提供经**本地二进制反汇编 + PAK 脚本双重实证**的偏移、ABI、陷阱警示与 C++ 落地代码。
> **关联需求规范**：[20261206-yamato-progression-and-orb-ui-spec.md](file:///f:/DL1-ModDev/mods/dl1-dmc5-yamato/research/20261206-yamato-progression-and-orb-ui-spec.md)

---

## 0. 目标二进制指纹（所有 RVA 均基于此版本）

| 模块 | 路径 | 大小 (Bytes) | ImageBase | SizeOfImage | TimeDateStamp | SHA-256 前 16 位 |
|---|---|---:|---|---:|---|---|
| `gamedll_x64_rwdi.dll` | `G:\SteamLibrary\steamapps\common\Dying Light\gamedll_x64_rwdi.dll` | 31,792,192 | `0x180000000` | `0x1F64000` | `0x6A4A8DD7` | `76f20d27c45c0b80` |
| `engine_x64_rwdi.dll` | `G:\SteamLibrary\steamapps\common\Dying Light\engine_x64_rwdi.dll` | 11,396,160 | `0x180000000` | `0x0DFB000` | `0x6A4A8C7D` | `24c8bc14d65efe28` |

> 同步核验的数据包：`DW\Data0.pak`、`DW_DLC17\DataDLC17_0.pak`（信徒 DLC）、[patches/yamato_items_snippet.scr](file:///f:/DL1-ModDev/mods/dl1-dmc5-yamato/patches/yamato_items_snippet.scr)。

---

## 1. 生存者等级（`StatusLevel` 1..25）精确读取链

### 1.1 反汇编实证

1. **`ESkillTreeType` 枚举**（`gamedll+0x000A3FC0..0x000A4200`）：
   - `1 = Runner`（敏捷），`2 = Fighter`（力量），**`3 = Status`（生存者等级）**，`4 = Reputation`，`5 = Legend`（传奇），`6 = Driver`（驾驶），`7 = Hellraid`。
2. **`PlayerProgress*` 选择逻辑**（在 `0x00743EFA`、`0x00BB83AE..0x00BB83CE`、`0x00BCB70D..0x00BCB731`、`0x006FD4FB..0x006FD52C` 四处完全一致）：
   ```asm
   cmp  BYTE PTR [player + 0x50], 0          ; isLocalPlayer
   je   use_member
   call [player->vtable + 0x9C8](player)     ; IsBTZOrSpecialPlayer()
   test al, al
   jne  use_member
   mov  rdi, [gamedll + 0x01C122C8]          ; g_LocalPlayerProgress (单人/本地玩家主进度)
   jmp  done
   use_member:
   mov  rdi, [player + 0x0E58]               ; player->m_Progress (联机/远端/特殊形态)
   ```
3. **经验与等级表结构**（`0x003FE110..0x003FE128`、`0x00BB8BE8`、`0x00BCB755`）：
   - `void* expTable = *(void**)(progress + 0x40);`
   - 每棵技能树占 **`0x20` 字节**，当前等级位于 **`+0x14`（`uint16_t`）**，最大等级位于 **`+0x16`（`uint16_t`）**：
     - **生存者等级 `StatusLevel`（`treeId = 3`）**：`*(uint16_t*)(expTable + 3 * 0x20 + 0x14)` = **`*(uint16_t*)(expTable + 0x74)`**
     - 生存者最大等级上限：`*(uint16_t*)(expTable + 0x76)`（原版为 `25`）
     - 传奇等级 `LegendLevel`（`treeId = 5`）：`*(uint16_t*)(expTable + 5 * 0x20 + 0x14)` = **`*(uint16_t*)(expTable + 0xB4)`**（范围 `0..250`）
4. **1-based 实证**：
   - `Data0.pak` 的 `data/skills/default_levels.xml` 使用 `<level id="1">`..`<level id="25">`；
   - `difficultyparams.scr` 声明 `PlayerDmgStatusMin(5); PlayerDmgStatusMax(25);`，`PlayerDI::GetMeleeDamage`（`0x00BB8BE8..0x00BB8C59`）直接用 `movzx esi, WORD PTR [expTable + 0x74]` 与 `5` 和 `25` 比较。

### 1.2 ⚠️ 严重陷阱警告（禁止调用 `vcall[+0x08]`）

- **切勿**通过 `PlayerDI+0x960 -> vtable[+0x08]`（`gamedll+0x00BCB700`，vtable `0x01701B30`）读取生存者等级！
- 反汇编 `0x00BCB755..0x00BCB772` 证实：当 `statusLevel >= maxStatusLevel`（25 级满级）时，该函数会把 `EPlayerVariable::LegendTier`（`id = 0x12`，偏移 `+0x90`）**叠加**到 `statusLevel` 上，返回 **`25..35`**（原版用于商店解锁池）。
- 直接读取 `*(uint16_t*)(expTable + 0x74)` 才永远是纯粹的生存者等级 `1..25`。

### 1.3 可直接落地的安全读取函数

```cpp
// RVA 常量（gamedll_x64_rwdi.dll 1.55）
constexpr uintptr_t RVA_GAME_GLOBAL_LOCAL_PROGRESS = 0x01C122C8; // PlayerProgress*

static void* ResolvePlayerProgress(uintptr_t gameBase, void* player) {
    if (!gameBase || !IsReadablePtr(player, 0x0E60)) return nullptr;
    auto* p = reinterpret_cast<uint8_t*>(player);
    bool useGlobal = false;
    if (*(p + 0x50) != 0) {
        void** vtbl = *reinterpret_cast<void***>(player);
        if (IsReadablePtr(vtbl, 0x9D0) && IsValidPtr(vtbl[0x9C8 / 8])) {
            using FnIsSpecial = bool(__fastcall*)(void*);
            bool isSpecial = reinterpret_cast<FnIsSpecial>(vtbl[0x9C8 / 8])(player);
            useGlobal = !isSpecial;
        }
    }
    void* prog = useGlobal
        ? *reinterpret_cast<void**>(gameBase + RVA_GAME_GLOBAL_LOCAL_PROGRESS)
        : *reinterpret_cast<void**>(p + 0x0E58);
    return IsReadablePtr(prog, 0xD8) ? prog : nullptr;
}

// 返回稳定且经过边界钳制的生存者等级 1..25（异常/读盘期安全兜底为 1）
static int ReadSurvivorLevelSafe(uintptr_t gameBase, void* player, uint16_t* outRaw = nullptr) {
    void* prog = ResolvePlayerProgress(gameBase, player);
    if (!prog) return 1;
    void* expTable = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(prog) + 0x40);
    if (!IsReadablePtr(expTable, 0xC0)) return 1;
    uint16_t raw = *reinterpret_cast<uint16_t*>(reinterpret_cast<uint8_t*>(expTable) + 0x74);
    if (outRaw) *outRaw = raw;
    if (raw < 1 || raw > 250) return 1; // 异常内存防护
    return (raw > 25) ? 25 : static_cast<int>(raw);
}
```

---

## 2. 原版传奇近战倍率抵消（背包面板 + 实战全路径严格锁定 12 级表）

### 2.1 ⚠️ 重大发现：阎魔刀的 `ItemType` 是双手近战（`0x10`），走 `0x84` 而非 `0x83`！

1. **查看 [patches/yamato_items_snippet.scr](file:///f:/DL1-ModDev/mods/dl1-dmc5-yamato/patches/yamato_items_snippet.scr#L6-L40)**：
   - 第 6 行：`ItemType(ItemType_TwoHandedCloseStick);`
   - 第 40 行：`TwoHanded(false);`（仅控制单手握持动作，**不影响 `ItemType` 枚举值**！）
2. **解码 `gamedll+0x007032D0`（`ItemTypeToString` 跳转表 `0x00703D9C`）实证**：
   | 枚举值 | 名称 | 归属原版传奇变量 |
   |---:|---|---|
   | `0x0C` (12) | `ItemType_Knife` | `0x083` (`LegendSkillOneHandedDamageMul`) |
   | `0x0D` (13) | `ItemType_Stick` | `0x083` (`LegendSkillOneHandedDamageMul`) |
   | `0x0F` (15) | `ItemType_TwoHandedHeavyStick` | `0x084` (`LegendSkillTwoHandedDamageMul`) |
   | **`0x10` (16)** | **`ItemType_TwoHandedCloseStick`（`DMC5_Yamato`！）** | **`0x084` (`LegendSkillTwoHandedDamageMul`)** |
   | `0x11` (17) | `ItemType_TwoHandedStick` | `0x084` (`LegendSkillTwoHandedDamageMul`) |
3. **结论**：如果代码硬编码读 `LegendSkillOneHandedDamageMul (0x83)`，在玩家点满双手传奇（`0x84`）时阎魔刀背包面板会翻倍，在玩家点满单手传奇（`0x83`）时反而会被错误减半！
   - **正确做法**：始终调用武器自身 `desc->vcall[+0x1C0]()`（与引擎 `0x006FD53A`、`0x00BB8393` 同一虚函数槽）动态分支 `0xC..0xD -> 0x83`、`0xF..0x11 -> 0x84`！

### 2.2 `EPlayerVariable` 表结构与 `ReadPlayerVarFloat`

- 解码 `gamedll+0x00C59290`（跳转表 `0x00C5C32C`，共 1,040 项 `statId = 1..0x410`）与读取器 `gamedll+0x00C58E40`：
  - `void* playerVars = *(void**)(progress + 0xD0);`
  - `void** entryArr  = *(void***)(playerVars);`
  - `void* entry      = entryArr[statId];`（偏移 `statId * 8`，适用于全部 `statId < 0x269`）
  - `float val        = *(float*)((uint8_t*)entry + 0x08);`
- 关键近战 `statId`（全部经 `default_levels.xml` / `legend_skills.xml` 与 `0x00BB8330` 核对）：
  - **`0x083`**（偏移 `0x0418`）：`LegendSkillOneHandedDamageMul`（`0.0f..+1.00f`，25 级 × `+0.04`）
  - **`0x084`**（偏移 `0x0420`）：`LegendSkillTwoHandedDamageMul`（`0.0f..+1.00f`，25 级 × `+0.04`）
  - `0x041`（`0x0208`）：`TwoHandedDamageMod`（默认 `0.0f`）
  - `0x044`（`0x0220`）：`OneHandedDamageMod`（默认 `0.0f`）
  - `0x0B4`（`0x05A0`）：`BaseDamageMul`（`default_levels.xml` 正式战役为 `1.0f`；仅 kiosk 模式随 Fighter 增长）
  - `0x0B3`（`0x0598`）：`DamageMul`；`0x142`（`0x0A10`）：`CutDamageMul`；`0x23F`（`0x11F8`）：`MeeleDamageMul`；`0x099`/`0x09A`：`Day`/`NightDamageMul`；`0x232`（`0x1190`）：`BuffDamageMul`。
- 注：`yamato_combat.cpp` 中已有的 `RVA_GAME_GET_SKILL_MODS (0x004298A0)` **不是**传奇技能倍率，而是物品 ID 红黑树平衡倍率表（默认 `1.0f`，位于 `0x181BB0098`）。

### 2.3 四条伤害管线的反汇编全链路证明（避开两倍/减半重大 Bug）

| 管线 | 入口 RVA | 实际公式（反汇编实证） | 是否乘以传奇倍率？ |
|---|---|---|---|
| **① 背包/武器卡 UI 显示** | `gamedll+0x006FD4E9..0x006FD5A3` | `itemType = desc->vcall[+0x1C0]()`; `stat = (0xC..0xD ? 0x83 : 0xF..0x11 ? 0x84 : 0)`; **`*outDmg = desc->GetDamage() * (1.0f + stat)`** | **是**（乘法器恰好为 `legendMul`） |
| **② 原版普攻 / 装备加成提示** | `gamedll+0x00BB8330` (`PlayerDI::GetMeleeDamage`) | `baseDmg = desc->GetDamage()`；乘 `BaseDamageMul`、`statusDiffCurve`、`itemBalanceMul`，再乘 `(1 + 1H/2HMod + Legend1H/2H + DayNight + Cut + Melee + Buff + ...)`；另 `0x00BB80DE..0x00BB811F` 用 `GetMeleeDamage(p, base, desc, 0, 1.0f) - base` 算 UI 绿字加成 | **是**（且还含困难度/状态曲线与药水/技能加成） |
| **③ `ApplyShockwaveHit`（`[wmc+0x110] != 0x11`）** — **所有阎魔刀普攻/连段/JC/JJC/次元斩/幻影剑的主路径！** | `gamedll+0x00DC7190` → `0x00C4EA30` (`BuildShockwaveDmg`) → `0x00BA96C0` (`DealDamage`) | `yamato_combat.cpp:4230` (`Hook_WMC_SetupHitWindow`) 已将原版射线挥砍窗口置 `999.0f` 禁用，**100% 阎魔刀命中都走 `ApplyCustomCutToEnemy` → `ApplyShockwaveHit`**。当 `[wmc+0x110] != 0x11` 时，`0x00C4EC13` 调 `desc->GetDamage()`，**仅乘 `dmgMul`**（`0x00C4EC24`），直接进 `DealDamage`（已逐条审计 `0xC4EA30` 与 `0xBA96C0` 全部 `0xC58E40` 调用：**0 次传奇倍率，0 次 `GetMeleeDamage`**！） | **否！** |
| **④ `ApplyShockwaveHit`（`[wmc+0x110] == 0x11`）** | `gamedll+0x00DC7190` → `0x00C4D920` → `0x00C4E785` | 当 `[wmc+0x110] == 0x11` 时，路由进 `0x00C4D920`，内部调用 **`PlayerDI::GetMeleeDamage`**！ | **是！** |

> **关键发现（如不处理会导致传奇 250 级下阎魔刀普攻/JC 伤害减半！）**：
> 1. 为了让背包 UI 显示精确的 `kBodyDmg[bodyLv - 1]`，`Hook_ItemDesc_GetDamage(desc)` 必须返回 `kBodyDmg[bodyLv - 1] / legendMul`。
> 2. 这导致进入管线 ③（`!isAtk17`）时，引擎拿到的 `desc->GetDamage()` 已经除以了 `legendMul`，但管线 ③ **不会再乘回 `legendMul`**！因此 `ApplyCustomCutToEnemy` 必须在 `!isAtk17` 分支把 `dmgMultiplier` 乘回 `legendMul`（而在 `fixedDamageMode` 幻影剑分支直接除以 `rawPanel = targetBody / legendMul`）。
> 3. **原 `yamato_combat.cpp:1152` 下限 `std::max(0.02f, ...)` 致命 Bug**：当刀体升到 Lv.12（`9000`）而幻影剑还在 Lv.1（`8`）时，`8.0f / 9000.0f = 0.000889f`，若被钳到 `0.02f` 会把 Lv.1 幻影剑错算成 `180`（22.5 倍暴走）！必须把下限改为 **`1e-4f`**（`std::clamp(..., 1e-4f, 100.0f)`）。
> 4. **同步锁定 `Hook_PlayerDI_GetMeleeDamage`**：对所有落入管线 ②/④（例如 UI 绿字加成计算 `0x00BB80DE`、`[wmc+0x110]==0x11`、或任何残余近战回退路径）的阎魔刀调用，直接返回 `targetBodyDmg`（完全绕开原版传奇/难度曲线/技能叠乘），即可保证：
>    - 背包 UI 主面板数值 = 严格 `kBodyDmg[bodyLv - 1]`（无任何传奇翻倍）；
>    - 背包 UI 绿字加成（若存在）= `0`；
>    - 管线 ③/④ 实战普攻、JC/JJC、Void Slash 伤害 = 严格 `kBodyDmg[bodyLv - 1] * moveMul`；
>    - 幻影剑实战伤害 = 严格 `kMirageDmg[mirageLv - 1] * skillMul`（不受传奇、不受刀体等级影响）。

### 2.4 可直接落地的 C++ 抵消实现

```cpp
// EPlayerVariable::ReadFloat (gamedll+0x00C58E40 直读等价实现，纯只读)
static float ReadPlayerVarFloat(uintptr_t gameBase, void* player, uint32_t statId, float fallback = 0.0f) {
    if (statId >= 0x269) return fallback;
    void* prog = ResolvePlayerProgress(gameBase, player);
    if (!prog) return fallback;
    void* pVars = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(prog) + 0xD0);
    if (!IsReadablePtr(pVars, 0x10)) return fallback;
    void** arr = *reinterpret_cast<void***>(pVars);
    if (!IsReadablePtr(arr, (statId + 1) * sizeof(void*))) return fallback;
    void* entry = arr[statId];
    if (!IsReadablePtr(entry, 0x10)) return fallback;
    float v = *reinterpret_cast<float*>(reinterpret_cast<uint8_t*>(entry) + 0x08);
    return std::isfinite(v) ? v : fallback;
}

// 严格镜像 gamedll+0x006FD53A..0x006FD598：按武器真实 ItemType 返回当前传奇近战倍率 (1.0f..2.0f+)
static float GetWeaponLegendDisplayMul(uintptr_t gameBase, void* player, void* desc) {
    if (!player || !IsReadablePtr(desc, 0x10)) return 1.0f;
    void** vtbl = *reinterpret_cast<void***>(desc);
    if (!IsReadablePtr(vtbl, 0x1C8) || !IsValidPtr(vtbl[0x1C0 / 8])) return 1.0f;
    using FnGetItemType = int(__fastcall*)(void*);
    int itemType = reinterpret_cast<FnGetItemType>(vtbl[0x1C0 / 8])(desc);

    uint32_t statId = 0;
    if (itemType == 0x0C || itemType == 0x0D) {
        statId = 0x083; // LegendSkillOneHandedDamageMul (Knife / Stick)
    } else if (itemType == 0x0F || itemType == 0x10 || itemType == 0x11) {
        statId = 0x084; // LegendSkillTwoHandedDamageMul (DMC5_Yamato = 0x10 TwoHandedCloseStick!)
    } else {
        return 1.0f;
    }
    float bonus = ReadPlayerVarFloat(gameBase, player, statId, 0.0f);
    return std::clamp(1.0f + bonus, 1.0f, 10.0f);
}

// 1) Hook_ItemDesc_GetDamage: 抵消 0x006FD598 背包面板乘算
float __fastcall Hook_ItemDesc_GetDamage(void* desc) {
    if (IsYamatoDesc(desc)) {
        float targetBody = YamatoProgression::GetCurrentBodyDamage();
        void* player = GetLocalPlayer();
        float legendMul = GetWeaponLegendDisplayMul(g_gameBase, player, desc);
        return std::max(1.0f, targetBody / legendMul);
    }
    return g_detItemGetDamage.Original<FnItemGetDamage>()(desc);
}

// 2) Hook_PlayerDI_GetMeleeDamage: 管线 ②/④ 直接锁死到 targetBody，彻底屏蔽原版传奇与难度/技能叠乘
float __fastcall Hook_PlayerDI_GetMeleeDamage(void* player, float baseDmg, void* weapon, void* unk3, float unk4) {
    if (player && player == GetLocalPlayer() && IsYamatoDesc(weapon)) {
        // 注：若需保留原版狂暴/药水外增益可另议；按规范 §2.1 严格锁死为独立面板伤害：
        return YamatoProgression::GetCurrentBodyDamage();
    }
    return g_detMeleeDmg.Original<FnGetMeleeDamage>()(player, baseDmg, weapon, unk3, unk4);
}

// 3) ApplyCustomCutToEnemy 内部 dmgMul 计算（替换原 yamato_combat.cpp:1148-1155）
//    关键：区分 [wmc+0x110] == 0x11（走 GetMeleeDamage）与 != 0x11（不乘 legendMul）
bool isAtk17 = (IsReadablePtr(wmc, 0x118) &&
                *reinterpret_cast<int32_t*>(reinterpret_cast<uint8_t*>(wmc) + 0x110) == 0x11);
float targetBody = YamatoProgression::GetCurrentBodyDamage();
float legendMul  = GetWeaponLegendDisplayMul(g_gameBase, player, equippedDesc);
float rawPanel   = std::max(1.0f, targetBody / legendMul);

float mulToPass = 1.0f;
if (fixedDamageMode) {
    // 幻影剑等绝对固定伤害：Lv.1(8) / Lv.12(9000) = 0.000889 -> 下限必须 1e-4f，禁止用 0.02f！
    float denom = isAtk17 ? std::max(1.0f, targetBody) : rawPanel;
    mulToPass = std::clamp(fixedDamageVal / denom, 1e-4f, 100.0f);
} else {
    // 刀体招式（普攻/连段/JC/JJC/次元斩）：!isAtk17 时乘回 legendMul 抵消 Hook_ItemDesc_GetDamage 除法
    mulToPass = isAtk17 ? dmgMultiplier : (dmgMultiplier * legendMul);
    mulToPass = std::clamp(mulToPass, 1e-4f, 100.0f);
}
```

---

## 3. 敌人 AI 类型精确分类体系（覆盖全部红/紫魂档位与 Boss）

### 3.1 ⚠️ 重大布局实证：`CAI` / `HumanAI` 多重继承基址（`+0x00` / `+0x18` / `+0x28`）

反汇编 `HumanAI` 全量 RTTI COL 表（`gamedll+0x0151D1C0` / `0x0151E360` / `0x0151E600`）、`engine!CRTTIFieldStringNativeScript::Get`（`engine+0x0041A000`）、`CAI` 构造函数（`gamedll+0x0017737B`）与 `HumanAI` 构造函数（`gamedll+0x005DAE76`）**100% 实证**：

| 子对象偏移（相对于 `enemy = CAI*`） | 实际类型 | 用途 |
|---|---|---|
| `enemy + 0x00` | `CAI` / `HumanAI` 主对象 | 模组数组 `+0xC18`、缓存模块指针 `+0xCE8..+0xDB8`、`vcall[+0x148]` (`GetMaxHealth`) |
| `enemy + 0x18` | `IModelObject` / `IControlObject` | `GetMeshName`：`*(const char**)(*(uintptr_t*)(enemy + 0x18 + 0x08) + 0x3D0)`（`engine+0x001421CB`）；骨骼/位置虚函数 |
| **`enemy + 0x28`** | **`CRTTIObject` / `IGSObject`** | **`CRTTIObject::GetScriptRTTIObject()` 返回 `enemy + 0x28`！所有 RTTI 字段偏移都从 `enemy + 0x28` 起算！** |

因此，`CAI` / `HumanAI` 的全部关键运行时分类字段（零分配、O(1) 直读）精确偏移如下：

| 逻辑名 | RTTI 注册偏移（基于 `+0x28`） | **相对 `enemy (CAI*)` 真实偏移** | 类型 | 构造/使用实证 |
|---|---:|---:|---|---|
| **`m_CustomDataPreset`** | `+0xAF0` | **`enemy + 0xB18`** | `TtlString` (`{const char* ptr; uint32_t len; uint32_t cap;}`) | `CAI` ctor `0x17737B` 清零 `[rbx+0xB18..0xB27]`；`0x18D756` 读 `[r12+0xAF0]`（`r12 = enemy+0x28`） |
| **`m_ModulesPreset`** | `+0xB00` | **`enemy + 0xB28`** | `TtlString` | `CAI` ctor `0x177389` 清零 `[rbx+0xB28..0xB37]` |
| **`m_MeshName`（预设名）** | `+0xBB0` | **`enemy + 0xBD8`** | `TtlString` | `0x18CF38` 传给 `IModelObject::SetMeshName` |
| **`m_SkinName`** | `+0xBC0` | **`enemy + 0xBE8`** | `TtlString` | `0x18D665` 传给 `IModelObject::SetSkinName`（如 `"Holler"`、`"beelzebufo"`） |
| **`m_CustomLootTypeString`** | `+0x1818`（仅 `HumanAI` 及子类） | **`enemy + 0x1840`** | `TtlString` | `HumanAI` ctor `0x5DAE76` 清零 `[rbx+0x1840..0x184F]`（如 `"Volatile_Super"`、`"Ultra_Bundle_Holler"`、`"Ultra_Bundle_Behemoth"`、`"Ultra_Bundle_Thor"`、`"Ultra_Bundle_Beelzebufo"`） |
| **`AIDataModule*`** | — | **`*(void**)(enemy + 0xD60)`** | `void*`（模块索引 `0x25`） | `0x18C515..0x18C537` 先读 `[r14+0xD60]`，空则调 `CAI::GetModule(r14, 0x25)` |
| **`EAIHudType`** | — | **`*(int32_t*)(aiData + 0x33C)`** | `int32_t` (`1..16`) | `0x18C53C..0x18C560` 跳表 `0x18C880` 完整解码如下 |
| **模块缓存指针（O(1) 判非空）** | — | `+0xCE8` (`0x16` Health)、`+0xD40` (`0x21` **PrimeVolatileModule**)、`+0xD58` (`0x24` **HumanLogicModule**)、`+0xD78` (`0x28` VolatileChase)、`+0xD80` (`0x29` **VolatileModule**)、`+0xD90` (`0x2B` **ArmoredCollisionReaction**)、`+0xDB8` (`0x30` VolatileAlarming) | `void*` | 缓存表起始 `enemy + 0xC38 + moduleIdx * 8`；`CAI::GetModule` (`0x185490`) 查 `(*(void***)(*(void**)(enemy + 0xC18)))[moduleIdx]` |
| **运行时模型名 `MeshName`** | — | `*(const char**)(*(uintptr_t*)(enemy + 0x20) + 0x3D0)` | `const char*` | `engine!IModelObject::GetMeshName` (`engine+0x1421CB`) |
| **`MaxHP`** | — | 优先查 `g_enemyTrueMaxHp[enemy]`（`Hook_HudEnemyHp_Update` 缓存），兜底 `enemy->vcall[+0x148](enemy, -1)` | `float` | `yamato_combat.cpp:4329` + `dl1-hp-damage-numbers` 已实证 |

### 3.2 `EAIHudType`（`*(int32_t*)(*(void**)(enemy + 0xD60) + 0x33C)`）完整 1..16 解码表

由 `gamedll+0x0018C53C` 跳转表 `0x0018C880` 精确解出：

| 值 | 引擎 `&Hud_*` 名称 | 对应敌人大类 |
|---:|---|---|
| `1` (`0x01`) | `ZombieThug` | 暴徒 / Goon（含全部 Goon 变体） |
| `3` (`0x03`) | `ZombieSuicider` | 自爆丧尸 / Bomber |
| `5` (`0x05`) | `ZombieVolatile` | 夜魔 / Alpha 夜魔（Volatile 全系） |
| `8` (`0x08`) | `ZombieSuicideBomber` | 奔跑自爆丧尸 / Running Bomber |
| `11` (`0x0B`) | `ZombieArmored` | 破坏者 / Demolisher 全系（普通/精英/巨无霸） |
| `12` (`0x0C`) | `ZombieSpitter` | 蟾蜍 / Toad / Spitter（含 Beelzebufo） |
| `13` (`0x0D`) | `ZombieCaster` | 远程毒雾/特殊施法类 |
| `14` (`0x0E`) | `ZombieScreamer` | 尖啸者 / Screamer |
| `16` (`0x10`) | `HiveBrood` | 巢穴幼体 |
| `0` 或其余未命中值 | （无特殊 HUD 图标） | 撕咬者 Biter、狂暴者 Viral、人类敌人、**狂奔者 Bolter (`Prime`)** |

> **⚠️ 重要命名陷阱（已从 `Data0.pak` 与 `DataDLC17_0.pak` 实证）**：
> - DL1 引擎内部把 **狂奔者（Bolter）** 命名为 **`Prime`**（`m_CustomDataPreset` 为 `prime` / `prime_night` / `prime_night_ot` / `prime_winter` / `prime_stadium` / `prime_wast`，`m_ModulesPreset = "prime"`，同时挂载 `PrimeVolatileModule` 或 `m_CustomDataPreset` 以 `prime` 开头）！
> - **Alpha 夜魔（精英蓝黑夜魔）** 引擎内部命名为 **`volatile_super`**（`m_CustomDataPreset = "volatile_super"`，`m_CustomLootTypeString = "Volatile_Super"`，`night_spawn_presets.scr` 标注 `MinStatusLevel(12)`），**千万不要**把 `Prime` 当成 Alpha 夜魔！
> - **信徒 DLC “自然怪胎 / Freaks of Nature”**（Holler、Behemoth、Thor、Beelzebufo 等）在 `DataDLC17_0.pak` 中具备三重强特征：`m_CustomDataPreset` 含 `_ultra`（如 `armored_hard_wasteland_ultra`、`thug_armed_hard_wasteland_ultra`、`spitter_ultra`、`anim_set_c_wasteland_ultra`、`infected_humanity_wasteland_ultra`），且 `m_CustomLootTypeString` 以 `Ultra_Bundle_` 开头（`Ultra_Bundle_Holler`、`Ultra_Bundle_Behemoth`、`Ultra_Bundle_Thor`、`Ultra_Bundle_Beelzebufo`），以及 `m_SkinName` 分别为 `Holler`、`beelzebufo` 等。
> - **关于“死囚中士 / Sergeant Deathrow”**：`Data0.pak` / `DataDLC17_0.pak` 的预设脚本中未出现英文名 `deathrow` 字面量（该名称位于本地化字符串表）；其在 `humanai.pre` / 任务脚本中对应高阶精英破坏者预设（如 `armored_hard_arena` / `armored_hard_stadium` / `armored_hard_zombie_hunt` / `armored_hard_wasteland_special` / `armored_tough` / `armored_prison`，且具备显著高于普通破坏者的 `MaxHP`）。因此分类规则采用 **预设名精确白名单 + `m_CustomLootTypeString` + `MaxHP` 双保险**，实测覆盖所有本篇与信徒变体（并附 1 行实机日志探针用于现场复核特殊任务怪的 `preset`/`loot`/`maxHP`）。

### 3.3 精确分类优先级规则（对应规范 §3.3 红魂表 & §3.4 紫魂表）

按从**最特化 → 最泛化**的严格顺序判定（先判紫魂高价值/Boss 细类，再判特殊感染者/人类，最后兜底普通丧尸）：

| 优先级 | 目标类别 | 精确判定条件（基于 `hudType`、`preset = m_CustomDataPreset`、`modPreset = m_ModulesPreset`、`loot = m_CustomLootTypeString`、`skin = m_SkinName`、`mesh`、`maxHP`） | 基础红魂 (`Lv.1`) | 紫魂掉落（仅粉碎者系） |
|---:|---|---|---:|---:|
| 1 | **剧情 / 悬赏非粉碎者 Boss**（塔希尔、水厂/博物馆 Boss、非粉碎者自然怪胎如 Beelzebufo / Thor） | 非粉碎者家族 **且**（`preset` 含 `tahir` / `_boss` / `bossfight_` / `_ultra`；或 `loot` 以 `Ultra_Bundle_` 开头） | **`2,000`** | `0` |
| 2 | **畸怪 / 巨型粉碎者**（《信徒》Holler / Behemoth / David & Goliath） | (`hudType == 11` 或 `preset` 以 `armored` 开头或 `[enemy+0xD90] != 0`) **且**（`preset` 含 `_ultra` / `zombie_hunt` 或 `loot` 含 `Ultra_Bundle_` / `Holler` / `Behemoth` 或 `skin` 含 `holler` 或 `maxHP >= 12000.0f`） | **`2,000`** | **`3`** |
| 3 | **精英粉碎者**（警长死囚 / 竞技场 / 体育馆 / 监狱 / 高血变体） | 同上属于粉碎者家族 **且**（`preset` 含 `arena` / `stadium` / `random_ram` / `tough` / `prison` / `_special` / `radioboy` / `electrician` 或 `maxHP >= 5500.0f`） | **`2,000`** | **`2`** |
| 4 | **普通粉碎者**（Demolisher） | 其余粉碎者家族（`hudType == 11` 或 `preset` 以 `armored` 开头，如 `armored`、`armored_hard`、`armored_stationary`、`armored_contact`、`armored_hard_wasteland`） | **`1,000`** | **`1`** |
| 5 | **阿尔法蓝夜魔**（Alpha Volatile / 终章特殊夜魔） | (`hudType == 5` 或 `preset` 以 `volatile` 开头或 `[enemy+0xD80] != 0`) **且**（`preset` 含 `volatile_super` / `wasteland_final` 或 `loot` 含 `Volatile_Super` 或 `mesh` 含 `volatile_super` / `volatile_alpha`） | **`1,500`** | `0` |
| 6 | **普通夜魔**（Volatile） | 其余夜魔家族（`hudType == 5` 或 `preset` 以 `volatile` 开头，如 `volatile`、`volatile_no_jump`、`volatile_wast` 等） | **`600`** | `0` |
| 7 | **奔逃者**（Bolter = 引擎 `Prime`） | `preset` 以 `prime` 开头（`prime` / `prime_night` / `prime_night_ot` / `prime_winter` / `prime_stadium` / `prime_wast`）或 `modPreset == "prime"` 或 `mesh` 含 `bolter` / `prime` | **`250`** | `0` |
| 8 | **大锤暴徒**（Goon：普通 vs 高阶） | `hudType == 1` 或 `preset` 以 `thug` 开头。高阶变体（`preset` 含 `hard` / `gaas2` / `special` 或 `maxHP >= 3500.0f`）给 **`500`**，普通给 **`350`** | **`350` / `500`** | `0` |
| 9 | **毒液怪 / 蟾蜍**（Toad / Spitter） | `hudType == 12` 或 `preset` 以 `spitter` 开头或 `modPreset == "8"` | **`100`** | `0` |
| 10 | **尖叫者**（Screamer） | `hudType == 14` 或 `preset` 含 `screamer` | **`80`** | `0` |
| 11 | **自爆者**（Bomber / Suicider） | `hudType == 3` 或 `hudType == 8` 或 `preset` 含 `suicider` 或 `modPreset == "2"` / `"11"` | **`60`** | `0` |
| 12 | **人类精英 / 赖斯帮头领 / 重甲人类** | (`[enemy+0xD58] != 0` `HumanLogicModule` 或 `preset` 含 `melee_fighter` / `shooter`) **且**（`preset` 含 `hard` / `armored` / `armor` / `vest` / `heavy` / `headhunter` / `ghost` 或 `maxHP >= 600.0f`） | **`180`** | `0` |
| 13 | **普通人类敌兵（HMF / 赖斯帮近战与枪手）** | 其余人类敌兵（`[enemy+0xD58] != 0` 或 `preset` 含 `melee_fighter` / `shooter` / `bandit` / `rais`） | **`90`** | `0` |
| 14 | **狂暴者**（Viral） | `preset` 含 `infected_humanity` / `viral` 或 `modPreset == "infected_humanity"` | **`75`** | `0` |
| 15 | **重甲 / 高阶撕咬者**（警察/军装/高阶 Biter） | 其余丧尸且 `maxHP >= 500.0f`（含 `biter_policeman`、`military` 等） | **`40`** | `0` |
| 16 | **普通撕咬者**（低阶 Biter 兜底） | 其余任意 `maxHP < 500.0f` 敌对 AI | **`25`** | `0` |

### 3.4 可直接落地的安全读取辅助函数（零分配）

```cpp
// 安全读取固定偏移处的 TtlString（避免非 HumanAI 越界或未初始化指针）
static const char* SafeReadTtlStringAt(void* baseObj, size_t offset, uint32_t* outLen = nullptr) {
    if (!IsReadablePtr(baseObj, offset + 0x10)) return "";
    auto* s = reinterpret_cast<const TtlString*>(reinterpret_cast<const uint8_t*>(baseObj) + offset);
    if (!s->ptr || s->len == 0 || s->len > 256 || s->cap < s->len || s->cap > 4096) return "";
    if (!IsReadablePtr(s->ptr, s->len + 1)) return "";
    if (outLen) *outLen = s->len;
    return s->ptr;
}

static const char* SafeReadMeshName(void* enemy) {
    if (!IsReadablePtr(enemy, 0x28)) return "";
    uintptr_t inner = *reinterpret_cast<uintptr_t*>(reinterpret_cast<uint8_t*>(enemy) + 0x20); // (enemy+0x18)+0x08
    if (!IsReadablePtr(reinterpret_cast<void*>(inner), 0x3D8)) return "";
    const char* name = *reinterpret_cast<const char**>(inner + 0x3D0);
    return (name && IsReadablePtr(name, 2)) ? name : "";
}

static int32_t SafeReadEAIHudType(void* enemy) {
    if (!IsReadablePtr(enemy, 0xD68)) return 0;
    void* aiData = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(enemy) + 0xD60); // AIDataModule (idx 0x25)
    if (!IsReadablePtr(aiData, 0x340)) return 0;
    int32_t t = *reinterpret_cast<int32_t*>(reinterpret_cast<uint8_t*>(aiData) + 0x33C);
    return (t >= 0 && t <= 32) ? t : 0;
}

static bool SafeHasAIModule(void* enemy, size_t cachedSlotOffset) {
    if (!IsReadablePtr(enemy, cachedSlotOffset + 8)) return false;
    void* mod = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(enemy) + cachedSlotOffset);
    return IsValidPtr(mod);
}

// 关键偏移一览：
//   m_CustomDataPreset     = enemy + 0x0B18  (CAI)
//   m_ModulesPreset        = enemy + 0x0B28  (CAI)
//   m_SkinName             = enemy + 0x0BE8  (CAI)
//   m_CustomLootTypeString = enemy + 0x1840  (HumanAI 及子类；SafeReadTtlStringAt 内含长度/容量校验)
//   HumanLogicModule       = enemy + 0x0D58  (idx 0x24)
//   AIDataModule           = enemy + 0x0D60  (idx 0x25)
//   VolatileModule         = enemy + 0x0D80  (idx 0x29)
//   ArmoredCollisionModule = enemy + 0x0D90  (idx 0x2B)
```

> **1 行实机核验日志探针**（用于首次测试确认特殊任务 Boss / 死囚中士 / 自然怪胎的精确运行时字段）：
> ```cpp
> LogMsg("EnemyKillProbe: ptr=%p hud=%d preset='%s' mod='%s' loot='%s' skin='%s' mesh='%s' maxHP=%.0f",
>        enemy, hudType, preset, modPreset, lootStr, skinStr, meshName, maxHP);
> ```

---

## 4. 阎魔刀专属击杀归因（`<= 0.25s` 严格窗口，零误判）

### 4.1 引擎伤害事件与 `SDamageInfo` 实证

1. **所有武器/技能/陷阱/车辆伤害的统一入口**：`engine_x64_rwdi.dll!IControlObject::TakeDamage`（RVA **`0x0013E310`**）。
   - 验证过的 17 字节函数头（与 `dl1-hp-damage-numbers/src/game_hooks.cpp` 链式共存，且 `yamato_combat.cpp:163` 已预留 `ChainDetour64 g_detTakeDamage`）：
     `40 57 48 83 EC 20 48 8B 41 08 48 8B F9 48 8B 48 40`（`push rdi; sub rsp, 0x20; mov rax, [rcx+8]; mov rdi, rcx; mov rcx, [rax+0x40]`）。
   - 原型：`void __fastcall IControlObject::TakeDamage(void* controlObj, void* dmgInfo)`（其中 `controlObj = enemy + 0x18`，与 `dl1-hp-damage-numbers` 的 `ResolveEnemyFromControlObj` 完全兼容）。
2. **`SDamageInfo` 结构体精确布局**（总长 `0xA8`，vtable `gamedll+0x01443F38`，由 `0x00C4EC00..0x00C4ECD5` 与 `0x00278E30` 完整反汇编验证）：
   - `+0x08` (`void*`)：`m_AttackerGSObj` — 本地玩家攻击时严格等于 **`(uint8_t*)localPlayer + 0x28`**（`0x00C4EC20`、`0x00DB6932` 双处验证）。
   - `+0x10` (`void*`)：`m_TargetGSObj` — 由 `IControlObject::TakeDamage` 在 `engine+0x13E385` 填入。
   - `+0x18` (`float`)：`m_Damage`；`+0x1C` (`float`)：`m_Force`。
   - `+0x20..+0x28` (`Vec3`)：`m_HitPos`；`+0x2C..+0x34` (`Vec3`)：`m_HitDir`。
   - `+0x38` (`int32_t`)：`m_HitElementId`。
   - `+0x3C` (`int32_t`)：`m_DamageType`（已从 `Data0.pak` `data/enums/damage_type.def` 核对）：
     - 阎魔刀发出的伤害类型仅有 **`1 = Cut`** 与 **`20 = Push`**（`ApplyCustomCutToEnemy` 两段式受击）。
     - 明确排除的外部/非阎魔刀伤害类型：`2=Bullet`（枪械）、`3/4=Blast`（爆炸/手雷）、`6/11/23=Heat/Fire/Fuel`（燃烧瓶/火）、`7/8/21=Collision/WallHit`（撞墙/坠落）、`16=Arrow`（弓弩）、`29=SuiciderBlast`、`34=CarHit`、`66=PvpSpikes`（尖刺）、`72..77=Buggy*`（越野车全系）。
   - `+0x48` (`int32_t`)：`m_WeaponItemId`（`0x00C4ECC4` 验证：`[rbp-0x78]` = `[rsp+0x88]` = `SDamageInfo + 0x48`）。

### 4.2 零误判、防崩溃、防重复发魂的双层归因架构

由于 `Hook_WMC_SetupHitWindow` 已关闭原版射线挥砍，**阎魔刀的普攻连段、居合、次元斩（JC/JJC/Void Slash）、全部幻影剑（普通/环绕/连射/剑雨/重雨）100% 经过 `ApplyCustomCutToEnemy`**！因此采用**“上下文标记 + 0.25s 归因表 + `TakeDamage` 即时结算 + 死亡去重集合”**四步闭环：

1. **记录归因（严格仅在阎魔刀路径）**：
   - 在 `ApplyCustomCutToEnemy` 调 `g_fnApplyShockwaveHit` 前设置线程内作用域标记 `g_inYamatoCustomCut = true`（退出置 `false`），并在命中前后登记：`g_yamatoAttrib[enemy] = { nowSec, cachedEnemyType, cachedMaxHP }`。
   - **严禁**把仅“被锁定”或“仅做推力 0 伤”但非阎魔刀出伤的敌人写进归因表。
2. **启用 `Hook_TakeDamage`（挂在 `engine+0x0013E310`，复用已声明的 `g_detTakeDamage`）**：
   - **调用 `orig(controlObj, dmgInfo)` 前**：解析 `enemy`、`hpBefore`、`maxHP`、`wasDeadBefore = (hpBefore <= 0.0f)`，同时快照本次 `dmgInfo` 的 `attackerGSObj` 和 `damageType`。
   - **调用 `orig(controlObj, dmgInfo)`**。
   - **调用 `orig` 后立即判定**：读取 `hpAfter`（及 `IsDead` 状态）。若 `!wasDeadBefore && hpAfter <= 0.0f`（敌人在本次 `TakeDamage` 中刚死亡）：
     - **情况 A（同步击杀 — 99% 场景，含普攻/JC/JJC/幻影剑直接打死）**：`g_inYamatoCustomCut == true` → **立刻归因为阎魔刀击杀**！
     - **情况 B（0.25s 滞后击杀 — 如刚被阎魔刀斩出断肢/流血帧延迟 1~2 帧咽气，或原版近战回退挥砍）**：
       - 若非 `g_inYamatoCustomCut`，必须**先排除明确的外源最后一击**：
         - 如果 `damageType` 属于明确排除类（`2` 子弹、`3/4` 爆炸、`6/11/23` 火/燃烧瓶、`16` 弓箭、`29` 自爆、`34` 车撞、`66` 尖刺、`72..77` 越野车），**立刻从 `g_yamatoAttrib` 清除该敌人并拒绝发魂**（哪怕 0.1s 前刚砍过，最后死于尖刺/炸药/越野车/燃烧瓶也不给魂！）；
         - 如果 `attackerGSObj != nullptr && attackerGSObj != (uint8_t*)localPlayer + 0x28`（NPC/队友最后一击），**立刻清除并拒绝发魂**；
       - 仅当 `nowSec - rec.lastYamatoHitSec <= 0.25` 且未触发上述排除项时，才归因为阎魔刀击杀！
   - **单实体唯一结算锁（防多段斩/鞭尸重复发魂）**：维护 `std::unordered_map<uintptr_t, double> g_awardedDeadEnemies`（按 `enemy` 指针记录发魂时间，冷却窗口 ≥ 10 秒，超时或超过 512 条清理旧项）。注意：**仅当 `enemy` 确认为活体且首次掉到 `<= 0` 时发魂，且若同一指针重新分配给新生成活怪且距离上次结算 > 10s（或 `hpBefore > 1.0f` 满血复活）才允许重入**——稳妥做法是在 `ApplyCustomCutToEnemy` 发现某 `enemy` 的 `hpBefore > 0.5f * maxHP` 且已在 `g_awardedDeadEnemies` 超过 2.0s 时擦除旧记录（处理堆地址复用），同时短于 2.0s 内严禁重复发魂。
3. **兜底轮询（针对极端不触发第二次 `TakeDamage` 的斩首/布娃娃瞬死）**：
   - 在 `TickCombatFrame()` 主线程每帧扫描 `g_yamatoAttrib` 中 `nowSec - rec.lastYamatoHitSec <= 0.25` 的条目：若目标已 `IsDead`（`hp <= 0.0f`）且不在 `g_awardedDeadEnemies`，补发一次并记入 `g_awardedDeadEnemies`；超过 `0.25s` 自动过期移除。
   - **安全铁律**：扫描 `g_yamatoAttrib` 时，若 `enemy` 不在当前帧引擎活体/受击表且未通过 `IsReadablePtr(enemy, 0xD68)`，直接丢弃，严禁解引用可能已销毁的悬空指针！（在 `ApplyCustomCutToEnemy` 写入 `g_yamatoAttrib` 时就把分类结果 `EnemyOrbClass`、`redBase`、`purpleDrops` 预计算并缓存到 `rec` 里，这样就算敌人死亡瞬间内部模块已解绑，结算时也**零指针解引用、100% 不崩溃**！）

---

## 5. `CMenuLevel` ESC 暂停主界面、过场/对话/睡眠门禁与 `WndProc`/DirectInput 隔离

### 5.1 `CMenuLevel`（`gamedll+0x01C16470`）精确字段与 `MenuInGame.xui` 静态全局 ID

> **无需硬编码任何猜测的屏幕 ID！** 反汇编 `CMenuLevel` 屏幕注册函数（`gamedll+0x011FED53..0x011FFD00`）证实：DL1 在初始化时通过 `0x01225A60` 注册每个 `.xui` 界面，并把返回的运行时 `int32_t screenId` **写入固定的静态全局变量**！

| 界面 `.xui` | 静态 `int32_t` 全局 RVA（`gamedll`） | 写入点 RVA | 用途 / 是否应显示「阎魔刀升级」入口 |
|---|---:|---:|---|
| **`MenuInGame.xui`（ESC 暂停主界面）** | **`0x01BA7740`** | `0x11FFCD9`（且在 `0x7D55B0` / `0x1201F75` / `0x1202AD0` 被读取） | **✅ 唯一允许显示入口的页面** |
| `MenuMain.xui`（标题主菜单） | `0x01BA76A4` | `0x11FEE16` | ❌ 标题界面 |
| `MenuIngameDialog.xui` | `0x01BA7750` | — | ❌ 弹窗确认框 |
| `MenuOptionsIngame.xui` | `0x01BA7718` | — | ❌ 选项子菜单 |
| `MenuOptionsVideoIngame.xui` | `0x01BA7704` | — | ❌ 视频设置 |
| `MenuOptionsControls.xui` | `0x01BA7708` | — | ❌ 控制设置 |
| `MenuOptionsAudio.xui` | `0x01BA7710` | — | ❌ 音频设置 |
| `MenuOptionsControlsKeyboard.xui` | `0x01BA7700` | — | ❌ 键位设置 |
| `MenuOptionsControlsGamepad.xui` | `0x01BA76FC` | — | ❌ 手柄设置 |
| `MenuInventory.xui` | `0x01BA61DC` | — | ❌ 背包（I / Tab） |
| `MenuMap.xui` | `0x01BA61C4` | — | ❌ 地图（M） |
| `MenuSkills.xui` | `0x01BA61CC` | — | ❌ 技能树 |
| `MenuQuestLog.xui` | `0x01BA61D0` | — | ❌ 任务日志 |
| `MenuShop.xui` | `0x01BA61C0` | — | ❌ 商店 |
| `MenuCraftItem.xui` | `0x01BA6144` | — | ❌ 制作台 |
| `MenuBlueprintDevelopment.xui` | `0x01BA6140` | — | ❌ 蓝图 |
| `MenuStorage.xui` | `0x01BA61E8` | — | ❌ 储藏箱 |
| `MenuInGameLobby.xui` | `0x01BA61A8` | — | ❌ 联机大厅 |
| `MenuExtrasIngame.xui` | `0x01BA61AC` | — | ❌ 额外内容 |
| `MenuCreditsIngame.xui` | `0x01BA774C` | — | ❌ 制作人员 |

**`CMenuLevel`（`void* ml = *(void**)(gamedll + 0x01C16470)`）运行时字段**（与 [20261204-fix-cmenulevel-menu-probe.md](file:///f:/DL1-ModDev/mods/dl1-dmc5-yamato/.agents/notes/20261204-fix-cmenulevel-menu-probe.md) 完全吻合）：
- `+0xA8C` (`int32_t`)：`EMenuState`（`0 = Closed`，`1 = Opening`，`2 = Closing`，`3 = Open`，`4 = OpenOverlay`）
- `+0xA98` (`int32_t`)：`m_activeMenuScreenId`（当前栈顶主屏幕 ID，无界面时 `-1`）
- `+0xAA0` (`int32_t`)：`m_overlayMenuScreenId`（确认弹窗/覆盖层 ID，无弹窗时 `-1`）
- `+0xAA4` (`int32_t`)：`m_menuMode`
- `+0xB78` (`uint8_t`)：菜单输入屏蔽位掩码（`bit 0 = 0x01` 控制 `vcall[+0x9A0]()`，见 §5.4）

**精确判定 ESC 暂停主界面（`IsEscPauseMainPage`）**：
```cpp
constexpr uintptr_t RVA_GAME_GLOBAL_MENULEVEL       = 0x01C16470;
constexpr uintptr_t RVA_GAME_SCREENID_MENU_INGAME   = 0x01BA7740; // MenuInGame.xui
constexpr uintptr_t RVA_GAME_SCREENID_MENU_MAIN     = 0x01BA76A4; // MenuMain.xui

static bool ProbeEscPauseMainPage(uintptr_t gameBase, int screenIdOverride,
                                  int& outState, int& outActive, int& outOverlay, int& outMode) {
    outState = 0; outActive = -1; outOverlay = -1; outMode = 0;
    if (!gameBase) return false;
    void* ml = *reinterpret_cast<void**>(gameBase + RVA_GAME_GLOBAL_MENULEVEL);
    if (!IsReadablePtr(ml, 0xAB0)) return false;
    auto* b = reinterpret_cast<const uint8_t*>(ml);
    outState   = *reinterpret_cast<const int32_t*>(b + 0xA8C);
    outActive  = *reinterpret_cast<const int32_t*>(b + 0xA98);
    outOverlay = *reinterpret_cast<const int32_t*>(b + 0xAA0);
    outMode    = *reinterpret_cast<const int32_t*>(b + 0xAA4);

    int32_t expectedId = (screenIdOverride >= 0)
        ? screenIdOverride
        : *reinterpret_cast<const int32_t*>(gameBase + RVA_GAME_SCREENID_MENU_INGAME);

    // 仅当菜单处于打开状态、栈顶正是 MenuInGame.xui 且无覆盖确认弹窗时为 true
    return (outState == 3 || outState == 4) &&
           expectedId >= 0 &&
           outActive == expectedId &&
           outOverlay == -1;
}
```

> **原版 ESC 暂停菜单几何锚点**（来自 `Data0.pak` `data/menu/scr/menuingame.xui`，1280×720 虚拟画布）：
> - `G_MenuGroup`：`Pos = (168, 112)`，`Size = (400, 400)`；左侧标准按钮：`W = 400`，`H = 54`，纵向步进 `54px`。
> - **⚠️ 需实机确认项（`UNKNOWN`）**：`G_MenuGroup` 内部含条件显示按钮（如 `B_RestartChallenge`、`B_DropOut`、`B_OnlineOptions` 在单人/非挑战模式下会被动态隐藏），因此原版暂停菜单底部最后一项（“退出”）的实际像素 Y 坐标随游戏状态动态变化。**推荐做法**：不要硬贴在原版列表正下方，而是按规范 §6.2 贴靠在 `G_MenuGroup` 右侧或独立右上/右下对齐区域（例如基于 `1280×720` 等比缩放的 `x = 168 + 400 + 36` 或原版组下方留安全间距的独立面板），并在实机验证时打印 1 行日志锁定 `expectedId` 与坐标：
> ```cpp
> LogMsg("EscMenuProbe: state=%d active=%d overlay=%d mode=%d menuInGameId=%d menuMainId=%d",
>        state, active, overlay, mode,
>        *(int32_t*)(g_gameBase + 0x01BA7740), *(int32_t*)(g_gameBase + 0x01BA76A4));
> ```

---

### 5.2 过场动画 / NPC 对话 / 睡眠或剧情冻结检测（`inCutsceneOrFreeze`）

反汇编 `gamedll+0x0045CEB0`、`gamedll+0x00475940` 与 HUD 隐藏总门禁 `gamedll+0x00C97640..0x00C976ED` 实证了 DL1 引擎自己用来隐藏 HUD / 检测过场与冻结的全部底层标志：

1. **玩家动作/过场状态枚举（`gamedll+0x0045CEB0..0x0045CEFE`）**：
   - 链：`gGame = *(void**)(gamedll + 0x01C16348)` → `sess = *(void**)(gGame + 0x540)` → `pMgr = *(void**)(sess + 0xB8)` → `player = *(void**)(pMgr + 0x58)`（即 `LocalPlayer`）
   - **`*(int32_t*)(player + 0xCFC) == 0x0B`** → 引擎原生判定为 Cutscene / 锁控剧情态！
2. **当前关卡播片 / 过场名与 `IMovieManager`（`gamedll+0x00475940..0x00475A50`）**：
   - **纯数据快速检测（零虚函数调用）**：`sess = *(void**)(gGame + 0x540)` → **`*(uint32_t*)(sess + 0x7D48) != 0`**（`sess + 0x7D40` 是正在播放的过场/视频名 `TtlString`，长度非零即正在播片！）。
   - **直接调用引擎完整判定函数（含 `IMovieManager` 遍历）**：
     - `ILevel* level = sess->vcall[+0x7A0](sess);`（`0x0045CF0F` 实证）
     - `bool movieActive = reinterpret_cast<bool(__fastcall*)(void*)>(gamedll + 0x00475940)(level);`（或在 `CGameDI*` 上直接调用 `gamedll + 0x0045CEB0(gGame)`，一步同时检查 `player+0xCFC == 0xB` 与 `0x00475940(level)`！）。
3. **HUD 原生隐藏/对话/遮罩门禁（`gamedll+0x00C9767E..0x00C976E7`）**：
   - `void* mgr = *(void**)(gGame + 0xC50);` → `void* sub = *(void**)(mgr + 0x50);` → **`*(uint8_t*)(sub + 0x48) != 0`**（全屏遮罩/黑屏淡入淡出/睡眠转场等）；
   - `void* uiBlk = *(void**)(level + 0xA40);` → **`*(void**)(uiBlk + 0x18) != 0`**（模态 UI/交互阻断）；
   - **`sess->vcall[+0xD48](sess, 1) != 0`**（关卡级 HUD 隐藏/对话锁控状态）。
4. **注意**：`sess->vcall[+0xD48](sess, 1)`、`0x0045CEB0(gGame)` 等必须在**游戏主线程**（`TickCombatFrame()`）调用并把结果布尔值 `inCutsceneOrFreeze` 写入 `RenderFrameSnapshot` 供 `Present` 渲染线程只读消费！**严禁**在 DX11 渲染线程跨线程调用引擎虚函数！

```cpp
constexpr uintptr_t RVA_GAME_GLOBAL_GAMEDI       = 0x01C16348;
constexpr uintptr_t RVA_GAME_IS_IN_CUTSCENE      = 0x0045CEB0; // bool __fastcall (CGameDI*)
constexpr uintptr_t RVA_GAME_IS_MOVIE_PLAYING    = 0x00475940; // bool __fastcall (ILevel*)

// 仅在游戏主线程 TickCombatFrame() 调用！
static bool ProbeCutsceneOrFreezeMainThread(uintptr_t gameBase, void* localPlayer) {
    if (!gameBase) return true;
    void* gGame = *reinterpret_cast<void**>(gameBase + RVA_GAME_GLOBAL_GAMEDI);
    if (!IsReadablePtr(gGame, 0xC60)) return true;

    // 1. 玩家 0xCFC == 0xB (过场/锁控态)
    if (IsReadablePtr(localPlayer, 0xD00)) {
        if (*reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(localPlayer) + 0xCFC) == 0x0B)
            return true;
    }

    // 2. 全屏淡出/睡眠/载入遮罩 ([gGame+0xC50]->+0x50->+0x48 != 0)
    void* fadeMgr = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(gGame) + 0xC50);
    if (IsReadablePtr(fadeMgr, 0x58)) {
        void* fadeSub = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(fadeMgr) + 0x50);
        if (IsReadablePtr(fadeSub, 0x50) && *(reinterpret_cast<const uint8_t*>(fadeSub) + 0x48) != 0)
            return true;
    }

    // 3. 当前会话过场视频串非空 ([sess+0x7D48] != 0) + 引擎原生 IsInCutscene(gGame)
    void* sess = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(gGame) + 0x540);
    if (!IsReadablePtr(sess, 0x7D50)) return true;
    if (*reinterpret_cast<const uint32_t*>(reinterpret_cast<uint8_t*>(sess) + 0x7D48) != 0)
        return true;

    using FnIsInCutscene = bool(__fastcall*)(void*);
    if (reinterpret_cast<FnIsInCutscene>(gameBase + RVA_GAME_IS_IN_CUTSCENE)(gGame))
        return true;

    // 4. 关卡级 HUD 隐藏门禁 (0xC976CF: sess->vcall[+0xD48](sess, true))
    void** sVtbl = *reinterpret_cast<void***>(sess);
    if (IsReadablePtr(sVtbl, 0xD50) && IsValidPtr(sVtbl[0xD48 / 8])) {
        using FnIsHudBlocked = bool(__fastcall*)(void*, bool);
        if (reinterpret_cast<FnIsHudBlocked>(sVtbl[0xD48 / 8])(sess, true))
            return true;
    }

    return false;
}
```

> **需实机复核项（`UNKNOWN`）**：常规 NPC 自由视角对话（如与布雷肯/商人面对面站立交谈，未进入过场动画且玩家仍可小幅转头）是否触发 `sess->vcall[+0xD48](true)` 或 `player+0xCFC == 0xB` 需实机观察一次。1 行日志探针：
> ```cpp
> LogMsg("FreezeProbe: pState=%d fade=%d movieLen=%u cut=%d hudBlk=%d",
>        pState, fadeByte, movieLen, isCut ? 1 : 0, isHudBlk ? 1 : 0);
> ```

---

### 5.3 现有 `Present` / `ResizeBuffers` / `WndProc` 架构现状

核验 [yamato_renderer.cpp](file:///f:/DL1-ModDev/mods/dl1-dmc5-yamato/tools/native/yamato_renderer.cpp#L4580-L4738)：
- 当前仅通过虚拟 D3D11 SwapChain hook 了 **`vtable[8]` (`Present`)** 与 **`vtable[13]` (`ResizeBuffers`)**；
- **当前尚未安装任何 `WndProc` hook**（旧 F9 调试面板仅靠 `GetAsyncKeyState` 轮询，没有鼠标点击拦截）；
- `DXGI_SWAP_CHAIN_DESC sd; sc->GetDesc(&sd);` 可在 `Hook_Present` 首次初始化时拿到主游戏窗口句柄 **`HWND g_gameHwnd = sd.OutputWindow`**（与 `engine!IGame::GethWnd` `engine+0x0023A410` 一致）。

---

### 5.4 ⚠️ 重大输入陷阱：`WndProc` 无法拦截 DirectInput8！必须配合 `ILevel::EnableInputs`

反汇编 `engine_x64_rwdi.dll`（`0x0027E148` `DirectInput8Create`、`0x002809F4`、`0x00280F74`、`0x0029B430`）与 `gamedll_x64_rwdi.dll`（`0x011FCE60`、`0x011FCE90`、`0x0126FC80`、`0x0126FD50`）实证：

1. **为什么单靠 `SetWindowLongPtr(GWLP_WNDPROC)` 不够？**
   - DL1 的 ESC 暂停菜单（`MenuInGame.xui`）底层通过 **DirectInput8** 轮询键盘（`ESC`、`↑/↓`、`Enter`）与鼠标移动/点击！
   - 如果只拦截 `WndProc` 返回 `0`，**鼠标点击和按 `ESC` 仍会通过 DirectInput8 穿透到底层原版暂停菜单**，导致玩家在「阎魔刀升级面板」里点一下升级，背后原版暂停菜单同时触发“继续游戏 / 重启 / 退出”！
2. **引擎原生总开关（零穿透根治方案）**：
   - **`engine_x64_rwdi.dll!ILevel::EnableInputs(ILevel*, bool)`**（RVA **`0x0029B430`**，导出符号 `?EnableInputs@ILevel@@QEAAX_N@Z`）写入 `BYTE [*(void**)(level + 0x8) + 0x7E8]`，引擎 DirectInput/UI 分发中枢（`0x002809F4`、`0x00280F74`）直接检查该字节为 `0` 即**彻底跳过全部键盘/鼠标分发**。
   - **`CMenuLevel` 本身就是 `ILevel` 子类**！`gamedll+0x011FCE60`（`CMenuLevel` vtable `+0x990`）检查 `CMenuLevel::vcall[+0x9A0]()`（`0x007D7D20`：`return (*(uint8_t*)(this + 0xB78) & 1) != 0;`）并调用 `ILevel::EnableInputs(menuLevel, !blocked)`！
   - **`engine_x64_rwdi.dll!ILevel::ClearUIMouseState(ILevel*)`**（RVA **`0x002A02E0`**，导出符号 `?ClearUIMouseState@ILevel@@QEAAXXZ`）用于开/关升级面板瞬间清掉残留鼠标按下状态，避免关闭面板那一下误点原版按钮！
3. **推荐双层输入控制架构（零穿透 + 零死锁保证）**：
   - **第 1 层（`g_upgradeUiOpen == true` 打开二层升级面板期间）**：
     - **主线程（`TickCombatFrame`）** 检测到 `g_upgradeUiOpen` 从 `false → true`（及处于 `true` 期间的每帧保活，防止 `CMenuLevel` 状态迁移把它改回 `true`）：
       1. 调用 `ILevel::ClearUIMouseState(menuLevel)`；
       2. 对 `CMenuLevel` 设置屏蔽位并关输入：`*(uint8_t*)(menuLevel + 0xB78) |= 0x01; ILevel::EnableInputs(menuLevel, false);`（**必须保存进入前的原 `bit0` 值**）。
     - **关闭恢复（铁律：防止菜单锁死！）**：当 `g_upgradeUiOpen` 从 `true → false`，**或** `menuState == 0`（菜单已关），**或** `DLL_PROCESS_DETACH` 卸载时：
       1. 调用 `ILevel::ClearUIMouseState(menuLevel)`；
       2. 恢复 `*(uint8_t*)(menuLevel + 0xB78) &= ~0x01;`（或恢复原值）并调用 `ILevel::EnableInputs(menuLevel, true)`！
   - **第 2 层（`WndProc` Hook，用于接收我们自己 UI 的鼠标点击、悬停、滚轮、`ESC`/`Tab` 关闭，以及拦截 Windows 层点击）**：
     - 在 `Hook_Present` 首次拿到 `g_gameHwnd` 时 `SetWindowLongPtrW(g_gameHwnd, GWLP_WNDPROC, ...)`（卸载时务必还原 `g_origWndProc`）。
     - **当 `g_upgradeUiOpen == true`**：消费全部 `WM_MOUSEMOVE`、`WM_LBUTTONDOWN/UP`、`WM_RBUTTONDOWN/UP`、`WM_MOUSEWHEEL`、`WM_KEYDOWN/UP`（其中 `VK_ESCAPE` 置请求关闭升级面板，**切勿透传给原版菜单以免同时退出 ESC 暂停界面**；支持 `↑/↓/W/S/Enter/Space` 键盘导航）。
     - **当 `g_upgradeUiOpen == false` 且 `isEscPauseMainPage == true`**（一级 ESC 暂停主界面上的「阎魔刀升级」独立入口按钮）：
       - 仅在 `WM_MOUSEMOVE` 记录光标坐标做悬停高亮；
       - 仅当 `WM_LBUTTONDOWN` 命中我们独立入口按钮的矩形时，**消费该点击并置 `g_upgradeUiOpen = true`**（同时因为按钮放在原版 `G_MenuGroup` 外部安全区，即便 DirectInput 收到同一帧鼠标左键，原版按钮区域也不在光标下，不会误触原版按钮！）；
       - 其余区域所有输入 100% 透传给 `CallWindowProcW(g_origWndProc, ...)`。
     - **当 `isEscPauseMainPage == false && g_upgradeUiOpen == false`**（局内战斗 / 读盘 / 标题界面）：`WndProc` 零开销直接透传。

```cpp
// 导出符号动态解析（engine_x64_rwdi.dll，免硬编码 RVA 漂移，RVA 作注释对照）
using FnEnableInputs       = void(__fastcall*)(void* iLevel, bool enable);
using FnClearUIMouseState  = void(__fastcall*)(void* iLevel);

// engine+0x0029B430 : "?EnableInputs@ILevel@@QEAAX_N@Z"
// engine+0x002A02E0 : "?ClearUIMouseState@ILevel@@QEAAXXZ"
static FnEnableInputs      g_fnLevelEnableInputs      = nullptr;
static FnClearUIMouseState g_fnLevelClearUIMouseState = nullptr;

static void InitMenuInputIsolation(HMODULE hEngine) {
    if (!hEngine) return;
    g_fnLevelEnableInputs = reinterpret_cast<FnEnableInputs>(
        GetProcAddress(hEngine, "?EnableInputs@ILevel@@QEAAX_N@Z"));
    g_fnLevelClearUIMouseState = reinterpret_cast<FnClearUIMouseState>(
        GetProcAddress(hEngine, "?ClearUIMouseState@ILevel@@QEAAXXZ"));
}

// 仅在游戏主线程调用（TickCombatFrame）；始终确保离开时必定还原！
static void SyncMenuInputBlockMainThread(uintptr_t gameBase, bool wantBlock) {
    static bool s_isBlocking = false;
    if (!gameBase || !g_fnLevelEnableInputs) return;
    void* ml = *reinterpret_cast<void**>(gameBase + RVA_GAME_GLOBAL_MENULEVEL);
    if (!IsReadablePtr(ml, 0xB80)) {
        s_isBlocking = false;
        return;
    }
    auto* maskPtr = reinterpret_cast<uint8_t*>(ml) + 0xB78;

    if (wantBlock) {
        if (!s_isBlocking) {
            if (g_fnLevelClearUIMouseState) g_fnLevelClearUIMouseState(ml);
            s_isBlocking = true;
        }
        *maskPtr |= 0x01;
        g_fnLevelEnableInputs(ml, false);
    } else if (s_isBlocking) {
        *maskPtr &= ~static_cast<uint8_t>(0x01);
        if (g_fnLevelClearUIMouseState) g_fnLevelClearUIMouseState(ml);
        g_fnLevelEnableInputs(ml, true);
        s_isBlocking = false;
    }
}
```

> **光标可见性提示（给 `@ui-renderer`）**：进入 `MenuInGame.xui` 时 DL1 已显示鼠标指针（可能是系统光标或 XUI 自绘光标）。若开启 `ILevel::EnableInputs(menuLevel, false)` 后原版 XUI 光标停止跟随鼠标移动，升级面板开启期间可直接用 `WM_MOUSEMOVE` 坐标在 DX11 上自绘一枚轻量红/紫主题尖晶光标（或在打开时确保系统光标可见），彻底消除双光标或静止光标问题！

---

## 6. 汇总速查表 & 实机待确认清单（`UNKNOWN`）

### 6.1 全量已静态实证地址/偏移一览

| 模块 / 对象 | 符号或含义 | 偏移 / RVA | 状态 |
|---|---|---|---:|
| `gamedll` | `g_LocalPlayerProgress` (`PlayerProgress*`) | `+0x01C122C8` | ✅ 已实证 |
| `gamedll` | `g_GameDI` (`CGameDI*`) | `+0x01C16348` | ✅ 已实证 |
| `gamedll` | `g_MenuLevel` (`CMenuLevel*`) | `+0x01C16470` | ✅ 已实证 |
| `gamedll` | `g_ScreenId_MenuInGame` (`int32_t`, ESC 暂停主界面) | `+0x01BA7740` | ✅ 已实证 |
| `gamedll` | `g_ScreenId_MenuMain` (`int32_t`, 标题主菜单) | `+0x01BA76A4` | ✅ 已实证 |
| `gamedll` | `CGameDI::IsInCutscene` (`bool(CGameDI*)`) | `+0x0045CEB0` | ✅ 已实证 |
| `gamedll` | `IsMovieOrCutscenePlaying` (`bool(ILevel*)`) | `+0x00475940` | ✅ 已实证 |
| `PlayerProgress` | `expTable` → `StatusLevel (1..25)` / `LegendLevel` | `*(+0x40)` → `+0x74` (`u16`) / `+0xB4` (`u16`) | ✅ 已实证 |
| `PlayerProgress` | `playerVars` → `Legend1H (0x83)` / `Legend2H (0x84)` | `*(+0xD0)` → `(*arr)[statId]+0x08` (`float`) | ✅ 已实证 |
| `ItemDesc` | `GetItemType()`（`DMC5_Yamato` = `0x10` → 走 `0x84`） | `vtable[+0x1C0]` | ✅ 已实证 |
| `WMC` | `attackType`（`== 0x11` 走 `GetMeleeDamage`，`!= 0x11` 不乘传奇） | `+0x110` (`int32_t`) | ✅ 已实证 |
| `CAI` / `HumanAI` | `m_CustomDataPreset` / `m_ModulesPreset` / `m_SkinName` / `m_CustomLootTypeString` | `+0xB18` / `+0xB28` / `+0xBE8` / `+0x1840` (`TtlString`) | ✅ 已实证 |
| `CAI` | `AIDataModule*` → `EAIHudType (1..16)` | `*(+0xD60)` → `+0x33C` (`int32_t`) | ✅ 已实证 |
| `CAI` | `HumanLogic` / `Volatile` / `ArmoredCollision` 模块缓存 | `+0xD58` / `+0xD80` / `+0xD90` (`void*`) | ✅ 已实证 |
| `CAI` (`IModelObject` `+0x18`) | `MeshName`（零分配直读） | `*(const char**)(*(uintptr_t*)(enemy+0x20) + 0x3D0)` | ✅ 已实证 |
| `engine` | `IControlObject::TakeDamage`（17 字节头可链式 Hook） | `+0x0013E310` | ✅ 已实证 |
| `SDamageInfo` | `m_AttackerGSObj` / `m_Damage` / `m_DamageType` / `m_WeaponItemId` | `+0x08` / `+0x18` / `+0x3C` / `+0x48` | ✅ 已实证 |
| `CMenuLevel` | `EMenuState` / `activeScreen` / `overlayScreen` / `menuMode` / `inputBlockMask` | `+0xA8C` / `+0xA98` / `+0xAA0` / `+0xAA4` / `+0xB78` | ✅ 已实证 |
| `engine` | `ILevel::EnableInputs` / `ILevel::ClearUIMouseState` | `+0x0029B430` / `+0x002A02E0`（按导出名解析） | ✅ 已实证 |

### 6.2 需在首次实机验证时用 1 行探针复核的 `UNKNOWN` 项

1. **`UNKNOWN` — 常规非过场 NPC 站立对话的 `hudBlk` 行为**：静态确认了过场电影（`0x475940`、`sess+0x7D48`、`player+0xCFC==0xB`）、黑屏淡出/睡眠遮罩（`[gGame+0xC50]->+0x50->+0x48`）与 `sess->vcall[+0xD48](1)`；但“开放世界站立听 NPC 对话”是否拉起 `sess->vcall[+0xD48](1)` 需实机看 `FreezeProbe` 日志。
2. **`UNKNOWN` — ESC 暂停菜单动态按钮个数下的底部 Y 坐标**：`menuingame.xui` 的 `G_MenuGroup` 含条件隐藏按钮，建议入口按钮放 `G_MenuGroup` 右侧安全区，并打印 `EscMenuProbe` 核对 `menuInGameId` 与视觉对齐。
3. **`UNKNOWN` — 极少数任务限定命名精英（如“死囚中士 / Sergeant Deathrow”）的实机 `m_CustomDataPreset`**：脚本中未见英文 `deathrow` 原词，已通过破坏者精英预设集合 + `MaxHP >= 5500` 双保险覆盖；首次击杀时可从 `EnemyKillProbe` 日志确认具体 `preset` 名称并补入精确白名单（如有必要）。
4. **`UNKNOWN` — `ILevel::EnableInputs(menuLevel, false)` 期间原版 XUI 鼠标光标是否冻结**：如发现冻结，升级 UI 开启时直接在 DX11 绘制自绘光标即可，不影响输入隔离与功能闭环。
