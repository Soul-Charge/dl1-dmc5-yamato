# 2026-12-01 DMC5 阎魔刀与幻影剑一期架构与多模组共存决策

- **问题**：在已装有高频刀（`avifil32.dll`）、伤害数字（`winmm.dll`）、安全区动刀（`msvfw32.dll`）及 9 个 DLMM `.pak` 的环境中，实装零手感打架的居合/三连完美次元斩、全五式幻影剑与 DMC5 双层弧段血量锁定环，且支持独立无损卸载。
- **决策与否决理由**：
  1. 选空闲代理槽 `msacm32.dll` + `ChainDetour64` 原子串联已有 `FF 25` 跳板（延时 `1350ms` 挂载）；否决覆盖 `avifil32.dll` 或二次拆解已 Hook 函数指令，根除多 DLL 抢序崩溃。
  2. 挂钩 `WMC::OnAction` 与 `WTC::OnAction` 100% 截断原版轻/重击与右键瞄准，由 C++ 双槽（`10/11`）乒乓状态机驱动居合、并行蓄力完美次元斩与纳刀回魔；否决保留原版轻击，避免左键蓄力被原版普攻抢跑。
  3. 幻影剑走 DX11 `Hook_Present` 3D 渲染 + 引擎 `Raytest` 遮挡 + `ApplyShockwaveHit` 双通道垂直挑飞 / `SetDontApplyAnim` 定身（固定伤害）；否决生成实体投掷物，避免刷满地可拾取垃圾武器。
  4. 容器采用 `yamato_patcher.exe` + `.backup-pre-yamato` 增量叠注，DLMM 采用 `install.ps1` 纯 `.NET` 动态合并前置 `.pak` 与 `common_texts_all.bin`；否决静态覆盖 `mods.ini` 末位导致前置模组脚本丢失。
- **影响**：新增 `tools/native/*`、`tools/patcher/*`、`tools/{dmc5_extract,msh,tex,fx,ui,scripts}/*`、`patches/*`。
- **证据**：`build_plugin.ps1` 零警告产出 `dist/msacm32.dll`（314,880 B，42 项导出）；`build_ymtp_bundle.py --run-sandbox-test` 对含高频刀的真实容器完成叠注、幂等重装与逐字节 SHA-256 还原验证通过；实机运行待用户批准工作区外写入后执行。
- **回滚**：运行发布包内 `Uninstall_Mod.bat`（调 `yamato_patcher.exe --uninstall` 还原 `.backup-pre-yamato` 并归档 `msacm32.dll`），或仓库内 `git revert` 初始提交。
