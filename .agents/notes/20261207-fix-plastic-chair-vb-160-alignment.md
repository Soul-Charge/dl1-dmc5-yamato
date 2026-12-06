# 2026-12-07 修复塔楼白色塑料椅隐身（rpack 0xF0 顶点段 160 字节对齐）

## 问题
塔楼天台 `dmc5_plastic_chair.msh` 碰撞体正常（角色可站立于座面 `+43.8cm` 处，`chairAlive=1, drift=0.0000m`），但渲染 0 像素、0 阴影；实机 2×2 二分验证：换回 `v0.2.0` 的 `msacm32.dll` 仍隐身，换回 `v0.2.0` 的 `common_meshes_PC.rpack` 后立即清晰可见。

## 根因与决策
- 原版 `common_meshes_PC.rpack`（5,215 网格）与 `weapons_PC.rpack`（545 网格）的顶点段 `Section 0xF0`（Part3）所有偏移与块大小 GCD 均为 **160 字节**（`LCM(20, 32)`），用于同一 mega-VB 同时兼容 stride=20 静态道具与 stride=32 武器网格。
- 此前 `yamato_patcher.cpp` 与 `rpack.py` 仅推断 `{32, 16, 8, 4}` 对齐；`v0.2.0` 时 `dmc5_plastic_chair` 恰因前序偏移凑整落在 `%20==0` 处（且仅在装有 MGRR 时凑巧生效，纯原版主机亦会隐身）；插入 `dmc5_yamato_scabbard` 后其 Part3 偏移移至 `233,267,552`（`%20==12`），导致 GPU 顶点读取全部错位隐身。
- **决策**：在 `yamato_patcher.cpp` 与 `rpack.py` 中对 `secTypeId == 0xF0` 强制使用 **160 字节**对齐，并在 `check_rp6_state` 增加 `(e.data_offset % 160u) != 0u` 检测触发旧包自动升级；`build_shrine_assets.py` 将 Part3 补零至 160B 倍数并还原 `e99a65b` 完整碰撞头；`build_ymtp_bundle.py` 沙盒验收新增 `% 160 == 0` 硬断言；`yamato_shrine.cpp` 清理临时 4 槽位诊断探针。
- **否决选项**：仅调换 `dmc5_plastic_chair` 与 `dmc5_yamato_scabbard` 顺序（对不同前置 Mod 偏移仍会随机失效）；重写为 stride=32 载体（未根除 `0xF0` 打包器缺陷）。

## 影响文件
- `tools/patcher/yamato_patcher.cpp`、`tools/patcher/build_ymtp_bundle.py`、`tools/rp6/rpack.py`
- `tools/msh/build_shrine_assets.py`、`tools/native/yamato_shrine.cpp`

## 验证证据
- `build_patcher.ps1` (`-Wall -Wextra -Werror`) + `build_plugin.ps1`（`msacm32.dll` `738,816 B`，PE 导出 `42/42`）均 0 错。
- `build_ymtp_bundle.py --run-sandbox-test` `[SANDBOX PASS]`；实机 4 个新增网格 `Part3 % 160 == 0` 且 MGRR 共存、`--status rc=0`。
- 实机连续 **5/5 次冷重启**（`slums -> slums_interior` 天台落地）：每次塑料椅与实时阴影、1P 刀鞘均清晰可见，`VfsMountCheck=1/1/1`，`PostSpawnCheck drift=0.0000m`，0 崩溃转储。

## 回滚
`git -C mods/dl1-dmc5-yamato revert <commit>` 后重新执行 `build_patcher.ps1`、`build_plugin.ps1` 与 `build_ymtp_bundle.py` 即可回退。
