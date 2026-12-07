# 20261207 次元斩·绝真 3D 空间错位重构与键位/霸体/锁移 (`v0.4.2`)

- **问题**：`v0.4.1` 实机回放（`次元斩绝1.mp4`）显示 Phase 4 切割错位仍偏 2D 屏幕叠加、Phase 1 扩散波带竖条斑马纹与大桶蓝墙、Phase 2 出现浑浊红绿油膜；同时需将触发键由 `V` 改绑 `Z`、防止快速点按反复误触发特效/语音、蓄力喊台词时防丧尸群打断，并在蓄力至攻击结算期间安全锁定玩家移动。
- **决策与否决理由**：
  1. **真 3D 世界空间切割错位与放射极光波（`yamato_jce_vfx.cpp`）**：
     - 废除 2D 屏幕空间 `EvalSpatialBspPlanes` 与白色切线；在 CPU 侧双精度求逆 `invViewProj` 并向 `PS_JcePost`/`PS_JceMirror` 绑定 `g_sceneDepthSRV`，逐像素重建世界坐标后施加 6 道世界锁定 3D 斜切平面并投回屏幕（`rawDepth < 0.014` 保护 1P 手部），辅以 62 块世界空间透明折射 3D 切面（Phase 5 原地碎裂为暗黑曜石钢蓝反光镜片 + 12 块贴脸巨片，去白色窗框棱边）。
     - 重写 Phase 1 为贴地滚涌冰雾波 + 双层放射极光流锥 + 44 道 3D 射流光束 + 径向缩放模糊，火焰结界收紧至 `2.95m/4.65m`；Phase 2 去除红绿 `oilTint` 与静态双横条，改为居中冰白水平闪光与干净蓝靛空间吸入。
  2. **改绑 `Z` 键、短按防误触与蓄力防打断（`config.h/.cpp`, `engine_types.h`, `yamato_combat.cpp`）**：
     - 默认 `HoldKeyVK` 改 `0x5A`（`Z`），新增 `PressDelaySec=0.22`（范围 `0.05..0.60`，旧 INI 自动回填 `[JudgementCutEnd]`），未达阈值不播放任何 VFX/SFX/语音，配 `requireRelease` 防松键前连触。
     - `IsJcePlayerInvulnerable()` 覆盖 Phase 1–5；蓄力首帧触发 `4.2m` 径向推开（`ApplyActorImpulse`），`0.18s` 后启用 `2.8m` 防抱摔屏障（取消蓄力立刻解冻），禁止蓄力期间 LMB/RMB 攻击。
  3. **安全锁定玩家移动（`yamato_combat.cpp`）**：
     - 否决键盘钩子（易粘滞卡键）与冻结玩家动画标志（易坏相机/FSM）。改为无状态逐帧门禁 `JceEnforcePlayerMoveLock`（于 `UpdateJudgementCutEnd` 与 `Hook_CameraFPPDI_Update` 同步调用）：经已验证 `CODEPhysicsWalkFly` 虚表 `+0x2D0/+0x2D8/+0x420` 归零水平预期速度与向上起跳冲量（保留空中负 Y 重力）、截断 `rapidDashUntilSec`，并经 `g_fnCtrlSetWorldPos` 轻钳 XZ/向上偏移（含 `3.5m` 传送熔断）；Phase 5 `+60ms` 处决结算、提前取消、切图或菜单打开即刻解除。
- **影响文件**：`tools/native/{yamato_jce_vfx.cpp,config.h,config.cpp,engine_types.h,yamato_combat.cpp}`、`README.md`、`docs/{HANDOFF_AND_PLAN.md,INSTALL.md}`。
- **验证证据**：
  - `temp/jce_ref_frames/verify_hlsl.py` → 8/8 HLSL 5.0 入口点 0 warning / 0 error；
  - `tools/native/build_plugin.ps1` → 0 error 产出 `dist/msacm32.dll`（`864,256 B`，SHA-256 `4CAACA6CBC6D050D89B5A67E8A04885A6C9FD5E977354377893602083F3E91B4`），与游戏目录部署文件 SHA-256 一致；
  - 实机视觉与操控经用户实测验收确认合并 `v0.4.2`。
- **回滚**：在 `main` 上执行 `git revert -m 1 <merge-commit>` 或回退至 `v0.4.1`（`09843bc`）。
