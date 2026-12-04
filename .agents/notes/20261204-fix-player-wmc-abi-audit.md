# 2026-12-04 前置全量 ABI、指针链与线程安全修复

- **问题**：静态反汇编 `gamedll_x64_rwdi.dll` / `engine_x64_rwdi.dll` 体检 `yamato_combat.cpp` 发现 9 项高危 P0/P1 缺陷（原 `GetLocalPlayer()` 偏移错误导致全模组状态失灵、`WMC*` 偏移错误、`GetMeleeDamage`/`DurabilityLoss`/`DecreaseCondition`/`SetupHitWindow` ABI 错配、`WTC::OnAction` 拦截 ActionID 错配导致右键瞄准泄漏、渲染线程误推战斗状态机、幻影剑插墙自遮挡不可见、五月雨 `S->W` 窗短于长按阈值）。
- **决策与否决理由**：
  1. `GetLocalPlayer()` 改为已实证链 `gGame+0x540 -> +0xB8 -> (sentinel +0x50 != 0) -> +0x58`；`WMC*` 偏移由 `+0x12A8` 修正为 `+0x0C10` 并校验 `GetWmcOwnerPlayer(wmc) == player`。
  2. 修正 4 个 Hook 签名为引擎真实 ABI：`PlayerDI::GetMeleeDamage(player, float baseDmg, weapon, unk3, float unk4)`、`PlayerDI::GetWeaponDurabilityLoss(player, itemInfo, float baseLoss)`（`itemInfo+0x18`）、`InventoryItem::DecreaseCondition(invItem, float amount)`（`invItem+0x58`）、`WMC::SetupHitWindow(wmc, int attackType)`；否决在 `GetMeleeDamage` 强覆盖返回原始面板值（`ItemDesc_GetDamage` 已同步共鸣伤害并保留技能倍率）。
  3. `Hook_WTC_OnAction` 改为手持阎魔刀时整组拦截 `WTC`（实际处理 `0xAB/0xAC/0xDA/0xF1/0x11E`）；`Hook_WMC_OnAction` 补拦 `0x110`；`TriggerWmcSlot` 置 `[wmc+0x328]=0` 使 `10/11` 槽稳定映射 `*_empty`。
  4. `TickCombatFrame()` 迁回主线程 `Hook_AnimTrackInstance_Update`（4ms 帧频限流 + 重入锁），`Hook_Present` 仅共享锁只读快照；幻影剑撞墙二分回退 `0.24m` 且按状态修正 `vis.occluded` 探测点；五月雨在 `OnMirageFirePress` 锁存 `backToFwd`（前后序均兼容）；补齐关键动作与 `fx` 句柄日志。
- **影响**：`tools/native/yamato_combat.cpp`、`dist/msacm32.dll`、`release/DL1_DMC5_Yamato_v0.1.0/installer/files/msacm32.dll`。
- **证据**：`objdump` 反汇编实证全部 11 导出符号、11 处序言与 4 处参数寄存器布局；`build_plugin.ps1` 零警告产出 `316928 B`，`dist` 与 `installer\files` SHA256 一致 `3F8FBA69B424B2EC770D385D777EBE76996EEEAC5BFF707CF70C2C6F01A00329`。
- **回滚**：`git checkout -- tools/native/yamato_combat.cpp` 并重跑 `tools/native/build_plugin.ps1`。
