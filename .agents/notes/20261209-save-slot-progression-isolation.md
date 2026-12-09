# 2026-12-09 阎魔刀升级与魔魂石进度存档级隔离

- **问题**：原有升级等级、技能解锁与红/紫魔魂石持久化在全局单文件 `mods\DMC5_Yamato\yamato_progression.ini`，且仅在 DLL 启动时读取一次，不同存档槽位共用同一份进度。
- **决策**：
  - 引擎侧当前存档识别：通过 `ChainDetour64` 挂钩 `SessionDI::LoadSavedGameState (0x004BF430)`（15B 无 RIP 相对指令）捕获读档参数为最高优先级，依次兜底 `g_SgManager (0x01C16378) + 0x10 / +0x48` 与 `gGame + 0x50 + 0x1C0 (LastUsedSave)`，规范化为 `save_key`（如 `save_coop_0`）。
  - 进度文件改为 `mods\DMC5_Yamato\saves\<save_key>.ini`，按用户要求直接丢弃旧全局 `yamato_progression.ini`（不再读写）。
  - 局内帧循环监测 `save_key` 变更自动 Flush 旧档、切档加载、重置 HUD 瞬态增量并同步 clamp DT 能量上限；退回主菜单（`EMenuState == 2`）立即 Flush 并解绑，未绑定时所有写盘与修改均保护性忽略。
- **否决选项**：仅 Hook `fs::open` 监听 `.sav` 打开——主菜单列举存档槽位列表时也会打开所有 `.sav` 读文件头，极易误判当前活动槽位。
- **影响文件**：`tools/native/yamato_progression.h`、`tools/native/yamato_progression.cpp`、`tools/native/yamato_combat.cpp`、`tools/native/yamato_upgrade_ui.cpp`、`dist/msacm32.dll`。
- **验证**：`powershell -ExecutionPolicy Bypass -File tools/native/build_plugin.ps1` → `[OK] Built dist\msacm32.dll (892416 bytes)`；已同步部署至游戏目录，待实机双存档切档验收。
- **回滚**：切回 `main` 分支或回退本分支检查点提交即可恢复旧实现。
