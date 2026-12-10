# 2026-12-10 移除次元斩黑夜硬边蓝色暗角框

- **问题**：黑夜释放次元斩（JC/JJC）时，屏幕四周出现上下 12%、左右 14% 的硬边蓝灰矩形框。根因是 `yamato_renderer.cpp` `Build2DVfxFlares()` 用 4 条无渐变 `PushSkewQuad2D` 纯色矩形以普通 Alpha 混合叠加 `rgb(0.02, 0.05, 0.10)`，且 `PS_2D` 未做 sRGB 线性化，在夜间暗背景下反而提亮并显出明显蓝框。
- **决策**：采用方案 A，直接移除 `Build2DVfxFlares()` 第 1 段的 4 个硬边暗角矩形，保留 `snap.jcBurstVignette` 状态字段不动以免影响快照结构。
- **否决选项**：方案 B（改写为全屏径向柔边压暗 Shader）增加额外后处理复杂度，而当前 JC 已有独立 3D 球体与 GrabPass 扭曲视觉，无需额外屏边暗角。
- **影响**：仅修改 `tools/native/yamato_renderer.cpp`（移除 10 行绘制代码），无接口或配置变更。
- **证据**：`powershell -ExecutionPolicy Bypass -File tools/native/build_plugin.ps1` → `[OK] Built dist\msacm32.dll (1025536 bytes)`；游戏内黑夜表现待人工验收。
- **回滚**：`git revert <commit>` 即可恢复 4 条 `PushSkewQuad2D` 绘制。
