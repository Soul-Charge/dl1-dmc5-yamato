# 2026-12-04 次元斩（JC/JJC）双轨状态机、9 段权重修复与可选 QPC 预设回放器

- **问题**：① 原 `yamato_combat.cpp` 存在 `400ms` 伪蓄力、`40ms` 盲区、`ComboA_1/2/3` 高频连点抽搐、缺 `moveEndSec` 过期清理、JC/JJC 缺 `1普+3完=4连` 与 `Filter=64` 截断、缺 `AttackReserve` 输入缓冲、普通/完美段数不符（3/9 段）及空中 4 连早坠；② 初版完美 JJC 9 段权重误除两次 3（`#91`）；③ 需消除跨桌面宏观休眠漂移以精准回放 `T01..T14`（`#92`）。
- **决策**：
  - 按 `research/20261204-dmc5-yamato-complete-framedata.md` Part 3 在 `tools/native/config.h` 与 `tools/native/yamato_combat.cpp` 落地 FPS 无关毫秒双轨状态机：Track A 独立 `500.0ms` 硬门槛 `ChargeTracker` + `Filter=64` MAX 禁蓄归零 + 起跳 `<=70ms` 静默预蓄；Track B 完整 `MoveSpec`（`AR/AS/JS/moveEnd`、`AerialRave` 单跳 3 次升力上限、`playerVy` 空中悬停、分层 `Draw/Shell` 3/9 段与严格失误判定 `CHAIN_CHARGE_SHORT/TOO_EARLY/TOO_LATE/MAX_CAP`、蓄力门控鞘闪、§3.7 契约日志与 E11 清理）。
  - 修复 `#91`：完美 JJC 9 段改为按 `weightSum` 归一化（`kCycleWeights[p%3] / weightSum`），`nHits=9` 时总权重精确 `1.0f`（总伤 `3.30f / 3.60f`，精确 `3.0×` 普通 JC）。
  - 新增 `#92` 进程内可选 QPC 预设播放器：`config.h`/`config.cpp` 新增 `[Debug] EnableTestPresetPlayback`（默认 `0`/`false`，默认零文件系统轮询、零输入覆盖；同时兼容 `[UI]` 节读取）；启用且持刀在游戏世界无菜单时每 `250ms` 检查 `<g_modDir>\preset_queue.txt`，读入后立即 `MoveFileExA` 重命名为 `preset_queue.done.txt`，在 `TickCombatFrame()` 主线程按 `nowSec` 逐块回放（块前等待 `move==None && onGnd` 或 3s 超时，`SPACE_DOWN` 上升沿地面注入 `{0,7.6,0}` 跳跃速度，覆盖按钮状态直穿真实生产边沿逻辑，输出 `PresetStart:` / `PresetEnd:` 标记）。
- **否决选项**：① 常驻轮询 `preset_queue.txt`（否决：影响普通玩家零开销目标，改为严格 opt-in 默认关闭）；② 改动 `yamato_renderer.cpp`（否决：Round 4 GrabPass 渲染已消费全部视觉状态字段）。
- **影响**：修改 `tools/native/config.h`、`tools/native/config.cpp`、`tools/native/yamato_combat.cpp`，部署 `dist/msacm32.dll` 至游戏目录（未触碰 `yamato_renderer.cpp`、`tools/test/`、`research/` 与发布包）。
- **证据**：`pwsh -NoProfile -File tools/native/build_plugin.ps1` 退出码 `0`（0 警告），产出 `428544 bytes`，SHA256 `489A59ECC5332CBAEA76E248EB914B9FBA7A8E257246C1EA2603F90327EB12B1` 与游戏目录 `msacm32.dll` 一致；实机 `assert_jc_presets.py --mode markers --require-all` **14/14（含 Clip 2 复测共 15/15 块）PASS**（rc=0，0 崩溃/0 新 `.dmp`），且实机原生鼠标冒烟 **3/3 PASS**（`82.4ms`→`ComboA_1/NONE_SUB500`、`665.9ms`→`JC_NORMAL`、`566.5ms`→`JJC_PERFECT #1`）；收尾已关游戏并恢复 `EnableTestPresetPlayback=0`。
- **回滚**：`git checkout -- tools/native/config.h tools/native/config.cpp tools/native/yamato_combat.cpp` 后重编并覆盖游戏目录 `msacm32.dll`。
