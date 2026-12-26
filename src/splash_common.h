// SPDX-License-Identifier: MIT
// =============================================================================
// splash_common.h —— mw-splash 公共宏与媒体处理上限
// =============================================================================

#ifndef MW_SPLASH_COMMON_H_
#define MW_SPLASH_COMMON_H_

#include <efi.h>
#include <efilib.h>

//
// 调试日志：默认关闭；构建时加 EXTRA_CFLAGS=-DMW_SPLASH_DEBUG 开启。
//
#ifdef MW_SPLASH_DEBUG
  #define MW_DBG(...)        Print (__VA_ARGS__)
  #define MW_DEC_LOG(Msg)    Print (u"%s\n", (Msg))
#else
  #define MW_DBG(...)        do { } while (0)
  #define MW_DEC_LOG(Msg)    ((VOID)(Msg))
#endif

//
// 媒体文件与解码安全上限（与 docs/SPLASH_MEDIA_REQUIREMENTS.md 一致）
//
#define MW_SPLASH_MAX_FILE_SIZE  (256ULL * 1024 * 1024)
#define MW_SPLASH_MAX_DIM        8192u
#define MW_SPLASH_MAX_PIXELS     (16u * 1024u * 1024u)
#define MW_SPLASH_MAX_FRAMES     16384u

// 各候选媒体在扫描阶段最多保留的数量（防止异常目录耗尽内存）
#define MW_SPLASH_MAX_CANDIDATES 64u

#endif // MW_SPLASH_COMMON_H_
