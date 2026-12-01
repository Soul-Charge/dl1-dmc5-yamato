# DL1 × DMC5 阎魔刀（Yamato）与幻影剑模组 (`dl1-dmc5-yamato`)

为《消逝的光芒 1》(Dying Light 1, Steam 1.55 x64) 打造的《鬼泣 5》(Devil May Cry 5) 维吉尔专属武器与战斗系统模组。与工作区既有 `dl1-mgrr-hf-blades`（`avifil32.dll` 高频刀/村雨）、`dl1-hp-damage-numbers`（`winmm.dll`）、`dl1-safezone-weapons`（`msvfw32.dll`）及全部 DLMM `.pak` 模组实现 **100% 零冲突无损共存**。

## 一期完整实装特性 (`v0.1.0`)

1. **DMC5 原版资产提取与移植**：
   - 从本机 DMC5 KPKA v4 档案精确解包 `wp03_000.mesh`（阎魔刀 `11,529v / 18,081t` 含真柄头/栗形/金丝柄卷双材质合并图集）与 `wp03_001.mesh`（星体幻影剑 `4,096v / 7,060t`），构建 DL1 世界模、1P 高模、ABDM 自发光金属材质、Blender Cycles 256×256 透明底商店图标及 25 轨 `dmc5_yamato.csb` + 28 条 44.1kHz 立体声维吉尔原版音效库。
2. **100% 移除原版轻/重击与右键瞄准投掷（零手感打架）**：
   - 底层链式挂钩 `WeaponMeleeController::OnAction (0x00DB3720)` 与 `WeaponThrowController::OnAction (0x00DD1120)`，手持阎魔刀时彻底截断原版轻击、重击蓄力与右键举刀投掷，根除撞墙弹刀与空耐力王八拳；
   - C++ 状态机通过 `CH_RL (10) <-> CH_LR (11)` 双居合轨道乒乓驱动：居合三连（`Combo A 1/2/3`）、停顿派生（`Combo C`）、疾走居合（`Rapid Slash`）、居合上挑（`Upper Slash`，支持按住左键同升空）、虚空斩（`Void Slash` 空间碎裂减速聚怪）、空中居合连斩与空中兜割（`Aerial Cleave`），以及 **完整纳刀「咔嗒」（Noto）大幅回复紫色 DT 魔力机制**。
3. **次元斩（JC）与最高 3 连完美次元斩（JJC）**：
   - 按下左键 `0ms` 即刻出招，后台并行蓄力；收刀归鞘帧（`440ms`，连发 `480→450→420ms`）爆出蓝白十字星芒 + 蓄力嗡鸣；地面 `68ms` / 空中 `85ms` 黄金窗松键零前摇瞬发 JJC（最高连续 3 连发，三档递进音效 `00→01→02`）；
   - 远程锁定目标或准星前方生成 3 段球形切割（JJC #1/#2 `Force=0` 滞留防炸出球外，JJC #3 终结第 3 段触发 `Push(20)+Cut(1)` 双通道布娃娃爆裂斩飞），双层 3D 视觉（`IFXManager` 世界坐标 `StandardDef` 立体弧光簇 + DX11 暗紫蓝空间裂隙球壳）。
4. **幻影剑全 5 招（固定伤害 · 插丧尸死即消 / 插墙 `2.0s` 消失）**：
   - **单发幻影剑**（点按 `RMB`，`0 DT`）：零硬直并发（不打断居合与纳刀回魔），命中插在丧尸身上跟随移动（超时或 `IsDead()` 立即消散），插墙 `2.0s` 消散；
   - **圆阵幻影剑**（未锁定长按 `RMB`，`1 DT`）：周身 6 把幻影剑顺时针高速公转护身，持续切割硬直贴身丧尸（每剑命中 3 次碎裂，支持平滑转阵）；
   - **急袭幻影剑**（`Shift + W + 长按 RMB`，`1 DT`）：背后拱门列阵 7 把幻影剑，机枪般连珠齐射；
   - **烈风幻影剑**（`Shift + S + 长按 RMB`，`1 DT`）：目标腰际生成 6 剑圆环，悬停后对穿齐射，触发脚底正下方双通道冲击将丧尸 **垂直布娃娃挑飞上天**；
   - **五月雨幻影剑**（`Shift + S→W + 长按 RMB`，`1 DT`）：目标头顶召唤 17 把剑雨垂直倾泻，插地 `2.0s` 消散并调用骨骼动画冻结 + 速度清零实现 **`2.8s` 强力定身**。
5. **DMC5 原版图形 UI（零伤害数字污染）**：
   - 左上角血条下方 **10 格紫色 DT 魔力槽**（含收刀回魔脉冲高亮）；
   - 按住 `Shift` 硬锁定时在目标胸口投影 DMC5 `EnemyGaugeGUI + LockOnMarkGUI` **双层瞄准环**（内圈收缩四指针 + 外圈 **12 等分逆时针消退弧段血量环**，青翠绿 `#3CE882` / `<25%` 绯红 `#FF4A3D`，含受击闪白与红色延迟残影，同时自动隐藏原版头顶矩形血条）。

## 本地完整复现构建流水线

```powershell
# 1. 编译多模组无损增量补丁器 dist/yamato_patcher.exe 与原生插件 dist/msacm32.dll
powershell -ExecutionPolicy Bypass -File tools/patcher/build_patcher.ps1
powershell -ExecutionPolicy Bypass -File tools/native/build_plugin.ps1

# 2. 构建 DL1 模型、贴图材质、图标、音频、动画与 3D 刀光特效
python tools/msh/build_yamato_msh.py
python tools/tex/build_yamato_textures.py
python tools/ui/build_yamato_icon.py
python tools/scripts/build_yamato_audio.py
python tools/fx/build_yamato_fx.py
python tools/scripts/build_yamato_anims.py
python tools/scripts/build_coexist_pak.py --game-root "G:\SteamLibrary\steamapps\common\Dying Light" --pack

# 3. 打包 8 容器动态补丁总包 dist/dmc5_yamato_assets.ymtp 并跑共存沙盒自检
python tools/patcher/build_ymtp_bundle.py --run-sandbox-test

# 4. 组装免环境依赖一键安装发布包 release/DL1-DMC5-Yamato-v0.1.0.zip
python tools/patcher/make_release_bundle.py --version 0.1.0
```

详细安装、卸载与参数说明见 [docs/INSTALL.md](docs/INSTALL.md)；跨会话完整设计规划、真机部署状态与下一步测试交接清单见 [docs/HANDOFF_AND_PLAN.md](docs/HANDOFF_AND_PLAN.md)。
