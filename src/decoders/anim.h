/*
 * anim.h - animation / decoded-image structures used by the media decoders.
 *
 * Adapted from Visor-BootManager (https://github.com/IO-ZetZor/Visor-BootManager)
 * Upstream commit: 2b03e996a10ff9e82cd58feb094fa1b1376d3679
 * Copyright (c) 2026, IO-ZetZor
 * SPDX-License-Identifier: BSD-2-Clause
 * Modifications for mw-splash: gnu-efi adaptation, shared decoded-image type.
 */
#ifndef ANIM_H
#define ANIM_H

#include <efi.h>

typedef struct {
    UINTN    width;
    UINTN    height;
    UINT32  *pixels;      /* 0xAARRGGBB (opaque pixels have 0xFF alpha) */
    UINTN    scaled_size; /* unused by mw-splash (kept for png_load compat) */
    UINT32  *scaled;      /* unused by mw-splash */
} icon_t;

typedef struct {
    UINTN    width;
    UINTN    height;
    UINTN    frame_count;
    UINTN    loops;

    UINT8   *data;
    UINTN    size;
    UINTN    first_frame_off;

    UINT32  *canvas;
    UINT32  *restore;
    UINT8   *plane;

    UINT16  *lzw_prefix;
    UINT8   *lzw_suffix;
    UINT8   *lzw_stack;

    UINT8    gct[256 * 3];
    UINTN    gct_n;

    UINTN    next_off;
    UINTN    cur;
    UINTN    loops_done;
    UINT64   next_ms;
    UINT16   cur_delay;

    int      pending_disposal;
    UINTN    pending_x, pending_y, pending_w, pending_h;

    UINTN   *xmap;
    UINTN   *ymap;
    UINTN    map_w;
    UINTN    map_h;

    int      codec;
    void    *mj;
} anim_t;

#endif
