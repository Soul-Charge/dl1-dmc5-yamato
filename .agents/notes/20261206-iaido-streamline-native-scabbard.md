# 2026-12-06 决策：阎魔刀左键精简、原生 1P PBR 刀鞘、左下居合重塑与紫魂档位迁至安装器

## 问题
- 原版 1P 刀鞘由 DX11 `Present` 后处理外挂层绘制（固定晴天假光、缺法线、缺 1P 手部遮挡）且未接入 5 重实时门禁，导致地图加载画面残留投影；待机双手过低导致刀镡星芒回退至右下 `NDC(+0.36,-0.48)` 与刀鞘错位；左键连段与空中招式/悬浮升力过多、次元斩挥砍易离屏；紫魔魂石扩容档位在游戏内升级 UI 中暴露可切换。

## 决策与否决理由
- **原生 1P PBR 刀鞘**：新增 `dmc5_yamato_scabbard.msh`（1.08× 径向微扩、复用 `dmc5_yamato.mat`）与 `yamato_scabbard.{h,cpp}`，以非序列化 `ModelObject` 挂载至 `fppModel` 的 `L_HandHolder` 并镜像主手 `LocalXform`/`LocalScale`/`COFlags`/`MeshColor[0]`；移除旧 DX11 投影刀鞘与 `scabbard_gpu.bin` 分发，同时将 DX11 全部战斗 Pass 接入 5 重 `gameplayOk` 门禁。否决继续修补 DX11 假光刀鞘。
- **左下角居合与寸拔 ANM2**：通过 `player_1_fpp` 104 骨 FK/IK 求解零相机骨 `m_fpp_dmc5_yamato_idle`（`l/r_handholder` 6-DOF 重合，刀镡 `NDC(-0.460,-0.560)`）与 `m_fpp_dmc5_yamato_jc_peek`（刀鞘静止、刀身共轴后抽 `9.5cm` 瞬回，绑 `slot 10/11`）；`TryGetYamatoHiltWorldPos` 同步对齐左下角；收敛 `jump_*`/`exhausted_idle` 防跳回双手姿。否决写骨骼脏标志或调 `PointLocalToWorld`（防 16ms 视角抖动）。
- **左键精简与去空中悬浮**：移除 `ComboA_2/3`、`UpperSlash`、`VoidSlash`（保留 `S→W` 给五月雨幻影剑）、`AerialRave`/`AerialCleave` 及全部空中 `ApplyActorImpulse` 升力/悬停/下砸；左键仅留 `IaiSlash`（`1.00×`、`slot=1`）、地面 `RapidSlash`（同 `slot=1`）与无悬浮 `JC`/`JJC`（空中复用 `IaiSlash`/`JC`）。
- **魂石档位迁至安装器**：清空 `yamato_upgrade_ui.cpp` 全部紫魂切档入口（分类 3 改为只读）并精简本体伤害预览；将 3 档选择迁入 `install.ps1` / `configure_mod.ps1` 写入 `dmc5_yamato.ini`，`LoadProgression()` 启动无条件生效并保留异步防抖落盘。

## 影响
- 本提交同批收录上一会话未提交的 `v0.2.2` 独立成长/升级 UI/魂石 HUD/异步落盘改动（`yamato_progression.*`、`yamato_hud_dmc5.*`、`yamato_upgrade_ui.*`、`AGENTS.md`、4 份 `research/` 规格书）与本轮精简重构（`yamato_scabbard.*`、`yamato_combat.*`、`yamato_renderer.cpp`、`config.*`、`build_yamato_{msh,fx,anims}.py`、`build_ymtp_bundle.py`、`make_release_bundle.py`、`install.ps1`、`configure_mod.ps1`、`tools/test/*`）。

## 证据
- `build_plugin.ps1` → `dist/msacm32.dll` (`728,576 B`) PASS；`build_yamato_{msh,fx,anims}.py` 全绿（6 份 ANM2 / 89 轨 0 相机骨泄露）；`build_ymtp_bundle.py --run-sandbox-test` → `[SANDBOX PASS]`；3 份 `.ps1` UTF-8 BOM (`EF BB BF`) 与 PS 5.1/pwsh AST 0 错。实机画面验收待部署测试。

## 回滚
- `git -C f:\DL1-ModDev\mods\dl1-dmc5-yamato switch main` 即可回到 `v0.2.1` 基线并重编打包。
