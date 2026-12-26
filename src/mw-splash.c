/** @file
  mw-splash —— 云固件（Multiware）自定义开机画面引导加载器。

  使用 gnu-efi 构建，无需配置 EDK2 环境即可编译（见项目根 Makefile）。

  发布形态：ESP 上的 UEFI 默认引导文件 `EFI/BOOT/BOOTX64.EFI` / `BOOTIA32.EFI` /
  `BOOTAA64.EFI`（按架构改名）。

  职责：
    1) 进入即显示 splash 屏（内嵌 RLE logo，直写 GOP 帧缓存，无图像库依赖；
       logo 自带“云固件”字样，故 splash 不输出任何文字）；
    2) 链式加载并启动主程序 `\EFI\MW\MW.<arch>.efi`（不存在时回退 `MW.efi`）。

  为什么需要它：主程序体积较大，若直接作为 UEFI 默认引导文件，固件“校验 →
  加载 → 重定位 → 初始化”链路长、耗时大，部分固件上表现为长时间黑屏甚至疑似
  卡死。由本加载器做默认引导文件后：
    * 默认引导文件仅几十 KB，固件探测后立即出图（splash 展示产品名称/logo）；
    * splash 停留期间完成主程序的加载，用户可见反馈从“黑屏”变为“logo”。

  实现约束：
    * 只使用 gnu-efi 的 Print()（避免自定义变参打印触发 Page Fault）；
    * `EFI_STATUS` 一律用 `%r` 打印（`%s` 会把状态码当指针解引用 → #GP）；
    * 不引入图像/文件系统库，保持默认引导路径的开销最小；
    * splash 只有黑/白两色（R=G=B），故 BGRA/RGBA/BitMask 三种 GOP 像素格式
      都无需换序，可共用同一份解码逻辑。

  Copyright (c) 2022-2026 LU WEIFENG
  SPDX-License-Identifier: MIT

**/

#include <efi.h>
#include <efilib.h>

#include "SplashLogo.h"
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
// 调试日志：默认关闭（与 EDK2 的 RELEASE 构建一致）；构建时加
// `EXTRA_CFLAGS=-DMW_SPLASH_DEBUG` 可开启（经 ConOut 输出，排障用）。
//
#ifdef MW_SPLASH_DEBUG
  #define MW_DBG(...)  Print (__VA_ARGS__)
#else
  #define MW_DBG(...)  do { } while (0)
#endif

//
// splash 绘制表面（GOP 帧缓存的直写视图）
//
typedef struct {
  UINT32                     *FrameBuffer;
  UINTN                       Stride;     ///< PixelsPerScanLine
  UINTN                       Width;      ///< 可见宽（像素）
  UINTN                       Height;     ///< 可见高（像素）
  EFI_GRAPHICS_PIXEL_FORMAT   Format;
  EFI_PIXEL_BITMASK           Mask;
} MW_SPLASH_SURFACE;

/**
  计算位掩码通道中最低有效位的位置（BitMask 像素格式用）。
**/
STATIC
UINTN
LowestSetBit (
  IN UINT32  Mask
  )
{
  UINTN  Shift;

  for (Shift = 0; Shift < 32; Shift++) {
    if ((Mask & (1U << Shift)) != 0) {
      return Shift;
    }
  }

  return 0;
}

/**
  把灰度值按目标像素格式组装成像素（1bpp logo 只用 0=黑 / 255=白 两个值）。

  R=G=B，因此 BGRA / RGBA 两种 8:8:8:8 格式无需换序；少见的 BitMask 格式按
  通道位宽缩放后填位。这样三种格式都能直接复用同一份解码逻辑。
**/
STATIC
UINT32
GrayToPixel (
  IN MW_SPLASH_SURFACE  *Surface,
  IN UINT8               Gray
  )
{
  UINTN   Shift;
  UINT32  ChannelMask;

  switch (Surface->Format) {
    case PixelBlueGreenRedReserved8BitPerColor:
    case PixelRedGreenBlueReserved8BitPerColor:
      return ((UINT32)Gray << 16) | ((UINT32)Gray << 8) | (UINT32)Gray;

    case PixelBitMask:
      Shift       = LowestSetBit (Surface->Mask.RedMask);
      ChannelMask = Surface->Mask.RedMask >> Shift;
      return ((((UINT32)Gray * ChannelMask + 127) / 255) << Shift)
             | (((((UINT32)Gray * (Surface->Mask.GreenMask >> LowestSetBit (Surface->Mask.GreenMask)) + 127) / 255))
                 << LowestSetBit (Surface->Mask.GreenMask))
             | (((((UINT32)Gray * (Surface->Mask.BlueMask >> LowestSetBit (Surface->Mask.BlueMask)) + 127) / 255))
                 << LowestSetBit (Surface->Mask.BlueMask));

    default:
      // PixelBltOnly 等：无直写帧缓存能力，不绘制
      return 0;
  }
}

/**
  尝试把某个 GOP 句柄作为 splash 绘制表面（要求帧缓存可直写）。

  @retval TRUE   该句柄可用，Surface 已填充。
  @retval FALSE  不可用（无 GOP / 无当前模式 / 仅支持 Blt / 无帧缓存）。
**/
STATIC
BOOLEAN
UseGopHandle (
  IN  EFI_HANDLE         Handle,
  OUT MW_SPLASH_SURFACE  *Surface
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL           *Gop;
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION   *Info;

  if ((Handle == NULL)
      || EFI_ERROR (uefi_call_wrapper (
                      gBS->HandleProtocol,
                      3,
                      Handle,
                      &gEfiGraphicsOutputProtocolGuid,
                      (VOID **)&Gop
                      )))
  {
    return FALSE;
  }

  if ((Gop->Mode == NULL) || (Gop->Mode->Info == NULL) || (Gop->Mode->FrameBufferBase == 0)) {
    return FALSE;
  }

  Info = Gop->Mode->Info;
  if ((Info->PixelFormat == PixelBltOnly) || (Info->PixelsPerScanLine == 0)) {
    return FALSE;
  }

  Surface->FrameBuffer = (UINT32 *)(UINTN)Gop->Mode->FrameBufferBase;
  Surface->Stride      = (UINTN)Info->PixelsPerScanLine;
  Surface->Width       = (UINTN)Info->HorizontalResolution;
  Surface->Height      = (UINTN)Info->VerticalResolution;
  Surface->Format      = Info->PixelFormat;
  Surface->Mask        = Info->PixelInformation;
  return TRUE;
}

/**
  定位 splash 绘制表面：优先 ConOut 句柄上的 GOP（与实际显示输出一致），
  否则枚举全部 GOP 取分辨率最大者。
**/
STATIC
BOOLEAN
FindSplashSurface (
  OUT MW_SPLASH_SURFACE  *Surface
  )
{
  EFI_STATUS         Status;
  EFI_HANDLE         *Handles;
  UINTN              HandleCount;
  UINTN              Index;
  UINTN              BestArea;
  BOOLEAN            Found;
  MW_SPLASH_SURFACE  Candidate;

  ZeroMem (Surface, sizeof (*Surface));

  if (UseGopHandle (gST->ConsoleOutHandle, Surface)) {
    return TRUE;
  }

  Handles     = NULL;
  HandleCount = 0;
  Status      = uefi_call_wrapper (
                  gBS->LocateHandleBuffer,
                  5,
                  ByProtocol,
                  &gEfiGraphicsOutputProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status) || (Handles == NULL) || (HandleCount == 0)) {
    return FALSE;
  }

  Found    = FALSE;
  BestArea = 0;
  for (Index = 0; Index < HandleCount; Index++) {
    if (!UseGopHandle (Handles[Index], &Candidate)) {
      continue;
    }

    if (!Found || (Candidate.Width * Candidate.Height > BestArea)) {
      *Surface = Candidate;
      BestArea = Candidate.Width * Candidate.Height;
      Found    = TRUE;
    }
  }

  FreePool (Handles);
  return Found;
}

/**
  把内嵌 1bpp logo 居中绘制到帧缓存（超出屏幕的部分自动裁剪）。

  图像在构建期已缩放到目标尺寸（MW_SPLASH_LOGO_SIZE）并打包为 1 位/像素，
  运行期只做“行程解码 + 按位直写”，不做缩放，不引入任何图像库、不占额外缓冲。
**/
STATIC
VOID
DrawSplashLogo (
  IN MW_SPLASH_SURFACE  *Surface
  )
{
  UINTN    X;
  UINTN    Y;
  UINTN    OriginX;
  UINTN    OriginY;
  UINTN    Offset;
  UINTN    RunLength;
  UINTN    ByteIndex;
  UINTN    LogoSize;
  UINTN    Scale;
  UINTN    Bit;
  UINT8    Value;
  UINT8    RunValue;
  UINT8    Control;
  BOOLEAN  IsRun;
  UINT32   White;

  if ((Surface->Width == 0) || (Surface->Height == 0)) {
    return;
  }

  White = GrayToPixel (Surface, 255);

  if (Surface->Height > 1080) {
    LogoSize = 512;
  } else if (Surface->Height > 800) {
    LogoSize = 256;
  } else {
    LogoSize = 128;
  }
  Scale = MW_SPLASH_LOGO_SIZE / LogoSize;

  //
  // 1) 全屏铺黑（logo 底色即黑，与 splash 背景一致）
  //
  for (Y = 0; Y < Surface->Height; Y++) {
    for (X = 0; X < Surface->Width; X++) {
      Surface->FrameBuffer[Y * Surface->Stride + X] = 0;
    }
  }

  OriginX = (Surface->Width  > LogoSize) ? (Surface->Width  - LogoSize) / 2 : 0;
  OriginY = (Surface->Height > LogoSize) ? (Surface->Height - LogoSize) / 2 : 0;

  //
  // 2) 解码 512x512 源位图；按 Scale 抽样直写目标尺寸，不分配缩放缓冲
  //
  ByteIndex = 0;
  for (Offset = 0;
       (Offset < MW_SPLASH_LOGO_RLE_SIZE) && (ByteIndex < MW_SPLASH_LOGO_PACKED_SIZE); )
  {
    Control = mSplashLogoRle[Offset++];
    if (Control < 128) {
      RunLength = (UINTN)Control + 1;
      RunValue  = 0;
      IsRun     = FALSE;
    } else {
      RunLength = 257 - (UINTN)Control;
      RunValue  = mSplashLogoRle[Offset++];
      IsRun     = TRUE;
    }

    while (RunLength-- > 0) {
      Value = IsRun ? RunValue : mSplashLogoRle[Offset++];

      Y = ByteIndex / MW_SPLASH_LOGO_BYTES_PER_ROW;
      X = (ByteIndex % MW_SPLASH_LOGO_BYTES_PER_ROW) * 8;
      if ((Y < MW_SPLASH_LOGO_SIZE) && ((Y % Scale) == 0)) {
        for (Bit = 0; (Bit < 8) && (X + Bit < MW_SPLASH_LOGO_SIZE); Bit += Scale) {
          if ((OriginX + (X + Bit) / Scale < Surface->Width)
              && (OriginY + Y / Scale < Surface->Height))
          {
            Surface->FrameBuffer[(OriginY + Y / Scale) * Surface->Stride
                                 + OriginX + (X + Bit) / Scale] =
              ((Value & (0x80 >> Bit)) != 0) ? White : 0;
          }
        }
      }

      ByteIndex++;
      if (ByteIndex >= MW_SPLASH_LOGO_PACKED_SIZE) {
        break;
      }
    }
  }
}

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
  应用入口：先出 splash（logo），再链式加载云固件主程序。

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

  //
  // 1) splash：定位帧缓存 → 居中绘制内嵌 logo（logo 自带“云固件”字样，
  //    因此不再输出任何文字；产品名/版本仅在调试日志中体现）
  //
  MW_DBG (u"mw-splash: Multiware %s (build %d) [%s]\n", MW_VERSION, MW_BUILD, MW_ARCH_SUFFIX);

  if (FindSplashSurface (&Surface)) {
    DrawSplashLogo (&Surface);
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
