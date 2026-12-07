# 20261207 修复模组音频不跟随游戏输出设备（改用 WASAPI 自动路由）

- **问题**：用户将 `DyingLightGame.exe` 声音输出改为虚拟声卡 `CABLE-B`（系统默认仍为扬声器）后，次元斩·绝语音及模组 WAV 音效未进入 `CABLE-B` 录屏轨，仍发往扬声器。
- **根因**：`PolyAudioPool` 原先在启动时一次性调用传统 WinMM `waveOutOpen(WAVE_MAPPER)` 打开 16 个句柄至退出不重开；在 Windows 10/11 下 WinMM `WAVE_MAPPER` 不完整遵守「应用音量和设备首选项」的进程级输出路由，且无法响应游戏运行中的设备热切换。
- **决策与否决理由**：
  1. **原生 WASAPI `DEVINTERFACE_AUDIO_RENDER` 进程级自动路由（`audio_mixer.h`）**：动态加载 `mmdevapi.dll!ActivateAudioInterfaceAsync`，传入 `DEVINTERFACE_AUDIO_RENDER` (`{E6327CAD-DCEC-4949-AE8A-991E976A79D2}`) 及实现 `IAgileObject` 的回调对象在 MTA 后台混音线程激活 `IAudioClient`（共享模式事件驱动，支持不支持 `EVENTCALLBACK` 驱动时重开为轮询模式，严守单实例仅 `Initialize` 一次）。否决仅用 `IMMDeviceEnumerator::GetDefaultAudioEndpoint`（仅返回全局系统默认设备，会绕过进程单独指定的 `CABLE-B`）；仅将其保留作 Win7/8 兜底（配 `IMMNotificationClient`）。
  2. **16 路软混音、全格式自适应与断流自动重连**：直接适配设备 `GetMixFormat`（`f32/s16/s24/s32`、任意采样率与多声道，异常格式兜底 `AUTOCONVERTPCM`），内部 16 路实时线性插值变调/变速软混音 + `0.88` 软限幅防削波 + `StopByTag` ~2.5ms 淡出消咔嗒；捕获 `AUDCLNT_E_DEVICE_INVALIDATED` 等错误 150ms 自动重连并续播声部。
  3. **链接与日志**：`build_plugin.ps1` 追加系统库 `-lole32`（保持 UTF-8 BOM `EF BB BF`）；`yamato_combat.cpp` 启动日志记录实际激活后端状态 `GetBackendStatus()`。
- **影响文件**：`tools/native/{audio_mixer.h,build_plugin.ps1,yamato_combat.cpp}`。
- **验证证据**：
  - 本机独立冒烟程序实测：`INIT=1 STATUS=WASAPI(DEVINTERFACE_AUDIO_RENDER) 48000Hz 2ch f32 ev`、真实加载 85,459 帧 `jce_vo_you_shall_die.wav` 双声部并发混音、`StopByTag(802)` 与 `Shutdown` 正常退出（`SMOKE_EXIT=0`）；
  - `tools/native/build_plugin.ps1` → 0 error 产出 `dist/msacm32.dll`（`871,424 B`，`42/42` `acm*` 导出，SHA-256 `2902478B356C8DD5E417921A31C98D8FD9FB06E6A3C535A14DBF47365E1E4367`）；`build_plugin.ps1` BOM `EF BB BF` 校验通过；实机 `CABLE-B` 录屏待部署验收。
- **回滚**：切回 `main`（`v0.4.4`, `f01e2b2`）或回退本提交。
