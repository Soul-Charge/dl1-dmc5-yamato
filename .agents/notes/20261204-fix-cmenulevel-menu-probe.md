# 2026-12-04 菜单检测改直读 CMenuLevel 单例

## 问题
- 实机复测（#23）证实主菜单的 `IUICursor` 实例在进入大世界后本地 `IsVisible` 字节仍保持 `1`，导致 `IUIElement::IsVisible` 轮询在大世界持续把 `uiMenuActive` 翻回 `OPEN`，阻塞全部输入并误隐藏 DT 条。
- 同时发现 `Hook_WTC_OnAction` 拦截了非投掷动作 `0xB`。

## 决策与否决理由
- **直读 `CMenuLevel` 单例（选定）**：移除全部 `IUICursor` 虚表 hook 与 `IUIElement::IsVisible` 轮询；改在 `QueryLiveGameMenuActive()` 中直接只读 `gamedll+0x01C16470`（`CMenuLevel*`）的 `+0xA98`（`m_activeMenuScreenId`）与 `+0xAA0`（`m_overlayMenuScreenId`），任一 `>= 0` 即菜单打开，大世界双 `-1` 即关闭。`yamato_renderer.cpp` 调 `YamatoCombat::IsGameMenuOpen()` 直读，单人暂停冻结动画线程时也能 0 延迟隐藏/恢复 DT 条。否决继续修补 `IUICursor`（多 `ILevel` 实例易残留脏状态，且会额外触碰公共虚表）。
- **`Hook_WTC_OnAction` 精确白名单拦截（选定）**：仅拦截 `WTC::OnAction` 实际处理的投掷/瞄准动作（`0xAB/0xAC/0xDA/0xF1/0x11E` 及 `0x12/0x21/0x8B/0x114`），放行无关动作（如 `0xB`）。
- 同步将未追踪目录 `build-coexist/` 移入工作区 `Trash/build-coexist-20261204`。

## 影响
- `tools/native/yamato_combat.h`、`tools/native/yamato_combat.cpp`、`tools/native/yamato_renderer.cpp`
- `dist/msacm32.dll`、`release/DL1_DMC5_Yamato_v0.1.0/installer/files/msacm32.dll`

## 证据
- `gamedll_x64_rwdi.dll` 反汇编实证：`CMenuLevel` 构造（`0x11FB84C`）与关菜单（`0x11FBA5D`/`0x11FC35B`/`0x1201FDB`/`0x7D574B`）将 `+0xA98`/`+0xAA0` 置 `-1`，开主菜单/暂停/背包（`MenuInventory.xui` `0x7D205D`）/图纸等界面写 `>= 0`（`0x1201BA3`/`0x7D564A`），引擎自身在 `0x11FD411`/`0x11FD7A6` 亦以 `[rcx+0xA98] == -1` 判定返回大世界。
- `build_plugin.ps1` 零警告编出并双端 SHA256 校验一致。

## 回滚
- `git checkout -- tools/native/yamato_combat.h tools/native/yamato_combat.cpp tools/native/yamato_renderer.cpp` 并重跑 `build_plugin.ps1`。
