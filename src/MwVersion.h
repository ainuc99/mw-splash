// SPDX-License-Identifier: MIT
// =============================================================================
// MwVersion.h —— mw-splash 版本号（独立维护）
// =============================================================================
// 注意：gnu-efi 使用 C11 的 u"..." 字符串字面量（UTF-16），不使用 L"..."（32 位
// wchar_t）。splash 调试日志中会打印该版本。
// =============================================================================

#ifndef MW_SPLASH_VERSION_H_
#define MW_SPLASH_VERSION_H_

#define MW_VERSION  u"1.0.0"
#define MW_BUILD    (1)

#endif // MW_SPLASH_VERSION_H_
