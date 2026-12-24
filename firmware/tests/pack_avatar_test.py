#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Host tests for the SD avatar packer. Requires Pillow."""
from pathlib import Path
import random
import struct
import sys
import tempfile
import unittest

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from pack_avatar import CLIPS, load_clips, pack


class AvatarPackerTest(unittest.TestCase):
    def setUp(self):
        frame = Image.new("RGB", (320, 240), "black")
        self.clips = {name: (125, [frame]) for name in CLIPS}

    def test_tile_order_color_and_reuse(self):
        frame = self.clips["neutral"][1][0].copy()
        frame.putpixel((8, 0), (255, 0, 0))
        frame.putpixel((9, 0), (0, 255, 0))
        frame.putpixel((8, 1), (0, 0, 255))
        frame.paste(frame.crop((8, 0, 16, 8)), (0, 8))
        frame.paste(frame.crop((0, 0, 32, 24)), (64, 24))
        self.clips["neutral"] = (200, [frame, frame])
        data = pack(self.clips)
        self.assertEqual(struct.unpack_from("<4s6H", data), (b"SCA1", 2, 2, 2, 200, 1, 125))
        palette = struct.unpack_from("<256H", data, 152)
        tile = data[664 + 64:664 + 128]
        self.assertEqual([palette[tile[i]] for i in (0, 1, 2, 8)], [0xf800, 0x07e0, 0, 0x001f])
        self.assertEqual(struct.unpack_from("<12H", data, 664 + 128), (0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0))
        maps = data[664 + 128 + 48:]
        self.assertEqual(len(maps), 37 * 200)
        self.assertEqual(struct.unpack_from("<3H", maps), (0, 1, 1))
        self.assertEqual(struct.unpack_from("<H", maps, 12 * 2), (0,))
        self.assertEqual(maps[:200], maps[200:400])
        self.assertEqual(maps[400:], b"\x01\x00" * 3500)

    def test_shared_palette(self):
        frame = Image.new("RGB", (320, 240))
        frame.putdata([(i % 16 * 16, i // 16 * 16, 80) for i in range(256)] * 300)
        clips = {name: (125, [frame]) for name in CLIPS}
        palette = struct.unpack_from("<256H", pack(clips), 152)
        self.assertEqual(len(set(palette)), 256)
        # A 257th color requires quantization. Unchanged pixels in the final
        # clip should still share the first clip's tiles and blocks.
        extra = frame.copy()
        extra.putpixel((0, 0), (255, 255, 255))
        clips["toasting"] = (125, [extra])
        packed = pack(clips)
        self.assertEqual(packed[-198:], packed[-398:-200])
        self.assertEqual(packed, pack(dict(reversed(list(clips.items())))))

    def test_png_sequence(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for name in CLIPS:
                (root / name).mkdir()
                Image.new("RGB", (320, 240), "white").save(root / name / "02.png")
            Image.new("RGBA", (320, 240), (255, 0, 0, 0)).save(root / "happy" / "01.png")
            (root / "timing.json").write_text('{"happy": 80}', encoding="utf-8")
            clips = load_clips(root)
            self.assertEqual(clips["neutral"][0], 125)
            self.assertEqual(clips["happy"][0], 80)
            self.assertEqual([f.getpixel((0, 0)) for f in clips["happy"][1]], [(0, 0, 0), (255, 255, 255)])

    def test_partial_frame_folders(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for name in ("neutral", "speaking"):
                (root / name).mkdir()
            Image.new("RGB", (320, 240), "white").save(root / "neutral" / "01.png")
            Image.new("RGB", (320, 240), "green").save(root / "neutral" / "02.png")
            Image.new("RGB", (320, 240), "red").save(root / "speaking" / "01.png")
            (root / "timing.json").write_text('{"neutral": 240, "speaking": 90}', encoding="utf-8")

            clips = load_clips(root)
            self.assertEqual(len(clips["neutral"][1]), 2)
            self.assertEqual(clips["speaking"][1][0].getpixel((0, 0)), (255, 0, 0))
            self.assertEqual(clips["happy"], (240, clips["neutral"][1][:1]))
            data = pack(clips)
            for name, count, ms in [("neutral", 2, 240), ("happy", 1, 240), ("speaking", 1, 90)]:
                self.assertEqual(struct.unpack_from("<HH", data, 8 + CLIPS.index(name) * 4), (count, ms))

    def test_required_and_empty_frame_folders(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            with self.assertRaisesRegex(ValueError, "neutral requires 1-64 PNG files"):
                load_clips(root)
            (root / "neutral").mkdir()
            Image.new("RGB", (320, 240), "white").save(root / "neutral" / "01.png")
            (root / "timing.json").write_text('{"speaking": 90}', encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "speaking has a duration.*but no frame directory"):
                load_clips(root)
            (root / "speaking").mkdir()
            with self.assertRaisesRegex(ValueError, "speaking requires 1-64 PNG files"):
                load_clips(root)

    def test_reject_invalid_clips(self):
        frame = self.clips["happy"][1][0]
        for ms, frames in [(49, [frame]), (3001, [frame]), (130.0, [frame]), (125, []),
                           (125, [frame] * 65), (125, [frame.crop((0, 0, 319, 240))])]:
            with self.subTest(ms=ms, count=len(frames)), self.assertRaises(ValueError):
                pack(dict(self.clips, happy=(ms, frames)))
        with self.assertRaises(ValueError):
            pack({})

    def test_size_limit(self):
        rng = random.Random(1)
        noise = [Image.frombytes("L", (320, 240), rng.randbytes(320 * 240)).convert("RGB")
                 for _ in range(11)]
        with self.assertRaisesRegex(ValueError, r"768 KiB .* bytes, 13201 tiles, 1101 blocks"):
            pack(dict(self.clips, neutral=(125, noise)))


if __name__ == "__main__":
    unittest.main()
