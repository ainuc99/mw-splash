#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate synthetic test media for mw-splash.

All files are created procedurally from flat colors and simple shapes; no
third-party media is included.  Outputs cover the supported formats and
decoder variants:

  media/png/splash.png        320x200 RGB test card (PNG)
  media/png-alpha/splash.png  320x200 RGBA alpha-compositing test
  media/bmp24/splash.bmp      320x200 24bpp uncompressed BMP
  media/bmp32/splash.bmp      320x200 32bpp uncompressed BMP
  media/jpg/splash.jpg        320x200 baseline RGB JPEG
  media/jpg-gray/splash.jpg   320x200 baseline grayscale JPEG
  media/gif/splash.gif        320x200 animated GIF (3 frames x 300 ms)
  media/mp4/splash.mp4        320x200 MJPEG MP4 (20 frames x 100 ms)
  media/vbg/splash.vbg        VBG v3 + motion compensation
  media/vbg-nomc/splash.vbg   VBG v3 without motion compensation
  media/vbg-v2/splash.vbg     VBG v2 (tiled delta, no MC)
  media/vbg-v1/splash.vbg     VBG v1 (flat delta, 2 frames x 500 ms)

Requirements: Python 3 with Pillow, ffmpeg/ffprobe, and numpy (numpy is used
by tools/vbg_encode.py).  Run from anywhere:

    python3 test/gen_test_media.py
"""

import io
import pathlib
import struct
import subprocess
import sys
import tempfile
import zlib

from PIL import Image, ImageDraw

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
OUT = HERE / "media"
VBG_ENCODE = ROOT / "tools" / "vbg_encode.py"

W, H = 320, 200
FRAME_MS = 100
FRAMES = 20

C_RED = (220, 30, 30)
C_GREEN = (30, 200, 60)
C_BLUE = (30, 60, 220)
C_YELLOW = (230, 211, 41)
C_WHITE = (255, 255, 255)

C_MP4_BG = (15, 24, 47)
C_MP4_FG = (239, 184, 47)
C_VBG_BG = (40, 20, 50)
C_VBG_FG = (60, 220, 220)


def out_path(rel):
    path = OUT / rel
    path.parent.mkdir(parents=True, exist_ok=True)
    return path


def make_test_card():
    """320x200 quadrant test card with a white center square."""
    im = Image.new("RGB", (W, H), (0, 0, 0))
    d = ImageDraw.Draw(im)
    d.rectangle((0, 0, W // 2 - 1, H // 2 - 1), fill=C_RED)
    d.rectangle((W // 2, 0, W - 1, H // 2 - 1), fill=C_GREEN)
    d.rectangle((0, H // 2, W // 2 - 1, H - 1), fill=C_BLUE)
    d.rectangle((W // 2, H // 2, W - 1, H - 1), fill=C_YELLOW)
    cx, cy = W // 2, H // 2
    d.rectangle((cx - 20, cy - 20, cx + 19, cy + 19), fill=C_WHITE)
    return im


def make_alpha_test():
    """320x200 RGBA image: transparent background, semi-transparent block,
    opaque white center.  After flattening over black (c*alpha/255):
      outside   -> (0, 0, 0)
      block     -> (100, 50, 25)   [from (200, 100, 50, 128)]
      center    -> (255, 255, 255)
    """
    im = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.rectangle((40, 40, W - 41, H - 41), fill=(200, 100, 50, 128))
    cx, cy = W // 2, H // 2
    d.rectangle((cx - 20, cy - 20, cx + 19, cy + 19), fill=(255, 255, 255, 255))
    return im


def write_static_images():
    card = make_test_card()
    card.save(out_path("png/splash.png"), format="PNG", optimize=True)
    make_alpha_test().save(out_path("png-alpha/splash.png"), format="PNG", optimize=True)
    card.save(out_path("bmp24/splash.bmp"), format="BMP")
    card.convert("RGBA").save(out_path("bmp32/splash.bmp"), format="BMP")
    card.save(out_path("jpg/splash.jpg"), format="JPEG", quality=90)
    card.convert("L").save(out_path("jpg-gray/splash.jpg"), format="JPEG", quality=90)


def make_gif_frame(bg_color, square_x):
    palette = list(bg_color) + [0, 0, 0] * 255
    palette[3:6] = list(C_WHITE)
    im = Image.new("P", (W, H), 0)
    im.putpalette(palette)
    d = ImageDraw.Draw(im)
    d.rectangle((square_x, 80, square_x + 39, 119), fill=1)
    return im


def write_gif():
    frames = [
        make_gif_frame(C_RED, 20),
        make_gif_frame(C_GREEN, 140),
        make_gif_frame(C_BLUE, 260),
    ]
    frames[0].save(
        out_path("gif/splash.gif"),
        format="GIF",
        save_all=True,
        append_images=frames[1:],
        duration=300,
        loop=0,
        disposal=2,
        optimize=False,
    )


def make_anim_frames(bg, fg):
    frames = []
    for i in range(FRAMES):
        im = Image.new("RGB", (W, H), bg)
        d = ImageDraw.Draw(im)
        x = round(i * (W - 40) / (FRAMES - 1))
        d.rectangle((x, 80, x + 39, 119), fill=fg)
        frames.append(im)
    return frames


def write_mjpeg_mp4(frames, path):
    with tempfile.TemporaryDirectory(prefix="mw-splash-test-") as td:
        td_path = pathlib.Path(td)
        for i, im in enumerate(frames):
            im.save(td_path / f"f{i:04d}.png")
        subprocess.run(
            [
                "ffmpeg",
                "-y",
                "-hide_banner",
                "-loglevel",
                "error",
                "-framerate",
                str(1000 // FRAME_MS),
                "-i",
                str(td_path / "f%04d.png"),
                "-c:v",
                "mjpeg",
                "-pix_fmt",
                "yuvj420p",
                "-q:v",
                "5",
                "-r",
                str(1000 // FRAME_MS),
                "-an",
                str(path),
            ],
            check=True,
        )


def vbg_frame(frame_type, payload):
    return bytes([frame_type]) + struct.pack("<I", len(payload)) + payload


def write_vbg_files():
    vbg_common = ["--fps", str(1000 // FRAME_MS), "--scale", f"{W}x{H}"]
    with tempfile.TemporaryDirectory(prefix="mw-splash-vbg-") as td:
        src = pathlib.Path(td) / "src.mp4"
        write_mjpeg_mp4(make_anim_frames(C_VBG_BG, C_VBG_FG), src)
        subprocess.run(
            [sys.executable, str(VBG_ENCODE), str(src), str(out_path("vbg/splash.vbg"))]
            + vbg_common,
            check=True,
        )
        subprocess.run(
            [
                sys.executable,
                str(VBG_ENCODE),
                str(src),
                str(out_path("vbg-nomc/splash.vbg")),
                "--mv-range",
                "0",
            ]
            + vbg_common,
            check=True,
        )

    # v2: reuse the v3 no-MC frame stream with a 32-byte v2 header (no
    # flags/max_delta fields; frame types 0/2 are valid for v2).
    nomc = out_path("vbg-nomc/splash.vbg").read_bytes()
    magic, ver, w, h, n, delay, flags, _max_delta = struct.unpack_from(
        "<8sIIIIIII", nomc, 0
    )
    if magic != b"VISORVBG" or ver != 3 or flags != 0:
        raise RuntimeError("unexpected vbg-nomc output header")
    v2_header = struct.pack("<8sIIIII", b"VISORVBG", 2, w, h, n, delay) + b"\x00" * 4
    out_path("vbg-v2/splash.vbg").write_bytes(v2_header + nomc[40:])

    # v1: two frames (500 ms each), JPEG keyframe + flat delta (+100 per
    # channel) compressed as raw DEFLATE.
    buf = io.BytesIO()
    Image.new("RGB", (W, H), (0, 0, 0)).save(buf, format="JPEG", quality=95)
    keyframe = buf.getvalue()
    residual = bytes((100, 100, 100)) * (W * H)
    co = zlib.compressobj(level=9, wbits=-15)
    delta = co.compress(residual) + co.flush()
    v1_header = struct.pack("<8sIIIII", b"VISORVBG", 1, W, H, 2, 500) + b"\x00" * 4
    out_path("vbg-v1/splash.vbg").write_bytes(
        v1_header + vbg_frame(0, keyframe) + vbg_frame(1, delta)
    )


def main():
    write_static_images()
    write_gif()
    write_mjpeg_mp4(
        make_anim_frames(C_MP4_BG, C_MP4_FG), out_path("mp4/splash.mp4")
    )
    write_vbg_files()
    for path in sorted(OUT.rglob("*")):
        if path.is_file():
            print(f"{path.relative_to(ROOT)}  ({path.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
