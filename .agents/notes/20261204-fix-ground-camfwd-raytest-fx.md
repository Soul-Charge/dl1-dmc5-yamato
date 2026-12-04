# 2026-12-04 修复接地判定、相机前向/射线 ABI 与挥砍线框 FX

## 问题
- 实机复测（#28/#29）暴露 3 个核心缺陷：
  1. `IsPlayerOnGround` 误读 `pw+0x3D0` 恒返 `false`，导致地面 `Combo A`、`Rapid/Upper/Void Slash` 全部落入空中分支。
  2. `IBaseCamera::GetForwardVector` 返回 Chrome Engine 6 相机局部 `+Z`（朝玩家背后，视锥看 `-Z`），且 `IGSObject::Raytest` 错传 `flags=1, mask=0xFFFF, f2=0`，导致无锁定 JC 球壳与单发幻影剑全部射向/生成在玩家身后并失效。
  3. `dmc5_fx_space_crack` 贴图是直线多边形网且挂于 1P 普通挥砍 `dmc5_yamato_slash_*_seq`，导致挥砍/JC 出现巨型粉紫/亮白三角线框网。

## 决策与否决理由
- **接地判定（选定）**：调用 `gamedll` 实证虚函数 `IPhysicsWalk::vcall[+0x468]()`（`engine 0x3D37E0`: `(BYTE[pw+0x2C0]>>1)&1`）；同时移除 `UpperSlash` 误写指针字段 `moveCtrl+0x1C0=3` 的高危逻辑。
- **相机轴向与射线 ABI（选定）**：`QueryActiveCamera` 按 `outVP` 的 `clipW > 0` / `clipX > 0` 自动校验并修正 `outFwd`/`outRight` 符号；`HasLineOfSight` 改用 `gamedll` 实证参数 `(0x37, mask=0, f1=0, f2=0x100, f3=0)`；单发幻影剑出生点前移 `0.62m` 并补命中/插墙/消散诊断日志。
- **消除线框 FX（选定）**：从 `dmc5_yamato_slash_*_seq` 移除 `s_crack` 并收敛 1P 弧光尺度（`0.78→1.14`）；重绘 `dmc5_fx_space_crack` 为柔和曲面弧光裂隙、平滑 `dmc5_fx_yamato_arc` 拖尾；DX11 3D 球壳去除直线弦并受 `!IsGameMenuOpen()` 门控；重打 `dmc5_yamato_assets.ymtp`。

## 影响
- `tools/native/yamato_combat.cpp`、`tools/native/yamato_renderer.cpp`
- `tools/tex/build_yamato_textures.py`、`tools/fx/build_yamato_fx.py`、`tools/patcher/build_ymtp_bundle.py`
- `dist/{msacm32.dll,dmc5_yamato_assets.ymtp}` 与 `release/DL1_DMC5_Yamato_v0.1.0/installer/files/`

## 证据
- `objdump` 实证：`engine 0x3D37E0`（`+0x468`）与 `gamedll 0xBD8FE1/0xBD9BDE/0xDC6B89`；`engine 0x7642BC`（`-zNear`）；`gamedll 0x0B9484/0x11E95D`（`Raytest` 参数）。
- `build_plugin.ps1` 零警告编出 `msacm32.dll`（320,512 B）；新 `dmc5_fx_space_crack` / `dmc5_fx_yamato_arc` 预览图已视觉复检无任何三角线框且通过 0-border 校验；`.ymtp` 重新打包校验通过。

## 回滚
- `git checkout` 还原上述 5 个源文件并重跑 `build_plugin.ps1` 与贴图/FX/ymtp 构建脚本。
