# 2026-12-06 决策：根治切图悬垂指针 UAF（`0xC0000005` DEP 闪退）

## 问题
- 玩家从 `<slums>` 传送切图至 `<slums_interior>` 加载期间触发 `0xC0000005`（DEP 执行违例，`nvwgf2umx.dll+0x35B0528`）。解析 `.dmp` 确认崩溃线程 `TID=32016` 返回地址为 `msacm32.dll+0x270F6`（`yamato_combat.cpp` L4132 `GetWmcOwnerPlayer(g_ymt.lastWmc)`），`RCX=0x27D58333870` 与切图前已释放的旧 `wmc` 逐位一致：切图释放旧 `wmc` 后未清 `g_ymt.lastWmc`，堆块被 NVIDIA 驱动复用，加载期间 `TickCombatFrame` 在 `player==nullptr` 时误调旧 `wmc` 虚表跳入非代码段。

## 决策与否决理由
- **彻底移除跨帧 `lastWmc` 虚表兜底 + 切图零解引用清场**：删除 `L4132` 回退分支，`wmc` 仅从实时有效 `HumanPlayer+0x0C10` 解析；`TickCombatFrame` 入口监控 `player` 与 `IGSObject::GetLevel(player+0x28)`，变化或置空即调用 `PurgeCrossLevelCombatState` 零解引用清空 `lastWmc`、`g_lock`、`g_pinnedEnemies`、`g_mirage`、`cutPulses/slashWakes/activeSpheres`、归因与 1P 探测缓存。否决仅在 L4132 补 `player != nullptr`（仍无法拦截切图瞬间重用或敌方/定身指针悬垂）。
- **PE `SizeOfImage` 镜像边界守卫**：`Install()` 读取 `engine_x64_rwdi.dll` / `gamedll_x64_rwdi.dll` `OptionalHeader.SizeOfImage`，以 `GetWmcOwnerPlayer`、`ReadValidEngineOrGameVfn`、`IsLiveGameControlActor`（`+0x00/+0x18/+0x350` 三虚表）强制约束 `vtbl` 与 `vtbl[N]` 必落引擎/游戏模块内。

## 影响
- `tools/native/yamato_combat.cpp`（复核 `yamato_scabbard.cpp` / `yamato_shrine.cpp` 切图零解引用，无需改动）。

## 证据
- `6.2026.0705.1852-NaE-20261206-232520-309-29280-32016.dmp` 栈与寄存器逐位交叉核验；`g++ -fsyntax-only -Wall` PASS；`build_plugin.ps1` → `dist/msacm32.dll` (`736,256 B`, SHA-256 `f9f16241...`) PASS；已单 DLL 部署实机并复验哈希一致，待用户复测切图与楼顶塑料椅。

## 回滚
- `git -C f:\DL1-ModDev\mods\dl1-dmc5-yamato revert HEAD`。
