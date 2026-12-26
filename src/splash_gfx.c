// SPDX-License-Identifier: MIT
// =============================================================================
// splash_gfx.c —— GOP 帧缓存表面定位、内嵌 logo 绘制与全屏媒体绘制
// =============================================================================
// 内嵌 1bpp logo 的绘制逻辑沿用原 mw-splash；SplashBlit* 按 Visor 风格的
// 优化输出绘制：先在可缓存内存的 32 位 ARGB 回缓冲中 cover 渲染，再以
// CopyMem（BGRA）/位运算 swap（RGBA）/gop->Blt（其他或慢速路径）呈现，
// 并对不透明媒体与 BitMask 格式走快路径。
// =============================================================================

#include "splash_common.h"
#include "splash_gfx.h"
#include "splash_input.h"
#include "splash_wc.h"
#include "SplashLogo.h"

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
  把灰度值按目标像素格式组装成像素（内嵌 1bpp logo 用）。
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
      return 0;
  }
}

/**
  为 PixelBitMask 的一个颜色通道预计算 256 项查找表（每个 Blit 只算一次）。
**/
STATIC
VOID
BuildMaskLut (
  OUT UINT32  *Lut,
  IN  UINT32   Mask
  )
{
  UINTN   Shift;
  UINT32  ChannelMask;
  UINTN   Value;
  UINT64  Scaled;

  if (Mask == 0) {
    ZeroMem (Lut, 256 * sizeof (UINT32));
    return;
  }

  Shift       = LowestSetBit (Mask);
  ChannelMask = Mask >> Shift;
  for (Value = 0; Value < 256; Value++) {
    Scaled = ((UINT64)Value * ChannelMask + 127) / 255;
    Lut[Value] = (UINT32)((Scaled << Shift) & (UINT64)Mask);
  }
}

/**
  把 0xAARRGGBB 像素与黑底合成（透明/半透明 PNG、GIF 用）。
**/
STATIC
UINT32
FlattenOverBlack (
  IN UINT32  Pixel
  )
{
  UINT32  Alpha;
  UINT32  Red;
  UINT32  Green;
  UINT32  Blue;

  Alpha = Pixel >> 24;
  if (Alpha == 0xFF) {
    return Pixel;
  }
  if (Alpha == 0) {
    return 0xFF000000u;
  }

  Red   = (((Pixel >> 16) & 0xFF) * Alpha) / 255;
  Green = (((Pixel >> 8) & 0xFF) * Alpha) / 255;
  Blue  = ((Pixel & 0xFF) * Alpha) / 255;
  return 0xFF000000u | (Red << 16) | (Green << 8) | Blue;
}

/**
  尝试把某个 GOP 句柄作为 splash 绘制表面（要求帧缓存可直写）。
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
  Surface->Gop         = Gop;
  Surface->FbChecked   = FALSE;
  Surface->FbFast      = FALSE;
  return TRUE;
}

/**
  对选定的 GOP 帧缓存尝试设置 WC，并记录调试日志。
**/
STATIC
VOID
SplashFbConfigure (
  IN OUT MW_SPLASH_SURFACE  *Surface
  )
{
  CONST CHAR16  *Method;

  Method = SplashFbMakeWc (
             (UINT64)Surface->Gop->Mode->FrameBufferBase,
             (UINT64)Surface->Gop->Mode->FrameBufferSize
             );
  MW_DBG (u"mw-splash: fb WC method=%s\n", Method);
  (VOID)Method;
}

/**
  定位 splash 绘制表面：优先 ConOut 句柄上的 GOP，否则枚举全部 GOP 取最大者。
**/
BOOLEAN
SplashFindSurface (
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
    SplashFbConfigure (Surface);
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
  if (Found) {
    SplashFbConfigure (Surface);
  }
  return Found;
}

/**
  把内嵌 1bpp logo 居中绘制到帧缓存（超出屏幕的部分自动裁剪）。
**/
VOID
SplashDrawEmbeddedLogo (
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
    ZeroMem (
      Surface->FrameBuffer + Y * Surface->Stride,
      Surface->Width * sizeof (UINT32)
      );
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
  为 cover 全屏绘制建立映射表。

  保持源宽高比，缩放至完全覆盖屏幕（多出部分居中裁剪），与 Visor-BootManager
  的背景绘制策略一致。映射表只在媒体加载/屏幕变化时计算一次。
**/
BOOLEAN
SplashBlitPrepare (
  OUT MW_SPLASH_BLIT     *Blit,
  IN  MW_SPLASH_SURFACE  *Surface,
  IN  UINTN               SrcWidth,
  IN  UINTN               SrcHeight
  )
{
  UINT64  DstW;
  UINT64  DstH;
  UINT64  ScaledW;
  UINT64  ScaledH;
  UINT64  OffX;
  UINT64  OffY;
  UINT64  Sx;
  UINT64  Sy;
  UINTN   x;
  UINTN   y;

  ZeroMem (Blit, sizeof (*Blit));
  if ((Surface == NULL) || (Surface->Width == 0) || (Surface->Height == 0) ||
      (SrcWidth == 0) || (SrcHeight == 0))
  {
    return FALSE;
  }

  Blit->Width  = Surface->Width;
  Blit->Height = Surface->Height;
  Blit->XMap   = AllocatePool (Surface->Width * sizeof (UINTN));
  Blit->YMap   = AllocatePool (Surface->Height * sizeof (UINTN));
  if ((Blit->XMap == NULL) || (Blit->YMap == NULL)) {
    SplashBlitFree (Blit);
    return FALSE;
  }

  if (Surface->Width > ((UINTN)-1) / sizeof (UINT32) / Surface->Height) {
    SplashBlitFree (Blit);
    return FALSE;
  }
  Blit->BackBuffer = AllocatePool (
                       Surface->Width * Surface->Height * sizeof (UINT32)
                       );
  if (Blit->BackBuffer == NULL) {
    SplashBlitFree (Blit);
    return FALSE;
  }

  if (Surface->Format == PixelBitMask) {
    BuildMaskLut (Blit->MaskRedLut, Surface->Mask.RedMask);
    BuildMaskLut (Blit->MaskGreenLut, Surface->Mask.GreenMask);
    BuildMaskLut (Blit->MaskBlueLut, Surface->Mask.BlueMask);
  }

  DstW = Surface->Width;
  DstH = Surface->Height;
  if ((UINT64)DstH * SrcWidth >= (UINT64)DstW * SrcHeight) {
    ScaledW = ((UINT64)SrcWidth * DstH) / SrcHeight;
    ScaledH = DstH;
  } else {
    ScaledW = DstW;
    ScaledH = ((UINT64)SrcHeight * DstW) / SrcWidth;
  }
  if (ScaledW < DstW) {
    ScaledW = DstW;
  }
  if (ScaledH < DstH) {
    ScaledH = DstH;
  }

  OffX = (ScaledW - DstW) / 2;
  OffY = (ScaledH - DstH) / 2;

  for (x = 0; x < Surface->Width; x++) {
    Sx = ((OffX + x) * SrcWidth) / ScaledW;
    if (Sx >= SrcWidth) {
      Sx = SrcWidth - 1;
    }
    Blit->XMap[x] = (UINTN)Sx;
  }
  for (y = 0; y < Surface->Height; y++) {
    Sy = ((OffY + y) * SrcHeight) / ScaledH;
    if (Sy >= SrcHeight) {
      Sy = SrcHeight - 1;
    }
    Blit->YMap[y] = (UINTN)Sy * SrcWidth;
  }

  return TRUE;
}

/**
  释放 cover 映射表。
**/
VOID
SplashBlitFree (
  IN OUT MW_SPLASH_BLIT  *Blit
  )
{
  if (Blit == NULL) {
    return;
  }
  if (Blit->XMap != NULL) {
    FreePool (Blit->XMap);
  }
  if (Blit->YMap != NULL) {
    FreePool (Blit->YMap);
  }
  if (Blit->BackBuffer != NULL) {
    FreePool (Blit->BackBuffer);
  }
  ZeroMem (Blit, sizeof (*Blit));
}

/**
  把回缓冲直接拷贝到线性 BGRA 帧缓存（连续时整屏一次 CopyMem）。
**/
STATIC
VOID
SplashPresentBgra (
  IN MW_SPLASH_SURFACE  *Surface,
  IN MW_SPLASH_BLIT     *Blit
  )
{
  UINTN  Y;

  if (Surface->Stride == Surface->Width) {
    CopyMem (
      Surface->FrameBuffer,
      Blit->BackBuffer,
      Surface->Width * Surface->Height * sizeof (UINT32)
      );
    return;
  }

  for (Y = 0; Y < Surface->Height; Y++) {
    CopyMem (
      Surface->FrameBuffer + Y * Surface->Stride,
      Blit->BackBuffer + Y * Blit->Width,
      Surface->Width * sizeof (UINT32)
      );
  }
}

/**
  把回缓冲的 ARGB 写成线性 RGBA 帧缓存（R/B 交换）。
**/
STATIC
VOID
SplashPresentRgba (
  IN MW_SPLASH_SURFACE  *Surface,
  IN MW_SPLASH_BLIT     *Blit
  )
{
  UINTN   X;
  UINTN   Y;
  UINT32  *Dst;
  CONST UINT32  *Srow;
  UINT32  p;

  for (Y = 0; Y < Surface->Height; Y++) {
    Srow = Blit->BackBuffer + Y * Blit->Width;
    Dst  = Surface->FrameBuffer + Y * Surface->Stride;
    for (X = 0; X < Surface->Width; X++) {
      p     = Srow[X];
      Dst[X] = (p & 0xFF00FF00u) | ((p >> 16) & 0xFFu) |
               ((p & 0xFFu) << 16);
    }
  }
}

/**
  用预计算通道查找表把回缓冲写成 PixelBitMask 帧缓存（gop->Blt 失败的回退）。
**/
STATIC
VOID
SplashPresentMask (
  IN MW_SPLASH_SURFACE  *Surface,
  IN MW_SPLASH_BLIT     *Blit
  )
{
  UINTN   X;
  UINTN   Y;
  UINT32  *Dst;
  CONST UINT32  *Srow;
  UINT32  p;

  for (Y = 0; Y < Surface->Height; Y++) {
    Srow = Blit->BackBuffer + Y * Blit->Width;
    Dst  = Surface->FrameBuffer + Y * Surface->Stride;
    for (X = 0; X < Surface->Width; X++) {
      p     = Srow[X];
      Dst[X] = Blit->MaskRedLut[(p >> 16) & 0xFF]
               | Blit->MaskGreenLut[(p >> 8) & 0xFF]
               | Blit->MaskBlueLut[p & 0xFF];
    }
  }
}

/**
  回退到 GOP Blt 把回缓冲呈现到帧缓存（固件按实际像素格式转换）。
**/
STATIC
BOOLEAN
SplashGopBlt (
  IN MW_SPLASH_SURFACE  *Surface,
  IN MW_SPLASH_BLIT     *Blit
  )
{
  EFI_STATUS  Status;

  if ((Surface->Gop == NULL) || (Surface->Gop->Blt == NULL)) {
    return FALSE;
  }

  Status = uefi_call_wrapper (
             Surface->Gop->Blt,
             10,
             Surface->Gop,
             (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)Blit->BackBuffer,
             EfiBltBufferToVideo,
             0,
             0,
             0,
             0,
             Surface->Width,
             Surface->Height,
             0
             );
  return !EFI_ERROR (Status);
}

/**
  呈现回缓冲。

  首次呈现时实测两条 Visor-BootManager 风格的输出路径：
  - 直接写：BGRA 走 CopyMem、RGBA 走位运算 swap（回缓冲在可缓存内存，
    帧缓存设置 WC 后应足够快）；
  - gop->Blt：交给固件按实际像素格式转换/写入。
  后续每帧固定走实测更快的一条；Blt 失败时始终回退直接写。
  PixelBitMask 始终优先 gop->Blt，失败才用预计算通道表直接写。
**/
STATIC
VOID
SplashBlitPresent (
  IN MW_SPLASH_SURFACE  *Surface,
  IN MW_SPLASH_BLIT     *Blit
  )
{
  BOOLEAN  IsBgra;
  BOOLEAN  IsRgba;
  BOOLEAN  BltOk;
  UINT64   Start;
  UINT64   DtDirect;
  UINT64   DtBlt;

  IsBgra = (Surface->Format == PixelBlueGreenRedReserved8BitPerColor);
  IsRgba = (Surface->Format == PixelRedGreenBlueReserved8BitPerColor);

  if (IsBgra || IsRgba) {
    if (!Surface->FbChecked) {
      Start = SplashNowUs ();
      if (IsBgra) {
        SplashPresentBgra (Surface, Blit);
      } else {
        SplashPresentRgba (Surface, Blit);
      }
      DtDirect = SplashNowUs () - Start;

      BltOk = FALSE;
      DtBlt = 0;
      if (Surface->Gop != NULL) {
        Start = SplashNowUs ();
        BltOk = SplashGopBlt (Surface, Blit);
        DtBlt = SplashNowUs () - Start;
      }

      Surface->FbChecked = TRUE;
      Surface->FbFast    = !(BltOk && (DtBlt < DtDirect));
      MW_DBG (
        u"mw-splash: fb present direct=%d us blt=%d us%s -> %s\n",
        (int)DtDirect,
        (int)DtBlt,
        BltOk ? u"" : u" (failed)",
        Surface->FbFast ? u"DIRECT(fast)" : u"Blt(fallback)"
        );
      return;
    }

    if (Surface->FbFast) {
      if (IsBgra) {
        SplashPresentBgra (Surface, Blit);
      } else {
        SplashPresentRgba (Surface, Blit);
      }
      return;
    }

    if (SplashGopBlt (Surface, Blit)) {
      return;
    }
    if (IsBgra) {
      SplashPresentBgra (Surface, Blit);
    } else {
      SplashPresentRgba (Surface, Blit);
    }
    return;
  }

  if (Surface->Format == PixelBitMask) {
    if (SplashGopBlt (Surface, Blit)) {
      return;
    }
    SplashPresentMask (Surface, Blit);
  }
}

/**
  把一帧 0xAARRGGBB 画布按 cover 映射渲染到回缓冲，再呈现到 GOP 帧缓存。

  Opaque 为 TRUE 时跳过逐像素 alpha 判断（MP4/VBG/BMP/JPEG 等已知不透明来源）；
  其余先与黑底合成 alpha 再写入回缓冲。
**/
VOID
SplashBlitDraw (
  IN MW_SPLASH_SURFACE  *Surface,
  IN MW_SPLASH_BLIT     *Blit,
  IN CONST UINT32       *Pixels,
  IN BOOLEAN             Opaque
  )
{
  UINTN         X;
  UINTN         Y;
  UINT32        *Drow;
  CONST UINT32  *Srow;
  UINT32        p;

  if ((Surface == NULL) || (Blit == NULL) || (Pixels == NULL) ||
      (Surface->FrameBuffer == NULL) ||
      (Blit->XMap == NULL) || (Blit->YMap == NULL) ||
      (Blit->BackBuffer == NULL))
  {
    return;
  }

  if (Opaque) {
    for (Y = 0; Y < Blit->Height; Y++) {
      Srow = Pixels + Blit->YMap[Y];
      Drow = Blit->BackBuffer + Y * Blit->Width;
      for (X = 0; X < Blit->Width; X++) {
        Drow[X] = Srow[Blit->XMap[X]] | 0xFF000000u;
      }
    }
  } else {
    for (Y = 0; Y < Blit->Height; Y++) {
      Srow = Pixels + Blit->YMap[Y];
      Drow = Blit->BackBuffer + Y * Blit->Width;
      for (X = 0; X < Blit->Width; X++) {
        p = Srow[Blit->XMap[X]];
        if ((p >> 24) != 0xFF) {
          p = FlattenOverBlack (p);
        }
        Drow[X] = p | 0xFF000000u;
      }
    }
  }

  SplashBlitPresent (Surface, Blit);
}
