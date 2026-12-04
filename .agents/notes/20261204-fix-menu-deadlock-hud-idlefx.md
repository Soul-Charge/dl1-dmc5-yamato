# 2026-12-04 修复菜单状态死锁、DT HUD 布局与待机半环 FX

## 问题
- 实机 T04/T05/T06/T08/T14 全部零响应：`Hook_UICursor_BaseHide` 错挂在 `??_7IUICursor@@6B@` 槽 140（`+0x460` = `OnInit@IUIScreen`，仅读档触发一次），真正的 `IUIScreen::Show`/`Hide` 在主虚表 `??_7IUICursor@@6BCRTTIObject@@@`（`+0x68`）槽 139/140，导致 `uiMenuActive` 进主菜单后永久卡 `true`，阻塞全部 LMB/RMB 派发。
- T03 实机 3 项视觉缺陷：DT 条 `baseY=86` 与左上角等级/血条重叠；背包/菜单界面未隐藏 DT 条；`tricky_weapons.scr` 注入 `ForcePostHitFx("dmc5_yamato_idle_aura_seq.fx")` 导致待机持续刷出巨型蓝白半环。
- 顺带落实 verifier #14 两项加固：`g_inTick` 改 `std::atomic<bool>` + RAII、`Hook_CraftItem` 日志加 `pName->len >= 21` 保护。

## 决策与否决理由
- **菜单状态三保险**（选定）：改挂 `??_7IUICursor@@6BCRTTIObject@@@` 槽 139/140/154/155/156，并在 `TickCombatFrame` 轮询 `IUIElement::IsVisible(g_uiCursorInst)`，叠加 `Hook_WMC_OnAction`/`Hook_WTC_OnAction` 实机动作兜底清零。否决仅靠动作兜底（菜单中仍会误画 DT 条）。
- **DT 条坐标与显隐**（选定）：`yamato_renderer.cpp` 下移至 `baseX=60, baseY=138`（位于 `+16` 医疗包下方约 19px），DT/鞘闪/锁定环受 `!g_state.uiMenuActive` 门控。
- **待机半环 FX**（选定）：从 `build_coexist_pak.py` 与两份 `install.ps1` 移除 `tricky_weapons.scr` 注入，既消半环又避免覆盖 MGRR/原版。否决重打包 `.ymtp`（无必要且增加风险）。

## 影响
- `tools/native/yamato_combat.cpp`、`tools/native/yamato_renderer.cpp`
- `tools/scripts/build_coexist_pak.py`、`tools/patcher/templates/install.ps1`、`release/DL1_DMC5_Yamato_v0.1.0/installer/install.ps1`
- `dist/{msacm32.dll,DMC5_Yamato*.pak}`、`release/DL1_DMC5_Yamato_v0.1.0/installer/files/{msacm32.dll,DMC5_Yamato*.pak}`

## 证据
- `objdump` 实证 `IUICursor::ShowScreen(0xA6890)`/`HideScreen(0xA68A0)`/`IUIElement::SetVisible(0x56CBD0)` 均跳 `[vtbl+0x458/+0x460]`，且 `??_7IUICursor@@6BCRTTIObject@@@`（`0x81EED0`）偏移 `0x458/0x460` 对应 `IUIScreen::Show(0xA6B00)`/`Hide(0xA6B40)`。
- `build_plugin.ps1` 零警告编出 `dist/msacm32.dll`（320,000 B）；两份 `install.ps1` 均保留 UTF-8 BOM（`EF BB BF`）；`build_coexist_pak.py` 产出的 standalone 与 coexist pak 均通过 `verify_pak.py` 8/8 检查。

## 回滚
- `git checkout -- tools/native/yamato_combat.cpp tools/native/yamato_renderer.cpp tools/scripts/build_coexist_pak.py tools/patcher/templates/install.ps1 release/DL1_DMC5_Yamato_v0.1.0/installer/install.ps1` 并重新运行构建脚本。
