# 20261205 塔楼楼顶白色塑料椅 + 收鞘阎魔刀圣坛

- **问题**：停用初始蓝图后，需要为 `DMC5_Yamato` 提供符合 DMC5 梗文化且零存档污染、零地图冲突的实景探索获取方式，并落在玩家于塔楼楼顶实测选定的位置与朝向。
- **决策与理由**：
  1. **原生运行时 `ModelObject` 挂载（`SetSerializable(false)`）**：在 `yamato_shrine.h/.cpp` 中通过 `engine_x64_rwdi.dll` 导出函数与已核验的 `ModelObject` CRTTI（`gamedll + 0x01CC50C0`）、`levelGS = level + 0x10`、`base = gsObj - 0x28` 多继承布局动态生成塑料椅与收鞘阎魔刀，并通过 `FromUpForwardPos` 精确摆放。**否决**编辑地图 `.exp`（易与其他地图 Mod 冲突）及创建可序列化 `Weapon` 实体（卸载后会残留在 `.sav` 中导致异常）。
  2. **独立资产移植**：从用户 DMC5 `Vergil chair` Mod（`sm1130_vergilchair_01`）+ DMC5 KPKA `sm0035_CharA_A_ALBM/NRMR` 烘焙 `dmc5_plastic_chair.msh`（旋转 180° 使椅面朝 `+Z`、左扶手在 `+X`，含碰撞体与 `dmc5_plastic_chair.mat`）；从 `wp08_000_yamato_full.npz` 剔除隐藏内刃烘焙 `dmc5_yamato_sheathed.msh`（Kojiri 归零、1:1 比例，复用现有阎魔刀图集）。**否决**纯 DX11 覆盖层自绘（无阴影/无碰撞/光照失真）。
  3. **交互与热调**：仅在 `slums_interior` 生成，最终定稿坐标 `(260.525, 250.884, 79.206)`、`yaw=0.57°`；未持有 `DMC5_Yamato` 时显示左侧斜靠收鞘刀（`off=(0.50,0,0.14)`、`tilt=(-0.19,0.96,-0.20)`、`spin=20°`）与 `[F] TAKE YAMATO` 提示，按 `F` 调用 `IPlayerCheat::GiveItem`（`gamedll + 0x00BAE930`，带 24B 序言校验）发刀并隐藏刀模；支持 `dmc5_yamato.ini` `[Shrine]` 节 1s 热重载。
- **影响文件**：`tools/msh/build_shrine_assets.py`、`tools/tex/build_yamato_textures.py`、`tools/patcher/build_ymtp_bundle.py`、`tools/native/{yamato_shrine.h,yamato_shrine.cpp,engine_types.h,config.h,config.cpp,yamato_combat.cpp,yamato_renderer.cpp,build_plugin.ps1}`、`tools/patcher/templates/{install.ps1,README_INSTALL.txt,README_EN.txt}`。
- **验证证据**：
  - 离线：`build_shrine_assets.py`、`build_yamato_textures.py`（10 材质）、`build_ymtp_bundle.py --run-sandbox-test`（`[SANDBOX PASS]`）、`build_plugin.ps1`（`dist/msacm32.dll` 526,336 B，SHA-256 `898F50C73A6FFD59…`）及 `make_release_bundle.py --version 0.1.0`（`DL1-DMC5-Yamato-v0.1.0.zip` 19,427,785 B，SHA-256 `e22bbc6a382f04b0…`）全部通过并同步部署至游戏目录；
  - 实机闭环（`dmc5_yamato.log`）：塑料椅贴图/阴影/碰撞实机验收通过；`[23:58:26.413]` INI 热重载切至新坐标生效；`[23:59:33.512]` 清空背包后 `ownsYamato=0 -> swordVis=1` 自动显现；`[00:02:15.983]` `[F]` 拾取 `GiveItem('DMC5_Yamato', 1)` 成功并实机挥刀/次元斩通过。
- **回滚**：在 `dmc5_yamato.ini` 将 `[Shrine] Enabled=0` 可立即关闭；执行 `Uninstall_Mod.bat` 从 `.backup-pre-yamato` 逐字节无损还原。
