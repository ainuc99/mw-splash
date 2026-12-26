// SPDX-License-Identifier: MIT
// =============================================================================
// jpeg_image.c —— 静态 baseline JPEG 加载器
// =============================================================================
// 复用 Visor-BootManager 移植的 MJPEG 解码器（mjpeg_decoder.c，BSD-2-Clause）
// 解码单帧 JPEG 图片，返回统一画布（0xAARRGGBB）。
// 仅支持 baseline JPEG（SOF0/SOF1）；progressive 等不支持。
// =============================================================================

#include "anim_decode.h"

static VOID
JpegInitClamp (
  OUT mjpeg_t  *St
  )
{
  int  i;

  for (i = 0; i < 768; i++) {
    int  v = i - 256;
    St->clamp[i] = (UINT8)(v < 0 ? 0 : (v > 255 ? 255 : v));
  }
}

icon_t *
jpeg_load (
  IN UINT8  *Data,
  IN UINTN   Size
  )
{
  mjpeg_t  *St;
  icon_t   *Icon;
  UINT32   *Canvas;
  UINT8    *Comp;
  UINTN     ScanOff;
  UINTN     Pixels;
  UINTN     CompBytes;
  UINTN     Acc;
  UINTN     OutW;
  UINTN     OutH;
  int       i;

  if (Data == NULL || Size < 4) {
    return NULL;
  }

  St = efi_allocate_pool (sizeof (mjpeg_t));
  if (St == NULL) {
    return NULL;
  }
  ZeroMem (St, sizeof (*St));
  JpegInitClamp (St);

  ScanOff = jpeg_parse_header (St, Data, Size);
  if (ScanOff == 0 || St->W == 0 || St->H == 0 ||
      St->W > MP4_MAX_DIM || St->H > MP4_MAX_DIM ||
      St->ncomp < 1 || St->ncomp > 3)
  {
    mjpeg_state_free (St);
    return NULL;
  }

  if ((UINT64)St->W * St->H > MP4_MAX_PIXELS) {
    mjpeg_state_free (St);
    return NULL;
  }

  CompBytes = 0;
  for (i = 0; i < St->ncomp; i++) {
    UINTN  cb = St->cw[i] * St->ch[i];
    if (cb > MP4_MAX_PIXELS || CompBytes > MP4_MAX_PIXELS - cb) {
      mjpeg_state_free (St);
      return NULL;
    }
    CompBytes += cb;
  }

  Pixels = St->tgt_w * St->tgt_h;
  if (Pixels == 0 || Pixels > MP4_MAX_PIXELS) {
    mjpeg_state_free (St);
    return NULL;
  }

  Canvas = efi_allocate_pool (Pixels * sizeof (UINT32));
  if (Canvas == NULL) {
    mjpeg_state_free (St);
    return NULL;
  }
  ZeroMem (Canvas, Pixels * sizeof (UINT32));

  Comp = efi_allocate_pool (CompBytes);
  if (Comp == NULL) {
    efi_free_pool (Canvas);
    mjpeg_state_free (St);
    return NULL;
  }
  ZeroMem (Comp, CompBytes);

  Acc = 0;
  for (i = 0; i < St->ncomp; i++) {
    St->plane[i] = Comp + Acc;
    Acc += St->cw[i] * St->ch[i];
  }

  for (i = 1; i < St->ncomp && i < 3; i++) {
    UINTN  x;

    St->sxmap[i] = efi_allocate_pool (St->tgt_w * sizeof (UINTN));
    if (St->sxmap[i] == NULL) {
      efi_free_pool (Canvas);
      mjpeg_state_free (St);
      return NULL;
    }
    for (x = 0; x < St->tgt_w; x++) {
      UINTN  v = x * (UINTN)St->comp_h[i] / (UINTN)St->max_h;
      if (v >= St->cw[i]) {
        v = St->cw[i] - 1;
      }
      St->sxmap[i][x] = v;
    }
  }

  jpeg_lock_geometry (St);

  ScanOff = jpeg_parse_header (St, Data, Size);
  if (ScanOff == 0) {
    efi_free_pool (Canvas);
    mjpeg_state_free (St);
    return NULL;
  }
  OutW = St->tgt_w;
  OutH = St->tgt_h;

  jpeg_decode_scan (St, Data, Size, ScanOff);
  jpeg_composite (St, Canvas);

  mjpeg_state_free (St);

  Icon = efi_allocate_pool (sizeof (icon_t));
  if (Icon == NULL) {
    efi_free_pool (Canvas);
    return NULL;
  }
  Icon->width       = OutW;
  Icon->height      = OutH;
  Icon->pixels      = Canvas;
  Icon->scaled_size = 0;
  Icon->scaled      = NULL;
  return Icon;
}
