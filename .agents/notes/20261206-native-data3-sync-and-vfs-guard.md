# 2026-12-06 决策：消除 DLMM 热重启挂载竞态（原生 Data3/DataCn 同步 + VFS 警报）

## 问题
- `dsound.dll!DllMain` 起异步 `Sleep(1)` 线程轮询 `gamedll_x64_rwdi.dll` 并 Hook `engine!InitializeGameScript`，热重启时易错过 ~30–56ms 窗口导致 11 个 `.pak` 全未挂载，进档清空阎魔刀 / 高频刀 / 高频村雨且 `inv.give` 报 `GiveItem returned null`。

## 决策与否决理由
- **方案 A1（原生零竞态挂载）**：新增 `tools/scripts/sync_native_data3.py`（`--dry-run` / `--apply` / `--restore`），融合 `mods/mods.ini` 全部 11 包产出 23 个全小写脚本/UI 条目入原生 `DW/Data3.pak`，并将 `common_texts_all.bin` 注入 `DW/DataCn.pak`（因 VFS 优先级 `DataCn.pak > Data3.pak`，单独放 `Data3.pak` 会被原版中文包覆盖），置 `mods/dlmm_config.ini` `EnableMod = 0`；三处原文件首次自动无损备份且重复 `--apply` 基于备份幂等重建。否决仅删 `EnableOverlay`（竞态在 `DLMM::Initialize` 更早发生）与改写 DLMM `dsound.dll`（闭源脆弱）。
- **方案 C（主菜单防毁档警报）**：`engine_types.h` + `yamato_combat.cpp` 经 PE 导出实核绑定 `filesystem_x64_rwdi.dll!?exists@fs@@YA_NPEBD@Z`（自带 VFS 互斥锁，绝不在 `DllMain` 调），待 `hooksReady && >=2.5s && (menuState>=1 || liveHasPlayer)` 探测 `dmc5_snd_groups.scr` 与（加载 `avifil32.dll` 时）`mgrr_snd_groups.scr`；`yamato_renderer.cpp` Pass 2C 不受 `gameplayOk` 遮蔽，缺失时在主菜单顶部渲染高对比红字横幅阻止误读档。

## 影响
- `tools/native/engine_types.h`、`tools/native/yamato_combat.cpp`、`tools/native/yamato_renderer.cpp`、`tools/scripts/sync_native_data3.py`。

## 证据
- `filesystem_x64_rwdi.dll` `objdump`/PE 导出实核 `RVA 0x14020` PASS；`py_compile` & `sync_native_data3.py --dry-run` PASS；`build_plugin.ps1` → `dist/msacm32.dll` (`736,256 B`, SHA-256 `492c9b32...`) PASS；实机 `--apply` 落盘回读二次校验 `[APPLY + DISK VERIFY PASS]`、`--dry-run` 幂等 PASS；`common_meshes_PC.rpack` `idx=5223` 静态塑料椅与 `yamato_progression.ini` / `dmc5_yamato.ini` 零变更均核验 PASS。实机重启与塔楼验收待用户验证。

## 回滚
- 代码：`git -C f:\DL1-ModDev\mods\dl1-dmc5-yamato revert HEAD`；游戏目录：`python tools/scripts/sync_native_data3.py --restore`。
