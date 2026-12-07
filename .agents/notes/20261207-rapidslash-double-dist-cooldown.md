# 20261207 疾走居合（RapidSlash）距离翻倍与 1s 冷却

- **问题**：用户要求将疾走居合当前冲刺距离翻倍（由 `~12.24m` 提升至 `~24.48m`），同时增加 `1.0s` 冷却以平衡机动与连发频率。
- **决策与否决理由**：
  1. **距离翻倍与存量 INI 平滑迁移（`config.h`, `config.cpp`）**：默认 `RapidSlashDashDist` 由 `6.8f` 翻倍至 `13.6f`（沿用 `×1.80f` 系数，目标 `24.48m`，钳位放宽至 `[8.0, 32.0]m`），新增 `[YamatoMoves] RapidSlashCooldownSec=1.000`（`0..10s`）。首次检测到旧 INI 缺 `RapidSlashCooldownSec` 时自动回填并将未改动过的旧默认 `6.8f` 迁至 `13.6f`；否决强制覆盖整份 INI 或直接翻倍硬编码倍率（保留玩家后续手工微调的直观性）。
  2. **闭环高速冲刺曲线与防穿墙（`yamato_combat.cpp`）**：冲刺上限延长至 `0.62s`、起步冲量 `44.0`，巡航改为两段速度曲线（前 75% `68 -> 60 m/s` 高速疾走，后 25% `60 -> 28 m/s` 平滑收速），确保平地约 `0.44s`（`450ms AR` / `500ms 鞘闪` 前）精准落点 `~24.5m` 且不刹过头；前向双高度防穿墙射线长度改为速度自适应 `clamp(curSpeed * max(dt, 0.025) + 0.65, 1.45, 3.20)m`；3 道沿途剑气改为按 `targetDist` 比例 `{20%, 48%, 76%}` 分布（总段数与倍率不变），中段斩延后至 `+0.24s`。
  3. **1s 冷却时机与冷却期回退（`yamato_combat.cpp`）**：冷却自冲刺结束（到距/撞墙/卡住/离地/超时/被取消）起算 `1.00s`（释放瞬间先写保底冷却，贴墙未冲刺亦进 `1.00s` 冷却，仅切图 `PurgeCrossLevelCombatState` 清零）。冷却期内按 `Shift + W + LMB` 自然回退普通居合 `IaiSlash`，否决直接吞输入导致锁定走位时无法平砍。
- **影响文件**：`tools/native/{config.h,config.cpp,yamato_combat.cpp}`、`docs/INSTALL.md`。
- **验证证据**：`tools/native/build_plugin.ps1` → 0 error 产出 `dist/msacm32.dll`（`866,304 B`，SHA-256 `7CC641A373DAF8FB9CC05B11753924C220E3D2CE0CF06CFD6355241F21C219C7`）；游戏内实机距离与冷却手感待部署验收。
- **回滚**：切回 `main`（`v0.4.2`, `dadde7e`）或回退本分支提交。
