# 2026-12-10 UI 精简、DMC5 原版蓝魔魂石贴图、DT 自动回血与音效防爆音

## 问题
1. 游戏内升级界面暴露了模组数值档位开关（应仅在安装脚本选择），且文案冗长、按钮溢出、`Alpha Volatile` 错译为「变异自爆者」。
2. 蓝魔魂石图标用程序画菱形，与 DMC5 原版红/紫魔魂石贴图割裂感强。
3. DT 自动回血默认阈值偏低、消耗偏快；疾走居合过响且怒风 6 剑同帧命中触发同相叠加爆音。

## 决策与否决理由
- **蓝魔魂石贴图**：从本机 DMC5 `ui_2020_06_IAM.tex.11` 实测提取 `pat[72]`（`tile4`，`x=[0..128), y=[128..256)`）为 YFX1 **slot 25**（末尾追加，保持 slots `0..24` 含 JCE 零位移，旧 25 槽包安全降级），否决了插在 slot 22 导致旧包误画 `water_caustics` 的方案。
- **游戏内 UI**：彻底移除蓝魂档位芯片及紫/蓝魂档位说明，重写全部精简中文文案并缩短确认按钮至 ≤12 字符宽，修 `%.1f%%` 显示 `3.2%`。
- **DT 自动回血**：默认值改为 `3.00 / 0.10 / 0.032`，并在 `config.cpp` 对三者同为旧默认值 `1.00 / 0.25 / 0.08` 的 INI 做无害平滑迁移。
- **音效防爆音**：按施工单在 `yamato_combat.cpp` 加 `PlayMiragePierceSfx` / `PlayRapidMultiSfx` 节流并下调音量；`audio_mixer.h` 加同源 `<900` samples 去重与 `0.85` 拐点 `SoftLimit`。

## 影响
- `tools/dmc5_extract/extract_vfx_assets.py`、`tools/native/{yamato_hud_dmc5.h,yamato_renderer.cpp,yamato_upgrade_ui.cpp,config.h,config.cpp,audio_mixer.h,yamato_combat.cpp}`
- 运行期产物：`dist/msacm32.dll`、`dist/yamato_vfx_gpu.bin`（部署游戏时需同步更新两文件）

## 证据
- `extract_vfx_assets.py --vfx-only` 产出 `texCount=26, meshCount=12`，slot 25 为 `128x128`（9,676 非透明像素，0 越界）。
- `tools/native/build_plugin.ps1` 退出码 0；`g++ -fsyntax-only -Wall -Wextra` 零警告。
- `yamato_upgrade_ui.cpp` 11 项旧词/档位残留 grep 命中 0 处。

## 回滚
`git checkout main` 或 `git revert <commit>`；旧 `yamato_vfx_gpu.bin`（25 槽）与新 DLL 天然兼容（自动回退矢量蓝魂）。
