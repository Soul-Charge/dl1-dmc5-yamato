# 2026-12-06 决策：第 2 轮实机反馈修复（刀鞘同源锁死、红线居合、5× 疾走与塑料椅防掉落）

## 问题
- 第 1 轮实机验收中发现：① 挂在 `fppModel`（实为 `player` 本体骨架）`L_HandHolder` 的刀鞘缺 `wpnModel` 的 `HandInertiaFactor` 1P 视角惯性导致晃动穿模/乱飞；② `wn_short_sword_c_hq` 存在 `inv(holder)@body = +21.63°` 偏置，导致待机刀鞘偏水平且 `jc_peek` 向上撬动而非向前抽刀；③ `IaiSlash` 沿用 `250ms` 取消窗可极速连点超模且 `lr_empty` 棒球棍反手挥拍像扇风；④ `RapidSlash` 开环冲量仅移 `~1.7m`；⑤ 塔楼塑料椅因载体 `part01` 含 ODE `Dynamic` 刚体而在未流式加载楼顶碰撞时掉落穿模；⑥ 升级 UI 鼠标 hover 播音嘈杂。

## 决策与否决理由
- **刀鞘同源锁死**：`yamato_scabbard.cpp` 改为仅在 `bodyId>=0 && !wpnHid` 时通过 `IControlObject::AttachChild(wpnCtrl, scabbardCtrl, false)` 直接同源挂死在 `wpnModel`（零漂移/零穿模），JC 窗施加 `+0.100m` 反补偿配 `jc_peek` 沿红线 `-Y_wpn` 纯共轴前抽 `10cm`，普通拔刀 `0..38ms` 滑出/`38..430ms` 隐藏/`430..505ms` 滑入。否决继续在 `L_HandHolder` 上手算惯性补偿。
- **红线待机与无翻腕拔刀**：计入 `+21.63°` 网格偏置重解 `+26.8°` 红线待机 `m_fpp_dmc5_yamato_idle` 与 `TryGetYamatoHiltWorldPos`（`(-0.473,-0.522,0.22)`）；新增由单手武士刀左下→右上正手斜拔 `m_fpp_stick_crowdrelease_attackl` 去相机骨导出的 `m_fpp_dmc5_yamato_iaislash.anm2` 取代反手棒球棍；`IaiSlash` 收紧为 `arStartMs=380ms / asMs=560ms`（保留 `516.7ms` 星芒与 `[533.3,583.3)ms` 黄金窗）。
- **长距疾走、塑料椅与 UI 静音**：`RapidSlash` 改闭环纯水平速度补偿冲刺（`~12.24m`，双高度遇墙即停 + 3 段沿途剑气）；`yamato_shrine.cpp` 增 `EnableElementPhysics(0,false,false)` + 靠近塔顶流式门禁 + `0.8s` 防漂移自愈；`yamato_upgrade_ui.cpp` 删除鼠标 hover 音效。

## 影响
- `tools/native/{yamato_scabbard.*,yamato_combat.cpp,yamato_shrine.cpp,yamato_upgrade_ui.cpp}`、`tools/scripts/build_yamato_anims.py`、`tools/fx/build_yamato_fx.py`、`tools/test/{jc_feel_presets.json,assert_jc_presets.py}`。

## 证据
- `build_plugin.ps1` → `dist/msacm32.dll` (`732,160 B`) PASS；`build_yamato_{msh,fx,anims}.py` 全绿（7 ANM2 / 89 轨 0 相机骨泄露）；`build_ymtp_bundle.py --run-sandbox-test` → `[SANDBOX PASS]`（含 `dmc5_plastic_chair` + `dmc5_yamato_scabbard` 校验）；10 项 PE 导出实核 PASS。实机复测待部署。

## 回滚
- `git -C f:\DL1-ModDev\mods\dl1-dmc5-yamato revert HEAD` 或切回 `6a3464e`。
