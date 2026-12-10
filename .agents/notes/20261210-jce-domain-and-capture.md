# 20261210 — 次元斩绝结界遮挡视觉与车堆捕获增强

- **问题**：
  1. 领域结界前有车辆/矮墙遮挡时，贴地圆盘与蓝焰墙下半截被深度裁剪，叠加上 Layer 2 极光锥锚定在 `orig.y+0.95/+0.55m`，视觉上显得领域环浮在玩家腰部高度。
  2. 车多怪密区域站在地上释放 JCE 时，实机日志证实已捕获目标 100% 击杀，但结算后 0.46s 仍有十余只满血僵尸，原 `JceCaptureAndFreezeInSphere` 仅依赖 `g_fnSpatialSphere` 且在 `hits.count>=2048` 时整批放弃。
- **决策**：
  1. **A1（领域环视觉）**：在 `yamato_jce_vfx.cpp` 新增只读 `D3D11_COMPARISON_GREATER` 深度状态 `g_dss3DReadOnlyOccluded`，为 Layer 4 蓝焰墙增加被遮挡区微弱透视轮廓 pass（内墙 `0.20*wallIn`、外墙 `0.09*wallIn`），并把 Layer 2 极光锥下压至 `orig.y+0.25/+0.12m` 贴地；否决全关深度测试（A2），避免无层次穿墙。
  2. **B（联合捕获与诊断）**：`JceCaptureAndFreezeInSphere` 改为联合收集 `g_fnSpatialSphere`（上限改为截断 `min(count, 4096)` 不再整批放弃）与 `AIManager` 三张注册表（`+0x178/+0x1A8/+0x190`），排序去重后走同一 30m 圆柱捕获与 VIP 锁定；仅在 Phase 2 锁定时输出一行 `JCE CaptureDiag` 诊断日志，便于区分空间查询漏网与 DL1 原生 Crowd 池未晋升。
- **影响**：`tools/native/yamato_jce_vfx.cpp`、`tools/native/yamato_combat.cpp`、产物 `dist/msacm32.dll`。
- **证据**：`tools/native/build_plugin.ps1` 编译通过（`dist/msacm32.dll`, 999,424 bytes, EXITCODE=0），导出表完整；游戏内视觉与车堆击杀效果待人工验收。
- **回滚**：`git revert` 本分支合并提交或回退至 `v0.5.3`。
