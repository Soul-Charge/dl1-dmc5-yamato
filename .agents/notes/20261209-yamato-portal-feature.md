# 2026-12-09 阎魔刀「空间传送门（Yamato Portal）」功能落地

## 问题
为 `dl1-dmc5-yamato` 新增基于地图标记的第一人称空间传送门功能，视效与音效还原 DMC5 维吉尔开启传送门 CG（纵斩→横斩→过载→四角内凹星黑洞撕裂→步入瞬移→十字坍缩闭合）。

## 决策与否决理由
- **触发与仪式节奏**：采用 3.80s CG 原速仪式，手持阎魔刀时 `X` 键长按 `1.5s` 触发（从初版 3.0s 调优，兼顾防误触与手感）；门开启即恢复自由操控；纯第一人称，踏出出口门 0.90s 后自动十字坍缩闭合（无返回门）。
- **技能树接入与极简 UI**：`yamato_upgrade_ui.cpp` 左侧扩为 5 类，新增 `[5] 其他` → `空间传送门`（500,000 红魔魂石，无 DT 消耗，支持撤销退款）；文案精简为单句「在地图上设置标记后，长按 X 开启传送门」。
- **v6 视效管线（否决 v1–v3 电弧贴图与地面焦散）**：参考 Blender 节点逻辑改用单一场 `EvalPortalField` 驱动四角内凹黑洞、GrabPass 折射、4 级 FP16 Fog Glow 泛光、屏幕空间深度点光落地补光、发丝→粗亮刀痕（`PS_CrossSlash`），以及双层紫雾（紧致贴边 `baseMist` + 缓慢短距外扩消散 `driftMist`）。
- **双层贴地与安全落地**：移植 DL1 1.55 标点、`GsRaytest` 与单参 `TeleportPlayer`；`ResolveWaypointGround` 采用 Tier 1 室内顶棚夹限扫描 + Tier 2 无夹限高空下扫防穿空心楼顶；远距未加载 Chunk 时高空安全悬停并用全屏虚空穿行遮罩掩盖流加载；以 `VirtualQuery` 替代 SEH，防摔免疫无 hook 清零。
- **音频素材隔离**：CG 原轨切片 6 条 WAV 仅放本地 `dist/sfx/`（`.gitignore` 隔离，不入公开仓），并扩展 `audio_mixer.h` 支持 3D 距离/声像与循环淡入淡出。

## 影响
- 新增：`yamato_portal.{h,cpp}`、`yamato_portal_engine.{h,cpp}`、`yamato_portal_vfx.{h,cpp}`、`yamato_portal_vfx_shaders{,_p1,_p2}.h`。
- 修改：`audio_mixer.h`、`config.{h,cpp}`、`engine_types.h`、`yamato_progression.{h,cpp}`、`yamato_upgrade_ui.cpp`、`yamato_combat.cpp`、`yamato_renderer.cpp`、`build_plugin.ps1`。

## 证据与回滚
- 离线 HLSL 验证（`d3dcompiler_47.dll`，10 入口 × 2 模式）：20/20 PASS，0 error 0 warning。
- 编译：`build_plugin.ps1` exit 0 → `dist/msacm32.dll`（984,576 B，SHA256 `1A044D5E4683291B...`），已部署并通过 6 轮实机视频与界面验收。
- 回滚：`git revert -m 1 <v0.5.0 合并提交>` 并手动移除本地游戏目录 `sfx/portal_*.wav`。
