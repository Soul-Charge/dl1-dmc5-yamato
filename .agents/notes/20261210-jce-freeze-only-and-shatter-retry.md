# 2026-12-10 次元斩绝（JCE）改为全程定身 + 终结一次性结算与补捕重试

## 问题
桥上高密度尸潮下，次元斩绝出现两类漏杀：① `captured=38` 仅结算 `targets=32`，6 只在 Phase 3/4 被引擎从 `AIManager` 注册表临时驱逐（`unregistered_evicted`）的僵尸被 Phase 5 静默跳过，顶着 Phase 3 锁血留下的 `2 HP` 存活；② Phase 4–5 长达 2.28s 无捕获，期间新进入/晋升的僵尸满血漏网。

## 决策与否决理由
- **取消 Phase 3 锁血扣血，改为 Phase 2–4 纯定身 + Phase 5 一次性结算合并倍率**（`jceStormTotalDmgMul + jceFinisherDmgMul`，默认 `32.0x`）：消除锁血残血根源，同时兼容现有 `dmc5_yamato.ini` 配置；否决“保留 1.5 HP 锁血再加补刀”，因逻辑冗余且易受中途驱逐扰动。
- **Phase 5 重试队列 + 安全回指兜底**：`ent.shattered` 仅在命中或确认已死后置位，未解析目标留待后续帧（宽限 `0.35s`）重试，并经 `IsReadablePtr` + vtable + `HealthModule` 双向回指兜底解析；同步引入 `g_jcePendingRestores` 延迟归还 `m_IsVIP` 与解冻。
- **补齐 Phase 4–5 捕获空窗**：Phase 4 每 `0.10s`、Phase 5 进入及末 `0.35s` 节流补捕（已 `shattered` 条目跳过重新 Pin）；暂不接入 `LevelDI+0xE00` 全表（留作后续可选，先验证本轮效果）。

## 影响
- `tools/native/yamato_combat.cpp`、`dist/msacm32.dll`

## 证据
- `pwsh -NoProfile -ExecutionPolicy Bypass -File tools\native\build_plugin.ps1` 编译通过生成 `dist/msacm32.dll`。
- `dsh-bridge` (`code_flash`) 只读审查：PASS（已修正 P5 补捕重冻已碎裂目标问题；未注册目标走 `g_fnApplyShockwave` 需桥上实机高压验证）。

## 回滚
切回 `main`（基线 `v0.6.2`）或 `git revert` 本分支提交即可。
