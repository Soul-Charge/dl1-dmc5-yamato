# 2026-12-02 修复 Hook_CraftItem 64位指针截断闪退及同源缺陷

- **问题**：实机测试在「开发者图纸」选中 `魔刀 [10]` 按 `Enter` 锻造瞬间触发 `0xC0000005`（`gamedll_x64_rwdi.dll + 0xAA895` 读 `0x00007FFC725FF800`）。
- **决策与否决理由**：
  1. 将 `yamato_combat.cpp` 中 `FnCraftItem` / `Hook_CraftItem` 第 5 参由 `int a5` 改为 `void* a5`、第 6 参改为 `uint64_t a6`、第 7 参改为 `void** outCreated`、返回类型改为 `int`（匹配 `gamedll + 0x37BDC0` 实际 7 参 ABI）；否决绕过或移除 `CraftItem` 钩子，因共鸣图纸仍需在锻造时继承供体武器伤害。
  2. `Hook_CraftItem` 计算共鸣伤害时改为传 `reinterpret_cast<uint8_t*>(baseItem) + 0x58`（`ItemDescWithContext*`）并校验 `res == 0` 后落盘；修复共鸣锻造误传 `InventoryItem*` 隐患。
  3. 同步修正 `sigAnimUpd`、`sigSetupHit`、`sigMeleeDmg` 为引擎原版真实序言字节，消除单装 `msacm32.dll`（无 `avifil32.dll` 先钩）时静默失配隐患。
- **影响**：`mods/dl1-dmc5-yamato/tools/native/yamato_combat.cpp`、`mods/dl1-dmc5-yamato/dist/msacm32.dll`。
- **证据**：Minidump `6.2026.0705.1852-NaE-20261202-121219-204-33320-19220.dmp` 反汇编证实旧 `msacm32+0x6F26` 仅拷贝低 32 位导致高半字拼出 `0x00007FFC725FF800`；重编 `tools/native/build_plugin.ps1` 零警告产出 `dist/msacm32.dll`（`313856 B`，SHA256 `0BC48CA2...`）；待批准部署至游戏目录后执行实机回归验证。
- **回滚**：`git checkout -- tools/native/yamato_combat.cpp` 并重跑 `tools/native/build_plugin.ps1`。
