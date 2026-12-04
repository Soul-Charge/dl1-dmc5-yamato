# 2026-12-04 修复幻影剑高速穿模、SpatialMgr 脚底高度漏检与实战日志补齐

## 问题
1. Round 5 Sweep 2A 两次实测 `SingleBlade` 锁定飞向丧尸均零伤害并误判 `Mirage hit WALL`（`dmc5_yamato.log` 第 79~80、144~145 行）。
2. 根因叠加两处：① 飞剑 `46~51.5 m/s` 单帧步长 `1.5~2.5m`，仅查终点 `nextPos`（`dxz<=0.92f`）直接跨过丧尸后撞上身后障碍；② `SpatialMgr::QuerySphere` 按丧尸脚底原点 `ep.y` 索引，胸高飞剑/圆阵（`+1.02~1.3m`）搭配 `qRad=0.95/1.35m` 水平截圆极小甚至空集。
3. 需补齐 `StuckEnemy` 胸口露柄与全套实战日志（`hpBefore->hpAfter`、死消/超时、圆阵 3 击碎裂、烈风挑飞、五月雨定身与解冻）。

## 决策与否决理由
- **扫掠线段 + 脚底高度补偿 + 锁定直测**：`BladeState::Flying` 改为以 `{mid.x, mid.y-0.85f, mid.z}`、`qRad=0.5*stepLen+(2.65/2.35)` 查询并强制并入 `b.targetEnemy`，对 `[b.pos, nextPos]` 做躯干中轴线最近点参数 `t∈[0,1]` 排序，优先于 `Raytest` 判墙结算；`SpiralOrbit` 查询改为 `{b.pos.x, pPos.y+0.5f, b.pos.z}`、`qRad=2.15f` 后复验柱面 `1.05m`；`cutPulses` 同步下移 `0.85m` 且半径 `+1.0m` 后柱面复滤；`HeavyRain` 加单剑同敌去重防连续两帧双伤。否决单纯降剑速（会破坏 DMC5 瞬发手感）。
- **插尸露柄与日志**：`StuckEnemy` 锚点沿 `-b.dir` 外移 `0.22m` 贴胸表面、遮挡探点向相机外移 `0.55m`；`BlisteringBlades` 凝结弧前移 `0.68m` 进入 1P 视野；补齐 `Mirage hit ENEMY`、`Mirage vanished (enemyDead=0/1)`、`Spiral hit/SHATTERED`、`Storm launch impulse`、`HeavyRain pin` 及 `Pin APPLIED/RELEASED` 日志。

## 影响
- `tools/native/yamato_combat.cpp`
- 产物：`dist\msacm32.dll` 与 `release\DL1_DMC5_Yamato_v0.1.0\installer\files\msacm32.dll`（`336,896 B`）

## 证据
- `build_plugin.ps1` 零警告编过；双端 SHA256 一致；实机验证待 Sweep 2A 收尾后热更测试。

## 回滚
- `git checkout -- tools/native/yamato_combat.cpp` 后重跑 `build_plugin.ps1`。
