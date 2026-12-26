// SPDX-License-Identifier: MIT
// =============================================================================
// bmp_decoder.c —— 未压缩 24/32bpp BMP 静态图片解码器
// =============================================================================
// 支持 BI_RGB（未压缩）24/32 位、正向（bottom-up）BMP；拒绝 RLE/压缩、
// top-down、其他位深。参考 Visor-BootManager gui_image.c 的 BMP 处理范围，
// 在 mw-splash 中独立实现并加入统一的尺寸上限检查。
// =============================================================================

#include "splash_common.h"
#include "anim_decode.h"

static UINT16
BmpRd16Le (
  IN const UINT8  *P
  )
{
  return (UINT16)((UINT16)P[0] | ((UINT16)P[1] << 8));
}

static UINT32
BmpRd32Le (
  IN const UINT8  *P
  )
{
  return (UINT32)P[0] |
         ((UINT32)P[1] << 8) |
         ((UINT32)P[2] << 16) |
         ((UINT32)P[3] << 24);
}

icon_t *
bmp_load (
  IN UINT8  *Data,
  IN UINTN   Size
  )
{
  UINT32  Width;
  UINT32  Height;
  UINT16  Bpp;
  UINT32  Compression;
  UINT32  DataOffset;
  UINT32  DibSize;
  UINTN   BytesPerPx;
  UINT64  RowRaw;
  UINT64  RowStride;
  UINT64  PixelBytes;
  UINT64  Pixels;
  icon_t  *Icon;
  UINTN   x;
  UINTN   y;

  if (Data == NULL || Size < 54) {
    return NULL;
  }
  if (Data[0] != 'B' || Data[1] != 'M') {
    return NULL;
  }

  DataOffset  = BmpRd32Le (Data + 10);
  DibSize     = BmpRd32Le (Data + 14);
  Width       = BmpRd32Le (Data + 18);
  Height      = BmpRd32Le (Data + 22);
  Bpp         = BmpRd16Le (Data + 28);
  Compression = BmpRd32Le (Data + 30);

  if (DibSize < 40 ||
      Width == 0 || Height == 0 ||
      Width > MW_SPLASH_MAX_DIM || Height > MW_SPLASH_MAX_DIM ||
      (Height & 0x80000000u) != 0 ||
      Compression != 0 ||
      (Bpp != 24 && Bpp != 32))
  {
    return NULL;
  }

  Pixels = (UINT64)Width * Height;
  if (Pixels == 0 || Pixels > MW_SPLASH_MAX_PIXELS) {
    return NULL;
  }

  BytesPerPx  = Bpp / 8;
  RowRaw      = (UINT64)Width * BytesPerPx;
  RowStride   = (RowRaw + 3) & ~(UINT64)3;
  PixelBytes  = RowStride * Height;

  if ((UINT64)DataOffset >= Size ||
      PixelBytes > (UINT64)Size - DataOffset)
  {
    return NULL;
  }

  Icon = efi_allocate_pool (sizeof (icon_t));
  if (Icon == NULL) {
    return NULL;
  }
  Icon->width       = Width;
  Icon->height      = Height;
  Icon->scaled_size = 0;
  Icon->scaled      = NULL;
  Icon->pixels      = efi_allocate_pool ((UINTN)Pixels * sizeof (UINT32));
  if (Icon->pixels == NULL) {
    efi_free_pool (Icon);
    return NULL;
  }

  for (y = 0; y < Height; y++) {
    CONST UINT8  *Row = Data + DataOffset + (Height - 1 - y) * RowStride;
    UINT32       *Dst = Icon->pixels + y * Width;

    for (x = 0; x < Width; x++) {
      CONST UINT8  *Pixel = Row + x * BytesPerPx;
      Dst[x] = 0xFF000000u |
               ((UINT32)Pixel[2] << 16) |
               ((UINT32)Pixel[1] << 8) |
               (UINT32)Pixel[0];
    }
  }

  return Icon;
}
