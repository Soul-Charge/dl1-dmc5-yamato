# 2026-12-07 决策：修复 VFS 守卫误判系统 `System32\avifil32.dll` 的假阳性警报

## 问题
- `yamato_combat.cpp` 的主菜单防毁档 VFS 守卫使用 `GetModuleHandleA("avifil32.dll") != nullptr` 判定是否安装了旧完整版高频刀；但游戏原版 `engine_x64_rwdi.dll` 本身静态引用 Windows 系统 `C:\Windows\System32\avifil32.dll`，导致所有未装完整版高频刀的玩家（含纯单装阎魔刀或改用中式弯刀分支版）均恒触发顶部红字假阳性警报。

## 决策与否决理由
- **新增 `IsLocalMgrrProxyDllLoaded()`（Unicode 路径双路比对）**：读取主进程 `DyingLightGame.exe` 所在目录 `exeDir`（归一化分隔符并剥离 `\\?\`），先用 `GetModuleHandleW((exeDir + L"\\avifil32.dll").c_str())` 精确按完整路径检测本地代理是否已加载，再以 `GetModuleHandleW(L"avifil32.dll")` + `GetModuleFileNameW` 目录与 `exeDir` 的 `_wcsicmp` 比对兜底。
- 否决仅检查磁盘 `GetFileAttributesW(<GameRoot>\avifil32.dll)`（若文件存在但未实际加载会失准），亦否决彻底删除高频刀守卫（共存用户仍需防止 DLMM 漏挂导致旧高频刀清档）。

## 影响
- `tools/native/yamato_combat.cpp`、`tools/native/engine_types.h`、`dist/msacm32.dll`（未入库构建产物）。

## 证据
- `pwsh -NoProfile -File tools/native/build_plugin.ps1` → `[OK] Built dist\msacm32.dll (740864 bytes)`，SHA-256 `774EED85381C877943017477385A752E92783E4DAC61F4D7BD6A480DC5458108`。
- 部署至 `G:\SteamLibrary\steamapps\common\Dying Light\msacm32.dll` 后实机冷启至主菜单停留 >11s：`mods\DMC5_Yamato\dmc5_yamato.log` 输出 `VfsMountCheck: yamatoMounted=1 mgrrLoaded=0 mgrrMounted=0`，主菜单 OCR 与目视核验顶部红字横幅消失。

## 回滚
- 代码：`git -C f:\DL1-ModDev\mods\dl1-dmc5-yamato revert <commit>`；运行环境：从 `F:\DL1-ModDev\Trash\yamato-msacm32-before-vfsfix-20261207\msacm32.dll` 还原。
