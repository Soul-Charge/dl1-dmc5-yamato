# AGENTS.md — dl1-dmc5-yamato 模组守则

> 继承全局规则（`C:/Users/NaE/.agents/AGENTS.md` / `C:/Users/NaE/.gemini/GEMINI.md`）与上级工作区规则 `F:/DL1-ModDev/AGENTS.md`（独立建仓、禁止跨仓批操作、DMC5 等非开源衍生版权素材只留本地禁入公开仓）。

## Git 工作流

- 启用：是（细则见 C:/Users/NaE/.agents/references/git-workflow.md）
- 主干：main
- 直提主干：禁止
- 验证命令：人工验收
- 合并审批：需确认
- 版本文件：无

## 本机原生插件部署

- 从包含 `84d14bc` 和本机最近部署提交的分支续改。保留双刀共存、天台神龛和次元斩绝 +17。工作区的 `tools/yamato/Deploy-Yamato.ps1` 位于子仓外，切分支后仍有效。
- 先提交本轮原生改动，再由该入口从提交快照编译并部署。直接运行 `tools/native/build_plugin.ps1` 仅用于编译检查。禁止用旧 `dist`、临时 DLL 或手动复制替代部署检查。启动日志中 `YamatoBuild revision=` 对应实际加载的提交。

## 本地化文本铁律（防空心方块复发）

- 严格遵守上级 `F:/DL1-ModDev/AGENTS.md`「本地化文本与语言包铁律」：本模组采用**方案 A+（`lib_textsbin.ps1` 语言包原地增量注入）**，`mods\mods.ini` 与 `DW\Data3.pak` 仅挂载纯脚本包 `DMC5_Yamato.pak`，**严禁**再生成或挂载 `DMC5_Yamato_text_*.pak` / `Data3_cn.pak` / `Data3_en.pak`，防止英文客户端出现空心方块 `□□□`。
