# DL1 × DMC5 维吉尔【阎魔刀 & 幻影剑】完整设计规划与跨会话交接档案

> **最后更新**：2026-12-04 10:43 (+08:00)  
> **仓库路径**：`f:\DL1-ModDev\mods\dl1-dmc5-yamato`（分支 `main`）  
> **当前阶段**：**一期（`v0.1.0`）已完成 7 轮实机测试与源码/特效/打包迭代，零崩溃；`T01~T18` 中已实机验证 `15 项 + 3 子项 PASS`（`T01~T09`、`T11~T16`、`T17a`、`T18a/T18b`），剩余 `T10`（`<25%` 绯红终帧）与 `T17b`（Round 7 2.8s 定身实拍）均已在 Round 7 修复并通过独立静态复核及启动日志验证（因用户指令暂停实机测试暂未补拍终帧）。最终独立发布包与 ZIP 已同步重建完毕。**

---

## 一、三期总体路线图与已锁定需求边界（严禁偏离）

| 阶段 | 包含内容 | 状态 |
| :--- | :--- | :--- |
| **一期 (`v0.1.0`)** | 阎魔刀（`wp08_000`）高模/世界模/材质/商店图标 + 彻底移除原版轻重击与右键投掷 + 居合连段/疾走居合/上挑/虚空斩/空中兜割 + 完整纳刀「咔嗒」（Noto）回魔 + 次元斩（JC）与最高 3 连完美次元斩（JJC） + 幻影剑（`wp08_001`）全五式 + 左上角 **10 格紫色 DT 魔力槽** + 按住 `Shift` 的 **DMC5 双层 12 等分弧段血量瞄准环** | **Round 1~7 修复与最终发布包已收口；15/18 全项 + 3 子项实机 PASS，仅余 T10/T17b 2 处终帧待下次开机补拍** |
| **二期 (`v0.2.0`)** | **次元斩·绝（Judgement Cut End, JCE）**：当 10 格紫色 DT 槽蓄满时可消耗全部 10 格 DT 发动全屏时空冻结、角色残影瞬移收刀碎屏大招（不做 SDT 真魔人槽与专注度槽） | 待一期最终 2 帧补验后开启 |
| **三期 (`v0.3.0`)** | **DMC5 连击评价系统（Style Rank D → C → B → A → S → SS → SSS）**：实时计算招式多样性与无伤连段，驱动右上角纯图形评价徽章，并把实时倍率注入 `g_cfg.styleRankMul` 动态放大 DT 回复效率 | 待二期完成后开启 |

### 已与用户确认锁死的 6 条核心设计铁律

1. **键位严格还原 DMC5 PC 默认键鼠（`dmc5_yamato.ini` 可配）**：
   - `鼠标左键 (LMB)`：阎魔刀居合挥砍 + 按住后台并行蓄力松键释放次元斩；
   - `鼠标右键 (RMB)`：幻影剑（点按单发 / 长按+方向键释放 4 种进阶剑阵，含 `120ms` 同帧松键宽容窗）；
   - `左 Shift (LShift)`：硬锁定目标（投射双层瞄准血量环，配合 `W / S / S→W` 派生方向技）；
   - `鼠标中键 (MMB) / 左 Alt`：锁定状态下手动切换目标。
2. **100% 移除原版轻击、原版蓄力重击与右键举刀瞄准（零手感打架）**：
   - 挂钩 `WeaponMeleeController::OnAction (0x00DB3720)` 与 `WeaponThrowController::OnAction (0x00DD1120)`，手持 `DMC5_Yamato` 时彻底截断原版 `ACT_ATTACK (0x44)`、`ACT_CHARGE_ATTACK (0x45)`、`ACT_WEAPON_THROW (0x12)`、`ACT_WEAPON_ZOOM (0x8B)` 等白名单动作，强制清零弹刀反弹标志与空耐力王八拳，耐力恒定满值。
3. **次元斩（JC）与完美连续次元斩（JJC）帧级手感**：
   - 按下 `LMB` **零延迟立即挥出居合斩**，同时后台并行开始次元斩蓄力；
   - 收刀归入左下鲤口帧（`Combo A-1` 为 `440ms`，连发递进 `480→450→420ms`）在左下刀鞘与准星爆出蓝白十字星芒 + 蓄力嗡鸣；
   - **完美窗口**：地面 **`68ms`（4 帧）** / 空中 **`85ms`（5 帧）** 松开左键触发零前摇 **完美次元斩（JJC）**，最高支持连续 **3 连 JJC**（或 `1 普通 JC + 3 完美 JJC`，第 2 发及之后只认完美松键，三档升调原版音效 `yamato_jjc_00 → 01 → 02`）；
   - **空间球物理与视觉**：每道球固定 3 段切割；JJC #1/#2 设 `Force=0` 滞留防止把僵尸炸出球外，JJC #3 第 3 段触发 `DamageType_Push(20) + Cut(1)` 双通道布娃娃爆裂斩飞；双层 3D 视觉由 `IFXManager` 世界坐标 `StandardDef` 立体弧光簇 + DX11 `18×32` Fresnel 柔边玻璃球壳与 32 段尖锋弧带共同构成。
4. **幻影剑全 5 招机制（固定伤害，不做基于速度的物理计算）**：
   - 伤害固定为 `MirageBlades.FixedDamage = 360.0`（默认纯固定伤害，INI 可选是否随魔力共鸣缩放）；
   - 命中墙壁/地面：**插在表面固定 `2.0s` 后消失**（雨剑露柄高度 `groundY+0.56f`）；
   - 单发与急袭命中僵尸：**扫掠线段判定零穿模，插在僵尸胸表露柄跟随移动，超时（`3.5s`）或僵尸一旦死亡（`IsDead()`）立即消失**；
   - **五式清单**：
     1. **单发幻影剑**（点按 `RMB`，`0 DT`）：零硬直并发，绝不打断阎魔刀挥砍与完整纳刀回魔；
     2. **圆阵幻影剑**（未锁长按 `RMB` 松开，`1 DT`）：周身 6 剑顺时针公转护身，持续切割并硬直贴身僵尸，每剑切满 3 次独立碎裂，支持圆阵未散时转阵；
     3. **急袭幻影剑**（`Shift + W + 长按 RMB` 松开，`1 DT`）：1P 前方拱门列阵 7 剑，机枪式连珠齐射；
     4. **烈风幻影剑**（`Shift + S + 长按 RMB` 松开，`1 DT`）：锁定目标腰际生成 6 剑圆环，悬停 `0.52s` 后对穿收束，将冲击源置于目标脚底正下方触发双通道 Ragdoll **把僵尸垂直打飞上天**；
     5. **五月雨幻影剑**（`Shift + S→W [280ms] + 长按 RMB` 松开，`1 DT`）：目标头顶 `5.5m` 召唤 17 把幻影剑垂直倾泻，插地 `2.0s` 消失，同时清零水平速度 + 锁 `pinnedPos` + 调 `IModelObject::SetDontApplyAnim(enemy+0x18, true)` **强力定身冻结 `2.8s`**。
5. **紫色 DT 魔力槽（一期直接 10 格上限）**：
   - 初始进入游戏默认 `3.0 / 10` 格（可在 `Configure_Mod.bat` 或 `dmc5_yamato.ini` 调为 `10` 格），位于左上角 `(60, 138)` 原版医疗包下方，暂停/背包/菜单态自动隐藏；
   - 回复途径：近战/幻影剑命中微回、完美次元斩奖励（`+0.35` 格）、**完整纳刀「咔嗒」（Noto）大幅回魔**（短收刀 `+0.50` 格、三连终结振血长收刀 `+1.20` 格、突进/上挑/虚空斩/兜割收刀 `+0.85` 格，伴随紫色魔力槽脉冲高亮）。
6. **纯图形原版 UI（严禁做任何伤害数字显示！）**：
   - 按住 `Shift` 锁定时，自动隐藏原版头顶矩形血条，在目标胸口投影 DMC5 `EnemyGaugeGUI + LockOnMarkGUI` **双层瞄准环**：内圈 4 枚 45° 收缩三角指针 + 外圈 **12 等分逆时针消退弧段血量环**（基于 `enemy->vcall[+0x148](-1)` 真静态 `maxHP`：`100%~25%` 荧光青翠绿 `#3CE882`，`<25%` 绯红 `#FF4A3D`，受击瞬间闪白 + 鲜红延迟残影追赶）。
   - **共鸣下限保护**：`Craftplan_DMC5_Yamato_Resonance` 制作完成后自动保底 `std::max(donorScaled, 1250.0f)`，防止误用廉价武器降伤；默认 `dmc5_yamato.ini` 中 `YamatoResonanceDmg=0.000`。

---

## 二、Round 1~7 修复里程碑与决策笔记索引

本轮持续实机验证与修复（2026-12-02 ~ 2026-12-04）共完成 7 轮迭代、全部留档于 `.agents/notes/`：

1. [20261201-yamato-phase1-architecture.md](../.agents/notes/20261201-yamato-phase1-architecture.md) — 一期架构、资产管线与增量叠注基线。
2. [20261202-fix-craftitem-abi-crash.md](../.agents/notes/20261202-fix-craftitem-abi-crash.md) — 修复 `Hook_CraftItem` 第 5 参 32 位截断、`baseItem+0x58` 共鸣偏移与 3 处序言签名（消除锻造崩溃）。
3. [20261204-fix-player-wmc-abi-audit.md](../.agents/notes/20261204-fix-player-wmc-abi-audit.md) — **Round 1**：修复 `GetLocalPlayer`、`WMC* (+0x0C10)`、4 处 Hook ABI、`TriggerWmcSlot`、主线程 `TickCombatFrame` 与 `S->W` 锁存。
4. [20261204-fix-menu-deadlock-hud-idlefx.md](../.agents/notes/20261204-fix-menu-deadlock-hud-idlefx.md) — **Round 2**：DT 槽下移至 `(60, 138)` 避开血条/医疗包、剔除 `tricky_weapons.scr` 待机半环特效并重打 `.pak`、加 `g_inTick` 原子重入保护。
5. [20261204-fix-cmenulevel-menu-probe.md](../.agents/notes/20261204-fix-cmenulevel-menu-probe.md) — **Round 3**：弃用失效的 `IUICursor` 钩子，改为直读 `CMenuLevel* (gamedll+0x01C16470)` 的 `+0xA98/+0xAA0` 实现大世界/单人暂停/背包零误判门禁；收窄 `Hook_WTC_OnAction` 拦截白名单。
6. [20261204-fix-ground-camfwd-raytest-fx.md](../.agents/notes/20261204-fix-ground-camfwd-raytest-fx.md) — **Round 4**：用 `viewProj` 自动自校 `camFwd`/`camRight` 修正 Chrome Engine 6 `-Z` 视锥反向；对齐 `IGSObject::Raytest` 实证参数 `(0x37, 0, 0x100)`；移除 `UpperSlash` 误写 `moveCtrl+0x1C0` 指针隐患；重绘 `dmc5_fx_space_crack` / `dmc5_fx_yamato_arc` 并从 1P 挥砍移除 `s_crack`（彻底清除粉紫三角网格乱线），重打包 `dmc5_yamato_assets.ymtp`。
7. [20261204-fix-isinair-rapidslash-jcsphere.md](../.agents/notes/20261204-fix-isinair-rapidslash-jcsphere.md) — **Round 5**：反汇编 `CScriptConditionInAir::Evaluate (0x3FD745..0x3FD76B)` 与 `CODEPhysicsWalkFly (0x3D37E0/0x3D6D8B)` 实证 `vcall[+0x468]()` 为 `IsInAir()` 并取反修复 `IsPlayerOnGround`；移除 `RapidSlash` 误调相机限位函数 `0x00D45B90` 改为 `AddVelocity` 遇墙即停突进；DX11 次元斩球壳升级为 `18×32` Fresnel 柔边核 + 32 段双层尖锋 `Push3DSmoothArc`。
8. [20261204-fix-mirage-sweep-spatial-hit.md](../.agents/notes/20261204-fix-mirage-sweep-spatial-hit.md) — **Round 6**：根治幻影剑 `46~51.5 m/s` 高速穿模与 `SpatialMgr` 脚底原点高度漏检，改为扫掠线段 `[b.pos, nextPos]` 最近点 `t∈[0,1]` 排序 + `-0.85m` 动态半径补偿 + `targetEnemy` 强制并入；补齐 `SpiralOrbit`/`cutPulses` 高度补偿、`StuckEnemy` `-0.22m` 胸表露柄、`BlisteringBlades` `+0.68m` 前移入镜与全套实战日志。
9. [20261204-fix-maxhp-ragdoll-pin-grace.md](../.agents/notes/20261204-fix-maxhp-ragdoll-pin-grace.md) — **Round 7**：按 `gamedll 0x005CFF70..0x005CFF96` 修复 `ReadEnemyHealth` 读 `enemy->vcall[+0x148](-1)` 真静态 `maxHP` + `Hook_HudEnemyHp_Update` 缓存；按 `gamedll 0x002CC6FD..0x002CC748` 重写 `IsTargetRagdollActive` 解除假布娃娃对 `SetDontApplyAnim` 2.8s 定身的阻断；补共鸣 `1250.0` 下限、`120ms` 同帧松键宽容窗与雨剑插地高度 `groundY+0.56f`。

---

## 三、`T01~T18` 一期全量验收总账（截至 2026-12-04 暂停测试）

| 编号 | 验收项 | 当前状态 | 关键实证与备注 |
| :--- | :--- | :--- | :--- |
| **T01** | 部署、增量补丁 `8/8 [PATCHED]`、`mods.ini` 挂载 | **PASS** | `yamato_patcher.exe --status` 8/8 全绿，零崩溃 |
| **T02** | 开发者蓝图锻造阎魔刀 + 背包 MGRR 共存 | **PASS** | 锻造 `DMC5_Yamato` 零崩溃，高频刀/高频村雨模型与图标完好 |
| **T03** | 1P 阎魔刀模型、DT 槽位 `(60,138)`、菜单隐藏、无待机半环 | **PASS** | 背包/暂停/蓝图菜单自动隐藏 DT 槽，1P 刀身干净无半环 |
| **T04** | 原版轻重击/右键投掷 100% 截断 + 耐力保护 | **PASS** | `Hook_WMC_OnAction` / `Hook_WTC_OnAction` 实机截断，耐力恒满 |
| **T05** | 地面居合三连（Combo A-1/2/3）与停顿派生 | **PASS** | Round 5 `onGnd=1 pwFlags=0x1`，`ComboA_1/2/3` 刀光柔顺零网格 |
| **T06** | 完整纳刀「咔嗒」（Noto）三档回魔 | **PASS** | 实证 SHORT `+0.50` / SKILL `+0.85` / FULL `+1.20 DT`（`3.0→4.2`、`4.35→6.60`、`5.55→7.80`） |
| **T07** | 空中居合连斩（Aerial Rave）与空中兜割（Aerial Cleave） | **PASS** | 滞空小跳与下劈冲量实机通过 |
| **T08** | 普通次元斩（JC）星芒 + 双层 3D 球壳 | **PASS** | Round 5 `18×32` Fresnel 柔边玻璃球壳 + 32 段尖锋弧带 + `IFXManager` 弧光，视觉实拍 PASS |
| **T09** | 3 连完美次元斩（JJC #1→#2→#3 FINISHER） | **PASS** | 空地与活体丧尸全闭环：`+0.35×3` 回魔、#1/#2 滞留、#3 布娃娃爆裂清场 |
| **T10** | 硬锁定双层 12 分段血量环 + 隐藏原版血条 + `LAlt` 切锁 | **PARTIAL（Round 7 已修复，待补 1 帧 `<25%` 绯红）** | 12 分段 `#3CE882` 绿环、4 内指白三角、隐藏原版血条、切锁、逆时针掉格均已实拍 PASS；Round 7 已修复静态 `maxHP` 并实机日志确认 `maxHP=4291` 纹丝不动及延迟红残影（`57.6% vs trail=86.6%`），仅缺 `<25%` 绯红 `#FF4A3D` 实拍终帧 |
| **T11** | 疾走居合（Rapid Slash）突进穿怪多段斩 | **PASS** | 实拍贴地高速突进 + 延迟多段剑气连续追加伤害与纳刀 |
| **T12** | 居合上挑（Upper Slash）挑飞 + 按住同步升空 | **PASS** | 实拍丧尸垂直倒挂腾空，主角按住 LMB 同步升空过车顶 |
| **T13** | 虚空斩（Void Slash）空间裂隙减速聚怪 | **PASS** | 实拍紫白裂隙罩怪、收缩聚怪与重创硬直（`fx=1759969502`） |
| **T14** | 单发幻影剑（0 DT）：插墙 2.0s / 插尸 360 固定伤 / 并发不打断 / 尸死即消 | **PASS** | 插车窗 `2.002s` 精消失；Round 6 实锤 `360` 固定伤、胸表露柄跟随、并发不断 `ComboA_1` 与纳刀、丧尸归零后 `19ms` 内 8 剑 `enemyDead=1` 瞬散 |
| **T15** | 圆阵幻影剑（1 DT）：6 剑公转切割硬直 + 每剑 3 击碎裂 | **PASS** | Round 6 实拍 6 剑贴身横切硬直，日志 6/6 全触发 `Spiral blade SHATTERED (3/3 hits exhausted)` |
| **T16** | 急袭幻影剑（1 DT）：7 剑 1P 拱门列阵连珠齐射 | **PASS** | Round 6 实拍上半屏 7 剑拱门展开直指丧尸、连发 `360` 击杀瞬散 + 余剑插地 |
| **T17** | 烈风幻影剑（T17a）& 五月雨幻影剑（T17b） | **T17a PASS / T17b PARTIAL（Round 7 已修复，待补实拍）** | **T17a PASS**：6 剑腰际成环悬停对穿，2 只丧尸垂直打飞 `+6.3m` 至画面顶端；**T17b**：Round 6 已实锤 17 剑垂落 + 15 次 `234` 伤害 + 插地 2s 消散；Round 7 已修复假布娃娃阻断 `SetDontApplyAnim` 并启动确认 `setDontApplyAnim=1 getPhysRag=1`、雨剑露柄提至 `+0.56f`、静态复核 PASS，待补拍 Round 7 定身 `Pin APPLIED / RELEASED` 录屏 |
| **T18** | 多模组共存（T18a）、魔力共鸣（T18b）与发布包三端终审 | **T18a/T18b PASS，发布包已同步重建** | 高频刀挥砍共存回归 PASS；共鸣蓝图零崩溃 PASS 且 Round 7 已加 `1250.0` 下限保护、本机 `dmc5_yamato.ini` 已复位 `YamatoResonanceDmg=0.000`；最终 Release 目录与 ZIP 已重建验哈希 |

---

## 四、最新产物与发布包清单（2026-12-04 校验）

### 1. 仓库关键文件索引
- **逆向规格书**：[20261201-dmc5-yamato-and-dl1-hooks-spec.md](../research/20261201-dmc5-yamato-and-dl1-hooks-spec.md)、[20261201-dl1-fx-dx11-signatures.md](../research/20261201-dl1-fx-dx11-signatures.md)
- **资产与脚本工具链**：[build_yamato_msh.py](../tools/msh/build_yamato_msh.py)、[build_yamato_textures.py](../tools/tex/build_yamato_textures.py)、[build_yamato_icon.py](../tools/ui/build_yamato_icon.py)、[build_yamato_audio.py](../tools/scripts/build_yamato_audio.py)、[build_yamato_fx.py](../tools/fx/build_yamato_fx.py)、[build_yamato_anims.py](../tools/scripts/build_yamato_anims.py)、[build_coexist_pak.py](../tools/scripts/build_coexist_pak.py)
- **原生插件（`msacm32.dll`）**：[dllmain.cpp](../tools/native/dllmain.cpp)、[chain_detour.h](../tools/native/chain_detour.h)、[yamato_combat.cpp](../tools/native/yamato_combat.cpp)（>100KB，分段读 ≤200 行）、[yamato_renderer.cpp](../tools/native/yamato_renderer.cpp)、[audio_mixer.h](../tools/native/audio_mixer.h)、[config.cpp](../tools/native/config.cpp)
- **增量叠注器与打包脚本**：[yamato_patcher.cpp](../tools/patcher/yamato_patcher.cpp)（>100KB，分段读）、[build_ymtp_bundle.py](../tools/patcher/build_ymtp_bundle.py)、[make_release_bundle.py](../tools/patcher/make_release_bundle.py)、`tools/patcher/templates/{install,uninstall,configure_mod,backup_saves}.ps1`（全部 `EF BB BF` UTF-8 BOM）

### 2. 核心成品哈希（`dist/`、`release/DL1_DMC5_Yamato_v0.1.0/`、`release/DL1-DMC5-Yamato-v0.1.0.zip` 100% 一致）
| 产物路径 | 大小 | SHA-256 |
| :--- | ---: | :--- |
| `release/DL1-DMC5-Yamato-v0.1.0.zip`（61 entries，含 28 WAV 与 8 单包 YMTP） | `14,596,493 B` (`13.92 MB`) | `D29AD03F80B67DCD769AFD14E2C69E4CE4119DDCD342BEFE9392769F1339C957` |
| `dist/msacm32.dll`（Round 7 终版，默认 `YamatoResonanceDmg=0.0f`） | `340,480 B` | `3646F3E3AF311FEF47A51F34566A9CBEDDF315429738B341DB520E75D81379FB` |
| `dist/dmc5_yamato_assets.ymtp`（Round 4 重绘裂隙/弧光） | `3,228,117 B` | `DDAE7EF84D5116BBE36F1AAB2D5968C6C23C2E5FFC39EB657B6A6B216BB02307` |
| `dist/yamato_patcher.exe` | `348,672 B` | `CB109F66ABE454D37C9D2976B5D8F9491CD462B76980E3C1CCBB57C9031F7884` |
| `dist/DMC5_Yamato.pak`（独立版，供 `install.ps1` 动态融合） | `59,420 B` | `FE4A90EBACBBDF640E772528BC178EE59BCB4B7095C0920D59ABB6BE8D1847BD` |
| `dist/DMC5_Yamato_Coexist.pak`（本机预融合共存版） | `60,257 B` | `36EFF5C7133CC17C163241E7DA02FF2988158A180B2AE1EF2639EFE46800DF14` |
| `dist/DMC5_Yamato_text_cn.pak` | `434,602 B` | `F6437C25267BD174D271590A58E6C7A904234A3AC1D8F624EB45C0EB5020BE5D` |

---

## 五、下一会话极简接力清单（Next Session TODO）

1. **补拍最后 2 处实机终帧（Round 7 DLL 已部署就绪，零额外改码）**：
   - **T10**：对锁定丧尸连续打至 `<25%` 血量，补抓 1 张绯红 `#FF4A3D` 残血环 + 延迟红残影截图（日志将打印 `LockOn HP drop ... [CRIMSON]`）；
   - **T17b**：`4.5~6.5m` 中距对活体丧尸施放五月雨幻影剑，补抓 1 段 `17` 剑垂落 + 抬高插地（`+0.56f`）+ 丧尸 `2.8s` 定身/解冻录屏（日志将打印 `Pin APPLIED ... (SetDontApplyAnim=1)` → `2.8s` 后 `Pin RELEASED`）。
2. **【可选词条微调】处理原版中文字库缺 `阎`（`U+960E`）字模问题**：
   - 因 DL1 原版中文字库无 `阎` 字，蓝图与物品名显示为 `魔刀 [10]` / `魔刀·魔力共鸣`；如需规避缺字，可将 `patches/texts/newtexts_cn.json` 改为 `Yamato (魔刀)` 或 `维吉尔魔刀` 后重跑 `install.ps1` 与 `make_release_bundle.py`。
3. **收官发布与开启二期**：
   - 补完上述 2 帧实现 `18/18 PASS` 后，按需执行 `git commit` & 打 `v0.1.0` Tag 发布 `release/DL1-DMC5-Yamato-v0.1.0.zip`，随后开启二期「次元斩·绝（JCE）」。
