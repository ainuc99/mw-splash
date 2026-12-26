// SPDX-License-Identifier: MIT
// =============================================================================
// splash_media.c —— \EFI\MW\splash.* 媒体发现、内容识别、选择与播放
// =============================================================================
// 需求见 docs/SPLASH_MEDIA_REQUIREMENTS.md：
//   * 搜索加载器所在卷 \EFI\MW\ 目录的直接子文件，文件名匹配 splash.*（大小写
//     不敏感，点号后至少 1 个字符）；
//   * 完全按内容识别格式（扩展名不参与判断）；
//   * 视频/动态媒体（MP4/MJPEG、GIF、VBG）优先，其次静态图片（PNG/BMP/JPEG），
//     最后内嵌默认 logo（由调用方处理）；
//   * 同类别多候选按文件名字典序升序逐个尝试，失败继续下一个/降级；
//   * 视频/GIF/VBG 只播放一遍；静态图片首帧显示起停留 3 秒；期间任意键立即结束。
// =============================================================================

#include "splash_common.h"
#include "splash_gfx.h"
#include "splash_input.h"
#include "splash_media.h"
#include "decoders/anim_decode.h"

#define MW_SPLASH_PATH_MAX       320u
#define MW_SPLASH_PREFIX_LEN     7u
#define MW_SPLASH_STATIC_HOLD_MS 3000u
#define MW_SPLASH_ANIM_MAX_SKIP  8u
#define MW_SPLASH_ANIM_POLL_MS   10u
#define MW_SPLASH_READ_CHUNK     (1024u * 1024u)

typedef enum {
  SplashKindVideo   = 0,
  SplashKindImage   = 1,
  SplashKindUnknown = 2,
} SPLASH_KIND;

typedef enum {
  SplashFmtUnknown = 0,
  SplashFmtPng,
  SplashFmtBmp,
  SplashFmtJpeg,
  SplashFmtGif,
  SplashFmtMp4,
  SplashFmtVbg,
} SPLASH_FMT;

typedef struct {
  CHAR16       *Name;    // 文件名（如 L"splash.xxx"）
  SPLASH_KIND   Kind;
  SPLASH_FMT    Format;
} SPLASH_CANDIDATE;

typedef struct {
  EFI_FILE_PROTOCOL  *Root;
} SPLASH_FS;

//
// 小工具
//

STATIC
UINT16
SplashLowerChar (
  IN CHAR16  Ch
  )
{
  if ((Ch >= L'A') && (Ch <= L'Z')) {
    return (UINT16)(Ch + (L'a' - L'A'));
  }
  return (UINT16)Ch;
}

STATIC
UINTN
SplashStrLen (
  IN CONST CHAR16  *Str
  )
{
  UINTN  Len = 0;

  while ((Str != NULL) && (Str[Len] != L'\0')) {
    Len++;
  }
  return Len;
}

STATIC
INTN
SplashNameCompare (
  IN CONST CHAR16  *A,
  IN CONST CHAR16  *B
  )
{
  UINTN  i;
  UINT16  Ca;
  UINT16  Cb;

  for (i = 0; ; i++) {
    Ca = SplashLowerChar (A[i]);
    Cb = SplashLowerChar (B[i]);
    if (Ca != Cb) {
      return (INTN)Ca - (INTN)Cb;
    }
    if (Ca == 0) {
      return 0;
    }
  }
}

/**
  检查文件名是否匹配 splash.*（点号后至少 1 个字符，大小写不敏感）。
**/
STATIC
BOOLEAN
SplashNameMatches (
  IN CONST CHAR16  *Name
  )
{
  static CONST CHAR16  Prefix[] = u"splash.";
  UINTN                Len;
  UINTN                i;

  if (Name == NULL) {
    return FALSE;
  }
  Len = SplashStrLen (Name);
  if (Len <= MW_SPLASH_PREFIX_LEN) {
    return FALSE;
  }
  for (i = 0; i < MW_SPLASH_PREFIX_LEN; i++) {
    if (SplashLowerChar (Name[i]) != SplashLowerChar (Prefix[i])) {
      return FALSE;
    }
  }
  return TRUE;
}

STATIC
BOOLEAN
SplashBuildPath (
  IN  CONST CHAR16  *Name,
  OUT CHAR16        *Path,
  IN  UINTN          PathCap
  )
{
  static CONST CHAR16  Dir[] = u"\\EFI\\MW\\";
  UINTN                DirLen;
  UINTN                NameLen;
  UINTN                i;

  DirLen  = SplashStrLen (Dir);
  NameLen = SplashStrLen (Name);
  if ((DirLen + NameLen + 1) > PathCap) {
    return FALSE;
  }
  for (i = 0; i < DirLen; i++) {
    Path[i] = Dir[i];
  }
  for (i = 0; i < NameLen; i++) {
    Path[DirLen + i] = Name[i];
  }
  Path[DirLen + NameLen] = L'\0';
  return TRUE;
}

//
// 文件系统访问
//

STATIC
BOOLEAN
SplashFsOpen (
  OUT SPLASH_FS    *Fs,
  IN  EFI_HANDLE    DeviceHandle
  )
{
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem;
  EFI_STATUS                       Status;

  ZeroMem (Fs, sizeof (*Fs));
  if (DeviceHandle == NULL) {
    return FALSE;
  }

  Status = uefi_call_wrapper (
             gBS->HandleProtocol,
             3,
             DeviceHandle,
             &gEfiSimpleFileSystemProtocolGuid,
             (VOID **)&FileSystem
             );
  if (EFI_ERROR (Status) || (FileSystem == NULL)) {
    return FALSE;
  }

  Status = uefi_call_wrapper (FileSystem->OpenVolume, 2, FileSystem, &Fs->Root);
  if (EFI_ERROR (Status) || (Fs->Root == NULL)) {
    return FALSE;
  }
  return TRUE;
}

STATIC
VOID
SplashFsClose (
  IN OUT SPLASH_FS  *Fs
  )
{
  if ((Fs != NULL) && (Fs->Root != NULL)) {
    uefi_call_wrapper (Fs->Root->Close, 1, Fs->Root);
    Fs->Root = NULL;
  }
}

/**
  读取目录下一项的文件名（跳过 . / .. 与目录项）。
**/
STATIC
BOOLEAN
SplashDirNext (
  IN  EFI_FILE_PROTOCOL  *Dir,
  OUT CHAR16             *NameOut,
  IN  UINTN               NameCap
  )
{
  UINT8             StackBuf[1024] __attribute__((aligned (8)));
  UINTN             Size;
  UINT8             *Buf;
  EFI_FILE_INFO     *Info;
  EFI_STATUS        Status;
  UINTN             NameLen;
  UINTN             i;

  if ((Dir == NULL) || (NameOut == NULL) || (NameCap == 0)) {
    return FALSE;
  }

  for (;;) {
    Buf  = StackBuf;
    Size = sizeof (StackBuf);
    Status = uefi_call_wrapper (Dir->Read, 3, Dir, &Size, Buf);
    if ((Status == EFI_BUFFER_TOO_SMALL) && (Size > sizeof (StackBuf))) {
      Buf = AllocatePool (Size);
      if (Buf == NULL) {
        return FALSE;
      }
      Status = uefi_call_wrapper (Dir->Read, 3, Dir, &Size, Buf);
    }
    if (EFI_ERROR (Status) || (Size == 0)) {
      if (Buf != StackBuf) {
        FreePool (Buf);
      }
      return FALSE;
    }
    if (Size < SIZE_OF_EFI_FILE_INFO + sizeof (CHAR16)) {
      if (Buf != StackBuf) {
        FreePool (Buf);
      }
      continue;
    }

    Info = (EFI_FILE_INFO *)Buf;
    if ((Info->Attribute & EFI_FILE_DIRECTORY) != 0) {
      if (Buf != StackBuf) {
        FreePool (Buf);
      }
      continue;
    }

    NameLen = (Size - SIZE_OF_EFI_FILE_INFO) / sizeof (CHAR16);
    if ((NameLen >= 2) && (Info->FileName[0] == L'.') &&
        ((Info->FileName[1] == L'\0') ||
         ((NameLen >= 3) && (Info->FileName[1] == L'.') && (Info->FileName[2] == L'\0'))))
    {
      if (Buf != StackBuf) {
        FreePool (Buf);
      }
      continue;
    }

    for (i = 0; (i < NameLen) && (i + 1 < NameCap) && (Info->FileName[i] != L'\0'); i++) {
      NameOut[i] = Info->FileName[i];
    }
    NameOut[i] = L'\0';
    if (Buf != StackBuf) {
      FreePool (Buf);
    }
    return TRUE;
  }
}

/**
  打开 \EFI\MW\ 目录（调用方负责 Close）。
**/
STATIC
EFI_FILE_PROTOCOL *
SplashOpenMediaDir (
  IN SPLASH_FS  *Fs
  )
{
  EFI_FILE_PROTOCOL  *Dir;
  EFI_STATUS         Status;

  Dir = NULL;
  if ((Fs == NULL) || (Fs->Root == NULL)) {
    return NULL;
  }
  Status = uefi_call_wrapper (
             Fs->Root->Open,
             5,
             Fs->Root,
             &Dir,
             u"\\EFI\\MW",
             EFI_FILE_MODE_READ,
             0
             );
  if (EFI_ERROR (Status) || (Dir == NULL)) {
    return NULL;
  }
  return Dir;
}

/**
  打开 \\EFI\\MW\\<Name> 文件（调用方负责 Close）。
**/
STATIC
EFI_FILE_PROTOCOL *
SplashOpenMediaFile (
  IN SPLASH_FS    *Fs,
  IN CONST CHAR16  *Name
  )
{
  CHAR16              Path[MW_SPLASH_PATH_MAX];
  EFI_FILE_PROTOCOL   *File;
  EFI_STATUS          Status;

  if (!SplashBuildPath (Name, Path, sizeof (Path) / sizeof (Path[0]))) {
    return NULL;
  }
  File = NULL;
  Status = uefi_call_wrapper (
             Fs->Root->Open,
             5,
             Fs->Root,
             &File,
             Path,
             EFI_FILE_MODE_READ,
             0
             );
  if (EFI_ERROR (Status) || (File == NULL)) {
    return NULL;
  }
  return File;
}

/**
  读取文件前若干字节用于内容嗅探。
**/
STATIC
UINTN
SplashReadPrefix (
  IN  SPLASH_FS    *Fs,
  IN  CONST CHAR16  *Name,
  OUT UINT8        *Buf,
  IN  UINTN         BufSize
  )
{
  EFI_FILE_PROTOCOL  *File;
  UINTN              Size;
  EFI_STATUS         Status;

  if ((Buf == NULL) || (BufSize == 0)) {
    return 0;
  }
  File = SplashOpenMediaFile (Fs, Name);
  if (File == NULL) {
    return 0;
  }
  Size   = BufSize;
  Status = uefi_call_wrapper (File->Read, 3, File, &Size, Buf);
  uefi_call_wrapper (File->Close, 1, File);
  if (EFI_ERROR (Status)) {
    return 0;
  }
  return Size;
}

/**
  读取整个文件（限制大小）；返回池缓冲，调用方 FreePool。
**/
STATIC
UINT8 *
SplashReadFile (
  IN  SPLASH_FS    *Fs,
  IN  CONST CHAR16  *Name,
  OUT UINTN        *SizeOut,
  IN  UINTN         MaxSize
  )
{
  EFI_FILE_PROTOCOL  *File;
  EFI_FILE_INFO      *Info;
  UINT8              InfoBuf[1024] __attribute__((aligned (8)));
  UINTN              InfoSize;
  EFI_STATUS         Status;
  UINT64             FileSize;
  UINT8              *Data;
  UINTN              Total;

  if (SizeOut != NULL) {
    *SizeOut = 0;
  }
  File = SplashOpenMediaFile (Fs, Name);
  if (File == NULL) {
    return NULL;
  }

  Info     = (EFI_FILE_INFO *)InfoBuf;
  InfoSize = sizeof (InfoBuf);
  Status   = uefi_call_wrapper (
               File->GetInfo,
               4,
               File,
               &gEfiFileInfoGuid,
               &InfoSize,
               Info
               );
  if (EFI_ERROR (Status)) {
    uefi_call_wrapper (File->Close, 1, File);
    return NULL;
  }

  FileSize = Info->FileSize;
  if ((FileSize == 0) || (FileSize > MaxSize) || (FileSize > (UINT64)(~(UINTN)0))) {
    uefi_call_wrapper (File->Close, 1, File);
    return NULL;
  }

  Data = AllocatePool ((UINTN)FileSize);
  if (Data == NULL) {
    uefi_call_wrapper (File->Close, 1, File);
    return NULL;
  }

  Total = 0;
  while (Total < (UINTN)FileSize) {
    UINTN  Want = (UINTN)FileSize - Total;
    if (Want > MW_SPLASH_READ_CHUNK) {
      Want = MW_SPLASH_READ_CHUNK;
    }
    Status = uefi_call_wrapper (File->Read, 3, File, &Want, Data + Total);
    if (EFI_ERROR (Status) || (Want == 0)) {
      break;
    }
    Total += Want;
  }
  uefi_call_wrapper (File->Close, 1, File);

  if (Total != (UINTN)FileSize) {
    FreePool (Data);
    return NULL;
  }
  if (SizeOut != NULL) {
    *SizeOut = Total;
  }
  return Data;
}

//
// 内容嗅探与候选管理
//

STATIC
SPLASH_FMT
SplashSniffFormat (
  IN CONST UINT8  *Data,
  IN UINTN         Size
  )
{
  if ((Size >= 8) &&
      (Data[0] == 0x89) && (Data[1] == 'P') && (Data[2] == 'N') && (Data[3] == 'G') &&
      (Data[4] == 0x0D) && (Data[5] == 0x0A) && (Data[6] == 0x1A) && (Data[7] == 0x0A))
  {
    return SplashFmtPng;
  }
  if ((Size >= 2) && (Data[0] == 'B') && (Data[1] == 'M')) {
    return SplashFmtBmp;
  }
  if ((Size >= 3) && (Data[0] == 0xFF) && (Data[1] == 0xD8) && (Data[2] == 0xFF)) {
    return SplashFmtJpeg;
  }
  if ((Size >= 6) && (Data[0] == 'G') && (Data[1] == 'I') && (Data[2] == 'F') &&
      (Data[3] == '8'))
  {
    return SplashFmtGif;
  }
  if ((Size >= 12) && (Data[4] == 'f') && (Data[5] == 't') &&
      (Data[6] == 'y') && (Data[7] == 'p'))
  {
    return SplashFmtMp4;
  }
  if ((Size >= 8) && (Data[0] == 'V') && (Data[1] == 'I') &&
      (Data[2] == 'S') && (Data[3] == 'O') && (Data[4] == 'R') &&
      (Data[5] == 'V') && (Data[6] == 'B') && (Data[7] == 'G'))
  {
    return SplashFmtVbg;
  }
  return SplashFmtUnknown;
}

STATIC
SPLASH_KIND
SplashFormatKind (
  IN SPLASH_FMT  Format
  )
{
  switch (Format) {
    case SplashFmtMp4:
    case SplashFmtGif:
    case SplashFmtVbg:
      return SplashKindVideo;
    case SplashFmtPng:
    case SplashFmtBmp:
    case SplashFmtJpeg:
      return SplashKindImage;
    default:
      return SplashKindUnknown;
  }
}

STATIC
VOID
SplashFreeCandidates (
  IN OUT SPLASH_CANDIDATE  *Candidates,
  IN     UINTN              Count
  )
{
  UINTN  i;

  if (Candidates == NULL) {
    return;
  }
  for (i = 0; i < Count; i++) {
    if (Candidates[i].Name != NULL) {
      FreePool (Candidates[i].Name);
      Candidates[i].Name = NULL;
    }
  }
}

STATIC
VOID
SplashSortCandidates (
  IN OUT SPLASH_CANDIDATE  *Candidates,
  IN     UINTN              Count
  )
{
  UINTN  i;
  UINTN  j;
  SPLASH_CANDIDATE  Temp;

  for (i = 1; i < Count; i++) {
    Temp = Candidates[i];
    j    = i;
    while ((j > 0) && (SplashNameCompare (Candidates[j - 1].Name, Temp.Name) > 0)) {
      Candidates[j] = Candidates[j - 1];
      j--;
    }
    Candidates[j] = Temp;
  }
}

/**
  枚举 \EFI\MW\splash.* 候选并按文件名升序排列、按内容识别类型。
**/
STATIC
UINTN
SplashEnumerateCandidates (
  IN  SPLASH_FS           *Fs,
  OUT SPLASH_CANDIDATE    **CandidatesOut
  )
{
  EFI_FILE_PROTOCOL  *Dir;
  CHAR16             NameBuf[MW_SPLASH_PATH_MAX];
  SPLASH_CANDIDATE   *Candidates;
  UINTN              Count;
  UINTN              i;
  UINT8              Prefix[16];
  UINTN              PrefixLen;

  *CandidatesOut = NULL;
  Dir = SplashOpenMediaDir (Fs);
  if (Dir == NULL) {
    return 0;
  }

  Candidates = AllocateZeroPool (sizeof (SPLASH_CANDIDATE) * MW_SPLASH_MAX_CANDIDATES);
  if (Candidates == NULL) {
    uefi_call_wrapper (Dir->Close, 1, Dir);
    return 0;
  }

  Count = 0;
  while (SplashDirNext (Dir, NameBuf, sizeof (NameBuf) / sizeof (NameBuf[0]))) {
    if (!SplashNameMatches (NameBuf)) {
      continue;
    }
    if (Count >= MW_SPLASH_MAX_CANDIDATES) {
      MW_DBG (u"mw-splash: too many splash.* candidates, ignoring rest\n");
      break;
    }

    UINTN  Len = SplashStrLen (NameBuf);
    CHAR16 *Copy = AllocatePool ((Len + 1) * sizeof (CHAR16));
    if (Copy == NULL) {
      continue;
    }
    for (i = 0; i <= Len; i++) {
      Copy[i] = NameBuf[i];
    }
    Candidates[Count].Name   = Copy;
    Candidates[Count].Kind   = SplashKindUnknown;
    Candidates[Count].Format = SplashFmtUnknown;
    Count++;
  }
  uefi_call_wrapper (Dir->Close, 1, Dir);

  SplashSortCandidates (Candidates, Count);

  for (i = 0; i < Count; i++) {
    PrefixLen = SplashReadPrefix (Fs, Candidates[i].Name, Prefix, sizeof (Prefix));
    Candidates[i].Format = SplashSniffFormat (Prefix, PrefixLen);
    Candidates[i].Kind   = SplashFormatKind (Candidates[i].Format);
    if (Candidates[i].Kind == SplashKindUnknown) {
      MW_DBG (u"mw-splash: skip unsupported media: %s\n", Candidates[i].Name);
    }
  }

  *CandidatesOut = Candidates;
  return Count;
}

//
// 播放与停留
//

STATIC
UINTN
SplashFrameDelayMs (
  IN UINTN  Delay
  )
{
  if (Delay < MW_SPLASH_ANIM_POLL_MS) {
    return MW_SPLASH_ANIM_POLL_MS;
  }
  return Delay;
}

/**
  静态图片：首帧已绘制，停留 3 秒（任意键提前结束）。
**/
STATIC
VOID
SplashHoldImage (
  IN UINTN  HoldMs
  )
{
  UINT64  Start;
  UINT64  Now;

  SplashFlushKeys ();
  Start = SplashNowMs ();
  for (;;) {
    if (SplashAnyKeyPressed ()) {
      break;
    }
    Now = SplashNowMs ();
    if ((Now - Start) >= HoldMs) {
      break;
    }
    UINT64  Remaining = HoldMs - (Now - Start);
    if (Remaining > MW_SPLASH_ANIM_POLL_MS) {
      Remaining = MW_SPLASH_ANIM_POLL_MS;
    }
    if (Remaining == 0) {
      Remaining = 1;
    }
    SplashStallMs ((UINTN)Remaining);
  }
}

/**
  视频/GIF/VBG：播放一遍（任意键提前结束）。首帧已绘制在屏幕上。
**/
STATIC
VOID
SplashPlayAnimation (
  IN anim_t             *Anim,
  IN MW_SPLASH_SURFACE  *Surface,
  IN MW_SPLASH_BLIT     *Blit,
  IN UINTN               Delay,
  IN BOOLEAN             Opaque
  )
{
  UINT64  NextMs;
  UINT64  Now;
  UINTN   Hold;
  UINTN   Late;
  UINTN   Skip;
  UINTN   Left;
  UINTN   NewHold;

  SplashFlushKeys ();
  Hold   = SplashFrameDelayMs (Delay);
  NextMs = SplashNowMs () + Hold;

  for (;;) {
    if (SplashAnyKeyPressed ()) {
      break;
    }

    Now = SplashNowMs ();
    if (Now >= NextMs) {
      if ((Anim->frame_count <= 1) ||
          ((Anim->cur + 1) >= Anim->frame_count))
      {
        break;
      }

      Hold = SplashFrameDelayMs (Anim->cur_delay);
      Late = (UINTN)(Now - NextMs);
      Skip = 1 + (Late / Hold);
      if (Skip > MW_SPLASH_ANIM_MAX_SKIP) {
        Skip = MW_SPLASH_ANIM_MAX_SKIP;
      }
      Left = Anim->frame_count - 1 - Anim->cur;
      if (Skip > Left) {
        Skip = Left;
      }
      if (Skip == 0) {
        Skip = 1;
      }

      {
        UINT64  Scheduled = NextMs + (UINT64)Skip * Hold;
        UINT64  NowAfter;

        if (!anim_advance_n (Anim, Skip)) {
          break;
        }
        SplashBlitDraw (Surface, Blit, Anim->canvas, Opaque);
        NewHold  = SplashFrameDelayMs (Anim->cur_delay);
        NowAfter = SplashNowMs ();
        if (Scheduled <= NowAfter) {
          Scheduled = NowAfter + NewHold;
        }
        NextMs = Scheduled;
      }
    } else {
      UINT64  Remaining = NextMs - Now;
      if (Remaining > MW_SPLASH_ANIM_POLL_MS) {
        Remaining = MW_SPLASH_ANIM_POLL_MS;
      }
      if (Remaining == 0) {
        Remaining = 1;
      }
      SplashStallMs ((UINTN)Remaining);
    }
  }
}

/**
  释放 icon_t（图片解码结果）。
**/
STATIC
VOID
SplashFreeImage (
  IN icon_t  *Image
  )
{
  if (Image == NULL) {
    return;
  }
  if (Image->pixels != NULL) {
    FreePool (Image->pixels);
  }
  if (Image->scaled != NULL) {
    FreePool (Image->scaled);
  }
  FreePool (Image);
}

/**
  尝试加载并播放/显示一个候选。

  @retval TRUE   已把某候选首次显示到屏幕并完成播放/停留（含按键跳过）。
  @retval FALSE  该候选无法加载/解码（应继续尝试下一个候选）。
**/
STATIC
BOOLEAN
SplashTryCandidate (
  IN SPLASH_FS            *Fs,
  IN MW_SPLASH_SURFACE    *Surface,
  IN SPLASH_CANDIDATE     *Candidate
  )
{
  UINT8              *Data;
  UINTN              Size;
  MW_SPLASH_BLIT     Blit;
  icon_t             *Image;
  anim_t             *Anim;

  Data = SplashReadFile (Fs, Candidate->Name, &Size, (UINTN)MW_SPLASH_MAX_FILE_SIZE);
  if (Data == NULL) {
    MW_DBG (u"mw-splash: cannot read media: %s\n", Candidate->Name);
    return FALSE;
  }

  MW_DBG (
    u"mw-splash: trying %s (%d bytes, format=%d)\n",
    Candidate->Name,
    (int)Size,
    (int)Candidate->Format
    );

  if (Candidate->Kind == SplashKindImage) {
    Image = NULL;
    switch (Candidate->Format) {
      case SplashFmtPng:
        Image = png_load (Data, Size);
        break;
      case SplashFmtBmp:
        Image = bmp_load (Data, Size);
        break;
      case SplashFmtJpeg:
        Image = jpeg_load (Data, Size);
        break;
      default:
        break;
    }
    FreePool (Data);
    if ((Image == NULL) || (Image->pixels == NULL) ||
        (Image->width == 0) || (Image->height == 0))
    {
      SplashFreeImage (Image);
      return FALSE;
    }

    if (!SplashBlitPrepare (&Blit, Surface, Image->width, Image->height)) {
      SplashFreeImage (Image);
      return FALSE;
    }
    SplashBlitDraw (
      Surface,
      &Blit,
      Image->pixels,
      Candidate->Format != SplashFmtPng
      );
    SplashHoldImage (MW_SPLASH_STATIC_HOLD_MS);
    SplashBlitFree (&Blit);
    SplashFreeImage (Image);
    return TRUE;
  }

  //
  // 视频/动态媒体：GIF、MP4(MJPEG) 与 VBG。解码器接管 Data 的所有权。
  //
  Anim = NULL;
  switch (Candidate->Format) {
    case SplashFmtGif:
      Anim = gif_load (Data, Size);
      break;
    case SplashFmtMp4:
      Anim = mp4_load (Data, Size, Surface->Width, Surface->Height);
      break;
    case SplashFmtVbg:
      Anim = vbg_load (Data, Size);
      break;
    default:
      FreePool (Data);
      return FALSE;
  }
  if ((Anim == NULL) || (Anim->canvas == NULL) ||
      (Anim->width == 0) || (Anim->height == 0) ||
      (Anim->frame_count == 0))
  {
    if (Anim != NULL) {
      anim_free (Anim);
    }
    return FALSE;
  }

  if (!SplashBlitPrepare (&Blit, Surface, Anim->width, Anim->height)) {
    anim_free (Anim);
    return FALSE;
  }

  {
    BOOLEAN  Opaque = (Candidate->Format == SplashFmtMp4) ||
                      (Candidate->Format == SplashFmtVbg);

    SplashBlitDraw (Surface, &Blit, Anim->canvas, Opaque);
    SplashPlayAnimation (Anim, Surface, &Blit, Anim->cur_delay, Opaque);
  }
  SplashBlitFree (&Blit);
  anim_free (Anim);
  return TRUE;
}

BOOLEAN
SplashPlayMedia (
  IN EFI_HANDLE          ImageHandle,
  IN MW_SPLASH_SURFACE   *Surface
  )
{
  EFI_STATUS                  Status;
  EFI_LOADED_IMAGE_PROTOCOL   *LoadedImage;
  SPLASH_FS                   Fs;
  SPLASH_CANDIDATE            *Candidates;
  UINTN                       Count;
  UINTN                       Pass;
  UINTN                       i;
  BOOLEAN                     Played;

  if ((ImageHandle == NULL) || (Surface == NULL)) {
    return FALSE;
  }

  Status = uefi_call_wrapper (
             gBS->HandleProtocol,
             3,
             ImageHandle,
             &gEfiLoadedImageProtocolGuid,
             (VOID **)&LoadedImage
             );
  if (EFI_ERROR (Status) || (LoadedImage == NULL) || (LoadedImage->DeviceHandle == NULL)) {
    return FALSE;
  }

  if (!SplashFsOpen (&Fs, LoadedImage->DeviceHandle)) {
    return FALSE;
  }

  Candidates = NULL;
  Count = SplashEnumerateCandidates (&Fs, &Candidates);
  if ((Count == 0) || (Candidates == NULL)) {
    if (Candidates != NULL) {
      FreePool (Candidates);
    }
    SplashFsClose (&Fs);
    return FALSE;
  }

  Played = FALSE;
  for (Pass = 0; (Pass < 2) && !Played; Pass++) {
    for (i = 0; i < Count; i++) {
      if ((UINTN)Candidates[i].Kind != Pass) {
        continue;
      }
      if (SplashTryCandidate (&Fs, Surface, &Candidates[i])) {
        Played = TRUE;
        break;
      }
    }
  }

  SplashFreeCandidates (Candidates, Count);
  FreePool (Candidates);
  SplashFsClose (&Fs);
  return Played;
}
