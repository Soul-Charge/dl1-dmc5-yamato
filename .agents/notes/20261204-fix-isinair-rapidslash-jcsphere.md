# 2026-12-04 修复 IsPlayerOnGround 取反、RapidSlash 误调相机限位与 DX11 JC 球壳视觉精修

## 问题
1. Round 4 实机平地站立时 `IsPlayerOnGround` 返回 `0`（`onGnd=0`），导致地面 `Combo A-1/2/3`、`RapidSlash`、`UpperSlash`、`VoidSlash` 全被分流进 `AerialRave`。
2. 静态审计 `RapidSlash` 发现 `0x00D45B90`（`g_fnStartStepMove`）实为相机俯仰/偏航角限位函数（传 `[45°, 89°]` + `atan2f`），并非冲刺位移；锁定 LOS 端点直指敌人头部中心存在偶发自遮挡风险。
3. Round 4 截图显示 DX11 次元斩紫色核心为 14 边形均匀实心圆片，外部青白弧带仅 16 段平头折线。

## 决策与否决理由
- **接地语义取反**：`gamedll CScriptConditionInAir::Evaluate`（`0x3FD745..0x3FD76B`）与 `engine CODEPhysicsWalkFly`（`0x3D37E0` / `0x3D6D8B..0x3D6DB3`）双重实证 `vcall[+0x468]()` 返回 `(BYTE[pw+0x2C0]>>1)&1` 即 **`IsInAir()`**（接地=0、离地=1）；`IsPlayerOnGround` 改为 `!vcall[+0x468]()` 并新增 `GetActorPhysicsFlags`（`vcall[+0x3D8]()`）写入 `EQUIPPED`/`ComboA_1`/`Aerial*` 日志。否决硬编码读 `pw+0x2C0`（保留虚表兼容性）。
- **RapidSlash 物理冲刺 + LockOn LOS 回退**：移除 `0x00D45B90` 调用，改为 `ApplyActorImpulse`（已验证 `vcall[+0x418]` `AddVelocity`）初速 `+15.5` + `0.22s` 持续前推（每帧 `HasLineOfSight` 遇墙即停）；锁定 LOS 端点沿视线回退 `0.45m` 避免撞入敌人头部包围盒。
- **DX11 次元斩球壳重制**：`MAX_3D_LINE_V` 扩至 `49152`；球核升级为 `18×32` 仅前半球渲染（暗紫核心 `pow(ndv,1.55)` 轮廓处 `alpha=0` 零硬边 + 柔和青紫 Fresnel 玻璃气泡光晕）；外部斩击弧升级为 `Push3DSmoothArc`（32 段连续共享顶点 + `sin(t*π)` 首尾尖锋 + 外层电光晕/内层细锐冰白刀锋双层）；幻影剑尾迹改为尖尾渐细。

## 影响
- `tools/native/yamato_combat.cpp`、`tools/native/yamato_renderer.cpp`
- 产物：`dist\msacm32.dll` 与 `release\DL1_DMC5_Yamato_v0.1.0\installer\files\msacm32.dll`（`330,240 B`）

## 证据
- `objdump` 反汇编实证 `0x3FD76B` 尾调用 `[rdx+0x468]`、`0x3D6DA8` 无地面接触时置 `0x2`、`0xD45C67` 读取 `45.0/89.0` 角度。
- `build_plugin.ps1` 零警告编过；双端 SHA256 一致；实机验收交由 Round 5 运行验证。

## 回滚
- `git checkout -- tools/native/yamato_combat.cpp tools/native/yamato_renderer.cpp` 后重跑 `build_plugin.ps1`。
