/*
 * anim.c - codec-agnostic animation advance/free dispatch.
 *
 * Adapted from Visor-BootManager (https://github.com/IO-ZetZor/Visor-BootManager)
 * Upstream commit: 2b03e996a10ff9e82cd58feb094fa1b1376d3679
 * Copyright (c) 2026, IO-ZetZor
 * SPDX-License-Identifier: BSD-2-Clause
 * Modifications for mw-splash: gnu-efi adaptation; removed unused
 * anim_advance() wrapper.
 */
#include "anim_decode.h"

int anim_advance_n(anim_t *a, UINTN n) {
    if (!a || n == 0) return 0;
    if (a->codec == 1) return mjpeg_advance_n(a, n);
    if (a->codec == 2) {
        UINTN done = 0;
        for (UINTN i = 0; i < n; i++) {
            if (!vbg_advance(a)) break;
            done++;
        }
        return done > 0;
    }
    UINTN done = 0;
    for (UINTN i = 0; i < n; i++) {
        if (!gif_advance(a)) break;
        done++;
    }
    return done > 0;
}

void anim_free(anim_t *a) {
    if (!a) return;
    if (a->codec == 1) {
        mjpeg_state_free(a->mj);
        a->mj = NULL;
    } else if (a->codec == 2) {
        vbg_free(a);
    }
    gif_free(a);
}
