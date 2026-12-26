// SPDX-License-Identifier: MIT
// =============================================================================
// splash_gfx.h —— GOP 帧缓存表面与全屏媒体绘制
// =============================================================================

#ifndef MW_SPLASH_GFX_H_
#define MW_SPLASH_GFX_H_

#include <efi.h>
#include <efilib.h>

//
// splash 绘制表面（GOP 帧缓存的直写视图，32bpp 像素）
//
typedef struct {
  UINT32                     *FrameBuffer;
  UINTN                       Stride;     ///< PixelsPerScanLine
  UINTN                       Width;      ///< 可见宽（像素）
  UINTN                       Height;     ///< 可见高（像素）
  EFI_GRAPHICS_PIXEL_FORMAT   Format;
  EFI_PIXEL_BITMASK           Mask;
} MW_SPLASH_SURFACE;

//
// 全屏 cover 映射（每个目标行/列对应的源坐标）
//
typedef struct {
  UINTN   *XMap;      ///< 目标列 -> 源列
  UINTN   *YMap;      ///< 目标行 -> 源行起始像素偏移（行 * 源宽）
  UINTN    Width;
  UINTN    Height;
} MW_SPLASH_BLIT;

BOOLEAN
SplashFindSurface (
  OUT MW_SPLASH_SURFACE  *Surface
  );

VOID
SplashDrawEmbeddedLogo (
  IN MW_SPLASH_SURFACE  *Surface
  );

BOOLEAN
SplashBlitPrepare (
  OUT MW_SPLASH_BLIT     *Blit,
  IN  MW_SPLASH_SURFACE  *Surface,
  IN  UINTN               SrcWidth,
  IN  UINTN               SrcHeight
  );

VOID
SplashBlitFree (
  IN OUT MW_SPLASH_BLIT  *Blit
  );

VOID
SplashBlitDraw (
  IN MW_SPLASH_SURFACE  *Surface,
  IN MW_SPLASH_BLIT     *Blit,
  IN CONST UINT32       *Pixels
  );

#endif // MW_SPLASH_GFX_H_
