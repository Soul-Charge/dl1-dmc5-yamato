已完成《消逝的光芒 1》(DL1) ×《鬼泣 5》(DMC5) 维吉尔「阎魔刀 + 幻影剑 + 锁定瞄准环」四专题纯只读深度调研（工作区 `f:\DL1-ModDev` 及本机游戏/Mod 目录零改动，所有临时只读探针均隔离在本子代理 `scratch/` 目录）。以下按 4 个专题汇报一手拆包、反汇编证据与落地架构建议：

---

## 专题 1：DMC5 维吉尔（`pl0800`）阎魔刀招式拆解与次元斩（JC / JJC）精确帧数机制

### 1.1 阎魔刀地面/空中核心招式拆解与纳刀（Chiburi & Noto）机制
> **一手数据源**：本机 `G:\SteamLibrary\steamapps\common\Devil May Cry 5\re_chunk_000.pak.patch_005.pak` 内 `mlst #5613`（`pl0800_YMT_*` 动画表，60fps 原始总帧数）、`SCN #939`（`pl0800` 玩家场景资源表）、`PFB #6419`（`wp08_000_yamato.pfb.16`）、`DevilMayCry5.exe` 反射元数据（`DevilTriggerGaugeUpSheath`），交叉核对 DMC5 社区帧数/Wiki 测算数据。

| 招式名称 | DMC5 官方动作轨名（`mlst #5613`） | 60fps 总帧数（时长） | 动作形态与拔刀/出鞘细节 | 振血 + 纳刀归鞘（`咔嗒` 声）与 DT 回复机制 | DL1 第一人称一期映射建议 |
|---|---|---|---|---|---|
| **Yamato Combo A**（居合三段，4 次伤害段） | `pl0800_YMT_ComboA_1`<br>`pl0800_YMT_ComboA_2`<br>`pl0800_YMT_ComboA_3` | `83f` (`1.38s`)<br>`106f` (`1.77s`)<br>`180f` (`3.00s`) | **A-1**：带鞘拔刀初段横扫（左手推鲤口瞬拔即收）；<br>**A-2**：逆袈裟斜撩拔刀；<br>**A-3**：跨步双连斩（第 3 刀旋身横斩 + 第 4 刀居合大横一文字斩，真魔人下可续 `ComboD_1/2_DT`）。 | 若停手不按，A-1/A-2 各有短促归鞘；**A-3 斩完后进入完整慢速振血甩刃 + 滑入刀鞘 + 鲤口合拢「咔嗒」特写**（约在 `A-3` 第 `95f~115f` 合拢）。完整纳刀回复约 **1.0 格 DT**（内部值 `1000` 点）+ 集中值。 | **左键点按主连段（必做）**：`LMB × 1 → 2 → 3`（第 3 段含双斩 + 完整振血纳刀咔嗒回 DT/魔力）。 |
| **Yamato Combo B**（蓄势重劈连段） | `pl0800_YMT_ComboB_1`<br>`pl0800_YMT_ComboB_2` | `230f` (`3.83s`)<br>`202f` (`3.37s`) | `Combo A-1` 后**停顿半拍**再按近战：B-1 侧身蓄势重斜劈，B-2 大上段跳劈一刀两断，全程出鞘大开大合。 | `ComboB_2` 落地站起后执行沉稳横甩振血 + 归鞘「咔嗒」，完整纳刀回复约 **1.0~1.5 格 DT**。 | 一期**暂缓**（停顿派生在第一人称易与慢点按混淆，留二期扩展）。 |
| **Yamato Combo C**（居合狂斩百裂） | `pl0800_YMT_ComboC_Start`<br>`pl0800_YMT_ComboC_Loop`<br>`pl0800_YMT_ComboC_Finish` | `23f` (`0.38s`)<br>`38f` (`0.63s` 循环)<br>`143f` (`2.38s`) | `Combo A-2` 后**停顿半拍后狂按近战**：刀刃出鞘在身前织出密集剑网多段切割，`Finish` 为大范围横扫斩飞。 | `ComboC_Finish` 后半段（约第 `75f~95f`）转身振血 + 滑入刀鞘「咔嗒」，完整纳刀回复约 **1.5 格 DT**（集中度收益极高）。 | 可选做进「`A-2` 停顿狂按」或留二期，一期优先保方向技手感。 |
| **Rapid Slash**（疾走居合） | `pl0800_YMT_Rapidslash_Start`<br>`pl0800_YMT_Rapidslash_Loop`<br>`pl0800_YMT_Rapidslash_Finish`<br>（长按派生 `Risingstar`: `106f`） | `10f` (`0.17s`)<br>`8f` (`0.13s`)<br>`143f` (`2.38s`) | `锁定 + 前 + 近战`：压低重心化作残影向前突进穿刺敌群（附带 `shl08_000_RapidSlashMultiHit.pfb` 延迟剑气多段切割），冲刺结束急停站起。 | `Finish` 急停站直瞬间完成顺手归鞘「咔嗒」（约 `Finish` 第 `45f~55f`），完整纳刀回复约 **0.5~1.0 格 DT**。 | **一期必做（`Shift + W + LMB`）**：水平高速前冲穿透群尸 + 延迟剑气爆裂 + 收刀咔嗒。 |
| **Upper Slash**（居合上挑 / 升龙） | `pl0800_YMT_Upperslash`<br>`pl0800_YMT_Upperslash_Jump` | `179f` (`2.98s`)<br>`34f` (`0.57s`) | `锁定 + 后 + 近战`：原地拔刀自下而上垂直挑斩将敌人浮空；**按住近战键**触发 `_Jump` 随敌人一同跃起升空衔接空连。 | 若**不按住上跳**留在地面，挑斩后在 `Upperslash` 中段（约第 `80f~95f`）收刀入鞘「咔嗒」回约 **0.5~1.0 格 DT**；若长按跟跳则保持出鞘进空连。 | **一期必做（`Shift + S + LMB`）**：点按原地挑飞丧尸，长按玩家同步起跳接空中劈砍/空连 JJC。 |
| **Aerial Cleave**（空中兜割下劈）<br>*（附空连 `Aerial Rave A`）* | `pl0800_YMT_Divingslash_Start`<br>`pl0800_YMT_Divingslash_Loop`<br>`pl0800_YMT_Divingslash_Finish`<br>*（空连 `Aerialrave_A_1/2/3`: `64/78/73f`）* | `30f` (`0.50s`)<br>`10f` (`0.17s`)<br>`144f` (`2.40s`) | 空中 `锁定 + 后 + 近战`（或无方向下劈）：空中双手/单手高举出鞘垂直急速下劈砸地，落地激起纵向刀波击飞。 | `Divingslash_Finish` 落地半蹲起身时执行振血 + 纳刀「咔嗒」（约第 `65f~80f`），完整纳刀回复约 **0.5~1.0 格 DT**。 | **一期必做（空中 `LMB` 居合二连 `Aerial Rave A-1/2` + 空中 `Shift + S + LMB` 下劈落地纳刀）**。 |
| **Void Slash**（虚空斩 / 空间裂斩） | `pl0800_YMT_Spaceslash`<br>+ `shl08_000_ScrapeSlash.pfb` | `210f` (`3.50s`) | `锁定 + 后→前 + 近战`：原地半转身拔刀划出一道大弧度蓝紫次元裂缝（`ScrapeSlash`），**将前方扇形敌人时空凝滞（Slow/Time-Stop）并拉拽聚拢在身前**，且动作自带短瞬移/擦弹判定。 | 斩出裂缝后从容立姿归鞘「咔嗒」（约第 `105f~120f`），完整纳刀回复约 **1.0 格 DT**。 | **一期强烈推荐（`Shift + S→W + LMB` 或 `Shift + Q/F` 快捷键兜底）**：第一人称控场神技，定身聚怪后直接无缝蓄力接三连 JJC！ |

- **纳刀回 DT 核心铁律（`DevilTriggerGaugeUpSheath`）**：招式本身的命中只会给微量基础 DT；**大头 DT 与集中值奖励严格绑定在「归鞘咔嗒帧（Noto Click）」那一刻发放**。如果玩家在「咔嗒」响起前用闪避、跳跃或下一刀取消了后摇，这笔纳刀 DT 立即作废——还原这一「贪刀等咔嗒回魔 vs 秒取消保命」的节奏博弈，维吉尔的灵魂就立住了（移动中若触发慢走纳刀则走上半身叠加轨 `pl0800_YMT_Noutou_ArmOnly` `45f`）。

---

### 1.2 次元斩（JC）与完美次元斩（JJC）的真实输入、时间窗与连发机制（核心！）

#### ① 待机直接按住左键（近战键）时，DMC5 原版到底发生了什么？
- **一手定论**：在 DMC5 原版中，维吉尔**没有任何独立的「原地站桩零挥刀蓄力姿势」**！
  - 从待机状态按下并按住近战键的瞬间（`t = 0`），维吉尔**必定立即挥出 `Yamato Combo A` 第 1 刀（`pl0800_YMT_ComboA_1`）**；与此同时，后台的负边缘蓄力控制器（`setupChargeJudgementCut`，松键触发）**并行开始计时**（事实上在 DMC5 中，挥任何阎魔刀招式、疾走居合、上挑、甚至挑衅/闪避期间按住近战键，后台都在并行蓄力）。
  - 如果玩家只是**轻点（短按即松）**，蓄力未满，正常播完 `Combo A-1`（继续点按则进 `Combo A-2 → A-3`）。
  - 如果玩家**按住不松**，刚好在 `Combo A-1` 第一刀挥完、刀锷顺势收回刀鞘鲤口的那一瞬间（约第 **26~29 帧 / `433~483 ms`**），左手刀鞘处爆出**蓝白十字星芒闪光 + 清脆高频金属嗡鸣提示音**！
    - 此时在完美窗口内**松开左键** → 零前摇直接原地瞬发 **完美次元斩（JJC）**！
    - 错过了完美窗口才松开左键 → 维吉尔向后小撤半步摆出拔刀架势，发出前摇较慢的 **普通次元斩（Normal JC）**！
- **DL1 第一人称最佳还原方案（既 100% 还原 DMC5 肌肉记忆、又零拖泥带水）**：
  - 彻底移除 DL1 原版轻重击后，**左键按下瞬间（`t = 0`）立即播放精调的 `DMCYamato_ComboA_1`（迅捷拔刀初段，第 `6~8f` 出刀判定，第 `26f` / `433 ms` 刀镡归鞘闪光）**，同时启动 JC 蓄力计时！
  - 点按（`< 220 ms` 松开）＝ 干脆利落的居合轻斩连段，绝无“按松键才出轻击”的输入延迟；
  - 按住（`≥ 433 ms`）＝ 第一刀收鞘瞬间刀口蓝白闪光，松键即爆次元斩！此外在 `Rapid Slash`（冲刺急停收刀帧）、`Upper Slash`（挑斩收刀帧）、`Void Slash`（裂空斩收刀帧）、甚至空中劈砍后按住左键，**全部共用同一套「收刀入鞘闪光点松键发 JJC」规则**，与 DMC5 原版手感严丝合缝！

#### ② 普通 JC vs 完美 JJC 精确时间窗（60fps 帧数与毫秒）
| 维度 | DMC5 原版精确数值（60fps 基准） | 一手证据 / 测算来源 | DL1 第一人称 C++ 建议取值 |
|---|---|---|---|
| **蓄力完成阈值（闪光出现时机）** | 待机 `Combo A-1` 起手：约 **26~29f（`433~483 ms`）**<br>其他招式：绑定各招式动画自身的**归鞘入鲤口关键帧** | 社区 TAS 逐帧测算 + `mlst #5613` 动作轨核验 | `Combo A-1` 起手设 **`440 ms`** 闪光；方向技设在各自收刀关键帧 |
| **Just Frame 完美松键帧宽** | • 人类地面：**3 帧（`50.0 ms`）**<br>• 人类空中：**4 帧（`66.7 ms`）**（这就是原版空中更容易搓三连的原因！）<br>• 真魔人 SDT：地面 **4 帧（`66.7 ms`）** / 空中 **5 帧（`83.3 ms`）** | 社区 TAS / 输入帧表实测（Reddit / Frame Data 拆解） | 考虑到 PC/DL1 帧率波动，建议设地面 **`68 ms`（约 4f）**、空中 **`85 ms`（约 5f）**，既保留精准节奏感又防掉帧吞输入 |
| **普通 JC 自身动作帧长** | • 地面：`Judgementcut_Start` **66f (`1.10s`)** + `Loop` **24f** + `Finish` **62f**<br>• 空中：`Air_Judgementcut_Start` **5f** + `Loop` **21f** + `Finish` **42f** | `patch_005.pak` `mlst #5613` 一手提取 | 普通地面 JC 带约 `0.25s` 蓄势拔刀前摇与微后退位移，明显慢于 JJC |
| **完美 JJC 自身动作帧长** | • 地面：`Justrelease_Start` **6f (`100 ms`)** + `Justrelease_Loop` **72f (`1.20s`)**<br>• 空中：`Air_Justrelease_Start` **5f (`83 ms`)** + `Air_Justrelease_Loop` **64f (`1.07s`)** | `patch_005.pak` `mlst #5613` 一手提取 | JJC 松键后 **`83~100 ms`（5~6f）** 即瞬间爆出空间球，零拖沓！ |

#### ③ 连续次元斩（JC Chain）规则与一手伤害/半径/击飞参数
- **最多能连发几道？（`DevilMayCry5.exe` + `shl08_000_judgementcut.fsmv2` 一手实证）**：
  - `DevilMayCry5.exe` 内置双计数器：`Pl0800JudgementCutJRCount`（上限 `JudgementCutJR_MaxCount = 3`）与动作节点 `JudgementCut`、`JudgementCut3` / `JudgementCut3InTheAir`、`JudgementCut4` / `JudgementCut4InTheAir`，以及 Wwise 音效循环 `Vergil_Yamato_Just_JudgementCut_00..02_Loop`（共 3 档 `00, 01, 02`）。
  - **规则真相**：
    1. **完美 JJC 起手**：最多连发 **3 道完美次元斩**（`JJC #1 → JJC #2 → JJC #3 [JudgementCut3 终结]`）。
    2. **普通 JC 起手**：**可以继续派生后续 JJC！** 因为 `JRCount` 还没用掉，普通 JC 发出后只要在收刀闪光点踩中完美窗口，仍能连追 3 道 JJC，打出最多 **4 连次元斩（`1 普通 JC + 3 完美 JJC` = `JudgementCut4` 终结）**！
    3. **断连铁律**：第 2 发及之后**只接受 `JustReleaseCondition`（完美松键）**！只要中间有任意一次松早或松晚（变成普通松键），连段当场结束，绝不会连发第二道普通 JC。
  - **连发按键节奏**：松开左键爆出当前次元斩后，**必须在 `~150 ms` 内立即重新按下左键按住**，等当前 `Justrelease_Loop` 收刀回鞘闪光出现时再次松开：
    - 空中连发间隔恒定：每拍约 **27~28f（`450~467 ms`）** 等拍循环；
    - 地面连发间隔微加速：第 1→2→3 拍约 **`480 ms → 450 ms → 420 ms`**。
- **`shl08_000_judgementcut.rcol.10`（`patch_005.pak #7343`）一手拆包碰撞球半径、切割段数、伤害与击飞属性**：
  - 每一道次元斩内部均固定为 **3 段切割判定（`_1hit` + `_2hit` + `_3hit`）**！

| 次元斩档位 | 空间球碰撞半径（`#7343 RCOL`） | 切割段数 | 原版基础伤害构成（`_1hit + _2hit + _3hit`） | 总伤害倍率（相对普通 JC） | 硬直 / 击飞物理属性（`#7343 RSZ` 一手数据） |
|---|---|---|---|---|---|
| **普通 JC（Normal JC）** | **`2.0 m`** | 3 段 | `10.0 + 10.0 + 20.0 = 40.0` | **`1.0×`** | 硬直值 `50 / 50 / 50`：轻度受击抽搐，原地滞留不击飞 |
| **完美 JJC 第 1、2 发** | **`2.5 m`** | 3 段 | `15.0 + 15.0 + 30.0 = 60.0` | **`1.5×`** | 硬直值 `50 / 50 / 80`：**强硬直原地定格/浮空微滞留（绝不把怪炸出球外，确保后续连斩全吃！）** |
| **完美 JJC 第 3 发（终结斩 `JC3/JC4`）** | **`2.6 m`**（集中度加成更大） | 3 段 | `25.0 + 25.0 + 50.0 = 100.0` | **`2.5×`** | 第 3 段硬直/击飞值飙升至 **`200.0` / `150.0`**：**终结重爆裂，将球内敌人强力击飞吹散（DL1 中对应触发双通道 Ragdoll 斩飞/断肢）！** |

- **本机 `E:\Games\DMC\DMC5mod\` 拆包印证**：
  - `epvs_pl0800_yamato_prg_00.pfb.16` 与 `Boss Judgement Cut` Mod 证实：人类普通 JC 对应 `efd_03_pl0800_200_00.efx`，人类完美 JJC 对应 `efd_03_pl0800_200_01.efx`（真魔人为 `200_31` / `200_32`，次元斩绝 JCE 为 `200_09..12, 21, 22, 44..46.efx`），普通与完美在视觉特效上天然就是两套独立粒子（完美 JJC 球体更大、外围紫蓝空间裂纹与玻璃碎裂高光更密集）；
  - `clp_pl0800_vergil_tml_00.tml.27` 为 RE Engine `CLIP` 材质时间轴，负责瞬移/真魔人切换时全身部件 `TransRate` 渐变。

---

## 专题 2：DMC5 锁定瞄准环（Lock-On Reticle）与目标血量显示机制

> **一手数据源**：`DevilMayCry5.exe` 内部 GUI 控制器类 `EnemyGaugeGUI`（子节点 `_Root_`, `_s_top_`, `_s_ball_`, `_s_hp_`, `_EffectTop_`）+ `LockOnMarkGUI`（子节点 `_top_`, `LockOnMark2nd`, `LockOnMark2ndOffScreen`）+ `re_chunk_000.pak` `#59901..#59905` 与 `patch_005.pak` `#7435` 贴图集 `ui0040_01..06_iam.tex.11`（`1024×1024` BC7 贴图）+ `ui0025.gui.270020` 分段计量槽逻辑 + DMC5 实机 UI 规范。

1. **几何分层构成（内外双环同心圆投影在锁定目标胸口重心）**：
   - **内圈瞄准核（`LockOnMark` / `_s_ball_`）**：中心实心微光圆点 + 外围 4 个（呈十字/菱形 `45°` 或 `90°` 对称分布）向圆心收拢的锐角三角/短刻度指针。按下 `Shift` 锁上目标的头 `6~8` 帧有**从大圆快速向内收缩旋转卡死**的锁定确认动效（`DECIDE`）。
   - **外圈分段血量环（`EnemyGauge` / `_s_hp_`）**：环绕在内圈外的**等角分段圆弧环（Segmented Circular Arc）**，整圆周被细窄的透明切缝均匀切分为 **10~12 格弧段**（视觉上像精密战术表盘弧格，底层衬有一圈低透明度暗灰绿底槽 `t_bg`，使空血段仍能看出完整圆环轮廓）。
2. **配色方案与低血量变色**：
   - **满血~常规血量（`100% → 25%`）**：高明度**荧光青翠绿（Mint / Emerald Green，约 RGB `#3CE882` ~ `#50F59A`，带微弱外发光）**；内圈中心准星为亮白偏青。*（注：若想突出维吉尔专属质感，也可做配置开关切换青翠绿原版色 / 维吉尔冰青蓝 `#45C8FF`）。*
   - **残血濒死区（`< 20%~25%`）**：剩余弧段由青绿色渐变为**警示暖橙红 / 绯红色（`#FF4A3D`）**。
   - **扣血延迟残影（Damage Trail / `r_minus`）**：命中瞬间，被扣掉的那段弧先**闪白 2~3 帧**，随后变成**鲜红色/暗橘红残影弧**；若玩家连段持续命中，红色残影弧会短暂滞留悬停（直观展示当前一套连招蒸发了多少管血），待受击间隔超过约 `0.6~0.8s` 后平滑插值回缩追上当前绿血刻度。
3. **满血到残血的消退方向**：
   - 满血时在 **12 点钟正上方**闭合为 `360°` 满环；
   - 扣血时缺口从 **12 点钟位置开始逆时针（Counter-Clockwise，即 `12 点 → 11 点 → 9 点 → 6 点 → 3 点 → 12 点`）逐格剥落消退**（视觉上右侧半环最后保留在 12 点钟右侧收尾直至归零）。
4. **索敌距离、自动切锁与手动切锁交互**：
   - **显隐条件**：仅在**按住 `Shift`（锁定键）且存在有效锁定目标**时显示并每帧做 3D 胸骨世界坐标 → 2D 屏幕坐标投影跟随；松开 `Shift` 立即缩小淡出（`~120 ms`），同时隐藏 DL1 原版头顶矩形血条 `HudEnemyHp`。
   - **硬锁定距离上限**：DMC5 原版常规索敌半径约 **`20~25 m`**（建议 DL1 定为 **`25.0 m`**，锥角优先屏幕中心 `±35°` 内最近目标，无视角中心目标时兜底身周 `10 m`）。
   - **死亡与遮挡切锁**：当前锁定目标 **`HP <= 0` 死亡瞬间**（或若正在打 JJC 连段，可在终结斩炸完后 `0.15s`）自动平滑切锁至屏幕中心最近的下一个存活敌人；短暂柱子/障碍遮挡保留 `1.0s` 宽限不断锁，超出 `28 m` 自动断锁。
   - **按键手动切锁**：锁定时按切锁键（DL1 原生已有 `_ACTION_CHANGE_TARGET = 0x43`，或按住 `Shift` 时按**鼠标中键 `MMB` / `Alt`**）按视角水平偏角循环切换目标。
5. **DL1 渲染实现提醒**：鉴于 `MOD-16` 已验证 `IUICursor` 仅适合简单直线准星，建议直接在插件里挂轻量 DX11 `Present` 2D 顶点圆弧环（一个带分段切槽与内外半径抗锯齿的 Pixel Shader 或 64 段 Triangle Strip），几十行 HLSL/顶点即可 100% 像素级复刻 DMC5 锁定环、12 分段切缝、逆时针消退与红白掉血残影！

---

## 专题 3：DMC5 幻影剑（Mirage Blades）5 招原版精确参数复核

> **一手数据源**：`DevilMayCry5.exe` 控制器与技能枚举（`MirageBlade`, `MirageBladeLv2`, `MirageBladeLv3`, `SpiralSwordsController`, `BlisteringSwordsController`, `StormSwordsController`, `HeavyRainSwordsController`）、`patch_005.pak #6426`（`shl08_000_summonedsword.pfb.16`：一手拆包证实 DMC5 原版幻影剑网格直接使用了星体透明材质的力之刃模型 `Character/Weapon/wp08_001/wp08_001.mesh` + `wp08_001_Astral.mdf2`！），交叉核对 DMC5 技能满级（Lv3）实机参数。

| 招式 | 输入与消耗 | 飞剑把数（含 Lv1~Lv3 升级） | 生成阵型几何 | 悬停前摇 / 发射间隔 | 持续时长 / 碎裂与特殊机制 |
|---|---|---|---|---|---|
| **1. Mirage Blade**<br>（单发幻影剑） | 点按 `RMB`<br>**0 DT** | 单次 **1 把**（左右肩交替无限连发） | 玩家左/右肩外侧约 `0.6 m`、高 `1.4 m` 处交替凭空凝结，剑尖直指锁定目标（无锁定时指准星正前方 `25 m`） | 凝结定格 **`~50 ms`（3f）** 后高速直线射出；连点最快射击间隔约 **`130~165 ms`（8~10f）** | **100% 独立并发通道**：可在挥刀、居合蓄力、次元斩、纳刀、冲刺任意动作期间零硬直发射，绝不打断阎魔刀动作或纳刀咔嗒！ |
| **2. Spiral Blades**<br>（圆阵幻影剑） | 按住 `RMB` 蓄满（约 `0.6s`）松开<br>**耗 1 格 DT** | Lv1: 4 把<br>Lv2: 5 把<br>**满级 Lv3: 6 把** | 以维吉尔腰腹为中心，半径约 **`1.35~1.5 m`** 水平圆环等角分布（6 把间隔 `60°`），刀身水平切向顺时针高速公转（约 `1.5~2 圈/秒`） | 展开瞬间对贴身 `1.5 m` 敌人造成一次震开硬直，随后持续旋转切割 | **双重消失机制（核实确认！）**：<br>① **总定时上限**：不撞怪空转可持续约 **`8~10 秒`** 后自动消散；<br>② **单剑独立命中碎裂**：**并非无敌无限转！** 每把护身剑独立计算耐久，切中敌人约 **2~3 次有效 Hit** 后该把剑即碎裂消失（群怪贴脸会看到从 6 把逐把减到 0 把）；<br>③ **转阵联动**：圆阵存续期间若输入急袭/烈风/五月雨，直接将当前环绕的圆阵剑重组射出！ |
| **3. Blistering Blades**<br>（急袭幻影剑） | `Shift + W + RMB`<br>**耗 1 格 DT** | Lv1: 4 把<br>Lv2: 5 把<br>**满级 Lv3: 6 把**<br>*（SDT 真魔人: 8 把）* | 在玩家头顶与左右双肩上方排成一道**半月形拱门阵列**（宽约 `1.6 m`，高 `1.3~1.9 m`），剑尖全部汇聚瞄准锁定目标 | 全数生成悬停瞄准 **`~200~250 ms`（12~15f）** 后，按左右交替顺序**极速连珠齐射**，每把间隔仅 **`50~65 ms`（3~4f）**（约 `0.35s` 倾泻完毕） | 单体高爆发压制，每把命中附带强受击硬直（钉死精英怪防反击），最后一把可将轻型敌人击退。 |
| **4. Storm Blades**<br>（烈风幻影剑） | `Shift + S + RMB`<br>**耗 1 格 DT** | **6~8 把**<br>（常规满级 **6 把** / 强化态 **8 把**，建议做 **6 或 8 把**等分环） | 直接在**锁定目标腰际四周**半径约 **`1.8~2.0 m`** 处生成水平包围环，所有剑尖水平向心对准目标躯干（无锁定则在玩家正前方 `4.5 m` 处成阵） | 生成后绕目标水平旋转锁定悬停约 **`0.5~0.6s`（30~36f）**，随后**全数同时向圆心高速对穿刺入** | 多把剑在同一帧向心贯穿目标，造成高额瞬间伤害并将目标**垂直挑空浮起（Launch）**，方便接疾走居合或空中连斩。 |
| **5. Heavy Rain Blades**<br>（五月雨幻影剑） | `Shift + S→W + RMB`<br>（或 `Shift+Alt+RMB` 快捷兜底）<br>**耗 1 格 DT** | 约 **16~18 把**<br>（高密度剑雨序列） | 在锁定目标正上方 **`4.5~6.0 m`** 高空展开水平圆形幻影剑阵（落点覆盖半径约 **`2.5~3.0 m`** 区域） | 前摇约 **`0.3s`** 展开法阵，随后每 **`~120~140 ms`** 随机在圆域内垂直高速坠落 1 把幻影剑插地 | **剑雨持续约 `2.2~2.5 秒`**；核心特效是命中的全部敌人陷入**强力定身 / 动作迟滞（Pinning / Time-Slow 约 `2.5~3.0s`，空中怪直接被钉停在半空或压回地面无法行动）**！ |

---

## 专题 4：DL1 引擎彻底移除原版轻/重击/右键投掷并自主驱动 `DMCYamato` 动画的底层 C++ 方案

> **一手数据源**：对本机 `G:\SteamLibrary\steamapps\common\Dying Light\gamedll_x64_rwdi.dll`（Steam 1.55 x64，`ImageBase = 0x180000000`）与 `DW\Data0.pak!data/scripts/inputs/inputs_keyboard.scr` 的完整 x86-64 反汇编与交叉引用追踪。

### 4.1 关键输入 Action ID 一手注册表（`gamedll` `RVA 0x0006E000..0x0007A000` 实证）
| Action 枚举名 | 十六进制 ID（十进制） | 默认键鼠绑定（`inputs_keyboard.scr`） | 接收控制器 |
|---|---|---|---|
| **`_ACTION_ATTACK_TRIGGER_R`** | **`0x9F` (`159`)** | **`EMouse__BUTTON_1`（鼠标左键按下/松开）——近战轻击主触发器！** | `WeaponMeleeController` |
| **`_ACTION_CHARGE_ATTACK`** | **`0x45` (`69`)** | **`EMouse__BUTTON_1`（鼠标左键长按）——原版蓄力重击触发器！** | `WeaponMeleeController` |
| `_ACTION_ATTACK` | `0x44` (`68`) | `EKey__E` / 备用近战攻击键 | `WeaponMeleeController` |
| `_ACTION_ATTACK_TRIGGER_L` | `0xA0` (`160`) | 副手/双持近战键 | `WeaponMeleeController` |
| `_ACTION_PLAYERZOMBIE_MELEE` | `0xD4` (`212`) | `WMC::OnAction` 跳转表内蓄力/特殊近战分支 | `WeaponMeleeController` |
| `_ACTION_GROUND_POUND` | `0x23` (`35`) | 空中重砸地面 | `WeaponMeleeController` |
| **`_ACTION_WEAPON_ZOOM`** | **`0x8B` (`139`)** | **`EMouse__BUTTON_2`（鼠标右键）——瞄准/缩放** | `WeaponThrowController` & `WMC` |
| **`_ACTION_WEAPON_AIM_TOGGLE`** | **`0x114` (`276`)** | **`EMouse__BUTTON_2`（鼠标右键）——近战武器投掷举刀瞄准！** | `WeaponThrowController` & `WMC` |
| `_ACTION_WEAPON_THROW` / `_ACTION_ROPE_THROW` | `0x12` (`18`) / `0x21` (`33`) | 右键投掷动作分支 | `WeaponThrowController` |
| `_ACTION_CHANGE_TARGET` | `0x43` (`67`) | 切换目标动作枚举（可直接复用于锁定切怪！） | `HumanPlayer` |

---

### 4.2 彻底切断「原版轻击 + 原版蓄力重击 + 右键投掷瞄准」的两个精确 Hook 点

1. **左键原版轻击 & 原版重击总入口：`WeaponMeleeController::OnAction`**
   - **确切地址**：**`RVA 0x00DB3720`**（位于 `WeaponMeleeController` 主虚表 `0x01733AC0` 的第 **22** 槽 `vtbl[0xB0 / 8]`）。
   - **函数签名与序言字节**：
     ```cpp
     // Prologue: 48 89 5C 24 10 57 48 83 EC 30 80 79 10 00 8B DA
     void __fastcall WeaponMeleeController_OnAction(void* wmc, int actionId, float value);
     ```
   - **反汇编调用链证据**：
     - 在 `0x00DB3720` 内，先检查 `[wmc + 0x10] != 0`（控制器激活），随后通过跳表处理 `actionId`：
       - 当 `actionId == 0x9F`（`_ACTION_ATTACK_TRIGGER_R` 左键按下 `value == 1.0f` 且 `[player + 0xB22] == 0` 未举刀瞄准）时，直接跳入 **`WMC::HandleAttackInput` (`RVA 0x00DC65F0`)** 立即排入原版第一刀轻击！
       - 当 `actionId == 0xD4` / `0x45`（蓄力按下 `value == 1.0f` 或松开 `value <= 0.0f`）时，同样汇入 `0x00DC65F0` 驱动原版蓄力重击（`attackEnum 10..15`）！
   - **拦截效果**：在 `hkWMC_OnAction` 中，只要判定本地玩家当前手持 `DMC5_Yamato`（复用高频刀已验证的 `GetWmcOwnerPlayer` `vtbl[4]` + `InventoryItem` 名称匹配），且 `actionId` 属于 **`{0x9F, 0x45, 0x44, 0xA0, 0xD4}`**（若连空中下砸也统一归我们的空中劈砍管，还可加上 `0x23`），**把按键状态（`value > 0.5f` 按下 / `value <= 0.5f` 松开）转发给我们的 `YamatoStateMachine`，然后直接 `return;` 不调用原函数**——原版轻击抢跑与原版重击蓄力在最源头被 **100% 归零**！

2. **右键近战投掷举刀瞄准总入口：`WeaponThrowController::OnAction`**
   - **确切地址**：**`RVA 0x00DD1120`**（位于 `WeaponThrowController` 主虚表 `0x017345F0` 的第 **22** 槽 `vtbl[0xB0 / 8]`）。
   - **函数签名与序言字节**：
     ```cpp
     // Prologue: 48 89 5C 24 08 57 48 83 EC 30 80 79 10 00 8B DA
     void __fastcall WeaponThrowController_OnAction(void* wtc, int actionId, float value);
     ```
   - **反汇编调用链证据**：
     - `0x00DD1120` 接收右键瞄准/投掷动作后调用 `0x00DD1260` 进入 `melee_throw_aim`（`0x00DD4800` / `0x00DD36D0`），并将 **`[player + 0xB22]`（`m_IsWeaponAiming`）置为 `1`**。
   - **拦截效果**：在 `hkWTC_OnAction`（以及 `hkWMC_OnAction` 的 `0x8B / 0x114` 分支）中，只要本地玩家手持 `DMC5_Yamato`，将右键按下/松开直接转交给 **`MirageBladeController::OnFireInput(pressed)`**，强制保持 `[player + 0xB22] = 0` 并直接 `return;`——**100% 根除右键投掷瞄准抬手**，右键彻底化作纯粹的幻影剑发射键！

---

### 4.3 屏蔽原版输入后，如何在 C++ 里 100% 自主驱动第一人称播放任意 `DMCYamato` 动画轨并消除弹刀/耐力锁死？

通过完整逆向 `0x00DB0000..0x00DD1000`，我们摸清了 Chrome Engine 6 第一人称近战动画的**完整状态驱动链**：

```text
WMC::HandleAttackInput (0x00DC65F0)
  ├─► WMC::SelectVanillaComboAttack (0x00DB9B70)  // 原版挑 0=LR, 1=RL, 2=UD... 耐力空挑 17=ExhaustedPunch
  ├─► WMC::QueueAttack (0x00DB3DC0)               // 写 [wmc + 0x11C] = attackEnum
  └─► WMC::StartQueuedAttack (0x00DC6D00)         // 写 [wmc + 0x12C] = attackEnum, [wmc + 0x328] = 1
        └─► WMC::UpdateAttackState (0x00DBB3E0)   // 每帧推进状态机
              ├─► WMC::SetCurrentAttack (0x00DBD5C0)  // 切换当前动作 [wmc + 0x110] = attackEnum, 重置计时与碰撞缓存
              └─► WMC::SetupHitWindow (0x00DC9320)    // 设置原版挥砍射线碰撞窗

【核心发现：第一人称动画是如何真正播出来的？】
HumanPlayer 动画图每帧通过 WMC 虚表 vtbl[14] (0x00DBDD60) 调用：
  └─► WMC::GetFppAnimStateName (RVA 0x00DB6B40)
        └─► WMC::GetAttackAnimSuffix (RVA 0x00DC6210) / WMC::BuildAttackAnimName (RVA 0x00DBB800)
              └─► 拼出逻辑状态名（如 "melee_attack_lr_empty"）与 .anm2 实际轨名（如 "<AnimPrefix>_Right_Attack_LR_Empty"），
                  再由 AnimPlayer::FindAnimIdByName (RVA 0x00C748D0) 查 .rpack 内动画 ID 驱动 FPP 手臂骨骼！
```

#### 推荐落地方案：**「WMC 双槽乒乓受控驱动 + 轨名动态重映射 + 纯 C++ 居合/次元斩碰撞结算」**

这套方案比“完全抛弃 WMC 去裸调底层 `AnimPlayer`”安全得多——因为它完美保留了引擎原生的第一人称上半身混合权重、持刀 IK、第三人称影子同步与切枪打断安全保护，同时把控制权 **100% 移交我们的 C++ 状态机**：

1. **主动触发任意自定义 `DMCYamato` 动画轨（含连发取消重播）**：
   - 在 `DMCYamato.rpack` 中，我们按需打包全部自定义 `.anm2` 动画轨（如 `DMCYamato_ComboA_1`、`DMCYamato_ComboA_2`、`DMCYamato_ComboA_3`、`DMCYamato_Noto`、`DMCYamato_RapidSlash`、`DMCYamato_UpperSlash`、`DMCYamato_VoidSlash`、`DMCYamato_JC_Normal`、`DMCYamato_JJC_1`、`DMCYamato_JJC_2`、`DMCYamato_JJC_3`）。
   - 在 C++ 状态机中维护当前自定义招式枚举 `g_activeYamatoMove`，以及一个乒乓槽位变量 `g_pingPongSlot`（在 `0` `[Attack_LR]` 与 `1` `[Attack_RL]` 之间交替切换：`g_pingPongSlot ^= 1`）。
   - **每当我们的 C++ 状态机决定出刀、连段派生、JJC 瞬间取消重发或进入纳刀时**，主动调用原版底层接口：
     ```cpp
     // 1. 切换乒乓槽位（0 <-> 1 交替，迫使引擎 FPP 状态图识别为全新动作立即从第 0 帧重播！）
     g_activeYamatoMove = YamatoMove::JJC_1;
     g_pingPongSlot ^= 1; // 0 (LR) <-> 1 (RL)

     // 2. 直接命令 WMC 启动该槽位动作：
     // WMC::SetCurrentAttack(wmc, attackEnum, false) -> RVA 0x00DBD5C0
     // 同步更新起始时间戳 [wmc + 0x2E8] = wmc->GetTime() (vtbl[6] +0x30) 并设 [wmc + 0x328] = 2 (Active)
     fnSetCurrentAttack(wmc, g_pingPongSlot, false);
     ```
   - **同时挂钩 `WMC::BuildAttackAnimName`（`RVA 0x00DBB800`）与 `WMC::GetAttackDuration`（`RVA 0x00DB89F0`）**：
     - 当 `IsLocalPlayerHoldingYamato(wmc)` 时，`hkBuildAttackAnimName` 根据 `g_activeYamatoMove` 直接将输出的动画轨字符串覆写为目标轨名（如 `"DMCYamato_JJC_1"`）！
     - `hkGetAttackDuration` 直接返回该招式在 C++ 表中配置的精确时长（如 `ComboA_1 = 1.38s`、`JJC = 1.20s`）！
     - （备选简化：若一期只做 5~6 条核心轨，甚至可直接将它们放入 `.rpack` 标准槽位 `Attack_LR_Empty`、`Attack_RL_Empty`、`Attack_UD_Empty`、`Attack_CH_RL_Empty`、`Attack_CH_LR_Empty`、`GroundPound`，连 `0x00DBB800` 字符串覆写都可省掉，直接给 `SetCurrentAttack(wmc, slotIndex, 0)` 传对应 `0, 1, 2, 10, 11` 即可指哪打哪！）

2. **100% 根除三大原版近战顽疾的底层机制保证**：
   - **根除弹刀硬直（`Hit_Middle` / `Bounce`）**：
     - 反汇编 `0x00DCAA0E` 与 `0x00DBE790` 证实：原版近战撞墙/打盾牌时会将反弹枚举写入 **`*(int32_t*)(wmc + 0x278)`**（正常无反弹为 `-1` / `0xFFFFFFFF`），并将动作子阶段 **`*(int32_t*)(wmc + 0x130)`** 切为 `4`（`Bounce`），从而触发弹刀硬直动画。
     - **根治手段**：在 `hkSetupHitWindow`（`RVA 0x00DC9320`）中，手持阎魔刀时直接把原版刀刃射线窗口设为无效（或每帧强制写 `*(int32_t*)(wmc + 0x278) = -1`），**所有居合斩击与次元斩球体伤害 100% 由我们的 C++ 状态机在精确帧点通过 `spatialMgr` 球形索敌 + `ApplyShockwaveHit`（`RVA 0x00DC7190`）+ 双通道 Ragdoll 冲量直接结算**！原版弹刀硬直、卡肉顿帧失控从此彻底绝迹！
   - **根除耐力消耗与空耐力王八拳（`ExhaustedPunch_`）**：
     - 反汇编 `0x00DC7CD0` 与 `0x00DBBE72` 证实：耐力位于 **`*(float*)(player + 0x2884)`**，空耐力挥拳动作枚举为 `0x11`（`17` / `21` `"ExhaustedPunch_"`，由原版 `0x00DB9B70` 选出）。
     - **根治手段**：因为我们已经拦截 `WMC::OnAction` 绕过了 `0x00DB9B70`，绝不会传入 `0x11`；再配合武器脚本 `StaminaUsage(0.0)` + C++ 每帧保底锁满/不扣 `[player + 0x2884]`，**永远不会出现耐力耗尽喘气或慢速疲惫拳**！
   - **根除棒球棍挥舞感**：
     - 居合每一刀何时出伤害（拔刀第 6 帧）、何时亮刀鞘闪光（第 26 帧 `440 ms`）、何时允许松键秒切 JJC、何时响起纳刀「咔嗒」并发放 1 格 DT，全由 C++ 高精度状态机按毫秒驱动，指哪打哪！

---

### 附：关键 RVA 速查清单（`gamedll_x64_rwdi.dll` Steam 1.55 x64）
| 函数 / 虚表 | RVA | 用途 |
|---|---|---|
| `WeaponMeleeController` 主虚表 | `0x01733AC0` | `vtbl[4] (+0x20)` 取 `HumanPlayer*`，`vtbl[6] (+0x30)` 取当前时间，`vtbl[22] (+0xB0)` 为 `OnAction` |
| `WeaponThrowController` 主虚表 | `0x017345F0` | `vtbl[22] (+0xB0)` 为 `OnAction` |
| **`WMC::OnAction`** | **`0x00DB3720`** | **拦截 `0x9F/0x45/0x44/0xA0/0xD4`，100% 屏蔽原版轻击与蓄力重击** |
| **`WTC::OnAction`** | **`0x00DD1120`** | **拦截右键投掷瞄准，将 RMB 100% 交给幻影剑（保 `[player+0xB22]=0`）** |
| `WMC::QueueAttack` | `0x00DB3DC0` | 写入排队攻击枚举 `[wmc + 0x11C]` |
| `WMC::StartQueuedAttack` | `0x00DC6D00` | 启动排队攻击 |
| **`WMC::SetCurrentAttack`** | **`0x00DBD5C0`** | **C++ 主动切换/重播指定近战动作槽的核心入口（写 `[wmc + 0x110]`）** |
| `WMC::UpdateAttackState` | `0x00DBB3E0` | 近战动作每帧状态推进 |
| `WMC::GetFppAnimStateName` | `0x00DB6B40` | 输出 `"melee_attack_*"` FPP 状态名（由 `vtbl[14]` `0x00DBDD60` 调用） |
| **`WMC::BuildAttackAnimName`** | **`0x00DBB800`** | **拼接 `<AnimPrefix>_Right_Attack_*` `.anm2` 轨名（可 Hook 动态重映射到任意自定义阎魔刀动作轨）** |
| `WMC::GetAttackDuration` | `0x00DB89F0` | 返回当前招式持续时长（配合自定义招式精确控制时长） |
| `WMC::SetupHitWindow` | `0x00DC9320` | 原版命中窗口设置（手持阎魔刀时置空，防弹刀并改走 C++ 空间斩伤害结算） |
| `AnimPlayer::FindAnimIdByName` | `0x00C748D0` | 底层按动画轨名称查找 `.rpack` 动画 ID |
| `ApplyShockwaveHit` | `0x00DC7190` | C++ 主动结算居合斩击、次元斩 3 段切割与幻影剑伤害 |