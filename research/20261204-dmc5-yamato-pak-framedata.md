# DMC5 维吉尔（`pl0800`）阎魔刀原生 PAK/EXE 60fps 帧数据与输入参数实证报告

> **落档日期**：2026-12-04  
> **数据来源（100% 本地一手二进制拆包）**：`G:\SteamLibrary\steamapps\common\Devil May Cry 5\`（`re_chunk_000.pak`、`re_chunk_000.pak.patch_001..008.pak`、`DevilMayCry5.exe`）  
> **校验样本**：`F:\DL1-ModDev\reference\dmc5\` 全部 4 段 1080p@60fps 含实时键鼠叠层的实机录像（**仅作通过性校验 / Pass-Through Verification，不作为标准窗口边界**）  
> **基准帧率**：RE Engine 动画时间轴严格按 **`60.0 fps`** 标定（`1f = 16.6667 ms`）。下文无特别说明均以 **60fps 帧数（人形 `1.0x`）** 给出，真魔人（SDT）与分身（DT）缩放率已单列。

---

## 一、数据源清单与二进制解析零漂移实证

### 1.1 核心 PAK 资产清单（按 patch 优先级实测定位）

共扫描并解析 4,954 条资产路径，以下为阎魔刀玩法/动作/判定/状态机/参数核心文件：

| 资产路径（`natives/x64/` 下） | 生效 PAK 与 Entry 索引 | 解压大小 | 二进制格式 & 解析校验状态 |
| :--- | :--- | ---: | :--- |
| `Scene/Players/pl0800.scn.19` | `patch_008.pak #29` | `113,821 B` | `SCN\0` + 嵌套 `RSZ\0`；核心角色/技能 UserData 全部 `delta = 0` |
| `Prefab/Character/Player/Weapon/wp08_000_yamato.pfb.16` | `patch_005.pak #6419` | `4,773 B` | `PFB\0` + `RSZ[1] @0x6E0` (`WeaponYamatoPLParameter`, `delta = 0`) |
| `Animation/Player/pl0800/pl0800.motbank.1` | `patch_005.pak #4439` | `1,444 B` | BankID 映射表（`0=Basic, 1=Move, 2=Special, 50=Damage, 101=Strafe, 200=Yamato, 210=Beowulf, 220=Forceedge, 600=Tail, 700=ev01`） |
| `Animation/Player/pl0800/motlist/pl0800_Yamato.motlist.85` | `patch_005.pak #5613` | `8,114,304 B` | `mlst` v85 + `mot ` v65 + `CLIP` v27；**48/48 动作全轨道 100% 解析** |
| `Animation/Player/pl0800/motlist/pl0800_Basic.motlist.85` | `patch_005.pak #5608` | `6,791,888 B` | `mlst` v85；50 动作全解析（含 `Trick_L/R_Landing` 完美次元斩窗） |
| `Animation/Player/pl0800/motlist/pl0800_Special.motlist.85` | `patch_005.pak #5610` | `10,191,112 B` | `mlst` v85；31 动作全解析（含 V 模式与挑衅完美次元斩窗） |
| `Animation/Player/pl0800/motlist/pl0800_Move.motlist.85` | `patch_005.pak #5609` | `5,777,792 B` | `mlst` v85；53 动作全解析 |
| `Animation/Player/pl0800/motfsm/pl0800.motfsm2.31` | `patch_008.pak #1491` | `406,304 B` | `mfs2` + `BHVT`；**812 节点 / 2,986 Action / 196 Cond / 230 Expr 零错误全解析** |
| `Collision/CharacterCollider/Player/pl0800.rcol.10` | `patch_005.pak #4447` | `1,411,556 B` | `RCOL` v10；558 组 / 1,766 碰撞体 / 1,231 RequestSet，**`RSZ delta = 0`**，195/195 阎魔刀 `reqId` 精准命中 |
| `Animation/Shell/shl08_000_judgementcut.fsmv2.30` | `patch_005.pak #7344` | `9,312 B` | 次元斩弹体 FSM + UVAR（普通 3 段 vs 完美 9 段） |
| `Collision/CharacterCollider/Shell/shl08_000_judgementcut.rcol.10` | `patch_005.pak #7343` | `4,986 B` | 次元斩弹体碰撞盒（3 组 / 9 RequestSet，**`RSZ delta = 0`**） |
| `Animation/Shell/shl08_000_judgementcutend{,finish,SM}.fsmv2.30` | `patch_005.pak #7346/#7348/#7350` | `3,936 / 1,968 / 1,744 B` | 次元斩·绝（JCE）捕抓/终结/场景破坏弹体 FSM |
| `Collision/CharacterCollider/Shell/shl08_000_judgementcutend{,finish,SM}.rcol.10` | `patch_005.pak #7345/#7347/#7349` | `2,568 / 842 / 828 B` | JCE 弹体碰撞盒（均 **`RSZ delta = 0`**） |
| `Animation/Shell/shl08_000_{rapidslashmultihit,scrapeSlashFinish}.fsmv2.30` | `patch_005.pak #7352/#7354` | `4,384 / 6,112 B` | 疾走居合多段与次元斩·裂（Void Slash）延迟爆破弹体 FSM |
| `Collision/CharacterCollider/Shell/shl08_000_{rapidslashmultihit,scrapeSlashFinish}.rcol.10` | `patch_005.pak #7351/#7353` | `3,066 / 16,968 B` | 上述两弹体碰撞盒（均 **`RSZ delta = 0`**） |

### 1.2 原生 `DevilMayCry5.exe`（TDB67 + x64 反汇编实证函数）

从 `DevilMayCry5.exe @0x053B7140` 解析完整 RE Engine `TDB67` 元数据（`62,396` 类型 / `398,632` 方法 / `142,834` 字段）与 `.data` 运行时 TypeDesc 表（`56,519` 类型 → `103,070` 原生函数 VA），对以下关键逻辑进行了 x64 反汇编核验：

| 类与方法名 | 原生 VA | 核验结论摘要 |
| :--- | :--- | :--- |
| `app.PlayerVergilPL.updateChargeAttackS00Cancel` | `0x1404554E0` | 强制 `JudgeMentCutCharge.get_isChargeActive() == true`；`isJudgeMentCutJR`（`+0x1C3D`）直接读取 `vergilTrack.JudgeMentCutJR`（`+0x8A`）或 `risingStarJRController.state == 2`；**无任何 SDT +1f 代码加宽**；完美取消时递增 `JudgementCutJR_EnableCount`（`+0x18E0`） |
| `app.PlayerVergilPL.onChargeDuringJudgementCut` | `0x140467690` | 仅在 `isChargeActive == true` 时响应 `JudgeMentCutJRRequestEffect`（`+0x88`）触发鞘口闪光 |
| `app.PlayerVergilPL.setupChargeJudgementCut` / `onCheckChargeStartJudgementCut` / `onChargeCompleteJudgementCut` / `onCheckChargeForceEndJudgementCut` | `0x140466520` / `0x140466D80` / `0x140466AC0` / `0x1404669A0` | `JudgeMentCutCharge` 由 `sk08_000_judgementcut.user.json` 初始化；全程**从不调用 `setLevel`/`setMaxCharge`/`set_timer`**（即蓄力只能从 0 累积至 `30.0f`） |
| `app.PlayerVergilPL.updateMotionSpeed` | `0x1405A6D30` | 将 `PlayerVergilSpeedTrack.MotionSpeed` 写入 `MotionNode+0x40` 驱动真实分段变速 |
| `app.PlayerVergilPL.initCommand` | `0x14046BEC0` | 完整注册维吉尔全部方向指令、锥角（`±70.0°`）、步进缓冲（`10.0f`）与 JCE 双键同时窗（`3.0f`） |
| `app.PlayerVergilPL.judgementCutCancel` / `checkAttackReleaseS` / `setJudgeMentCutBonus` | `0x1405C7750` / `0x140443CE0` / `0x140455230` | 分身同步取消、松键边沿检测、评价系统动作奖励（普通 `0x84` / 完美 `0x85` + `0x84`） |
| `app.ChargeChecker.update` / `updateState` / `get_isChargeActive` | `0x141F71B80` / `0x141F71DE0` / `0x141F6B7B0` | `timer += deltaTime`（在 `PlayerVergilPL @0x1405B9870` 传入受 `ActionSpeed` 缩放的 `GameModel.deltaTime`），`timer >= ChargeFrame (30.0f)` 才置 `currentLevel >= 1`（`isChargeActive = true`） |
| `app.fsm2.player.pl0800.JustReleaseCondition.evaluate` | `0x1419BF4A0` | 仅检查 `PlayerVergilPL+0x1C3D`（`isJudgeMentCutJR != 0`） |
| `app.fsm2.player.pl0800.JudgementCutJR_MaxCountCondition.evaluate` | `0x1407608F0` | 比较 `JudgementCutJR_EnableCount >= Count`（`setae`，FSM 中 `Count = 3`） |
| `app.fsm2.MotionSpeed.start` / `update` | `0x141CD7330` / `0x141CD7960` | 仅当 `_Enabled == true` 生效；而 JC 状态机中所有该 Action 均为 `_Enabled = false` |
| `app.player.JudgeMentCutMultiHitShell.start` / `update` | `0x14093E490` / `0x14093EC80` | 逐元素遍历 `colIndexList`：先等待 `timer > Frame`，再激活碰撞体 `timer > HitFrame`，循环至列表结束 |

---

## 二、核心引擎全局参数（`RSZ delta = 0` 原值）

### 2.1 蓄力参数（`pl0800.scn.19` 嵌套 `app.ChargeParameter`，`delta = 0`）

| 逻辑资产路径与 `pl0800.scn.19` 偏移 | 技能 | `ChargeFrame` | `DurationFrame` | `ChargeJustFrame (Start, Judge)` |
| :--- | :--- | ---: | ---: | :--- |
| `sk08_000_judgementcut.user.json` (`@0x0B680`) | **阎魔刀·次元斩** | **`30.0f`** (`500.0ms` @1.0x) | `0.0f` | `(0.0f, 0.0f)`（不使用，改用动作轨道 `JudgeMentCutJR`） |
| `sk08_001_charge.user.json` (`@0x0B780`) | 贝奥武夫蓄力（对照） | `23.0f / 105.0f / 107.0f` | `0.0f` | `(2.0, 10.0) / (2.0, 10.0) / (2.0, 15.0)` |
| `sk08_002_roundtrip.user.json` (`@0x0B8C0`) | 幻影刃·圆月轮（对照） | `45.0f` | `0.0f` | `(0.0f, 0.0f)` |

### 2.2 阎魔刀武器参数（`wp08_000_yamato.pfb.16 @0x006E0`，`app.WeaponYamatoPLParameter`，`delta = 0`）

| 字段路径 | 精确数值 | 含义说明 |
| :--- | :--- | :--- |
| `LockOnRange` | **`30.0 m`** | 阎魔刀技能有效锁定射程 |
| `JudgementCut.NoTargetLength` | **`10.0 m`** | 无锁定目标时次元斩球体在角色正前方的生成距离 |
| `JudgementCut.AddJustConcentGauge` | **`40.0`** | 完美次元斩（JJC）命中/触发追加集中力槽值（满槽 `300.0`） |
| `JudgementCut.ShellScale` | **`[0.75, 1.0, 1.3]`** | 对应集中力 **Lv0 / Lv1 / Lv2** 的次元斩球体缩放倍率 |
| `JudgementCut.DTAttackRate` | **`[1.305, 1.17, 1.0]`** | DT/SDT 状态下次元斩对不同目标/段位的伤害倍率数组（SDT 下可同时生成多个球体） |
| `JudgementCut.Num` | **`[3]`** | SDT 下单发次元斩最多同时锁定生成的目标球体数（**3 个目标**） |
| `JudgementCut.AdjustGround` | `GroundCheckOffsetY = 1.7`, `GroundCheckNormalOffsetZ = 1.04` | 球体贴地高度修正 |
| `JudgementCutEnd.*` | `SecExpand = 3.0s`, `MaxScale = 1.0`, `SecWaitAttack = 0.1s`, `SecAttack = 0.1s`, `SecAfterAttack = 1.0s`, `WorkRate = 0.01`, `RadiusPositionImage = 15.0m`, `NumGenerateImage = 12`, `SpeedImage = 50.0`, `SecIntervalGenerateImage = 0.01s`, `SecDisappearImage = 0.2s` | 次元斩·绝（JCE）展开、时间慢放率（`0.01` = 1% 近似绝对时停）、分身残影数量与半径 |

### 2.3 魔人 / 真魔人 / 集中力 / 公共系统参数（`pl0800.scn.19`，`delta = 0`）

- **`pl0800_deviltrigger.user.json` (`@0x08B60`)**：
  - 分身 DT：`InvocationCost = 1500.0`（1.5 格），`DownVal = 12.5/s`（`TriggerHeart = 6.25`），`ActionSpeed = 1.1`，`AttackRate = 1.1`，`DamageRate = 0.7`，分身延迟档位 `DelayFast = 3.0f` / `DelayDefault = 13.0f` / `DelaySlow = 30.0f`（切换冷却 `DelayChangeInterval = 45.0f`），分身次元斩横向偏移 `JudgementCutPositionOffsetX = 0.8m`。
- **`pl0820_thedeviltrigger.user.json` (`@0x08BD0` 嵌套 `TheDevil`)**：
  - 真魔人 SDT：**`ActionSpeed = 1.1`**（全动作与蓄力时钟加速 **1.1×**），`DamageRate = 0.5`，`Cost = 20.0`（`CostTriggerHeart = 9.5`），`HpRecoveryVal = 2.19`，`ToPourWaitTime = 90.0f`（蓄入真魔槽起手等待 1.5s），`ToPourValue = 50.0`。
  - 三大奥义真魔槽固定消耗：**`TheDTGaugeSubJudgementCutEnd = 3000`**（JCE）、`DeadlyBeowulfSkill = 3000`、`DeadlyForceedgeSkill = 3000`（注：10 格满槽 = `10,000`，每次消耗 `3,000` 即 3 格，非 SDT 模式下需满槽启动）。
- **`pl0800_concentPram.user.json` (`@0x0C4A0`)**：
  - 集中力槽上限 `Max = 300.0`，**Lv1 阈值 `50.0`**，**Lv2 阈值 `250.0`**。
  - 待机/步行/闪避增长 `AddPerFrame = [0.25, 0.45, 0.70]`（有效敌距 `15.0m`，Boss `30.0m`）；受击扣减 `SubDamage = -150.0`；奔跑超 `30.0f` 后每帧扣 `0.85`；完美闪避 `+20.0` / 完美瞬移闪避 `+100.0`（连按失误 `-60.0`，冷却 `90.0f`）；拼刀胜 `+30.0` / 败 `-30.0`；等级增益系数 `LvAddMag = [1.0, 0.75, 0.25]`、扣减系数 `LvSubMag = [0.5, 1.0, 1.5]`；攻击命中加成倍率 `AddAttackHitConcentRate = 1.3`。
- **`PlayerCommonParameter.user.json` (`@0x07120`)**：
  - 手动锁定最大距离 `ManualLockOnRange = 50.0m`（默认 `5.0m`），攻击延续锁定 `AttackLockOnContinuation = 10.0f`，自动锁定目标维持 `60.0f`；重落地禁取消 `LongLandingIgnoreCancelFrame = 18.0f`。

---

## 三、次元斩（Normal JC）与完美次元斩（Just JC）精确帧数据与机制实证

### 3.1 蓄力铁律：`30.0f` 硬门槛与「地面连斩极难 vs 空中连斩宽松」的数学实证

1. **任何次元斩（包含第 1 发普通/完美、以及连斩第 2/3/4 发完美）都必须完整蓄满 `30.0f`**（人形 `500.0ms`；SDT/DT 下因 `deltaTime × 1.1` 为 `30.0 / 1.1 = 27.27f = 454.5ms`）。
   - EXE 实证（`0x1404556AA`）：`updateChargeAttackS00Cancel` 在非自动辅助模式（`_playerAIType == 0`）下严格调用 `JudgeMentCutCharge.get_isChargeActive()`，而 `ChargeChecker` 仅当 `timer >= 30.0f` 才激活，且 `PlayerVergilPL` 从未通过代码捷径预填充 `timer` 或 `level`。
   - 佐证：4 个挑衅动作（`Provoke_1 / 12 / 14 / BP`）中，Capcom 动画师把 `JudgeMentCutCharge` 轨道起点**全部精确设在 `JudgeMentCutJR` 起点之前正好 `30.0f`**（`307→337`、`1863→1893`、`2008→2038`、`893→923`）。
2. **CLIP v27 阶梯布尔轨道边界语义**：
   - 原始关键帧实证：`ComboA_1` 为 `JudgeMentCutJR = [(32.0, True), (34.0, True)]` 紧接 `JudgeMentCut = [(35.0, True), (83.0, True)]`；`YMT_Judgementcut_Finish` 为 `[(5.0, True), (10.0, True)]`；`YMT_Air_Judgementcut_Finish` 为 `[(10.0, True), (15.0, True)]`。
   - 可见单段窗口起止关键帧均为 `True`，按帧索引闭区间 `[start, end]` 计算（跨度 `end - start + 1` 帧，例如 `32..34` = **3 帧**，`5..10` = **6 帧**，`10..15` = **6 帧**）；双窗招式第一段尾帧标记为 `False`（如 `Rapidslash_Finish`: `[(52.0, True), (58.0, False)]` 紧接 `JudgeMentCut @58.0`），实际为 `[52, 58)` = **6 帧**。
3. **彻底解开「地面 JJC 连斩为什么比空中难得多」的千古之谜**：
   - `402`（地面收招）与 `412`（空中收招）的 `JudgeMentCutJR` 轨道宽度**完全一致（均为 6 帧：`[5..10]` vs `[10..15]`）**！
   - 关键在于 `JudgeMentCutCharge = True` 覆盖 **`Start + Loop + Finish[0..15]`**，两者的「到窗口关闭前的可用蓄力总预算」截然不同：
     - **地面 JJC 连斩总预算**：`Start (6.0f) + Loop (20.57f) + Finish JR 终点 (10.0f) = 36.57f`（距离 `30.0f` 门槛仅有 **`6.57f`** 富余！）。当窗口于 `Finish F05` 开启时，即便玩家在上一发松键后 `0f` 瞬按，此时仅蓄到 `31.57f`；**只要玩家松键→重新按住的物理空窗为 `4f`（`67ms`，如实录 Clip 2 的人类手速），在 `Finish F05~F07` 期间蓄力仅 `27.57~29.57f < 30.0f`（`isChargeActive == false` 无法触发！），有效 JR 窗口被硬生生从 6 帧裁切为 `Finish F08..F10` 仅剩 2~3 帧（33~50ms）**！若空窗超过 `6.57f`（`110ms`），哪怕在 `F10` 松键也因蓄力未满 `30.0f` 而必断连。
     - **空中 JJC 连斩总预算**：`Start (5.0f) + Loop (22.46f) + Finish JR 终点 (15.0f) = 42.46f`（距离 `30.0f` 门槛有多达 **`12.46f`** 富余！）。当窗口于 `Finish F10` 开启时，即使玩家轻松停顿 **`4~5f`（`67~83ms`）** 再按住，到 `F10` 时也已蓄满 `32.46~33.46f >= 30.0f`，**完整享有全部 6 帧 `[10..15]`（`100ms`）完美窗**！

### 3.2 `pl0800_Yamato.motlist.85` + `pl0800.motfsm2.31` 地面/空中全套 JC & JJC 精确帧表

> **重大纠偏**：`pl0800.motfsm2.31` 中挂在 `[503/506/520/521/526]` 上的 `app.fsm2.MotionSpeed`（如 `Speed = 3.0` / `0.3`）其 **`_Enabled` 字段全部为 `False`**（废弃节点）！所有真实变速**完全来自** `pl0800_Yamato.motlist.85` 内的 `app.player.pl0300.PlayerVergilSpeedTrack.MotionSpeed`（经 `PlayerVergilPL.updateMotionSpeed @0x1405A6D30` 驱动），并在 DT/SDT 下再乘以 `ActionSpeed = 1.1`。

| 招式分支与 FSM 节点 | MotID & 动画名 | 原始帧数 | `MotionSpeed` 曲线 | 实际 60fps 帧数（人形 `1.0x` / SDT `1.1x`） | 关键轨道（`Shell / Drawing / Flash / JR / Charge / Cancel`） |
| :--- | :--- | ---: | :--- | ---: | :--- |
| **地面普通 JC 起手** `[499]` | `400` `YMT_Judgementcut_Start` | `66f` | `0-21: 2.0x`, `22-56: 1.0x`, `57-66: 5.0x` | **`47.80f`** (`797ms`) / **`43.45f`** (`724ms`) | `Charge=[0..66]`（全程可为下发预蓄） |
| **地面普通 JC 挥斩** `[500]` | `401` `YMT_Judgementcut_Loop` | `24f` | `1.0x` | **`24.00f`** (`400ms`) / **`21.82f`** (`364ms`) | **`Shell @2f`**（释放→生成弹体 **`49.80f`**），`Drawing=[1..19]`，`Flash @24f`，`Charge=[0..24]` |
| **地面普通 JC 收招** `[501]` `Filter=16` | `402` `YMT_Judgementcut_Finish` (`T0`) | `62f` | `1.0x` | **`62.00f`** / **`56.36f`** | `Flash @0f`，**`JR=[5..10]`**，`Charge=[0..15]`；取消：`Jump @15`（预输入 `10-15`）、`Atk/Cmd @20`（预输入 `15-20`）、`All @25` |
| **地面完美 JJC 起手** `[502/505]` | `403` `YMT_Justrelease_Start` | `6f` | `1.0x` | **`6.00f`** (`100ms`) / **`5.45f`** (`91ms`) | `Charge=[0..6]` |
| **地面完美 JJC 挥斩** `[503/506]` | `404` `YMT_Justrelease_Loop` | `72f` | **`0-72: 3.5x`** | **`20.57f`** (`343ms`) / **`18.70f`** (`312ms`) | **`Shell @2f`**（实帧 `0.57f`，释放→生成弹体 **`6.57f`**），`Drawing=[1..66]`，`ConcentJR @25f (+10)`，`T0(非MAX): Charge=[0..72]`，`T1(MAX): 无 Charge`；取消：`Jump @50`、`Cmd @55`、`Atk @60`（动画帧） |
| **地面完美 JJC 收招 (#1/#2)** `[504]` `Filter=32` | `402` `YMT_Judgementcut_Finish` (`T1`) | `62f` | `1.0x` | **`62.00f`** / **`56.36f`** | `Flash @0f`，**`JR=[5..10]`**，`Charge=[0..15]`；**取消提前**：`Jump @5`（预 `0-5`）、`Atk/Cmd @10`、`All @15` |
| **地面完美 JJC 收招 (#3 MAX)** `[507]` `Filter=64` | `402` `YMT_Judgementcut_Finish` (`T2`) | `62f` | `1.0x` | **`62.00f`** / **`56.36f`** | **无 `Flash`、无 `JR`、无 `Charge`**；**最快取消**：`Jump @0`、`Atk/Cmd @4`（预 `0-4`）、`All @15` |
| **空中普通 JC 起手** `[520]` | `410` `YMT_Air_Judgementcut_Start` | `5f` | `1.0x`（`0.3` 已禁用） | **`5.00f`** (`83ms`) / **`4.55f`** (`76ms`) | `Charge=[0..5]` |
| **空中普通 JC 挥斩** `[519]` | `411` `YMT_Air_Judgementcut_Loop` | `21f` | `1.0x` | **`21.00f`** (`350ms`) / **`19.09f`** (`318ms`) | **`Shell @2f`**（释放→生成弹体 **`7.00f`**），`Drawing=[3..17]`，`Charge=[0..21]` |
| **空中普通 JC 收招** `[518]` `Filter=16` | `412` `YMT_Air_Judgementcut_Finish` (`T0`) | `42f` | `1.0x` | **`42.00f`** / **`38.18f`** | `Flash @5f`，**`JR=[10..15]`**，`Charge=[0..15]`；取消：`Jump @15`（预 `10-15`）、`Atk/Cmd @20`（预 `15-20`）、`All @25` |
| **空中完美 JJC 起手** `[517/524]` | `413` `YMT_Air_Justrelease_Start` | `5f` | `1.0x` | **`5.00f`** (`83ms`) / **`4.55f`** (`76ms`) | `Charge=[0..5]` |
| **空中完美 JJC 挥斩** `[521/526]` | `414` `YMT_Air_Justrelease_Loop` | `64f` | **`0-64: 2.85x`** | **`22.46f`** (`374ms`) / **`20.41f`** (`340ms`) | **`Shell @2f`**（实帧 `0.70f`，释放→生成弹体 **`5.70f`**），`T0: Charge=[0..64]`，`T1(MAX): 无 Charge`；取消：`Jump/Cmd/Atk @61`（预 `56-61`） |
| **空中完美 JJC 收招 (#1/#2)** `[522]` `Filter=32` | `412` `YMT_Air_Judgementcut_Finish` (`T1`) | `42f` | `1.0x` | **`42.00f`** / **`38.18f`** | `Flash @5f`，**`JR=[10..15]`**，`Charge=[0..15]`；**取消提前**：`Jump @5`（预 `0-5`）、`Atk/Cmd @10`、`All @15` |
| **空中完美 JJC 收招 (#3 MAX)** `[525]` `Filter=64` | `412` `YMT_Air_Judgementcut_Finish` (`T2`) | `42f` | `1.0x` | **`42.00f`** / **`38.18f`** | **无 `Flash`、无 `JR`、无 `Charge`**；**最快取消**：`Jump @0`、`Atk/Cmd @4`（预 `0-4`）、`All @15` |

### 3.3 连斩周期、连斩上限、分身延迟与 SDT 差异汇总

| 指标 | 地面（人形 `1.0x` / SDT `1.1x`） | 空中（人形 `1.0x` / SDT `1.1x`） | 二进制依据 |
| :--- | :--- | :--- | :--- |
| **普通 JC → 完美 JJC #1 松键间隔** | **`76.80 .. 81.80f`** (`1280..1363ms`) / **`69.82 .. 74.36f`** | **`36.00 .. 41.00f`** (`600..683ms`) / **`32.73 .. 37.27f`** | `Start + Loop + Finish.JR` |
| **完美 JJC 连斩周期（松键→松键）** | **`31.57 .. 36.57f`** (`526..610ms`) / **`28.70 .. 33.25f`** | **`37.46 .. 42.46f`** (`624..708ms`) / **`34.05 .. 38.60f`** | `JustStart + JustLoop + Finish.JR` |
| **连斩再按住允许空窗上限（须满 `30f` 蓄力）** | **`≤ 6.57f`**（`109.5ms`）；超 `1.57f` 即开始裁切 JR 窗口！ | **`≤ 12.46f`**（`207.7ms`）；`≤ 7.46f` 享完整 6f 窗口 | `Budget - 30.0f` (`sk08_000`) |
| **松键→弹体生成延迟（Release-to-Shell）** | 普通 **`49.80f`** / 完美 **`6.57f`** | 普通 **`7.00f`** / 完美 **`5.70f`** | `Start + ShellTrack(@2f)/Speed` |
| **连斩上限（`JudgementCutJR_EnableCount`）** | 普通起手：**`1 普通 + 3 完美 = 4 连`**；完美起手：**`3 完美 = 3 连`** | 同左 | `JudgementCutJR_MaxCountCondition(Count=3)` (`0x1407608F0`)；仅 `isJudgeMentCutJR == true` 时 `+1`，回 `BaseMove/Provoke/Avoid` 清零 |
| **分身同步出刀延迟** | `DoppelDelay = WaitFrame(7.0f)` | `DoppelDelay = WaitFrame(7.0f)` | `pl0800.motfsm2.31` `[509/511/512/528/530/531]` |
| **SDT 对 `JR` 窗口的实际影响** | **代码无 +1f 加宽**，仅 `ActionSpeed = 1.1x` 加快动画与蓄力时钟（唯独 `Rapidslash_Finish` 的 `T1` 轨道将第一段 `JR` 由 `[52..58]` 放宽为 `[44..52]`） | **代码无 +1f 加宽**，仅 `ActionSpeed = 1.1x` | `updateChargeAttackS00Cancel @0x140455885` 与 `402/412` 轨道全量检查 |

### 3.4 次元斩弹体多段命中与集中力分级（`shl08_000_judgementcut.{fsmv2.30,rcol.10}`，`delta = 0`）

`app.player.JudgeMentCutMultiHitShell.update`（`0x14093EC80`）逐项遍历 `colIndexList`：每段先等待 `timer > Frame`（实为 `Frame + 1` 帧），再开启碰撞判定 `timer > HitFrame`（实为 `HitFrame + 1` 帧）：

| 集中力等级 | RCOL 组与基础球体半径 | `ShellScale`（`wp08_000`） | 单循环 3 段伤害（`1/2/3hit`） | 击退 `Reaction` / `Stylish` | **普通 JC**（`Frame=3, HitFrame=2`, **3 段**） | **完美 JJC**（`Frame=2, HitFrame=1`, **9 段**） |
| :---: | :---: | :---: | :---: | :---: | :--- | :--- |
| **Lv0** (`< 50`) | `grp=0`, `r = 2.0 m` | `0.75×` | `10 + 10 + 20 = 40` | `50/50/50` / `30/30/100` | `col=[0,1,2]`，活跃 **`21f`** (`7f×3`)，总伤 **`40`** | `col=[0,1,2]×3`，活跃 **`45f`** (`5f×9`)，总伤 **`120`** (**3.0×**) |
| **Lv1** (`50..249`) | `grp=1`, `r = 2.5 m` | `1.00×` | `15 + 15 + 30 = 60` | `50/50/80` / `30/30/140` | `col=[3,4,5]`，活跃 **`21f`**，总伤 **`60`** | `col=[3,4,5]×3`，活跃 **`45f`**，总伤 **`180`** (**3.0×**) |
| **Lv2** (`≥ 250`) | `grp=2`, `r = 2.6 m` | `1.30×` | `25 + 25 + 50 = 100` | `50/50/200` / `40/40/150` | `col=[6,7,8]`，活跃 **`21f`**，总伤 **`100`** | `col=[6,7,8]×3`，活跃 **`45f`**，总伤 **`300`** (**3.0×**) |

> **注**：弹体在 `Attack` 前有 `Init` 阶段 `TimerUV(ContinueTime=60.0, ContinueTimeGuid=35dee6f7-...)`（绑定 UVAR `FrameWait`），运行时由武器生成脚本写入覆盖值（详见 §8 `UNKNOWN` 清单；实录 Clip 1 观测从 `F090` 拔刀至 `F096` 球体首弧起帧约 `+6f`、`F114` 爆发重击约 `+24f`）。卡肉参数固定为 `HitStop = 0.0f @ 0.01`。

---

## 四、全 48 个阎魔刀动作完整 60fps 帧数据总表（`pl0800_Yamato.motlist.85` + `pl0800.rcol.10`）

> 表中帧号均来自 `pl0800_Yamato.motlist.85` 动画帧轴；「实际帧」为按 `PlayerVergilSpeedTrack.MotionSpeed` 分段积分后的 60fps 真实时长（人形 `1.0x`）；伤害为 `pl0800.rcol.10`（`delta = 0`）Lv0 基础伤害（多数直砍招式 Lv0/Lv1/Lv2 伤害相同、差异在碰撞范围或附加效果，特例已注）。缩略记号：`Fl`=鞘口闪光（`JudgeMentCutJRRequestEffect`）、`JR`=完美次元斩窗、`JC`=普通次元斩窗、`Ch`=可蓄力窗、`ShDT`=纳刀回魔人槽（`@帧:+值`）、`AR/AS`=攻击预输入/可取消、`CR/CS`=指令预输入/可取消、`JRv/JS`=跳跃预输入/可取消、`All`=全取消。

### 4.1 基础待机与移动（`MotID 0..80`，7 动作）

| MotID | 动画名 | 原始→实际帧 | 核心轨道摘要 |
| ---: | :--- | :---: | :--- |
| `0` | `pl0800_YMT_Idle_Battle` | `105 → 105.00f` | `AS/CS/JS/All=[0-258]` |
| `10` | `pl0800_Idle_Normal_to_YMT_Idle_Battle` | `105 → 105.00f` | 过渡动画 |
| `11` | `pl0800_YMT_Idle_Battle_to_Idle_Normal` | `105 → 105.00f` | 过渡动画 |
| `50` | `pl0800_YMT_Walk_Loop` | `64 → 64.00f` | `Ch=[0-110]` |
| `60` | `pl0800_YMT_Jog_Loop` | `46 → 46.00f` | `All=[0-46]` |
| `70` | `pl0800_YMT_Run_Loop` | `34 → 34.00f` | `All=[0-34]` |
| `80` | `pl0800_YMT_Dash_Loop` | `28 → 28.00f` | 奔跑循环 |

### 4.2 地面连段：Combo A / B / C 与 SDT 派生 Combo D / E（`MotID 100..160`，11 动作）

| MotID | 动画名（对应招式） | 原始→实际帧（变速摘要） | 活跃判定帧 & RCOL 伤害（卡肉/评价） | `Fl` / `JR` / `JC` / `Ch` / `ShDT` | 取消与输入缓冲轨道（动画帧） |
| ---: | :--- | :--- | :--- | :--- | :--- |
| `100` | `YMT_ComboA_1`（A1） | `83 → 83.00f` (`1.0x`) | `10-14` `r30`: **40** (`1f@0.2`, Sty 100) | `Fl@31`, **`JR=[32-34]`**(3f), `JC=[35-83]`, `Ch=[0-83]` | `CR=[8-15]`, `CS=[15-83]`, `JRv=[5-15]`, `JS=[15-83]`, `All=[43-83]` |
| `101` | `YMT_ComboA_2`（A2） | `106 → 106.00f` (`1.0x`) | `7-11` `r32`: **50** (`1f@0.2`, Sty 150) | `Fl@38`, **`JR=[39-41]`**(3f), `JC=[42-106]`, `Ch=[0-48,@106]` | `CR=[16-25]`, `CS=[25-106]`, `JRv=[15-25]`, `JS=[25-106]`, `All=[52-106]` |
| `102` | `YMT_ComboA_3`（Combo B 终结·插幻影剑挑空） | `180 → 180.00f` (`1.0x`) | `25-30` `r70`: **330** (`5f@0.0`, Sty 350) + `Sh@50,109` | `Fl@110`, **`JR=[111-122]`**(12f), `JC=[123-180]`, `Ch=[0-180]`, `ShDT@111:+1000` | `AS=[92-180]`, `CR=[35-45]`, `CS=[45-180]`, `JRv=[30-40]`, `JS=[40-180]`, `All=[59-67, 92-180]` |
| `110` | `YMT_ComboB_1`（A3 二连斩） | `230 → 230.00f` (`1.0x`) | `8-12` `r34`: **40**; `20-24` `r36`: **70** (`1f@0.2`, Sty 50×2) | `Fl@39`, **`JR=[40-43]`**(4f), `JC=[44-230]`, `Ch=[0-230]`, `ShDT@170:+1000` | `CR=[24-34]`, `CS=[34-230]`, `JRv=[19-29]`, `JS=[29-230]`, `All=[60-230]` |
| `111` | `YMT_ComboB_2`（A4 终结横斩） | `202 → 224.23f` (多段 `0.5x~1.3x`) | `25-31` `r38`: **100** (`5f@0.2`, Sty 200) | `Fl@54`, **`JR=[55-60]`**(6f), `JC=[61-206]`, `Ch=[0-206]`, `ShDT@151:+1000` | `AR=[58-68]`, `AS=[68-206]`, `CR=[45-55]`, `CS=[55-206]`, `JRv=[40-50]`, `JS=[50-206]`, `All=[68-206]` |
| `120` | `YMT_ComboC_Start`（C 起手） | `23 → 23.00f` (`1.0x`) | 无 | `Drawing=[0-4]` | — |
| `121` | `YMT_ComboC_Loop`（C 连打循环） | `38 → 38.00f` (`1.0x`) | `0-2/4-6/8-10/13-15/17-19/21-23/26-28/30-32/34-36` (`r77/78/79`): **15×9** (`0f`, Stun 15, Sty 30) | `Drawing=[0-38]` | `BarrageContinueComboAction`: `ReceptionTime=15.0f`, `MaxContinueFrame=120.0f` |
| `122` | `YMT_ComboC_Finish`（C 终结双斩） | `143 → 155.67f` (`0.6x~1.5x`) | `16-18` `r80`: **160**; `18-25` `r81`: **160** (`5f@0.1`, Stun 100, Sty 150×2) | `Fl@49`, **`JR=[50-61]`**(12f), `JC=[62-143]`, `Ch=[0-143]`, `ShDT@96:+1000` | `AR=[58-68]`, `AS=[68-143]`, `CR=[0-5,58-68]`, `CS=[5-15,68-143]`, `JRv=[53-63]`, `JS=[5-15,63-143]`, `All=[130-143]` |
| `150` | `YMT_ComboD_1_DT`（SDT A5） | `235 → 213.67f` (`3.0x/1.0x`) | `31-34` `r40`: **80**; `69-78` `r41`: **80** (`3f@0.2`, Sty 200/300) | `Fl@97`, **`JR=[98-105]`**(8f), `JC=[106-235]`, `Ch=[0-235]`, `ShDT@196:+1500` | `CR/JRv=[70-85]`, `CS/JS=[85-235]`, `All=[100-235]` |
| `151` | `YMT_ComboD_2_DT`（SDT A6 终结） | `269 → 269.00f` (`1.0x`) | `40-54` `r42`: **792** (`20f@0.0`, React 400, Sty 600) | `Fl@62,190`, **双窗 `JR=[63-82)` & `[191-201)`**, `JC=[83-191,201-269]`, `ShDT@191:+2000` | `AR/CR/JRv=[50-70]`, `AS/CS/JS=[70-269]`, `All=[140-269]` |
| `160` | `YMT_ComboE_DT`（SDT 派生终结） | `215 → 209.81f` (`1.25x/1.65x/1.0x`) | `26-39` `r601`: **150**; `34-40` `r611`: **150** + `Sh@50,164` | `Fl@59`, **双窗 `JR=[60-72)` & `[165-174]`**, `JC=[72-165,175-215]`, `ShDT@164:+1500` | `AR=[62-70]`, `AS=[70-215]`, `CR=[54-62]`, `CS=[62-215]`, `JRv=[46-55]`, `JS=[55-215]`, `All=[114-215]` |

### 4.3 空中连段与下劈：Aerial Rave A / B & Aerial Cleave（`MotID 200..302`，8 动作）

| MotID | 动画名（对应招式） | 原始→实际帧（变速摘要） | 活跃判定帧 & RCOL 伤害（卡肉/评价） | `Fl` / `JR` / `JC` / `Ch` / `ShDT` | 取消与输入缓冲轨道（动画帧） |
| ---: | :--- | :--- | :--- | :--- | :--- |
| `200` | `YMT_Aerialrave_A_1`（空 A1） | `64 → 64.00f` (`1.0x`) | `6-12` `r93`: **50** (`3f@0.2`, Sty 120) | `Fl@30`, **`JR=[31-35]`**(5f), `JC=[36-64]`, `Ch=[0-64]`, `ShDT@45:+100` | `CR/JRv=[4-14]`, `CS/JS=[14-64]` |
| `201` | `YMT_Aerialrave_A_2`（空 A2） | `78 → 93.16f` (`1.9x/0.5x/1.0x`) | `8-13` `r94`: **60** (`3f@0.2`, Sty 90) | `Fl@27`, **`JR=[28-32]`**(5f), `JC=[33-78]`, `Ch=[0-78]`, `ShDT@56:+200` | `CR/JRv=[8-18]`, `CS/JS=[18-78]` |
| `202` | `YMT_Aerialrave_A_3`（空 A3） | `73 → 79.33f` (`0.4x/1.2x/1.0x`) | `10-15` `r95`: **120** (`5f@0.2`, Sty 150) | `Fl@26`, **`JR=[27-31]`**(5f), `JC=[32-74]`, `Ch=[0-74]`, `ShDT@63:+300` | `AR/CR=[20-30]`, `AS/CS=[30-74]`, `JRv=[15-25]`, `JS=[25-74]` |
| `210` | `YMT_Aerialrave_B_1`（空 B3 乱斩） | `95 → 103.00f` (`5.0x/0.5x/1.0x`) | `9-11/13-15/17-19/21-23/25-27/29-31` (`r103..105`): **40×6** (`3f@0.2/0.0`, Stun 15, Sty 35) | `Fl@39`, **`JR=[40-44]`**(5f), `JC=[45-95]`, `Ch=[0-95]`, `ShDT@63:+1000` | `AS=[50-95]`, `CR/JRv=[20-30]`, `CS/JS=[30-95]` |
| `211` | `YMT_Aerialrave_B_2`（空 B4 劈落） | `78 → 98.67f` (`0.5x/1.5x/0.5x/1.0x`) | `15-20` `r106`: **100** (`6f@0.0`, Sty 150) | `Fl@36`, **`JR=[37-42]`**(6f), `JC=[43-77]`, `Ch=[0-77]`, `ShDT@63:+500` | `AR=[40-50]`, `AS=[50-77]`, `CR=[35-45]`, `CS=[45-77]`, `JRv=[30-40]`, `JS=[40-77]` |
| `300` | `YMT_Divingslash_Start`（Aerial Cleave 起手） | `30 → 30.00f` (`1.0x`) | `5-8` `r578`: **50** | — | — |
| `301` | `YMT_Divingslash_Loop`（Aerial Cleave 坠落） | `10 → 10.00f` (`1.0x`) | `0/10` `r579`: 0（检测判定） | `Ch=[2-10]` | 落地切 `302` |
| `302` | `YMT_Divingslash_Finish`（Aerial Cleave 落地斩） | `144 → 144.00f` (`1.0x`) | `1-4` `r580`: **200** | `Fl@29`, **双窗 `JR=[30-36)` & `[83-90]`**, `JC=[36-83,91-144]`, `Ch=[0-144]`, `ShDT@82:+500` | `AR/CR=[25-35]`, `AS/CS=[35-144]`, `JRv=[10-20]`, `JS=[20-144]`, `All=[54-144]` |

### 4.4 次元斩系列（`MotID 400..414`，10 动作）

详见 **§3.2** 全表（含 `400..404` 地面、`410..414` 空中全部变速曲线、多 Filter 取消表与精确周期）。

### 4.5 专属指令技：Upper Slash / Rapid Slash / Rising Star / Void Slash / JCE / 纳刀与弹刀（`MotID 500..9010`，12 动作）

| MotID | 动画名（对应招式） | 原始→实际帧（变速摘要） | 活跃判定帧 & RCOL 伤害 / 弹体 | `Fl` / `JR` / `JC` / `Ch` / `ShDT` | 取消与输入缓冲轨道（动画帧） |
| ---: | :--- | :--- | :--- | :--- | :--- |
| `500` | `YMT_Upperslash`（挑空斩） | `179 → 190.14f` (`30-36: 0.35x`) | `19-22` `r116`: **90** | `Fl@34`, **`JR=[35-39]`**(5f), `JC=[40-179]`, `Ch=[0-179]`, `ShDT@110:+500` | `AS=[60-179]`, `CR=[40-50]`, `CS=[50-179]`, `JRv=[20-30]`, `JS=[30-179]`, `All=[70-179]` |
| `501` | `YMT_Upperslash_Jump`（长按升空追击） | `34 → 38.00f` (`9-13: 0.5x`) | `2-7` `r116`: **90** | `Ch=[0-34]`, `ShDT@23:+200` | `AR/CR/JRv=[10-15]`, `AS/CS/JS=[15-34]`（由 `UpperSlashButtonCheck` 触发） |
| `600` | `YMT_Rapidslash_Start`（疾走居合起手） | `10 → 10.00f` (`1.0x`) | `0/10` `r120`: 0（检测） | — | `T1(SDT): CR=[2-10]` |
| `601` | `YMT_Rapidslash_Loop`（疾走居合突进） | `8 → 8.00f` (`1.0x`) | `0/9` `r121/122`: **20×2**（DT `r543`: **40**） | — | `T1(SDT): CR=[0-2], CS=[3-9]` |
| `602` | `YMT_Rapidslash_Finish`（疾走居合收招） | `143 → 129.67f` (`0-40: 1.5x`) | `7-10` `r123`: **80**; `10-26` `r124`: **80** + 弹体 `shl08_000_rapidslashmultihit @26`（3 波：`Wait 0.5/0.7/1.0s`，Lv0/1/2 伤 `15/20/10`，SDT `10/20/10`） | **人形 `T0` (`Filter=16`)**：`Fl@51`, **`JR=[52-58)` & `[99-107)`**, `ShDT@96:+300`；<br>**SDT `T1` (`Filter=17`)**：`Fl@43`, **`JR=[44-52)` & `[99-107)`**, `ShDT@96:+1000` | `T0`: `AR/CR=[97-107]`, `AS/CS=[107-143]`, `JRv=[87-97]`, `JS=[97-143]`, `All=[124-143]`；<br>`T1(SDT)`: `AR=[50-60]`, `AS=[60-143]`, `CS=[0-143]`, `JRv=[45-55]`, `JS=[55-143]`, `All=[103-143]` |
| `610` | `YMT_Risingstar`（罗闪天翔） | `106 → 107.29f` (`1.5x/0.7x/1.0x`) | `14-20` `r125`: **80**; `33-38` `r126`: **70** (`Stun 20, Sty 200`) | `Ch=[0-106]`, `ShDT@83:+1500`；**JR 不走轨道，改由 FSM `RisingstarStart(justReleaseTime=8.0f)` + `risingStarJRController.state==2` 判定！** | `AR=[40-50]`, `AS=[50-106]`, `CR=[51-61]`, `CS=[61-106]`, `JRv=[46-56]`, `JS=[56-106]`, `All=[80-106]` |
| `700` | `YMT_Spaceslash`（次元斩·裂 / Void Slash） | `210 → 210.00f` (`1.0x`) | `40-46` `r589`: **250** + 弹体 `shl08_000_scrapeSlashFinish @42`（延迟减速/爆破，定时 `102/118/200f`，Lv0/1/2 React `50/200/400`，SDT `50/250/400`，`ExitFrame=161.0`） | `Fl@79,160`, **双窗 `JR=[54-61)` & `[161-168]`**, `JC=[62-160,169-210]`, `Ch=[0-210]`, `ShDT@159:+1500` | `AR/CR=[120-130]`, `AS/CS=[130-210]`, `JRv=[110-120]`, `JS=[120-210]`, `All=[170-210]` |
| `1000` | `YMT_Judgementcut_End_Start`（JCE 起手） | `98 → 125.56f` (`0-20: 0.3x`, `20-50: 1.0x`, `50-93: 1.8x`, `93-98: 1.0x`) | **`Shell @90f`**（实帧 `118.89f` @1.0x / **`108.08f` @SDT 1.1x**） | `Drawing=[76-98]` | `JS=[0-60]`（前段极早跳跃取消窗口，详见 §5） |
| `1001` | `YMT_Judgementcut_End_Finish`（JCE 收刀） | `187 → 187.00f` (`1.0x` / SDT **`170.00f`**) | 终结弹体 `shl08_000_judgementcutendfinish`: **1500** (`React 600, Stun 600, Sty 1200`) | `Fl@121`, **`JR=[122-131]`**(10f, `ConcentJR=+50`), `JC=[132-187]`, `Ch=[0-187]`, `Drawing=[0-108]` | `AR/CR=[145-155]`, `AS/CS=[155-187]`, `JRv=[120-130]`, `JS=[130-187]`, `All=[170-187]` |
| `3010` | `YMT_Noutou_ArmOnly`（副层纳刀） | `45 → 45.00f` (`1.0x`) | 无 | `Drawing=[0-20]` | 仅上半身纳刀叠加层 |
| `9000` | `YMT_Repelled`（地面弹刀） | `142 → 142.00f` (`1.0x`) | 无 | `Fl@34`, **`JR=[35-39]`**(5f), `JC=[40-142]`, `Ch=[0-142]`, `ShDT@87:+100` | `AR/CR=[55-60]`, `AS/CS=[60-142]`, `JRv=[25-30]`, `JS=[30-142]`, `All=[70-142]` |
| `9010` | `YMT_Air_Repelled`（空中弹刀） | `90 → 90.00f` (`1.0x`) | 无 | `Fl@29`, **`JR=[30-34]`**(5f), `JC=[35-90]`, `Ch=[0-90]`, `ShDT@71:+100` | `AR/CR=[40-45]`, `AS/CS=[45-90]`, `JRv=[25-30]`, `JS=[30-90]`, `All=[55-90]` |

### 4.6 非阎魔刀动作中的隐藏 JC / JJC 窗口（`pl0800_Basic` / `pl0800_Special`）

除上述阎魔刀自身动作外，以下 `Basic` / `Special` 动作同样带有 `JudgeMentCutJR` 与 `JudgeMentCutCharge` 轨道（允许「闪避瞬移落地直接出完美次元斩」或「挑衅纳刀完美次元斩」）：

| 所在 Bank & MotID | 动画名 | 总帧数 | `Fl` / `JR` / `JC` / `Ch` / `ShDT` |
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

## 五、次元斩·绝（JCE）完整引擎时间轴与弹体参数

1. **状态机结构（`pl0800.motfsm2.31` `[464] YM_JudgeMentCutEnd`）**：
   - 父节点挂 `StylishNoRankDownAction` + `ParrySettingAction(NoReaction=true)` + `app.fsm2.player.pl0800.JudgementCutEnd`。
   - 子节点 1 `[497]` `YMT_Judgementcut_End_Start`（`Mot=1000`, `98f`）：挂 `StartJudgementCutEnd`；`MotionSpeed` 曲线为 `0-20: 0.3x` → `20-50: 1.0x` → `50-93: 1.8x` → `93-98: 1.0x`，真实时长 = **`125.56f`（人形 `1.0x`） / `114.15f`（SDT `1.1x`）**！
   - `ShellTrack @90f`：对应实际 **`118.89f`（1.0x） / `108.08f`（SDT 1.1x）** 触发 `shl08_000_judgementcutend.pfb`。
   - 前摇取消窗：`Mot=1000` 带有 `JumpStart = [0..60]`（动画帧，SDT 下约前 `80f` 内，但须视状态机层是否允许跳出，详见 §8）。
   - 子节点 2 `[498]` `YMT_Judgementcut_End_Finish`（`Mot=1001`, `187f`）：经 `ConditionNodeWorkEnd` 切入，挂 `FinishJudgementCutEnd`；`1.0x` 下 `187.00f`，**SDT `1.1x` 下 `170.00f`**。其中 `YamatoDrawingSword = [0..108]`（SDT `1.1x` 下第 **`98.18f`** 归鞘合拢咔嗒！），随后 `Flash @121`、`JR = [122..131]`（可接完美次元斩且 `+50` 集中力！）。
2. **三枚 JCE 弹体（`delta = 0`）**：
   - `shl08_000_judgementcutend.{fsmv2.30,rcol.10}`：`ReqId=0`（`掴み`，捕抓判定）+ `ReqId=1/2/3`（常规/吉尔伽美什战/M19-M20 专用全屏攻击判定，各 `dmg=0.0` 仅用于捕抓冻结与触发乱斩演出，`Timer=10.0f` / `150.0f`）。
   - `shl08_000_judgementcutendfinish.{fsmv2.30,rcol.10}`：`WaitTimer = 0.1s` 后激活 `ReqId=0`（`次元斬絶`）：**`Damage = 1500.0`, `Reaction = 600.0`, `Stun = 600.0`, `Stylish = 1200.0`**。
   - `shl08_000_judgementcutendSM.{fsmv2.30,rcol.10}`：`ReqId=1`（`SM破壊`，场景物体破坏判定，`Damage = 1500.0`）。

---

## 六、阎魔刀出招指令定义与输入缓冲（`PlayerVergilPL.initCommand @0x14046BEC0`）

直接反编译 `app.PlayerVergilPL.initCommand`（`0x14046BEC0`）得到的全部底层指令注册常数：

| 内部命令名 / 掩码 | 对应阎魔刀招式 | 原生输入组合定义 | 方向锥角 / 步进缓冲 / 同时窗 |
| :--- | :--- | :--- | :--- |
| `AttackS`（短按） | Combo A / B / C / Aerial Rave A / B | 单按近战键；Combo B/C 与空 B 靠停顿落入前序动作的 `Delay` / `AttackReserve00` 窗口 | 逐招 `AttackReserve00`（多为 `5~20f`，见 §4 表） |
| `AttackS`（按住≥30f后松开） | 次元斩 / 完美次元斩 | 负边沿释放（`checkAttackReleaseS @0x140443CE0`）+ `ChargeFrame >= 30.0f` | 完美窗由当前动作 `JudgeMentCutJR` 轨道决定（3~15f 不等，见 §3–4） |
| `LeverFrontS` | **疾走居合（Rapid Slash）**（地）/ **Aerial Cleave**（空） | `LockOn(按住)` + `前(朝向目标)` + `AttackS(触发)` | 锥角 **`±70.0°`**，单向缓冲 `1.0f` + 招式 `CommandReserve`（多为 `10f`） |
| `LeverBackS` | **挑空斩（Upper Slash）**（长按升空追击） | `LockOn(按住)` + `后(背向目标)` + `AttackS(触发)`（长按经 `UpperSlashButtonCheck` 转 `501`） | 锥角 **`±70.0°`**；`Rising Star` 由疾走居合期间长按触发 `RisingstarCondition` |
| `LeverBackFrontS` (`0x10`) | **次元斩·裂（Void Slash）** | `LockOn(按住)` + `后(±70°)` → `前(±70°)` + `AttackS(触发)` | 锥角 **`±70.0°`**，步进受理计时 **`10.0f`**（`166.7ms`） |
| `Special00` (`0x2000000000000`) | **次元斩·绝（Judgement Cut End）** | `LockOn(按住)` + `前(±70°, 10.0f)` + **`(Style + AttackS)` 双键同时按**（正反两顺序 `Style→AttackS` 与 `AttackS→Style` 均注册） | **双键同时容差 = `3.0f`（`50.0ms`）**；消耗 `3000` 真魔槽 |
| `LeverRoll` (`0x100000000000`) | World of V（通用秘奥义，对照） | `LockOn(30.0f)` + 270° 摇杆旋转（`20.0f` 窗）+ `Style(触发)` | 摇杆转圈 `20.0f` |
| `BarrageContinueComboAction` | Combo C 连打延长 | `YMT_ComboC_Loop` 期间连打 `AttackS` | 单次受理 **`15.0f`**（`250ms`），最长连打 **`120.0f`**（`2.0s`） |

> **按键缓冲机制说明**：RE Engine 并非使用全局单一固定输入缓冲，而是通过 `pl0800_Yamato.motlist.85` 中**逐动作手工编排**的 `AttackReserve00` / `CommandReserve` / `JumpReserve` 布尔轨道实现预输入（典型宽度 `5~10f`，即 `83~167ms`，例如 `ComboA_1` 的 `CommandReserve=[8..15]` 接 `CommandStart=[15..83]`、`Judgementcut_Finish` 的 `AttackReserve00=[15..20]` 接 `AttackStart00=[20..62]`）。

---

## 七、4 段 1080p@60fps 实录视频「通过性校验（Pass-Through Verification）」

> **校验原则声明**：以下 4 段实录视频（`F:\DL1-ModDev\reference\dmc5\`）均为**通过性校验样本**——即每一帧实录的按键保持/松开时刻与动画里程碑**必须严格落入上述二进制解包受理区间内**，但单次实录时刻**不是**标准窗口的精确边界。全部按键时刻均通过逐帧读取画面左下角键鼠叠层 RGB（`LMB` 按下 `B≈186 / B-R≈100`，松开 `B≈95 / B-R≈45~50`）并与抽帧拼图人工核对确认。

### 7.1 Clip 1：`地面单次普通次元斩.mp4`（`153f`，人形 `1.0x`，集中 Lv2）

| 实录事件（60fps 帧号） | 叠层/画面实测值 | 解包理论区间/真值 | 校验结论 |
| :--- | :--- | :--- | :---: |
| `LMB` 按下保持 | `F001..F041`（保持 **`41f`**） | 蓄力门槛 **`≥ 30.0f`**（`ComboA_1` 期间后台蓄力） | **PASS**（`41 ≥ 30`） |
| 鞘口蓄力就绪闪光 | `F030..F032` 明显蓝白星芒 | `ChargeFrame = 30.0f` + `ComboA_1 Fl@31` | **PASS**（误差 ≤1f） |
| `LMB` 松开触发普通 JC | **`F042`**（`ComboA_1` 约第 `41f`） | `ComboA_1`: `JR=[32..34]`，**`JC=[35..83]`** | **PASS**（`41 ∈ [35..83]`，越过 `JR` 窗进普通 JC） |
| 地面普通 JC 后撤前摇 | `F042..F089`（实测 **`48f`**） | `400 YMT_Judgementcut_Start`: **`47.80f`** | **PASS**（差 **`0.20f`**） |
| 极速拔刀挥斩闪光 | **`F090..F091`** | `401 YMT_Judgementcut_Loop` 启动 + `Shell @+2f` | **PASS** |

### 7.2 Clip 2：`空中次元斩加完美次元斩共四下.mp4`（`223f`，人形 `1.0x`，集中 Lv2）

| 连发序号 | `LMB` 按住帧段（时长） | `LMB` 松开帧（空窗时长） | 与上发松键间隔 `Δf` | 拔刀闪光帧（延迟） | 解包理论受理区间与真值 | 校验结论 |
| :--- | :--- | :--- | ---: | :--- | :--- | :---: |
| **第 1 发（空普通 JC）** | `F001..F039` (**`39f`**) | **`F040`** (`5f`) | 起手 | `F045` (**`+5f`**) | 蓄力 `39 ≥ 30`；`Aerialrave_A_1 JC=[36..64]`；`410 Start = 5.0f` | **PASS** |
| **第 2 发（空 JJC #1）** | `F045..F081` (**`37f`**) | **`F082`** (`4f`) | **`+42f`**（起播后 `41f`） | `F087` (**`+5f`**) | 蓄力 `37 ≥ 30`；空普通→完美周期 **`[36.0..41.0]f`**（含 1f 输入采样）；`413 Start = 5.0f` | **PASS** |
| **第 3 发（空 JJC #2）** | `F086..F121` (**`36f`**) | **`F122`** (`4f`) | **`+40f`** | `F127` (**`+5f`**) | 蓄力 `36 ≥ 30`；空完美连斩周期 **`[37.46..42.46]f`**（正中！）；`413 Start = 5.0f` | **PASS** |
| **第 4 发（空 JJC #3 MAX）** | `F126..F161` (**`36f`**) | **`F162`** (`5f`) | **`+40f`** | `F167` (**`+5f`**) | 蓄力 `36 ≥ 30`；空完美连斩周期 **`[37.46..42.46]f`**（正中！）；`413 Start = 5.0f` | **PASS** |
| **第 5 次松键（触顶截断）** | `F167..F201` (`35f`) | **`F202`** (`4f`) | `+40f`（节奏完全一致） | **无次元斩**（`F206..F215` 转为普通空中挥刀下落） | `JudgementCutJR_MaxCountCondition(Count=3)` → `Filter=64`（**无 JR / 无 Charge**） | **PASS（直接实证实机上限=3 完美）** |

### 7.3 Clip 3 (`次元斩绝.mp4`, `377f`) & Clip 4 (`次元斩绝带运镜.mp4`, `378f`)（SDT `1.1x`，集中 Lv2）

| 实录事件 | Clip 3 实测（`T0 = F004`） | Clip 4 实测（`T0 = F002`） | 解包理论真值（SDT `1.1x`） | 校验结论 |
| :--- | :--- | :--- | :--- | :---: |
| 双键输入同步差 `Δ(LMB, Style/MB4)` | `Shift+W` 预按，`LMB` & `MB4` 均在 `F004` 拉高（**`Δ = 0f`**） | `Shift+W+LMB` @`F001`，`MB4` @`F002`（**`Δ = 1f`**） | `Special00` 双键容差 **`≤ 3.0f`** | **PASS** |
| `Judgementcut_End_Start` 全长 | `F004..F118`（**`114f`**） | `F002..F116`（**`114f`**） | `125.56f / 1.1 =` **`114.15f`** | **PASS**（差 **`0.15f`**！） |
| `ShellTrack @90` 展开瞬爆点 | `F112..F114` 蓝白强光爆发（`+108..110f`） | `F110..F112`（`+108..110f`） | `118.89f / 1.1 =` **`108.08f`** | **PASS**（差 **`<1f`**） |
| 暗域乱斩与现身滑行 | `F118..F210`（`92f`） | `F116..F208`（`92f`） | `JudgementCutEnd` 弹体 + 残影期（`F210` 切入 `End_Finish`） | **PASS** |
| `End_Finish` 归鞘咔嗒 + 碎镜爆裂 | `F308..F310` 合鞘星芒（`End_Finish` 第 **`98..100f`**）→ `F315` 碎屏爆碎 | `F306..F308`（同为第 **`98..100f`**） | `YamatoDrawingSword` 终点 `@108f / 1.1 =` **`98.18f`** | **PASS**（差 **`<1f`**！） |
| 整体收势总长 | `F210 + 167f = F377` | `F208 + 170f = F378` | `End_Finish 187f / 1.1 =` **`170.00f`** | **PASS** |

---

## 八、显式 `UNKNOWN` 清单（PAK / 本次反编译中未获一手确认的项）

严格遵守「查无实据绝不编造」纪律，以下参数在本轮拆包与反编译中未获取明确常量值，标记为 **`UNKNOWN`**：

1. **`shl08_000_judgementcut.fsmv2.30` 的运行时 `FrameWait` 覆盖值**：`TimerUV` 在 PAK 内的默认字段 `ContinueTime = 60.0f` 会被 `ContinueTimeGuid`（`35dee6f7-70bd-47b2-ada3-419b1816f1a0`）绑定的 UVAR `FrameWait` 在武器生成弹体时覆写；该覆写值位于 `WeaponYamatoPL` 创建弹体的代码路径，本轮未反汇编该方法，故精确硬编码帧数为 **`UNKNOWN`**（实录 Clip 1 视觉首弧出现在拔刀后约 `+6f`、重击真空爆响在约 `+24f`）。
2. **JCE 触发的精确真魔人/集中力前置校验函数**：已确认消耗 `TheDTGaugeSubJudgementCutEnd = 3000` 与 `Special00` 指令注册（`3.0f` 双键窗），但 `PlayerVergilPL` 内触发 `YM_JudgeMentCutEnd` 前对「是否强需集中力 Lv2 / SDT 状态下是否仍需满集中力」以及 `Mot=1000` `JumpStart=[0..60]` 是否被状态机阻断的原生条件函数未单独反编译，精确代码分支记为 **`UNKNOWN`**。
3. **`VergilPLParameter` 外层结构体 `inst[27]`（`CycleBorder` 之后）的残留非核心字段**：`pl0800.scn.19 @0x08620` 中全部 12 份内嵌子 `UserData`（蓄力/DT/SDT/集中/超人/幻影剑/跳跃/挑衅）均已 `delta = 0` 完整解出，仅外层本体在步态插值表 `CycleBorder` 处因可变数组布局提前停止，后续非核心字段记为 **`UNKNOWN`**。
4. **PC 原生默认键鼠绑定表**：默认键盘/鼠标按键映射不存于 `pl0800` 战斗资产中，属全局输入配置系统，在本次 `pl0800` 解包中为 **`UNKNOWN`**。
5. **高帧率（`>60fps`）下 CLIP 帧步进的实际窗口缩窄系数**：`ChargeChecker` 与 `Motion` 均使用 `deltaTime`，但本机实测与静态反编译未在 `120fps+` 下做实机内存抓帧，高帧率边界舍入误差为 **`UNKNOWN`**。

---

## 九、对 `dl1-dmc5-yamato` Mod 手感与数值实现的关键纠偏建议

结合本报告一手二进制真值与社区二手资料（参见 [20261204-dmc5-yamato-web-framedata.md](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/research/20261204-dmc5-yamato-web-framedata.md)）及视觉规格书（[20261204-dmc5-jc-jce-live-capture-spec.md](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/research/20261204-dmc5-jc-jce-live-capture-spec.md)），列出 5 项必须落地的关键纠偏：

1. **修正次元斩球体半径与多段数映射**：`shl08_000_judgementcut.rcol.10` 的 3 个碰撞组对应**集中力 Lv0 / Lv1 / Lv2**（半径 `2.0m / 2.5m / 2.6m` × 缩放 `0.75 / 1.0 / 1.3`），并非「连斩第 1/2/3 下」；**普通 JC vs 完美 JJC 的本质伤害差距是 `3 段 (Frame=3, Hit=2, 21f)` vs `9 段 (Frame=2, Hit=1, 45f)` 整整 3.0 倍总伤**！
2. **修正地面/空中 JJC 真实窗口与连斩节拍**：
   - 不要把空中/地面完美连斩错配成统一的 3f/4f 或 27f 周期！原版真实参数为：**蓄力门槛 `500ms`（`30f`）**，地面连斩周期 **`526–610ms`（`31.57–36.57f`）**、空中连斩周期 **`624–708ms`（`37.46–42.46f`）**，收招 `JR` 窗口均为 **`100ms`（`6f`，地面 `Finish[5..10]`、空中 `Finish[10..15]`）**，而地面更难是因为蓄力总预算仅 `36.57f`（再按空窗 `>1.57f` 就会侵蚀 JR 窗口）。
   - **DL1 适配建议**：按毫秒（`ms`）判定避免高帧率缩窗；第一人称可保留原版 `500ms` 蓄力与 `37–42f`（`620–710ms`）连斩节拍，若希望地面连斩不过度劝退，可在 INI 中开放「连斩宽容预蓄补偿」或保持原汁原味 1:1 复刻选项。
3. **连斩上限与起手规则**：严格按 `JudgementCutJR_EnableCount >= 3` 实现——**普通 JC 起手最多 `1 普通 + 3 完美 = 4 连`，完美 JJC 直接起手最多 `3 完美 = 3 连`**，连斩结束后进入 `MAX` 收招（更早可跳/可攻击取消：`Jump@0f / Atk@4f`）。
4. **逐招差异化完美窗 + 双取消点**：平 A 起手（`ComboA_1/2` 仅 `3f` = `50ms`）与终结技/闪避/特殊技（`ComboA_3/ComboC_Fin` `12f`、`Spaceslash` 双窗 `[54-61)` & `[161-168]`、`Rapidslash` 双窗、`Trick_L/R_Landing` `4f`）各不相同，且鞘口蓝白闪光（`JudgeMentCutJRRequestEffect`）在常规招式提前 **1f**、在次元斩连斩收招提前 **5f** 提示玩家视觉反应。
5. **JCE 精确时间轴锁帧**：SDT `1.1x` 下起手 `114.15f`（`1.90s`，`+108.08f` 生成弹体）→ 乱斩暗域 `~92f` → 收刀 `170.00f`（其中 `+98.18f` 归鞘咔嗒触发 `1500` 伤害碎屏终结），双键输入容差 **`3.0f`（`50ms`）**。
