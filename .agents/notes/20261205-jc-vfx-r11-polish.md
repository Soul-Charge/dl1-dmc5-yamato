# Round 11 次元斩（JC / JJC）特效精细化重构决策记录

## 问题
R6–R9 虽压制了早期彩纸与线框铁笼，但与 DMC5 序列帧 2.2x 显微对照暴露 7 处粗糙点：球体硬切灰圆肥皂泡边且前段过早黑化、`Push3DPiercingSlash` 2 顶点硬边黑蓝描边塑料括号、未启用原厂 `light_ring_0009` 与 `light_lens_0002`、`light_lens_0042` 被压成 7.8:1 扁条、`electrical_0001` 细胞灰晕叠糊球面、微晶缩至亚像素隐形而 `PS_Shard` 被压暗成黑炭块、后段塌缩烟涡过淡。

## 决策与否决理由
- **球壳前亮后暗与柔边裂网（`PS_JcSphere`）**：`baseEdgeSoft` 提至 `0.34/0.38->0.68`，用斜切双侧掠光冷晶高光替代灰圈与全环彩虹；`u<=0.40` 严禁暗压并注入体积冰青-白光雾，`u>0.40` 收束深靛黑奇点核；`glass_0000` 用 `smoothstep(0.10,0.22,r)` 屏蔽中心弹孔、双层错角保留蛛网裂纹。否决继续叠加全环余弦彩虹（实测显脏像肥皂泡）。
- **原厂光弧贴图 + 4 顶点柔边细刀丝（`PS_Tex3D` / `BuildSphereLocalVfx`）**：实现 `Push3DSoftSlashRibbon` / `Push3DSoftFilament` 消除多边形硬边并绘制球内 `7..18` 道 1~2px 交切细刀丝与 `28..48` 根初段放射丝；启用 `VFX_LIGHT_RING_0009`（`1:1` 三维斜切圆面 + 前 2 道 `Mode 3` 暗影衬底）、恢复 `VFX_LIGHT_LENS_0042` 正常纵横比、补齐 `VFX_LIGHT_LENS_0002` 刀镡与双错角球周衍射环（60% 冷白收敛防条形码粗齿）。
- **电弧提锐与碎晶透明化**：`electrical_0001` 裁除 `<0.16` 灰晕并提白芯、缩至 `0.20..0.36*baseR`；`crystal_0001/0000` 放大至 `0.016..0.036*baseR`；`PS_Shard` 保留 `76%..90%` 冰青折光与双面高光；`smoke_0002` 增至 `10..14` 片深靛涡流。

## 影响
- 修改：`tools/native/yamato_renderer.cpp`；重编同步：`dist/msacm32.dll`、`release/DL1-DMC5-Yamato-v0.1.0.zip` 与游戏目录 `msacm32.dll`（未改 `yamato_combat.cpp`、刀鞘、动画与 `.ymtp`）。

## 证据
- 离线 `D3DCompile`（`d3dcompiler_47.dll`，`temp/20261204-jc-compare/vfx_audit/verify_hlsl_r11.py`）：`passed_clean=20/20, warnings=0, errors=0`；`g++ -fsyntax-only -Wall -Wextra` 退出码 `0`（零警告）。
- 构建部署：`dist/msacm32.dll`（`500,224 B`，`SHA256=67DCE9D375BD64B25291AEEEAE4D4077634BEBB0E94579DFFAF2703C76251D2A`）与游戏目录一致；`yamato_patcher.exe --status` `8/8 [PATCHED]`；`PROC_DL=0`、`EnableTestPresetPlayback=0`（按要求未跑实机，实机观感待进游戏核验）。

## 回滚
还原 `tools/native/yamato_renderer.cpp` 至 Round 10 版本并重跑 `tools/native/build_plugin.ps1` 及 `install.ps1`。
