# 《消逝的光芒 1》×《鬼泣 5》阎魔刀与幻影剑模组 — 安装与配置指南

## 1. 环境与单机安全须知

- **适用版本**：Steam 正版《消逝的光芒 1》（Dying Light 1, x64 1.55，支持全区服 / 加强版 / 决定版）。
- **单人离线要求**：因本模组包含原生插件 `msacm32.dll`（接管居合状态机、DX11 次元斩/幻影剑渲染、塑料椅圣坛交互与锁定瞄准环），请仅在 **单人 / 离线模式** 下使用，并在游戏在线选项中关闭 **VAC 安全游戏** 与 **暗夜猎手入侵（Be the Zombie）**。
- **多模组零冲突共存**：
  - 原生 DLL 占用空闲系统代理槽 `msacm32.dll`，通过 `ChainDetour64` 自动串联已安装的 `avifil32.dll`（MGRR 高频刀/村雨）、`winmm.dll`（HP 伤害数字）、`msvfw32.dll`（安全区动刀）；
  - 容器资源由 `yamato_patcher.exe` 建立 `.backup-pre-yamato` 增量快照无损叠注；
  - DLMM 脚本包由 `install.ps1` 在本地实时扫描 `mods\mods.ini` 中全部前置 `.pak` 动态融合生成，**无需安装 Python 或任何开发环境**。

## 2. 一键安装步骤

1. 将发布包 `DL1-DMC5-Yamato-v0.2.0.zip` **完整解压**到任意文件夹。
2. （推荐）双击 `Backup_Saves.bat`，自动将 Steam `239140` 存档备份到当前目录。
3. 确保游戏已完全退出，双击 `Install_Mod.bat`：
   - 自动识别 Steam 游戏目录，按回车确认；
   - 选择游戏内词条语言（`1` 简体中文 / `2` English）；
   - 等待数秒完成 8 个容器包的增量注入、音频、VFX/幻影剑/刀鞘 GPU 资产包部署及 DLMM 动态合并。

## 3. 游戏内获取方式与旧档兼容说明 (`v0.2.0`)

- **塔楼楼顶白色塑料椅圣坛**：前往贫民窟【塔楼楼顶】面向远山与黄色塔吊的边缘，即可看到维吉尔的白色塑料椅及左侧斜靠的收鞘阎魔刀；未持有阎魔刀时靠近并看向刀身，按 `[F]` 即可直接入手阎魔刀。
- **旧存档零崩溃兼容**：旧版初始锻造/魔力共鸣蓝图已停用并改为隐藏兼容桩；旧存档进图后原生插件会自动静默清理背包中残留的旧蓝图条目，同时 100% 保留你已拥有的阎魔刀本体与其他模组装备。

## 4. 无损卸载步骤

1. 完全退出游戏。
2. 双击 `Uninstall_Mod.bat`：
   - 自动通过 `.backup-pre-yamato` 将 8 个容器无损还原至安装阎魔刀前的状态（**高频刀等已装模组 100% 完好保留**）；
   - 自动清理 `mods\mods.ini` 中的 `DMC5_Yamato` 条目，并将 `msacm32.dll`、`dmc5_yamato.csb` 与 `dmc5_yamato.ini` 配置备份归档至 `installer\uninstalled_archive\<时间戳>\`。

## 5. 参数调整（`Configure_Mod.bat` / `dmc5_yamato.ini`）

双击 `Configure_Mod.bat` 或编辑游戏根目录 `dmc5_yamato.ini` 可随时调整：
- `[UI] ReticleBlueTheme`：`0` = DMC5 原版荧光青翠绿 `#3CE882`（默认），`1` = 维吉尔冰青蓝 `#45C8FF`
- `[MirageBlades] FixedDamage`：幻影剑单发固定伤害（默认 `360.0`）
- `[MirageBlades] ScaleWithResonance`：`0` = 严格固定伤害（默认），`1` = 按共鸣倍率等比成长
- `[JudgementCut] ChargeThresholdMs / JustWindowGroundMs / JustWindowAirMs`：次元斩蓄力门槛与完美窗口（默认 `500ms / 68ms / 85ms`）
- `[DevilTrigger] InitialRunes`：进游戏初始紫色魔力格数（默认 `3.0`，上限 `10` 格）
- `[Shrine]`：塔楼楼顶塑料椅圣坛开关（`Enabled=1`）、坐标/偏航角、收鞘刀偏移/倾角及交互键（默认 `F`，支持游戏内 1s 热重载）
