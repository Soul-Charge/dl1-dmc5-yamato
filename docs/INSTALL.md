# 《消逝的光芒 1》×《鬼泣 5》阎魔刀与幻影剑模组 — 安装与配置指南

## 1. 环境与单机安全须知

- **适用版本**：Steam 正版《消逝的光芒 1》（Dying Light 1, x64 1.55，支持全区服 / 加强版 / 决定版）。
- **单人离线要求**：因本模组包含原生插件 `msacm32.dll`（接管精简居合状态机、原生 1P PBR 刀鞘、红/紫魔魂石独立成长与 ESC 强化界面、DX11 次元斩/幻影剑渲染、塑料椅圣坛交互与锁定瞄准环），请仅在 **单人 / 离线模式** 下使用，并在游戏在线选项中关闭 **VAC 安全游戏** 与 **暗夜猎手入侵（Be the Zombie）**。
- **多模组零冲突共存**：
  - 原生 DLL 占用空闲系统代理槽 `msacm32.dll`，通过 `ChainDetour64` 自动串联已安装的 `avifil32.dll`（MGRR 高频刀/村雨）、`winmm.dll`（HP 伤害数字）、`msvfw32.dll`（安全区动刀）；
  - 容器资源由 `yamato_patcher.exe` 建立 `.backup-pre-yamato` 增量快照无损叠注（`rpack` Section `0xF0` 严格 160B 顶点段对齐）；
  - DLMM 脚本包由 `install.ps1` 在本地实时扫描 `mods\mods.ini` 中全部前置 `.pak` 动态融合生成，**无需安装 Python 或任何开发环境**；主菜单内置 VFS 挂载自检与防毁档红框警报。

## 2. 一键安装步骤

1. 将发布包 `DL1-DMC5-Yamato-v0.3.0.zip` **完整解压**到任意文件夹。
2. （推荐）双击 `Backup_Saves.bat`，自动将 Steam `239140` 存档备份到当前目录。
3. 确保游戏已完全退出，双击 `Install_Mod.bat`：
   - 自动识别 Steam 游戏目录，按回车确认；
   - 选择游戏内词条语言（`1` 简体中文 / `2` English）；
   - 选择红魂价格（0 稳健 / 1 主线默认 / 2 硬核原价，安装参数 -RedOrbPreset）；
   - 选择紫魔魂石 DT 扩容需求档位（`0` 稳健 14 颗 / `1` 耐玩 18 颗默认 / `2` 硬核 45 颗，写入 `dmc5_yamato.ini [Progression] PurpleOrbPreset`）；
   - 选择蓝魔魂石最大生命扩容需求档位（`0` 稳健 120 颗 / `1` 耐玩 200 颗默认 / `2` 硬核 320 颗，写入 `dmc5_yamato.ini [Progression] BlueOrbPreset`）；
   - 等待数秒完成 8 个容器包的增量注入、音频、VFX/幻影剑 GPU 资产包部署及 DLMM 动态合并。

## 3. 游戏内获取方式、独立成长与旧档兼容 (`v0.3.0`)

- **塔楼楼顶白色塑料椅圣坛**：前往贫民窟【塔楼楼顶】面向远山与黄色塔吊的边缘，踏上天台扇区即可看到维吉尔的白色塑料椅及左侧斜靠的收鞘阎魔刀；未持有阎魔刀时靠近并看向刀身，按 `[F]` 即可直接入手阎魔刀。
- **红/紫/蓝魔魂石独立成长与 ESC 升级界面**（`BalanceRevision=3`）：按 `ESC` 暂停进入「阎魔刀强化」，消耗击杀掉落的红魔魂石升级 12 阶阎魔刀本体伤害（`30 ~ 10,000`）、12 阶幻影剑基础伤害（`3 ~ 800`）与 4 招 1-DT 进阶幻影剑技（圆阵 / 8 剑急袭 / 烈风 / 五月雨），消耗粉碎者掉落的紫魔魂石扩容 3→10 格 DT 魔人槽，消耗 AlphaVolatile 与剧情 BOSS 掉落的蓝魔魂石扩容 10 级最大生命（每级 `+30` MaxHP）（进度持久化于 `mods\DMC5_Yamato\yamato_progression.ini`）。
- **旧存档零崩溃兼容**：旧版初始锻造/魔力共鸣蓝图已停用并改为隐藏兼容桩；旧存档进图后原生插件会自动静默清理背包中残留的旧蓝图条目，同时 100% 保留你已拥有的阎魔刀本体与其他模组装备。

## 4. 无损卸载步骤

1. 完全退出游戏。
2. 双击 `Uninstall_Mod.bat`：
   - 自动通过 `.backup-pre-yamato` 将 8 个容器无损还原至安装阎魔刀前的状态（**高频刀等已装模组 100% 完好保留**）；
   - 自动清理 `mods\mods.ini` 中的 `DMC5_Yamato` 条目，并将 `msacm32.dll`、`dmc5_yamato.csb` 与 `dmc5_yamato.ini` 配置备份归档至 `installer\uninstalled_archive\<时间戳>\`。

## 5. 参数调整（`Configure_Mod.bat` / `dmc5_yamato.ini`）

双击 `Configure_Mod.bat` 或编辑游戏根目录 `dmc5_yamato.ini` 可随时调整（旧版 INI 首次启动会自动平滑迁移未修改的旧默认倍率至 `BalanceRevision=3`，同时保留玩家手动改项）：
- `[Progression] RedOrbPreset` 控制红魂价格。配置工具第 8 项，重启游戏生效。主线档四招共 28,000 红魂，稳健档对主线档刀 4～10 级、剑 3～10 级与后三招再优惠 20%，硬核档保留原价。传送门价格不变。新购买按购买档位退款，旧档未记录的项目按主线档计算。
- `[Progression] PurpleOrbPreset`：紫魔魂石 DT 扩容档位（`0` 稳健 14 / `1` 耐玩 18 默认 / `2` 硬核 45，游戏内只读，永不回退已扩容格数）
- `[Progression] BlueOrbPreset`：蓝魔魂石最大生命扩容档位（`0` 稳健 120 / `1` 耐玩 200 默认 / `2` 硬核 320，仅影响尚未解锁的生命上限阶梯，永不回退已扩容等级）
- `[UI] ReticleBlueTheme`：`0` = DMC5 原版冰青锁定环（默认），`1` = 维吉尔深蓝锁定环
- `[YamatoMoves] ComboA1DamageMul / RapidSlashDamageMul / RapidSlashDashDist / RapidSlashCooldownSec`：居合拔刀一闪与疾走居合倍率（默认 `0.85` / `1.50`）、疾走冲刺目标距离（默认 `15.0m`，全地形贴附）与疾走冷却（默认 `1.80s`）
- `[JudgementCut] ChargeThresholdMs / NormalDamageMul / Jjc12DamageMul / Jjc3FinisherDamageMul`：次元斩蓄力门槛与各段倍率（默认 `500.0ms` / `1.50` / `3.00` / `3.60`，三连完美总伤 `9.60×`）
- `[DevilTrigger] InitialRunes`：进游戏初始紫色魔力格数（默认 `3.0`，上限 `10` 格）
- `[JudgementCutEnd] HoldKeyVK / PressDelaySec / HoldDurationSec`：次元斩·绝长按触发键（默认 `90` 即 `Z` 键）、短按防误触延迟（默认 `0.22s`）与满蓄自动释放时长（默认 `1.80s`，需满 10 格 DT，旧 INI 启动自动回填）
- `[Shrine]`：塔楼楼顶塑料椅圣坛开关（`Enabled=1`）、坐标/偏航角、收鞘刀偏移/倾角及交互键（默认 `F`，支持游戏内 1s 热重载）
