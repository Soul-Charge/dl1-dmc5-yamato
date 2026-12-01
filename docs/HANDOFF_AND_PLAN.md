# DL1 × DMC5 维吉尔【阎魔刀 & 幻影剑】完整设计规划与跨会话交接档案

> **最后更新**：2026-12-01 22:35 (+08:00)  
> **仓库路径**：`f:\DL1-ModDev\mods\dl1-dmc5-yamato`（分支 `main`）  
> **当前阶段**：**一期（`v0.1.0`）全部代码、模型、材质、音效、增量补丁器与动态多模组安装包已 100% 构建并部署进本机游戏目录，且已通过载入存档与蓝图解锁验证；仅剩最后一步「锻造装备 + 出安全区录屏实测各招式手感与微调」即可收官一期。**

---

## 一、三期总体路线图与已锁定需求边界（严禁偏离）

| 阶段 | 包含内容 | 状态 |
| :--- | :--- | :--- |
| **一期 (`v0.1.0`)** | 阎魔刀（`wp08_000`）高模/世界模/材质/商店图标 + 彻底移除原版轻重击与右键投掷 + 居合连段/疾走居合/上挑/虚空斩/空中兜割 + 完整纳刀「咔嗒」（Noto）回魔 + 次元斩（JC）与最高 3 连完美次元斩（JJC） + 幻影剑（`wp08_001`）全五式 + 左上角 **10 格紫色 DT 魔力槽** + 按住 `Shift` 的 **DMC5 双层 12 等分弧段血量瞄准环** | **代码与部署已完成，待实机出招微调验收** |
| **二期 (`v0.2.0`)** | **次元斩·绝（Judgement Cut End, JCE）**：当 10 格紫色 DT 槽蓄满时可消耗全部 10 格 DT 发动全屏时空冻结、角色残影瞬移收刀碎屏大招（不做 SDT 真魔人槽与专注度槽） | 待一期实机验收后开启 |
| **三期 (`v0.3.0`)** | **DMC5 连击评价系统（Style Rank D → C → B → A → S → SS → SSS）**：实时计算招式多样性与无伤连段，驱动右上角纯图形评价徽章，并把实时倍率注入 `g_cfg.styleRankMul` 动态放大 DT 回复效率 | 待二期完成后开启 |

### 已与用户确认锁死的 6 条核心设计铁律

1. **键位严格还原 DMC5 PC 默认键鼠（`dmc5_yamato.ini` 可配）**：
   - `鼠标左键 (LMB)`：阎魔刀居合挥砍 + 按住后台并行蓄力松键释放次元斩；
   - `鼠标右键 (RMB)`：幻影剑（点按单发 / 长按+方向键释放 4 种进阶剑阵）；
   - `左 Shift (LShift)`：硬锁定目标（投射双层瞄准血量环，配合 `W / S / S→W` 派生方向技）；
   - `鼠标中键 (MMB) / 左 Alt`：锁定状态下手动切换目标。
2. **100% 移除原版轻击、原版蓄力重击与右键举刀瞄准（零手感打架）**：
   - 挂钩 `WeaponMeleeController::OnAction (0x00DB3720)` 与 `WeaponThrowController::OnAction (0x00DD1120)`，手持 `DMC5_Yamato` 时彻底截断原版 `ACT_ATTACK (0x44)`、`ACT_CHARGE_ATTACK (0x45)`、`ACT_WEAPON_THROW (0x12)`、`ACT_WEAPON_ZOOM (0x8B)`，强制清零弹刀反弹标志与空耐力王八拳，耐力恒定满值。
3. **次元斩（JC）与完美连续次元斩（JJC）帧级手感**：
   - 按下 `LMB` **零延迟立即挥出居合斩**，同时后台并行开始次元斩蓄力；
   - 收刀归入左下鲤口帧（`Combo A-1` 为 `440ms`，连发递进 `480→450→420ms`）在左下刀鞘与准星爆出蓝白十字星芒 + 蓄力嗡鸣；
   - **完美窗口**：地面 **`68ms`（4 帧）** / 空中 **`85ms`（5 帧）** 松开左键触发零前摇 **完美次元斩（JJC）**，最高支持连续 **3 连 JJC**（或 `1 普通 JC + 3 完美 JJC`，第 2 发及之后只认完美松键，三档升调原版音效 `yamato_jjc_00 → 01 → 02`）；
   - **空间球物理与视觉**：每道球固定 3 段切割；JJC #1/#2 设 `Force=0` 滞留防止把僵尸炸出球外，JJC #3 第 3 段触发 `DamageType_Push(20) + Cut(1)` 双通道布娃娃爆裂斩飞；双层 3D 视觉由 `IFXManager` 世界坐标 `StandardDef` 立体弧光簇 + DX11 暗紫蓝空间裂隙球壳共同构成。
4. **幻影剑全 5 招机制（固定伤害，不做基于速度的物理计算）**：
   - 伤害固定为 `MirageBlades.FixedDamage = 360.0`（默认纯固定伤害，INI 可选是否随魔力共鸣缩放）；
   - 命中墙壁/地面：**插在表面固定 `2.0s` 后消失**；
   - 单发与急袭命中僵尸：**插在僵尸身上跟随移动，超时（`3.5s`）或僵尸一旦死亡（`IsDead()`）立即消失**；
   - **五式清单**：
     1. **单发幻影剑**（点按 `RMB`，`0 DT`）：零硬直并发，绝不打断阎魔刀挥砍与完整纳刀回魔；
     2. **圆阵幻影剑**（未锁长按 `RMB` 松开，`1 DT`）：周身 6 剑顺时针公转护身，持续切割并硬直贴身僵尸，每剑切满 3 次独立碎裂，支持圆阵未散时转阵；
     3. **急袭幻影剑**（`Shift + W + 长按 RMB` 松开，`1 DT`）：背后拱门列阵 7 剑，机枪式连珠齐射；
     4. **烈风幻影剑**（`Shift + S + 长按 RMB` 松开，`1 DT`）：锁定目标腰际生成 6 剑圆环，悬停 `0.52s` 后对穿收束，将冲击源置于目标脚底正下方触发双通道 Ragdoll **把僵尸垂直打飞上天**；
     5. **五月雨幻影剑**（`Shift + S→W [280ms] + 长按 RMB` 松开，`1 DT`）：目标头顶 `5.5m` 召唤 17 把幻影剑垂直倾泻，插地 `2.0s` 消失，同时清零水平速度 + 调 `IModelObject::SetDontApplyAnim(enemy+0x18, true)` **强力定身冻结 `2.8s`**。
5. **紫色 DT 魔力槽（一期直接 10 格上限）**：
   - 初始进入游戏默认 `3.0 / 10` 格（可在 `Configure_Mod.bat` 或 `dmc5_yamato.ini` 调为 `10` 格方便测试）；
   - 回复途径：近战/幻影剑命中微回、完美次元斩奖励（`+0.35` 格）、**完整纳刀「咔嗒」（Noto）大幅回魔**（打完招式后不移动/不出招取消后摇，短收刀 `+0.50` 格、三连终结振血长收刀 `+1.20` 格、突进/上挑/虚空斩/兜割收刀 `+0.85` 格，伴随紫色魔力槽脉冲高亮）。
6. **纯图形原版 UI（严禁做任何伤害数字显示！）**：
   - 按住 `Shift` 锁定时，自动隐藏原版头顶矩形血条，在目标胸口投影 DMC5 `EnemyGaugeGUI + LockOnMarkGUI` **双层瞄准环**：内圈 4 枚 45° 收缩三角指针 + 外圈 **12 等分逆时针消退弧段血量环**（`100%~25%` 荧光青翠绿 `#3CE882`，`<25%` 绯红 `#FF4A3D`，受击瞬间闪白 + 鲜红延迟残影追赶）。

---

## 二、已完成资产、源码架构与修复记录

### 1. 仓库关键文件索引
- **逆向规格书**：[20261201-dmc5-yamato-and-dl1-hooks-spec.md](../research/20261201-dmc5-yamato-and-dl1-hooks-spec.md)、[20261201-dl1-fx-dx11-signatures.md](../research/20261201-dl1-fx-dx11-signatures.md)
- **DMC5 解包工具链**：`tools/dmc5_extract/`（解出阎魔刀 `11,529v / 18,081t`、幻影剑 `4,096v / 7,060t`、12 张贴图与 52 条精选原版维吉尔 WAV）
- **DL1 资产生成工具链**：[build_yamato_msh.py](../tools/msh/build_yamato_msh.py)、[build_yamato_textures.py](../tools/tex/build_yamato_textures.py)、[build_yamato_icon.py](../tools/ui/build_yamato_icon.py)、[build_yamato_audio.py](../tools/scripts/build_yamato_audio.py)、[build_yamato_fx.py](../tools/fx/build_yamato_fx.py)、[build_yamato_anims.py](../tools/scripts/build_yamato_anims.py)、[build_coexist_pak.py](../tools/scripts/build_coexist_pak.py)
- **原生插件（`msacm32.dll`）**：[dllmain.cpp](../tools/native/dllmain.cpp)、[chain_detour.h](../tools/native/chain_detour.h)、[yamato_combat.cpp](../tools/native/yamato_combat.cpp)（注意：文件 >100KB，读取时须指定 `StartLine/EndLine` 单次 ≤200 行）、[yamato_renderer.cpp](../tools/native/yamato_renderer.cpp)、[audio_mixer.h](../tools/native/audio_mixer.h)、[config.cpp](../tools/native/config.cpp)
- **多模组无损叠注器与安装包**：[yamato_patcher.cpp](../tools/patcher/yamato_patcher.cpp)（>100KB，分段读取）、[build_ymtp_bundle.py](../tools/patcher/build_ymtp_bundle.py)、[make_release_bundle.py](../tools/patcher/make_release_bundle.py)、`tools/patcher/templates/{install,uninstall,configure_mod,backup_saves}.ps1`（全部已验 `EF BB BF` UTF-8 BOM）
- **独立成品发布包**：`release/DL1_DMC5_Yamato_v0.1.0/` 与 `release/DL1-DMC5-Yamato-v0.1.0.zip`（`13.92 MB`）

### 2. 本机游戏目录当前实装状态（已真机验证通过项）
1. **8 个资源包已全部增量叠注（`--status` 全绿 `[PATCHED]`）**：
   - `DW\Data\{common_meshes_PC,weapons_PC,menu_shop_items_PC,common_anims_PC,slums_PC,old_town_PC}.rpack`、`DW\Data\optimized_dx11.mp`、`DW_DLC17\Data\wasteland_PC.rpack` 均已生成 `.backup-pre-yamato` 快照并叠注成功；
   - `mods\mods.ini` 已动态融合全部前置模组（含 `MGRR_HF_Blades.pak`），挂载 `DMC5_Yamato.pak` 与 `DMC5_Yamato_text_cn.pak`；
   - 真机截图已确认：玩家背包内原有的 **`高频刀` / `高频村雨`** 模型的红刃自发光、图标与中文词条 100% 完好无损。
2. **`msacm32.dll` 链式 Hook 与载入存档验证通过**：
   - `G:\SteamLibrary\steamapps\common\Dying Light\mods\DMC5_Yamato\dmc5_yamato.log` 实测输出：
     - `PolyAudioPool initialized: 28/28 Vergil SFX WAVs loaded`
     - `Hooks installed: wmcAct=1 wtcAct=1 dur=1(chain=1) hit=1(chain=1) anim=1(chain=1) vtbl=1`
     - `DX11 SwapChain vtable hooked` + `Loaded wp08_001 Mirage Blade 3D GPU mesh: 4096 verts, 21180 indices`
   - 已修复并提交（Commit `3c4a82f`）载入地图时的 `CSessionDI -> view(+0xC0) -> cam(+0x50)` 相机链、`IGSObject::GetFXManager(player+0x28)`、`IModelObject::SetDontApplyAnim(enemy+0x18)` 与 HLSL `row_major float4x4 uViewProj`，**实测成功载入贫民窟存档零闪退**。

---

## 三、下一会话无缝接力清单（Next Session TODO）

1. **【可选词条微调】处理原版中文字库缺 `阎`（`U+960E`）字模问题**：
   - 真机截图 `20261201-221920-151-reach-dev-blueprints-f-step2.jpg` 证实：`Craftplan_DMC5_Yamato` 与 `Craftplan_DMC5_Yamato_Resonance` 已在「图纸 → 开发者图纸」正常解锁且可直接制造 10 把，但因 DL1 原版中文字库无 `阎` 字，显示为 **`魔刀 [10]`** 与 **`魔刀·魔力共鸣`**。
   - 选项 A：在 `patches/texts/newtexts_cn.json` 中改为 `Yamato (魔刀)` 或 `维吉尔魔刀`（零字库改动，重跑 `install.ps1` 的动态合并仅需 1 秒）；
   - 选项 B：提取 `DataCn.pak` 的位图字体纹理补入 `阎` 字形。
2. **【核心实机录屏验收】使用升级后的 `game-debug` MCP（或派发 Hydrogen 子代理）跑完 5 组实测**：
   - **Step A（锻造与装备）**：在「图纸 → 开发者图纸」选中 `魔刀 [10]` 按 `Enter` 锻造 → 切回「物品栏」装备至快捷武器槽 → 返回大世界确认手握阎魔刀且左上角出现 **10 格紫色 DT 魔力槽**；
   - **Step B（居合连段 + 纳刀回魔录屏）**：在安全区外空地用 `game_run_macro(..., record=True)` 实测 `LMB` 居合三连、停顿派生，以及停止按键等待完整纳刀「咔嗒」声回复紫色 DT 格数；
   - **Step C（次元斩 & 三连完美次元斩录屏）**：用精确毫秒宏（`mouse_down(left)` → `wait 455ms` → `mouse_up(left)` 连续 3 次）实测左下蓝白十字星芒、3D 空间裂隙球与三连 JJC 第 3 发爆裂斩飞；
   - **Step D（硬锁定双层血量瞄准环 + 方向居合技）**：对活体丧尸按住 `LShift` 截屏核验胸口 12 等分青翠绿/绯红逆时针消退瞄准环（且原版矩形血条已隐藏），并测 `Shift+W+LMB`（疾走居合）、`Shift+S+LMB`（居合上挑飞天）、`Shift+S→W+LMB`（虚空斩聚怪减速）；
   - **Step E（幻影剑全五式录屏）**：若 DT 不足先在 `dmc5_yamato.ini` 设 `InitialRunes=10.0` 或靠收刀攒满，依次录屏验证：① 单发插墙 `2.0s` 消散 & 插丧尸死即消、② 圆阵 6 剑公转护身硬直、③ 急袭 7 剑连射、④ 烈风腰际成环垂直打飞丧尸、⑤ 五月雨 17 剑坠地定身 `2.8s`。
3. **根据实机画面做数值/视觉精调**（刀光大小、球壳透明度、完美帧宽容度、音效音量），打 Tag 发布 `v0.1.0` 正式版，随后按需进入二期「次元斩·绝（JCE）」。
