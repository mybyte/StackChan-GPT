#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Pack 320x240 PNG sequences for StackChan. Requires Pillow 9.1 or later.

Each named clip is a subdirectory containing alphabetically ordered frames.
Only neutral is required. Missing clips use the first neutral frame.
An optional timing.json sets milliseconds per frame for supplied clips,
e.g. {"neutral": 250, "speaking": 100}. The default is 125 ms.
"""
import argparse
import json
from pathlib import Path
import struct

from PIL import Image


# The order is part of the SCA1 format. Keep in sync with Emotion in emotion.h.
CLIPS = ("neutral", "happy", "laughing", "angry", "sad", "crying", "sleepy",
         "doubtful", "speaking", "listening", "thinking", "smug", "wink", "love",
         "surprised", "scared", "confused", "annoyed", "bored", "rollingeyes",
         "suspicious", "embarrassed", "dizzy", "sick", "cool", "greedy", "cheering",
         "waving", "facepalm", "shrug", "thumbsup", "dancing", "furious", "evil",
         "shocked", "toasting")
WIDTH, HEIGHT = 320, 240
MAX_BYTES = 768 * 1024


def pack(clips):
    """Return an SCA1 file given {clip_name: (frame_ms, list_of_rgb_images)}."""
    if set(clips) != set(CLIPS):
        raise ValueError(f"Expected clips: {', '.join(CLIPS)}")

    timings = bytearray()
    frames = []
    for name in CLIPS:
        ms, images = clips[name]
        if type(ms) is not int or not 50 <= ms <= 3000:
            raise ValueError(f"{name} requires an integer duration of 50-3000 ms")
        if not 1 <= len(images) <= 64:
            raise ValueError(f"{name} requires 1-64 frames")
        for image in images:
            if image.mode != "RGB" or image.size != (WIDTH, HEIGHT):
                raise ValueError(f"{name} requires {WIDTH}x{HEIGHT} RGB frames")
        timings.extend(struct.pack("<HH", len(images), ms))
        frames.extend(images)

    # One quantization pass keeps the palette stable between clips. Dithering
    # would make identical tiles differ according to their surrounding pixels.
    atlas = Image.new("RGB", (WIDTH, HEIGHT * len(frames)))
    for i, image in enumerate(frames):
        atlas.paste(image, (0, i * HEIGHT))
    indexed = atlas.quantize(colors=256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    atlas.close()
    colors = indexed.getpalette()
    colors.extend([0] * (768 - len(colors)))
    palette = bytearray()
    for r, g, b in zip(colors[::3], colors[1::3], colors[2::3]):
        palette.extend(struct.pack("<H", (r >> 3) << 11 | (g >> 2) << 5 | (b >> 3)))

    pixels = indexed.tobytes()
    # Each frame has 10x10 blocks, each block has 4x3 tiles. Both dictionaries
    # are shared across clips so even partial changes reuse most of the art.
    tiles, blocks, maps = {}, {}, []
    for y in range(0, indexed.height, 24):
        for x in range(0, WIDTH, 32):
            block = []
            for ty in range(y, y + 24, 8):
                for tx in range(x, x + 32, 8):
                    start = ty * WIDTH + tx
                    tile = b"".join(pixels[i:i+8] for i in range(start, start + 8 * WIDTH, WIDTH))
                    block.append(tiles.setdefault(tile, len(tiles)))
            maps.append(blocks.setdefault(tuple(block), len(blocks)))

    size = 8 + len(timings) + len(palette) + 64 * len(tiles) + 24 * len(blocks) + 2 * len(maps)
    if size > MAX_BYTES:
        raise ValueError(f"Avatar exceeds 768 KiB ({size} bytes, {len(tiles)} tiles, {len(blocks)} blocks). "
                         "Reduce frame count or simplify changing areas.")
    header = struct.pack("<4sHH", b"SCA1", len(tiles), len(blocks))
    block_table = b"".join(struct.pack("<12H", *block) for block in blocks)
    return b"".join((header, timings, palette, b"".join(tiles), block_table, struct.pack(f"<{len(maps)}H", *maps)))


def load_clips(source):
    timing_file = source / "timing.json"
    timing = json.loads(timing_file.read_text(encoding="utf-8")) if timing_file.exists() else {}
    if not isinstance(timing, dict) or set(timing).difference(CLIPS):
        raise ValueError("timing.json must map known clip names to frame durations in ms")
    clips = {}
    for name in CLIPS:
        directory = source / name
        if name != "neutral" and not directory.exists():
            if name in timing:
                raise ValueError(f"{name} has a duration in timing.json but no frame directory")
            continue
        paths = sorted((p for p in directory.glob("*.png") if ".env" not in p.name.lower()), key=lambda p: p.name)
        if not 1 <= len(paths) <= 64:
            raise ValueError(f"{directory} requires 1-64 PNG files")
        frames = []
        for path in paths:
            with Image.open(path, formats=["PNG"]) as image:
                if image.size != (WIDTH, HEIGHT):
                    raise ValueError(f"{path} must be {WIDTH}x{HEIGHT}")
                # Flatten transparency onto the display's black background.
                rgba = image.convert("RGBA")
                frame = Image.new("RGB", image.size)
                frame.paste(rgba, mask=rgba.getchannel("A"))
                frames.append(frame)
        clips[name] = (timing.get(name, 125), frames)
    neutral_ms, neutral_frames = clips["neutral"]
    fallback = (neutral_ms, neutral_frames[:1])
    for name in CLIPS:
        clips.setdefault(name, fallback)
    return clips


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("source", type=Path,
                        help=f"directory containing neutral and any optional clips: {', '.join(CLIPS[1:])}")
    parser.add_argument("output", type=Path, help="output .sca file")
    args = parser.parse_args()
    try:
        data = pack(load_clips(args.source))
        args.output.write_bytes(data)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(f"Wrote {args.output} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
