# 20261210 重调蓝魔魂石 10 阶陡峭成长曲线（120 / 200 / 320）

- **问题**：原蓝魔魂石 10 阶最大生命扩容三档总计偏低（25 / 42 / 76），中后期成长过快。
- **决策**：
  - 更新 `tools/native/yamato_progression.h` 中 `kBlueExpandCost` 与 `kBluePresetTotalCost` 为 120 / 200 / 320 三档陡峭曲线（耐玩默认档 `1, 2, 4, 8, 12, 18, 25, 32, 42, 56`）。
  - `yamato_upgrade_ui.cpp` 已动态调用 `GetBluePresetTotalCost(activePreset)` 与 `kBlueExpandCost[activePreset][t]`，无需硬编码修改；同步更新 `configure_mod.ps1`、`install.ps1`（均维持 UTF-8 BOM）与 `docs/INSTALL.md` 中的三档文案。
  - **否决**：不修改已购存档的 `BlueTierPaid0..9` 退款逻辑，维持按历史实付精确返还、不回退已购阶位。
- **影响**：`tools/native/yamato_progression.h`、`tools/patcher/templates/configure_mod.ps1`、`tools/patcher/templates/install.ps1`、`docs/INSTALL.md`。
- **证据**：`powershell -ExecutionPolicy Bypass -File tools/native/build_plugin.ps1` → 退出码 0，生成 `dist/msacm32.dll`（1,029,120 B）；`.ps1` 首三字节均为 `EF BB BF` 且 AST 解析 0 错。待部署至游戏目录后实机进升级 UI 验收。
- **回滚**：`git revert` 对应提交或切回 `v0.6.3` 后重编 `build_plugin.ps1`。
