// SPDX-License-Identifier: MIT
// =============================================================================
// splash_gfx.c —— GOP 帧缓存表面定位、内嵌 logo 绘制与全屏媒体绘制
// =============================================================================
// 内嵌 1bpp logo 的绘制逻辑沿用原 mw-splash；新增的 SplashBlit* 用于把解码
// 得到的 32 位 RGB(A) 画布按 cover 方式（等比铺满、居中裁剪）写入 GOP 帧缓存，
// 支持 BGRA / RGBA / BitMask 三种可直写像素格式。
// =============================================================================

#include "splash_common.h"
#include "splash_gfx.h"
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
  把 8 位颜色通道值按位掩码缩放并移位（SplashBlitDraw 的 BitMask 路径用）。
**/
STATIC
UINT32
MaskedChannel (
  IN UINT32  Mask,
  IN UINT8   Value
  )
{
  UINTN   Shift;
  UINT32  ChannelMask;
  UINT64  Scaled;

  if (Mask == 0) {
    return 0;
  }

  Shift       = LowestSetBit (Mask);
  ChannelMask = Mask >> Shift;
  Scaled      = ((UINT64)Value * ChannelMask + 127) / 255;
  return (UINT32)((Scaled << Shift) & (UINT64)Mask);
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
  return TRUE;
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
  ZeroMem (Blit, sizeof (*Blit));
}

/**
  把一帧 0xAARRGGBB 画布按 cover 映射写入 GOP 帧缓存。

  透明/半透明像素与黑底合成；对 BGRA / RGBA 两种 8:8:8:8 格式走快速位运算路径，
  BitMask 格式按通道掩码换算。PixelBltOnly 等无直写格式直接返回。
**/
VOID
SplashBlitDraw (
  IN MW_SPLASH_SURFACE  *Surface,
  IN MW_SPLASH_BLIT     *Blit,
  IN CONST UINT32       *Pixels
  )
{
  UINTN   x;
  UINTN   y;
  UINT32  *Dst;
  UINT32  p;

  if ((Surface == NULL) || (Blit == NULL) || (Pixels == NULL) ||
      (Surface->FrameBuffer == NULL) ||
      (Blit->XMap == NULL) || (Blit->YMap == NULL))
  {
    return;
  }

  switch (Surface->Format) {
    case PixelBlueGreenRedReserved8BitPerColor:
      for (y = 0; y < Surface->Height; y++) {
        CONST UINT32  *Srow = Pixels + Blit->YMap[y];
        Dst = Surface->FrameBuffer + y * Surface->Stride;
        for (x = 0; x < Surface->Width; x++) {
          p = Srow[Blit->XMap[x]];
          if ((p >> 24) != 0xFF) {
            p = FlattenOverBlack (p);
          }
          Dst[x] = p | 0xFF000000u;
        }
      }
      break;

    case PixelRedGreenBlueReserved8BitPerColor:
      for (y = 0; y < Surface->Height; y++) {
        CONST UINT32  *Srow = Pixels + Blit->YMap[y];
        Dst = Surface->FrameBuffer + y * Surface->Stride;
        for (x = 0; x < Surface->Width; x++) {
          p = Srow[Blit->XMap[x]];
          if ((p >> 24) != 0xFF) {
            p = FlattenOverBlack (p);
          }
          Dst[x] = 0xFF000000u |
                   ((p & 0xFFu) << 16) |
                   (p & 0xFF00u) |
                   ((p >> 16) & 0xFFu);
        }
      }
      break;

    case PixelBitMask:
      for (y = 0; y < Surface->Height; y++) {
        CONST UINT32  *Srow = Pixels + Blit->YMap[y];
        Dst = Surface->FrameBuffer + y * Surface->Stride;
        for (x = 0; x < Surface->Width; x++) {
          p = Srow[Blit->XMap[x]];
          if ((p >> 24) != 0xFF) {
            p = FlattenOverBlack (p);
          }
          Dst[x] = MaskedChannel (Surface->Mask.RedMask, (UINT8)((p >> 16) & 0xFF))
                   | MaskedChannel (Surface->Mask.GreenMask, (UINT8)((p >> 8) & 0xFF))
                   | MaskedChannel (Surface->Mask.BlueMask, (UINT8)(p & 0xFF));
        }
      }
      break;

    default:
      break;
  }
}
