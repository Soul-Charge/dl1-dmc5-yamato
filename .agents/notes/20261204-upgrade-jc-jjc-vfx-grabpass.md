# 2026-12-04 升级次元斩与完美次元斩 VFX：DMC5 原生资源、DX11 GrabPass 折射与 4 轮实机精修

## 问题
1. Phase 1 次元斩仅靠程序化三角带绘制，缺乏 DMC5 实机（`1.A`）的凸透镜玻璃气泡折射、RGB 棱镜色散、Capcom 彩虹衍射梳、微晶星尘与暗墨黑洞坍缩烟雾。
2. 第 1 轮实机测试暴露 `R8G8B8A8_UNORM_SRGB`（`fmt=29`）后备缓冲双重 Gamma（亮环吹爆成白圈、暗烟洗白成浅灰）与 `light_ring_0009` 实际环径仅为贴图 `73%` 导致斩痕缩入球内；第 2 轮实机抓出 `GetBatchVerts` 跨 `push_back` 保存 `std::vector` 引用触发扩容悬空闪退。

## 决策与否决理由
- **原生资产解包与 `YFX1` 打包**：`tools/dmc5_extract/extract_vfx_assets.py` 从 `re_chunk_000.pak` 解包 6 网格 + 16 无损贴图，打包 10 贴图 + `jc_prim_sphere`（3,719 顶 / 21,240 索）为 `dist/yamato_vfx_gpu.bin`（`3,045,280 B`）。
- **DX11 GrabPass + sRGB 线性校准 + 6 模式着色器**：`yamato_renderer.cpp` 启用条件式 BackBuffer 拷贝（兼容 MSAA Resolve 与 `_TYPELESS`）、自动探测 `g_rtvIsSrgb` 并在 `PS_JcSphere`/`PS_Tex3D` 内做 `sRGB->Linear` 校准；新增 `Mode 5` 单次采样式极细白刃 RGB 棱镜斩弧、`Mode 2` 内径掏空彩虹衍射梳与 `Mode 3` 半透明絮状暗墨烟雾；所有批次访问改为索引式 `GetBatchIdx` 根除悬空引用。
- **4 轮实机闭环视觉校准（借助 `dl1-agent-debug`）**：将 3D 斩面倾角扩至 `48°–78°` 消除平面圆胎感；将坍缩烟雾与黑珍珠眼调至中点密度（`0.58–0.68`，保留絮状层次与背景透射）；视觉球径按 `0.80–0.85×` 对齐 DMC5 人物身高比与 `52° FOV` 取景框（不改战斗命中判定半径）。暂不打发布 ZIP（待用户认可）。

## 影响
- 新增：`research/20261204-dmc5-jc-jce-live-capture-spec.md`、`tools/dmc5_extract/extract_vfx_assets.py`、`dist/yamato_vfx_gpu.bin`
- 修改：`tools/native/{config.h,engine_types.h,yamato_combat.cpp,yamato_renderer.cpp}`、`tools/patcher/{make_release_bundle.py,templates/install.ps1}`
- 实机部署：`G:\SteamLibrary\steamapps\common\Dying Light\{msacm32.dll,mods\DMC5_Yamato\yamato_vfx_gpu.bin}`

## 证据
- `build_plugin.ps1` 零警告产出 `dist/msacm32.dll`（`383,488 B`，SHA-256 `C3CC1BB3...`）；`d3dcompiler_47.dll` 严格模式 10/10 HLSL 零警告零错误。
- `dl1-agent-debug` + `game-debug-mcp` 4 轮实机 1080p60 录制验收通过：普通 JC、完美 JJC #1、三连完美 JJC 终结技（`#1 -> #2 -> #3`）与第三人称环拍对敌（`clipW=9.09`）全零崩溃，逐阶段对比图已投递 `review-inbox`。

## 回滚
- `git checkout -- tools/native/ tools/patcher/` 后重编 `build_plugin.ps1`；游戏目录删除 `mods\DMC5_Yamato\yamato_vfx_gpu.bin` 并还原旧版 `msacm32.dll`。
