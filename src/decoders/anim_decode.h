/*
 * anim_decode.h - shared internals of the media decoders.
 *
 * Adapted from Visor-BootManager (https://github.com/IO-ZetZor/Visor-BootManager)
 * Upstream commit: 2b03e996a10ff9e82cd58feb094fa1b1376d3679
 * Copyright (c) 2026, IO-ZetZor
 * SPDX-License-Identifier: BSD-2-Clause
 * Modifications for mw-splash: gnu-efi memory/log shims, mw-splash size limits,
 * VBG/DEFLATE prototypes.
 */
#ifndef ANIM_DECODE_H
#define ANIM_DECODE_H

#include "splash_common.h"
#include "anim.h"
#include <efi.h>
#include <efilib.h>

#define MP4_MAX_DIM      MW_SPLASH_MAX_DIM
#define MP4_MAX_PIXELS   MW_SPLASH_MAX_PIXELS

/*
 * Visor decoder sources call these helpers.  Map them onto gnu-efi's
 * AllocatePool/FreePool and the mw-splash debug logger so the ported files
 * stay close to upstream and remain easy to update.
 */
static inline VOID *
MwDecAllocPool (
  IN UINTN  Size
  )
{
  if (Size == 0) {
    return NULL;
  }
  return AllocatePool (Size);
}

static inline VOID
MwDecFreePool (
  IN VOID  *Ptr
  )
{
  if (Ptr != NULL) {
    FreePool (Ptr);
  }
}

#define efi_allocate_pool(Size)  MwDecAllocPool (Size)
#define efi_free_pool(Ptr)       MwDecFreePool (Ptr)
#define efi_log(Msg)             MW_DEC_LOG (Msg)

typedef struct {
  int     mincode[17];
  int     maxcode[17];
  int     valptr[17];
  int     nvals;
  UINT16  lut[512];
} jhtab_t;

typedef struct {
  UINTN   *off;
  UINT32  *len;
  UINT32  *ms;
  UINTN    n;
  UINTN    cur;
  UINTN    W, H;
  UINTN    tgt_w, tgt_h;
  int      shift;
  int      ncomp;
  UINT8    comp_id[4], comp_h[4], comp_v[4], comp_tq[4];
  int      max_h, max_v;
  UINTN    cw[4], ch[4];
  UINT8   *plane[4];
  UINTN    lock_cw[4], lock_ch[4];
  int      lock_ncomp;
  int      locked;
  UINTN   *sxmap[4];

  UINT16   qtab[4][64];
  UINT8    qn[4];
  UINT8    dc_bits[4][16], dc_val[4][256], dc_have[4];
  UINT8    ac_bits[4][16], ac_val[4][256], ac_have[4];
  jhtab_t  htab[8];
  UINT8    clamp[768];
  INT32    blk[64];
  UINT8    blkidx[64];

  int      scan_n;
  int      scan_comp[4];
  UINT8    scan_dc[4], scan_ac[4];
  int      ri;
  INT32    dcpred[4];

  INT64    tmp[64];
} mjpeg_t;

static inline UINT32
rd32 (
  IN const UINT8  *p
  )
{
  return ((UINT32)p[0] << 24) | ((UINT32)p[1] << 16) |
         ((UINT32)p[2] << 8) | p[3];
}

static inline UINT16
rd16 (
  IN const UINT8  *p
  )
{
  return (UINT16)(((UINT16)p[0] << 8) | p[1]);
}

static inline UINT64
rd64 (
  IN const UINT8  *p
  )
{
  return ((UINT64)rd32 (p) << 32) | rd32 (p + 4);
}

//
// MJPEG / MP4 / GIF / PNG decoders
//
UINTN jpeg_parse_header (mjpeg_t *st, const UINT8 *d, UINTN size);
int jpeg_decode_scan (mjpeg_t *st, const UINT8 *d, UINTN size, UINTN scan_off);
VOID jpeg_composite (mjpeg_t *st, UINT32 *canvas);
VOID jpeg_lock_geometry (mjpeg_t *st);
int jpeg_frame (mjpeg_t *st, const UINT8 *d, UINTN size, UINT32 *canvas);
VOID mjpeg_state_free (mjpeg_t *st);
int mjpeg_advance_n (anim_t *a, UINTN n);
VOID jpeg_planes_free (mjpeg_t *st);

anim_t *gif_load (UINT8 *data, UINTN size);
int gif_advance (anim_t *a);
VOID gif_free (anim_t *a);

anim_t *mp4_load (UINT8 *data, UINTN size, UINTN tgt_w, UINTN tgt_h);

icon_t *png_load (UINT8 *data, UINTN size);
EFI_STATUS png_decompress (UINT8 *input, UINTN input_size,
                           UINT8 *output, UINTN *output_size);

anim_t *vbg_load (UINT8 *data, UINTN size);
int vbg_advance (anim_t *a);
VOID vbg_free (anim_t *a);

//
// Static JPEG/BMP loaders (mw-splash adapters)
//
icon_t *jpeg_load (UINT8 *data, UINTN size);
icon_t *bmp_load (UINT8 *data, UINTN size);

//
// Codec dispatch (anim.c)
//
int anim_advance_n (anim_t *a, UINTN n);
VOID anim_free (anim_t *a);

#endif // ANIM_DECODE_H
