# Round 12 次元斩（JC / JJC）DMC5 完整绚丽感 8 层升级决策记录

## 问题
用户实机录屏 `reference/dl1次元斩2.mp4`（60fps, 240 帧地面单次元斩）逐帧与 DMC5 对照确认：R11 干净不浮夸但过分克制——峰值 `>220` 高光面积仅 DMC5 `1/14~1/18`、高饱和虹彩像素仅 `16~24px`、`light_lens_0002`（`1.15R, aux=0.60`）在球面正面形成“灰白蒲公英轮”、`Mode 5` `sp=0.012` 色散仅 `~3px` 且缺厚重暗影弧、缺球外宽域冰青 Bloom、单斩视觉寿命短 ~`150ms`、尾段暗涡偏小。根因为 DL1 SDR 后置叠绘三重衰减（无引擎 Bloom + `pow(c,2.2)` + `SRC_ALPHA`）。

## 决策与否决理由
- **视觉球寿命小幅对齐（`yamato_combat.cpp`）**：仅调 `activeSpheres.push_back` 纯视觉 `durationSec`（Normal `0.60->0.74s`、JJC `0.70/0.80->0.78/0.88s`），零改判定/脉冲/镜头/刀鞘。
- **8 层渲染绚丽度重构（`yamato_renderer.cpp`）**：① 抬升球径 `maxScreenFrac=0.45/0.54/0.62` 与 `volGlow=0.54..0.88`（含 `u=0.50..0.72` 碎裂回涌），新增 `PS_Tex3D Mode 6` 无边界解析软高斯 `1.48/1.68*orbR` 球外冰青 HDR-Bloom 云；② `B2` `light_lens_0002` 外扩至 `1.42*R, aux=0.22, u<0.56` 清除正面灰轮；③ `A2` `light_ring_0009` 升至 `3..6` 道大倾角（`sinDep 0.48..0.88`, `0.86..1.38x`），`Mode 5` 放宽至 `sp=0.044..0.064` 4 带高饱和分离光谱 + `Mode 3` 厚重黑靛暗影弧（`0.58..0.74`）+ `1.03x` 冰青 Bloom 副环；④ 细刀丝 `12..30` 道宽翼羽化、电弧 `3..9` 道提亮、碎晶 `60..220` 枚 70% 星河弧带聚簇（严控 `<0.020*baseR` ~25% 冷钻微棱镜，否决大块彩色糖纸）、3D 棱晶 `12..26` 块；⑤ 宏阔烟涡 `14..22` 片 + 新增 `u=0.56..0.84` 终末外扩震波环；⑥ 强化 2D 刀镡虹彩衍射环与 3D 起爆 Bloom 衔接。

## 影响
- 修改：`tools/native/yamato_combat.cpp`、`tools/native/yamato_renderer.cpp`；同步产出 `dist/msacm32.dll`、`release/DL1-DMC5-Yamato-v0.1.0.zip` 与游戏根目录 `msacm32.dll`。

## 证据
- 离线 `D3DCompile`（`d3dcompiler_47.dll`，`verify_hlsl_r11.py`）：`passed_clean=20/20, warnings=0, errors=0`；`g++ -fsyntax-only -Wall -Wextra`：`yamato_renderer.cpp` 零警告、`yamato_combat.cpp` L1911/L1940 零新增警告。
- 部署校验：`dist/msacm32.dll` == 游戏目录 `msacm32.dll`（`509,952 B`，`SHA256=FA5F73FB8AA1D67A96E45D864587187DF37D7D0984E142C71D4370E7E0DCB5C9`）；`yamato_patcher.exe --status` `8/8 [PATCHED]`；`PROC_DL=0`、`EnableTestPresetPlayback=0`（按要求未启实机，画面观感待用户进游戏验收）。

## 回滚
还原 `yamato_combat.cpp`（L1911/L1940）与 `yamato_renderer.cpp` 至 Round 11（`SHA256=67DCE9D3...`）并重跑 `tools/native/build_plugin.ps1` 与 `install.ps1`。
