# mw-splash

云固件（Multiware）自定义开机画面（splash）引导加载器。

`mw-splash` 是 ESP 上的 UEFI 默认引导文件（`EFI/BOOT/BOOTX64.EFI` / `BOOTIA32.EFI` /
`BOOTAA64.EFI`）：进入后优先查找并播放/显示 ESP 上的自定义媒体 `\EFI\MW\splash.*`
（视频优先、图片其次，按内容识别格式），没有可用媒体时显示内嵌 logo；随后链式加载
云固件主程序 `\EFI\MW\MW.<arch>.efi`（不存在时回退 `\EFI\MW\MW.efi`）。

本项目由 Multiware 云固件引导加载器移植而来，改用 **gnu-efi** 构建，并且
**gnu-efi 源码已随仓库内置**（`third_party/gnu-efi/`）——无需配置 EDK2 环境，也无需
单独安装 gnu-efi 包，在 Linux / WSL 下执行 `make` 即可得到可引导的 EFI 应用。

## 特性

- 自动查找 ESP 的 `\EFI\MW\splash.*`，按**文件内容**识别格式（扩展名不参与判断）；
- 优先级：视频/动态媒体（MP4/MJPEG、GIF、VBG）> 静态图片（PNG、BMP、JPEG）> 内嵌 logo；
- 视频/GIF/VBG 播放一遍后链式加载主程序；静态图片从首帧显示起停留 3 秒后加载；
- 播放/停留期间按任意键立即结束 splash，直接跳转主程序；
- 媒体损坏/不支持/超限时逐级降级回退，不阻塞主程序启动；
- 内嵌 1bpp PackBits RLE logo 兜底（运行期行程解码并按位直写，不分配缩放缓冲）；
- 支持 BGRA / RGBA / BitMask 三种 GOP 像素格式；媒体按 cover（等比铺满、居中裁剪）全屏显示；
- 采用 Visor 风格输出优化：可缓存 32 位 ARGB 回缓冲渲染、帧缓存 WC（CPU Arch；x86_64 额外尝试 MTRR/PAT）、BGRA `CopyMem` / RGBA 位运算 swap / GOP `Blt` 自动择优呈现、不透明媒体快路径与 BitMask 预计算查找表；
- 链式加载 `\EFI\MW\MW.<arch>.efi`，不存在时回退 `\EFI\MW\MW.efi`；
- 支持 X64 / IA32 / AArch64 三种架构；
- 无 EDK2 依赖、无外部网络依赖（gnu-efi 已内置）。

## 目录结构

| 路径 | 说明 |
|---|---|
| `src/mw-splash.c` | 入口与主程序链式加载（路径回退、错误处理） |
| `src/splash_media.c` | `\EFI\MW\splash.*` 发现、内容嗅探、候选排序与播放/停留调度 |
| `src/splash_gfx.c` | GOP 表面定位、内嵌 logo 绘制、cover 渲染、回缓冲与呈现（CopyMem / swap / GOP Blt） |
| `src/splash_wc.c` | 帧缓存写合并（WC）设置：CPU Arch Protocol；x86_64 另尝试 MTRR/PAT |
| `src/splash_input.c` | 单调微秒/毫秒时钟、任意键跳过检测 |
| `src/decoders/` | 解码器：PNG/BMP/JPEG、GIF、MJPEG/MP4、VBG（含 Visor 移植文件，见许可） |
| `src/SplashLogo.h` | 内嵌 logo 数据（**生成物**，由 `make logo` 生成，勿手改） |
| `src/MwVersion.h` | mw-splash 版本号（独立维护） |
| `assets/mw-logo.png` | 内嵌 logo 源图（换图后运行 `make logo`） |
| `tools/gen_splash_logo.py` | 内嵌 logo 生成器（需 Python 3 + Pillow，仅生成期使用） |
| `tools/vbg_encode.py` | VBG 背景编码工具（来自 Visor-BootManager；需 Python 3 + numpy + ffmpeg，仅生成期使用） |
| `test/media/` | 各支持格式/解码变体的测试媒体样例（`splash.*`，说明见 `test/README.md`） |
| `test/gen_test_media.py` | 测试媒体生成脚本（重新生成 `test/media/`） |
| `test/README.md` | 测试媒体清单、预期颜色/时长与部署方法 |
| `third_party/gnu-efi/` | 内置的 gnu-efi 源码（含许可，见其 `LICENSE` 与 `third_party/README.md`） |
| `NOTICE` | 第三方代码归属、品牌声明与再分发要求 |
| `LICENSES/BSD-2-Clause.txt` | 移植自 Visor-BootManager 的解码器与工具文件许可文本（BSD-2-Clause 全文） |
| `Makefile` | 使用内置 gnu-efi 构建（X64 / IA32 / AArch64） |
| `docs/SPLASH_MEDIA_REQUIREMENTS.md` | 动态背景/视频支持的需求、设计与验证说明 |

## 构建（Linux / WSL）

依赖：`gcc`、GNU binutils（`ld` / `objcopy`）、`make`。不需要 EDK2，也不需要系统
安装 gnu-efi。

```bash
# X64（默认）→ build/x86_64/mw-splash.efi
make

# IA32 → build/ia32/mw-splash.efi（需要主机支持 gcc -m32，即 gcc-multilib）
make ARCH=ia32

# AArch64 → build/aarch64/mw-splash.efi（需要 aarch64-linux-gnu- 工具链）
make ARCH=aarch64
# 如交叉前缀不同可覆盖：
make ARCH=aarch64 CROSS_COMPILE=/opt/gcc-arm64/bin/aarch64-linux-gnu-

# 清理
make clean
```

首次构建会在 `third_party/gnu-efi/` 内编译出对应架构的 `libefi.a`、
`libgnuefi.a`、`crt0-efi-<arch>.o`（均为构建产物，已被 `.gitignore` 忽略）。

> 说明：`make` 允许通过 `CC` / `LD` / `OBJCOPY` 覆盖工具链；`EXTRA_CFLAGS` 可追加
> 编译选项（如 `make EXTRA_CFLAGS=-DMW_SPLASH_DEBUG`）。

## 安装 / 部署

```bash
# 直接安装为 ESP 上的默认引导文件（按架构自动命名 BOOTX64.EFI / BOOTIA32.EFI / BOOTAA64.EFI）
make install DESTDIR=/path/to/esp-rootholder

# 或手工复制
cp build/x86_64/mw-splash.efi /path/to/esp/EFI/BOOT/BOOTX64.EFI
```

主程序需存在于同一 ESP 的 `\EFI\MW\MW.<arch>.efi`（例如 `MW.x64.efi`）；没有后缀的
`\EFI\MW\MW.efi` 作为兼容回退路径。

> Secure Boot 开启时，请使用固件自己的签名流程对生成的 EFI 文件签名（例如使用
> `sbsign` 等 UEFI 签名工具）；未签名文件在用户模式（User Mode）下不会被加载。

## 自定义 splash

### 图片 / 视频背景（`\EFI\MW\splash.*`）

把背景媒体放入 ESP 的 `\EFI\MW\` 目录，文件名以 `splash.` 开头即可（如
`splash.mp4`、`splash.png`、`splash.dat`）。扩展名**不参与**格式判断，加载器按文件
内容识别实际格式。

- 搜索范围：加载器所在 ESP 的 `\EFI\MW\` 直接子文件（大小写不敏感，不递归子目录）；
- 优先级：**视频/动态媒体 > 静态图片 > 内嵌 logo**；同类别多个候选按文件名升序逐个
  尝试，失败继续下一个，全部失败回退内嵌 logo；
- 视频/GIF/VBG 只播放一遍，播完后链式加载主程序；静态图片从首帧显示起停留 **3 秒**后
  链式加载；
- 播放/停留期间按**任意键**立即结束 splash 并跳转主程序；
- 无可用 GOP 帧缓存时跳过媒体播放与等待，直接链式加载；
- 解码失败、格式不支持或超出上限时自动降级，不会卡死或阻止主程序启动。

| 类别 | 支持格式 | 说明 |
|---|---|---|
| 视频/动态 | **MP4（ISO BMFF）** | 视频轨必须为 **MJPEG**（baseline JPEG）；不支持 H.264/H.265/HEVC；无音频（静音）；可用 `ffmpeg -c:v mjpeg` 转码 |
| 视频/动态 | **GIF87a/89a** | 动画 GIF 按动态媒体处理（优先于静态图片）；支持透明/帧处置/帧延时；只播放一遍 |
| 视频/动态 | **VBG** | Visor 背景格式 v1–v3（魔数 `VISORVBG`）：JPEG 关键帧 + 瓦片量化差分 + 可选运动补偿（DEFLATE 压缩），体积小、解码快；由 `tools/vbg_encode.py` 生成；只播放一遍 |
| 静态图片 | **PNG** | 8/16-bit 灰度、8-bit RGB、8-bit 灰度+Alpha、8-bit RGBA、非隔行与 Adam7；不支持调色板 PNG |
| 静态图片 | **BMP** | 未压缩 24/32bpp、bottom-up |
| 静态图片 | **JPEG** | baseline（SOF0/SOF1）；不支持 progressive |

限制：文件 ≤256 MiB；单帧尺寸 ≤8192×8192、像素总数 ≤16M、帧数 ≤16384；媒体画面
按 cover（等比铺满、居中裁剪）全屏显示，不叠加文字/logo，无音频，不支持调色板 PNG。
详细需求、格式边界与验收矩阵见
[`docs/SPLASH_MEDIA_REQUIREMENTS.md`](docs/SPLASH_MEDIA_REQUIREMENTS.md)。

生成 VBG 背景（需 `ffmpeg`/`ffprobe`、Python 3 + numpy）：

```bash
python3 tools/vbg_encode.py input.mp4 splash.vbg --fps 10 --scale 640x360
# 关闭运动补偿（体积略大，编码更快）：
python3 tools/vbg_encode.py input.mp4 splash.vbg --fps 10 --scale 640x360 --mv-range 0
```

仓库内提供所有支持格式的最小合成测试媒体，位于 `test/media/`（每个子目录一个
`splash.*` 样例，覆盖 PNG/PNG-Alpha/BMP24/BMP32/JPEG/JPEG-Gray/GIF/MP4/VBG v1–v3）；
预期颜色、耗时与部署方法见 [`test/README.md`](test/README.md)，可用
`python3 test/gen_test_media.py` 重新生成。

### 内置 logo（无可用媒体时的默认画面）
1. 替换 `assets/mw-logo.png`（建议使用黑白 logo；生成器会从四周 flood fill 去除外侧
   白底，再二值化并缩放到 512×512，最后 1bpp 打包 + PackBits RLE）；
2. 重新生成头文件并构建：

```bash
# 需要 Pillow：pip install pillow（仅生成期需要）
make logo     # 等价于：python3 tools/gen_splash_logo.py
make
```

也可以直接编辑/替换 `src/SplashLogo.h`（保持 `MW_SPLASH_LOGO_SIZE`、
`MW_SPLASH_LOGO_BYTES_PER_ROW`、`MW_SPLASH_LOGO_PACKED_SIZE`、`MW_SPLASH_LOGO_RLE_SIZE`
与 `mSplashLogoRle` 一致即可），再执行 `make`。

生成器参数可调：

```bash
python3 tools/gen_splash_logo.py --help
python3 tools/gen_splash_logo.py assets/mw-logo.png src/SplashLogo.h --size 512 --threshold 128
```

## 调试

默认不输出调试日志（与 EDK2 RELEASE 构建行为一致），仅打印错误信息。需要排障时可
开启调试输出（经 ConOut 输出）：

```bash
make EXTRA_CFLAGS=-DMW_SPLASH_DEBUG
```

## 与 Multiware 原引导加载器的关系

- 行为与原引导加载器一致：同样的 splash 绘制（内嵌 RLE logo）与同样的链式加载
  路径回退逻辑；媒体输出另采用 Visor 风格的回缓冲 + WC/`CopyMem`/GOP `Blt` 优化；
- 构建方式独立：改用 gnu-efi（C11 `u"..."` 字符串、`uefi_call_wrapper` 调用 UEFI
  服务），不再依赖 EDK2 的 `UefiLib` / `BaseLib` / `DevicePathLib` 等库；
- 版本号由 mw-splash 独立维护（`src/MwVersion.h`）。

## 已验证

- 构建：Ubuntu 22.04（WSL2）、GCC 11.4、binutils 2.38 下 X64 / IA32 / AArch64 均无告警
  编译链接通过；
- QEMU q35 + 系统 `/usr/share/OVMF/`（1280×800）实测：
  - 无媒体：内嵌 logo 居中显示并快速链式加载 `\EFI\MW\MW.x64.efi`；
  - PNG（含透明/灰度）/ BMP（24/32bpp）/ JPEG：全屏 cover 显示，停留约 3 秒后加载；
  - GIF（3 帧 900ms）与 MJPEG MP4（2 秒）：按帧播放一遍后加载；
  - VBG（v3 含运动补偿/无运动补偿、v2、v1 flat delta）：按帧播放后加载，按键可跳过；
  - 仓库自带 `test/media/` 全部样例（PNG/PNG-Alpha/BMP24/BMP32/JPEG/JPEG-Gray/GIF/MP4/VBG v1–v3）均通过 QEMU 播放与像素校验；
  - 输出优化：QEMU/OVMF 下 WC 方法为 `pat+mtrr`，回缓冲 + 呈现自动择优（QEMU TCG 选 GOP `Blt`，每帧 blit 约 9–12 ms）；不透明媒体走无 alpha 快路径，BitMask 使用预计算查找表；
  - 视频与图片共存时视频优先；H.264/损坏候选回退到图片/内嵌 logo；
  - 内容与扩展名不一致（如 `splash.png` 为 MP4）按内容处理；
  - 播放/停留期间按任意键立即跳过；播放开始前已排队按键被清空；
  - `splash.*` 大小写不敏感；无后缀 `splash` 文件不匹配。

## 许可

项目代码采用 MIT 许可，见 `LICENSE`。移植自 Visor-BootManager 的解码器、工具与
帧缓存辅助文件（`src/decoders/mjpeg_decoder.c`、`mp4_decoder.c`、`gif_decoder.c`、
`png_decoder.c`、`vbg_decoder.c`、`anim.c`、`anim.h`、`anim_decode.h`、
`src/splash_wc.c`、`tools/vbg_encode.py`）保留原版权声明并继续采用 BSD-2-Clause，
版权与许可文本见 `NOTICE` 与 `LICENSES/BSD-2-Clause.txt`。
`third_party/gnu-efi/` 内的 gnu-efi 源码保留其原有
许可（详见 `third_party/gnu-efi/LICENSE` 与 `third_party/gnu-efi/licenses/`）。
品牌名称与 logo 素材的使用说明见 `NOTICE`。

再分发要求：分发源码时须保留 `LICENSE`、`NOTICE` 与 `LICENSES/BSD-2-Clause.txt`；
分发编译产物（如 `mw-splash.efi`）时须随附上述文件，以满足 BSD-2-Clause 对二进制
分发的要求。
