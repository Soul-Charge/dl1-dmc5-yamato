# 20261210 — 次元斩绝范围与幻影剑射速/生成音效调整

- **问题**：次元斩绝默认攻击范围 15m、结界视觉半径此前错误复用 `attackRadius`（`fieldRadius` 为死参数）；幻影剑普通射击冷却 0.18s（上限 ~5.56 发/秒）需提升至 1.5 倍，且普通射击刚生成时缺少 DMC5 原版「翁」音（`mirage_spawn.wav`），直接播放了破空声（`mirage_shot.wav`）。
- **决策**：
  1. `jceAttackRadius` 默认 15m → 30m（钳制 `[5,50]`），`jceFieldRadius` 默认 30m → 40m；`yamato_jce_vfx.cpp` 中 Phase 1 结界圆柱/冰雾波/极光锥改读 `jce.fieldRadius`，Phase 3 实际空间斩与命中判定保持 `attackRadius`（30m）。否决将 Phase 3 空间斩一并扩到 40m，避免视觉斩击超出实际伤害边界。
  2. `mirageNormalCooldownSec` 默认 0.18s → 0.12s（~8.33 发/秒，原上限 1.5×）。
  3. 普通单发幻影剑生成时改播 `g_sfx.mirageSpawn`（DMC5 `SND_DF_WP08_000_GENEIKEN_AP`），50ms 凝聚后转 `BladeState::Flying` 时再播 `g_sfx.mirageShot`（破空声），并用 `b.skillIdx < 0 && !b.isRainBlade` 隔离技能剑。
- **影响**：`tools/native/config.h`、`tools/native/config.cpp`、`tools/native/engine_types.h`、`tools/native/yamato_jce_vfx.cpp`、`tools/native/yamato_combat.cpp`、产物 `dist/msacm32.dll`。注意已有 `<GameDir>\dmc5_yamato.ini` 中的旧键值会覆盖 C++ 默认值，需用户同步更新或删 INI 重建。
- **证据**：`tools/native/build_plugin.ps1` 编译通过（`dist/msacm32.dll`, 995328 bytes, EXITCODE=0）；游戏内实测待人工验收。
- **回滚**：`git revert` 本分支合并提交或回退至 `v0.5.2`。
