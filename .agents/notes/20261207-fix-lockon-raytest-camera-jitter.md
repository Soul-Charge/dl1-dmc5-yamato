# 2026-12-07 决策：根治 `Shift` 锁定敌人时 `Raytest` 引发的 16ms 视角垂直抖动

## 问题
- 实机录屏（`Dying Light 2026.12.07 - 17.47.06.04.mp4`，60fps）与反汇编证实：手持阎魔刀按住 `Shift` 锁定敌人后，即便原地不动整屏仍以 16.7ms 周期垂直跳变 `0 ↔ -10 px` 并出现纵向运动模糊；松开 `Shift` 后锁定环淡出期间即刻恢复静止。
- 根因：`TickCombatFrame()`（挂在 `Hook_AnimTrackInstance_Update`，早于 `CameraFPPDI::Update`）内调用 `AcquireOrValidateLockTarget` → `HasLineOfSight` → `IGSObject::Raytest(..., flags=0x37, f3=0)`；`CLevel::Raytest`（`engine+0x2AD79F`）因 `flags` 含动态对象位 `0x02` 而扫到紧贴 `camPos` 的玩家附属 1P 模型（`fppModel`/`wpnModel`/`scabbard`，指针 `!= ignoreCtrl`），进入 `CModelObject::Raytest`（`0x180150AC0`）→ `GetWorldBBox`（`0x180135FA8`）直接调用 `engine+0x4862F0` 提前清零玩家骨架 `dirtyFlags & 0x02`，导致随后的 `CameraFPPDI::Update` 读到错位眼高。

## 决策与否决理由
- **射线剔除动态位 `0x02`**：`HasLineOfSight` 将 `flags` 由 `0x37` 改为 `0x35`（保留 `0x01` 地形 + `0x04` 静态建筑几何 + `0x10` + `0x20`；反汇编确认 `0x04` 路径 `0x1805017D0`/`0x18051B990` 对 `0x1804862F0` 为 0 调用），同步保护锁定、幻影剑遮挡、疾走探墙与 JC 落点检测。否决写 `f3=0x80`（实测 `COFlags` 在 `[rcx+0x290]+0x38` 而非 `[rcx+0x340]`）。
- **锁定逻辑后置到相机更新后**：`TickCombatFrame()` 仅采 `Shift`/切目标键态并在松键时清目标；将 `AcquireOrValidateLockTarget` 与 `UpdateLockOnHudState` 移入 `Hook_CameraFPPDI_Update` 的 `Original(cam)` 之后执行，彻底杜绝任何射线/空间查询抢在相机更新前污染骨骼脏标志，同时对齐本帧最新相机位姿。

## 影响
- 源码：`tools/native/yamato_combat.cpp`（分支 `fix/lockon-raytest-camera-jitter`，基于 `main` / `v0.4.2`）。
- 产物：`dist/msacm32.dll`（`864,768 B`，SHA-256 `A528D69E4BBCD752E2E2CADD5D4E57235E0F974C166D75D65B3EE4BAD61D8275`），已同步部署至 `G:\SteamLibrary\steamapps\common\Dying Light\msacm32.dll`。

## 证据
- `g++ -fsyntax-only -Wall -Wextra` 对 `yamato_combat.cpp` 0 error / 0 新增警告。
- `tools/native/build_plugin.ps1` 编译通过，PE 导出表校验 `42` 个 `acm*` 导出完整，部署哈希校验 `MATCH=True`。
- 实机复测：待用户在信徒与贫民窟地图按 `Shift` 锁敌人工验收。

## 回滚
- 切回 `main`（`v0.4.2`）或 `git -C F:\DL1-ModDev\mods\dl1-dmc5-yamato revert <checkpoint-hash>` 后重跑 `tools/native/build_plugin.ps1` 并重新复制 `dist/msacm32.dll`。
