# 2026-12-07 幻影剑插体锚点与灵体融合渲染改造

## 问题
实机反馈幻影剑存在两处违和感：① 命中僵尸滞留时偏离身体、有浮空感；② 在 `Present` 阶段以静态纯色半透明 Alpha 直接叠加，缺乏泛光、动态能量感与接触交界，像贴在屏幕上的图层。

## 决策与否决理由
- **插体锚点**：检查 `mirage_blade_gpu.bin` 顶点范围得 `Z=[-0.218, +0.867]`（护手在 `Z=0`）。改为沿僵尸实时脚底 `ep` → 头骨 `eh` 脊柱连线插值锚定（`stuckSpineT ∈ [0.42, 0.92]`），横向偏移收紧至 `≤0.11m`（头部 `≤0.07m`），护手沿 `-dir` 退 `0.42m`（头部 `0.38m`）使剑刃深插体内，且每帧随 `ep/eh` 同步跟随硬直姿态。
- **渲染融合**：升级 `kShaderBlade3DSrc`（`BladeCBData` 扩充 `fxParams0/screenParams`），加入双层流动能量 UV、近似米级世界深度差的 Soft-Depth 接触发光（`g_sceneDepthSRV`）、距离大气衰减、`g_rtvIsSrgb` 色彩空间校正，并新增法线外扩 `0.018m` 的 Additive 外光晕 Pass（`g_dss3DReadOnly`）补齐缺失的引擎 Bloom。
- **否决**：改走 DL1 引擎原生实体/投射物（多把幻影剑高频悬停/插体难以稳定控制且易引入 ODE/切图崩溃风险）。

## 影响
- `tools/native/yamato_combat.cpp`（`ActiveMirageBlade` 与 `StuckEnemy` 命中/跟随逻辑）
- `tools/native/yamato_renderer.cpp`（`BladeCBData`、`kShaderBlade3DSrc`、Pass 1A 双 Pass 绘制）
- 产物：`dist/msacm32.dll`

## 证据
- `d3dcompiler_47.dll` 离线编译验证 `VS_Blade` / `PS_Blade` 均返回 `0x0`（`S_OK`）。
- MinGW-w64 `tools/native/build_plugin.ps1` 构建验证（待实机进游戏人工验收）。

## 回滚
切回 `main` 或 `git revert` 分支 `feat/mirage-blade-embed-and-vfx` 提交，并重新运行 `tools/native/build_plugin.ps1`。
