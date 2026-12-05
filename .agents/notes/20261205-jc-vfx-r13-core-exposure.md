# 20261205-jc-vfx-r13-core-exposure

- **问题**：Round 12 实机录屏（`reference/dl1次元斩3.mp4`，地面普通单次元斩）外围 7 层已接近 DMC5，但球心核区（`r/R<=0.35`）在 `F0135..F0144` (`u≈0.14..0.34`) 连续 9/10 帧 `100%` 死白过曝（`meanL=254.6, Sat=0.3%`），起手 `F0119` 核区 `35.4%` 死白，且 `F0154..F0158` (`u≈0.54..0.68`) 因回涌雾盖在 `darkCore` 上出现平涂乳灰圆盘。
- **决策与否决理由**：
  - 仅定点削减 3 处球心加法光源，**不全局降整体透明度**（否决全局降亮，避免伤及已获认可的外圈棱镜、闪电、晶簇与暗涡）：
    1. `PS_Tex3D Mode 6`（`B0`）：去 `coreLift` 纯白漂白与 `2.55x` 心峰，改纯色 `1.40x` + 径向中心透空曲线（`bloomOuter centerFloor=0.20`、`bloomInner centerFloor=0` 纯中空），彻底移除 `bloomSurge`；
    2. `PS_JcSphere`：去 `volSrgb` 近白 lerp 改饱和冰青，`volCore` `0.72->0.16` 并补 `volShell` 壳感，`volGlow` 收敛至 `0.26/0.30/0.34/0.38`，移除 `volSurge`，`midAbsorb` 延至 `u=0.54..0.82` 与柔化 `singOuter/singInner` 消除 `F0158` 灰盘；
    3. `Build3DDrawBurstAtAnchor`：双层 `glint_0005` 缩紧为锐星点（`0.52R/0.20R`），球体桥接缩至 `u<0.10, max 0.26` 且球活跃期跳过重复 `Mode 6` 雾；`A1` 仅 JJC2/3 `wingW` 微收 `8%–12%`。
- **受影响文件**：仅 `tools/native/yamato_renderer.cpp`（`+67/-67` 行）及重新联编的 `dist/msacm32.dll` / `release/DL1-DMC5-Yamato-v0.1.0.zip` 与游戏目录 `msacm32.dll`；其余源码与资产包零改动。
- **验证证据**：
  - `g++ -fsyntax-only -std=c++17 -Wall -Wextra -Wno-attributes` 0 错 0 警；
  - `verify_hlsl_r11.py`（`d3dcompiler_47.dll::D3DCompile`）`passed_clean=20/20, warnings=0, errors=0`；
  - `dist/msacm32.dll` == 游戏目录 == release zip 内 DLL（`509,952 B`, `SHA256=42A9368CB75DD33209AA9BDA1221A6EE194B6F45B057906F2EE319ADFCFD0A40`），`yamato_patcher --status` `8/8 [PATCHED]`，`PROC_DL=0`、`EnableTestPresetPlayback=0`。
  - 未跑项：按当前指令未自动启动实机，游戏内球心通透度待用户实测验收。
- **回滚**：恢复 `tools/native/yamato_renderer.cpp` 至 Round 12（`SHA256=FA5F73FB...`）重编并跑 `install.ps1`。
