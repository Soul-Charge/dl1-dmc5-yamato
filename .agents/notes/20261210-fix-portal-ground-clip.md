# 2026-12-10 修复空间传送门远距流加载穿模与高空落地摔死

## 问题
1. 乡村（The Following）跨距 1,145m 传送至 `wp=(138.0, 41.0, -1106.9)`（真实路面 `y≈74.0m`）时，落入地底空腔 `y=19.3m` 穿模。
2. 启用高空流加载悬停（`y=150~169m`）后，落点精度已修正至 0.1m 内，但从高空悬停落地瞬间触发 100m 落差摔伤直接致死（仅写 `+0x1020/+0x1025` 无法阻止 `CalcFallDmg`）。

## 决策与否决理由
- **高空地表优先 + 5 条件严格室内校验（`ResolveWaypointGround`）**：先无夹限高空俯扫拿到 `skyHitY`；仅当局部面在 `wp.y±5m`、站立净空够、层高 `2.8~14m` 且向上命中实心顶棚时才判室内，杜绝地底单面空腔截胡。
- **远距先高空迁入 + 高度稳定确认（`TickWarp`）**：水平距离 `>80m` 先传至标点上方安全高空触发近场碰撞加载，等待 `≥0.45s` 且连续 3 次探测一致再落地（遇更高新加载桥面自动抬升）；落地后 `1.5s` 内若仍悬空或低于落点且头顶有真实地面则自动拉回。
- **链式 `PlayerDI::CalcFallDmg` 防摔拦截（`yamato_combat.cpp` + `yamato_portal_engine.cpp`）**：复用 `ChainDetour64` 对 `gamedll+0x00BD7C00`（20B 非 RIP 序言、`allowChain=true` 与 `dl1-agent-debug` 共存）挂钩；免疫窗口内仅对本地玩家清零 `+0x1025/+0x1020` 并跳过摔伤计算，其余时段原样透传（否决仅写内存字段的无 hook 方案）。

## 影响
- `tools/native/yamato_portal_engine.{h,cpp}`、`tools/native/yamato_portal.cpp`、`tools/native/yamato_combat.cpp`。

## 证据与回滚
- 编译：`build_plugin.ps1` exit 0 → `dist/msacm32.dll`（994,816 B，SHA256 `95AA35962CEA38F9...`），已部署待实机复测三处坐标。
- 回滚：放弃 `fix/portal-ground-clip` 分支或 `git revert` 对应检查点。
