#!/usr/bin/env python3
"""Convert an animated GIF into a 1-bit frame file for the 128x64 OLED (desktop tool).

Each frame is scaled to fit the screen (aspect kept, centred), dithered to
black and white and packed in framebuf.MONO_HLSB order so gif.py can blit it
straight into the display buffer. Output layout:

    b"OLG1"  u8 width  u8 height  u16 frames
    then per frame: u16 duration_ms, width*height/8 bytes of MONO_HLSB pixels

Usage:
    python tools/gif2oled.py gifs/bubu.gif bubu.bin [--crop] [--no-invert]
                                                    [--threshold 128] [--preview out.png]

Needs Pillow:  .venv/bin/pip install pillow
"""
import argparse
import struct

from PIL import Image, ImageOps, ImageSequence

WIDTH, HEIGHT = 128, 64


def load_frames(path):
    """Yield (grayscale PIL image, duration ms) with transparency flattened on white."""
    im = Image.open(path)
    for f in ImageSequence.Iterator(im):
        rgba = f.convert("RGBA")
        flat = Image.new("RGBA", rgba.size, (255, 255, 255, 255))
        flat.alpha_composite(rgba)
        yield flat.convert("L"), int(f.info.get("duration", 100)) or 100


def content_box(frames, margin=8):
    """Union of the non-white areas of all frames, padded by `margin` pixels."""
    box = None
    for g, _ in frames:
        bb = ImageOps.invert(g).getbbox()
        if bb is None:
            continue
        box = bb if box is None else (min(box[0], bb[0]), min(box[1], bb[1]),
                                      max(box[2], bb[2]), max(box[3], bb[3]))
    if box is None:
        return None
    w, h = frames[0][0].size
    return (max(0, box[0] - margin), max(0, box[1] - margin),
            min(w, box[2] + margin), min(h, box[3] + margin))


def to_screen(gray, invert, threshold, crop=None):
    """Scale to fit WIDTHxHEIGHT, centre on white, return a mode-1 image (1 = lit)."""
    if crop:
        gray = gray.crop(crop)
    w, h = gray.size
    s = min(WIDTH / w, HEIGHT / h)
    scaled = gray.resize((max(1, round(w * s)), max(1, round(h * s))), Image.LANCZOS)
    canvas = Image.new("L", (WIDTH, HEIGHT), 255)
    canvas.paste(scaled, ((WIDTH - scaled.width) // 2, (HEIGHT - scaled.height) // 2))
    if invert:                      # dark background, lit outlines: OLED-friendly
        canvas = canvas.point(lambda v: 255 - v)
    if threshold is None:
        return canvas.convert("1")  # Floyd-Steinberg dither
    return canvas.point(lambda v: 255 if v >= threshold else 0).convert("1")


def pack_hlsb(img):
    """MONO_HLSB: one byte per 8 horizontal pixels, MSB = leftmost."""
    # PIL packs mode "1" rows MSB-first with byte-aligned rows: identical to
    # MONO_HLSB when the width is a multiple of 8.
    return img.tobytes()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("gif")
    ap.add_argument("out")
    ap.add_argument("--crop", action="store_true",
                    help="crop away blank borders (union of all frames' content) before scaling")
    ap.add_argument("--no-invert", action="store_true", help="keep white background lit")
    ap.add_argument("--threshold", type=int, help="hard threshold 0-255 instead of dithering")
    ap.add_argument("--preview", help="write a PNG contact sheet of the converted frames")
    args = ap.parse_args()

    src = list(load_frames(args.gif))
    crop = content_box(src) if args.crop else None
    if crop:
        print("cropping to", crop, "of", src[0][0].size)
    frames = [(to_screen(g, not args.no_invert, args.threshold, crop), d) for g, d in src]
    with open(args.out, "wb") as f:
        f.write(b"OLG1" + struct.pack("<BBH", WIDTH, HEIGHT, len(frames)))
        for img, dur in frames:
            f.write(struct.pack("<H", dur) + pack_hlsb(img))
    total_ms = sum(d for _, d in frames)
    print("%d frames, %d ms per loop, %d bytes -> %s" % (len(frames), total_ms, 8 + len(frames) * (2 + WIDTH * HEIGHT // 8), args.out))

    if args.preview:
        sheet = Image.new("L", (WIDTH * 2, HEIGHT * 2 * len(frames)), 128)
        for i, (img, _) in enumerate(frames):
            sheet.paste(img.convert("L").resize((WIDTH * 2, HEIGHT * 2), Image.NEAREST), (0, i * HEIGHT * 2))
        sheet.save(args.preview)
        print("preview ->", args.preview)


if __name__ == "__main__":
    main()
