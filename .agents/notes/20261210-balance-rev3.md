# 20261210 BalanceRevision=3 数值重平衡、蓝魂生命上限与 DT 自动回血

- **问题**：Rev 2 经济与幸存者经验倍率耦合导致多倍经验 mod 刷魂失衡；紫魂需求过高（80 颗）拖慢 JCE 解锁；缺少蓝魂生命上限成长线与 DT 续航机制；JJC 存在 `2.5×` 隐藏钳制覆盖低倍率配置。
- **决策与否决理由**：
  1. `PlayerDI::GetMaxHealth (gamedll + 0x00BA7170)` 前 16 字节无 RIP 相对指令且完整边界为 16，采用 `ChainDetour64(stolenLen=16)` + 16 字节签名校验与 `player == GetLocalPlayer()` 隔离；否决了改写 `.rdata` 主 vtable 槽位方案（避免与外挂链冲突）。
  2. 血量写入走内嵌 `HealthModule (player + 0x8F8)` 的 `vcall[+0x20](healthMod, targetAbsHp, 0)` 写绝对血量，规避原版 25% 被动回血阈值限制；否决了直接写 `+0x125C` 字段（无法同步 UI/濒死红屏状态）。
  3. `CAI::GetEnemyLevel (vcall[+0x710])` 严格限制在 `BuildEnemyAttributionRecord` 存活态调用一次并缓存，死亡结算零解引用防崩溃。
  4. `TryResetAllUpgrades` 保留旧 4 参兼容重载并新增三色主签名，确保 UI 与外部调用平滑升级；7 项现行锁定参数（`0.12s/46.0/30.0/40.0/12.0/20.0/0.0`）原样保留。
- **影响**：`tools/native/{config,yamato_progression}.{h,cpp}`、`tools/native/{yamato_combat,yamato_upgrade_ui,yamato_renderer}.cpp`、`tools/patcher/templates/{configure_mod,install}.ps1`、`docs/INSTALL.md`。
- **证据**：`tools/native/build_plugin.ps1` 构建 `dist/msacm32.dll` (1,031,168 B, EXIT=0)；全 native TU `g++ -Wall` 零警告；`configure_mod.ps1`/`install.ps1` UTF-8 BOM (`EF BB BF`) 与 PS Parser 零错误；`qwen_max` 异构复审全核心项 PASS。游戏实机验收待人工执行。
- **回滚**：切回 `main`（`v0.5.3`）或 `git revert` 本分支提交；旧 INI 自动兼容新键默认值。
