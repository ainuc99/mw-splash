# mw-splash

云固件（Multiware）自定义开机画面（splash）引导加载器。

`mw-splash` 是 ESP 上的 UEFI 默认引导文件（`EFI/BOOT/BOOTX64.EFI` / `BOOTIA32.EFI` /
`BOOTAA64.EFI`）：进入后立即把内嵌 logo 居中绘制到 GOP 帧缓存，随后链式加载云固件
主程序 `\EFI\MW\MW.<arch>.efi`（不存在时回退 `\EFI\MW\MW.efi`）。

本项目由 Multiware 云固件引导加载器移植而来，改用 **gnu-efi** 构建，并且
**gnu-efi 源码已随仓库内置**（`third_party/gnu-efi/`）——无需配置 EDK2 环境，也无需
单独安装 gnu-efi 包，在 Linux / WSL 下执行 `make` 即可得到可引导的 EFI 应用。

## 特性

- 启动即显示 splash（直写 GOP 帧缓存，不依赖图像库/文件系统库）；
- 内嵌 1bpp PackBits RLE logo，运行期只做行程解码并按位直写，不分配缩放缓冲；
- 支持 BGRA / RGBA / BitMask 三种 GOP 像素格式（黑白两色 R=G=B，无需换序）；
- 按屏幕高度自动选择显示边长：`>1080` → 512、`801–1080` → 256、`<=800` → 128；
- 链式加载 `\EFI\MW\MW.<arch>.efi`，不存在时回退 `\EFI\MW\MW.efi`；
- 支持 X64 / IA32 / AArch64 三种架构；
- 无 EDK2 依赖、无外部网络依赖（gnu-efi 已内置）。

## 目录结构

| 路径 | 说明 |
|---|---|
| `src/mw-splash.c` | 主逻辑：GOP 帧缓存定位/铺屏、1bpp RLE 解码直写、链式加载（含路径回退） |
| `src/SplashLogo.h` | splash 数据（**生成物**，由 `make logo` 生成，勿手改） |
| `src/MwVersion.h` | mw-splash 版本号（独立维护） |
| `assets/mw-logo.png` | splash 源图（换图后运行 `make logo`） |
| `tools/gen_splash_logo.py` | splash 生成器（需 Python 3 + Pillow，仅生成期使用） |
| `third_party/gnu-efi/` | 内置的 gnu-efi 源码（含许可，见其 `LICENSE` 与 `third_party/README.md`） |
| `Makefile` | 使用内置 gnu-efi 构建（X64 / IA32 / AArch64） |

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

- 行为与原引导加载器一致：同样的 splash 绘制（内嵌 RLE logo、直写 GOP 帧缓存）与
  同样的链式加载路径回退逻辑；
- 构建方式独立：改用 gnu-efi（C11 `u"..."` 字符串、`uefi_call_wrapper` 调用 UEFI
  服务），不再依赖 EDK2 的 `UefiLib` / `BaseLib` / `DevicePathLib` 等库；
- 版本号由 mw-splash 独立维护（`src/MwVersion.h`）。

## 已验证

- 构建：Ubuntu 22.04（WSL2）、GCC 11.4、binutils 2.38 下 X64 / IA32 / AArch64 均无告警
  编译链接通过；
- 运行：QEMU q35 + 系统 `/usr/share/OVMF/` 固件，1280×800 抓屏确认黑色背景居中显示
  白色「云固件」logo，并成功链式加载 / 启动 `\EFI\MW\MW.x64.efi`。

## 许可

项目代码采用 MIT 许可，见 `LICENSE`。`third_party/gnu-efi/` 内的 gnu-efi 源码保留
其原有许可（详见 `third_party/gnu-efi/LICENSE` 与 `third_party/gnu-efi/licenses/`）。
品牌名称与 logo 素材的使用说明见 `NOTICE`。
