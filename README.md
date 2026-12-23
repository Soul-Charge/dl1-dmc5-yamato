# DL1 × DMC5 阎魔刀（Yamato）与幻影剑模组 (`dl1-dmc5-yamato`)

[English](README_EN.md) · [下载完整安装包](https://github.com/Soul-Charge/dl1-dmc5-yamato/releases/latest) · [哔哩哔哩发布视频](https://www.bilibili.com/video/BV1hiUCz7EsK/)

为《消逝的光芒 1》(Dying Light 1, Steam / Epic 1.55 x64) 打造的《鬼泣 5》(Devil May Cry 5) 维吉尔专属武器与战斗系统模组。与工作区既有 `dl1-mgrr-hf-blades`（`avifil32.dll` 高频刀/村雨）、`dl1-hp-damage-numbers`（`winmm.dll`）、`dl1-safezone-weapons`（`msvfw32.dll`）及全部 DLMM `.pak` 模组实现 **100% 零冲突无损共存**。

## v0.10.0 · Epic 支持与界面语言

插件自动识别已适配的 Steam 和 Epic 1.55 文件组合。遇到未知或混装版本时会停止加载模组功能。Steam 沿用平台游戏语言，Epic 优先读取游戏文本语言，暂时读不到时参考 Windows 显示语言。简繁中文均显示简体中文，其余语言显示英文。强化菜单、拾取和战斗提示、传送门、存档警告与 F9 设置共用此选项。

如需单独指定模组语言，退出游戏后打开游戏根目录的 `dmc5_yamato.ini`，在已有的 `[UI]` 节修改 `Language`。保存并重启游戏即可，无需重装。

```ini
[UI]
Language=Auto
```

可选值为 `Auto`（自动）、`Chinese`（中文）或 `English`（英文）。此项只影响模组绘制的界面，物品名称仍随游戏文本语言显示。

## 安装与获取

解压完整包，关闭游戏，Steam 玩家可运行 `Backup_Saves.bat`，Epic 玩家请自行备份存档。运行 `Install_Mod.bat`，确认目标是对应平台下含 `DyingLightGame.exe` 的目录。仅在关闭 VAC 和入侵的单人离线模式使用。在贫民窟塔楼屋顶找到白色塑料椅，靠近左侧的阎魔刀按 **F** 拾取，再按 **Esc** 选择「阎魔刀强化」。

本版整合了次元斩·绝的场景切割与阎魔刀、高频刀的共存修复。启动时，插件通过 `runtime_coexist.mpak` 加载共存脚本，并在日志中分别报告两把武器的校验结果。天台神龛会校验拾取结果，取物失败时给出提示。

## 实装特性

1. **DMC5 原版资产提取与移植**：
   - 从本机 DMC5 KPKA v4 档案精确解包 `wp03_000.mesh`（阎魔刀 `11,529v / 18,081t` 含真柄头/栗形/金丝柄卷双材质合并图集）、`wp03_001.mesh`（星体幻影剑 `4,096v / 7,060t`）、25 张原生 VFX/UI 贴图（含锁定环 `Noise_ALP.tex`、红/紫魔魂石图标、维吉尔原厂质感 DT 魔人槽 6 层贴图及 JCE `water_caustics` / `magic_circle` / `glass_debris_nrm`）+ 12 个原生 3D 特效网格（`jc_prim_sphere` / 8 种 `jce_glass_debris` / `jce_field_pipe` / `jce_electric01..02`）打包为 `yamato_vfx_gpu.bin`（`YFX1`），以及 25 轨 `dmc5_yamato.csb` + **39 条** 44.1kHz 立体声维吉尔原版音效库（含 `pl0800_v_bst.bnk.2.x64.En` 原版语音 `"You shall die"` 与全部 11 条 JCE 6 阶段音轨）。
2. **塔楼楼顶白色塑料椅圣坛获取与旧档无损兼容**：
   - 运行时以非序列化 `ModelObject` 在贫民窟【塔楼楼顶】面向远山与黄色塔吊边缘（玩家踏上天台扇区后）动态生成维吉尔的白色塑料椅（含原版 PBR 贴图、碰撞体与实时阴影，`rpack` Section `0xF0` 严格 160B 顶点对齐 + `IPhysicsConfig::StopPhysics` 静止锁定）及左侧斜靠收鞘阎魔刀，靠近按 `[F]` 即可直接入手（支持 `dmc5_yamato.ini` `[Shrine]` 节 1s 热重载）；
   - 停用旧版锻造/魔力共鸣蓝图并保留隐藏兼容桩 + 进图静默清理，确保旧存档读档零崩溃且不伤及已有阎魔刀本体与其他模组。
3. **精简居合剑术 + 原生 1P PBR 刀鞘 + 100% 零视角抖动**：
   - 底层链式挂钩 `WeaponMeleeController::OnAction (0x00DB3720)` 与 `WeaponThrowController::OnAction (0x00DD1120)`，手持阎魔刀时彻底截断原版轻击、重击蓄力与右键举刀投掷，根除撞墙弹刀与空耐力王八拳；
   - 原生 1P PBR `ModelObject` 刀鞘与 `wpnModel` 同源锁定（左下红线 `26.8°` 收鞘待机、次元斩 `+10cm` 同轴微出鞘、拔刀隐藏与归鞘同步，旧 DX11 投影刀鞘已退役），纯只读骨骼矩阵访问 + 剥离 1P 动画相机骨与震屏，根治垂直视角抖动；
   - 左键聚焦精简居合核心招式：**单发居合拔刀一闪（`IaiSlash`, `0.65×`）**、**地面疾走居合（`Shift + W + LMB`, `Rapid Slash`, `1.00×` 归一化多段突进与撞墙去叠伤）**、**空中原版真实重力无悬浮拔刀**，以及 **完整纳刀「咔嗒」（Noto）大幅回复紫色 DT 魔力机制**。
4. **双轨帧级次元斩（JC）与 1 普 + 3 完（4 连）完美次元斩（JJC）及 8 层 DX11 GrabPass 视觉**：
   - FPS 无关毫秒双轨状态机：独立 `500ms` 蓄力硬门槛、`Filter=64` 截断、起跳 `≤70ms` 静默预蓄、`AttackReserve` 输入缓冲、空中回归原版真实重力（零悬浮/零升力）与严格 `1 普 + 3 完` 连斩判定（地面 `68ms` / 空中 `85ms` 黄金窗；重平衡默认倍率：普通 JC `2.00×` 3 段、完美 JJC `#1/#2` `5.00×` 9 段、`JJC #3` 终结 `5.60×` 9 段爆裂斩飞、三连总伤 `15.60×`；旧 INI 首次启动自动平滑迁移并保留玩家自定义改项）；
   - 全部 3D/2D 战斗 Pass 接入 5 重游戏态门禁，跨切图零解引用清场（`PurgeCrossLevelCombatState`）+ PE `SizeOfImage` 虚表边界硬防线；
   - DX11 GrabPass 折射球壳（自动 sRGB 线性校准 + `REV_Z` 场景深度连续前景遮挡保护）+ 8 层 DMC5 绚丽视觉（外圈中空 HDR 冰青 Bloom 云、宽色散 3D 棱镜斜环与黑靛暗弧、外延光丝与彩虹衍射梳、球心通透低曝内雾与锐利穿心刀丝、高压电弧、星河聚簇晶粒与 3D 玻璃碎片、终末外扩震波与宏阔暗烟崩塌涡旋）。
5. **幻影剑全 5 招（红魂 12 阶成长 · 插丧尸死即消 / 插墙 `2.0s` 消失）**：
   - **单发幻影剑**（点按 `RMB`，`0 DT`，默认可用）：零硬直并发（不打断居合与纳刀回魔），扫掠线段命中插在丧尸胸表跟随移动（超时或 `IsDead()` 立即消散），插墙 `2.0s` 消散；
   - **圆阵幻影剑**（未锁定长按 `RMB`，`1 DT`，红魂解锁）：周身 6 把幻影剑顺时针高速公转护身，持续切割硬直贴身丧尸（每剑命中 3 次碎裂，支持平滑转阵）；
   - **急袭幻影剑**（`Shift + W + 长按 RMB`，`1 DT`，红魂解锁）：背后拱门对称列阵 **8 把**幻影剑，机枪般连珠齐射；
   - **烈风幻影剑**（`Shift + S + 长按 RMB`，`1 DT`，红魂解锁）：目标腰际生成 6 剑圆环，悬停后对穿齐射，触发脚底正下方双通道冲击将丧尸 **垂直布娃娃挑飞上天**；
   - **五月雨幻影剑**（`Shift + S→W + 长按 RMB`，`1 DT`，红魂解锁）：目标头顶召唤 17 把剑雨垂直倾泻，插地 `2.0s` 消失并调用骨骼动画冻结 + 速度清零实现 **`2.8s` 强力定身**。
6. **独立红/紫魔魂石成长体系、鬼泣风 ESC 强化界面与 DMC5 原厂图形 HUD (`v0.3.0`)**：
   - **独立伤害主权**：彻底抵消原版传奇近战倍率干扰，击杀掉落红魔魂石（随敌人等级、血量与周目修正）与紫魔魂石，独立持久化于 `mods\DMC5_Yamato\yamato_progression.ini`（异步防抖落盘）；
   - **ESC 暂停菜单「阎魔刀强化」**：红魂提供稳健、主线（默认）、硬核原价三档，支持 12 阶阎魔刀本体强化（`30 ~ 10,000`）与实时派生伤害预览、12 阶幻影剑基础伤害强化（`3 ~ 800`）与 4 招 1-DT 幻影剑技红魂解锁、紫魔魂石扩容 3→10 格 DT 魔人槽（安装器/配置工具三档可选：`稳健 14` / `耐玩 18 默认` / `硬核 45`，游戏内只读展示防作弊）；
   - **DMC5 原版图形 HUD**：左上角血条下方 **维吉尔原厂质感紫色 DT 魔人槽**（3D 斜角框架 + 动态等离激元流雾 + 收刀回魔脉冲高亮）、右上角 **瞬态红/紫魔魂石 HUD**，以及按住 `Shift` 硬锁定目标胸口投射的 DMC5 `ui1008` **程序化冰青锁定血量环**（自动隐藏原版头顶矩形血条）；内置主菜单 VFS 挂载自检与防毁档红框警报。
7. **次元斩·绝（Judgement Cut End，JCE）**
   - **防误触长按、蓄力霸体与安全锁移**：满 10 格紫色 DT 时长按 **`Z` 键**（`HoldKeyVK=0x5A` 可配，旧 INI 自动回填 `[JudgementCutEnd]`）经 **`0.22s` 短按过滤**（`PressDelaySec`）确认后启动 Phase 1 冰蓝领域蓄势并播放原版语音 `"You shall die"`；蓄力起即开启全段 `Hook_TakeDamage` 免疫 + 首帧 `4.2m` 推开冲量与 `2.8m` 防抱摔近身屏障，并通过 `CODEPhysicsWalkFly` 速度/冲量接口与位置锚点在蓄力至 Phase 5 结算前安全锁定玩家移动（零键盘钩子、保留自然重力、含 `3.5m` 传送熔断）；中途松键立即停音解除且不扣 DT，蓄满 **`1.80s`** 自动全耗 10 格 DT 进入完整演出；
   - **冻结与结算**　蓄力完成后锁定范围内的敌对目标，归鞘后约 60 ms 结算乱斩和终结两段伤害。
   - **领域与切割**　地环沿地形展开，场景深度保护近景手臂和刀柄。五波刀光先后划过，刀痕、建筑、天幕和黑日沿同一组切面分区平移，保留各区内的直线轮廓。归鞘时刀镡闪光，随后镜片飞散，场景恢复。

## 本地完整复现构建流水线

在 DL1-ModDev 工作区内更新本机插件时，从工作区根目录运行 `pwsh -File tools/yamato/Deploy-Yamato.ps1 -GameRoot "<游戏目录>"`。它会核对整合历史，从已提交的原生源码构建，校验 DLL 并保留上一版。下方独立编译命令保留给本地测试和打包，日志标记为 `YamatoBuild revision=local`。

```powershell
# 1. 编译多模组无损增量补丁器 dist/yamato_patcher.exe 与原生插件 dist/msacm32.dll
powershell -ExecutionPolicy Bypass -File tools/patcher/build_patcher.ps1
powershell -ExecutionPolicy Bypass -File tools/native/build_plugin.ps1

# 2. 构建 DL1 模型（含塔楼塑料椅圣坛与原生 1P PBR 刀鞘）、贴图材质、图标、音频、VFX/UI 资产包、居合动画与共存脚本包
python tools/msh/build_yamato_msh.py
python tools/msh/build_shrine_assets.py
python tools/tex/build_yamato_textures.py
python tools/ui/build_yamato_icon.py
python tools/scripts/build_yamato_audio.py
python tools/dmc5_extract/extract_vfx_assets.py
python tools/fx/build_yamato_fx.py
python tools/scripts/build_yamato_anims.py
python tools/scripts/build_coexist_pak.py --game-root "<SteamLibrary>\steamapps\common\Dying Light" --pack

# 3. 打包 8 容器动态补丁总包 dist/dmc5_yamato_assets.ymtp 并跑共存沙盒自检（含 160B 顶点段对齐断言）
python tools/patcher/build_ymtp_bundle.py --run-sandbox-test

# 4. 组装免环境依赖一键安装发布包 release/DL1-DMC5-Yamato-v0.10.0.zip
python tools/patcher/make_release_bundle.py --version 0.10.0
```

安装、卸载与参数说明见 [docs/INSTALL.md](docs/INSTALL.md)。早期设计和历史构建记录见 [v0.4.2 交接档案](docs/HANDOFF_AND_PLAN.md)。

## 开源协议与游戏素材

本项目的原创源码、原生插件代码、构建及安装脚本和文档采用 [MIT 许可证](LICENSE)。

本模组是免费的非商业同人作品。《消逝的光芒》和《鬼泣 5》的商标、角色、模型、贴图、音频及其他游戏素材归 Techland、Capcom 等相应权利人所有。MIT 许可证不涵盖这些第三方内容，包括安装包中的相关素材。

玩家请从 [Releases](https://github.com/Soul-Charge/dl1-dmc5-yamato/releases/latest) 下载 `DL1-DMC5-Yamato-v*.zip` 完整安装包。GitHub 自动生成的 `Source code` 压缩包仅供开发使用。
