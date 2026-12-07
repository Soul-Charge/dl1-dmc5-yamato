# 20261207 次元斩·绝（Judgement Cut End, JCE）一期实现与真 3D 视觉重构决策

- **问题**：模组未实现 DMC5 瞬身组合键，需在 `dl1-dmc5-yamato` 实现单键长按次元斩·绝；首版实机验收后触发/语音/定身/锁 1HP 延迟处决均合格，但扩散波、2D 屏幕切割线、2D 规则 Voronoi 碎裂均与录制的 DMC5 实录相去甚远。
- **决策与否决理由**：
  1. **触发与战斗**：`V` 键长按 `1.80s` 自动释放全耗 10 格 DT（按用户要求已移除 DT 不足时的文字与音效提示，并支持外部调试台实时增减/补满当前 DT 格数），`15m` 内 `SetDontApplyAnim` 冻结 + Phase 3 8 段锁 `1 HP` + Phase 4 末尾 `0.65s` 仅停模组音 + Phase 5 归鞘咔嗒 `60ms` 后统一解冻并 `20×`（总 `32×`）爆碎处决；Phase 2–5 期间 `Hook_TakeDamage` 拦截玩家受击。
  2. **逐帧视频 + 贴图/网格根因纠偏**：抽看两段 DMC5 视频 6 组 Contact Sheet 并审计 `YFX1` 资产发现 4 个致命根因：① `jce_field_pipe.npz` 实为 `Y=0` 的 50 圈极坐标水平环面，非竖直圆筒；② `water_caustics`（8×4）与 `magic_circle`（8×8）图案全在 `.a` 通道且为 Flipbook；③ `pl0300_fractal` 噪声仅占上半幅 `v ∈ [0, 0.48]`；④ 首版 `VS_JceDomain` 误用列主序矩阵乘法导致 3D 领域错位。
  3. **独立真 3D 视觉模块（`yamato_jce_vfx.h/.cpp`）**：
     - **Phase 1（5 层 3D 扩散波与火焰结界）**：用 50 圈极坐标网格在 `VS_JceDomain` 零拷贝变形为「掀地尖刺冰浪环 → 放射极光冰瀑穹顶 → 熊熊翻涌双层 Boss 火焰圆柱结界墙（对齐 `15m` 攻击区，街道内清晰可见）→ 8×4 Flipbook `.a` 焦散内吸阵」，配 3D 分叉电弧与 48 道向心晶尘。
     - **Phase 2–3（彻底废除 2D 屏幕直线，改为真 3D 空间切割风暴）**：Phase 2 叠 3 层同心旋转光环、炽白金气爆云与 `pl0300_fractal` 驱动的分形 RGB 油膜色散云；Phase 3 在午夜暗域之上绑定 `REV_Z` 深度绘制 8 道 3D 巨幅弯曲弧斩、56 道 3D 透视长条三层刀带与 14 段 3D 锯齿裂痕、120 道后半段 3D 短刃星雨、12 块 3D 暗影切面与地面 3D 电弧。
     - **Phase 4–5（彻底废除规则 7×7 2D Voronoi，改为真 3D 空间棱镜切面 + 74 块 3D 巨片爆散）**：Phase 4 用 7 刀大尺度 BSP 空间斜切（接入实时相机朝向实现 3D 视差错位 + 局部三影重影）+ 18 块悬浮于 3D 世界空间的透明巨型棱镜切面；Phase 5 咔嗒星芒后 `60ms` 瞬间释放真实世界，同时引爆 6 种程序化厚切棱边巨型镜片 + 8 种原版 `jce_glass_debris` 共 74 块（含 16 块贴脸翻滚掠过的顶天立地暗钢蓝反光巨片），叠加 3D 蓝白电弧与 84 粒微晶雪花。
- **影响文件**：`tools/dmc5_extract/{extract_audio.py,extract_vfx_assets.py}`、`tools/scripts/build_yamato_audio.py`、`tools/native/{build_plugin.ps1,engine_types.h,config.h,config.cpp,yamato_combat.cpp,yamato_progression.cpp,yamato_renderer.cpp,yamato_jce_vfx.h,yamato_jce_vfx.cpp}`、`README.md`、`docs/HANDOFF_AND_PLAN.md`。
- **验证证据**：
  - `d3dcompiler_47.dll` 离线实测编译：`VS/PS_JceDomain`、`VS/PS_JceRibbon`、`VS/PS_JceMirror`、`VS/PS_JcePost` 全部 **8/8 入口点通过**；
  - `tools/native/build_plugin.ps1` → 0 error 编译 `dist/msacm32.dll` (`828,928 B`, SHA-256 `36B63FF49ACE860F...`)；
  - 已同步部署至 `G:\SteamLibrary\steamapps\common\Dying Light\msacm32.dll`、`yamato_vfx_gpu.bin`（`YFX1` 25 贴图 + 12 网格）及 `sfx/jce_*.wav`（11 条）并校验 SHA-256 一致；合入 `main` 打标 `v0.4.1`。
- **回滚**：在 `main` 上执行 `git revert -m 1 <merge-commit>` 或回退至 `v0.4.0` 即可无损复原。
