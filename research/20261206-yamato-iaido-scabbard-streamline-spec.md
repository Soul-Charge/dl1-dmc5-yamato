# DL1 × DMC5 阎魔刀左键精简、左下角居合动作重塑与原生 1P PBR 刀鞘渲染设计定稿

> **文档状态**：**已定稿（Design Locked · 待开工）**  
> **定稿日期**：2026-12-06  
> **所属仓库**：`f:\DL1-ModDev\mods\dl1-dmc5-yamato`（衔接 `v0.2.2` 成长/UI 里程碑之后独立建分支实施）  
> **参考依据**：`tools/native/{yamato_combat.cpp,yamato_renderer.cpp,yamato_shrine.cpp,yamato_upgrade_ui.cpp,config.h,config.cpp}`、`tools/scripts/build_yamato_anims.py`、`tools/msh/{build_yamato_msh.py,build_shrine_assets.py}`、`tools/dmc5_extract/extract_vfx_assets.py`、`engine_x64_rwdi.dll` 导出表（`dumpbin /EXPORTS`）、`build/anims/m_fpp_dmc5_yamato_*.anm2` 二进制实测、`E:\Games\DLmodFiles\mods\DMC5_Yamato\dmc5_yamato.log` 与 Round 12 实机逐帧图。

---

## 一、核心设计铁律（用户已确认锁定）

1. **待机姿态与三点对齐（左下角居合）**
   - 阎魔刀待机状态改为**刀完全收纳在刀鞘内**，位于**画面左下角**，呈现**右手握着刀柄**的居合待机姿态（左臂收出视野或自然轻扶鞘身，不挡中下视野）。
   - **刀、刀鞘与 1P 刀镡闪光（`SheathFlash` / `Noto`）三者严格对齐到左下角真实刀镡（`dtrailend1`）**，彻底移除原写死在画面右下 `NDC (+0.360, -0.480)` 的悬空回退锚点。
2. **左键招式极致精简（仅保留居合拔刀、疾走居合、次元斩）**
   - **彻底移除**：`ComboA_2`、`ComboA_3`（及 `comboStep` 多段递进与 `hit2Pending` 双斩；注：代码本无独立 `ComboC` 分支）、`UpperSlash`（上挑与追跳）、`VoidSlash`（空间斩，但保留 `Shift + S→W` 检测供右键五月雨幻影剑使用）、`AerialRave_1/2`、`AerialCleave`。
   - **保留并统一动作的三类左键招式**：
     1. **居合瞬间拔刀（`IaiSlash`）**：非次元斩左键点按触发一次干净利落的瞬间拔刀一闪并迅速归鞘；伤害倍率 `1.0x`（与 `v0.2.2` `kBodyDmg` 1:1 对齐）；沿用原 `ComboA_1` 的完美次元斩黄金窗（`sheathFlashMs=516.7ms`、`JR [533.3, 583.3)ms`、`JC [583.3, 1383.3]ms`）与收刀 Noto 回魔。
     2. **疾走居合（`RapidSlash`）**：地面 `Shift + W + LMB` 保留，执行向前冲刺位移（保留遇墙即停射线保护与延迟剑气），但 **1P 动画与普通居合拔刀完全统一**（一次干净利落的冲刺 + 拔刀一闪）。
     3. **次元斩 / 完美次元斩（`JC` / `JJC` 1 普 + 3 完）**：保留 500ms 独立蓄力硬门槛、4 连黄金窗、`Filter=64` 截断、8 层 DX11 GrabPass 球体视觉与 Noto 回魔；**1P 动作改为「刀出刀鞘一点后瞬间收回」**（寸拔即收，全程不离屏）。
3. **移除全部空中招式与附带悬浮/上升冲量**
   - 移除 `AerialRave_1/2`、`AerialCleave` 以及**所有空中垂直物理冲量**（包括原 `AerialRave` 的 `{0, +2.8, 0}` 上升、`AerialCleave` 的 `{0, -14.5, 0}` 下砸、`FireJudgementCut` 的 `{0, +2.2, 0}` 抬升、`TickCombatFrame` 空中 JC 防下落悬停升力、起跳 ≤70ms 静默预蓄缓降升力）。
   - **空中按左键行为**：直接复用同一套普通「居合瞬间拔刀（`IaiSlash`）」与「无悬浮次元斩（`JC`/`JJC`）」，玩家严格遵循原版重力自然下落，不产生任何悬浮或上升。
4. **废弃 DX11 投影刀鞘，改为 DL1 引擎原生 1P PBR 刀鞘渲染**
   - 彻底根除现行 DX11 刀鞘“像贴在屏幕上的投影”、“黑夜/室内永远打硬编码晴天白光”、“缺法线与手部遮挡”以及“地图加载画面依然残留显示”的顽疾。
   - 同步把 DX11 `Hook_Present` 中所有残留的 3D/2D 战斗渲染 Pass（幻影剑、次元斩球、闪光、锁定环）统一接入 5 重实时门禁（`gameplayOk` + `holdingYamato`）。
5. **零视角垂直抖动红线**
   - 绝不调用 `IModelObject::PointLocalToWorld`，绝不写入玩家/武器骨骼脏标志（`dirtyFlags`）；所有新 `.anm2` 必须严格零相机骨（不含 `0x9AAB60F0` / `0x5A736F73` 且锁定 `eyecamera/spine*`）。

---

## 二、现状根因调研实证

### 2.1 1P 刀、刀鞘与闪光错位实测
- **现状待机**：`m_fpp_dmc5_yamato_idle.anm2` 克隆自双手棒球棍待机 `m_fpp_baseball_stand`（`n_dyn=0`，3360B），硬改 8 根双臂骨旋转后将双手压至画面中下方（左手约 `x=50%, y=82%`、右手约 `x=66%, y=95%`）。
- **闪光错位根因**：实机日志（`dmc5_yamato.log` L2220–2737）实测真实 `dtrailend1` 投影常掉至 `ndcY ≈ -0.93` 甚至 `< -0.95`，越出 `TryGetYamatoHiltWorldPos()` 的 `inSteadyBand`（`[-0.38..0.88] × [-0.95..-0.10]`），导致几乎每次都触发第 1031 行兜底点 `ComputeCameraTsubaAnchor(..., 0.36f, -0.48f, 0.42f)`（画面右下方 1080p 约 `(1306, 799)`），在 `r12_sheet_02.png`（F0057–F0059）与 `r12_sheet_05.png`（F0148–F0149）中肉眼可见星芒悬空在右手右上方空气中。
- **次元斩空屏根因**：`FireJudgementCut()` 仍触发 `WMC` slot `10/11` 播放 `m_fpp_dmc5_yamato_dwattacks` 完整挥砍，导致双手与刀甩出画面形成 ~18 帧空屏（`r12_sheet_05.png` F0121–F0139）。

### 2.2 现行刀鞘“投影感”与地图加载残留根因
1. **投影感（4 项硬伤）**：
   - `DrawYamatoScabbard3D`（`yamato_renderer.cpp` L4148–4201）在 DX11 `Present` 阶段（引擎光照、阴影、雾效、Tonemapping、FXAA/抗锯齿全部结束之后）才把 `scabbard_gpu.bin` 硬绘到 BackBuffer；
   - `yamato_renderer.cpp` L4176 硬编码了晴天正午太阳光 `sun = Norm3({-0.35, 0.85, 0.40})`，且 `scabbard_gpu.bin` 仅打包了反照率贴图（无 `NRMR` 法线、无 PBR 金属/粗糙度通道），黑夜、室内、手电筒与阴影下完全失真；
   - 以世界相机 `ViewProj` 绘制，与 DL1 1P 手臂/刀身的近平面深度范围不匹配，缺少真实像素级手部穿插遮挡；
   - `TryComputeScabbardTransform` 将刀鞘绑死在右手 `wpnModel` 的 `body` 骨骼上，出刀时只能靠 `scabOpenT` 前滑 `0.42m` 并淡出消失。
2. **地图加载画面残留（门禁缺口）**：
   - `CopyRenderSnapshot()`（`yamato_combat.cpp` L5366–5437）已计算完备的 5 重实时门禁（`isGameMenuOpen`、`upgradeUiOpen`、`hasValidLocalPlayer`、`hasValidWorldCamera` 含 `tickStale > 400ms` 加载检测、`inCutsceneOrFreeze` 含 `fadeActive || movieActive || playerCutscene`、`holdingYamato`）；
   - 但 `yamato_renderer.cpp` L4452 的 `hasScabbard`（及 L4453–4459 其余 3D/2D 战斗 Pass）**未接入 `gameplayOk` 与 `snap.holdingYamato`**，仍读过期快照字段 `snap.hasCamera`。切图加载期间主线程停止刷新，`g_latestSnap.scabbard.visible` 残留上一帧的 `true`，`Present` 遂将其直接绘于地图加载界面上。

### 2.3 引擎原生接口与 ANM2 二进制实测数据
- **ANM2 骨架实测**（`build/anims/m_fpp_dmc5_yamato_idle.anm2`，`len=3360, nf=11, nb=80, n_dyn=0`）：
  - 关键骨骼索引已核验：`[7] l_handholder`、`[8] r_handholder`、`[10] pelvis`、`[13/18/21/24] spine..spine3`、`[26] eyecamera`、`[27/28] l/r_clavicle`、`[30/31] l/r_upperarm`、`[34/36] l/r_forearm`、`[39/41] l/r_hand`。
  - 纯静态 3360B 格式（`n_dyn=0`）直接存 80 根骨的 `<9f` 变换，零相机骨、零抖动，且由引擎 `animscript` 原生四元数 `blend` 驱动过渡。
- **`engine_x64_rwdi.dll` 导出表实测**（`dumpbin /EXPORTS` 验证）：
  - `?AttachChildToMeshElement@IModelObject@@QEAAXPEAVIControlObject@@H_N@Z`（挂载子 `ModelObject` 到指定父骨骼元素，如 `fppModel` 的 `l_handholder`）
  - `?DetachFromParent@IControlObject@@QEAAX_N@Z` / `?DetachChild@IControlObject@@QEAAXPEAV1@_N@Z`
  - `?GetFlags@IControlObject@@QEBA?AW4TYPE@COFlags@@XZ` / `?SetFlag@IControlObject@@QEAAXW4TYPE@COFlags@@@Z`（1:1 复刻 `wpnModel` 的 1P FPP 渲染与防穿墙标志位）
  - `?GetLocalScale@IControlObject@@QEBA?AVvec3@@XZ` / `?SetLocalScale@IControlObject@@QEAAXAEBVvec3@@@Z`
  - `?EnableRendering@IModelObject@@QEAAX_N@Z` / `?EnableRenderingShadows@IModelObject@@QEAAX_N@Z`
  - `?HideElement@IModelObject@@QEAA_NH@Z` / `?UnhideElement@IModelObject@@QEAA_NH@Z` / `?SetElementLocalPos@IModelObject@@QEAAXHAEBVvec3@@@Z` / `?SetElementLocalMatrix@IModelObject@@QEAAXHAEBVmtx34@@@Z`
- **`dmc5_yamato_hq.msh` 子网格实测**：除 `body`（11,529v）外，还自带 9 个可独立显隐与平移的闲置子网格槽位（`acid`、`critical`、`critical_damage`、`damage`、`duralibity`、`electric`、`fire`、`freeze`、`poison`），可作原生备选方案兜底。

---

## 三、技术实施方案

### 3.1 刀鞘渲染：DL1 引擎原生 1P PBR 模型（主方案 + 兜底）

#### 主方案（首选）：独立原生 `ModelObject` 刀鞘挂载至 1P `fppModel` 左手骨 `l_handholder`
1. **资产导出（`dmc5_yamato_scabbard.msh`）**：
   - 在 [build_yamato_msh.py](file:///f:/DL1-ModDev/mods/dl1-dmc5-yamato/tools/msh/build_yamato_msh.py)（或独立构建函数）基于 `wp08_000_yamato_scabbard.npz` 与 `wn_short_sword_c` 载体，按与 `dmc5_yamato_hq.msh` **完全一致的局部坐标系与缩放**导出原生 DL1 模型 `dmc5_yamato_scabbard.msh`（复用 `dmc5_yamato{,_hl,_blood,_blood_hl}.mat` 原生 PBR 材质，自带法线贴图 `nrm` 与光泽/金属 `shn`，经 `build_ymtp_bundle.py` 打包进 `common_meshes_PC.rpack.ymtp` / `weapons_PC` 补丁）。
   - 径向微扩（如 `1.06x–1.10x`）确保收鞘时完全包裹刀身零 Z-fighting，同时刀鞘口与刀镡严格咬合。
2. **运行时挂载与生命周期（主线程）**：
   - 参考 [yamato_shrine.cpp](file:///f:/DL1-ModDev/mods/dl1-dmc5-yamato/tools/native/yamato_shrine.cpp#L272-L315) 的非序列化 `ModelObject` 创建链路：`CreateObject(levelGs, modelRtti, false, nullptr)` → `SetSerializable(false)`（零存档污染）→ `SetMeshName("dmc5_yamato_scabbard.msh")` → `InitObject` → `ActivateOnModule` → 禁用碰撞 `EnableCollisionsElement(0, false)` / `EnableElementTraceColl(0, false)`。
   - 当玩家持有阎魔刀且 `fppModel` / `wpnModel` 就绪时：
     - 读取 `fppModel` 的 `l_handholder` 元素 ID，调用 `AttachChildToMeshElement(scabbardCtrl, lHandHolderId, ...)`；
     - 从主手 `wpnModel` 复制 `COFlags`（`GetFlags`/`SetFlag`）及局部缩放（`GetLocalScale`/`SetLocalScale`，如必要时对齐 `~0.40`），使刀鞘与主手刀本体走**完全相同的 DL1 1P FPP 渲染 Pass、近平面防穿墙深度、实时光照/黑夜暗化/手电筒照明、抗锯齿与后处理**；
     - 切换武器、进入菜单/过场/非手持态时立即 `EnableRendering(false)`；切图卸载时随 `level` 自动销毁并重置句柄（`ResetLevelState` 模式），彻底杜绝加载界面残留。
3. **移除废弃 DX11 刀鞘管线**：
   - 实机验证原生 1P 刀鞘通过后，停用并移除 `DrawYamatoScabbard3D`、`TryComputeScabbardTransform`、`LoadScabbardGpuAsset` 以及 `dist/scabbard_gpu.bin`（节省 4.1 MB 体积与每帧 DX11 渲染成本）。

#### 兜底备选方案（若实测 `l_handholder` 挂点在极端视角或 `COFlags` 存在 1P 深度差异）
- 将刀鞘几何体写入 `dmc5_yamato_hq.msh` 的闲置子网格槽位（如 `duralibity`），100% 复用原版 1P 武器渲染管线、光影与加载自动隐藏：
  - 待机：`UnhideElement` + 局部偏移 `(0, 0, 0)`；
  - 次元斩寸拔即收：`SetElementLocalPos` 沿 `+Y` 短暂滑出 `8–12cm` 露出雪亮刃根后瞬回 `0`；
  - 普通拔刀/疾走居合挥砍期间：`HideElement` 隐藏刀鞘，收刀恢复 `UnhideElement`。

### 3.2 1P 左下角居合姿态 & 两套极简出刀动画（`build_yamato_anims.py`）
1. **左下角待机姿态（`m_fpp_dmc5_yamato_idle.anm2`）**：
   - 重编 `r_clavicle/upperarm/forearm/hand`、`r_handholder` 与 `l_*`/`l_handholder` 静态姿态：
     - 右手握柄置于**画面左下角**（目标刀镡 `dtrailend1` 稳定落在约 `NDC (-0.52 ~ -0.36, -0.62 ~ -0.45)` 区间，不贴底边不裁切）；
     - `l_handholder`（挂载原生刀鞘）与 `r_handholder`（挂载刀本体）在待机态精确同轴对齐，刀身收纳于黑漆刀鞘内；左臂收于视野外或自然轻托鞘身。
   - 检查并收敛 `fpp_dmcyamato_stand`、`vigilent`、`vigilentleft`、所有 `*_rest`、`ch_*_{begin,loop}`，并核查 `jump_*` / `standnoise` 等非攻击轨避免起跳/微晃时跳回双手棒球棍姿态。
2. **次元斩「刀出刀鞘一点后瞬间收回」（`m_fpp_dmc5_yamato_jc_peek.anm2`）**：
   - 基于新左下角 `idle` 复制一份零相机骨 `n_dyn=0`（3360B）静态姿态：保持 `l_handholder`（原生刀鞘）与左臂/脊柱**完全静止不动**，仅让右臂/手腕与 `r_handholder` 沿刀柄轴线精准后抽约 **`8–12cm`**（露出雪亮刃根与金属反光）；
   - 绑定到 `fpp_dmcyamato_melee_attack_ch_{rl,lr}_empty`（超短 `blend≈0.030s`，停留约 `~45ms`）→ 紧接 `ch_{rl,lr}_empty_rest`（`blend≈0.040s` 迅速插值弹回 `idle`），由引擎原生骨骼插值驱动「寸拔 → 咔嗒归鞘」，全程零空屏、零抖动。
3. **非次元斩左键 & 疾走居合（统一单发「拔刀一闪」）**：
   - 精选并修剪单发极速拔刀轨（`fpp_dmcyamato_melee_attack_lr_empty` 指向 camera-stripped 快速斜斩段，配 `dmc5_yamato_slash_lr_seq.fx` 刀光），一闪斩出后快速 `blend` 归鞘回左下角 `idle`；
   - 主方案下左手 `l_handholder` 上的原生刀鞘稳留左下角不飞走；`IaiSlash` 与 `RapidSlash` 共用该单发拔刀动画槽位。
4. **1P 刀镡闪光锚点同步（`yamato_combat.cpp`）**：
   - 更新 `TryGetYamatoHiltWorldPos()` 的 `inSteadyBand` 与回退锚点至左下角新待机 `dtrailend1` 实测 NDC 区间，使蓄力完成/JR 黄金窗/Noto 纳刀 2D 星芒精确咬合左下角刀镡。

### 3.3 战斗状态机精简与 DX11 全局门禁统一
1. **左键状态机重构（`yamato_combat.cpp`）**：
   - `YamatoMove` 精简为：
     - `None`
     - `IaiSlash`（单发居合拔刀：`1.0x` 伤害、沿用原 `ComboA_1` 的 `sheathFlashMs=516.7ms`、`JR [533.3, 583.3)ms`、`JC [583.3, 1383.3]ms`、Noto 回魔 `+0.50 DT` 或按配置）
     - `RapidSlash`（地面 `Shift + W + LMB`：冲刺位移 + 遇墙即停 + 延迟剑气，复用与 `IaiSlash` 相同的 1P 拔刀动画与槽位）
     - `JC_Normal`、`JJC`、`JJC_Max`（地面/空中统一无悬浮逻辑；是否保留空中更快 `drawMs` 可按地面一致或保留快速出手但彻底清零 `isAir` 物理冲量——**实现时彻底移除一切空中 `ApplyActorImpulse` 升力/缓降/下砸**）
   - 彻底删掉 `ComboA_2/3`、`UpperSlash`、`VoidSlash`、`AerialRave_1/2`、`AerialCleave`、`aerialSwingLiftUsed`、`upperJumpChecked`、`aerialCleaveLanded` 及 `FireJudgementCut`/`TickCombatFrame` 内所有空中升力代码；**保留 `S→W` 检测仅服务于右键五月雨幻影剑**。
   - **地面/空中路由**：空中按左键直接进入 `IaiSlash`（不触发 `RapidSlash`），蓄力满松手直接进入无悬浮 `JC`/`JJC`。
2. **DX11 全局 5 重门禁统一（`yamato_renderer.cpp`）**：
   - 将 L4452–4460 的全部游戏内 3D/2D 战斗渲染判断（`has3DBlades`、`hasSpheres`、`hasBladeTrl`、`has3DBurst`、`hasTex2D`、`hasLockOnRing`，以及若保留过渡期的 `hasScabbard`）统一前置 `gameplayOk`（`!anyGameMenu && !upgradeOpen && validPlayer && validCam && !inFreeze`）与必要的 `holdingYam` 门禁，彻底杜绝加载界面/过场残留。

### 3.4 外围配置、UI 与测试联动同步
- **`config.h` / `config.cpp` / `configure_mod.ps1`**：精简已移除招式的新配置项，对旧 `dmc5_yamato.ini` 废弃键保持静默忽略兼容（不报错）。
- **`yamato_upgrade_ui.cpp`（L1960–1970）**：本体强化页右侧「实战派生伤害实算预览」同步精简为保留招式（如：居合拔刀一闪 `1.00x`、疾走居合 `1.35x`、普通次元斩 JC `1.10x`、单发完美 JJC `3.30x`、三连完美 JJC 总伤 `10.20x`），移除已删除的 `平A 三段双斩`、`空间斩`、`飞燕裂空斩`。
- **`tools/test/{jc_feel_presets.json,assert_jc_presets.py}`**：同步修订自动验证预设，移除 `ComboA 1→2→3` 与 `AerialRave` 断言，新增「单发居合拔刀 + 黄金窗接 JJC」「空中无悬浮拔刀/次元斩」「疾走居合复用拔刀动画」验证用例。

---

## 四、施工前置条件与分阶段执行计划

> **前置条件**：等待另一会话完成 `v0.2.2`（含红魂石异步落盘去卡顿修复）的最终收尾并按 [AGENTS.md](file:///f:/DL1-ModDev/mods/dl1-dmc5-yamato/AGENTS.md) 合并回 `main` 后，从干净 `main` 拉取新功能分支开始施工。

| 阶段 | 核心内容 | 主要涉及文件 | 验收标准 |
| :--- | :--- | :--- | :--- |
| **Phase 1** | 战斗状态机精简（移除 ComboA2/3、Upper/Void、全部空中招式与悬浮升力；统一 `IaiSlash` & `RapidSlash`）+ DX11 5 重门禁全覆盖 + 升级 UI 预览文案同步 | `yamato_combat.cpp`、`yamato_renderer.cpp`、`yamato_upgrade_ui.cpp`、`config.h/.cpp`、`configure_mod.ps1` | 空中挥刀/JC 零上升零悬浮；左键仅触发拔刀/疾走/JC；切图加载画面零 DX11 残留；升级 UI 无幽灵招式 |
| **Phase 2** | 导出原生 DL1 刀鞘 `dmc5_yamato_scabbard.msh` + 实现 `fppModel` `l_handholder` 原生 `ModelObject` 挂载（含 `COFlags`/缩放复刻与卸载安全，备选 `dmc5_yamato_hq.msh` 子网格兜底） | `build_yamato_msh.py`、`build_ymtp_bundle.py`、`yamato_combat.cpp`、`yamato_renderer.cpp` | 原生刀鞘在白天/黑夜/室内/手电筒下与刀本体光影完全一致；地图加载/过场/换武器 100% 自动消失；零存档污染 |
| **Phase 3** | 左下角待机 ANM2（右手握柄入鞘）+ 次元斩寸拔即收 `jc_peek` ANM2 + 单发拔刀轨精修 + 1P 闪光锚点精确对齐左下角 `dtrailend1` | `build_yamato_anims.py`、`yamato_combat.cpp`、`build_ymtp_bundle.py` | 待机刀入鞘位于左下角且右手握柄；刀/鞘/2D 闪光三点重合误差 `<5px`；次元斩寸拔即收零空屏；1P 零视角垂直抖动 |
| **Phase 4** | 移除废弃 DX11 刀鞘管线与 `scabbard_gpu.bin` + 更新测试集 + 全量重新打包与实机验收 + 写决策笔记 | `yamato_renderer.cpp`、`make_release_bundle.py`、`jc_feel_presets.json`、`assert_jc_presets.py` | 静态审计 + 沙盒共存测试通过 + 实机录屏逐帧验收确认 + 按 `AGENTS.md` 提交等待合并审批 |
