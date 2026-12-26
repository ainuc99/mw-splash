// SPDX-License-Identifier: MIT
// =============================================================================
// splash_media.h —— \EFI\MW\splash.* 媒体发现、识别与播放
// =============================================================================

#ifndef MW_SPLASH_MEDIA_H_
#define MW_SPLASH_MEDIA_H_

#include <efi.h>
#include <efilib.h>
#include "splash_gfx.h"

/**
  查找并播放/显示 \EFI\MW\splash.* 媒体。

  优先级：视频/动态媒体（MP4/MJPEG、GIF、VBG）> 静态图片（PNG/BMP/JPEG）> 返回 FALSE
  交给调用方使用内嵌默认 logo。

  @param[in]  ImageHandle  本加载器镜像句柄（用于读取 LoadedImage->DeviceHandle）。
  @param[in]  Surface      已定位的 GOP splash 表面。
  @retval TRUE   已成功加载并完成某个媒体的播放/停留（自然结束或按键跳过）。
  @retval FALSE  没有可用媒体；调用方应回退内嵌 logo 并立即链式加载。
**/
BOOLEAN
SplashPlayMedia (
  IN EFI_HANDLE          ImageHandle,
  IN MW_SPLASH_SURFACE   *Surface
  );

#endif // MW_SPLASH_MEDIA_H_
