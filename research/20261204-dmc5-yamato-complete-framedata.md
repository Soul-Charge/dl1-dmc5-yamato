# 《鬼泣 5》维吉尔「阎魔刀」完整帧数据权威总档 & DL1 次元斩手感 1:1 工程规范

> **落档日期**：2026-12-04  
> **编制角色**：`verifier`（独立审计与技术规格汇总）  
> **数据权威裁决顺序（严格执行）**：  
> 1. **Tier 0（最高权威 · 零漂移真值）**：本地一手 `Devil May Cry 5` PAK/EXE 二进制解析与 x64 反汇编（来源：[20261204-dmc5-yamato-pak-framedata.md](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/research/20261204-dmc5-yamato-pak-framedata.md)，`RSZ/RCOL delta = 0` + `DevilMayCry5.exe` TDB67）。  
> 2. **Tier A（一手官方/实机技能表）**：`DMC-GH.COM` 实机技能表、`Gamer.ne.jp` 开发者访谈、`StrategyWiki`。  
> 3. **Tier B（权威社区技术指南与实测）**：[20261204-dmc5-yamato-web-framedata.md](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/research/20261204-dmc5-yamato-web-framedata.md)（BK Brent / Reddit TAS / Steam / NamuWiki）。  
> 4. **校验约束（非窗口边界定义）**：`F:\DL1-ModDev\reference\dmc5\` 4 段 1080p@60fps 含实时键鼠叠层的玩家实录视频，**仅作为通过性校验样本（Pass-Through Verification）**，绝不作为标准窗口边界。  
> **统一时间基准**：RE Engine 动画轴严格按 **`60.0 fps`** 标定，**`1f = 16.6667 ms`**。除特别注明 SDT/DT（`ActionSpeed = 1.1×`）外，全篇帧数均为人形 **`1.0×`** 基准；所有 DL1 工程常量一律采用**帧率无关毫秒（ms）**。

---

## 第一部分：DMC5 阎魔刀全招式键鼠输入与 60fps 精准帧数据总表

### 1.1 跨来源冲突裁决总表（PAK/EXE 真值 vs 社区调研纠偏）

以下逐一记录本次合并 [web-framedata](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/research/20261204-dmc5-yamato-web-framedata.md) 与 [pak-framedata](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/research/20261204-dmc5-yamato-pak-framedata.md) 时的全部冲突项及终裁依据：

| 冲突项 | 社区/网络旧说（Tier B/C） | 引擎二进制/实机终裁（Tier 0/A） | 权威依据与解释 |
| :--- | :--- | :--- | :--- |
| **次元斩最低蓄力门槛** | 社区视频估算 `~600 ms`（`~36f`） | **`30.0f` = `500.0 ms`**（人形 `1.0×`）<br>**`27.27f` = `454.5 ms`**（SDT/DT `1.1×`） | `pl0800.scn.19 @0x0B680`（`sk08_000_judgementcut.user.json`, `delta=0`）：`ChargeFrame = 30.0f`；`PlayerVergilPL.updateChargeAttackS00Cancel @0x1404554E0` 对**每一发（含连斩 #2/#3/#4）**均强制要求 `isChargeActive() == true`，且全程从未预填 `timer`/`level`。 |
| **JJC 窗口宽度与「SDT +1f」传说** | 社区 TAS 测得：地面人形 `3f` / 空中人形 `4f` / 地面 SDT `4f (+1f)` / 空中 SDT `5f (+1f)` | **地面 `402` 与空中 `412` 收招 `JR` 轨道完全同宽，均为 `6 帧`（`[5..10]` vs `[10..15]`）；代码中不存在任何 SDT `+1f` 加宽分支！** | `updateChargeAttackS00Cancel @0x140455885` 直接读 `vergilTrack.JudgeMentCutJR`；SDT 仅令 `ActionSpeed = 1.1×` 加快动画与蓄力时钟（唯独 `Rapidslash_Finish` 的 `T1` 轨道将第一段 `JR` 由 `[52..58)` 放宽为 `[44..52)`）。<br>**为什么地面连斩体感只有 2~3f？** 数学证明：地面连斩 `Start(6.0) + Loop(20.57) + Finish JR终点(10.0) = 36.57f`，距 `30.0f` 硬门槛仅富余 **`6.57f` (`109.5ms`)**！只要松键→重按空窗 `> 1.57f (26.2ms)` 就会从头裁切 `JR` 窗；人类典型 `4f (67ms)` 空窗下，`F05..F07` 均未蓄满 `30f`，仅剩 `F08..F10`（**2~3f ≈ 50ms**）可用！空中总预算达 **`42.46f`**（富余 `12.46f = 207.7ms`），空窗 `≤ 7.46f` 即可享完整 `6f` 窗。 |
| **次元斩球体半径、段数与伤害倍率** | 社区仅知「完美约普通 3 倍伤」；旧 Mod 曾把 3 组球体半径误映射为「连斩第 1/2/3 发」 | **`shl08_000` 3 个 RCOL 组对应集中力 Lv0 / Lv1 / Lv2**（`r = 2.0 / 2.5 / 2.6 m × [0.75, 1.0, 1.3]`）；<br>**普通 JC = 3 段（`21f` = `350ms`）vs 完美 JJC = 9 段（`45f` = `750ms`，精确 `3.0×` 总伤）** | `shl08_000_judgementcut.{fsmv2.30,rcol.10}`（`delta=0`）+ `JudgeMentCutMultiHitShell.update @0x14093EC80`：普通 `Frame=3, HitFrame=2`（`7f×3=21f`），完美 `Frame=2, HitFrame=1`（`5f×9=45f`）。 |
| **`motfsm2` 变速节点真伪** | 易误读 `pl0800.motfsm2.31` 节点 `[503/506/520/521/526]` 上 `Speed=3.0/0.3` | 这些 `app.fsm2.MotionSpeed` 节点 **`_Enabled` 全为 `False`**（废弃）；真实变速全部来自 **`PlayerVergilSpeedTrack.MotionSpeed`** | `MotionSpeed.start @0x141CD7330` 仅 `_Enabled==true` 生效；实为 `updateMotionSpeed @0x1405A6D30` 驱动（如 `404` 为 `3.5×`、`414` 为 `2.85×`、`400` 为 `2.0×/1.0×/5.0×`）。 |
| **连斩上限（3 连 vs 4 连）** | 社区同时流传「最多 3 连」和「最多 4 连」 | **原生连续完美上限 = `3` 次**：<br>• 完美起手 = **`3 完美（共 3 发）`**<br>• 普通起手 = **`1 普通 + 3 完美（共 4 发）`** | `JudgementCutJR_MaxCountCondition(Count=3) @0x1407608F0` 仅在 `isJudgeMentCutJR == true` 时递增计数器，达 `3` 后进入 `Filter=64 (MAX)`（无 Flash / 无 JR / 无 Charge）。 |
| **松手过早 / 过晚后果极性** | 部分中文二手站误写「过早=普通 JC、过晚=无动作」 | **完全相反**：Cut #1 过早（`<30f` 或未进窗）= 无次元斩仅平 A；窗内 = 完美 JJC；过晚 = 降级普通 JC。<br>Cut #2/#3/#4 仅窗内续链，**过早/过晚均直接断连（不可降级普通 JC）** | `updateChargeAttackS00Cancel` + `ComboA_1..` 轨道布局（`JR` 紧接在前、`JC` 紧随其后；`402/412` 收招仅含 `JR`、无 `JC` 轨道）。 |
| **招式指令与段数误记** | 旧提示/二手帖误记：`Aerial Rave B` 3 段、`Aerial Cleave` 为 `前+M`、`Combo B` 为 `M-停-M-停-M`、`Upper Slash 2` 为落地追击 | • **`Aerial Rave B` = 4 段**（`空 M, M, [停], M, M`，`Mot=200→201→210→211`）<br>• **`Aerial Cleave` = 空中 `Lock + 后(S) + M`**（注：见下表 `LeverFrontS` vs 技能表备注）<br>• **`Combo B` = `M, M, [停], M`**（`Mot=100→101→102`）<br>• **`Combo C` = `M, M, M, [停], M(连打)`**（`Mot=120..122`）<br>• **`Upper Slash 2` = `Lock + 后(S) + 长按 M`**（`Mot=501`） | `DMC-GH.COM`、`NamuWiki` 与 `pl0800_Yamato.motlist.85` 动作编号交叉核验。*注*：`initCommand` 层 `LeverFrontS` 负责地面 `Rapid Slash`，而 `Aerial Cleave`（`Mot=300..302`）在 DMC5 实机指令中明确绑定为**空中 `Lock + 后 + M`**（`LeverBackS` 空域分支）。 |
| **非阎魔刀招式误混** | 常混入 `Helm Breaker`、`Starfall`、`Lunar Phase`、`World of V` | **全部剔除出阎魔刀招式表**：`Helm Breaker` 属幻影刃（Mirage Edge）；`Starfall`/`Lunar Phase` 属贝奥武夫；`World of V` 属维吉尔通用秘奥义；`Auto-Block` 属集中力被动防御 | 技能树分类与 `pl0800.motbank.1`（`200=Yamato, 210=Beowulf, 220=Forceedge`）双重实证。 |

---

### 1.2 PC 键鼠（KBM）输入规范与底层指令常数

#### 1.2.1 按键映射与相对方向规则
- **无争议核心键位**：移动 `W/A/S/D`、镜头 `鼠标移动`、近战攻击（`AttackS` / 阎魔刀） **`LMB`**、远程攻击（幻影剑） **`RMB`**、锁定（`Lock-On`） **`Left Shift`**、跳跃 **`Space`**。
- **存在跨来源冲突的次级默认键位（不存于 `pl0800` 战斗资产，记为需以 PC 实机默认复位为准）**：风格/瞬移（`Trick`：`V` / `L` / `C` / 侧键）、魔人/分身（`F` / `LCtrl` / `X`）、切换目标（`R` / `C` / `LCtrl`）、挑衅（`C` / `R`）、武器左右切（`Q` / `E`）、分身速度（`1/2/3/4`）。
- **方向指令的真实语义**：DMC5 中 `前 / 后 / 后→前` 均以**「维吉尔 → 锁定目标」的水平向量投影**判定（第一人称视角下与 `W / S / S→W` 天然等价）。

#### 1.2.2 `PlayerVergilPL.initCommand @0x14046BEC0` 原生输入常数

| 内部命令名 / 掩码 | 对应阎魔刀招式 | 原生组合逻辑 | 锥角 / 步进缓冲 / 同时窗 |
| :--- | :--- | :--- | :--- |
| `AttackS`（短按） | Combo A/B/C、Aerial Rave A/B | 正边沿触发；派生靠前序动作 `AttackReserve00` 与停顿窗口 | 逐招手工编排 `AttackReserve00`（`5~20f` = `83~333ms`） |
| `AttackS`（按住≥30f 松开） | 次元斩 / 完美次元斩（JC / JJC） | **负边沿释放（`checkAttackReleaseS @0x140443CE0`）** + `ChargeFrame ≥ 30.0f` | 完美窗由当前动作 `JudgeMentCutJR` 轨道决定（`3~15f`） |
| `LeverFrontS` | 疾走居合（Rapid Slash） | `LockOn(按住)` + `前(朝向目标)` + `AttackS` | 方向锥角 **`±70.0°`**，单向缓冲 `1.0f` + 招式 `CommandReserve`（多为 `10f`） |
| `LeverBackS` | 挑空斩（Upper Slash / 2）、空中坠击斩（Aerial Cleave） | `LockOn(按住)` + `后(背向目标)` + `AttackS`（地面长按由 `UpperSlashButtonCheck` 转 `501`） | 方向锥角 **`±70.0°`**；`Rising Star` 由疾走居合长按触发 `RisingstarCondition` |
| `LeverBackFrontS` (`0x10`) | 时空裂闪（Void Slash） | `LockOn(按住)` + `后(±70°)` → `前(±70°)` + `AttackS` | 方向锥角 **`±70.0°`**，步进受理计时 **`10.0f`（`166.7ms`）** |
| `Special00` (`0x2000000000000`) | 次元斩·绝（JCE） | `LockOn(按住)` + `前(±70°, 10.0f)` + **`(Style + AttackS)` 双键同时按**（正反两序均注册） | **双键同时容差 = `3.0f`（`50.0ms`）**；消耗 `3000` 真魔槽 |
| `BarrageContinueComboAction` | Combo C 连打延长 | `YMT_ComboC_Loop` 期间连打 `AttackS` | 单次受理 **`15.0f`（`250ms`）**，最长连打 **`120.0f`（`2.0s`）** |

---

### 1.3 引擎核心战斗全局参数（`RSZ delta = 0` 原值）

| 模块与资产 | 关键字段与精确数值 |
| :--- | :--- |
| **蓄力门槛** (`sk08_000_judgementcut.user.json`) | `ChargeFrame = 30.0f`（`500.0ms` @1.0× / `454.5ms` @1.1×），`DurationFrame = 0.0f`，`ChargeJustFrame = (0, 0)`（完美窗交由动作轨道 `JudgeMentCutJR` 判定）。 |
| **阎魔刀武器参数** (`wp08_000_yamato.pfb.16`) | `LockOnRange = 30.0m`；`NoTargetLength = 10.0m`；`AddJustConcentGauge = 40.0`；`ShellScale = [0.75, 1.0, 1.3]`（集中 Lv0/1/2）；`DTAttackRate = [1.305, 1.17, 1.0]`；SDT 同时生成目标数 `Num = [3]`；贴地偏置 `GroundCheckOffsetY = 1.7, GroundCheckNormalOffsetZ = 1.04`。 |
| **分身 DT** (`pl0800_deviltrigger.user.json`) | `InvocationCost = 1500.0`（1.5 格），`DownVal = 12.5/s`，`ActionSpeed = 1.1×`，`AttackRate = 1.1`，`DamageRate = 0.7`；延迟档 `Fast=3f / Default=13f / Slow=30f`（切档冷却 `45f`）；分身次元斩同步等待 `WaitFrame = 7.0f`、横向偏移 `0.8m`。 |
| **真魔人 SDT** (`pl0820_thedeviltrigger.user.json`) | **`ActionSpeed = 1.1×`**，`DamageRate = 0.5`，`Cost = 20.0`，`HpRecoveryVal = 2.19`，`ToPourWaitTime = 90f`；`TheDTGaugeSubJudgementCutEnd = 3000`（满槽 `10,000` = 10 格，SDT 中每发耗 3 格）。 |
| **集中力** (`pl0800_concentPram.user.json`) | 上限 `300.0`，**Lv1 = `50.0`**，**Lv2 = `250.0`**；受击 `-150.0`，奔跑超 `30f` 每帧 `-0.85`，完美闪避 `+20` / 完美瞬移闪避 `+100`（失误 `-60`，冷却 `90f`），命中加成 `1.3×`。 |
| **锁定与通用** (`PlayerCommonParameter.user.json`) | `ManualLockOnRange = 50.0m`，`AttackLockOnContinuation = 10.0f`，`LongLandingIgnoreCancelFrame = 18.0f`。 |

---

### 1.4 次元斩（Normal JC）与完美次元斩（JJC）精确帧轴与弹体多段表

> **CLIP v27 阶梯窗口语义说明**：RE Engine 中单段布尔窗口（如 `ComboA_1 JR=[(32,True),(34,True)]` 紧接 `JC=[(35,True),(83,True)]`；`402 JR=[(5,True),(10,True)]`；`412 JR=[(10,True),(15,True)]`）在 60fps 下覆盖闭区间帧索引 `[start..end]`（共 `end - start + 1` 个离散帧：`32..34` = **3 帧**、`5..10` = **6 帧**、`10..15` = **6 帧**），映射到连续物理毫秒轴即为半开区间 **`[start × 16.6667, (end + 1) × 16.6667)`**（`50.0ms` / `100.0ms`，与紧随其后的 `JC` 轨道零缝隙衔接）。双窗招式首段尾帧为 `False`（如 `[52..58)` = 6 帧）。

#### 1.4.1 地面 / 空中全套 JC & JJC 动作与取消表（`MotID 400..414`，10 动作）

| 招式分支（FSM 节点） | MotID & 动画名 | 原始帧 | `MotionSpeed` 曲线 | 实际 60fps 帧数（`1.0×` / SDT `1.1×`） | 关键轨道（`Shell / Drawing / Flash / JR / Charge / Cancel`） |
| :--- | :--- | ---: | :--- | ---: | :--- |
| **地面普通 JC 起手** `[499]` | `400` `YMT_Judgementcut_Start` | `66f` | `0-21: 2.0×`, `22-56: 1.0×`, `57-66: 5.0×` | **`47.80f`** (`796.7ms`) / `43.45f` | `Charge=[0..66]`（全程可为下发预蓄） |
| **地面普通 JC 挥斩** `[500]` | `401` `YMT_Judgementcut_Loop` | `24f` | `1.0×` | **`24.00f`** (`400.0ms`) / `21.82f` | **`Shell @2f`**（松键→弹体 **`49.80f` = `830.0ms`**），`Drawing=[1..19]`，`Flash @24f`，`Charge=[0..24]` |
| **地面普通 JC 收招** `[501]` `Filter=16` | `402` `YMT_Judgementcut_Finish` (`T0`) | `62f` | `1.0×` | **`62.00f`** (`1033.3ms`) / `56.36f` | `Flash @0f`，**`JR=[5..10]`**（6f），`Charge=[0..15]`；取消：`Jump @15`(预`10-15`)、`Atk/Cmd @20`(预`15-20`)、`All @25` |
| **地面完美 JJC 起手** `[502/505]` | `403` `YMT_Justrelease_Start` | `6f` | `1.0×` | **`6.00f`** (`100.0ms`) / `5.45f` | `Charge=[0..6]` |
| **地面完美 JJC 挥斩** `[503/506]` | `404` `YMT_Justrelease_Loop` | `72f` | **`0-72: 3.5×`** | **`20.57f`** (`342.9ms`) / `18.70f` | **`Shell @2f`**（实帧 `0.57f`，松键→弹体 **`6.57f` = `109.5ms`**），`Drawing=[1..66]`，`ConcentJR @25f (+10)`，`T0(非MAX): Charge=[0..72]`，`T1(MAX): 无 Charge`；取消：`Jump @50 / Cmd @55 / Atk @60`（动画帧） |
| **地面完美 JJC 收招 (#1/#2)** `[504]` `Filter=32` | `402` `YMT_Judgementcut_Finish` (`T1`) | `62f` | `1.0×` | **`62.00f`** / `56.36f` | `Flash @0f`，**`JR=[5..10]`**（6f），`Charge=[0..15]`；**取消提前**：`Jump @5`(预`0-5`)、`Atk/Cmd @10`、`All @15` |
| **地面完美 JJC 收招 (#3 MAX)** `[507]` `Filter=64` | `402` `YMT_Judgementcut_Finish` (`T2`) | `62f` | `1.0×` | **`62.00f`** / `56.36f` | **无 `Flash`、无 `JR`、无 `Charge`**；**最快取消**：`Jump @0`、`Atk/Cmd @4`(预`0-4`)、`All @15` |
| **空中普通 JC 起手** `[520]` | `410` `YMT_Air_Judgementcut_Start` | `5f` | `1.0×` | **`5.00f`** (`83.3ms`) / `4.55f` | `Charge=[0..5]` |
| **空中普通 JC 挥斩** `[519]` | `411` `YMT_Air_Judgementcut_Loop` | `21f` | `1.0×` | **`21.00f`** (`350.0ms`) / `19.09f` | **`Shell @2f`**（松键→弹体 **`7.00f` = `116.7ms`**），`Drawing=[3..17]`，`Charge=[0..21]` |
| **空中普通 JC 收招** `[518]` `Filter=16` | `412` `YMT_Air_Judgementcut_Finish` (`T0`) | `42f` | `1.0×` | **`42.00f`** (`700.0ms`) / `38.18f` | `Flash @5f`，**`JR=[10..15]`**（6f），`Charge=[0..15]`；取消：`Jump @15`(预`10-15`)、`Atk/Cmd @20`(预`15-20`)、`All @25` |
| **空中完美 JJC 起手** `[517/524]` | `413` `YMT_Air_Justrelease_Start` | `5f` | `1.0×` | **`5.00f`** (`83.3ms`) / `4.55f` | `Charge=[0..5]` |
| **空中完美 JJC 挥斩** `[521/526]` | `414` `YMT_Air_Justrelease_Loop` | `64f` | **`0-64: 2.85×`** | **`22.46f`** (`374.3ms`) / `20.41f` | **`Shell @2f`**（实帧 `0.70f`，松键→弹体 **`5.70f` = `95.0ms`**），`T0: Charge=[0..64]`，`T1(MAX): 无 Charge`；取消：`Jump/Cmd/Atk @61`(预`56-61`) |
| **空中完美 JJC 收招 (#1/#2)** `[522]` `Filter=32` | `412` `YMT_Air_Judgementcut_Finish` (`T1`) | `42f` | `1.0×` | **`42.00f`** / `38.18f` | `Flash @5f`，**`JR=[10..15]`**（6f），`Charge=[0..15]`；**取消提前**：`Jump @5`(预`0-5`)、`Atk/Cmd @10`、`All @15` |
| **空中完美 JJC 收招 (#3 MAX)** `[525]` `Filter=64` | `412` `YMT_Air_Judgementcut_Finish` (`T2`) | `42f` | `1.0×` | **`42.00f`** / `38.18f` | **无 `Flash`、无 `JR`、无 `Charge`**；**最快取消**：`Jump @0`、`Atk/Cmd @4`(预`0-4`)、`All @15` |

#### 1.4.2 地面 vs 空中连斩周期汇总（松键 → 下发松键）

| 指标 | 地面（`1.0×` / SDT `1.1×`） | 空中（`1.0×` / SDT `1.1×`） |
| :--- | :--- | :--- |
| **普通 JC → JJC #1 松键窗** | 帧索引 `[76.80..81.80]f`（连续 `[1280.0, 1380.0)ms`） / SDT `[69.82..74.36]f` | 帧索引 `[36.00..41.00]f`（连续 `[600.0, 700.0)ms`） / SDT `[32.73..37.27]f` |
| **完美 JJC 连斩周期（松键→松键）** | 帧索引 `[31.57..36.57]f`（连续 `[526.2, 626.2)ms`） / SDT `[28.70..33.25]f` | 帧索引 `[37.46..42.46]f`（连续 `[624.3, 724.3)ms`） / SDT `[34.05..38.60]f` |
| **允许最大重按空窗（满足 `30.0f` 蓄力）** | 保守键帧终点 **`≤ 6.57f` (`109.5ms`)**（连续半开上限 `≤ 7.57f = 126.2ms`）；空窗 `> 1.57f (26.2ms)` 即开始侵蚀 JR 窗 | 保守键帧终点 **`≤ 12.46f` (`207.7ms`)**（连续半开上限 `≤ 13.46f = 224.3ms`）；空窗 `≤ 7.46f (124.3ms)` 保全完整 6f 窗 |
| **松键 → 弹体生成（Release-to-Shell）** | 普通 **`49.80f` (`830.0ms`)** / 完美 **`6.57f` (`109.5ms`)** | 普通 **`7.00f` (`116.7ms`)** / 完美 **`5.70f` (`95.0ms`)** |
| **连斩硬上限** | 完美起手 **`3` 连**；普通起手 **`1 普 + 3 完 = 4` 连**（`Count = 3`） | 同左 |

#### 1.4.3 次元斩弹体多段命中与集中力分级（`shl08_000_judgementcut.{fsmv2.30,rcol.10}`，`delta = 0`）

| 集中力等级 | RCOL 组与基础半径 | `ShellScale` | 单循环 3 段伤害（`1/2/3hit`） | 击退 `Reaction` / `Stylish` | **普通 JC**（`Frame=3, HitFrame=2`, **3 段**） | **完美 JJC**（`Frame=2, HitFrame=1`, **9 段**） |
| :---: | :---: | :---: | :---: | :---: | :--- | :--- |
| **Lv0** (`< 50`) | `grp=0`, `r = 2.0 m` | `0.75×` | `10 + 10 + 20 = 40` | `50/50/50` / `30/30/100` | 活跃 **`21f` (`350ms`)**，每段 `7f (116.7ms)`，总伤 **`40`** | 活跃 **`45f` (`750ms`)**，每段 `5f (83.3ms)`，总伤 **`120`** (**`3.0×`**) |
| **Lv1** (`50..249`) | `grp=1`, `r = 2.5 m` | `1.00×` | `15 + 15 + 30 = 60` | `50/50/80` / `30/30/140` | 活跃 **`21f` (`350ms`)**，总伤 **`60`** | 活跃 **`45f` (`750ms`)**，总伤 **`180`** (**`3.0×`**) |
| **Lv2** (`≥ 250`) | `grp=2`, `r = 2.6 m` | `1.30×` | `25 + 25 + 50 = 100` | `50/50/200` / `40/40/150` | 活跃 **`21f` (`350ms`)**，总伤 **`100`** | 活跃 **`45f` (`750ms`)**，总伤 **`300`** (**`3.0×`**) |

> 卡肉参数固定 `HitStop = 0.0f @ 0.01`；`Init` 阶段 `TimerUV` 绑定 UVAR `FrameWait` 的运行时覆盖值见 §1.8 `UNKNOWN #1`。

---

### 1.5 阎魔刀全部 12 项招式 / 全 48 个动作完整 60fps 帧数据总表（`pl0800_Yamato.motlist.85` + `pl0800.rcol.10`）

> 记号：`Fl`=鞘口闪光；`JR`=完美次元斩窗；`JC`=普通次元斩窗；`Ch`=后台可蓄力窗；`ShDT`=纳刀回魔人槽（`@帧:+值`）；`AR/AS`=攻击预输入/可取消；`CR/CS`=指令预输入/可取消；`JRv/JS`=跳跃预输入/可取消；`All`=全取消；所有轨道帧号为动画帧轴，实际帧为 `MotionSpeed` 分段积分后的 60fps 真值（`1.0×`）。

#### 1.5.1 基础待机与移动（`MotID 0..80`，7 动作）

| MotID | 动画名 | 原始→实际帧 | 核心轨道摘要 |
| ---: | :--- | :---: | :--- |
| `0` | `pl0800_YMT_Idle_Battle` | `105 → 105.00f` | `AS/CS/JS/All=[0-258]` |
| `10` | `pl0800_Idle_Normal_to_YMT_Idle_Battle` | `105 → 105.00f` | 过渡动画 |
| `11` | `pl0800_YMT_Idle_Battle_to_Idle_Normal` | `105 → 105.00f` | 过渡动画 |
| `50` | `pl0800_YMT_Walk_Loop` | `64 → 64.00f` | `Ch=[0-110]` |
| `60` | `pl0800_YMT_Jog_Loop` | `46 → 46.00f` | `All=[0-46]` |
| `70` | `pl0800_YMT_Run_Loop` | `34 → 34.00f` | `All=[0-34]` |
| `80` | `pl0800_YMT_Dash_Loop` | `28 → 28.00f` | 奔跑循环 |

#### 1.5.2 地面连段：Combo A / B / C 与 SDT 派生 Combo D / E（`MotID 100..160`，11 动作）

| 所属招式 & PC 键鼠指令 | MotID & 动画名 | 原始→实际帧（变速） | 活跃判定帧 & RCOL 伤害（卡肉/评价） | `Fl` / `JR` / `JC` / `Ch` / `ShDT` | 取消与缓冲轨道（动画帧） |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Combo A (1)**<br>`LMB` | `100` `YMT_ComboA_1` | `83 → 83.00f` (`1.0×`) | `10-14` `r30`: **40** (`1f@0.2`, Sty 100) | `Fl@31`, **`JR=[32-34]`**(3f), `JC=[35-83]`, `Ch=[0-83]` | `CR=[8-15]`, `CS=[15-83]`, `JRv=[5-15]`, `JS=[15-83]`, `All=[43-83]` |
| **Combo A (2)**<br>`LMB×2` | `101` `YMT_ComboA_2` | `106 → 106.00f` (`1.0×`) | `7-11` `r32`: **50** (`1f@0.2`, Sty 150) | `Fl@38`, **`JR=[39-41]`**(3f), `JC=[42-106]`, `Ch=[0-48,@106]` | `CR=[16-25]`, `CS=[25-106]`, `JRv=[15-25]`, `JS=[25-106]`, `All=[52-106]` |
| **Combo B 终结**<br>`LMB, LMB, [停], LMB` | `102` `YMT_ComboA_3` | `180 → 180.00f` (`1.0×`) | `25-30` `r70`: **330** (`5f@0.0`, Sty 350) + `Sh@50,109`（插剑挑空） | `Fl@110`, **`JR=[111-122]`**(12f), `JC=[123-180]`, `Ch=[0-180]`, `ShDT@111:+1000` | `AS=[92-180]`, `CR=[35-45]`, `CS=[45-180]`, `JRv=[30-40]`, `JS=[40-180]`, `All=[59-67,92-180]` |
| **Combo A (3)**<br>`LMB×3` | `110` `YMT_ComboB_1` | `230 → 230.00f` (`1.0×`) | `8-12` `r34`: **40**; `20-24` `r36`: **70** (`1f@0.2`, Sty 50×2) | `Fl@39`, **`JR=[40-43]`**(4f), `JC=[44-230]`, `Ch=[0-230]`, `ShDT@170:+1000` | `CR=[24-34]`, `CS=[34-230]`, `JRv=[19-29]`, `JS=[29-230]`, `All=[60-230]` |
| **Combo A (4)**<br>`LMB×4` | `111` `YMT_ComboB_2` | `202 → 224.23f` (`0.5×~1.3×`) | `25-31` `r38`: **100** (`5f@0.2`, Sty 200) | `Fl@54`, **`JR=[55-60]`**(6f), `JC=[61-206]`, `Ch=[0-206]`, `ShDT@151:+1000` | `AR=[58-68]`, `AS=[68-206]`, `CR=[45-55]`, `CS=[55-206]`, `JRv=[40-50]`, `JS=[50-206]`, `All=[68-206]` |
| **Combo C 起手**<br>`LMB×3, [停], LMB` | `120` `YMT_ComboC_Start` | `23 → 23.00f` (`1.0×`) | 无 | `Drawing=[0-4]` | — |
| **Combo C 乱斩**<br>连打 `LMB` | `121` `YMT_ComboC_Loop` | `38 → 38.00f` (`1.0×`) | 9 段（`0-2`..`34-36` `r77..79`）：**15×9** (`0f`, Stun 15, Sty 30) | `Drawing=[0-38]` | `BarrageContinueComboAction`: `Reception=15f`, `Max=120f` |
| **Combo C 终结** | `122` `YMT_ComboC_Finish` | `143 → 155.67f` (`0.6×~1.5×`) | `16-18` `r80`: **160**; `18-25` `r81`: **160** (`5f@0.1`, Stun 100, Sty 150×2) | `Fl@49`, **`JR=[50-61]`**(12f), `JC=[62-143]`, `Ch=[0-143]`, `ShDT@96:+1000` | `AR=[58-68]`, `AS=[68-143]`, `CR=[0-5,58-68]`, `CS=[5-15,68-143]`, `JRv=[53-63]`, `JS=[5-15,63-143]`, `All=[130-143]` |
| **SDT Combo A (5)** | `150` `YMT_ComboD_1_DT` | `235 → 213.67f` (`3.0×/1.0×`) | `31-34` `r40`: **80**; `69-78` `r41`: **80** (`3f@0.2`, Sty 200/300) | `Fl@97`, **`JR=[98-105]`**(8f), `JC=[106-235]`, `Ch=[0-235]`, `ShDT@196:+1500` | `CR/JRv=[70-85]`, `CS/JS=[85-235]`, `All=[100-235]` |
| **SDT Combo A (6)** | `151` `YMT_ComboD_2_DT` | `269 → 269.00f` (`1.0×`) | `40-54` `r42`: **792** (`20f@0.0`, React 400, Sty 600) | `Fl@62,190`, **双窗 `JR=[63-82)` & `[191-201)`**, `JC=[83-191,201-269]`, `ShDT@191:+2000` | `AR/CR/JRv=[50-70]`, `AS/CS/JS=[70-269]`, `All=[140-269]` |
| **SDT 派生终结** | `160` `YMT_ComboE_DT` | `215 → 209.81f` (`1.25×/1.65×/1.0×`) | `26-39` `r601`: **150**; `34-40` `r611`: **150** + `Sh@50,164` | `Fl@59`, **双窗 `JR=[60-72)` & `[165-174]`**, `JC=[72-165,175-215]`, `ShDT@164:+1500` | `AR=[62-70]`, `AS=[70-215]`, `CR=[54-62]`, `CS=[62-215]`, `JRv=[46-55]`, `JS=[55-215]`, `All=[114-215]` |

#### 1.5.3 空中连段与下劈：Aerial Rave A / B & Aerial Cleave（`MotID 200..302`，8 动作）

| 所属招式 & PC 键鼠指令 | MotID & 动画名 | 原始→实际帧（变速） | 活跃判定帧 & RCOL 伤害（卡肉/评价） | `Fl` / `JR` / `JC` / `Ch` / `ShDT` | 取消与缓冲轨道（动画帧） |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Aerial Rave A (1)**<br>空 `LMB` | `200` `YMT_Aerialrave_A_1` | `64 → 64.00f` (`1.0×`) | `6-12` `r93`: **50** (`3f@0.2`, Sty 120) | `Fl@30`, **`JR=[31-35]`**(5f), `JC=[36-64]`, `Ch=[0-64]`, `ShDT@45:+100` | `CR/JRv=[4-14]`, `CS/JS=[14-64]` |
| **Aerial Rave A (2)**<br>空 `LMB×2` | `201` `YMT_Aerialrave_A_2` | `78 → 93.16f` (`1.9×/0.5×/1.0×`) | `8-13` `r94`: **60** (`3f@0.2`, Sty 90) | `Fl@27`, **`JR=[28-32]`**(5f), `JC=[33-78]`, `Ch=[0-78]`, `ShDT@56:+200` | `CR/JRv=[8-18]`, `CS/JS=[18-78]` |
| **Aerial Rave A (3)**<br>空 `LMB×3` | `202` `YMT_Aerialrave_A_3` | `73 → 79.33f` (`0.4×/1.2×/1.0×`) | `10-15` `r95`: **120** (`5f@0.2`, Sty 150) | `Fl@26`, **`JR=[27-31]`**(5f), `JC=[32-74]`, `Ch=[0-74]`, `ShDT@63:+300` | `AR/CR=[20-30]`, `AS/CS=[30-74]`, `JRv=[15-25]`, `JS=[25-74]` |
| **Aerial Rave B (3)**<br>空 `LMB×2, [停], LMB` | `210` `YMT_Aerialrave_B_1` | `95 → 103.00f` (`5.0×/0.5×/1.0×`) | 6 段（`9-11`..`29-31` `r103..105`）：**40×6** (`3f@0.2/0.0`, Stun 15, Sty 35) | `Fl@39`, **`JR=[40-44]`**(5f), `JC=[45-95]`, `Ch=[0-95]`, `ShDT@63:+1000` | `AS=[50-95]`, `CR/JRv=[20-30]`, `CS/JS=[30-95]` |
| **Aerial Rave B (4)**<br>空 `LMB×2, [停], LMB×2` | `211` `YMT_Aerialrave_B_2` | `78 → 98.67f` (`0.5×/1.5×/0.5×/1.0×`) | `15-20` `r106`: **100** (`6f@0.0`, Sty 150) | `Fl@36`, **`JR=[37-42]`**(6f), `JC=[43-77]`, `Ch=[0-77]`, `ShDT@63:+500` | `AR=[40-50]`, `AS=[50-77]`, `CR=[35-45]`, `CS=[45-77]`, `JRv=[30-40]`, `JS=[40-77]` |
| **Aerial Cleave 起手**<br>空 `Shift + S + LMB` | `300` `YMT_Divingslash_Start` | `30 → 30.00f` (`1.0×`) | `5-8` `r578`: **50** | — | — |
| **Aerial Cleave 坠落** | `301` `YMT_Divingslash_Loop` | `10 → 10.00f` (`1.0×`) | `0/10` `r579`: 0（检测） | `Ch=[2-10]` | 落地切 `302` |
| **Aerial Cleave 落地斩** | `302` `YMT_Divingslash_Finish` | `144 → 144.00f` (`1.0×`) | `1-4` `r580`: **200** | `Fl@29`, **双窗 `JR=[30-36)` & `[83-90]`**, `JC=[36-83,91-144]`, `Ch=[0-144]`, `ShDT@82:+500` | `AR/CR=[25-35]`, `AS/CS=[35-144]`, `JRv=[10-20]`, `JS=[20-144]`, `All=[54-144]` |

#### 1.5.4 次元斩系列（`MotID 400..414`，10 动作）
完整数据见 **§1.4.1**。

#### 1.5.5 专属指令技、次元斩·绝、副层纳刀与弹刀（`MotID 500..9010`，12 动作）

| 所属招式 & PC 键鼠指令 | MotID & 动画名 | 原始→实际帧（变速） | 活跃判定帧 & RCOL 伤害 / 弹体 | `Fl` / `JR` / `JC` / `Ch` / `ShDT` | 取消与缓冲轨道（动画帧） |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Upper Slash**<br>`Shift + S + 点按 LMB` | `500` `YMT_Upperslash` | `179 → 190.14f` (`30-36: 0.35×`) | `19-22` `r116`: **90** | `Fl@34`, **`JR=[35-39]`**(5f), `JC=[40-179]`, `Ch=[0-179]`, `ShDT@110:+500` | `AS=[60-179]`, `CR=[40-50]`, `CS=[50-179]`, `JRv=[20-30]`, `JS=[30-179]`, `All=[70-179]` |
| **Upper Slash 2**<br>`Shift + S + 长按 LMB` | `501` `YMT_Upperslash_Jump` | `34 → 38.00f` (`9-13: 0.5×`) | `2-7` `r116`: **90**（随敌升空） | `Ch=[0-34]`, `ShDT@23:+200` | `AR/CR/JRv=[10-15]`, `AS/CS/JS=[15-34]` |
| **Rapid Slash 起手**<br>`Shift + W + LMB` | `600` `YMT_Rapidslash_Start` | `10 → 10.00f` (`1.0×`) | `0/10` `r120`: 0（检测） | — | `T1(SDT): CR=[2-10]` |
| **Rapid Slash 突进** | `601` `YMT_Rapidslash_Loop` | `8 → 8.00f` (`1.0×`) | `0/9` `r121/122`: **20×2**（DT `r543`: **40**） | — | `T1(SDT): CR=[0-2], CS=[3-9]` |
| **Rapid Slash 收招** | `602` `YMT_Rapidslash_Finish` | `143 → 129.67f` (`0-40: 1.5×`) | `7-10` `r123`: **80**; `10-26` `r124`: **80** + 弹体 `shl08_000_rapidslashmultihit @26`（3 波：`0.5/0.7/1.0s`，伤 `15/20/10`） | **人形 `T0`**: `Fl@51`, **`JR=[52-58)` & `[99-107)`**, `ShDT@96:+300`<br>**SDT `T1`**: `Fl@43`, **`JR=[44-52)` & `[99-107)`**, `ShDT@96:+1000` | `T0`: `AR/CR=[97-107]`, `AS/CS=[107-143]`, `JRv=[87-97]`, `JS=[97-143]`, `All=[124-143]`<br>`T1`: `AR=[50-60]`, `AS=[60-143]`, `CS=[0-143]`, `JRv=[45-55]`, `JS=[55-143]`, `All=[103-143]` |
| **Rising Star**<br>疾走居合中长按 `LMB` | `610` `YMT_Risingstar` | `106 → 107.29f` (`1.5×/0.7×/1.0×`) | `14-20` `r125`: **80**; `33-38` `r126`: **70** (`Stun 20, Sty 200`) | `Ch=[0-106]`, `ShDT@83:+1500`；**JR 由 FSM `RisingstarStart(justReleaseTime=8.0f)` + `risingStarJRController.state==2` 判定** | `AR=[40-50]`, `AS=[50-106]`, `CR=[51-61]`, `CS=[61-106]`, `JRv=[46-56]`, `JS=[56-106]`, `All=[80-106]` |
| **Void Slash**<br>`Shift + S→W + LMB` | `700` `YMT_Spaceslash` | `210 → 210.00f` (`1.0×`) | `40-46` `r589`: **250** + 弹体 `shl08_000_scrapeSlashFinish @42`（延迟爆破 `102/118/200f`，`ExitFrame=161.0`） | `Fl@79,160`, **双窗 `JR=[54-61)` & `[161-168]`**, `JC=[62-160,169-210]`, `Ch=[0-210]`, `ShDT@159:+1500` | `AR/CR=[120-130]`, `AS/CS=[130-210]`, `JRv=[110-120]`, `JS=[120-210]`, `All=[170-210]` |
| **Judgement Cut End 起手**<br>`Shift + W + LMB + Trick` | `1000` `YMT_Judgementcut_End_Start` | `98 → 125.56f`（SDT `114.15f`） | **`Shell @90f`**（`118.89f` @1.0× / **`108.08f` @SDT 1.1×**） | `Drawing=[76-98]` | `JS=[0-60]`（是否受 FSM 阻断见 §1.8 `UNKNOWN #2`） |
| **Judgement Cut End 收刀** | `1001` `YMT_Judgementcut_End_Finish` | `187 → 187.00f`（SDT `170.00f`） | `shl08_000_judgementcutendfinish`: **`1500`**（`React 600, Stun 600, Sty 1200`） | `Fl@121`, **`JR=[122-131]`**(10f, `ConcentJR=+50`), `JC=[132-187]`, `Ch=[0-187]`, `Drawing=[0-108]`（SDT `98.18f` 合鞘） | `AR/CR=[145-155]`, `AS/CS=[155-187]`, `JRv=[120-130]`, `JS=[130-187]`, `All=[170-187]` |
| **副层纳刀** | `3010` `YMT_Noutou_ArmOnly` | `45 → 45.00f` (`1.0×`) | 无 | `Drawing=[0-20]` | 仅上半身纳刀叠加层 |
| **地面弹刀** | `9000` `YMT_Repelled` | `142 → 142.00f` (`1.0×`) | 无 | `Fl@34`, **`JR=[35-39]`**(5f), `JC=[40-142]`, `Ch=[0-142]`, `ShDT@87:+100` | `AR/CR=[55-60]`, `AS/CS=[60-142]`, `JRv=[25-30]`, `JS=[30-142]`, `All=[70-142]` |
| **空中弹刀** | `9010` `YMT_Air_Repelled` | `90 → 90.00f` (`1.0×`) | 无 | `Fl@29`, **`JR=[30-34]`**(5f), `JC=[35-90]`, `Ch=[0-90]`, `ShDT@71:+100` | `AR/CR=[40-45]`, `AS/CS=[45-90]`, `JRv=[25-30]`, `JS=[30-90]`, `All=[55-90]` |

> 计：`7 + 11 + 8 + 10 + 12 = 48` 动作，覆盖 `pl0800_Yamato.motlist.85` 100% 全部动作。

---

### 1.6 `Basic` / `Special` Bank 中的隐藏 JC / JJC 窗口

| Bank : MotID | 动画名 | 总帧数 | `Fl` / `JR` / `JC` / `Ch` / `ShDT` |
| :--- | :--- | ---: | :--- |
| `Basic:5001` | `pl0800_Trick_L_Landing`（左瞬移闪避落地） | `40f` | **`JR=[33-36]`**(4f), `JC=[0-32, 37-40]`, `Ch=[0-40]` |
| `Basic:5003` | `pl0800_Trick_R_Landing`（右瞬移闪避落地） | `40f` | **`JR=[33-36]`**(4f), `JC=[0-32, 37-40]`, `Ch=[0-40]` |
| `Special:502` | `pl0800_Vmode_End`（World of V 结束收刀） | `200f` | `Fl@138`, **`JR=[140-151]`**(12f), `JC=[152-200]`, `Ch=[0-200]`, `ShDT@138:+1000` |
| `Special:1010` | `pl0800_Provoke_1`（拔刀慢收挑衅） | `490f` | `Fl@335`, **`JR=[337-351]`**(15f), `JC=[352-490]`, `Ch=[307-490]`, `ShDT@336:+3000` |
| `Special:1120` | `pl0800_Provoke_12` | `1980f` | `Fl@1891`, **`JR=[1893-1907]`**(15f), `JC=[1908-1980]`, `Ch=[1863-1980]`, `ShDT@1892:+3000` |
| `Special:1140` | `pl0800_Provoke_14`（长挑衅） | `2220f` | `Fl@2037`, **`JR=[2038-2045]`**(8f), `JC=[2046-2220]`, `Ch=[2008-2220]`, `ShDT@2037:+10000` |
| `Special:1180` | `pl0800_Provoke_BP`（血宫挑衅） | `990f` | `Fl@921`, **`JR=[923-937]`**(15f), `JC=[938-990]`, `Ch=[893-990]`, `ShDT@922:+3000` |
| `Special:1250` | `pl0800_Provoke_2_Air`（空中挑衅） | `63f` | `Fl@34`, **`JR=[35-45]`**(11f), `JC=[46-63]`, `Ch=[0-63]` |

---

### 1.7 次元斩·绝（JCE）引擎时间轴与三弹体汇总

- **FSM 节点 `[464]` `YM_JudgeMentCutEnd`**：挂 `StylishNoRankDownAction` + `ParrySettingAction(NoReaction=true)` + `JudgementCutEnd`。
- **起手 `Mot=1000`**：`0-20: 0.3× → 20-50: 1.0× → 50-93: 1.8× → 93-98: 1.0×`，全长 **`125.56f`（1.0×） / `114.15f`（SDT 1.1×）**；`Shell @90f` 落于 **`118.89f` / `108.08f`（SDT）**。
- **暗域演出与参数（`wp08_000`）**：`SecExpand=3.0s`, `WorkRate=0.01`（99% 时停）, `RadiusPositionImage=15.0m`, `NumGenerateImage=12`, `SpeedImage=50.0`, `SecWaitAttack=0.1s`, `SecAttack=0.1s`, `SecAfterAttack=1.0s`。
- **收刀 `Mot=1001`**：全长 **`187.00f`（1.0×） / `170.00f`（SDT 1.1×）**；`Drawing=[0..108]`（SDT 第 **`98.18f`** 归鞘合拢咔嗒）；收刀后仍带 `Fl@121`, `JR=[122..131]`（可接 JJC 且 `+50` 集中力）。
- **三枚弹体（`delta=0`）**：`judgementcutend`（全屏捕抓冻结 `dmg=0`）、`judgementcutendfinish`（`WaitTimer=0.1s` 后触发 **`1500` 伤害 / `React 600` / `Stun 600` / `Sty 1200`**）、`judgementcutendSM`（场景破坏 `1500`）。

---

### 1.8 诚实 `UNKNOWN` 登记表（查无一手证据绝不编造）

| 编号 | 未知项 | 当前已证边界与缺失环节 |
| :---: | :--- | :--- |
| **`UNKNOWN-1`** | `shl08_000_judgementcut.fsmv2.30` 的运行时 `FrameWait` UVAR 覆写值 | PAK 默认 `ContinueTime = 60.0f` 会被武器生成脚本通过 `ContinueTimeGuid` 覆写，本次未反汇编 `WeaponYamatoPL` 弹体构造体（实录 Clip 1 观测拔刀后 `+6f` 球体首弧起帧、`+24f` 爆响，恰好与 `Shell@2f + Frame+1(4f) = 6f` 吻合）。 |
| **`UNKNOWN-2`** | JCE 触发前对「SDT 状态下是否仍强需集中力 Lv2」与 `Mot=1000 JumpStart=[0..60]` FSM 阻断条件 | 已确认消耗 `3000` 真魔槽与 `3.0f` 双键容差，但外层前置校验函数未单独反汇编（社区对 SDT 内是否强需 Lv2 与起手极短瞬间可否被打断存在分歧）。 |
| **`UNKNOWN-3`** | `VergilPLParameter` 外层 `inst[27]`（`CycleBorder` 之后）非核心字段 | 全部 12 份内嵌核心 `UserData` 均已 `delta=0` 解出，仅步态插值变长数组后残留字段未解码。 |
| **`UNKNOWN-4`** | PC 原生全局默认键鼠表中的次级键位（`Trick`/`切换目标`/`挑衅`/`魔人`） | 存储于全局键位系统而非 `pl0800` 战斗资产，社区贴混用玩家改键，需以 PC 游戏内重置默认界面实测为准。 |
| **`UNKNOWN-5`** | 高帧率（`120/165fps`）下 RE Engine CLIP 窗口的实际缩窄系数 | `ChargeChecker` 与 `Motion` 均传入 `deltaTime`，但未在 `120fps+` 下做实机内存抓帧；**DL1 工程规范一律按毫秒（ms）实现，从根源免疫高帧率缩窗**。 |

---

## 第二部分：用户 4 段实录视频通过性校验表（Pass-Through Verification）

> **原则红线声明**：`F:\DL1-ModDev\reference\dmc5\` 下全部 4 段 1080p@60fps 玩家实录视频**严格作为「通过性校验样本」**——即 1:1 引擎模型必须让这 4 段真实操作全部无误通过；单次录屏中的松手时刻**不是**标准窗口的上下界定义。

| 视频文件（参数） | 关键实录事件与 60fps 实测值 | 二进制解包理论受理区间 / 真值 | 偏差与校验结果 |
| :--- | :--- | :--- | :---: |
| **Clip 1**<br>`地面单次普通次元斩.mp4`<br>(`153f`, `1.0×`, Lv2) | • `LMB` 按住 `F001..F041`（保持 **`41f`**）<br>• 鞘口闪光 `F030..F032`<br>• `LMB` 松开 **`F042`**（`ComboA_1` 第 `41f`）<br>• 后撤起手 `F042..F089`（**`48f`**）<br>• 拔刀挥斩闪光 **`F090..F091`** | • `ChargeFrame = 30.0f`（`41 ≥ 30`）<br>• `ChargeFrame = 30.0f` + `ComboA_1 Fl@31`<br>• `ComboA_1 JR=[32..34]`，**`JC=[35..83]`**（`41 ∈ JC`）<br>• `400 Start = 47.80f`<br>• `401 Loop` + `Shell @+2f` | **PASS**<br>（起手差 `0.20f`，闪光差 `≤1f`） |
| **Clip 2**<br>`空中次元斩加完美次元斩共四下.mp4`<br>(`223f`, `1.0×`, Lv2) | • **#1 空普通 JC**：按 `F001..F039` (`39f`)，松 **`F040`** (`空5f`)，拔刀 `F045` (`+5f`)<br>• **#2 空 JJC #1**：按 `F045..F081` (`37f`)，松 **`F082`** (`空4f`, `Δ=+42f` / 起播后 `41f`)，拔刀 `F087` (`+5f`)<br>• **#3 空 JJC #2**：按 `F086..F121` (`36f`)，松 **`F122`** (`空4f`, `Δ=+40f`)，拔刀 `F127` (`+5f`)<br>• **#4 空 JJC #3 MAX**：按 `F126..F161` (`36f`)，松 **`F162`** (`空5f`, `Δ=+40f`)，拔刀 `F167` (`+5f`)<br>• **第 5 次松键截断**：按 `F167..F201` (`35f`)，松 **`F202`** (`Δ=+40f`) → **无次元斩**，`F206` 切普通空砍 | • `39≥30`；`200 JC=[36..64]`；`410 Start=5.0f`<br>• `37≥30`；空普→完 **`[36.0..41.0]f`**（连续 `[36..42)`）；`413 Start=5.0f`<br>• `36≥30`；空完连斩 **`[37.46..42.46]f`**（正中）；`413 Start=5.0f`<br>• `36≥30`；空完连斩 **`[37.46..42.46]f`**（正中）；`413 Start=5.0f`<br>• `MaxCount=3` → `Filter=64`（无 `JR`/无 `Charge`） | **PASS**<br>（4 发全中 + 第 5 发截断实证） |
| **Clip 3**<br>`次元斩绝.mp4`<br>(`377f`, SDT `1.1×`, Lv2) | • 双键同步差 `Δ(LMB, MB4) = 0f` (`T0=F004`)<br>• 起手全长 `F004..F118` (**`114f`**)<br>• 展开爆光 `F112..F114` (`+108..110f`)<br>• 暗域乱斩 `F118..F210` (`92f`)<br>• 合鞘星芒 `F308..F310` (`End_Finish` 第 **`98..100f`**) → `F315` 碎屏<br>• 收势总长 `167f` (`F210..F377`) | • `Special00` 容差 `≤ 3.0f`<br>• `125.56 / 1.1 = 114.15f`<br>• `118.89 / 1.1 = 108.08f`<br>• `JudgementCutEnd` 弹体+残影期<br>• `Drawing 108 / 1.1 = 98.18f`<br>• `End_Finish 187 / 1.1 = 170.00f` | **PASS**<br>（误差均 `< 1f`） |
| **Clip 4**<br>`次元斩绝带运镜.mp4`<br>(`378f`, SDT `1.1×`, Lv2) | • 双键同步差 `Δ(LMB, MB4) = 1f` (`T0=F002`)<br>• 起手全长 `F002..F116` (**`114f`**)<br>• 展开爆光 `F110..F112` (`+108..110f`)<br>• 暗域乱斩 `F116..F208` (`92f`)<br>• 合鞘星芒 `F306..F308` (`End_Finish` 第 **`98..100f`**)<br>• 收势总长 **`170f`** (`F208..F378`) | 同 Clip 3 理论真值（`114.15f / 108.08f / 98.18f / 170.00f`） | **PASS**<br>（收势 `170f` 零帧误差！） |

---

## 第三部分：DL1 次元斩操作手感 1:1 还原与平 A 防抽搐工程规范

### 3.1 严格范围边界（Scope Fence）

- **本轮明确纳入范围（IN SCOPE）**：
  1. **次元斩（Normal JC）与完美次元斩（Just JC #1/#2/#3 MAX）的完整输入状态机、毫秒时间轴、蓄力解耦、鞘口闪光提示、3 段 vs 9 段多段结算与失误边界**；
  2. **中性左键轻砍（地面 `ComboA_1/2/3`、空中 `AerialRave_1/2`）的起手保护、取消帧与 `AttackReserve` 输入缓冲**，根治连点左键抽搐打断、空中狂点无限起飞、次元斩后吞键与误触发次元斩。
- **本轮明确不改动范围（OUT OF SCOPE，保持现状不动）**：
  - 不新增/重构 Combo B / Combo C、不改 Rapid Slash / Upper Slash / Void Slash / Aerial Cleave 技能机制、不实现 JCE、不新增集中力 UI 槽与 SDT 变身系统（已有非中性技能仅接入新蓄力计时器以保持与 JC 兼容）。

---

### 3.2 现行 DL1 代码根因审计（`yamato_combat.cpp` & `config.h`）

实读 [config.h](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/tools/native/config.h) 与 [yamato_combat.cpp](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/tools/native/yamato_combat.cpp#L985-L1517)（及 [L2283-L2449](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/tools/native/yamato_combat.cpp#L2283-L2449)），定位现行手感偏离 DMC5 的 **6 项精确代码缺陷**：

| 缺陷编号 | 现行代码位置 | 缺陷机制 | 玩家侧直接症状 |
| :---: | :--- | :--- | :--- |
| **D1** | [yamato_combat.cpp L1326-L1484](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/tools/native/yamato_combat.cpp#L1326-L1484) | `OnYamatoMeleePress` **零起手保护、零输入缓冲**：每次按下 LMB 直接 `TriggerWmcSlot` 切槽并覆写 `hit1Pending`；空中每次点击还无冷却叠加 `+2.8f` 上升冲量 | 快速连点左键时刀身来回抽搐、前一刀伤害尚未结算即被自断；空中狂点可无限滞空攀升 |
| **D2** | [config.h L38-L40](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/tools/native/config.h#L38-L40) & [L1277-L1291](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/tools/native/yamato_combat.cpp#L1277-L1291) | **无独立后台蓄力计时器**：强行把 `flashAtSec` 绑在 `lmbPressedAtSec` 上（初段 `440ms` 非真值 `500ms`），连斩重按又重新推算 `nowSec + 480/450/420ms` | 1) 无法在跳跃/落地/动作后摇期间静默预蓄；2) 连斩窗口随重按时刻漂移，完全违背 DMC5「`JR` 归动作时间轴、`Charge(500ms)` 归后台计时器」双轨法则 |
| **D3** | [L1144-L1226](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/tools/native/yamato_combat.cpp#L1144-L1226) | **地面与空中 JC/JJC 完全共用同一时间轴**：普通 JC 无论地空都只等 `180ms` 就出伤，连斩受理窗写死 `340ms / 320ms` | 失去 DMC5 地面普通 JC 后撤前摇（`796.7ms`）vs 空中普通 JC 极速起手（`83.3ms`）及地/空连斩节拍差异（`526..626ms` vs `624..724ms`），与用户 Clip 1 / Clip 2 完全不兼容 |
| **D4** | [L1282-L1291](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/tools/native/yamato_combat.cpp#L1282-L1291) & [L1510-L1516](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/tools/native/yamato_combat.cpp#L1510-L1516) | **吞键 + 残留脏状态**：1) `jcChainAcceptUntil` 内任何短点 LMB 都被劫持进 `JJC_ChainCharge`，松开后什么也不出；2) `TickCombatFrame` 从未在 `nowSec >= moveEndSec` 时清零 `g_ymt.move`；3) `notoAtSec` 漏清 `normalJcUsedInChain` | 次元斩收招后快速点左键经常被直接吞掉不挥刀，或受残留状态污染 |
| **D5** | [L1155-L1205](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/tools/native/yamato_combat.cpp#L1155-L1205) | **普通与完美均只排 3 段脉冲**（`180ms` vs `160ms`），且未按 `21f (350ms)` vs `45f (750ms)` 与 `3.0×` 伤害比例排程 | 完美次元斩缺失 DMC5 标志性的高密度 9 段连切反馈与 `3.0×` 伤害梯度 |
| **D6** | [L2344-L2348](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/tools/native/yamato_combat.cpp#L2344-L2348) | 鞘口闪光未校验 `isChargeActive`（蓄力门槛），也未区分常规招式提前 `1f` vs 次元斩收招提前 `5f` vs `JJC #3 MAX` 禁闪 | 视觉提示与真实判定窗脱节 |

---

### 3.3 核心架构：双轨解耦状态机（1:1 复刻 RE Engine 架构）

本规范将输入与战斗彻底拆分为**两条正交状态轨**，所有时钟均取自高分辨率 `GetNowSec()`（`double` 秒转毫秒 `ms`），**100% 帧率无关**：

```text
┌────────────────────────────────────────────────────────────────────────────┐
│ 轨道 A：后台蓄力计时器（Background ChargeTracker，等价 app.ChargeChecker）    │
│  • 独立于招式起手！只要 holdingYamato && appActive && lmbHeld 且当前动作允许   │
│    蓄力（Idle/Move/Jump/Air/Slash/JC_Start/Loop/Finish[0..15]），每帧累加：  │
│        chargeAccumMs += dt * 1000.0                                        │
│  • 硬门槛（不可绕过、不可预填）：                                             │
│        isChargeActive = (chargeAccumMs >= 500.0)   // ChargeFrame = 30.0f  │
│  • 禁蓄态：JJC #3 MAX 全程（Loop_T1 + Finish_T2，Filter=64）不累积且清零；   │
│    释放 LMB、切武器、进菜单/失焦时立即清零 chargeAccumMs = 0。               │
└────────────────────────────────────────────────────────────────────────────┘
                                     ▲  松开 LMB 瞬间（Negative Edge）联合裁决
┌────────────────────────────────────────────────────────────────────────────┐
│ 轨道 B：动作时间轴与输入缓冲（MoveTimeline + AttackBuffer）                  │
│  • 每个动作拥有基于 moveStartSec 的固定里程碑（单位 ms）：                    │
│      [0 .. activeHitMs .. attackReserveStartMs .. attackCancelMs .. endMs] │
│      [sheathFlashMs]  [jrStartMs .. jrEndMs)  [jcStartMs .. jcEndMs]       │
│  • 正边沿（LMB Down）：                                                     │
│      1) 若处于可立即出招态（None 或 elapsedMs >= attackCancelMs）→ 立即挥刀  │
│      2) 若处于输入缓冲窗（attackReserveStartMs <= elapsedMs < attackCancel）│
│         → 置 bufferedMeleeAttack = true，抵达 attackCancelMs 自动无缝挥出    │
│      3) 若处于前摇保护期（elapsedMs < attackReserveStartMs，含 JC Start/Loop）│
│         → 不打断当前动作、不入缓冲队列；若玩家持续按住 LMB，轨道 A 自动静默蓄力│
│  • 负边沿（LMB Up）：                                                       │
│      1) 若 chargeAccumMs < 500.0ms → 绝对不触发 JC/JJC！                    │
│         （若当时正挂着未触发的 bufferedMeleeAttack 则保留正常执行短按平 A）  │
│      2) 若 chargeAccumMs >= 500.0ms → 按 §3.5 判定树裁决 JJC / Normal JC    │
└────────────────────────────────────────────────────────────────────────────┘
```

#### 3.3.1 状态枚举扩展（`YamatoMove` 与 `YamatoSm` 关键字段）

替换旧的 `JJC_ChainCharge` 伪状态（因为连斩预蓄不再靠伪状态，而是靠轨道 A 在 `JC/JJC` 动画期间自然蓄力！）：

```cpp
enum class YamatoMove {
    None = 0,
    ComboA_1, ComboA_2, ComboA_3,
    AerialRave_1, AerialRave_2,
    // 既有指令技保持不动（兼容接入 ChargeTracker）
    RapidSlash, UpperSlash, VoidSlash, AerialCleave,
    // 拆分地/空与 MAX 收招，精准映射 400..414
    JC_Normal_Ground,   // 400 Start + 401 Loop + 402 Finish(T0)
    JC_Normal_Air,      // 410 Start + 411 Loop + 412 Finish(T0)
    JJC_Ground,         // 403 Start + 404 Loop + 402 Finish(T1, chain 1..2)
    JJC_Ground_Max,     // 403 Start + 404 Loop(T1) + 402 Finish(T2, Filter=64, chain 3)
    JJC_Air,            // 413 Start + 414 Loop + 412 Finish(T1, chain 1..2)
    JJC_Air_Max         // 413 Start + 414 Loop(T1) + 412 Finish(T2, Filter=64, chain 3)
};
```

关键运行时字段（`YamatoSm`）：
- **轨道 A（后台蓄力）**：`bool lmbHeld`、`double lmbPressedAtSec`、`double chargeAccumMs`、`bool chargeCompletePinged`、`bool sheathFlashPinged`；
- **轨道 B（动作与缓冲）**：`double moveStartSec`、`double moveEndSec`、`bool drawFired`（JC 延迟拔刀动画/特效是否已触发）、`bool shellSpawned`（JC 弹体是否已生成）、`bool bufferedMeleeAttack`、`double bufferedAtSec`、`bool bufferedWDown`、`bool bufferedSDown`、`bool bufferedShiftDown`、`bool bufferedBackToFwd`、`int aerialSwingLiftUsed`（滞空微抬上限保护，落地清零）；
- **连斩计数器**：`int jjcChainCount`（`0..3`，**仅 Perfect JJC 时 `+1`**；Normal JC 不递增！回到 `None`、起手非 JC 动作、跳跃取消、或超时归鞘时清零）。

> **强制收尾清理**：在 `TickCombatFrame()` 每帧开头，若 `g_ymt.move != YamatoMove::None && nowSec >= g_ymt.moveEndSec`，**必须显式重置 `g_ymt.move = YamatoMove::None`**（并若此时未在 JC 链中则同步清零 `jjcChainCount` 与 `g_state.currentJjcChain`），彻底消除 D4 脏状态残留！

---

### 3.4 帧率无关毫秒（ms）全量参数表（`1f = 16.6667 ms`）

> **窗口边界统一约定**：为与 60fps 离散帧数完全等宽且零缝隙衔接，所有连续毫秒窗口均采用半开区间 **`[start_ms, end_ms)`**（等价于离散帧闭区间 `[start_f .. end_f]` 覆盖 `end_f - start_f + 1` 个完整帧）。下表同时列出离散帧键帧终点供对照。

#### 3.4.1 公共蓄力与输入缓冲常量（建议落入 `YamatoConfig` / `config.h`）

| 参数名（建议 `config.h` 字段） | 默认真值（ms） | 对应 60fps 帧数 | 引擎依据与说明 |
| :--- | ---: | ---: | :--- |
| `jcChargeThresholdMs` | **`500.0f`** | `30.0f` | `sk08_000_judgementcut.user.json` `ChargeFrame = 30.0f`（硬门槛，`<500ms` 绝不出 JC/JJC） |
| `jjcMaxChain` | **`3`** | — | `JudgementCutJR_MaxCountCondition(Count=3)`（`3 完` 或 `1 普 + 3 完 = 4 连`） |
| `jcNormalHitCount` / `jcNormalPulseStepMs` | **`3`** / **`116.7f`** | `3` / `7.0f` | `Frame=3 (4f wait) + HitFrame=2 (3f active)`，首段等待 `66.7ms (4f)`，总活跃 `350.0ms (21f)`，三段权重 `25%/25%/50%` |
| `jjcPerfectHitCount` / `jjcPerfectPulseStepMs` | **`9`** / **`83.3f`** | `9` / `5.0f` | `Frame=2 (3f wait) + HitFrame=1 (2f active)`，首段等待 `50.0ms (3f)`，总活跃 `750.0ms (45f)`，3 轮 `25%/25%/50%` = **`3.0×` 总伤** |
| `comboResetGraceMs` | **`420.0f`** | `25.2f` | 地面 `ComboA` 动作结束后维持连段步进的宽限时长（沿用现行平滑值） |
| `attackBufferMaxAgeMs` | **`220.0f`** | `13.2f` | `AttackReserve` 预输入最长留存时间，防止过旧点击延迟乱出刀 |
| `aerialLiftMaxCount` | **`3`** | — | 单次离地期间 `AerialRave` 允许触发微滞空冲量的上限（落地清零），防无限叠高 |

> **伤害倍率同步说明**：保持 `jcBaseDamageMul` 作为普通 JC（3 段）基准总倍率；完美 JJC（9 段）按 DMC5 真值设为 **`3.0×` 基准倍率**（即 `jjc12DamageMul` 默认对齐 `3.0 × jcBaseDamageMul`，或保持独立可配并在 INI 注明 `DMC5 1:1 = 3.0x`）；JJC #3 终结球仍仅在**第 9 段（末段）**施加 `ragdollBurst + jjcFinisherForce`，前 8 段保持 `Force = 0` 令敌人稳锁球心不被炸飞！

#### 3.4.2 中性轻砍（`ComboA_1/2/3` & `AerialRave_1/2`）起手保护、缓冲与 JC 窗口表

| 动作 | WMC 槽位 / 现行播速 | 命中点 `hitAtMs` | 缓冲窗起点 `attackReserveStartMs` | 可取消下刀 `attackCancelMs` | 动作总长 `moveEndMs` | 鞘口闪光 `Fl` | 完美窗 `JR [start, end)`（宽） | 普通 JC 窗 `JC [start, end]` | `Charge` 可蓄区间 |
| :--- | :--- | ---: | ---: | ---: | ---: | ---: | :--- | :--- | :--- |
| **`ComboA_1`** (`Mot=100`) | Slot `1` (`1.42×`) | `166.7` (`10f`) | **`133.3`** (`8f`) | **`250.0`** (`15f`) | `1383.3` (`83f`) *(WMC `540ms`)* | **`516.7`** (`31f`) | **`[533.3, 583.3)`** (`50.0ms` = `3f`) | **`[583.3, 1383.3]`** (`35..83f`) | `[0, 1383.3]` |
| **`ComboA_2`** (`Mot=101`) | Slot `0` (`1.42×`) | `116.7` (`7f`) | **`266.7`** (`16f`) | **`416.7`** (`25f`) | `1766.7` (`106f`) *(WMC `560ms`)* | **`633.3`** (`38f`) | **`[650.0, 700.0)`** (`50.0ms` = `3f`) | **`[700.0, 1766.7]`** (`42..106f`) | `[0, 800.0]` *(见注 1)* |
| **`ComboA_3`** (`Mot=110` A3) | Slot `10/11` (`1.28×`) | `133.3` (`8f`) & `333.3` (`20f`) | **`400.0`** (`24f`) | **`566.7`** (`34f`) | `1400.0` *(WMC `760ms`)* | **`650.0`** (`39f`) | **`[666.7, 733.3)`** (`66.7ms` = `4f`) | **`[733.3, 1400.0]`** (`44..84f`) | `[0, 1400.0]` |
| **`AerialRave_1`** (`Mot=200`) | Slot `1` (`1.45×`) | `100.0` (`6f`) | **`100.0`** (`6f`) | **`233.3`** (`14f`) | `1066.7` (`64f`) *(WMC `560ms`)* | **`500.0`** (`30f`) | **`[516.7, 600.0)`** (`83.3ms` = `5f`) | **`[600.0, 1066.7]`** (`36..64f`) | `[0, 1066.7]` |
| **`AerialRave_2`** (`Mot=201` 实速映射) | Slot `0` (`1.45×`) | `133.3` (`8f`) | **`133.3`** (`8f`) | **`300.0`** (`18f`) | `1300.0` *(WMC `560ms`)* | **`500.0`** *(见注 2)* | **`[516.7, 600.0)`** (`83.3ms` = `5f`) | **`[600.0, 1300.0]`** | `[0, 1300.0]` |

> **实现要点注释**：
> - **注 1（WMC 视觉时长 vs 逻辑收刀窗）**：DL1 第一人称 `TriggerWmcSlot` 仅播手臂挥砍动画（`540~760ms`），播完后手臂自动回持刀待机，而玩家在收刀惯性期（直到 `moveEndMs` 或按下移动/跳跃/下一刀）仍可保持按住 LMB 完成 `JR/JC` 释放。因此 `WMC durSec` 继续保持 `0.54~0.76s` 保证手臂挥砍干脆利落，而逻辑 `moveEndMs` 覆盖到 `JC` 窗口（若玩家松键且不触发 JC、或过了 `attackCancelMs` 点了下一刀，即立刻切出，绝不卡死手臂！）。对 `ComboA_2`，若从按下起持续按住，把 `Charge` 覆盖扩展到 `[0, 1766.7]` 可避免玩家按到 800ms 后莫名掉蓄力。
> - **注 2（`AerialRave_2` 实速映射说明）**：DMC5 原版 `Mot=201` 原始 78 帧经 `1.9×/0.5×/1.0×` 曲线拉长至 `93.16f`，其原始动画帧 `Fl@27, JR=[28..32]`（5 帧）在匀速 DL1 动作轴下若直接按 `27f = 450ms` 标定，从 `AerialRave_2` 起手干按将未达 `500ms` 蓄力门槛；因此在 DL1 匀速映射中将 `AerialRave_2` 的 `Fl` 对齐至 `500.0ms`、`JR` 保持原版 **5 帧宽度 `[516.7, 600.0)ms`**（与 `AerialRave_1` 等齐），兼顾匀速可达成性与原版 5f 窗口精度。
> - **注 3（零抽搐铁律）**：在 `elapsedMs < attackReserveStartMs` 期间按下 LMB **严格忽略新攻击触发**（不重置 WMC、不改 `hit1Pending`、不叠空中冲量），仅启动轨道 A 蓄力；在 `[attackReserveStartMs, attackCancelMs)` 按下 LMB 仅置 `bufferedMeleeAttack = true`，抵达 `attackCancelMs` 时自动消费并启动下一段，**绝不吞键、绝不提前自断**！
> - **注 4（跳/空/移动期间后台预蓄）**：当 `move == None` 时，若玩家在**跳跃上升/滞空刚起跳**（或刚结束其他动作不可出刀期）按住 LMB：
>   - **中立站立 / 中立滞空按住 LMB（1:1 复刻 DMC5）**：先正常起手 `ComboA_1`（地）或 `AerialRave_1`（空），同时轨道 A 从 `0` 开始后台蓄力（`0 → 500ms`）；在 `ComboA_1` 第 `533.3..583.3ms` 松手即出 JJC #1，`>= 583.3ms` 松手即出 Normal JC！
>   - **跳跃/冲刺/闪避/落地硬直期间预按 LMB**：只要在刚起跳的 **`120ms` 跳跃起跳宽限期（Jump-Startup Pre-Charge Grace）**内按住 LMB（不触发 `AerialRave_1`？或者按 DMC5 机制：DMC5 中在跳跃动画前几帧 `AttackStart` 未开启时按住 LMB 会静默蓄力不挥刀！），在 DL1 中只要记录 `jumpStartedAtSec`（检测 `Space` 按下且离地），在起跳前 **`100ms`（`6f`）** 视为 `Jump_Startup`（`AttackStart = false, Charge = true`）：此时按下并按住 LMB **静默后台蓄力不挥第一刀**，满 `500.0ms` 后松开直接放出空中次元斩！而在空中 `>100ms` 后按下 LMB 则正常先挥 `AerialRave_1` 并同步后台蓄力。该机制 1:1 还原 DMC5 维吉尔最经典的「起跳预蓄空中直出次元斩」！

#### 3.4.3 地面 / 空中 Normal JC & Perfect JJC 全套毫秒时间轴表（核心 1:1 常量）

> 所有时刻均以**触发该发次元斩的松键时刻 `T_fire = 0.0 ms`** 为基准；`ShellSpawn` 后首段命中按 `Normal +66.7ms (4f)` / `Perfect +50.0ms (3f)` 启动，其余各段按 `116.7ms (7f)` / `83.3ms (5f)` 等距排程。

| 阶段 / 状态 | `Start` 结束 / 拔刀闪光 `DrawFlash` | 弹体生成 `ShellSpawn` | 多段脉冲表（相对 `T_fire`，ms） | 鞘口提示 `SheathFlash` | 完美续链窗 `JR [start, end)`（键帧终点对照） | `Charge` 允许区（ms） | 攻击缓冲 `AR` / 可取消 `AS` | 跳跃可取消 `JS` | 动作总长 `MoveEnd` | 归鞘回魔 `Noto` |
| :--- | ---: | ---: | :--- | ---: | :--- | :--- | :--- | ---: | ---: | ---: |
| **`JC_Normal_Ground`**<br>(`400+401+402 T0`) | **`796.7 ms`** (`47.80f`) *(后撤前摇！)* | **`830.0 ms`** (`49.80f`) | **3 段** (`21f`): `896.7, 1013.3, 1130.0` *(权 `25/25/50%`)* | **`1196.7 ms`** (`71.80f`, `Finish F00`) | **`[1280.0, 1380.0)`** (`100ms = 6f`; 键帧 `1280.0..1363.3`) | `[0.0, 1446.7]` (`Finish F15`) | `AR=[1446.7, 1530.0)`<br>**`AS=1530.0`** (`Finish F20`) | `1446.7` (`Finish F15`) | `2230.0` (`133.80f`) | `1780.0` |
| **`JC_Normal_Air`**<br>(`410+411+412 T0`) | **`83.3 ms`** (`5.00f`) *(极速出刀！)* | **`116.7 ms`** (`7.00f`) | **3 段** (`21f`): `183.3, 300.0, 416.7` *(权 `25/25/50%`)* | **`516.7 ms`** (`31.00f`, `Finish F05`) | **`[600.0, 700.0)`** (`100ms = 6f`; 键帧 `600.0..683.3`) | `[0.0, 683.3]` (`Finish F15`) | `AR=[683.3, 766.7)`<br>**`AS=766.7`** (`Finish F20`) | `683.3` (`Finish F15`) | `1133.3` (`68.00f`) | `950.0` |
| **`JJC_Ground`** (#1/#2)<br>(`403+404+402 T1`) | **`100.0 ms`** (`6.00f`) *(原地瞬发！)* | **`109.5 ms`** (`6.57f`) | **9 段** (`45f`): `159.5` 起每 `83.3ms` 共 9 段至 `826.2` *(3 轮 `25/25/50%`)* | **`442.9 ms`** (`26.57f`, `Finish F00`) *(见 §3.6)* | **`[526.2, 626.2)`** (`100ms = 6f`; 键帧 `526.2..609.5`) | `[0.0, 692.9]` (`Finish F15`) | `AR=[526.2, 609.5)`<br>**`AS=609.5`** (`Finish F10`) *(见注)* | `526.2` (`Finish F05`) | `1476.2` (`88.57f`) | `1050.0` |
| **`JJC_Ground_Max`** (#3)<br>(`403+404 T1+402 T2`) | **`100.0 ms`** (`6.00f`) | **`109.5 ms`** (`6.57f`) | **9 段** (`45f`): 同上，**第 9 段 `826.2ms` 触发 Ragdoll 爆裂** | **无（禁闪）** | **无（`Filter=64` 截断）** | **禁蓄（`false`）** | `AR=[442.9, 509.5)`<br>**`AS=509.5`** (`Finish F04`) | **`442.9`** (`Finish F00`) | `1476.2` (`88.57f`) | `1120.0` |
| **`JJC_Air`** (#1/#2)<br>(`413+414+412 T1`) | **`83.3 ms`** (`5.00f`) | **`95.0 ms`** (`5.70f`) | **9 段** (`45f`): `145.0` 起每 `83.3ms` 共 9 段至 `811.7` | **`541.0 ms`** (`32.46f`, `Finish F05`) | **`[624.3, 724.3)`** (`100ms = 6f`; 键帧 `624.3..707.7`) | `[0.0, 707.7]` (`Finish F15`) | `AR=[541.0, 624.3)`<br>**`AS=624.3`** (`Finish F10`) *(见注)* | `541.0` (`Finish F05`) | `1157.7` (`69.46f`) | `1020.0` |
| **`JJC_Air_Max`** (#3)<br>(`413+414 T1+412 T2`) | **`83.3 ms`** (`5.00f`) | **`95.0 ms`** (`5.70f`) | **9 段** (`45f`): 同上，**第 9 段 `811.7ms` 触发 Ragdoll 爆裂** | **无（禁闪）** | **无（`Filter=64` 截断）** | **禁蓄（`false`）** | `AR=[457.6, 524.3)`<br>**`AS=524.3`** (`Finish F04`) | **`457.6`** (`Finish F00`) | `1157.7` (`69.46f`) | `1080.0` |

> **关键设计注记（确保连斩续蓄与收招接刀零冲突）**：
> - 在 `JJC_Ground` / `JJC_Air`（非 MAX）中：
>   - 玩家若想**续连斩**，必在 `Start` 或 `Loop` 早期（`< AR` 起点 `442.9/541.0ms`）就已经重新按住 LMB——该按压早于 `AR`，因此**绝不会**触发 `bufferedMeleeAttack`，只在轨道 A 静默蓄力，待进入 `JR` 窗松开即无缝出下一发 JJC！
>   - 玩家若想**放弃续连、在收招后直接挥平 A**，会在 `elapsedMs >= AR`（甚至 `>= AS`）时产生**新的 LMB Down 正边沿**：此时若 `chargeAccumMs` 根本来不及在 `JR` 关闭前达到 `500ms`（事实上 `AR` 距 `JR` 结束仅剩 `≤ 183ms < 500ms`！），该正边沿 100% 确定是平 A 意图，立即入 `bufferedMeleeAttack` 并在 `AS` 毫秒丝滑起手 `ComboA_1` / `AerialRave_1`，**彻底杜绝吞键**！
> - **地面普通 JC 的延迟拔刀实现**：`JC_Normal_Ground` 在 `T_fire = 0ms` 时先执行后撤步位移/蓄势姿态（或播放极慢起手），**不在 `0ms` 放拔刀闪光与次元球**；待 `elapsedMs >= 796.7ms` 触发 `TriggerWmcSlot(10/11)` + `jcDrawFlashAlpha = 1.0f` + `jcNormal` SFX；待 `elapsedMs >= 830.0ms` 生成 `activeSpheres`、`SpawnWorldFX` 与 3 段 `cutPulses`！由此 1:1 复现用户 Clip 1「松手后撤 `48f` → 极速拔刀一闪 → 球体切裂」的标志性节奏对比。
> - **空中 JC/JJC 微滞空**：在 `JC_Normal_Air` / `JJC_Air` / `JJC_Air_Max` 触发瞬间施加轻柔向上/零重力滞空托举（例如仅补偿下落速度或轻量 `y` 脉冲，且受 `JJC` 每发最多 1 次触发限制），保证 4 连空中次元斩不会在半空骤坠落地导致半途变成地面状态。

---

### 3.5 完整失误与边界行为矩阵（Fail / Edge-Case Matrix）

| 场景与输入操作 | 轨道 A `chargeAccumMs` | 轨道 B 所处区间 | 预期 1:1 确定性结果 | 禁止出现的错误行为 |
| :--- | :---: | :--- | :--- | :--- |
| **E1：中立快点（短按 `< 500ms`）** | `< 500ms` | `ComboA_1` 或 `AerialRave_1` | 正常播完当前平 A + 结算伤害 + 归鞘 Noto；**不触发任何 JC/JJC** | 严禁触发 JC/JJC |
| **E2：中立疯狂连点（间隔 `60~120ms`）** | `< 120ms` | `elapsedMs < attackReserveStartMs` / `[AR, AS)` | 前摇期内点击静默忽略；`[AR, AS)` 内点击入缓冲并于 `AS` 丝滑衔接到下一段（`A1→A2→A3` 或 `Air1→Air2`） | 严禁前摇自断抽搐、严禁吞伤害、严禁空中无限点飞 |
| **E3：Cut #1 窗口内松手（已蓄满）** | `≥ 500ms` | `ComboA_1/2/3` / `AerialRave_1/2` 之 `JR` | **触发 Perfect JJC #1**（`jjcChainCount = 1`，原地瞬发，9 段 `3.0×`） | 严禁降级为普通 JC |
| **E4：Cut #1 晚于 `JR` 松手（已蓄满）** | `≥ 500ms` | `ComboA_1/2/3` / `AerialRave_1/2` 之 `JC` | **触发 Normal JC**（`jjcChainCount` 保持 `0`，地后撤 `797ms` / 空 `83ms`，3 段 `1.0×`，仍可接后续 3 连 JJC！） | 严禁吞掉不发、严禁递增 `jjcChainCount` |
| **E5：起跳 `≤100ms` 内预按 LMB 满 `500ms` 松手** | `≥ 500ms` | `Jump_Startup` 后滞空（`move == None`） | **跳过空 A1 直接触发空中次元斩**（若处于跳跃落地/特技 `JR` 窗则 JJC，否则直出 `JC_Normal_Air` 或按设计落地） | 严禁忽略起跳预按导致满 500ms 放空 |
| **E6：连斩 Cut #2/#3/#4 在 `JR` 前过早松手** | 任意 | `elapsedMs < jrStartMs` | **干净断连**：`chargeAccumMs` 清零，继续播完当前 `JC/JJC` 收招，不发射次元斩、不强行平 A | 严禁降级出普通 JC、严禁把旧松键误当新点击 |
| **E7：连斩 Cut #2/#3/#4 在 `JR` 内松手，但重按空窗过大导致蓄力未满**（典型：地面重按延迟 `> 126.2ms`） | **`< 500ms`** | `elapsedMs ∈ [jrStartMs, jrEndMs)` | **蓄力未满断连**：严格拒绝触发 JJC！（1:1 复刻 DMC5 地面连斩因 `36.57f` 预算紧绷而比空中难的底层物理规律） | 严禁绕过 `500ms` 门槛偷偷补满蓄力 |
| **E8：连斩 Cut #2/#3/#4 晚于 `JR` 松手** | `≥ 500ms` | `elapsedMs >= jrEndMs` | **干净断连**：不可降级出普通 JC！不发次元斩；此后玩家若重新按下 LMB 则正常挥出平 A | 严禁降级为 Normal JC |
| **E9：第 3 发完美 JJC (`MAX`, `Filter=64`) 期间重按再松手** | 禁蓄（`0ms`） | `JJC_Ground_Max` / `JJC_Air_Max` | **触顶截断（如 Clip 2 第 5 发）**：无闪光、无蓄力、无第 4 发 JJC；`elapsedMs >= 442.9/457.6ms` 起开放 `AR`，`+66.7ms (4f)` 即可按左键切出平 A | 严禁突破 3 完美上限 |
| **E10：`JJC #3 MAX` 或 `JC_Normal` 收招期间快速点击左键** | `< 200ms` | `elapsedMs ∈ [AR, AS)` 或 `>= AS` | 命中 `AR` 缓冲并于 `AS`（`MAX`: `509.5/524.3ms`；`Normal`: `1530.0/766.7ms`）准时挥出 `ComboA_1` / `AerialRave_1`，**零吞键** | 严禁劫持进假蓄力态把点击吃掉 |
| **E11：蓄力或连斩途中打开暂停菜单 / 切换武器 / 窗口失焦** | 强制清零 | 强制归位 | 立即清空 `lmbHeld`、`chargeAccumMs`、`bufferedMeleeAttack`、`jjcChainCount`、取消未出刀的延迟拔刀 | 严禁关菜单后幽灵放次元斩 |

---

### 3.6 鞘口闪光与听觉提示对齐规范（Sheath-Flash Cue）

1. **常规轻砍与普通 JC / 空中 JJC**（`Fl` 到达时玩家持续按住可已达/临近 `500ms`）：
   - 在 `moveElapsedMs >= sheathFlashMs` 且 `lmbHeld && !sheathFlashPinged` 时触发 `g_state.sheathFlashAlpha = 1.0f` + `PlaySfx(g_sfx.chargePing, 0.95f)`（常规招式提前 `1f = 16.7ms`，次元斩收招提前 `5f = 83.3ms`）。
   - **前提门控**：常规招式须满足 `chargeAccumMs >= 500.0 - 16.7`（确保到 `JR` 开启时必达 `500ms`）；若玩家中途才按住导致到 `JR` 结束都不可能满 `500ms`（即 `remainingToJrEndMs + chargeAccumMs < 500.0`），**禁止假闪**，避免误导玩家！
2. **地面连斩 `JJC_Ground` 的双阶段精准提示**（解决 `Finish F00 = 442.9ms < 500.0ms` 的物理约束）：
   - 当 `lmbHeld` 且仍来得及在 `JR` 结束前蓄满（`rePressGapMs <= 126.2ms`）时：
     - 在 `442.9ms`（`Finish F00`）触发视觉节拍预告闪光（`sheathFlashAlpha = 0.75f`，提前 `5f` 预告即将开窗）；
     - 在 `chargeAccumMs` 首次跨越 `500.0ms` 且 `elapsedMs < 626.2ms` 时触发清脆 `chargePing` 音与满亮闪光（`sheathFlashAlpha = 1.0f`），精确标示「此刻松手必出 JJC」。
3. **`JJC_Ground_Max` / `JJC_Air_Max`（`Filter=64`）**：**完全关闭 `SheathFlash` 与 `chargePing`**，仅播 `JJC #3` 专属终结音 + 空间碎裂音与归鞘 Noto，给予玩家最直观的「三连已封顶」节奏收尾信号。

---

### 3.7 结构化验收日志契约（`dmc5_yamato.log`）

为便于 `game-runner` 与 `verifier` 通过自动化预设回放逐毫秒验收，建议 `mod-fixer` 在以下 4 处输出单行结构化日志（不影响战斗性能）：
- **攻击触发/缓冲**：`YamatoAttack: move=%s step=%d onGnd=%d buffered=%d elapsed=%.1fms`
- **前摇忽略（防抽搐证据）**：`YamatoInput: IGNORED_IN_STARTUP move=%s elapsed=%.1fms (< reserve=%.1fms)`
- **松键裁决（核心证据）**：`YamatoRelease: move=%s onGnd=%d hold=%.1fms charge=%.1fms elapsed=%.1fms verdict=%s chain=%d`（`verdict` 取值：`NONE_SUB500` / `JJC_PERFECT` / `JC_NORMAL` / `CHAIN_TOO_EARLY` / `CHAIN_TOO_LATE` / `CHAIN_MAX_CAP` / `CHAIN_CHARGE_SHORT`）
- **次元斩出刀与脉冲**：`JC_Fire: kind=%s onGnd=%d chain=%d drawAt=+%.1fms shellAt=+%.1fms pulses=%d`

---

### 3.8 `play_input_preset.py` 毫秒级自动化验收用例总表

下表全部用例均严格适配 [play_input_preset.py](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/tools/test/play_input_preset.py) 的 Suite JSON Schema（`{"fps": 60.0, "presets": {"<id>": {"events": [{"t_ms": ..., "action": "lmb_down"|"lmb_up"|"key_down"|"key_up"|"wait", ...}]}}}`），单次点击保持 `≥ 50ms` 且关键松键时刻均留足 `≥ 25ms` 的 60fps 帧相裕度（免疫 `16.67ms` 游戏采样相位抖动）。

| 用例 Preset ID | 测试目标与边界 | 精确事件时间表（`t_ms`, `action`） | 通过判定标准（日志 + 画面） |
| :--- | :--- | :--- | :--- |
| **`T01_neutral_single_tap`** | 单次短按平 A，绝不误出 JC | `0: lmb_down`, `60: lmb_up` | 仅触发 `ComboA_1` + 1 次 `hit1` + `Noto`；`verdict=NONE_SUB500`；`JC_Fire` = 0 |
| **`T02_neutral_rapid_spam_no_stutter`** | 高频连点左键防抽搐 + 完整 3 段连斩 | `0:D, 50:U`, `90:D, 140:U` *(前摇忽略)*, `180:D, 230:U` *(入 A1 缓冲→250ms 出 A2)*, `550:D, 600:U` *(入 A2 缓冲→667ms 出 A3)* | `90ms` 记录 `IGNORED_IN_STARTUP`；`A1→A2→A3` 顺滑连段无抽搐，A1 伤害不丢；`JC_Fire` = 0 |
| **`T03_hold_sub500_no_jc`** | 长按 `460ms`（`< 500ms` 硬门槛） | `0: lmb_down`, `460: lmb_up` | `charge ≈ 460 < 500ms`，`verdict=NONE_SUB500`；**绝不触发 JC/JJC** |
| **`T04_ground_comboa1_jjc1`** | 地面平 A1 窗口内松手出完美 JJC #1 | `0: lmb_down`, `558: lmb_up` *(`∈ [533.3, 583.3)ms`)* | `verdict=JJC_PERFECT`, `chain=1`；`drawAt=+100ms`, `shellAt=+109.5ms`, **`pulses=9`** |
| **`T05_ground_clip1_normal_jc`** | **用户 Clip 1 通过性校验**（地普通 JC） | `0: lmb_down`, `683: lmb_up` *(`41f ∈ [583.3, 1383.3]ms`)* | `verdict=JC_NORMAL`, `chain=0`；后撤前摇 **`drawAt=+796.7ms`**, `shellAt=+830.0ms`, **`pulses=3`** |
| **`T06_ground_1normal_3jjc_4chain`** | 地面「1 普 + 3 完 = 4 连」+ 第 5 发截断 | `0:D, 683:U` *(普JC)*; `720:D, 2013:U` *(+1330ms→JJC#1)*; `2050:D, 2595:U` *(gap 37ms,+582ms→JJC#2)*; `2632:D, 3177:U` *(gap 37ms,+582ms→JJC#3 MAX)*; `3214:D, 3759:U` *(第5次)* | 依次触发 `JC_NORMAL(3p) → JJC#1(9p) → JJC#2(9p) → JJC#3 MAX(9p)`；`3759ms` 记录 `CHAIN_MAX_CAP`，总计 **4 发** |
| **`T07_ground_3jjc_perfect_start`** | 地面完美起手「3 完 = 3 连」+ 第 4 发截断 | `0:D, 558:U` *(JJC#1)*; `595:D, 1140:U` *(JJC#2)*; `1177:D, 1722:U` *(JJC#3 MAX)*; `1759:D, 2304:U` *(第4次)* | 依次触发 `JJC#1 → JJC#2 → JJC#3 MAX`；`2304ms` 记录 `CHAIN_MAX_CAP`，总计 **3 发** |
| **`T08_ground_gap_too_wide_fail`** | 地面连斩重按空窗过大（`150ms > 126.2ms`）必断 | `0:D, 558:U` *(JJC#1)*; `708:D` *(gap=150ms)*, `1140:U` *(+582ms 在 JR 正中，但 `charge=432ms < 500`)* | `1140ms` 记录 `verdict=CHAIN_CHARGE_SHORT`；**不触发 JJC #2**（证明 1:1 `36.57f` 预算真值） |
| **`T09_chain_too_early_fail`** | 连斩过早松手（`< 526.2ms`）必断 | `0:D, 558:U` *(JJC#1)*; `590:D, 1048:U` *(+490ms < 526.2ms)* | `1048ms` 记录 `verdict=CHAIN_TOO_EARLY`；干净断连，不降级普通 JC |
| **`T10_chain_too_late_fail`** | 连斩过晚松手（`> 626.2ms`）必断不降级 | `0:D, 558:U` *(JJC#1)*; `595:D, 1248:U` *(+690ms > 626.2ms, `charge=653ms ≥ 500`)* | `1248ms` 记录 `verdict=CHAIN_TOO_LATE`；**绝不降级为普通 JC** |
| **`T11_air_clip2_1normal_3jjc_4chain`** | **用户 Clip 2 通过性校验**（空 1 普 + 3 完 + 第 5 发截断） | `0:key_down space, 60:key_up space`; `100:D, 750:U` *(39f→空普JC)*; `833:D, 1417:U` *(gap 83ms=5f,+667ms→空JJC#1)*; `1484:D, 2084:U` *(gap 67ms=4f,+667ms=40f→空JJC#2)*; `2151:D, 2751:U` *(gap 67ms=4f,+667ms=40f→空JJC#3 MAX)*; `2834:D, 3418:U` *(第5次)* | 完整命中 `JC_Normal_Air(3p, +83ms draw) → JJC_Air#1(9p) → JJC_Air#2(9p) → JJC_Air_Max#3(9p)`；`3418ms` 触发 `CHAIN_MAX_CAP`，角色全程保持滞空不早坠 |
| **`T12_air_jump_precharge_direct_jc`** | 起跳 `≤100ms` 静默预蓄直出空中次元斩 | `0:key_down space, 40:lmb_down, 60:key_up space, 600:lmb_up` | `40ms` 不触发 `AerialRave_1`（静默预蓄）；`600ms` (`charge=560ms ≥ 500`) 直接释放空中次元斩 |
| **`T13_air_rapid_spam_no_fly`** | 空中高频连点防抽搐与防无限飞升 | `0:key_down space, 60:key_up space`, `120:D,170:U`, `210:D,260:U`, `300:D,350:U`, `420:D,470:U`, `560:D,610:U` | `AerialRave_1/2` 仅按 `AS` (`233/300ms`) 平滑交替，无前摇抽搐；空中冲量受 `aerialLiftMaxCount=3` 封顶，不无限攀升 |
| **`T14_post_jc_tap_no_swallow`** | `JJC #3 MAX` 收招后立即短点左键零吞键 | `0:D, 558:U` *(JJC#1)*; `595:D, 1140:U` *(JJC#2)*; `1177:D, 1722:U` *(JJC#3 MAX)*; `2190:D, 2250:U` *(`T_max+468ms ∈ AR[442.9, 509.5)`)* | `2190ms` 命中 `AR` 缓冲并于 `2231.5ms` (`T_max + 509.5ms = Finish F04`) 准时挥出 `ComboA_1`，**零吞键** |

#### 3.8.1 可直接喂给 `play_input_preset.py` 的核心 Suite JSON 骨架示例（含 Clip 1 / Clip 2）

```json
{
  "fps": 60.0,
  "presets": {
    "T05_ground_clip1_normal_jc": {
      "events": [
        { "t_ms": 0.0,   "action": "lmb_down", "note": "ComboA_1 start + bg charge" },
        { "t_ms": 683.3, "action": "lmb_up",   "note": "Clip 1 F042 (41f): Ground Normal JC" }
      ]
    },
    "T06_ground_1normal_3jjc_4chain": {
      "events": [
        { "t_ms": 0.0,    "action": "lmb_down", "note": "ComboA_1 start" },
        { "t_ms": 683.3,  "action": "lmb_up",   "note": "Cut #1 Ground Normal JC" },
        { "t_ms": 720.0,  "action": "lmb_down", "note": "Re-hold (gap 36.7ms)" },
        { "t_ms": 2013.3, "action": "lmb_up",   "note": "Cut #2 Ground JJC #1 (+1330ms)" },
        { "t_ms": 2050.0, "action": "lmb_down", "note": "Re-hold (gap 36.7ms)" },
        { "t_ms": 2595.3, "action": "lmb_up",   "note": "Cut #3 Ground JJC #2 (+582ms)" },
        { "t_ms": 2632.0, "action": "lmb_down", "note": "Re-hold (gap 36.7ms)" },
        { "t_ms": 3177.3, "action": "lmb_up",   "note": "Cut #4 Ground JJC #3 MAX (+582ms)" },
        { "t_ms": 3214.0, "action": "lmb_down", "note": "5th hold (blocked by Filter=64)" },
        { "t_ms": 3759.3, "action": "lmb_up",   "note": "5th release -> must NOT fire JC" }
      ]
    },
    "T11_air_clip2_1normal_3jjc_4chain": {
      "events": [
        { "t_ms": 0.0,    "action": "key_down", "key": "space", "note": "Jump" },
        { "t_ms": 60.0,   "action": "key_up",   "key": "space" },
        { "t_ms": 100.0,  "action": "lmb_down", "note": "AerialRave_1 + bg charge" },
        { "t_ms": 750.0,  "action": "lmb_up",   "note": "Clip 2 #1 (39f): Air Normal JC" },
        { "t_ms": 833.3,  "action": "lmb_down", "note": "Re-hold (gap 83.3ms = 5f)" },
        { "t_ms": 1416.7, "action": "lmb_up",   "note": "Clip 2 #2 (+666.7ms = 40f): Air JJC #1" },
        { "t_ms": 1483.3, "action": "lmb_down", "note": "Re-hold (gap 66.7ms = 4f)" },
        { "t_ms": 2083.3, "action": "lmb_up",   "note": "Clip 2 #3 (+666.7ms = 40f): Air JJC #2" },
        { "t_ms": 2150.0, "action": "lmb_down", "note": "Re-hold (gap 66.7ms = 4f)" },
        { "t_ms": 2750.0, "action": "lmb_up",   "note": "Clip 2 #4 (+666.7ms = 40f): Air JJC #3 MAX" },
        { "t_ms": 2833.3, "action": "lmb_down", "note": "Clip 2 5th hold (gap 83.3ms = 5f)" },
        { "t_ms": 3416.7, "action": "lmb_up",   "note": "Clip 2 5th release -> capped by MaxCount=3" }
      ]
    }
  }
}
```

> 命令行验收调用示例（须在游戏前台激活且 `play_input_preset.py` 锁定 `DyingLightGame.exe` 时执行）：  
> `python F:\DL1-ModDev\mods\dl1-dmc5-yamato\tools\test\play_input_preset.py <suite.json> --preset T11_air_clip2_1normal_3jjc_4chain --post-wait-ms 1200`
