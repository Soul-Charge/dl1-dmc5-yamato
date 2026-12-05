# 2026-12-05 — 清理阎魔刀锻造蓝图并保留旧存档隐藏兼容桩

- **问题**：用户决定彻底弃用阎魔刀初始锻造/魔力共鸣蓝图，改为后续通过「白色塑料椅 + 旁置阎魔刀」世界探索彩蛋获取，同时要求已有旧存档（曾持有 `Craftplan_DMC5_Yamato` / `Craftplan_DMC5_Yamato_Resonance`）100% 安全读档零崩溃，且不在游戏内再看到残留蓝图。
- **决策与否决理由**：
  - **选定方案（脚本隐藏兼容桩 + 原生进图静默清理双保险）**：
    1. 移除 `default_player_setup.scr` 中开局发放两张蓝图的注入，并主动剥离前置 overlay 中可能残留的同款条目；
    2. 在 `patches/yamato_items_snippet.scr` 中移除 `OwnedAtStart()`、改为 `Visibility(false)` 的隐藏旧档兼容桩，保留 `UniqueSaveID(12011/12012)` 与 `validitemids.scr` 的 `3215/3216`（同时完整保留 `3210 DMC5_Yamato` 本体与快捷栏越界防崩补丁）；
    3. 在 `tools/native/yamato_combat.cpp` 进图大世界后通过 `MaybePurgeLegacyYamatoCraftplans`（两段式：入图即扫 + 2s 后复检）枚举 `InventoryContainerDI (player + 0x938)` 全部 10 类子容器并调用 `vtable[+0x48] RemoveItem(inv, item, 0)` 静默移除旧档残留蓝图，不触碰 `DMC5_Yamato` 武器本体与其他模组蓝图。
  - **否决方案**：① 直接从 `inventory_special.scr` 与 `validitemids.scr` 硬删 ID 3215/3216（存在已解锁蓝图的旧存档反序列化崩溃风险）；② 仅做离线 `.sav` 修改（无法自动覆盖多槽位存档且受 Steam 云同步干扰）。
- **受影响文件**：
  - `patches/yamato_items_snippet.scr`
  - `tools/scripts/build_coexist_pak.py`
  - `tools/patcher/templates/install.ps1`（复验 UTF-8 BOM `EF BB BF`）
  - `tools/patcher/templates/README_INSTALL.txt`、`tools/patcher/templates/README_EN.txt`
  - `tools/native/yamato_combat.cpp`
  - 重新生成 `dist/msacm32.dll`、`dist/DMC5_Yamato*.pak`、`dist/Data3_*.pak` 及 `release/DL1-DMC5-Yamato-v0.1.0.zip`
- **验证证据**：
  - `build_plugin.ps1` 编译 `dist/msacm32.dll` 成功（514,048 B），PE 导入表仅含系统 DLL（`KERNEL32/msvcrt/USER32/GDI32/WINMM`）；
  - `build_coexist_pak.py` 独立版与共存版均 `verify_pak.py 8/8 PASS`，断言 `default_player_setup.scr` 零蓝图发放、`inventory_special.scr` 含隐藏兼容桩且无 `OwnedAtStart()`、`validitemids.scr` 保留 `3210/3215/3216` 且保留 MGRR 共存项；
  - `make_release_bundle.py --version 0.1.0` 打包与 `.ps1` BOM / `.bat` ASCII 断言全通过；
  - **未跑项**：尚未进游戏实机读旧存档验 `Legacy blueprint cleanup` 日志与蓝图页实拍（待用户找完塑料椅坐标/允许部署后实测）。
- **回滚**：`git checkout -- patches/yamato_items_snippet.scr tools/scripts/build_coexist_pak.py tools/patcher/templates/ tools/native/yamato_combat.cpp` 后重跑 `build_plugin.ps1`、`build_coexist_pak.py` 与 `make_release_bundle.py`。
