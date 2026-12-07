# 20261207 次元斩·绝（Judgement Cut End, JCE）一期实现决策

- **问题**：模组未实现 DMC5 瞬身组合键，需在 `dl1-dmc5-yamato` 中落地次元斩·绝（长按蓄势音效+维吉尔 `"You shall die"` 人声+中心扩散冰蓝领域、范围内时空冻结与延迟处决、空间切割与碎镜爆破）。
- **决策与否决理由**：
  1. **单键长按自动释放**：`JceHoldKeyVK=0x56 (V)` 长按 `1.80s` 自动锁定进入 Phase 2–6 并全耗 10 格 DT，中途松键立即 `StopByTag` 截断循环音与语音且不扣 DT；否决「蓄满松键释放」，避免 1P 下长按过头错过节奏。
  2. **人声与资产无损直提**：扩展 `extract_audio.py` 解包 DMC5 原版 `pl0800_v_bst.bnk.2.x64.En`（`MediaID 29041233` 魔人混响版 `"You shall die"`）及 4 组 JCE 多轨 Wwise 合成 SFX，导出 11 条 `dist/sfx/jce_*.wav`；扩展 `extract_vfx_assets.py` 将已解包的 `water_caustics`/`magic_circle`/`glass_debris_nrm`（slots 22..24）与 `jce_field_pipe`/`jce_electric01..02`（slots 9..11）打包进 `YFX1`（25 贴图 + 12 网格）。
  3. **范围冻结与残血锁 1HP 处决**：沿用 `SpatialMgr::QuerySphere`（核心 `15m` / 结界 `30m`）与 `SetDontApplyAnim` 冻结；Phase 3 8 段乱斩夹紧保留 `1 HP` 维持冻结悬停，Phase 5 归鞘咔嗒 + `60ms` 统一解冻并以 `20×`（总 `32×`）独立伤害 + 径向 `260` 力度爆碎处决；Phase 2–5 期间在 `Hook_TakeDamage` 拦截玩家受击。
  4. **Phase 4 静音边界**：最后 `0.65s` 仅停模组自身循环音，不挂钩 DL1 全局音频会话（避免跨系统兼容风险）。
  5. **DX11 双 Shader 管线**：新增 `VS/PS_JceDomain`（3D 圆柱结界墙+冲击穹顶）与 `VS/PS_JcePost`（RGB 油膜色散、午夜暗域、Voronoi 多边形硬边错位碎镜、咔嗒后 Voronoi 径向炸裂），叠加 44 条 3 层复合全屏斩线与 36 块 `jce_glass_debris` 3D 碎玻璃飞溅。
- **影响文件**：`tools/dmc5_extract/{extract_audio.py,extract_vfx_assets.py}`、`tools/scripts/build_yamato_audio.py`、`tools/native/{engine_types.h,config.h,config.cpp,yamato_combat.cpp,yamato_renderer.cpp}`。
- **验证证据**：
  - `python tools/dmc5_extract/extract_audio.py` → 解码 919 WAV / 整理 62 条 curated（含 `29041233` `"You shall die"`）；
  - `python tools/scripts/build_yamato_audio.py` → 导出 39 条 `dist/sfx/*.wav` + `dmc5_yamato.csb` (`970,020 B`)；
  - `pack_yfx1_bundle` → `YFX1 v1: 25 textures, 12 meshes`；
  - `tools/native/build_plugin.ps1` → 0 错误编译 `dist/msacm32.dll` (`782,848 B`)；
  - 实机进图验证：待部署至游戏目录后由用户实测验收。
- **回滚**：切回 `main` 或回退 `feat/judgement-cut-end` 分支检查点提交即可无损复原。
