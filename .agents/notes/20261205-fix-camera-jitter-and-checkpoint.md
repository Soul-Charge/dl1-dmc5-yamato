# 2026-12-05 决策：根治手持/出招视角垂直抖动与阶段性落档（停机待修 JC 特效）

## 问题
- Round 8 在 `TickCombatFrame()` 与 `Hook_CameraFPPDI_Update()` 中每帧调用 `IModelObject::PointLocalToWorld`，触发引擎 `0x1804862f0` 回写世界矩阵并清除祖辈骨骼脏标志 `dirtyFlags & 0x02`（`and [rax], 0xfd`），导致 `CameraFPPDI::Update`（`0x180dc2137`）奇偶帧交替读到错位眼高，`pos.y` 以 16ms 周期跳变 `±0.23..0.25m`；同时原有 5 个 `m_fpp_dmc5_yamato_*` 动画与粒子含相机通道/震屏。

## 决策与否决理由
- **彻底只读骨骼读取**：在 `tools/native/yamato_combat.cpp` 实现纯只读 `TryReadBoneWorldMtxReadOnly`（先按 `fppModel+0x08 -> +0x398` 验证，R10 扩展跨对象 `BoneEntry` 自含 `ownerTbl` `+0x20` 与 `bIdx` `+0x28 & 0xFFF`），零写入引擎 `dirtyFlags/worldMats`；将骨骼读取与 `HiltProbe` 日志延迟移至 `Hook_CameraFPPDI_Update`（`Original(cam)` 之后），移除 `TickCombatFrame()` 骨骼访问及全部 `CamDiag` 临时代码。否决在 `TickCombatFrame` 提前调 `PointLocalToWorld` 或改写游戏相机矩阵。
- **相机动画与震屏归零**：`build_yamato_anims.py` 克隆并剥离 `m_fpp_dmc5_yamato_{idle,dwattacks,ud01,ud02b,charge}` 相机骨 `0x9AAB60F0/0x5A736F73` 并锁定 `eyecamera/spine*`；`build_yamato_fx.py` 归零 `CameraShakeDef`；`yamato_combat.cpp` 禁用 `SetFOV/ForceFrame`。
- **阶段冻结（刀鞘/动作暂缓，待续修 JC 特效）**：按用户要求暂停止继续调优 3D 刀鞘 `wp08_000` 与低居合动作；其中 R10 将刀鞘/刀镡挂点改至 1P 渲染武器 `playerAnim + 0x1020`（`dtrailend1/body`）已完成编译部署，但已按指令跳过实机验证，将在下阶段集中重修 JC 特效时一并决定保留或开关收敛。

## 影响
- 源码：`tools/native/{yamato_combat.h,yamato_combat.cpp,yamato_renderer.cpp,engine_types.h}`、`tools/scripts/build_yamato_anims.py`、`tools/fx/build_yamato_fx.py`、`tools/patcher/build_ymtp_bundle.py`。
- 产物：`dist/msacm32.dll`（`488,960 B`, `C28EEB2B...`）、`dist/dmc5_yamato_assets.ymtp`（`3,338,459 B`）、`release/DL1-DMC5-Yamato-v0.1.0.zip`（`17,592,489 B`）；游戏目录 `dmc5_yamato.ini` 为 `EnableTestPresetPlayback=0`，`PROC_DL=0`。

## 证据
- 抖动隔离（`postfix_r8/diag`）：`m=1` 跳变 `246.15457 <-> 245.90518`（`bag_diff=5.62`）；`m=2`（跳过 `PointLocalToWorld`）锁定 `246.14117`（`bag_diff=0.1039`）。
- R9 天台实机（`A9343298...`）：`postfix_idle_comboa_stability` `bag_diff_mean=0.0945`（优于原版基线 `0.1617`）；`dmc5_yamato_clean_r9.log` `assert_jc_presets.py` `14/14 PASS`、`WARN_ERR_COUNT=0`。R10 仅通过静态编译检查与无报错部署校验，未跑实机。

## 回滚
- `git -C F:\DL1-ModDev\mods\dl1-dmc5-yamato checkout -- tools/` 后重新运行 `build_plugin.ps1`、`build_ymtp_bundle.py` 与 `install.ps1`。
