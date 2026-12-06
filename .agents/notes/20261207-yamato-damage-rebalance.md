# 2026-12-07 决策：阎魔刀数值重平衡与旧 INI 自动迁移

## 问题
- 普攻居合（`1.00× B` / `0.56s`）与疾走居合（5~6 段未归一化实打 `1.63~3.29× B`）零门槛高 DPS，叠加幻影剑中前期曲线与本体倒挂，导致有蓄力/精准松手门槛的普通次元斩（`1.10× B`）与完美次元斩显得偏弱。

## 决策与否决理由
- **本体招式倍率重构 + 一次性迁移**：`config.{h,cpp}` 默认值调整为 `ComboA1 0.65 / RapidSlash 1.00 / NormalJC 2.00 / JJC12 5.00 / JJC3 5.60`；新增 `[Progression] BalanceRevision = 2`，`LoadConfig()` 仅对匹配旧默认值（含 `ComboA1` 历史 `0.90/1.00`）的存量字段迁移，保留玩家手动修改项。否决强制覆盖整份 INI。
- **疾走多段归一化 + JJC 钳位放宽**：`yamato_combat.cpp` 将 JJC 下限钳位由 `3.0f` 放宽至 `2.5f`；`RapidSlash` 两刀收敛至 `0.30/0.30`、3 处延迟剑气半径 `2.4m`/倍率 `0.20`、撞墙急停去除额外 `0.40` 补刀仅提前消费未结算中段斩、短距保底剑气收敛至 `2.4m`/`0.25`。
- **幻影剑 12 阶重排与 UI/脚本同步**：`yamato_progression.h` 更新 `kMirageDmg[12]`（`4..750`）及快照默认值，保持 `kBodyDmg[12]` 与 `kMirageSkillDmgMul[4]` 不动；`yamato_upgrade_ui.cpp` 改为动态格式化 `(%.2fx)`；同步 `configure_mod.ps1`（保留 UTF-8 BOM）。

## 影响
- `tools/native/{config.h,config.cpp,yamato_combat.cpp,yamato_progression.h,yamato_upgrade_ui.cpp}`、`tools/patcher/templates/configure_mod.ps1`。

## 证据
- `configure_mod.ps1` UTF-8 BOM (`EF BB BF`) 及 pwsh/PS 5.1 AST 0 错误 PASS；`build_plugin.ps1` → `dist/msacm32.dll` (`737,792 B`, SHA-256 `7ecf82bb...`) PASS；PE 导出表 `42/42` 核验 PASS；实机迁移与实战伤害验收待与塑料椅修复统一部署后执行。

## 回滚
- `git -C f:\DL1-ModDev\mods\dl1-dmc5-yamato revert HEAD`。
