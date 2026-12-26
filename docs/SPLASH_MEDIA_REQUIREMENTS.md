# mw-splash 自定义背景媒体（`\EFI\MW\splash.*`）需求与设计说明

| 项目 | 内容 |
|---|---|
| 状态 | **已实现（2026-12-26；含 Visor 同等格式支持，VBG v1–v3 已移植）** |
| 日期 | 2026-12-26 |
| 适用范围 | `mw-splash` 项目（gnu-efi 构建，X64 / IA32 / AArch64） |
| 参考实现 | GitHub [`IO-ZetZor/Visor-BootManager`](https://github.com/IO-ZetZor/Visor-BootManager)（BSD-2-Clause，调研提交 `2b03e996a10ff9e82cd58feb094fa1b1376d3679`，2026-12-10） |

---

## 1. 背景与目标

### 1.1 现状

当前 `mw-splash` 是 ESP 上的 UEFI 默认引导文件：

1. 启动后把内嵌的 1bpp 云固件 logo（`src/SplashLogo.h`，由 `assets/mw-logo.png`
   生成）居中绘制到 GOP 帧缓存（黑底白图）；
2. 随即链式加载云固件主程序：优先 `\EFI\MW\MW.<arch>.efi`，回退
   `\EFI\MW\MW.efi`。

当前不支持外部图片/视频、不等待、不处理按键。

### 1.2 本期目标

1. 启动时在加载器所在 ESP 的 `\EFI\MW\` 目录中查找 `splash.*` 文件；
2. 按**文件内容**判断实际媒体格式（不依赖扩展名）；
3. 选择优先级：**视频（动态媒体） > 图片（静态图片） > 默认内嵌 logo**；
4. 全屏播放/显示所选媒体：
   - 视频播放完毕后，链式加载云固件主程序；
   - 静态图片停留 **3 秒**后，链式加载云固件主程序；
5. 播放/停留期间，用户按**任意键**立即结束 splash，直接跳转主程序；
6. 媒体缺失、损坏、不支持或内存不足时可靠回退，不得导致卡死或阻止主程序启动。

### 1.3 非目标（本期不做）

- 不做菜单、配置界面、文本叠加、字体渲染（不显示“按任意键跳过”等文字）；
- 不支持音频（MP4 等容器的音频轨忽略，静音播放）；
- 不引入 FFmpeg 等大型第三方解码库，不引入 EDK2 依赖，保持 gnu-efi 构建；
- 不支持 H.264 / H.265 / VP9 / AV1 等需要复杂解码器的视频编码；
- 不修改 GOP 显示模式/分辨率，不写盘，不修改 NVRAM；
- 不改变主程序路径查找与链式加载逻辑；
- 不做淡入淡出、进度条等过渡效果（可选后续增强）。

---

## 2. 术语与路径约定

- **UEFI 路径**：文档中的 `\EFI\MW\splash.*` 对应 POSIX 写法 `/EFI/MW/splash.*`。
- **搜索卷**：加载器自身所在的卷，即 `LoadedImage->DeviceHandle` 对应的
  SimpleFileSystem 卷；不做跨卷搜索。
- **搜索范围**：`\EFI\MW\` 目录的**直接子文件**，不递归子目录。
- **文件名匹配**：`splash.` 前缀 + 非空后缀（`splash.<ext>`），**大小写不敏感**
  （FAT 语义）。不带点号/无后缀的 `splash` 文件不匹配（见 Q10）。
- **内容识别**：读取文件魔数并按容器/图片结构校验确定类型；**扩展名不参与格式
  判断**。例如：
  - `splash.dat` 内容为 PNG → 按静态图片处理；
  - `splash.png` 内容为 MP4 → 按视频处理；
  - `splash.mp4` 内容为 H.264 → 识别为不支持的视频候选 → 跳过并降级。
- **主程序**：`\EFI\MW\MW.<arch>.efi`（`x64` / `ia32` / `aa64`），回退
  `\EFI\MW\MW.efi`（沿用现有逻辑）。

---

## 3. 功能需求

### 3.1 FR-1 候选发现与类型识别

- **FR-1.1 枚举**：通过 SimpleFileSystem 打开 `\EFI\MW\` 目录并枚举目录项，收集
  文件名匹配 `splash.*` 的普通文件；忽略子目录、空文件、不可读文件及名称超长项。
- **FR-1.2 内容嗅探**：对每个候选读取文件头（必要时读取完整文件做结构校验），按
  内容归类为「视频/动态媒体」「静态图片」或「未知/不支持」。
- **FR-1.3 优先级**：

  1. **视频/动态媒体**（MP4/MJPEG、GIF、VBG，见 Q2）；
  2. **静态图片**（PNG、BMP、JPEG，见 Q2）；
  3. **内嵌默认 logo**（`src/SplashLogo.h`）。

- **FR-1.4 多候选选择规则**：
  - 同一类别存在多个候选时，按文件名字典序（大小写不敏感、升序）逐个尝试；
  - 候选读取/识别/初始化失败 → 尝试同类别下一个候选；
  - 同类别全部失败 → 降级到下一类别；
  - 全部失败 → 使用内嵌默认 logo；
  - 任何情况下均不得因候选文件问题卡死或跳过链式加载。
- **FR-1.5 日志**：调试构建（`-DMW_SPLASH_DEBUG`）输出候选文件名、识别结果、失败
  原因、尺寸、帧数、耗时；默认构建不输出（错误路径沿用现有 `Print` 行为）。

### 3.2 FR-2 媒体格式支持范围

> 下表为本期最终支持范围（见第 7 节 Q2 确认结果），当前实现已全部落地（见第 5 节）。

| 类别 | 格式 | 内容识别依据 | 说明 |
|---|---|---|---|
| 视频/动态 | **MP4（ISO BMFF）** | 偏移 4..7 为 `ftyp` | **仅支持 MJPEG 视频轨**（`jpeg` / `mjpa` / `mjpb`，baseline JPEG 解码）；**不支持 H.264/H.265/HEVC**（`avc1`/`hev1`/`hvc1` 直接拒绝）；无音频；只播放一遍 |
| 视频/动态 | **GIF87a/89a** | 偏移 0..2 为 `GIF` | 动画 GIF 按“视频/动态媒体”类别优先于静态图片；支持 LZW、透明、帧处置（disposal）、帧延时与循环字段（但仍只播放一遍） |
| 视频/动态 | **VBG** | 偏移 0..7 为 `VISORVBG` | Visor 背景格式 v1–v3（JPEG 关键帧 + 全帧差分/瓦片量化差分/运动补偿，DEFLATE 压缩）；由 `tools/vbg_encode.py` 生成；见 Q2 |
| 静态图片 | **PNG** | 89 50 4E 47 0D 0A 1A 0A | 参考解码器支持：8/16-bit 灰度、8-bit RGB、8-bit 灰度+Alpha、8-bit RGBA、非隔行与 Adam7 隔行；**不支持调色板 PNG**（color type 3，见 Q13） |
| 静态图片 | **BMP** | `BM` | 未压缩 24/32bpp、正向（bottom-up）BMP；不支持 RLE/压缩、top-down |
| 静态图片 | **JPEG（baseline）** | `FF D8` | 复用 MJPEG 解码器；不支持 progressive JPEG（`SOF2`）；Visor 原版静态加载不含 JPEG，已按 Q2 纳入 |
| 默认兜底 | 内嵌 1bpp logo | 不可用时 | `src/SplashLogo.h`，保持现有绘制方式 |

**大小与安全上限（Q7 已确认）**：

- 媒体文件大小 ≤ 256 MiB（图片/视频统一上限）；
- 单帧/图片宽、高 ≤ 8192 像素，单帧像素总数 ≤ `16×1024×1024`（16M 像素）；
- 视频/GIF/VBG 帧数 ≤ 16384；
- 帧延时：MP4 取容器 `stts`（1–60000 ms）；GIF 取 `delay_cs×10 ms`（`delay_cs ≤ 1`
  按 100 ms，上限 60000 ms）；播放调度最小帧间隔 10 ms；
- 超出上限视为该候选失败并降级；所有尺寸/偏移/长度运算必须先做溢出检查，再分配内存。

### 3.3 FR-3 画面呈现与播放

- **全屏显示**：媒体画面铺满整个 GOP 帧缓存；保持宽高比，不拉伸变形。
  - 建议采用与 Visor 背景一致的 **cover**（等比铺满、溢出部分居中裁剪）；
  - 如偏好完整不裁剪，可改 **contain**（等比适配、空白处填充黑色）。
  - 最终采用 **cover**（见 Q4）。
- **帧播放（视频/GIF/VBG）**：从第 1 帧开始顺序播放，**只播放一遍**，忽略文件内循环标志；
  每帧按文件内延时显示；解码/上屏落后时允许跳帧追赶（单次最多跳过 8 帧，参考
  Visor），但**必须显示最后一帧并等其帧延时结束**后才跳转。
- **静态图片**：解码完成后立即显示；从首帧显示完成起停留 3000 ms。
- **内嵌默认 logo**：保持现有黑底居中绘制方式；是否也停留 3 秒见 Q1。
- **像素格式**：支持 GOP 的 `PixelBlueGreenRedReserved8BitPerColor`、
  `PixelRedGreenBlueReserved8BitPerColor`、`PixelBitMask` 三种可直写格式（沿用现有
  实现约定）；内部统一 32 位 RGB(A) 画布，写屏时转换为目标 GOP 格式。
  `PixelBltOnly` 或无可用帧缓存时跳过媒体与等待，直接链式加载。
- **不叠加内容**：媒体画面即完整 splash，不叠加内嵌 logo、文字、进度条或按键提示。
- **透明通道**：带 Alpha 的图片与黑色背景合成（不透明显示）；不做窗口透明。

### 3.4 FR-4 时序与跳转

| 场景 | 结束条件 | 结束动作 |
|---|---|---|
| 视频/动态媒体 | 最后一帧按其帧延时显示完毕 | 释放媒体资源 → 链式加载主程序 |
| 静态图片 | 首帧显示完成起满 3000 ms | 释放媒体资源 → 链式加载主程序 |
| 视频/静态图片播放/停留中 | 用户按任意键 | 立即结束 → 释放资源 → 链式加载主程序 |
| 默认内嵌 logo（无可用媒体） | 建议保持现状立即跳转；是否 3s 见 Q1 | 链式加载主程序 |

- **计时起点**：文件读取与首帧解码不计入 3 秒或视频时长；从首帧显示完成开始计时。
- **跳转动作**：沿用 `StartMainProgram` 的现有逻辑（`LoadImage` + `StartImage`），
  路径优先 `\EFI\MW\MW.<arch>.efi`，回退 `\EFI\MW\MW.efi`。
- **资源释放**：跳转前释放全部媒体缓冲、解码器状态与画布（避免挤占主程序加载内存）。
- **主程序缺失**：沿用现有错误输出与返回码，不因媒体处理而改变。
- **预加载**：本期在媒体结束（或跳过）之后才执行链式加载；播放期间预加载主程序
  不作为本期要求（见 Q11）。

### 3.5 FR-5 任意键跳过

- 在媒体播放和静态图片停留期间轮询 `ST->ConIn->ReadKeyStroke()`；任意键（字符键、
  Enter、Esc、空格、方向键等）均触发立即结束。
- 轮询间隔建议 10–20 ms，最大不超过 50 ms（保证按键响应及时）。
- 播放开始前应清空 `ConIn` 中已排队的按键（建议，防止开机阶段误按导致一进入就跳过；
  见 Q6）。
- `ST->ConIn == NULL` 或读取失败时：忽略按键检测，仅按时间自动结束。
- 按键跳过为“立即结束”，不等待当前帧延时；释放资源后直接链式加载。

### 3.6 FR-6 健壮性与错误回退

- **候选级回退**：文件不存在/打不开/格式未知/首帧解码失败/超限/内存不足 → 尝试
  下一个候选；最终回退内嵌 logo。
- **播放中错误**：中间帧解码失败时保持上一帧直到该帧延时结束（参考 Visor 行为），
  或提前结束播放并跳转；不得崩溃或卡死。
- **恶意/损坏输入**：所有解析必须做尺寸、偏移、长度、数量校验与整数溢出检查，
  先校验后分配/访问；不得越界读写；候选失败不得导致重启循环或死机。
- **内存管理**：每次失败路径和结束路径都释放已分配内存；禁止递归/无界内存增长。
- **系统状态**：除最终链式加载主程序外，不写盘、不改 NVRAM、不切换显示模式。

### 3.7 FR-7 兼容性、构建与安全

- **架构**：保持 X64 / IA32 / AArch64 三架构可构建（gnu-efi，项目内 vendored）；
  不引入新的第三方构建依赖。
- **构建**：`make` / `make ARCH=ia32` / `make ARCH=aarch64` 继续可用；解码器源码随
  仓库提供，按来源许可标注（见第 4.3 节）。
- **调试**：`MW_SPLASH_DEBUG` 可选输出调试日志；正常构建无调试输出。
- **Secure Boot**：加载器本身按现有流程签名；`splash.*` 作为普通数据文件读取，本期
  不做签名/哈希校验（是否需要校验见 Q12）。

---

## 4. 参考实现调研：Visor-BootManager

> 调研来源：`https://github.com/IO-ZetZor/Visor-BootManager`，提交
> `2b03e996a10ff9e82cd58feb094fa1b1376d3679`。以下仅作实现参考，最终以本需求约定为准。

### 4.1 现有能力摘要

| 能力 | Visor 实现 | 关键限制 |
|---|---|---|
| 格式识别 | `gui_image.c`：PNG（8 字节签名）/ BMP（`BM`）；`gui_load_anim()`：VBG（`VISORVBG`）、MP4（偏移 4..7 `ftyp`）、GIF（`GIF`） | 背景路径先按扩展名判断动画类型，再在解码加载函数内按内容判断；本项目要求完全按内容识别 |
| 静态图片 | `png_decoder.c`（含自带 DEFLATE/PNG 解压）+ `gui_image.c` 内 BMP 解析 | PNG 不支持调色板（color type 3）；BMP 仅未压缩 24/32bpp |
| GIF | `gif_decoder.c`：LZW、透明、disposal、循环计数；上限 4096 帧 / 16M 像素 / 8192 尺寸 | 帧延时 `delay_cs×10ms`，`delay_cs ≤ 1` 取 100ms，上限 60000ms |
| MP4 | `mp4_decoder.c` + `mjpeg_decoder.c`：解析 `moov`/`trak`/`stbl`/`stsz`/`stts`/`stsc`/`stco`/`co64`/`stsd`，解码 MJPEG 帧 | **仅 MJPEG**；显式拒绝 `avc1`/`hev1`/`hvc1`（提示转码 MJPEG）；不支持音频；文件上限 512MiB、帧数上限 16384、尺寸上限 8192、像素上限 16M；支持按目标屏幕做 1/2、1/4、1/8 降采样 |
| MJPEG | `mjpeg_decoder.c`：baseline JPEG，SOF0/SOF1，8-bit，1 或 3 分量，支持 DHT/DQT/DRI/重启区间 | progressive（SOF2）等不支持；`jpeg_parse_header` 会跳过 JPEG 前置字节查找 SOI |
| VBG | `vbg_decoder.c` + `tools/vbg_encode.py`：`VISORVBG` 格式 v1–v3；帧类型 0=JPEG 关键帧、1=全帧差分（DEFLATE）、2=瓦片量化差分、3=瓦片差分 + 运动补偿 | Visor 专用格式；编码工具需 Python3 + numpy + ffmpeg；解码复用 PNG 的 DEFLATE 解压 |
| 动画调度 | `anim.c` 分派；`gui_background.c`/`gui_intro.c` 计时与绘制；`gui_intro.c` 用 `ReadKeyStroke` 轮询按键、时长上限 5s、250ms 淡入、aspect-fit | 背景会循环播放；intro 结束是进入菜单而非加载主程序；本项目为一次性播放并加载主程序 |

参考代码规模（Visor 上游文件）：`mjpeg_decoder.c` 631 行、`mp4_decoder.c` 359 行、
`gif_decoder.c` 495 行、`png_decoder.c` 683 行、`vbg_decoder.c` 380 行、`anim.c`
39 行；Visor `features.json` 中 `anim_gif` 约 6KB（x86_64）、`anim_mp4` 约 19KB
（x86_64，`text+rodata+data`，不含 PNG/GUI 公共部分）。

### 4.2 与本需求的差异

1. **播放次数**：Visor 背景循环播放；本需求为一次性播放，结束/超时即加载主程序。
2. **结束去向**：Visor intro 结束后进入菜单；本需求结束后始终链式加载
   `MW.<arch>.efi`。
3. **格式判定**：本需求要求完全不依赖扩展名（`splash.*` 任意后缀，按内容识别）。
4. **超时策略**：本需求视频按实际播放完毕，静态图片固定 3 秒；不设 Visor 的 5 秒
   全局上限（但受文件自身帧数与帧延时上限约束）。
5. **按键**：Visor 用 `ReadKeyStroke` 跳过 intro；本需求相同，且适用于静态图片停留
   阶段。
6. **VBG**：已纳入（Q2）：移植 `vbg_decoder.c` 与 `tools/vbg_encode.py`，保留 `VISORVBG` 魔数/格式以兼容 Visor 生成的 VBG 文件。

### 4.3 移植与许可合规（已落实）

- Visor-BootManager 采用 **BSD-2-Clause** 许可（Copyright (c) 2026, IO-ZetZor），
  与本项目 MIT 许可兼容；本项目继续以 MIT 发布自有代码，移植文件维持
  BSD-2-Clause。
- 已移植文件（`mjpeg_decoder.c`、`mp4_decoder.c`、`gif_decoder.c`、`png_decoder.c`、
  `vbg_decoder.c`、`anim.c`、`anim.h`、`anim_decode.h`、`src/splash_wc.c`、
  `tools/vbg_encode.py`）：
  - 文件头保留原版权声明，并注明来源 URL、上游提交
    `2b03e996a10ff9e82cd58feb094fa1b1376d3679`、SPDX 标识（BSD-2-Clause）与修改说明；
  - 仓库保留与上游一致的许可全文 `LICENSES/BSD-2-Clause.txt`；`NOTICE` 汇总第三方
    文件清单、归属与再分发要求；
  - 不删除原版权声明；不使用作者名义背书。
- `jpeg_image.c`、`bmp_decoder.c` 为 mw-splash 自行编写的适配代码（MIT）；其中
  `bmp_decoder.c` 仅参考 Visor 的 BMP 支持范围，代码独立实现。
- 移植时已剥离 Visor 的 GUI/配置/字体/音频依赖，并将内存与日志接口适配到 gnu-efi
  （`AllocatePool`/`FreePool`、`MW_DBG` 等）。
- 二进制分发：随附 `LICENSE`、`NOTICE` 与 `LICENSES/BSD-2-Clause.txt`，以满足
  BSD-2-Clause 第 2 条对文档/随附材料的要求。
- VBG 已采用：同时移植了 `tools/vbg_encode.py`（Python + numpy + ffmpeg 生成侧
  依赖），保留 `VISORVBG` 魔数/格式以兼容 Visor 生成的 VBG 文件（Q2）。

---

## 5. 实现方案（已落地）

已落地模块（位于 `src/`，保持 gnu-efi 构建）：

- `splash_media.c` / `splash_media.h`：`\EFI\MW\splash.*` 枚举、内容嗅探、分类/排序、候选循环与播放/停留调度；
- `decoders/`：PNG、BMP、GIF、JPEG/MJPEG、MP4 容器、VBG 解码器与 `anim.c` 分派；
- `tools/vbg_encode.py`：VBG 编码工具（从视频生成 `.vbg`，需 Python 3 + numpy + ffmpeg）；
- `splash_gfx.c` / `splash_gfx.h`：GOP 表面定位、内嵌 logo 绘制、cover 渲染；32 位 ARGB 回缓冲 + 呈现择优（BGRA `CopyMem` / RGBA swap / GOP `Blt`）、不透明媒体快路径与 BitMask 预计算查找表；
- `splash_wc.c` / `splash_wc.h`：帧缓存 WC 设置（CPU Arch Protocol；x86_64 另尝试 MTRR/PAT，移植自 Visor-BootManager）；
- `splash_input.c` / `splash_input.h`：单调微秒/毫秒时钟（x86 TSC / AArch64 CNTVCT）与 `ConIn` 按键轮询。

启动流程：

1. `InitializeLib()` 后，打开 `\EFI\MW\` 枚举 `splash.*` 候选；
2. 按「视频 > 图片 > 内嵌 logo」及文件名字典序逐个尝试：
   - 读取文件并嗅探内容；
   - 初始化解码器并解码首帧/静态图；
   - 首帧成功 → 显示首帧，进入播放/停留循环；
   - 失败 → 释放资源，尝试下一候选；
3. 播放/停留循环：轮询按键、按帧延时推进、静态图等待满 3000 ms；
4. 结束（自然结束/超时/按键）→ 释放所有媒体资源 → 调用现有
   `StartMainProgram()` 链式加载主程序；
5. 若全部候选失败 → 走现有内嵌 logo 路径（是否延时见 Q1）。

---

## 6. 验收标准（测试矩阵）

| # | 场景 | 期望结果 |
|---|---|---|
| 1 | 无 `splash.*` 文件 | 内嵌 logo → 链式加载主程序（行为建议与现状一致/或按 Q1 确认）；不崩溃 |
| 2 | `splash.png`（如 1280×800） | 全屏等比显示；首帧起停留 3000ms（±100ms）→ 链式加载；无拉伸/花屏 |
| 3 | `splash.bmp` / `splash.jpg`（若确认支持） | 同 2 |
| 4 | `splash.gif` 动画 | 按帧延时播放一遍（不循环）→ 链式加载 |
| 5 | `splash.mp4`（MJPEG） | 按帧延时播放一遍 → 链式加载；最后一帧显示完整 |
| 6 | 播放/停留中按任意键 | 立即结束 splash → 链式加载（响应 ≤ 100ms）；资源释放无泄漏 |
| 7 | 同时存在 `splash.png` 与 `splash.mp4` | 播放视频；视频损坏/不支持时回退显示图片 |
| 8 | `splash.dat` 内容为 PNG；`splash.png` 内容为 MP4 | 分别按图片 / 视频正确处理（内容识别，不看扩展名） |
| 9 | H.264/H.265 MP4（或其它不支持格式） | 识别失败并跳过 → 尝试图片 → 内嵌 logo；不卡死 |
| 10 | 损坏/截断/超限/零字节文件 | 逐个回退，最终内嵌 logo 并正常链式加载；无越界/崩溃/重启循环 |
| 11 | GOP `PixelBltOnly` 或无可用帧缓存 | 跳过媒体播放与等待，直接链式加载 |
| 12 | 主程序不存在 | 沿用现有错误提示/返回码，行为不因媒体改变 |
| 13 | X64 / IA32 / AArch64 构建 | `make` 三架构均通过；QEMU + 系统 OVMF 冒烟验证（抓屏/时间测量） |
| 14 | Secure Boot 签名的加载器 | 签名加载器正常运行；媒体读取不影响 Secure Boot 流程 |
| 15 | `splash.vbg`（v1–v3：关键帧 / flat delta / 瓦片差分 / 运动补偿） | 按帧延时播放一遍 → 链式加载；任意键可跳过；损坏时回退下一候选 |

时间容差建议：静态图片停留 3000ms 允许 ±100ms；视频总时长误差不超过约 1 帧 +
100ms（不计文件读取/首帧解码时间）。

> 测试媒体样例：仓库 `test/media/` 提供各格式/解码变体的 12 个合成样例（`splash.*`），
> 清单、预期颜色/时长与部署方法见 `test/README.md`；全部样例已在 QEMU 中验证通过。

---

## 7. 决策记录（2026-12-26：用户确认继续，按建议默认项实施）

> 实现结果：按本表“建议默认”执行；其中 Q2 的静态 JPEG 已纳入（复用 MJPEG 解码器），
> VBG 已按后续要求纳入（`vbg_decoder.c` + `tools/vbg_encode.py`，保留 `VISORVBG` 兼容），
> 调色板 PNG 未纳入。

| 编号 | 问题 | 确认结果（按建议默认） | 影响 |
|---|---|---|---|
| **Q1** | 无任何可用 `splash.*` 时，内嵌默认 logo 是否也停留 3 秒且可按任意键跳过？ | **保持现状：不延时，立即链式加载** | 默认开机延迟/交互一致性 |
| **Q2** | 首期支持范围：PNG/BMP + GIF + MP4(MJPEG) 是否足够？是否加入静态 JPEG？是否移植 VBG？ | **PNG/BMP/GIF/MP4(MJPEG)/VBG + 静态 JPEG；调色板 PNG 不纳入** | 代码规模、工具链、兼容性 |
| **Q3** | GIF 动画归类为“视频（动态媒体）优先于静态图片”，还是归类为“图片”？ | **按视频/动态媒体**（播放一遍） | 多候选优先级 |
| **Q4** | 全屏缩放方式：cover（等比铺满、居中裁剪）还是 contain（完整显示、留黑边）？ | **cover**（与 Visor 背景一致） | 画面裁剪/黑边效果 |
| **Q5** | 同时存在多个 `splash.*` 时的同类别选择顺序？ | **按文件名字典序升序逐个尝试**，失败继续下一个 | 确定性 |
| **Q6** | 播放开始前是否清空 `ConIn` 中已排队的按键？ | **清空**（仅播放开始后按键才跳过） | 误触行为 |
| **Q7** | 文件/尺寸上限：256 MiB、8192×8192、16M 像素、16384 帧是否接受？ | **接受**（超限回退；文件上限后续由 128 MiB 调整为 256 MiB） | 内存安全与可用性 |
| **Q8** | 是否接受“无音频、无文字提示、无淡入淡出、只播放一遍”？ | **接受** | 功能边界 |
| **Q9** | 是否要求 VBG（则需同时移植编码工具，并决定是否保留 `VISORVBG` 魔数/名称）？ | **已纳入**：移植 `vbg_decoder.c` 与 `tools/vbg_encode.py`，保留 `VISORVBG` 兼容 | 工具链/许可/品牌 |
| **Q10** | 是否只匹配 `splash.<非空后缀>`？无扩展名的 `splash` 是否也匹配？ | **只匹配 `splash.*`**（`splash.` 后至少 1 个字符） | 文件命名规则 |
| **Q11** | 是否需要播放期间预加载主程序（隐藏 LoadImage 耗时）？ | **本期不做**，媒体结束后再链式加载 | 实现复杂度与总启动时间 |
| **Q12** | 是否需要校验 `splash.*`（签名/哈希）？ | **不校验**（只做解析安全边界） | 安全性与使用便利 |
| **Q13** | PNG 调色板（color type 3）是否必须支持？ | **首期按 Visor 能力不支持**，后续按需扩展 | 用户 PNG 兼容性 |
| **Q14** | 媒体文件不存在/全部失败时是否保留现有 `MW.<arch>.efi` → `MW.efi` 回退顺序？ | **保留** | 兼容现有部署 |

---

## 8. 参考文件清单（Visor-BootManager，实现阶段参考）

> 实现状态：已移植 `mjpeg_decoder.c`、`mp4_decoder.c`、`gif_decoder.c`、`png_decoder.c`、
> `vbg_decoder.c`、`anim.c`、`anim.h`、`anim_decode.h` 到 `src/decoders/`，并移植
> `tools/vbg_encode.py`；所有移植文件均保留原版权声明、SPDX 标识、来源 URL、上游提交
> 与修改说明，许可全文见 `LICENSES/BSD-2-Clause.txt`，归属汇总见 `NOTICE`。
> 新增 `jpeg_image.c`（静态 JPEG 适配）与 `bmp_decoder.c`（BMP 适配，独立实现）。

| 文件 | 用途 |
|---|---|
| `src/decoders/mjpeg_decoder.c` | baseline JPEG / MJPEG 帧解码 |
| `src/decoders/mp4_decoder.c` | MP4 容器解析（`stbl` 采样表、MJPEG 轨道） |
| `src/decoders/gif_decoder.c` | GIF 动画解码 |
| `src/decoders/png_decoder.c` | PNG 解码及 DEFLATE 解压（VBG 亦复用） |
| `src/decoders/vbg_decoder.c` | VBG 解码（v1–v3，复用 PNG 的 DEFLATE 解压） |
| `src/decoders/anim.c` | 动画解码分派 |
| `src/include/anim.h`、`src/include/anim_decode.h` | 动画/解码内部结构 |
| `src/gui/gui_image.c` | 内容嗅探与 BMP 解码参考 |
| `src/gui/gui_intro.c` | 播放循环、按键轮询、计时/缩放参考 |
| `tools/vbg_encode.py` | VBG 编码工具 |
| `LICENSE` | 上游 BSD-2-Clause 许可文本（本项目副本：`LICENSES/BSD-2-Clause.txt`） |

---

## 9. 变更记录

| 日期 | 说明 |
|---|---|
| 2026-12-26 | 初稿：基于 Visor-BootManager 调研整理需求、格式边界、待确认项与验收标准（未开始编码） |
| 2026-12-26 | 按建议默认项完成实现：新增 `src/splash_media.c`、`splash_gfx.c`、`splash_input.c`、`src/decoders/`；通过三架构构建与 QEMU 全场景验证（图片/GIF/MP4、优先级、降级、按键跳过、cover 缩放、3 秒停留） |
| 2026-12-26 | 继续移植 Visor 同等媒体能力：新增 `src/decoders/vbg_decoder.c`（VBG v1–v3：关键帧/flat delta/瓦片差分/运动补偿）与 `tools/vbg_encode.py`，识别 `VISORVBG` 并纳入视频优先级；QEMU 验证 v1/v3、含/不含运动补偿、按键跳过、优先级与损坏回退 |
| 2026-12-26 | 移植许可复核：统一 VBG 相关文档/注释表述，补充源文件归属、`NOTICE`/`LICENSES` 引用与源代码/二进制再分发随附要求 |
| 2026-12-26 | 新增 `test/media/` 合成测试媒体（PNG/PNG-Alpha/BMP24/BMP32/JPEG/JPEG-Gray/GIF/MP4/VBG v1–v3）与 `test/gen_test_media.py`，附 `test/README.md` 说明；全部样例经 QEMU 验证 |
| 2026-12-26 | 播放输出性能优化：采用 Visor 风格回缓冲渲染 + 帧缓存 WC（`splash_wc.c`）+ CopyMem/GOP Blt 呈现择优、不透明媒体快路径与 BitMask 查找表；QEMU 全部测试媒体回归通过 |
| 2026-12-26 | 文档措辞调整：3.2 节改为“已确认/已落地的最终支持范围”，移除“初版建议”及“建议上限”等过期表述 |
| 2026-12-26 | 媒体文件大小上限由 128 MiB 调整为 256 MiB（`MW_SPLASH_MAX_FILE_SIZE`，图片/视频统一上限）；同步 README 与需求文档 |
