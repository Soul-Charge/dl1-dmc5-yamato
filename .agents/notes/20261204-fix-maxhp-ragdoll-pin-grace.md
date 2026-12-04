# 2026-12-04 修复 T10 静态 maxHP、T17b 假布娃娃阻断定身、共鸣下限与幻影剑松键宽容窗

## 问题
1. T10：`ReadEnemyHealth` 读 `hm+0x7C` 实为引擎追赶 `curHP` 的平滑 `displayHP`，导致血环刚掉即反涨，红残影被顶消且 `<25%` 永不变绯红 `#FF4A3D`。
2. T17b：暴雨命中 15 次全打 `(SetDontApplyAnim=0)` 且零 `Pin APPLIED`；查实 `g_fnSetDontApplyAnim` 已成功解析（`engine 0x1492F0`），真凶是 `IsTargetRagdollActive` 误读 `*(target+0x08)->+0x48->+0x770` 非空垃圾值导致对所有活体站立丧尸恒返回 `true`，既短路了 `SetDontApplyAnim(true)` 又令 `UpdatePinnedEnemies` 次帧即删条目。
3. T18b/手感：廉价底材共鸣会把面板降至 `<1250`；同时松开 `Shift + W/S + RMB` 偶发误落入 `SpiralBlades`。

## 决策与否决理由
- **真静态 `maxHP`**：`gamedll 0x005CFF70..0x005CFF96` 实证 `CHudEnemyHpItem::Update` 传参来自 `enemy->vcall[+0x148](-1)`；`ReadEnemyHealth` 改优先调 `vcall[+0x148](-1)` 并与 `Hook_HudEnemyHp_Update` 缓存的 `g_enemyTrueMaxHp` 单调取大；`UpdateLockOnHudState` 补 `LockOn HP drop [CRIMSON]` 日志。
- **真布娃娃判定 + 强定身**：按 `gamedll 0x002CC6FD..0x002CC748` + `engine 0x334450/0x308950/0x3C32D0` 重写 `IsTargetRagdollActive` 为 `PhysicsBind()->vcall[+0xD8]()->GetPhysicsRagdoll()->vcall[+0x2A8](false)`；定身期持续 `SetDontApplyAnim(enemy+0x18, true)`（实证置 `CModelObject+0x418|=0x8`）+ 锁 `pinnedPos` 防漂移，2.8s 期满/死亡清晰解冻；启动日志加 `setDontApplyAnim`/`getPhysRag`。否决直接删布娃娃保护（防冻结布娃娃导致肢体僵直穿模）。
- **共鸣下限、`120ms` 宽容窗与雨剑露柄**：`Hook_CraftItem` 保底 `std::max(donorScaled, 1250.0f)`；`TickCombatFrame`/`OnMirageFireRelease` 对 `Shift`/`W`/`S` 与最近锁敌目标加 `120ms` 同帧松键宽容窗；雨剑插地高度提至 `groundY+0.56f` 且遮挡探点提至 `pos.y+0.35f`（`groundY+0.91f`）防路沿/草地误剔除。

## 影响
- `tools/native/yamato_combat.cpp`
- 产物：`dist\msacm32.dll` 与 `release\DL1_DMC5_Yamato_v0.1.0\installer\files\msacm32.dll`

## 证据
- `objdump` 实证 `0x5CFF85`、`0x2CC701..0x2CC741`、`0x1492F0`/`0x161B49`；`build_plugin.ps1` 零警告编译；双端 SHA256 一致；待 Round 7 实机复测 T10/T17b。

## 回滚
- `git checkout -- tools/native/yamato_combat.cpp` 后重跑 `build_plugin.ps1`。
