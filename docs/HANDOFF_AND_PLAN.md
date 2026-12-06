# DL1 × DMC5 维吉尔【阎魔刀 & 幻影剑】完整设计规划与跨会话交接档案

> **最后更新**：2026-12-06 00:37 (+08:00)  
> **仓库路径**：`f:\DL1-ModDev\mods\dl1-dmc5-yamato`（分支 `main`，Tag `v0.2.1`）  
> **当前阶段**：**`v0.2.1` 已完成实机验收并构建独立发布包 `release/DL1-DMC5-Yamato-v0.2.1.zip`！** 在 `v0.2.0` 全套双轨次元斩/8 层 DX11 GrabPass 视觉/零视角抖动/塔楼塑料椅圣坛基线上，完成了按 DMC5 原版 `ui1008`（`Enemy_HP_Target_V2.mmtr` + `Noise_ALP.tex`）1:1 逆向重制的 **程序化冰青锁定血量环**（伪 3D 半球外锐内雾、双层极坐标流动噪波、11:30 顺时针双针尖新月缺口、尖锋亮边、10f 入锁收缩与 15f 解锁雾散，并追加 `yamato_vfx_gpu.bin` 槽位 13 同步部署至游戏目录）。游戏内已部署同步并通过用户实机验收，`PROC_DL=0`，`EnableTestPresetPlayback=0`。

---

## 一、版本路线图与已锁定需求边界

| 版本 / 阶段 | 包含内容 | 状态 |
| :--- | :--- | :--- |
| **`v0.1.0`（一期基线）** | 阎魔刀（`wp08_000`）高模/世界模/材质/商店图标 + 彻底截断原版轻重击与右键投掷 + 居合连段/疾走居合/上挑/虚空斩/空中兜割 + 完整纳刀「咔嗒」（Noto）回魔 + 初版次元斩（JC/JJC）+ 幻影剑（`wp08_001`）全五式 + 10 格紫色 DT 槽 + 按住 `Shift` 双层 12 等分血量瞄准环 + 多模组无损共存 | **已完成并合并入 `v0.2.0`** |
| **`v0.2.0`** | 双轨毫秒级次元斩/完美 4 连手感重制 + Capcom 原生 13 贴图 `YFX1` 资产包 & DX11 GrabPass `REV_Z` 8 层绚丽次元斩视觉（含 Round 13 球心通透降曝与去灰盘）+ 1P 视角垂直抖动根治 + 塔楼楼顶白色塑料椅与收鞘阎魔刀圣坛实景获取 + 旧蓝图隐藏兼容桩与静默清理 | **已完成实机验收、落档、打包并打 Tag `v0.2.0`** |
| **`v0.2.1`（本里程碑）** | 按本机 DMC5 `ui1008.gui` + `Enemy_HP_Target.mdf2` + `Enemy_HP_Target_V2.mmtr` 1:1 逆向重制程序化冰青锁定血量环（原厂 `Noise_ALP.tex` 扩充 `YFX1` 至 14 贴图、伪 3D 半球外锐内雾、11:30 顺时针双针尖新月缺口、10f 入锁凝结 / 15f 解锁雾散、预乘混合与 DL1 外晕补偿） | **已完成实机验收、部署、打包并打 Tag `v0.2.1`** |
| **后续可选（1P 刀鞘与居合动作精修）** | 1P 待机态刀入鞘视觉表现（参考 `F:\DL1-ModDev\reference\minecraft-slashblade`）与居合/ComboA 动作及 2D 纳刀闪光挂点对齐 3D 刀鞘护手 | **按用户指令暂缓冻结，待明确重启** |
| **`v0.2.2`（成长与 UI 定稿，待开工）** | **红/紫魔魂石独立成长体系 + 鬼泣风升级界面 + 右上角瞬态魂石 HUD**：废弃共鸣并彻底抵消原版传奇加成，实装 12 阶本体/幻影剑红魂成长、4 招幻影剑技红魂解锁、8 把对称急袭剑、粉碎者紫魂三档 DT 扩容（默认耐玩 80 颗）、ESC 暂停菜单入口与 DMC5 原版魂石图标 HUD（见 [20261206-yamato-progression-and-orb-ui-spec.md](../research/20261206-yamato-progression-and-orb-ui-spec.md)） | **设计已定稿落档，待开工指令** |
| **二期（规划 `v0.3.0`）** | **次元斩·绝（Judgement Cut End, JCE）**：满 10 格紫色 DT 消耗释放全屏时空冻结、残影瞬移收刀碎屏大招（不做 SDT 真魔人槽与专注度槽） | 待启动 |
| **三期（规划 `v0.4.0`）** | **DMC5 连击评价系统（Style Rank D → SSS）**：实时招式多样性与无伤连段徽章，并注入 `g_cfg.styleRankMul` 动态放大 DT 回复效率 | 待启动 |

### 已锁定的核心设计铁律

1. **键位严格还原 DMC5 PC 默认键鼠（`dmc5_yamato.ini` 可配）**：
   - `鼠标左键 (LMB)`：阎魔刀居合挥砍 + 后台并行蓄力（`500ms` 独立硬门槛）松键释放次元斩；
   - `鼠标右键 (RMB)`：幻影剑全五式（点按单发 / 长按+方向键进阶剑阵，含 `120ms` 同帧松键宽容窗）；
   - `左 Shift (LShift)`：硬锁定目标（双层瞄准血量环，配合 `W / S / S→W` 派生方向技）；`MMB / LAlt` 切锁。
2. **100% 移除原版轻/重击与右键投掷 + 零视角抖动**：
   - 挂钩 `WeaponMeleeController::OnAction (0x00DB3720)` 与 `WeaponThrowController::OnAction (0x00DD1120)` 截断原版动作并保护耐力；
   - `TryReadBoneWorldMtxReadOnly` 纯只读读取骨骼世界矩阵（严禁调用 `IModelObject::PointLocalToWorld` 破坏引擎祖辈脏标志），1P 动画剥离相机骨并归零 `CameraShakeDef`。
3. **次元斩（JC）与 1 普 + 3 完（4 连）完美次元斩（JJC）及 8 层 DX11 视觉**：
   - Track A 独立 `500ms` 硬门槛 `ChargeTracker` + `Filter=64` 截断 + 起跳 `≤70ms` 静默预蓄；Track B `MoveSpec`（地面 `68ms` / 空中 `85ms` 黄金窗，普通 3 段 / 完美 9 段归一化伤害权重 `3.30×/3.60×`，空中悬停滞空，JJC #1/#2 `Force=0` 滞留、JJC #3 终结双通道布娃娃爆裂斩飞）；
   - DX11 GrabPass（兼容 MSAA Resolve / sRGB 自动线性校准 / `REV_Z` 深度连续前景保护）+ Capcom 13 贴图 `YFX1`（`8.37 MB`）+ 8 层绚丽光效（中空低心峰 `Mode 6` 球外冰青 Bloom 云、宽色散 3D 棱镜斜环 + 黑靛暗弧 + 副环、通透冰青玻璃折射内壳、锐利穿心刀丝、高压电弧、星河晶簇 + 3D 玻璃碎片、终末外扩震波与宏阔暗烟崩塌涡旋）。
4. **塔楼楼顶塑料椅圣坛获取 & 旧档兼容铁律**：
   - 仅在 `slums_interior` 以 `SetSerializable(false)` 动态生成塑料椅 `(260.525, 250.884, 79.206)` 与左侧斜靠收鞘阎魔刀，零地图 `.exp` 冲突、零存档实体残留；未持刀时靠近按 `[F]` 调用 `IPlayerCheat::GiveItem` 获取，支持 `[Shrine]` 1s 热重载；
   - 旧蓝图 `UniqueSaveID(12011/12012)` 保持隐藏兼容桩并在入图后由 `MaybePurgeLegacyYamatoCraftplans` 静默清理旧档残留蓝图，不伤及已有 `DMC5_Yamato` 本体。
5. **幻影剑全五式（固定伤害 `360.0`）与纯图形原版 UI（零伤害数字）**：
   - 单发（0 DT 并发不打断纳刀，扫掠线段命中、尸死即消 / 插墙 `2.0s`）、圆阵 6 剑（每剑 3 击碎裂）、急袭 7 剑、烈风 6 剑垂直布娃娃挑飞、五月雨 17 剑 `2.8s` `SetDontApplyAnim` 强定身；
   - 左上角 `(60, 138)` 10 格紫色 DT 槽（菜单自动隐藏）+ 目标胸口 DMC5 原版 `ui1008` 程序化冰青锁定血量环（自动隐藏原版头顶矩形血条）。

---

## 二、全量决策笔记索引（`.agents/notes/`，共 19 份）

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

---

## 三、最新仓库关键文件与 `v0.2.1` 核心产物哈希（2026-12-06 校验）

### 1. 仓库关键文件索引
- **逆向与帧数据规格书**：
  - [20261201-dmc5-yamato-and-dl1-hooks-spec.md](../research/20261201-dmc5-yamato-and-dl1-hooks-spec.md)、[20261201-dl1-fx-dx11-signatures.md](../research/20261201-dl1-fx-dx11-signatures.md)
  - [20261204-dmc5-yamato-complete-framedata.md](../research/20261204-dmc5-yamato-complete-framedata.md)、[20261204-dmc5-jc-jce-live-capture-spec.md](../research/20261204-dmc5-jc-jce-live-capture-spec.md)
  - [20261206-yamato-progression-and-orb-ui-spec.md](../research/20261206-yamato-progression-and-orb-ui-spec.md)（12 阶红/紫魔魂石独立成长、8 把急袭剑、ESC 升级界面与右上角瞬态魂石 HUD 定稿）
- **资产与脚本工具链**：
  - [build_yamato_msh.py](../tools/msh/build_yamato_msh.py)、[build_shrine_assets.py](../tools/msh/build_shrine_assets.py)、[build_yamato_textures.py](../tools/tex/build_yamato_textures.py)、[build_yamato_icon.py](../tools/ui/build_yamato_icon.py)
  - [extract_vfx_assets.py](../tools/dmc5_extract/extract_vfx_assets.py)、[build_yamato_audio.py](../tools/scripts/build_yamato_audio.py)、[build_yamato_fx.py](../tools/fx/build_yamato_fx.py)、[build_yamato_anims.py](../tools/scripts/build_yamato_anims.py)、[build_coexist_pak.py](../tools/scripts/build_coexist_pak.py)
- **原生插件（`msacm32.dll`）**：
  - [dllmain.cpp](../tools/native/dllmain.cpp)、[chain_detour.h](../tools/native/chain_detour.h)、[engine_types.h](../tools/native/engine_types.h)、[config.h](../tools/native/config.h)、[config.cpp](../tools/native/config.cpp)
  - [yamato_combat.cpp](../tools/native/yamato_combat.cpp)（>100KB，分段读 ≤200 行）、[yamato_renderer.cpp](../tools/native/yamato_renderer.cpp)（>100KB，分段读 ≤200 行）、[yamato_shrine.h](../tools/native/yamato_shrine.h)、[yamato_shrine.cpp](../tools/native/yamato_shrine.cpp)
- **增量叠注器、发布打包与自动化验收**：
  - [yamato_patcher.cpp](../tools/patcher/yamato_patcher.cpp)（>100KB）、[build_ymtp_bundle.py](../tools/patcher/build_ymtp_bundle.py)、[make_release_bundle.py](../tools/patcher/make_release_bundle.py)、`tools/patcher/templates/{install,uninstall,configure_mod,backup_saves}.ps1`（全部 `EF BB BF` UTF-8 BOM）
  - `tools/test/{assert_jc_presets.py,play_input_preset.py,jc_feel_presets.json,tower_rooftop_spot.json}`

### 2. `v0.2.1` 核心成品哈希（`dist/`、`release/DL1_DMC5_Yamato_v0.2.1/`、`release/DL1-DMC5-Yamato-v0.2.1.zip` 与游戏目录已校验）
| 产物路径 | 大小 | SHA-256 |
| :--- | ---: | :--- |
| `release/DL1-DMC5-Yamato-v0.2.1.zip`（63 entries，含 28 WAV、8 单包 YMTP 与 3 个 GPU 资产包） | `19,497,375 B` (`18.59 MB`) | `DC661F56FC303E5523AF6681397C42D72F054A02374F1DD725C04E0DB5B2217C` |
| `dist/msacm32.dll`（`v0.2.1` 原版 `ui1008` 冰青锁定环 + Round 13 球心降曝 + 塑料椅圣坛，与游戏目录一致） | `535,552 B` | `2CC90482A22AACC34A42AFB8CDA58589967FE5D083DD98075A10429D8373CA43` |
| `dist/dmc5_yamato_assets.ymtp`（含塑料椅 + 收鞘阎魔刀 + 无相机通道动画 + 零震屏 FX） | `4,249,223 B` | `06A0389A8FF7CEC520B82433A8461C817FC82C7B918EDF31C025B0D02900E954` |
| `dist/yamato_vfx_gpu.bin`（Capcom 14 贴图含 `Noise_ALP` + 球体/碎块 `YFX1` 资产包，与游戏目录一致） | `8,629,768 B` | `402931A0A0AA07A77BC2131FB6919BDED07F716BF54A1E0A1467712BA4F77D72` |
| `dist/scabbard_gpu.bin`（阎魔刀 3D 刀鞘 GPU 网格缓存） | `4,284,320 B` | `A8025449A7BE792F4E65007193263DEA263F1AF8C7081BDEBB1551C4B758DA59` |
| `dist/mirage_blade_gpu.bin`（星体幻影剑 GPU 网格缓存） | `435,596 B` | `8FD836D612EF63D6D985BF30434786C7E1756255799A4ACD7F9DBF3037A0DB24` |
| `dist/dmc5_yamato.csb`（25 轨维吉尔原版音效库） | `970,020 B` | `230F3B437A3DE5B25FEF058CD26B40AFE1C95B20C0A870A7F3DAEC7CF357F314` |
| `dist/yamato_patcher.exe` | `348,672 B` | `CB109F66ABE454D37C9D2976B5D8F9491CD462B76980E3C1CCBB57C9031F7884` |
| `dist/DMC5_Yamato.pak`（独立版，含旧蓝图隐藏兼容桩） | `59,272 B` | `3DFEC52058C62612D6138D2D662189E55B17874E0EFDE659F2BDCDE82CC3EE6C` |
| `dist/DMC5_Yamato_Coexist.pak`（本机预融合共存版） | `60,253 B` | `41C6783A849C28D67C552A24B149980F1D98AE9DA22BBCCE14833AF819EBFB7D` |
| `dist/DMC5_Yamato_text_cn.pak` | `434,602 B` | `27A3467D73DEC3459DA80653788E6EE7EBCCB9C1F080C928D4EE2DFF9A4C324B` |

---

## 四、下一阶段极简接力清单（Next Session TODO）

以下方向按用户指示暂缓或待后续开启，按需择一启动：

1. **【暂缓项，待解冻】1P 刀鞘待机态与第一人称拔刀/居合动作精修**：
   - 待机态实现「刀在鞘内」1P 表现（参考录屏 `F:\DL1-ModDev\reference\minecraft-slashblade` 拔刀剑模组与 ComboA 动作），并对齐 2D 纳刀星芒挂点至 3D 刀鞘护手（当前 `dl1次元斩2.mp4 F0191` 仍沿用 `[107.8]` 守势锚点）。
2. **【二期主线】次元斩·绝（Judgement Cut End, JCE）**：
   - 满 10 格紫色 DT 槽释放全屏时空冻结、角色残影瞬移、满屏裂隙与收刀碎屏终结大招（严守不加 SDT 真魔人槽与专注度槽）。
3. **【三期主线】DMC5 Style Rank（D → SSS）纯图形连击评价系统**：
   - 实时计算招式多样性与无伤连段，驱动右上角纯图形评价徽章并联动 `g_cfg.styleRankMul` 动态加速 DT 回复。
4. **【可选微调】中文字库缺 `阎`（`U+960E`）字模处理**：
   - 若希望规避 DL1 原版中文字库缺字，可调整 `patches/texts/newtexts_cn.json` 后重跑 `build_coexist_pak.py` 与 `make_release_bundle.py`。
