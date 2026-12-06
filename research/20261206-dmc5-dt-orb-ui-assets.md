# DMC5 原版维吉尔 DT 魔人槽 & 红/紫魔魂石 UI 资产逆向与 YFX1 打包清单

> **日期**：2026-12-06  
> **所属仓库**：`f:\DL1-ModDev\mods\dl1-dmc5-yamato`  
> **资产来源**：本机正版 `G:\SteamLibrary\steamapps\common\Devil May Cry 5\`（`re_chunk_000.pak` 与 `re_chunk_000.pak.patch_005.pak` 维吉尔 DLC）  
> **提取与打包脚本**：[extract_vfx_assets.py](file:///F:/DL1-ModDev/mods/dl1-dmc5-yamato/tools/dmc5_extract/extract_vfx_assets.py)（`python tools/dmc5_extract/extract_vfx_assets.py --vfx-only`）  
> **运行期产物**：`dist/yamato_vfx_gpu.bin`（`9,744,008 B`，`SHA-256 = F617B391BD4685E94E267E2FB010437BE8C97015DE3A069306018E07ABCCB2DA`）  
> **视觉核验接触表**：`C:\Users\NaE\.gemini\antigravity\brain\a0e556d5-a1c0-4637-8ea3-4265b9ef469b\dmc5_dt_orb_ui_contact_sheet.png`

---

## 一、`dist/yamato_vfx_gpu.bin`（YFX1 v1）完整槽位契约

### 1.1 文件头与向后兼容校验

- **Magic / Version**：`YFX1`, `version = 1`
- **计数**：`texCount = 22`（原 `14` + 新增 `8`）、`meshCount = 9`（未变）
- **文件大小**：`9,744,008` 字节（`~9.29 MiB`，远低于 `yamato_renderer.cpp` 的 `32 MiB` 保护上限）
- **SHA-256**：`F617B391BD4685E94E267E2FB010437BE8C97015DE3A069306018E07ABCCB2DA`
- **零破坏校验**：经逐槽位二进制读回校验，既有 **纹理槽 `0..13`** 与 **网格槽 `0..8`** 的载荷字节与 `v0.2.1` 基线（`402931A0A0AA07A77BC2131FB6919BDED07F716BF54A1E0A1467712BA4F77D72`）**100% 比特完全一致**。
- **DX11 加载器要求**：`yamato_renderer.cpp` 需将 `enum VfxTexSlot` 扩展至 `VFX_TEX_COUNT = 22`（保留 `VFX_BASE_TEX_COUNT = 10` 以兼容旧包降级），所有槽位统一以 `DXGI_FORMAT_R8G8B8A8_UNORM` 创建 `ID3D11ShaderResourceView`。

### 1.2 新增 UI 纹理槽位表（Slots `14..21`）

| YFX1 槽位 | 建议 C++ 枚举名 | 分辨率 | 字节偏移（文件内） | 大小 (B) | Payload SHA-256[:16] | 像素格式与 Alpha 规范 | DMC5 原版 PAK 源资产 |
| :---: | :--- | :---: | :---: | :---: | :---: | :--- | :--- |
| **`14`** | `VFX_UI_RED_ORB` | **`128×128`** | `0x0810250` | `65,536` | `A03A623A622C3C3C` | **Premultiplied RGBA8**（`R,G,B <= A` 严格校验，0 越界像素） | `re_chunk_000.pak`: `UI/GUI/ui2000/tex/ui_2020_06_IAM.tex.11` (`512×512 BC7_SRGB`), `ui_2020_00.uvs.7` pat[68] `x=[0..128), y=[0..128)` |
| **`15`** | `VFX_UI_PURPLE_ORB` | **`128×128`** | `0x0820250` | `65,536` | `71C66E1D19B8CA5A` | **Premultiplied RGBA8**（`R,G,B <= A` 严格校验，0 越界像素） | `re_chunk_000.pak`: `UI/GUI/ui2000/tex/ui_2020_06_IAM.tex.11` (`512×512 BC7_SRGB`), `ui_2020_00.uvs.7` pat[70] `x=[256..384), y=[0..128)` |
| **`16`** | `VFX_UI_DT_FRAME_ATOS` | **`256×256`** | `0x0830250` | `262,144` | `5A98951A80019C1F` | **Linear RGBA8 (ATOS)**，1:1 无损中心裁剪 `[128..384, 128..384]`：<br>`R`=50° 镂空外框锐利遮罩，`G`=细晶云噪波，`B`=中频云噪波，`A`=倒角柔边 SDF | `re_chunk_000.pak`: `UI/Mesh/ui1011/tex/DT_GaugeOut_ATOS.tex.11` (`512×512 BC7_UNORM`) |
| **`17`** | `VFX_UI_DT_FRAME_NRMR` | **`128×128`** | `0x0870250` | `65,536` | `B703B629BADBC62B` | **Linear RGBA8 (NRMR)**，1:1 无损中心裁剪 `[64..192, 64..192]`：<br>`RG`=切线空间 3D 倒角法线（`n*2-1`），`B`=Z，`A`=晶体微划痕粗糙度 | `re_chunk_000.pak`: `UI/Mesh/ui1011/tex/DT_GaugeOut_NRMR.tex.11` (`256×256 BC7_UNORM`) |
| **`18`** | `VFX_UI_DT_FILL_MASK` | **`256×256`** | `0x0880250` | `262,144` | `B3FB5DE6A3374540` | **Premultiplied RGBA8**（`R=G=B=A=mask`），1:1 无损中心裁剪 `[128..384, 128..384]`：<br>50° 实心平行四边形内槽填充遮罩 | `re_chunk_000.pak`: `UI/Mesh/ui1011/tex/DT_Gauge_ALP.tex.11` (`512×512 BC4_UNORM`) |
| **`19`** | `VFX_UI_DT_PLASMA_NOISE` | **`128×128`** | `0x08C0250` | `65,536` | `587E24EDF69955FB` | **Tileable RGBA8**（原生 1:1，需用 `D3D11_TEXTURE_ADDRESS_WRAP` 采样）：<br>DT 槽内滚动紫焰能量湍流 | `re_chunk_000.pak`: `UI/Mesh/ui1011/tex/DTNoise_IAM.tex.11` (`128×128 BC7_SRGB`) |
| **`20`** | `VFX_UI_DT_EDGE_WISPS` | **`256×256`** | `0x08D0250` | `262,144` | `0C781A52EC3AAB54` | **Linear RGBA8 (FX)**（`512→256` Lanczos）：<br>`R`=横向发光带，`G/B/A`=三层无缝滚动边缘灵气焰丝 | `re_chunk_000.pak`: `UI/MasterMaterial/tex/DT_ATOS.tex.11` (`512×512 BC7_UNORM`) |
| **`21`** | `VFX_UI_DT_RUNE_GLOW` | **`128×128`** | `0x0910250` | `65,536` | `170F406F5868F1C6` | **Premultiplied RGBA8**（`R,G,B <= A`），原版 `120×120` 居中 `+4,+4` 补边至 `128×128`：<br>单格满能 / 纳刀闪烁柔光晕（`t_glow`） | `re_chunk_000.pak`: `UI/GUI/ui0000/tex/ui0007_IAM.tex.11` (`512×256 BC7_SRGB`), `ui0007.uvs.7` pat[4] `x=[220..340), y=[0..120)` |

---

## 二、红魔魂石 & 紫魔魂石图标渲染规格（Slots `14`, `15`）

1. **混合模式（强制）**：两张贴图均为 DMC5 原生 **Premultiplied RGBA**（已在解包脚本中严格钳制 `RGB <= A`），绘制时必须使用 **预乘 Alpha 混合态** `g_blendPremul`（`SrcBlend = ONE`, `DestBlend = INV_SRC_ALPHA`），严禁使用 `SRC_ALPHA / INV_SRC_ALPHA`（否则会导致边缘黑晕变暗）。
2. **完整 UV 与紧致内容边界**（均在 `128×128` 方形槽内居中，高度对齐，直接按等宽等高正方形 Quad 绘制即可自动保持原版红/紫魂视觉比例）：

| 图标 | 完整 UV | 紧致非透明像素框 (`a > 4`) | 紧致 UV (`u0, v0, u1, v1`) | 视觉宽高比 (`w/h`) | 质心 `(cx, cy)` |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **Red Orb (`Slot 14`)** | `[0, 0, 1, 1]` | `x=[25..107]` (`83px`), `y=[2..127]` (`126px`) | `[0.1953, 0.0156, 0.8438, 1.0000]` | `0.6587` | `(66.18, 59.52)` |
| **Purple Orb (`Slot 15`)** | `[0, 0, 1, 1]` | `x=[13..116]` (`104px`), `y=[5..127]` (`123px`) | `[0.1016, 0.0391, 0.9141, 1.0000]` | `0.8455` | `(64.97, 68.18)` |

- **推荐用法**：
  - **右上角瞬态魂石 HUD** 与 **升级界面顶栏**：直接以正方形 Quad（如行高 `H_row` 的 `1.05×` 边长）按完整 UV `[0,0..1,1]` 采样绘制，红魂与紫魂上下对齐时视觉高度与中心线自动完美居中。
  - **淡入/淡出透明度调制**：因贴图为预乘 Alpha，对整体透明度乘以 `alpha` 时必须同时乘以 `rgb` 与 `a`：`outRGBA = texSample * float4(tint.rgb * alpha, alpha)`。

---

## 三、DMC5 维吉尔原版 DT 魔人槽逆向规格（动态 `3..10` 格 100% 还原）

### 3.1 原版 `ui1027.gui.270020`（维吉尔 HUD）精确层级与几何

逆向自 `re_chunk_000.pak.patch_005.pak` 中的 `UI/GUI/ui1000/gui/ui1027.gui.270020`（341,277 B，1920×1080 虚拟画布），并与本机 1080p DMC5 维吉尔实机录屏（`F:\DL1-ModDev\reference\dmc5\地面单次普通次元斩.mp4`）逐像素交叉验证完全吻合：

- **容器层级**：`c_DevilTrigger` (`pos=[280, 90, -60]`, `scale=1.3`) → `DT_gauge_all` (`pos=[-93, 0, 0]`) → `c_DT_gauge0` .. `c_DT_gauge9`（共 10 个独立格，均实例化同一套 `s_c_DT_gauge` 模板）。
- **1080p 实机透视折算系数**：由于 `c_DevilTrigger` 位于 `z = -60` 透视深度，在 1920×1080 屏幕上的实测总缩放因子为 **`S_1080 = 1.02`**（任意分辨率下统一按 `unitScale = (screenH / 1080.0f) * 1.02f * userScale` 计算，其中 `userScale = 1.0f` 即与 DMC5 1080p 实机像素尺寸 **1:1 完全一致**：10 格满宽 `277 px`、总高 `54 px`）。
- **核心设计特征（前 3 格高 + 后 7 格台阶收窄，顶边严格齐平）**：

| 格编号 `i` (`0..DtMaxRunes-1`) | 局部中心 `pos_x` | 局部中心 `pos_y` | 格缩放 `s_i` | 相邻步距 `Δx` | 1080p 实测步距 | 说明 |
| :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| **`0`（第 1 格）** | `0.0` | `+4.0` | **`1.30`** | — | — | 初始 3 格（DT 最低启动门槛） |
| **`1`（第 2 格）** | `26.0` | `+4.0` | **`1.30`** | `26.0` | `26.5 px` | 同上 |
| **`2`（第 3 格）** | `52.0` | `+4.0` | **`1.30`** | `26.0` | `26.5 px` | 右下角形成标志性 **49.9° 斜角台阶** |
| **`3`（第 4 格）** | `78.0` | `0.0` | **`1.00`** | `26.0` | `26.5 px` | 与第 3 格顶边平齐（误差 `0.23 px`！） |
| **`4..9`（第 5..10 格）** | `78.0 + (i - 3) * 20.0` | `0.0` | **`1.00`** | `20.0` | `20.4 px` | 每紫魔魂石扩容阶梯动态向右追加 1 格（最高 `x=198.0`） |

> **动态 `DtMaxRunes ∈ [3..10]` 规则**：只需循环 `i = 0 .. DtMaxRunes - 1` 绘制即可自动适配任意 3~10 格上限：
> - 3 格时只画 `0..2`（三格同高 `1.3×`，无台阶）；
> - 4~10 格时自动在 `i = 2 → 3` 处自然形成 DMC5 原版底边斜角台阶，右侧末格 `i = DtMaxRunes - 1` 自动收口为发光外斜边！

### 3.2 单格 Quad 尺寸与精确平行四边形几何（针对 Slot 16/17/18 中心 `256×256` 无损裁剪）

原版 `ui1027.gui` 中：
- `material_DT_in`（内槽填充，`DT_Gauge_ALP` `512×512`）原始 `Size = [96.0, 96.0]`，`ControlPoint = CenterCenter`
- `material_DT_gauge`（3D 倒角外框，`DT_GaugeOut_ATOS/NRMR` `512×512`）原始 `Size = [92.0, 92.0]`，`ControlPoint = CenterCenter`

由于我们在 `YFX1` Slots `16/17/18` 中对原 `512×512` 做了 **精确 2× 中心裁剪 `[128..384, 128..384]`**（保留 100% 原始 512px 像素精度，中心仍为精确 `(0.5, 0.5)`），绘制时的 **局部 Quad 尺寸恰好减半**：

| 绘制层 | 使用槽位 | 局部 Quad 宽×高（乘以 `s_i * unitScale`） | 中心点 | 精确有效区域（在 256 裁剪 UV 中） |
| :--- | :---: | :---: | :---: | :--- |
| **Layer 1：内槽能量填充** | `18` (`dt_fill_mask_256`) + `19` (`dt_plasma_noise_128`) | **`48.0 × 48.0`** | `(pos_x, pos_y)` | `u ∈ [0.1602..0.8438]`, `v ∈ [0.2539..0.7500]`；顶宽 `69/256=0.2695`，倾角 **`50.06°`**（右上→左下斜率 `Δu/Δv = -0.837`） |
| **Layer 2：3D 倒角外框** | `16` (`dt_frame_atos_256`) + `17` (`dt_frame_nrmr_128`) | **`47.6 × 46.0`** *(原版 `46×46` + `FrameEffectSize` 横向扩边消除 `1.3px` 轨缝)* | `(pos_x, pos_y)` | `u ∈ [0.0508..0.9492]`, `v ∈ [0.1953..0.8047]`；顶宽 `104/256=0.4063`，倾角 **`49.90°`**（左缘方程 `u_L(v) = 0.547 - ((v - 0.195)/0.610) * 0.496`） |
| **Layer 3a：满能/纳刀单格辉光** | `21` (`dt_rune_glow_128`) | **`56.0 × 56.0`** | `(pos_x, pos_y)` | 全图 `[0..1, 0..1]`（原 `120×120` 质心已对齐 `(63.1, 63.6)`），**Additive 叠加** |
| **Layer 3b：上下边轨流动灵气焰丝** | `20` (`dt_edge_wisps_256`) | 上轨 `spanW × 15.0`；下轨(0..2) `b3W × 15.0`；下轨(3..k) `b7W × 13.0` | 见 §3.4 | `R` 通道为横向发光带，`G` & `B` 以相反速度横向卷动并相乘，**Additive 叠加** |

### 3.3 原版 MDF2 材质参数与 1080p 实机采样配色（HLSL 像素着色器蓝图）

来自 `HUD_DT_in.mdf2`、`HUD_DT_Out.mdf2`、`DT_Gauge_Effect.mdf2`、`HUD_DTGaugeRecover.mdf2`、`ui1027.gui.270020` 以及 1080p 维吉尔实机逐像素采样：

1. **内槽能量填充（Layer 1，`PS_VergilDtRune` 一次 Draw 即可合并 Layer 1 + Layer 2 或分两 Pass）**：
   - **斜角充能进度裁切**（使未满格的局部充能沿精确 **50.0° 斜边** 平滑从左向右推进，而非垂直硬切！）：
     ```hlsl
     float vIn   = saturate((uv.y - 0.250f) / 0.500f);             // 0=顶, 1=底
     float xInL  = 0.570f - vIn * (0.570f - 0.168f);               // 精确 50° 内槽左边线
     float uIn   = saturate((uv.x - xInL) / 0.270f);               // 0=左斜边, 1=右斜边
     float fMask = (fill >= 0.999f) ? 1.0f : saturate((fill - uIn) * 20.0f + 0.5f);
     ```
   - **双层滚动 `DTNoise_IAM`（Slot 19，Wrap 采样，原版 MDF2 速度参数）**：
     ```hlsl
     float n1 = texNoise.Sample(sampWrap, uv * 1.6f + float2(-0.059f, -0.210f) * timeSec).r;
     float n2 = texNoise.Sample(sampWrap, uv * 2.4f + float2( 0.051f, -0.179f) * timeSec).r;
     float plasma = saturate(0.55f * n1 + 0.45f * n2);
     ```
   - **配色（实机采样 + `ui1027.gui` `material_DT_in` `#6827FF` 核对一致）**：
     - **空槽底色**：`float3(0.10, 0.09, 0.16)`（暗紫灰半透明玻璃，`alpha = 0.72`）
     - **满槽纵向三段渐变**：
       - 顶部高光：`float3(0.82, 0.44, 1.00)` (`#D170FF`)
       - 中段主紫：`float3(0.62, 0.31, 0.99)` (`#9E4FFC`)
       - 底部深靛紫：`float3(0.46, 0.22, 0.94)`（对应 `ui1027.gui` `#6827FF`）
     - **能量云调制**：`filledRgb = saturate(grad * (0.80 + 0.36 * plasma) + float3(0.16, 0.08, 0.18) * plasma * plasma)`；未满充能中乘以 `0.72`（满格瞬间回弹至 `1.0` 并可触发 `Slot 21` 闪光）。

2. **3D 倒角外框与暗色金属隔栅（Layer 2 — 100% 还原 DMC5 质感的关键）**：
   - **实机对比核心发现**：在 DMC5 实机中，**格与格之间的斜向隔断墙是暗枪灰金属质感（`#32324C ~ #5F5A77`）**，而 **外圈边框**（所有格的上轨、所有格的下轨、第 `0` 格左斜边、末格 `maxRunes-1` 右斜边、以及当 `maxRunes > 3` 时第 `2` 格右斜边底部 `28%` 台阶折角）才发出明亮的 **薰衣草紫霓虹倒角辉光（`#A678FF ~ #BD8CFF`）**！
   - **每格传入 4 个布尔标志 `edgeFlags = (isFirst, isLast, isStepRight, isFull)`**：
     ```hlsl
     float vF = (uv.y - 0.195f) / 0.610f;
     float uF = (uv.x - (0.547f - vF * 0.496f)) / 0.402f;
     float topRail  = saturate((0.12f - vF) * 18.0f + 0.5f);
     float botRail  = saturate((vF - 0.88f) * 18.0f + 0.5f);
     float tbMax    = max(topRail, botRail);
     float lWall    = saturate((0.18f - uF) * 14.0f + 0.5f) * (1.0f - tbMax);
     float rWall    = saturate((uF - 0.82f) * 14.0f + 0.5f) * (1.0f - tbMax);
     float perim    = tbMax;
     if (isFirst)     perim = max(perim, lWall);
     if (isLast)      perim = max(perim, rWall);
     if (isStepRight) perim = max(perim, rWall * saturate((vF - 0.72f) * 14.0f + 0.5f));
     ```
   - **法线倒角照明（Slot 17 `dt_frame_nrmr_128` + Slot 16 `dt_frame_atos_256`）**：
     - 解码切线法线：`n = normalize(float3(nrmr.r*2-1, -(nrmr.g*2-1), sqrt(saturate(1-nx*nx-ny*ny))))`，粗糙度 `rough = nrmr.a`。
     - 光源方向（对齐 `ui1027.gui` `LightPos=[-0.3, 0.4]`）：`L = normalize(float3(-0.30, 0.50, 0.81))`，半程向量 `H = normalize(L + float3(0,0,1))`。
     - `ndotl = saturate(dot(n, L))`，`spec = pow(saturate(dot(n, H)), 16.0 + (1.0 - rough) * 40.0) * (0.35 + 0.65 * (1.0 - rough))`。
     - 暗金属隔栅色：`metalRgb = float3(0.20, 0.19, 0.30) * (0.55 + 0.75 * ndotl) + float3(0.45, 0.42, 0.62) * spec * 0.45`。
     - 发光紫霓虹外框：`bevelEdge = saturate(atos.r - atos.a)`；`litRim = float3(0.74, 0.50, 1.00) * (0.55 + 0.55 * ndotl) * (0.85 + 0.25 * atos.g) + float3(0.96, 0.80, 1.00) * (spec * 0.75 + bevelEdge * 0.40)`。
     - 合成：`rimCharge = isFull ? 1.0f : (0.32f + 0.45f * fill)`；`frameRgb = lerp(metalRgb, litRim, perim * rimCharge)`；`frameAlpha = atos.r`。

3. **状态动画与特殊反馈（Layer 3，Additive 叠加 `ONE / ONE`）**：
   - **满格脉冲 / 纳刀成功（Noto Click）闪光**：用 `Slot 21`（`dt_rune_glow_128`，`56×56`），常规满能/DT 就绪（`>= 3` 格）乘 `float3(0.87, 0.27, 1.00)` (`#DD45FF`, `ui1027.gui` `t_glow` 原值，强度 `0.18..0.28`)；格充满或纳刀回魔瞬间叠加一次 `0.35s` 衰减的 `float3(0.86, 0.40, 0.77)`（`#DC65C4`, `ui1027.gui` `material_recover` 原值）+ 白紫高光脉冲！
   - **上下边轨流动紫焰丝（`Slot 20` `dt_edge_wisps_256`）**：当已充满 `filledCnt >= 1` 格时，在上轨（`y = -14.2`）、前 3 格下轨（`y = +22.0`）、以及第 4..k 格下轨（`y = +14.0`）各叠加一条细长 Quad，采样 `R * (0.20 + 1.55 * G(u + 0.23t) * B(u - 0.37t)) * sin(pi * u)^0.7`，着色 `float3(0.85, 0.55, 1.00)`，常态强度 `0.32`、DT 激活/高能时 `0.55`。

---

## 四、可选 DMC5 UI / 商店 / 魂石购买音效路径盘点（未改动 `dist/dmc5_yamato.csb`）

为满足后续升级界面购买/解锁音效需求，已确认本机 `re_chunk_000.pak` 中存在完整的 DMC5 原版 UI 通用与神像/商店 Wwise 音效库（**本次未修改 `dist/dmc5_yamato.csb` 与 `dist/sfx/`**）：

- **Wwise 银行**：`natives/x64/Sound/Wwise/ui_cmn.bnk.2.x64`（`re_chunk_000.pak`, `475,527 B`）
- **事件映射表**：`natives/x64/Sound/Resource/snd_eventlist/el_ui/snd_ui_cmn.wel.11`（`34` 条事件，已用 `DevilMayCry5.exe` 符号表 100% 解析）：
  - `SND_DF_UI_CMN_DECIDE` (`event = 0x17D8FC42`) — 确认升级 / 购买技能清脆提示音
  - `SND_DF_UI_CMN_ERROR` (`event = 0xD7E17434`) — 红/紫魂石不足拒点提示音
  - `SND_DF_UI_CMN_CANCEL` (`event = 0xA1798B38`) — 返回 / 关闭升级界面音效
  - `SND_DF_UI_CMN_CURSOL_SHOP` (`event = 0x71BAE766`) / `SND_DF_UI_CMN_CURSOL_SHOP_SMALL` (`0x6CA03262`) — 商店条目移动光标音
  - `SND_DF_UI_CMN_CURSOL_SHOP_TAB` (`event = 0x182BEE2A`) — 左侧分类页签切换音
  - `SND_DF_UI_CMN_PAUSE_MENU` (`event = 0xA1EE6FAA`) — 暂停菜单打开音
- **现成零成本复用选项**：`build/dmc5_assets/audio_curated/` 中已有现成解码 WAV（如 `vergil_concentration_max.wav`、`yamato_charge_ready_ping.wav`、`yamato_noto_click_01.wav`），且如需独立提取 `ui_cmn.bnk` 内的 `.wem` 只需复用 `tools/dmc5_extract/extract_audio.py` 的 Wwise HIRC/DIDX + `vgmstream-cli.exe` 链路。

---

## 五、验收证据汇总

1. **提取与打包**：`python tools/dmc5_extract/extract_vfx_assets.py --vfx-only` 退出码 `0`：6 个 3D 网格 + 24 张 DMC5 原版 `.tex.11`（含 7 张新增 UI 源图）经 Blender 4.5.3 LTS 无 NaN 解码，派生 8 张 UI 贴图（Slots `14..21`），生成 `dist/yamato_vfx_gpu.bin`（`9,744,008 B`, `SHA-256 = F617B391BD4685E94E267E2FB010437BE8C97015DE3A069306018E07ABCCB2DA`）。
2. **二进制回读校验**：
   - Slots `0..13` 与 Meshes `0..8` 逐槽 SHA-256 与 `v0.2.1` 基线 **100% 比特一致**；
   - Premultiplied RGBA 槽位（`14, 15, 18, 21`）严格满足 `R,G,B <= A`（`0` 违规通道）。
3. **视觉核验**：从 `dist/yamato_vfx_gpu.bin` 原始字节反解生成接触表并用视觉检查核验——红/紫魔魂石边缘锐利无黑边、6 张 DT 贴图通道完整无损、动态 `3/3` / `6.45/10` / `10/10` 维吉尔 DT 槽合成结果与实机 1080p DMC5 截屏在几何、台阶、暗金属隔栅、紫霓虹外框与流动能量观感上高度一致。
