// SPDX-License-Identifier: MIT
// =============================================================================
// splash_input.c —— 单调时钟与 ConIn 按键检测
// =============================================================================
// 时钟：x86_64/ia32 使用 TSC 并用 BS->Stall 校准；aarch64 使用 CNTVCT/CNTFRQ。
// 按键：轮询 ST->ConIn->ReadKeyStroke()，任意键即返回 TRUE。
// =============================================================================

#include "splash_common.h"
#include "splash_input.h"

VOID
SplashStallMs (
  IN UINTN  Milliseconds
  )
{
  if (Milliseconds == 0) {
    return;
  }
  uefi_call_wrapper (gBS->Stall, 1, Milliseconds * 1000);
}

#if defined (__x86_64__) || defined (__i386__)

STATIC UINT64  mTscPerUs = 0;

STATIC
inline
UINT64
ReadTsc (
  VOID
  )
{
  UINT32  Lo;
  UINT32  Hi;

  __asm__ __volatile__ ("rdtsc" : "=a" (Lo), "=d" (Hi));
  return ((UINT64)Hi << 32) | Lo;
}

VOID
SplashClockInit (
  VOID
  )
{
  UINT64  Start;
  UINT64  Elapsed;

  if (mTscPerUs != 0) {
    return;
  }

  Start = ReadTsc ();
  SplashStallMs (10);
  Elapsed = ReadTsc () - Start;
  mTscPerUs = Elapsed / 10000;
  if (mTscPerUs == 0) {
    mTscPerUs = 1;
  }
}

UINT64
SplashNowUs (
  VOID
  )
{
  if (mTscPerUs == 0) {
    SplashClockInit ();
  }
  return ReadTsc () / mTscPerUs;
}

UINT64
SplashNowMs (
  VOID
  )
{
  return SplashNowUs () / 1000;
}

#elif defined (__aarch64__)

STATIC UINT64  mCntPerUs = 0;

STATIC
inline
UINT64
ReadCntVct (
  VOID
  )
{
  UINT64  Value;

  __asm__ __volatile__ ("isb; mrs %0, cntvct_el0" : "=r" (Value));
  return Value;
}

STATIC
inline
UINT64
ReadCntFrq (
  VOID
  )
{
  UINT64  Value;

  __asm__ __volatile__ ("mrs %0, cntfrq_el0" : "=r" (Value));
  return Value;
}

VOID
SplashClockInit (
  VOID
  )
{
  UINT64  Frequency;

  if (mCntPerUs != 0) {
    return;
  }

  Frequency = ReadCntFrq ();
  mCntPerUs = Frequency / 1000000;
  if (mCntPerUs == 0) {
    mCntPerUs = 1;
  }
}

UINT64
SplashNowUs (
  VOID
  )
{
  if (mCntPerUs == 0) {
    SplashClockInit ();
  }
  return ReadCntVct () / mCntPerUs;
}

UINT64
SplashNowMs (
  VOID
  )
{
  return SplashNowUs () / 1000;
}

#else
  #error "mw-splash: unsupported architecture for clock"
#endif

VOID
SplashFlushKeys (
  VOID
  )
{
  SIMPLE_INPUT_INTERFACE  *ConIn;

  if (gST == NULL) {
    return;
  }
  ConIn = gST->ConIn;
  if (ConIn == NULL) {
    return;
  }
  uefi_call_wrapper (ConIn->Reset, 2, ConIn, FALSE);
}

BOOLEAN
SplashAnyKeyPressed (
  VOID
  )
{
  SIMPLE_INPUT_INTERFACE  *ConIn;
  EFI_INPUT_KEY              Key;

  if (gST == NULL) {
    return FALSE;
  }
  ConIn = gST->ConIn;
  if (ConIn == NULL) {
    return FALSE;
  }
  return !EFI_ERROR (
                     uefi_call_wrapper (
                       ConIn->ReadKeyStroke,
                       2,
                       ConIn,
                       &Key
                       )
                     );
}
