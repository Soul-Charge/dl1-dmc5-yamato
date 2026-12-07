# 20261207 修复模组音频不跟随游戏输出设备（同进程 FMOD 活跃端点 WASAPI 镜像）

- **问题**：用户将 `DyingLightGame.exe` 输出设为 `CABLE-B`（系统默认扬声器），原 WinMM `waveOut(WAVE_MAPPER)` 未进 `CABLE-B`；初版改用 `ActivateAudioInterfaceAsync(DEVINTERFACE_AUDIO_RENDER)` 后，实机扫描 `DyingLightGame.exe`（PID `16996`）会话实证该伪路径仍被 Windows 短接至全局默认扬声器（`state=1`），仅游戏本体 FMOD 在 `CABLE-B Input` 上处于 `AudioSessionStateActive`。
- **决策与否决理由**：
  1. **废除 `DEVINTERFACE_AUDIO_RENDER`，改用同进程活跃会话镜像（`audio_mixer.h`）**：通过标准公开 `IMMDeviceEnumerator` + `IAudioSessionManager2` + `IAudioSessionControl2` 扫描所有活跃渲染端点，定位本进程（`GetCurrentProcessId()`）处于 `AudioSessionStateActive`（严格排除 FMOD 探测残留的 `Inactive` 会话，优先非全局默认端点如 `CABLE-B Input`）的真实 `IMMDevice` 直接激活 `IAudioClient`（传默认 `AudioSessionGuid=nullptr` 与游戏共享同一音量合成器滑块）。否决未公开私有接口 `IAudioPolicyConfigFactory`（跨 Windows 版本 vtable 易漂移）。
  2. **实时动态跟随 + 抗误拉守卫**：后台混音线程每 `800ms` 轻量巡检其他端点，启动后 FMOD 晚初始化或运行中途切到任意自定义设备（如 `CABLE-B`/`CABLE-A`）时 `< 1s` 内无感热切；从自定义设备切回全局默认需连续 2 次（`~1.6s`）确认，避免 Steam 提示音等瞬态默认设备发声误拉。保留 `f32/s16/s24/s32` 全格式软混音、`0.88` 软限幅、`StopByTag` 2.5ms 淡出与断流 `150ms` 自动重连。
  3. **路由诊断日志**：`yamato_combat.cpp` 接入 `SetLogCallback`，初始化与每次切设备均向 `dmc5_yamato.log` 输出真实设备友好名（`HostMirror` / `Default`）。
- **影响文件**：`tools/native/{audio_mixer.h,build_plugin.ps1,yamato_combat.cpp}`。
- **验证证据**：
  - 本机实测 `FindActiveEndpointForPid` 针对运行中 `obs64.exe`（PID `23212`）忽略全局扬声器 `Inactive` 会话并精准命中 `CABLE-B Input (VB-Audio Cable B)`；
  - `build_plugin.ps1`（UTF-8 BOM `EF BB BF`）→ 0 error 产出 `dist/msacm32.dll`（`877,568 B`，`42/42` `acm*` 导出，SHA-256 `0B0956C88E8C7462DB8A6897A96972E046DA9DAC1F3A360FD02EC131E6EC681F`），已部署游戏目录校验一致，待实机 `CABLE-B` 复测。
- **回滚**：切回 `main`（`v0.4.4`, `f01e2b2`）或回退本分支提交。
