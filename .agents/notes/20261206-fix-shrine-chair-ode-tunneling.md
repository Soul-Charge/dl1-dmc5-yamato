# 2026-12-06 决策：根治塔楼白色塑料椅 ODE 刚体高速隧穿消失

## 问题
- 玩家传送至 19 楼卧室（`dy=11.8m`）或进图加载冻结帧（`hasCamera==false`）时提前生成塑料椅；`IModelObject::EnableElementPhysics` 仅管骨骼布娃娃 `MPC` 子元素，不管整物体 ODE 刚体（`IPhysicsBind`）。因 `dmc5_plastic_chair.msh` 继承自 `furniture_chair_aluminium_a` 的 `m_CollTree1=12257`（`dkcP` 动态刚体）与 `part01` `"Dynamic"` 预设，椅子掉穿未加载屋顶楼板加速至 `v_y ≈ -150 m/s`；而 `FromUpForwardPos` 不清零 ODE 速度，导致每帧 `ODE Step` 在渲染前 `ΔY = -2.5m` 隧穿薄楼板，100% 不可见。

## 决策与否决理由
- **网格层剥离动态刚体**：`build_shrine_assets.py` 保留 `m_CollTree0` 静态网格碰撞，将 `MeshHeader.m_CollTree1` 置 `0` 并清理 `part02` `MeshFixups` 对应项（`348→332 B`），将 `part01` `"Dynamic"` 改名 `"Plastic"`，与可见的 `dmc5_yamato_sheathed.msh` 一致。否决仅靠定时 `FromUpForwardPos` 强拉坐标。
- **引擎物理层销毁刚体 + 严格流式门禁**：`yamato_shrine.cpp` 绑定 `IControlObject::PhysicsBind`、`IPhysicsConfig::StopPhysics`、`GetPhysics`，`ActivateOnModule` 后立即 `StopPhysics`（`m_pPhysics→nullptr`）并二次锁坐标；前置 `!hasCamera || inCutsceneOrFreeze` 拦冻结帧，距离门禁收紧至 `horiz<=32m && |dy|<=7.5m`（排除 19 楼卧室），增 `+1.0s` `PostSpawnCheck` 遥测。

## 影响
- `tools/msh/build_shrine_assets.py`、`tools/native/yamato_shrine.cpp`。

## 证据
- `dmc5_plastic_chair_part00..02.bin` 二进制审计（`m_CollTree1=0`、0 悬空 fixup）、3 项 `engine_x64_rwdi.dll` PE 导出实核 PASS；`build_plugin.ps1` → `dist/msacm32.dll` (`733,696 B`) PASS；`build_ymtp_bundle.py --run-sandbox-test` → `dist/dmc5_yamato_assets.ymtp` (`4,320,765 B`) `[SANDBOX PASS]`。实机复测待部署。

## 回滚
- `git -C f:\DL1-ModDev\mods\dl1-dmc5-yamato revert HEAD`。
