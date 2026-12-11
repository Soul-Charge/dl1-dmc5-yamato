# 20261211 修复卸载脚本容器兜底与残留问题

- **问题**：卸载脚本 `uninstall.ps1` 仅查找 `*.backup-pre-yamato`（缺失时静默跳过并误报成功），`dmc5_yamato.ini` 仅复制未移出，且 `msacm32.dll.backup-pre-yamato` 为旧版阎魔刀 DLL 时会被误还原回根目录。
- **决策**：
  - 8 个游戏容器改为 `*.backup-pre-yamato` 优先（Move）→ `*.backup-vanilla` 兜底（Copy，保留原版备份）→ 两者皆无则 `[WARN]` 告警并禁止打印「干净移除」。
  - `msacm32.dll.backup-pre-yamato` 还原前先以 ISO-8859-1 只读检索 `dmc5_yamato.ini` 特征串，命中则归档不还原。
  - `dmc5_yamato.ini` 改为 `Move-Item` 归档，根目录不再残留。
- **影响**：`tools/patcher/templates/uninstall.ps1` 及新打包的 `release/DL1_DMC5_Yamato_v0.6.4`。
- **证据**：UTF-8 BOM (`EF BB BF`) 与 PowerShell AST 解析 0 错；`Test-BinaryContainsAscii` 实测 `dist/msacm32.dll`→True、`System32\msacm32.dll`→False；`make_release_bundle.py --version 0.6.4` 退出码 0。
- **回滚**：`git revert` 对应提交并重跑 `make_release_bundle.py`。
