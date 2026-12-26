/*
 * splash_wc.c - request Write-Combining memory attributes for the GOP
 * framebuffer.
 *
 * Adapted from Visor-BootManager (https://github.com/IO-ZetZor/Visor-BootManager)
 * Upstream commit: 2b03e996a10ff9e82cd58feb094fa1b1376d3679
 * Copyright (c) 2026, IO-ZetZor
 * SPDX-License-Identifier: BSD-2-Clause
 * Modifications for mw-splash: standalone helper for mw-splash; CPU Arch
 * protocol call via uefi_call_wrapper; x86_64 MTRR/PAT fallback; IA32 and
 * AArch64 use the CPU Arch protocol only.
 */

#include "splash_wc.h"

//
// Partial EFI_CPU_ARCH_PROTOCOL view (fields up to SetMemoryAttributes match
// the UEFI specification); gnu-efi does not ship this protocol header.
//
typedef EFI_STATUS (EFIAPI *MW_CPU_SET_MEMORY_ATTRIBUTES) (
  IN VOID                  *This,
  IN EFI_PHYSICAL_ADDRESS  BaseAddress,
  IN UINT64                Length,
  IN UINT64                Attributes
  );

typedef struct {
  VOID                             *FlushDataCache;
  VOID                             *EnableInterrupt;
  VOID                             *DisableInterrupt;
  VOID                             *GetInterruptState;
  VOID                             *Init;
  VOID                             *RegisterInterruptHandler;
  VOID                             *GetTimerValue;
  MW_CPU_SET_MEMORY_ATTRIBUTES      SetMemoryAttributes;
} MW_CPU_ARCH_PROTOCOL;

STATIC
BOOLEAN
SplashCpuArchSetWc (
  IN UINT64  Base,
  IN UINT64  Size
  )
{
  STATIC EFI_GUID             mCpuArchGuid = {
    0x26baccb1, 0x6f42, 0x11d4,
    { 0xbc, 0xe7, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81 }
  };
  MW_CPU_ARCH_PROTOCOL        *Cpu;
  EFI_STATUS                  Status;

  Cpu    = NULL;
  Status = uefi_call_wrapper (
             gBS->LocateProtocol,
             3,
             &mCpuArchGuid,
             NULL,
             (VOID **)&Cpu
             );
  if (EFI_ERROR (Status) || (Cpu == NULL) ||
      (Cpu->SetMemoryAttributes == NULL))
  {
    return FALSE;
  }

  Status = uefi_call_wrapper (
             Cpu->SetMemoryAttributes,
             4,
             Cpu,
             Base,
             Size,
             EFI_MEMORY_WC
             );
  return !EFI_ERROR (Status);
}

#if defined (__x86_64__)

#define MSR_MTRRCAP         0x0FE
#define MSR_MTRR_DEF_TYPE   0x2FF
#define MSR_MTRR_PHYSBASE0  0x200
#define MTRR_TYPE_WC        0x01
#define MSR_IA32_PAT        0x277

#define PTE_P               (1ULL << 0)
#define PTE_PWT             (1ULL << 3)
#define PTE_PCD             (1ULL << 4)
#define PTE_PS              (1ULL << 7)
#define PTE_PAT4K           (1ULL << 7)
#define PTE_PATLG           (1ULL << 12)
#define PTE_ADDR            0x000FFFFFFFFFF000ULL

STATIC
VOID
XCpuid (
  IN  UINT32  Leaf,
  OUT UINT32  *A,
  OUT UINT32  *B,
  OUT UINT32  *C,
  OUT UINT32  *D
  )
{
  __asm__ __volatile__ (
    "cpuid"
    : "=a" (*A), "=b" (*B), "=c" (*C), "=d" (*D)
    : "a" (Leaf), "c" (0)
    );
}

STATIC
UINT64
XRdmsr (
  IN UINT32  Index
  )
{
  UINT32  Lo;
  UINT32  Hi;

  __asm__ __volatile__ ("rdmsr" : "=a" (Lo), "=d" (Hi) : "c" (Index));
  return ((UINT64)Hi << 32) | Lo;
}

STATIC
VOID
XWrmsr (
  IN UINT32  Index,
  IN UINT64  Value
  )
{
  __asm__ __volatile__ (
    "wrmsr"
    :
    : "c" (Index), "a" ((UINT32)Value), "d" ((UINT32)(Value >> 32))
    );
}

STATIC
VOID
XWbinvd (
  VOID
  )
{
  __asm__ __volatile__ ("wbinvd" ::: "memory");
}

STATIC
UINT64
XRdcr0 (
  VOID
  )
{
  UINT64  Value;

  __asm__ __volatile__ ("mov %%cr0,%0" : "=r" (Value));
  return Value;
}

STATIC
VOID
XWrcr0 (
  IN UINT64  Value
  )
{
  __asm__ __volatile__ ("mov %0,%%cr0" : : "r" (Value) : "memory");
}

STATIC
UINT64
XRdcr3 (
  VOID
  )
{
  UINT64  Value;

  __asm__ __volatile__ ("mov %%cr3,%0" : "=r" (Value));
  return Value;
}

STATIC
VOID
XWrcr3 (
  IN UINT64  Value
  )
{
  __asm__ __volatile__ ("mov %0,%%cr3" : : "r" (Value) : "memory");
}

STATIC
UINT64
XRdcr4 (
  VOID
  )
{
  UINT64  Value;

  __asm__ __volatile__ ("mov %%cr4,%0" : "=r" (Value));
  return Value;
}

STATIC
VOID
XWrcr4 (
  IN UINT64  Value
  )
{
  __asm__ __volatile__ ("mov %0,%%cr4" : : "r" (Value) : "memory");
}

STATIC
BOOLEAN
MtrrAddWc (
  IN UINT64  Base,
  IN UINT64  Size
  )
{
  UINT64  Cap;
  UINT32  Vcnt;
  UINT32  A;
  UINT32  B;
  UINT32  C;
  UINT32  D;
  UINT32  MaxPhys;
  UINT64  Pmask;
  UINT64  Sz;
  INTN    Slot;
  UINT32  i;
  UINT64  Pb;
  UINT64  Pm;
  UINT64  Nb;
  UINT64  Nm;
  UINT64  Flags;
  UINT64  Cr0;
  UINT64  DefType;

  Cap  = XRdmsr (MSR_MTRRCAP);
  Vcnt = (UINT32)(Cap & 0xFF);
  if ((Cap & (1ULL << 10)) == 0 || Vcnt == 0) {
    return FALSE;
  }

  MaxPhys = 36;
  XCpuid (0x80000000, &A, &B, &C, &D);
  if (A >= 0x80000008) {
    XCpuid (0x80000008, &A, &B, &C, &D);
    MaxPhys = A & 0xFF;
  }
  if ((MaxPhys < 32) || (MaxPhys > 52)) {
    MaxPhys = 40;
  }
  Pmask = (MaxPhys >= 64 ? ~0ULL : ((1ULL << MaxPhys) - 1)) & ~0xFFFULL;

  Sz = 0x1000;
  while (Sz < Size) {
    Sz <<= 1;
  }
  if ((Base & (Sz - 1)) != 0) {
    return FALSE;
  }

  Slot = -1;
  for (i = 0; i < Vcnt; i++) {
    Pm = XRdmsr (MSR_MTRR_PHYSBASE0 + 2 * i + 1);
    Pb = XRdmsr (MSR_MTRR_PHYSBASE0 + 2 * i);
    if ((Pm & (1ULL << 11)) == 0) {
      if (Slot < 0) {
        Slot = (INTN)i;
      }
      continue;
    }
    if (((Pb & 0xFF) == MTRR_TYPE_WC) && ((Pb & Pmask) == (Base & Pmask))) {
      return TRUE;
    }
  }
  if (Slot < 0) {
    return FALSE;
  }

  Nb = (Base & Pmask) | MTRR_TYPE_WC;
  Nm = ((~(Sz - 1)) & Pmask) | (1ULL << 11);

  __asm__ __volatile__ ("pushfq; pop %0; cli" : "=r" (Flags) : : "memory");
  Cr0 = XRdcr0 ();
  XWrcr0 ((Cr0 & ~(1ULL << 29)) | (1ULL << 30));
  XWbinvd ();
  XWrcr3 (XRdcr3 ());
  DefType = XRdmsr (MSR_MTRR_DEF_TYPE);
  XWrmsr (MSR_MTRR_DEF_TYPE, DefType & ~(1ULL << 11));

  XWrmsr (MSR_MTRR_PHYSBASE0 + 2 * (UINT32)Slot, Nb);
  XWrmsr (MSR_MTRR_PHYSBASE0 + 2 * (UINT32)Slot + 1, Nm);

  XWrmsr (MSR_MTRR_DEF_TYPE, DefType | (1ULL << 11));
  XWbinvd ();
  XWrcr3 (XRdcr3 ());
  XWrcr0 (Cr0);
  if (Flags & 0x200) {
    __asm__ __volatile__ ("sti");
  }
  return TRUE;
}

STATIC
VOID
PatSetSlot1Wc (
  VOID
  )
{
  UINT64  Flags;
  UINT64  Cr4;
  UINT64  Cr0;
  UINT64  Pat;

  __asm__ __volatile__ ("pushfq; pop %0; cli" : "=r" (Flags) : : "memory");
  Cr4 = XRdcr4 ();
  if (Cr4 & (1ULL << 7)) {
    XWrcr4 (Cr4 & ~(1ULL << 7));
  }
  Cr0 = XRdcr0 ();
  XWrcr0 ((Cr0 & ~(1ULL << 29)) | (1ULL << 30));
  XWbinvd ();
  XWrcr3 (XRdcr3 ());
  Pat  = XRdmsr (MSR_IA32_PAT);
  Pat  = (Pat & ~(0xFFULL << 8)) | (0x01ULL << 8);
  XWrmsr (MSR_IA32_PAT, Pat);
  XWbinvd ();
  XWrcr3 (XRdcr3 ());
  XWrcr0 (Cr0);
  if (Cr4 & (1ULL << 7)) {
    XWrcr4 (Cr4);
  }
  if (Flags & 0x200) {
    __asm__ __volatile__ ("sti");
  }
}

STATIC
UINT64
PteSetWc (
  IN UINT64  Va
  )
{
  UINT64  *Pml4;
  UINT64  *Entry;
  UINT64  *Pdpt;
  UINT64  *Pd;
  UINT64  *Pt;

  Pml4  = (UINT64 *)(UINTN)(XRdcr3 () & PTE_ADDR);
  Entry = &Pml4[(Va >> 39) & 0x1FF];
  if ((*Entry & PTE_P) == 0) {
    return 0;
  }
  Pdpt  = (UINT64 *)(UINTN)(*Entry & PTE_ADDR);
  Entry = &Pdpt[(Va >> 30) & 0x1FF];
  if ((*Entry & PTE_P) == 0) {
    return 0;
  }
  if (*Entry & PTE_PS) {
    *Entry = (*Entry & ~(PTE_PCD | PTE_PATLG)) | PTE_PWT;
    return 1ULL << 30;
  }
  Pd    = (UINT64 *)(UINTN)(*Entry & PTE_ADDR);
  Entry = &Pd[(Va >> 21) & 0x1FF];
  if ((*Entry & PTE_P) == 0) {
    return 0;
  }
  if (*Entry & PTE_PS) {
    *Entry = (*Entry & ~(PTE_PCD | PTE_PATLG)) | PTE_PWT;
    return 1ULL << 21;
  }
  Pt    = (UINT64 *)(UINTN)(*Entry & PTE_ADDR);
  Entry = &Pt[(Va >> 12) & 0x1FF];
  if ((*Entry & PTE_P) == 0) {
    return 0;
  }
  *Entry = (*Entry & ~(PTE_PCD | PTE_PAT4K)) | PTE_PWT;
  return 1ULL << 12;
}

STATIC
BOOLEAN
FbPtSetWc (
  IN UINT64  Base,
  IN UINT64  Size
  )
{
  UINT64  Flags;
  UINT64  Cr0;
  UINT64  Va;
  UINT64  End;
  UINT64  Page;
  UINT64  Cr4;
  BOOLEAN Ok;

  __asm__ __volatile__ ("pushfq; pop %0; cli" : "=r" (Flags) : : "memory");
  Cr0 = XRdcr0 ();
  XWrcr0 (Cr0 & ~(1ULL << 16));

  Ok = TRUE;
  Va = Base & ~0xFFFULL;
  End = Base + Size;
  while (Va < End) {
    Page = PteSetWc (Va);
    if (Page == 0) {
      Ok = FALSE;
      break;
    }
    Va = (Va & ~(Page - 1)) + Page;
  }

  XWrcr0 (Cr0);

  Cr4 = XRdcr4 ();
  if (Cr4 & (1ULL << 7)) {
    XWrcr4 (Cr4 & ~(1ULL << 7));
    XWrcr4 (Cr4);
  } else {
    XWrcr3 (XRdcr3 ());
  }
  if (Flags & 0x200) {
    __asm__ __volatile__ ("sti");
  }
  return Ok;
}

#endif // __x86_64__

CONST CHAR16 *
SplashFbMakeWc (
  IN UINT64  Base,
  IN UINT64  Size
  )
{
  BOOLEAN  CpuOk;

  if ((Base == 0) || (Size == 0)) {
    return u"none";
  }

  CpuOk = SplashCpuArchSetWc (Base, Size);

#if defined (__x86_64__)
  {
    BOOLEAN        MtrrOk;
    BOOLEAN        PatOk;
    STATIC BOOLEAN PatReady = FALSE;

    MtrrOk = MtrrAddWc (Base, Size);
    if (!PatReady) {
      PatSetSlot1Wc ();
      PatReady = TRUE;
    }
    PatOk = FbPtSetWc (Base, Size);

    if (PatOk) {
      return MtrrOk ? u"pat+mtrr" : u"pat";
    }
    if (MtrrOk) {
      return u"mtrr";
    }
    return CpuOk ? u"cpu-arch" : u"none";
  }
#else
  return CpuOk ? u"cpu-arch" : u"none";
#endif
}
