# 2026-12-05 决策：阎魔刀次元斩（JC/JJC）Round 1-6 视觉与手感终验

## 问题
- 修复前基线存在 14–23 帧切手/收招空屏、双杆刀身、左下空墙错位星芒、无深度 GrabPass 扭曲手部、极缘色散撕裂、条形码锯齿与彩纸碎片、`glass_0000` 白靶心、`△☆` 直线笼及黑煤球暗化。

## 决策与否决理由
- **1P 姿态与同步**：`build_yamato_anims.py` 将空挥/受击 `*_rest` 与待机统一收敛到 `m_fpp_baseball_dwattacks [107.8]` 守势并配交替 `CH_RL`/`CH_LR` 拔刀斩；否决多轨随机回站姿，根治空屏与重影跳帧。
- **深度遮挡与折射**：`yamato_renderer.cpp` 捕获游戏 `REV_Z` 深度（`slot=0`，`use=1, inv=1`）与 `PS_JcSphere`/`SafeRefractUV` 双重连续前景衰减、边缘羽化及 `midAbsorb` 冷玄黑青坍缩；否决硬深度阈值截断（会拉出 45° 锯齿接缝）。
- **刀光、碎块与星芒**：`Push3DPiercingSlash (SEG=20)` 弯月与 3D `jce_glass_debris`（8 种网格/单球 12–24 枚，前向深度夹紧防穿镜）取代直白线/彩纸片；`yamato_combat.cpp` 以 `localTsuba={0,0.152,0.022}` + 守势锚 `(0.401,-0.459,0.235)` 锁定 `Build2DVfxFlares`，否决固定屏幕百分比猜点。
- **配置清理**：`config.h/.cpp` 与 `configure_mod.ps1` 移除旧废弃键，统一 `ChargeThresholdMs=500.0`、`Jjc12DamageMul=3.30`、`Jjc3FinisherDamageMul=3.60`。

## 影响
- 代码：`tools/native/{yamato_renderer.cpp,yamato_combat.cpp,config.h,config.cpp,engine_types.h}`、`tools/dmc5_extract/extract_vfx_assets.py`、`tools/fx/build_yamato_fx.py`、`tools/scripts/build_yamato_anims.py`、`tools/patcher/{make_release_bundle.py,templates/{configure_mod.ps1,install.ps1}}`。
- 部署：`dist/` 与游戏目录 `msacm32.dll` / `yamato_vfx_gpu.bin` / `mirage_blade_gpu.bin` / `dmc5_yamato.csb` SHA-256 一致，`dmc5_yamato.ini` 为 `EnableTestPresetPlayback=0`。

## 证据
- `python tools/test/assert_jc_presets.py --mode markers --require-all --log .../postfix_r6/dmc5_yamato_clean_r6.log` -> `14/14 PASS`（`missing=0`）；日志含 `33/33 HiltProbe hiltValid=1` 与 `SceneDepth hook captured slot=0 (srcFmt=19)`。
- 对比验收图：`F:\DL1-ModDev\temp\20261204-jc-compare\verified\final_compare_{single_jc,perfect_chain,vfx_tsuba_fix}.png`（R6 录屏无音轨 `nb_streams=1`、~29.9fps VFR，音画同步以日志为准）。

## 回滚
- `git -C F:\DL1-ModDev\mods\dl1-dmc5-yamato checkout -- tools/` 后重编原生 DLL 并重新打包 `dist/` 与 `release/`。
