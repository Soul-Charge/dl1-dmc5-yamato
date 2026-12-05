# 2026-12-06 决策：按 DMC5 原版 `ui1008` 逆向重构阎魔刀锁定环（路线 A）

## 问题
- 旧锁定环沿用早期猜测规格，用纯色 2D 顶点拼出 12 分段绿环、暗底槽、4 枚 45° 内指三角与中心点，与 DMC5 实机冰青单环、外锐内雾、双针尖新月缺口形态严重不符。

## 决策与否决理由
- **原厂资产提取**：解包并反汇编本机 DMC5 `re_chunk_000.pak` 中 `ui1008.gui.270020`、`Enemy_HP_Target.mdf2`、`Enemy_HP_Target_V2.mmtr`（确认 `patch_005.pak` 维吉尔无覆写）及 `Noise_ALP.tex.11`（`1024×1024 BC4`），将 `Noise_ALP` 降采至 `256×256` 追加为 `yamato_vfx_gpu.bin` 槽位 `13`（`VFX_LOCKON_NOISE`）；否决继续手画 2D 顶点圆弧或直接塞无噪波几何圈。
- **程序化 DX11 着色器**：`yamato_renderer.cpp` 新增 `kShaderLockOnRingSrc`（`VS_LockOnRing` + `PS_LockOnRing`，`SV_VertexID` 单 Quad）、预乘混合态 `g_blendPremul` 与 `DrawLockOnRing2D`，完整复刻伪 3D 半球距离壳、双层极坐标流动噪波、11:30 顺时针双尖新月收口（`InsideLinePosB` 外推至 `0.70`）、尖锋高光及 DL1 后处理后解析外晕补偿；旧包或缺失 `.bin` 时自动降级至 `VFX_PL0300_FRACTAL` 或内置解析 Ridged Noise，避免白屏/隐形。
- **动态状态延续**：`engine_types.h` 与 `yamato_combat.cpp` 扩展 `fadingOut`、`fadeOutAnimT`、`animTimeSec` 与平滑 `displayRatio`，对齐原版 `FADE_IN`（10f / `166.7ms`，`Radius 0.49→0.35`, `Noise 6→1`）与 `FADE_OUT`（15f / `250ms`，`Radius 0.35→0.50`, `Noise 1→8`）。

## 影响
- 代码：`tools/dmc5_extract/extract_vfx_assets.py`、`tools/native/{engine_types.h,yamato_combat.cpp,yamato_renderer.cpp}`。
- 产物：`dist/yamato_vfx_gpu.bin`（`8,629,768 B`, `SHA256=402931A0A0AA07A77BC2131FB6919BDED07F716BF54A1E0A1467712BA4F77D72`）、`dist/msacm32.dll`（`535,552 B`, `SHA256=2CC90482A22AACC34A42AFB8CDA58589967FE5D083DD98075A10429D8373CA43`）、`release/DL1-DMC5-Yamato-v0.2.1.zip`（`19,497,375 B`, `SHA256=DC661F56FC303E5523AF6681397C42D72F054A02374F1DD725C04E0DB5B2217C`），已同步部署至游戏目录。

## 证据
- `python tools/dmc5_extract/extract_vfx_assets.py`：16 张 BC 纹理无 NaN 解码 + `YFX1` 14 纹理 / 9 网格打包通过（槽位 13 校验 `256×256`, `r=0..178`）。
- 离线 `d3dcompiler_47.dll`（`D3DCOMPILE_WARNINGS_ARE_ERRORS`）：`VS_LockOnRing(vs_4_0)`、`PS_LockOnRing(ps_4_0/ps_5_0)` 全部 0 警告 0 错误通过。
- `build_plugin.ps1` + `g++ -fsyntax-only -Wall -Wextra`（`yamato_renderer.cpp` 0 警告）+ `make_release_bundle.py --version 0.2.1` 全通过；已部署至 `G:\SteamLibrary\steamapps\common\Dying Light\` 并获用户实机验收通过，打 Tag `v0.2.1`。

## 回滚
- `git -C F:\DL1-ModDev\mods\dl1-dmc5-yamato checkout v0.2.0 -- tools/` 后重跑 `extract_vfx_assets.py --pack-only`、`build_plugin.ps1` 与 `make_release_bundle.py --version 0.2.0`。
