# DL1 × DMC5 维吉尔【阎魔刀 & 幻影剑】完整设计规划与跨会话交接档案

> **最后更新**：2026-12-07 10:02 (+08:00)  
> **仓库路径**：`f:\DL1-ModDev\mods\dl1-dmc5-yamato`（分支 `feat/progression-iaido-scabbard` 拟 `--no-ff` 合并入 `main` 并打附注 Tag `v0.3.0`）  
> **当前阶段**：**`v0.3.0` 全部特性与缺陷根治已完成实机全绿验收（含连续 5/5 次完整冷重启验收、分级僵尸伤害重平衡打桩验收、旧 INI 自动迁移与 ESC 强化界面验收），准备合并入 `main` 并打 Tag `v0.3.0`！** 核心里程碑涵盖：① 红/紫魔魂石独立成长体系、鬼泣风 ESC 升级界面、DMC5 原厂质感 6 层贴图紫色 DT 魔人槽与右上角瞬态魂石 HUD（`YFX1` 扩充至 22 贴图）；② 精简居合剑术（左键聚焦单发居合拔刀一闪 + 地面疾走居合 + 次元斩/完美 4 连，移除冗余连段与空中悬浮）+ 同源锁死原生 1P PBR 刀鞘（退役旧 DX11 投影刀鞘）+ 5 重游戏态渲染门禁；③ 全招式伤害重平衡（`0.65 / 1.00 / 2.00 / 5.00 / 5.60`、`kMirageDmg 4..750`、疾走归一化与撞墙去叠伤、`BalanceRevision=2` 旧 INI 无损自动迁移）；④ 原生 `Data3.pak`/`DataCn.pak` 零竞态同步 + 主菜单 VFS 挂载防毁档警报；⑤ 切图悬垂指针 `lastWmc` UAF 根治（`PurgeCrossLevelCombatState` + PE `SizeOfImage` 虚表边界硬防线）、塔楼塑料椅 `IPhysicsBind -> IPhysicsConfig` 类型混淆修复与 `rpack` Section `0xF0` 160B 顶点段对齐根治隐身问题。

---

## 一、版本路线图与已锁定需求边界

| 版本 / 阶段 | 包含内容 | 状态 |
| :--- | :--- | :--- |
| **`v0.1.0`（一期基线）** | 阎魔刀（`wp08_000`）高模/世界模/材质/商店图标 + 彻底截断原版轻重击与右键投掷 + 居合连段/疾走居合/上挑/虚空斩/空中兜割 + 完整纳刀「咔嗒」（Noto）回魔 + 初版次元斩（JC/JJC）+ 幻影剑（`wp08_001`）全五式 + 10 格紫色 DT 槽 + 按住 `Shift` 双层 12 等分血量瞄准环 + 多模组无损共存 | **已完成并合并入 `v0.2.0`** |
| **`v0.2.0`** | 双轨毫秒级次元斩/完美 4 连手感重制 + Capcom 原生 13 贴图 `YFX1` 资产包 & DX11 GrabPass `REV_Z` 8 层绚丽次元斩视觉（含 Round 13 球心通透降曝与去灰盘）+ 1P 视角垂直抖动根治 + 塔楼楼顶白色塑料椅与收鞘阎魔刀圣坛实景获取 + 旧蓝图隐藏兼容桩与静默清理 | **已完成实机验收、落档、打包并打 Tag `v0.2.0`** |
| **`v0.2.1`** | 按本机 DMC5 `ui1008.gui` + `Enemy_HP_Target.mdf2` + `Enemy_HP_Target_V2.mmtr` 1:1 逆向重制程序化冰青锁定血量环（原厂 `Noise_ALP.tex` 扩充 `YFX1` 至 14 贴图、伪 3D 半球外锐内雾、11:30 顺时针双针尖新月缺口、10f 入锁凝结 / 15f 解锁雾散、预乘混合与 DL1 外晕补偿） | **已完成实机验收、部署、打包并打 Tag `v0.2.1`** |
| **`v0.3.0`（本里程碑）** | **红/紫魔魂石独立成长 + 鬼泣风 ESC 强化 UI + DMC5 原厂质感 DT 魔人槽与瞬态魂石 HUD + 精简居合与原生 1P PBR 刀鞘 + 全招式伤害重平衡与旧 INI 自动迁移 + 原生 `Data3/DataCn` 零竞态同步与 VFS 防毁档警报 + 切图 UAF 与塑料椅 160B 顶点对齐根治**（详见 [20261206-yamato-progression-and-orb-ui-spec.md](../research/20261206-yamato-progression-and-orb-ui-spec.md) 与 [20261206-yamato-iaido-scabbard-streamline-spec.md](../research/20261206-yamato-iaido-scabbard-streamline-spec.md)） | **已完成全部实机验收（含 5/5 冷重启），待 `--no-ff` 合并入 `main` 并打 Tag `v0.3.0`** |
| **二期（规划 `v0.4.0`）** | **次元斩·绝（Judgement Cut End, JCE）**：满 10 格紫色 DT 消耗释放全屏时空冻结、残影瞬移收刀碎屏大招（不做 SDT 真魔人槽与专注度槽） | 待启动 |
| **三期（规划 `v0.5.0`）** | **DMC5 连击评价系统（Style Rank D → SSS）**：实时招式多样性与无伤连段徽章，并注入 `g_cfg.styleRankMul` 动态放大 DT 回复效率 | 待启动 |

### 已锁定的核心设计铁律

1. **键位严格还原 DMC5 PC 默认键鼠（`dmc5_yamato.ini` 可配）**：
   - `鼠标左键 (LMB)`：精简居合拔刀一闪（`IaiSlash`, `0.65×`）+ 后台并行蓄力（`500ms` 独立硬门槛）松键释放次元斩；`Shift + W + LMB`（地面）释放疾走居合（`Rapid Slash`, `1.00×`）；
   - `鼠标右键 (RMB)`：幻影剑全五式（点按单发 / 长按+方向键 4 招红魂解锁进阶剑阵，含 `120ms` 同帧松键宽容窗）；
   - `左 Shift (LShift)`：硬锁定目标（DMC5 `ui1008` 冰青锁定血量环）；`MMB / LAlt` 切锁。
2. **原生 1P PBR 刀鞘 + 零视角抖动 + 5 重渲染门禁 + 跨切图零 UAF**：
   - 挂钩 `WeaponMeleeController::OnAction (0x00DB3720)` 与 `WeaponThrowController::OnAction (0x00DD1120)` 截断原版动作并保护耐力；
   - 原生 `ModelObject` 1P PBR 刀鞘与 `wpnModel` 同源锁死（左下红线 `26.8°` 待机、次元斩 `+10cm` 同轴微出鞘、拔刀隐藏与归鞘同步，彻底退役旧 DX11 投影刀鞘）；`TryReadBoneWorldMtxReadOnly` 零写引擎脏标志，1P 动画剥离相机骨并归零 `CameraShakeDef`；
   - 全部 3D/2D 战斗 Pass 统一接入 5 重 `gameplayOk` 门禁；`TickCombatFrame` 实时追踪 `player`/`ILevel` 并经 `PurgeCrossLevelCombatState` 零解引用清场，所有虚表调用均受 `engine`/`gamedll` PE `SizeOfImage` 硬边界守卫。
3. **双轨次元斩（JC）与 1 普 + 3 完（4 连）完美次元斩（JJC）及 8 层 DX11 视觉**：
   - Track A 独立 `500ms` 硬门槛 `ChargeTracker` + `Filter=64` 截断 + 起跳 `≤70ms` 静默预蓄；Track B `MoveSpec`（地面 `68ms` / 空中 `85ms` 黄金窗，空中遵循原版真实重力零悬浮/零升力；重平衡倍率 `普通 JC 2.00×` 3 段、`JJC #1/#2 5.00×` 9 段、`JJC #3 终结 5.60×` 9 段爆裂斩飞、三连总伤 `15.60×`，JJC 下限钳位 `2.5×`）；
   - DX11 GrabPass（兼容 MSAA Resolve / sRGB 自动线性校准 / `REV_Z` 深度连续前景保护）+ Capcom 22 贴图 `YFX1`（`9.29 MB`）+ 8 层绚丽光效。
4. **塔楼楼顶塑料椅圣坛获取 & 旧档兼容铁律**：
   - 仅在 `slums_interior` 玩家踏上天台扇区后以 `SetSerializable(false)` 动态生成塑料椅 `(260.525, 250.884, 79.206)` 与左侧斜靠收鞘阎魔刀，配合 `CPhysicsBind::vtbl[+0xD0] -> IPhysicsConfig::StopPhysics` 静止锁死与 `rpack` Section `0xF0` 160B 顶点段对齐，实机 5/5 冷重启验证清晰可见带实时阴影且 `drift=0.0000m`；未持刀时按 `[F]` 获取；
   - 旧蓝图 `UniqueSaveID(12011/12012)` 保持隐藏兼容桩并在入图后由 `MaybePurgeLegacyYamatoCraftplans` 静默清理，不伤及已有 `DMC5_Yamato` 本体。
5. **独立红/紫魔魂石成长、幻影剑全五式与 DMC5 原厂图形 UI**：
   - 彻底抵消原版传奇加成，12 阶阎魔刀本体（`35..9,000`）+ 12 阶幻影剑（`4..750`）+ 4 招 1-DT 幻影剑技（圆阵 6 剑 / 急袭 **8 剑对称齐射** / 烈风 6 剑垂直布娃娃挑飞 / 五月雨 17 剑 `2.8s` 定身）红魂成长，粉碎者掉落紫魂三档扩容 3→10 格 DT（安装器/配置工具设定，游戏内 ESC 强化页只读展示）；
   - 左上角 DMC5 原厂质感紫色 DT 魔人槽 + 右上角瞬态红/紫魔魂石 HUD + 目标胸口 `ui1008` 程序化冰青锁定血量环 + 主菜单 VFS 挂载自检警报。

---

## 二、全量决策笔记索引（`.agents/notes/`，共 27 份）

### `v0.1.0` 基线与 Round 1~7 实机修复（2026-12-01 ~ 2026-12-04）
1. [20261201-yamato-phase1-architecture.md](../.agents/notes/20261201-yamato-phase1-architecture.md) — 一期架构、资产管线与增量叠注基线。
2. [20261202-fix-craftitem-abi-crash.md](../.agents/notes/20261202-fix-craftitem-abi-crash.md) — 修复 `Hook_CraftItem` 第 5 参 64 位 ABI 截断与共鸣偏移。
3. [20261204-fix-player-wmc-abi-audit.md](../.agents/notes/20261204-fix-player-wmc-abi-audit.md) — **Round 1**：`GetLocalPlayer`、`WMC* (+0x0C10)`、4 处 Hook ABI 与主线程 `TickCombatFrame`。
4. [20261204-fix-menu-deadlock-hud-idlefx.md](../.agents/notes/20261204-fix-menu-deadlock-hud-idlefx.md) — **Round 2**：DT 槽下移至 `(60, 138)`、剔除待机半环与原子重入保护。
5. [20261204-fix-cmenulevel-menu-probe.md](../.agents/notes/20261204-fix-cmenulevel-menu-probe.md) — **Round 3**：无锁直读 `CMenuLevel (+0xA98/+0xAA0)` 菜单门禁。
6. [20261204-fix-ground-camfwd-raytest-fx.md](../.agents/notes/20261204-fix-ground-camfwd-raytest-fx.md) — **Round 4**：修正 Chrome Engine 6 `-Z` 视锥反向、`Raytest` 参数与 1P 刀光重绘。
7. [20261204-fix-isinair-rapidslash-jcsphere.md](../.agents/notes/20261204-fix-isinair-rapidslash-jcsphere.md) — **Round 5**：修复 `IsInAir` 反演、`RapidSlash` 遇墙即停与初版 Fresnel 球壳。
8. [20261204-fix-mirage-sweep-spatial-hit.md](../.agents/notes/20261204-fix-mirage-sweep-spatial-hit.md) — **Round 6**：幻影剑扫掠线段防穿模、`SpatialMgr` 脚底原点高度补偿与胸表露柄。
9. [20261204-fix-maxhp-ragdoll-pin-grace.md](../.agents/notes/20261204-fix-maxhp-ragdoll-pin-grace.md) — **Round 7**：`enemy->vcall[+0x148](-1)` 真静态 `maxHP`、`IsTargetRagdollActive` 解锁五月雨 `2.8s` 定身与 `120ms` 松键宽容窗。

### `v0.2.0` 次元斩重制、防抖动与塔楼塑料椅圣坛（2026-12-04 ~ 2026-12-06）
10. [20261204-jc-feel-dual-track-overhaul.md](../.agents/notes/20261204-jc-feel-dual-track-overhaul.md) — FPS 无关毫秒双轨状态机、完美 9 段权重归一化修复与 opt-in QPC 预设回放器（`14/14 PASS`）。
11. [20261204-upgrade-jc-jjc-vfx-grabpass.md](../.agents/notes/20261204-upgrade-jc-jjc-vfx-grabpass.md) — DMC5 原生 VFX 资源解包 `YFX1`、DX11 GrabPass 折射 + sRGB 线性校准与 4 轮实机校准。
12. [20261205-jc-visual-overhaul.md](../.agents/notes/20261205-jc-visual-overhaul.md) — Round 1–6 视觉终验：`REV_Z` 深度前景保护、`3D jce_glass_debris` 碎块、守势姿态统一与配置键清理。
13. [20261205-fix-camera-jitter-and-checkpoint.md](../.agents/notes/20261205-fix-camera-jitter-and-checkpoint.md) — Round 8–10 根治 `PointLocalToWorld` 写脏标志引起的 16ms 视角垂直抖动（`bag_diff_mean=0.0945`）并剥离相机骨/震屏。
14. [20261205-jc-vfx-r11-polish.md](../.agents/notes/20261205-jc-vfx-r11-polish.md) — Round 11：基于实测 13 贴图几何重修 `PS_JcSphere`/`PS_Tex3D`/`PS_Shard` 去粗糙感与去白靶心/彩纸碎片。
15. [20261205-jc-vfx-r12-spectacle.md](../.agents/notes/20261205-jc-vfx-r12-spectacle.md) — Round 12：对照 `dl1次元斩2.mp4` 实装 8 层 DMC5 完整绚丽感（宽色散 3D 棱镜斜环、黑靛暗弧、星河晶簇、终末震波与宏阔暗烟涡旋、延长视觉寿命）。
16. [20261205-jc-vfx-r13-core-exposure.md](../.agents/notes/20261205-jc-vfx-r13-core-exposure.md) — Round 13：对照 `dl1次元斩3.mp4` 外科手术式修复球心 `100%` 死白过曝与 `F0158` 回涌乳灰圆盘，外围 7 层保持 `96%–112%` 原样华丽度并获用户实机验收。
17. [20261205-clean-yamato-blueprints-save-compat.md](../.agents/notes/20261205-clean-yamato-blueprints-save-compat.md) — 停用初始锻造/共鸣蓝图，改为隐藏旧档兼容桩 + 入图自动清理残留蓝图。
18. [20261205-tower-rooftop-plastic-chair-shrine.md](../.agents/notes/20261205-tower-rooftop-plastic-chair-shrine.md) — 贫民窟塔楼楼顶白色塑料椅 + 收鞘阎魔刀动态圣坛实装与 `[F]` 拾取实机闭环验收。

### `v0.2.1` DMC5 原版 `ui1008` 锁定环重制（2026-12-06）
19. [20261206-dmc5-ui1008-lockon-ring.md](../.agents/notes/20261206-dmc5-ui1008-lockon-ring.md) — 逆向本机 DMC5 `Enemy_HP_Target_V2.mmtr` + `ui1008.gui` + `Noise_ALP.tex`，以程序化 DX11 着色器 1:1 替换旧 12 分段环并获实机验收。

### `v0.3.0` 独立成长、精简居合、原生 1P 刀鞘与全链路稳定性根治（2026-12-06 ~ 2026-12-07）
20. [20261206-iaido-streamline-native-scabbard.md](../.agents/notes/20261206-iaido-streamline-native-scabbard.md) — 独立成长 UI、DMC5 原厂 DT 槽/魂石 HUD、精简居合、原生 1P PBR 刀鞘、5 重渲染门禁与安装器紫魂档位三选一。
21. [20261206-playtest-r2-scabbard-lock-and-fixes.md](../.agents/notes/20261206-playtest-r2-scabbard-lock-and-fixes.md) — 1P 刀鞘同源 `wpnModel` 锁死、左下红线 `+26.8°` 待机、`+10cm` 同轴微出鞘、560ms 居合节奏、5× 疾走与 UI 静音。
22. [20261206-fix-shrine-chair-ode-tunneling.md](../.agents/notes/20261206-fix-shrine-chair-ode-tunneling.md) — 塔楼塑料椅静止控制与天台生成门禁演进。
23. [20261206-native-data3-sync-and-vfs-guard.md](../.agents/notes/20261206-native-data3-sync-and-vfs-guard.md) — 原生 `Data3.pak`/`DataCn.pak` 零竞态同步脚本 `sync_native_data3.py` 与主菜单 VFS 挂载防毁档红框警报。
24. [20261206-fix-level-change-uaf-crash.md](../.agents/notes/20261206-fix-level-change-uaf-crash.md) — 根治切图 `lastWmc` 悬垂指针 UAF（`0xC0000005` DEP）并全面加装 PE `SizeOfImage` 虚表边界硬防线与 `PurgeCrossLevelCombatState`。
25. [20261207-fix-shrine-physicsbind-crash.md](../.agents/notes/20261207-fix-shrine-physicsbind-crash.md) — 修复 `yamato_shrine.cpp` 将 `IPhysicsBind*` 误作 `IPhysicsConfig*` 的类型混淆崩溃，改为经 `vtbl[+0xD0]` 安全获取并调用 `StopPhysics`。
26. [20261207-yamato-damage-rebalance.md](../.agents/notes/20261207-yamato-damage-rebalance.md) — 全招式伤害重平衡（`0.65/1.00/2.00/5.00/5.60`、`kMirageDmg 4..750`、疾走归一化与撞墙去叠伤、`BalanceRevision=2` 旧 INI 无损自动迁移与 UI 动态倍率预览）。
27. [20261207-fix-plastic-chair-vb-160-alignment.md](../.agents/notes/20261207-fix-plastic-chair-vb-160-alignment.md) — 实机 2×2 二分锁定并根治 `rpack` Section `0xF0` 顶点段 160B (`LCM(20,32)`) 对齐缺口导致的塑料椅隐身，5/5 冷重启实机验收全绿。

---

## 三、最新仓库关键文件与 `v0.3.0` 核心构建产物哈希（2026-12-07 校验）

### 1. 仓库关键文件索引
- **逆向与规格书（`research/`）**：
  - [20261201-dmc5-yamato-and-dl1-hooks-spec.md](../research/20261201-dmc5-yamato-and-dl1-hooks-spec.md)、[20261201-dl1-fx-dx11-signatures.md](../research/20261201-dl1-fx-dx11-signatures.md)
  - [20261204-dmc5-yamato-complete-framedata.md](../research/20261204-dmc5-yamato-complete-framedata.md)、[20261204-dmc5-jc-jce-live-capture-spec.md](../research/20261204-dmc5-jc-jce-live-capture-spec.md)
  - [20261206-dl1-progression-engine-offsets.md](../research/20261206-dl1-progression-engine-offsets.md)、[20261206-dmc5-dt-orb-ui-assets.md](../research/20261206-dmc5-dt-orb-ui-assets.md)
  - [20261206-yamato-progression-and-orb-ui-spec.md](../research/20261206-yamato-progression-and-orb-ui-spec.md)、[20261206-yamato-iaido-scabbard-streamline-spec.md](../research/20261206-yamato-iaido-scabbard-streamline-spec.md)
- **资产与脚本工具链**：
  - [build_yamato_msh.py](../tools/msh/build_yamato_msh.py)、[build_shrine_assets.py](../tools/msh/build_shrine_assets.py)、[build_yamato_textures.py](../tools/tex/build_yamato_textures.py)、[build_yamato_icon.py](../tools/ui/build_yamato_icon.py)
  - [extract_vfx_assets.py](../tools/dmc5_extract/extract_vfx_assets.py)、[build_yamato_audio.py](../tools/scripts/build_yamato_audio.py)、[build_yamato_fx.py](../tools/fx/build_yamato_fx.py)、[build_yamato_anims.py](../tools/scripts/build_yamato_anims.py)、[build_coexist_pak.py](../tools/scripts/build_coexist_pak.py)、[sync_native_data3.py](../tools/scripts/sync_native_data3.py)
- **原生插件（`msacm32.dll`）**：
  - [dllmain.cpp](../tools/native/dllmain.cpp)、[chain_detour.h](../tools/native/chain_detour.h)、[engine_types.h](../tools/native/engine_types.h)、[config.h](../tools/native/config.h)、[config.cpp](../tools/native/config.cpp)
  - [yamato_combat.cpp](../tools/native/yamato_combat.cpp)（>100KB，分段读 ≤200 行）、[yamato_renderer.cpp](../tools/native/yamato_renderer.cpp)（>100KB，分段读 ≤200 行）、[yamato_scabbard.cpp](../tools/native/yamato_scabbard.cpp)、[yamato_shrine.cpp](../tools/native/yamato_shrine.cpp)、[yamato_progression.cpp](../tools/native/yamato_progression.cpp)、[yamato_hud_dmc5.cpp](../tools/native/yamato_hud_dmc5.cpp)、[yamato_upgrade_ui.cpp](../tools/native/yamato_upgrade_ui.cpp)
- **增量叠注器、发布打包与自动化验收**：
  - [yamato_patcher.cpp](../tools/patcher/yamato_patcher.cpp)（>100KB）、[build_ymtp_bundle.py](../tools/patcher/build_ymtp_bundle.py)、[make_release_bundle.py](../tools/patcher/make_release_bundle.py)、`tools/patcher/templates/{install,uninstall,configure_mod,backup_saves}.ps1`（全部 `EF BB BF` UTF-8 BOM）
  - `tools/test/{assert_jc_presets.py,play_input_preset.py,jc_feel_presets.json,tower_rooftop_spot.json}`

### 2. `v0.3.0` 核心构建产物哈希（`dist/` 2026-12-07 实测）
| 产物路径 | 大小 | SHA-256 |
| :--- | ---: | :--- |
| `dist/msacm32.dll`（`v0.3.0` 全量特性 + 伤害重平衡 + 切图 UAF 根治 + 天台塑料椅静止锁） | `738,816 B` | `37467D881BF7BA034446B298F67277E2456DD7CC445D501AD1B6E21B668EC650` |
| `dist/dmc5_yamato_assets.ymtp`（8 容器增量补丁，含 160B 对齐塑料椅 + 原生 1P PBR 刀鞘 + 新居合动画） | `4,320,789 B` | `D2DA138F57F297ED0504D682B5AED3583FAB34B53C0613D2744E717068F52FB9` |
| `dist/yamato_patcher.exe`（支持 Section `0xF0` 160B 对齐增量叠注） | `348,672 B` | `C815C3DC1A7D1FC2F55D3FE803FF2226DEAA46D67886AF9D78FDAD046C088575` |
| `dist/yamato_vfx_gpu.bin`（Capcom 22 贴图含锁定环/红紫魂石/DT 槽 6 贴图 + 9 网格 `YFX1`） | `9,744,008 B` | `F617B391BD4685E94E267E2FB010437BE8C97015DE3A069306018E07ABCCB2DA` |
| `dist/mirage_blade_gpu.bin`（星体幻影剑 GPU 网格缓存） | `435,596 B` | `8FD836D612EF63D6D985BF30434786C7E1756255799A4ACD7F9DBF3037A0DB24` |
| `dist/dmc5_yamato.csb`（25 轨维吉尔原版音效库） | `970,020 B` | `230F3B437A3DE5B25FEF058CD26B40AFE1C95B20C0A870A7F3DAEC7CF357F314` |
| `dist/DMC5_Yamato.pak`（独立版，含旧蓝图隐藏兼容桩） | `59,272 B` | `3DFEC52058C62612D6138D2D662189E55B17874E0EFDE659F2BDCDE82CC3EE6C` |
| `dist/DMC5_Yamato_text_cn.pak` | `434,602 B` | `27A3467D73DEC3459DA80653788E6EE7EBCCB9C1F080C928D4EE2DFF9A4C324B` |
| `dist/Data3_cn.pak` / `dist/Data3_en.pak` | `493,852 B` / `570,526 B` | `B3FEAC9D...` / `6494E9E3...` |

> 注：合并 `v0.3.0` 后如需产出对外压缩包，执行 `python tools/patcher/make_release_bundle.py --version 0.3.0` 即可在 `release/` 生成 `DL1-DMC5-Yamato-v0.3.0.zip`（已忽略入库）。

---

## 四、下一阶段极简接力清单（Next Session TODO）

以下方向按用户指示排期至后续版本，按需择一启动：

1. **【二期主线 `v0.4.0`】次元斩·绝（Judgement Cut End, JCE）**：
   - 满 10 格紫色 DT 槽释放全屏时空冻结、角色残影瞬移、满屏裂隙与收刀碎屏终结大招（严守不加 SDT 真魔人槽与专注度槽）。
2. **【三期主线 `v0.5.0`】DMC5 Style Rank（D → SSS）纯图形连击评价系统**：
   - 实时计算招式多样性与无伤连段，驱动右上角纯图形评价徽章并联动 `g_cfg.styleRankMul` 动态加速 DT 回复。
3. **【可选微调】中文字库缺 `阎`（`U+960E`）字模处理**：
   - 若希望规避 DL1 原版中文字库缺字，可调整 `patches/texts/newtexts_cn.json` 后重跑 `build_coexist_pak.py` 与 `make_release_bundle.py`。
