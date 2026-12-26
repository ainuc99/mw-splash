/** @file
  mw-splash —— 云固件（Multiware）自定义开机画面引导加载器。

  使用 gnu-efi 构建，无需配置 EDK2 环境即可编译（见项目根 Makefile）。

  发布形态：ESP 上的 UEFI 默认引导文件 `EFI/BOOT/BOOTX64.EFI` / `BOOTIA32.EFI` /
  `BOOTAA64.EFI`（按架构改名）。

  职责：
    1) 查找并播放/显示自定义媒体 `\EFI\MW\splash.*`（视频优先、图片其次），
       否则显示内嵌 RLE logo；
    2) 媒体播完/静态图片停留 3 秒/任意键跳过后，链式加载并启动主程序
       `\EFI\MW\MW.<arch>.efi`（不存在时回退 `MW.efi`）。

  媒体支持范围与行为见 docs/SPLASH_MEDIA_REQUIREMENTS.md；解码器源码位于
  src/decoders/（其中 MJPEG/MP4/GIF/PNG/VBG 解码器及动画分派来自
  Visor-BootManager，BSD-2-Clause，详见 NOTICE 与 LICENSES/BSD-2-Clause.txt）。

  为什么需要它：主程序体积较大，若直接作为 UEFI 默认引导文件，固件“校验 →
  加载 → 重定位 → 初始化”链路长、耗时大，部分固件上表现为长时间黑屏甚至疑似
  卡死。由本加载器做默认引导文件后：
    * 默认引导文件仅几十 KB，固件探测后立即出图（splash 展示产品名称/logo 或
      用户自定义图片/视频）；
    * 媒体展示期间完成主程序的加载，用户可见反馈从“黑屏”变为“logo/画面”。

  实现约束：
    * 只使用 gnu-efi 的 Print()（避免自定义变参打印触发 Page Fault）；
    * `EFI_STATUS` 一律用 `%r` 打印（`%s` 会把状态码当指针解引用 → #GP）；
    * 默认内嵌 logo 仅黑/白两色（R=G=B），BGRA/RGBA/BitMask 三种 GOP 像素
      格式通用；自定义媒体按各自像素格式转换后写屏。

  Copyright (c) 2022-2026 LU WEIFENG
  SPDX-License-Identifier: MIT

**/

#include <efi.h>
#include <efilib.h>

#include "splash_common.h"
#include "splash_gfx.h"
#include "splash_input.h"
#include "splash_media.h"
#include "MwVersion.h"

//
// 主程序路径：按架构后缀优先（发布布局 EFI/MW/MW.<arch>.efi），
// 否则回退无后缀路径（开发 ESP 上的 MW.efi）
//
#if defined (__x86_64__) || defined (_M_X64)
  #define MW_ARCH_SUFFIX  u"x64"
#elif defined (__i386__) || defined (_M_IX86)
  #define MW_ARCH_SUFFIX  u"ia32"
#elif defined (__aarch64__) || defined (_M_ARM64)
  #define MW_ARCH_SUFFIX  u"aa64"
#else
  #error "mw-splash: unsupported architecture"
#endif

#define MW_MAIN_PATH_ARCH      (u"\\EFI\\MW\\MW." MW_ARCH_SUFFIX u".efi")
#define MW_MAIN_PATH_FALLBACK  u"\\EFI\\MW\\MW.efi"

//
// 图形/媒体/输入逻辑位于 splash_gfx.c、splash_media.c、splash_input.c，
// 调试日志宏见 splash_common.h。
//

/**
  探测文件是否存在（用于在主程序的两个候选路径间做选择）。
**/
STATIC
BOOLEAN
FileExists (
  IN EFI_HANDLE  DeviceHandle,
  IN CHAR16      *FilePath
  )
{
  EFI_STATUS                       Status;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;

  Status = uefi_call_wrapper (
             gBS->HandleProtocol,
             3,
             DeviceHandle,
             &gEfiSimpleFileSystemProtocolGuid,
             (VOID **)&FileSystem
             );
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  Status = uefi_call_wrapper (FileSystem->OpenVolume, 2, FileSystem, &Root);
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  File   = NULL;
  Status = uefi_call_wrapper (
             Root->Open,
             5,
             Root,
             &File,
             FilePath,
             EFI_FILE_MODE_READ,
             0
             );
  uefi_call_wrapper (Root->Close, 1, Root);
  if (EFI_ERROR (Status) || (File == NULL)) {
    return FALSE;
  }

  uefi_call_wrapper (File->Close, 1, File);
  return TRUE;
}

/**
  链式加载并启动云固件主程序。
**/
STATIC
EFI_STATUS
StartMainProgram (
  IN EFI_HANDLE  ImageHandle
  )
{
  EFI_STATUS                  Status;
  EFI_LOADED_IMAGE_PROTOCOL   *LoadedImage;
  CHAR16                      *MainPath;
  EFI_DEVICE_PATH             *MainDevicePath;
  EFI_HANDLE                  MainHandle;

  Status = uefi_call_wrapper (
             gBS->HandleProtocol,
             3,
             ImageHandle,
             &gEfiLoadedImageProtocolGuid,
             (VOID **)&LoadedImage
             );
  if (EFI_ERROR (Status) || (LoadedImage->DeviceHandle == NULL)) {
    Print (u"mw-splash: no loaded image / device handle.\n");
    return EFI_NOT_FOUND;
  }

  //
  // 选路径：MW.<arch>.efi 优先（发布布局），否则回退 MW.efi（开发 ESP）
  //
  MainPath = MW_MAIN_PATH_ARCH;
  if (!FileExists (LoadedImage->DeviceHandle, MW_MAIN_PATH_ARCH)) {
    if (FileExists (LoadedImage->DeviceHandle, MW_MAIN_PATH_FALLBACK)) {
      MainPath = MW_MAIN_PATH_FALLBACK;
    } else {
      Print (u"mw-splash: \\EFI\\MW\\MW." MW_ARCH_SUFFIX u".efi not found.\n");
      return EFI_NOT_FOUND;
    }
  }

  MW_DBG (u"mw-splash: loading main program: %s\n", MainPath);

  MainDevicePath = FileDevicePath (LoadedImage->DeviceHandle, MainPath);
  if (MainDevicePath == NULL) {
    Print (u"mw-splash: failed to build device path for %s\n", MainPath);
    return EFI_OUT_OF_RESOURCES;
  }

  Status = uefi_call_wrapper (
             gBS->LoadImage,
             6,
             FALSE,
             ImageHandle,
             MainDevicePath,
             NULL,
             0,
             &MainHandle
             );
  FreePool (MainDevicePath);
  if (EFI_ERROR (Status)) {
    Print (u"mw-splash: load %s failed: %r\n", MainPath, Status);
    return Status;
  }

  Status = uefi_call_wrapper (gBS->StartImage, 3, MainHandle, NULL, NULL);
  if (EFI_ERROR (Status)) {
    Print (u"mw-splash: start %s failed: %r\n", MainPath, Status);
    return Status;
  }

  return EFI_SUCCESS;
}

/**
  应用入口：优先播放/显示 splash.* 媒体（无可用媒体时显示内嵌 logo），
  然后链式加载云固件主程序。

  @param  ImageHandle  本应用镜像句柄。
  @param  SystemTable  UEFI 系统表。

  @retval EFI_SUCCESS  主程序已被启动且正常返回。
  @retval others       主程序加载/启动失败（错误码原样上报给固件引导流程）。
**/
EFI_STATUS
efi_main (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS         Status;
  MW_SPLASH_SURFACE  Surface;

  InitializeLib (ImageHandle, SystemTable);
  SplashClockInit ();

  //
  // 1) splash：优先播放/显示 \EFI\MW\splash.*（视频优先、图片其次，按内容识别）；
  //    没有可用媒体时回退内嵌 logo。无可用 GOP 帧缓存时跳过全部绘制与等待。
  //
  MW_DBG (u"mw-splash: Multiware %s (build %d) [%s]\n", MW_VERSION, MW_BUILD, MW_ARCH_SUFFIX);

  if (SplashFindSurface (&Surface)) {
    if (!SplashPlayMedia (ImageHandle, &Surface)) {
      SplashDrawEmbeddedLogo (&Surface);
    }
  } else {
    MW_DBG (u"mw-splash: splash skipped (no writable GOP frame buffer)\n");
  }

  //
  // 2) 链式加载主程序 \EFI\MW\MW.<arch>.efi
  //
  Status = StartMainProgram (ImageHandle);
  if (EFI_ERROR (Status)) {
    MW_DBG (u"mw-splash: main program failed: %r\n", Status);
  }

  return Status;
}
