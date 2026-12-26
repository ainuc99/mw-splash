#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# =============================================================================
# 云固件 splash 图生成器（assets/mw-logo.png → src/SplashLogo.h）
# =============================================================================
# mw-splash（发布名 EFI/BOOT/BOOT<ARCH>.EFI）在链式加载 MW.<arch>.efi 之前显示
# splash 屏，展示产品 logo。为把引导加载器做“小、快、无依赖”，
# splash 在**生成期**离线转换，运行期只做“行程解码 + 直写帧缓存”：
#
#   * 二值化 + 1bpp 打包：logo 本身即黑白（白底 + 黑色圆角方块 + 白色云/芯片
#     图形与“云固件”文字），不存在中间色，所以不需要灰度——直接二值化后按
#     1 位/像素打包（行字节对齐，MSB 在左）。运行期只判位取“黑/白”两色，
#     无任何色彩换算，数据量也只有灰度的 1/8；
#   * 去背：logo 四周（圆角方块之外）为纯白，若原样绘制会出现白色边框。脚本
#     从图像 4 边 flood fill 出“圆角方块之外”的连通白色区域并置黑，得到
#     “黑底 + 白色图形”的干净 splash（黑底与屏幕底色一致，视觉上只剩 logo）。
#     去背阈值取得很低（BORDER_THRESHOLD = 16）是**必须**的：圆角边缘有 1~2
#     像素的抗锯齿过渡带（灰度 1..254），阈值过高会把这圈过渡带留在画面上，
#     表现为 logo 周围一圈淡淡的“幽灵方框”；取 16 可把过渡带一并并入外侧白区
#     （内侧纯黑为 0，不会被误填，故不会漏进 logo 图形内部）；
#   * 缩放：一次性缩放到 MW_SPLASH_LOGO_SIZE（默认 512）见方，运行时不做缩放；
#   * 压缩：对打包后的位图做 PackBits RLE（大量连续全黑/全白字节），运行期顺序
#     解码直写帧缓存，无图像库依赖、无需额外缓冲。
#
# 用法：
#   python3 tools/gen_splash_logo.py [输入 png] [输出 .h] [--size N] [--threshold T]
#   make logo
#
#   默认：输入 = assets/mw-logo.png，输出 = src/SplashLogo.h，size = 512
#
# 依赖：Python 3 + Pillow（仅生成期需要；生成物入库，正常构建不需要本脚本）。
# =============================================================================
import argparse
import os
import sys

try:
    from PIL import Image
except ImportError:  # pragma: no cover
    sys.stderr.write("需要 Pillow：pip install pillow\n")
    raise SystemExit(1)

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT_DIR = os.path.dirname(SCRIPT_DIR)
DEFAULT_INPUT = os.path.join(ROOT_DIR, "assets", "mw-logo.png")
DEFAULT_OUTPUT = os.path.join(ROOT_DIR, "src", "SplashLogo.h")

# 去背（flood fill）阈值：必须很低，否则圆角抗锯齿过渡带会残留成“幽灵方框”
BORDER_THRESHOLD = 16
# 二值化阈值：logo 无中间色，仅用于把抗锯齿像素判为黑/白
BINARY_THRESHOLD = 128


def remove_outer_border(pixels, size, threshold):
    """从图像 4 边 flood fill 掉圆角方块之外的白色区域（置 0）。

    logo 的白色图形被黑色圆角方块包围，与外部白色区域不连通，因此只清外部。
    """
    visited = bytearray(size * size)
    stack = []

    def push(x, y):
        idx = y * size + x
        if not visited[idx] and pixels[idx] >= threshold:
            visited[idx] = 1
            stack.append(idx)

    for i in range(size):
        push(i, 0)
        push(i, size - 1)
        push(0, i)
        push(size - 1, i)

    while stack:
        idx = stack.pop()
        pixels[idx] = 0
        x = idx % size
        y = idx // size
        if x > 0:
            push(x - 1, y)
        if x + 1 < size:
            push(x + 1, y)
        if y > 0:
            push(x, y - 1)
        if y + 1 < size:
            push(x, y + 1)


def binarize(pixels, threshold):
    """二值化：logo 无中间色，去背残留的抗锯齿过渡带在此一并抹平。"""
    return bytearray(255 if v >= threshold else 0 for v in pixels)


def pack_1bpp(pixels, size):
    """按 1 位/像素打包（行字节对齐，MSB 在左）：置位 = 白，清位 = 黑。"""
    bytes_per_row = (size + 7) // 8
    packed = bytearray(bytes_per_row * size)
    for y in range(size):
        row = y * size
        base = y * bytes_per_row
        for x in range(size):
            if pixels[row + x] >= 128:
                packed[base + (x >> 3)] |= 0x80 >> (x & 7)
    return bytes(packed)


def packbits(data):
    """PackBits RLE（与运行时解码一一对应）。

      控制字节 c < 128  : 其后 (c+1) 字节为字面量
      控制字节 c >= 128 : 其后 1 字节重复 (257-c) 次
    """
    out = bytearray()
    i = 0
    n = len(data)
    while i < n:
        j = i + 1
        while j < n and data[j] == data[i] and j - i < 128:
            j += 1
        if j - i >= 3:                      # 可压缩行程
            out.append(257 - (j - i))
            out.append(data[i])
            i = j
        else:                               # 字面量
            k = i
            while k < n and (k - i) < 128:
                if k + 2 < n and data[k] == data[k + 1] == data[k + 2]:
                    break
                k += 1
            out.append(k - i - 1)
            out.extend(data[i:k])
            i = k
    return bytes(out)


def emit_array(fh, name, blob, per_line=16):
    fh.write("STATIC CONST UINT8 %s[] = {\n" % name)
    for i in range(0, len(blob), per_line):
        chunk = blob[i:i + per_line]
        fh.write("  " + " ".join("0x%02X," % b for b in chunk) + "\n")
    fh.write("};\n\n")


def main():
    ap = argparse.ArgumentParser(description="生成 mw-splash splash 头文件")
    ap.add_argument("input", nargs="?", default=DEFAULT_INPUT, help="输入 PNG（默认 assets/mw-logo.png）")
    ap.add_argument("output", nargs="?", default=DEFAULT_OUTPUT, help="输出 .h（默认 SplashLogo.h）")
    ap.add_argument("--size", type=int, default=512, help="splash 显示边长（像素，默认 512）")
    ap.add_argument("--threshold", type=int, default=BINARY_THRESHOLD,
                    help="二值化阈值（默认 %d）" % BINARY_THRESHOLD)
    ap.add_argument("--border-threshold", type=int, default=BORDER_THRESHOLD,
                    help="去背 flood fill 阈值（默认 %d，调高会把圆角抗锯齿带留在画面上）"
                         % BORDER_THRESHOLD)
    args = ap.parse_args()

    size = args.size
    img = Image.open(args.input).convert("L").resize((size, size), Image.LANCZOS)
    pixels = bytearray(img.tobytes())
    remove_outer_border(pixels, size, args.border_threshold)
    pixels = binarize(pixels, args.threshold)
    packed = pack_1bpp(pixels, size)
    bytes_per_row = (size + 7) // 8

    blob = packbits(packed)
    print("输入: %s" % args.input)
    print("尺寸: %dx%d  二值位图 %d 字节  RLE %d 字节（%.1f%%，相对 1bpp）"
          % (size, size, len(packed), len(blob), 100.0 * len(blob) / len(packed)))

    with open(args.output, "w") as fh:
        fh.write("// SPDX-License-Identifier: MIT\n")
        fh.write("// =============================================================================\n")
        fh.write("// SplashLogo.h —— 云固件 splash 图（**自动生成，请勿手改**）\n")
        fh.write("// =============================================================================\n")
        fh.write("// 由 tools/gen_splash_logo.py 从 assets/mw-logo.png 生成：\n")
        fh.write("//   去外部白底(阈值 %d) → 二值化(阈值 %d) → %dx%d → 1bpp 打包 → PackBits RLE\n"
                 % (BORDER_THRESHOLD, BINARY_THRESHOLD, size, size))
        fh.write("// 运行期顺序解码行程，按位直写 GOP 帧缓存：置位画白、清位画黑，\n")
        fh.write("// 故 BGRA / RGBA / BitMask 三种像素格式都能直接用（黑白两色已按格式算好）。\n")
        fh.write("// 源图变更后重新生成：make logo\n")
        fh.write("// =============================================================================\n\n")
        fh.write("#ifndef MW_SPLASH_LOGO_H_\n#define MW_SPLASH_LOGO_H_\n\n")
        fh.write("/// splash 图边长（像素，正方形；绘制时居中，超出屏幕部分自动裁剪）\n")
        fh.write("#define MW_SPLASH_LOGO_SIZE   %d\n\n" % size)
        fh.write("/// 1bpp 位图每行字节数（行字节对齐，MSB 在左）\n")
        fh.write("#define MW_SPLASH_LOGO_BYTES_PER_ROW  %d\n\n" % bytes_per_row)
        fh.write("/// 1bpp 位图总字节数（图像占用的前这么多行程字节）\n")
        fh.write("#define MW_SPLASH_LOGO_PACKED_SIZE  %d\n\n" % len(packed))
        fh.write("/// splash 图 RLE 数据长度（字节）\n")
        fh.write("#define MW_SPLASH_LOGO_RLE_SIZE  %d\n\n" % len(blob))
        fh.write("/// PackBits RLE：c<128 → 其后 (c+1) 字节字面量；c>=128 → 其后 1 字节重复 (257-c) 次\n")
        emit_array(fh, "mSplashLogoRle", blob)
        fh.write("#endif // MW_SPLASH_LOGO_H_\n")

    print("输出: %s" % args.output)


if __name__ == "__main__":
    main()
