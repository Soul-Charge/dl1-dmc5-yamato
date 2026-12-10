# 2026-12-10 修复阎魔刀刀柄白色绑带变黑（ALBM Alpha 预乘与 is_cord 误判）

- **问题**：游戏中阎魔刀刀柄绑带呈黑色，而 DMC5 原版及提取素材 `wp03_000_ALBM.png` 中该区域实为象牙白色丝绸（峰值 RGB `252/247/247`）。
- **根因**：RE Engine `ALBM` 以 Alpha 通道存 Metallic，非金属丝绸绑带 `Alpha=0`（占比 `95.6%`）；`build_yamato_textures.py` 直接调用 Pillow `RGBA.resize(Image.LANCZOS)` 触发内部 Alpha 预乘，将非金属 RGB 均值从 `[93.9, 85.5, 78.3]` 抹零为 `[3.1, 3.1, 3.0]`。同时原脚本将右上角 `wp03_001`（金色雕花目贯）误判为 `is_cord` 丝绸绑带并压低其高光。
- **决策**：
  1. 在 `tools/tex/build_yamato_textures.py` 新增 `load_rgba_resize_no_premul()`，将 `RGB` 与 `A` 拆分后独立 `LANCZOS` 缩放再合并，应用于全部 6 张 `ALBM/NRMR/ATOS` 贴图；否决「保留 RGBA 缩放再靠阈值提亮」（无法还原已清零的编织纹理）。
  2. 移除针对 `wp03_001` 的 `is_cord` 覆写，让金饰恢复正常金属/高光逻辑；真正的白色绑带在 `wp03_000` 非金属区自动走 `dielectric_rgb` 路径。
- **影响**：`tools/tex/build_yamato_textures.py`，及重新构建的 `build/tex/` 与 `dist/dmc5_yamato_assets.ymtp`（未直接改动游戏目录）。
- **验证**：已重跑 `python tools/tex/build_yamato_textures.py`，目视核验 `build/tex/previews/dmc5_yamato_dif_rgb.png` 白色柄卷纹理完整恢复；并运行 `python tools/patcher/build_ymtp_bundle.py --run-sandbox-test`。
- **回滚**：`git revert` 本次提交并重跑 `build_yamato_textures.py` 与 `build_ymtp_bundle.py`。
