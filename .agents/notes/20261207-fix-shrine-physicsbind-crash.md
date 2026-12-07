# 2026-12-07 决策：修复 `yamato_shrine.cpp` `IPhysicsBind` 误当 `IPhysicsConfig` 导致的楼顶闪退

## 问题
- 玩家进入 `slums_interior` 塔楼顶层楼梯口首次触发塑料椅生成时必现 `0xC0000005`（`engine_x64_rwdi.dll+0x308959`，`IPhysicsConfig::GetPhysics` 解引用 `0xFFFFFFFF00000000`）。反汇编 `engine+0x13FC50` 与 `CPhysicsBind` 虚表（`engine+0x831BB8`）证实：`IControlObject::PhysicsBind(iCtrl)` 返回 `IPhysicsBind*` 而非 `IPhysicsConfig*`，须经 `CPhysicsBind::vtbl[+0xD0]`（`engine+0x334260`）才得真实 `IPhysicsConfig*`。

## 决策与否决理由
- **修正接口解引用 + PE 边界守卫**：`Init()` 从 `engine_x64_rwdi.dll` PE 头读 `SizeOfImage`；`StopDynamicPhysicsOnCtrl` 先校验 `physBind`、`vtblBind` 及 `vtblBind[0xD0/8]` 位于 `engine` 镜像内再取 `IPhysicsConfig* physCfg`；`physCfg == nullptr`（纯静态塑料椅预期）直接安全返回 `false`；非空时再三重校验 `[physCfg+0x28]` 后才调 `GetPhysics`/`StopPhysics`。同步对 `iModel` 补调 `IModelObject::EnableElementPhysics(iModel, 0, false, false)` 并增日志遥测。
- **暂不修补原版 `rd3d11+0x43BB3` 竞态**：同步解析 `234917.dmp` 与 `155834.dmp` 确认偶发启动闪退为原版 `rd3d11` 贴图流式数组第 `11,344->11,345` 扩容无锁 `realloc` 竞态（零 `msacm32` 帧），为避免无必要二进制补丁风险暂不修改 `rd3d11`。

## 影响
- `tools/native/yamato_shrine.cpp`。

## 证据
- `235144-643-34252-13068.dmp` 与 `engine_x64_rwdi.dll` 反汇编核验；`g++ -fsyntax-only -Wall -Wextra` PASS；`build_plugin.ps1` → `dist/msacm32.dll` (`737,280 B`, SHA-256 `bf65cb9d...`) PASS；单 DLL 实机部署哈希复验 PASS，待用户复测塔楼楼顶塑料椅。

## 回滚
- `git -C f:\DL1-ModDev\mods\dl1-dmc5-yamato revert HEAD`。
