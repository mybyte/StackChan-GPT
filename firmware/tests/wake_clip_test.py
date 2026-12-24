#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check the recorder's PCM conversion with in-memory sample buffers."""

from pathlib import Path
import struct
import sys
import unittest
from unittest import mock


_wakeword = Path(__file__).resolve().parents[1] / "wakeword"
with mock.patch.object(sys, "path", [str(_wakeword), *sys.path]):
    import clip


def samples(count, level=0):
    return struct.pack("<h", level) * count


class PrepareClipTest(unittest.TestCase):
    def test_tightly_trimmed_phrase_keeps_every_sample(self):
        for duration in (4800, 12001, 22400):
            with self.subTest(duration=duration):
                speech = samples(duration, -1200)
                result = clip.prepare_clip(speech, "positive")
                self.assertEqual(len(result), 38400 * 2)
                start = result.index(speech) // 2
                self.assertLessEqual(abs(start - (38400 - duration) / 2), 256)
                self.assertEqual(result[:start * 2], samples(start))
                self.assertTrue(result.endswith(samples(1024)))

    def test_long_pauses_and_missing_context_use_the_original_room_tone(self):
        room = samples(256, 110)
        phrase = samples(48 * 256, 1200)
        for before, after in ((450, 60), (3, 92), (92, 0), (0, 92)):
            with self.subTest(before=before, after=after):
                result = clip.prepare_clip(room * before + phrase + room * after, "positive")
                self.assertEqual(result, room * 51 + phrase + room * 51)

    def test_rejects_silence_clicks_and_multiple_phrases(self):
        pause = samples(12800)
        speech = samples(9600, 1500)
        for pcm in (samples(38400), samples(12000, 25), pause + samples(8, 4000) + pause,
                    samples(2000, 1200), pause + samples(24000, 1500) + pause,
                    pause + speech + pause + speech + pause):
            with self.subTest(length=len(pcm)), self.assertRaises(ValueError):
                clip.prepare_clip(pcm, "positive")

    def test_negative_accepts_room_noise_and_crops_around_a_late_sound(self):
        self.assertEqual(clip.prepare_clip(samples(38400), "negative"), samples(38400))
        room = samples(38400, 30)
        self.assertEqual(clip.prepare_clip(room, "negative"), room)
        sound = samples(4800, -1800)
        result = clip.prepare_clip(room * 4 + sound + samples(38400), "negative")
        self.assertEqual(len(result), 38400 * 2)
        self.assertIn(sound, result)
        short = clip.prepare_clip(sound, "negative")
        self.assertEqual(len(short), 38400 * 2)
        self.assertIn(sound, short)

    def test_rejects_malformed_oversized_and_clipped_inputs(self):
        with self.assertRaises(ValueError):
            clip.prepare_clip(samples(16000), "unknown")
        for kind in ("positive", "negative"):
            for pcm in (b"", b"\0", samples(100), bytes(clip.MAX_BYTES + 2)):
                with self.subTest(kind=kind, length=len(pcm)), self.assertRaises(ValueError):
                    clip.prepare_clip(pcm, kind)
            for level in (-32768, 32767):
                with self.subTest(kind=kind, level=level), self.assertRaisesRegex(ValueError, "clipped"):
                    clip.prepare_clip(samples(38400, level), kind)


if __name__ == "__main__":
    unittest.main()
