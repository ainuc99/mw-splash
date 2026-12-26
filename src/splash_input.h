// SPDX-License-Identifier: MIT
// =============================================================================
// splash_input.h —— 单调时钟与 ConIn 按键检测
// =============================================================================

#ifndef MW_SPLASH_INPUT_H_
#define MW_SPLASH_INPUT_H_

#include <efi.h>
#include <efilib.h>

VOID
SplashClockInit (
  VOID
  );

UINT64
SplashNowUs (
  VOID
  );

UINT64
SplashNowMs (
  VOID
  );

VOID
SplashStallMs (
  IN UINTN  Milliseconds
  );

VOID
SplashFlushKeys (
  VOID
  );

BOOLEAN
SplashAnyKeyPressed (
  VOID
  );

#endif // MW_SPLASH_INPUT_H_
