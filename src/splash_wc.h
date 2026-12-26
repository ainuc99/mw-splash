// SPDX-License-Identifier: MIT
// =============================================================================
// splash_wc.h —— 尝试把 GOP 帧缓存设置为写合并（WC）内存
// =============================================================================

#ifndef MW_SPLASH_WC_H_
#define MW_SPLASH_WC_H_

#include <efi.h>
#include <efilib.h>

/**
  尝试把 [Base, Base+Size) 帧缓存设置为 Write-Combining。

  先尝试 UEFI CPU Arch Protocol 的 SetMemoryAttributes(EFI_MEMORY_WC)；在
  x86_64 上再尝试 MTRR WC 与 PAT/页表 WC（与 Visor-BootManager 相同策略）。
  失败不影响后续使用；返回值仅用于调试日志。

  @param[in]  Base  帧缓存物理基址。
  @param[in]  Size  帧缓存大小（字节）。
  @return 实际生效的方法名：u"pat+mtrr" / u"pat" / u"mtrr" /
          u"cpu-arch" / u"none"。
**/
CONST CHAR16 *
SplashFbMakeWc (
  IN UINT64  Base,
  IN UINT64  Size
  );

#endif // MW_SPLASH_WC_H_
