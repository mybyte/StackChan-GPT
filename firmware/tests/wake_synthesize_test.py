#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline tests for synthetic wake-word datasets. No installed TTS engine required."""

import contextlib
import csv
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock
import wave

import numpy as np


with mock.patch.object(sys, "path", [str(Path(__file__).resolve().parents[1] / "wakeword"), *sys.path]):
    import synthesize as synth
    import neural_voices
    import record
    import train


class SyntheticDataTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name) / "data"

    def generate(self, root, *args):
        tone = 0.2 * np.sin(np.arange(30000) * 0.1)
        with mock.patch.object(synth.VoiceBank, "prefetch"), \
                mock.patch.object(synth.VoiceBank, "render", return_value=tone), \
                contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            synth.main(["Hey Bender", "--data", str(root), *args])

    def test_voice_split_format_and_reproducibility(self):
        self.generate(self.root, "--negative-phrase", "Hey Blender")
        self.assertEqual((self.root / "label.txt").read_text().strip(), "Hey Bender")
        with (self.root / "manifest.csv").open(encoding="utf-8", newline="") as file:
            rows = list(csv.DictReader(file))
        groups = {}
        for row in rows:
            groups.setdefault(row["file"].rsplit("/", 1)[0], []).append(row)
        contrast = groups.pop("contrast")
        focus_yes = groups.pop("focus/positive")
        focus_no = groups.pop("focus/negative")
        self.assertEqual((len(focus_yes), len(focus_no)), (800, 1500))
        self.assertEqual(sum(r["voice"].startswith("C") for r in focus_yes), 400)
        self.assertTrue({"Hey Zander", "Hey Blender", "Bender"}.issubset({r["text"] for r in focus_no}))
        self.assertEqual({name: len(clips) for name, clips in groups.items()},
                         {"positive": 600, "negative": 600, "evaluation/positive": 120, "evaluation/negative": 120})
        voices = {row["voice"] for row in groups["positive"]}
        held_out = {row["voice"] for row in groups["evaluation/positive"]}
        self.assertEqual((len(voices), len(held_out)), (300, 60))
        self.assertEqual(len(contrast), 300)
        self.assertTrue(voices.isdisjoint(held_out))
        self.assertTrue(all(r["voice"] in voices for r in focus_yes + focus_no))
        self.assertTrue(all(row["voice"] in held_out for row in groups["evaluation/negative"]))
        self.assertTrue(all(row["voice"] in voices for row in groups["negative"]))
        self.assertIn("Hey Blender", {row["text"] for row in groups["negative"]})
        self.assertTrue(all(row["voice"] in voices for row in contrast))
        self.assertIn("Hey Blender", {row["text"] for row in contrast})
        self.assertEqual(len({(r["text"], r["voice"], r["take"]) for r in rows}), len(rows))
        for column in ("gain", "noise_rms", "start_sample"):
            self.assertGreater(len({row[column] for row in rows}), 10)
        _, splits = train.load_data(self.root, np.random.default_rng(42))
        self.assertEqual(len(splits[0][0]), 360 + len(focus_yes))
        self.assertEqual(len(splits[1][0]), 120)
        self.assertEqual(len(splits[2][0]), 120)
        self.assertEqual(len(splits[0][1]), 360 + len(contrast) + len(focus_no))
        self.assertEqual(len(splits[1][1]), 120)
        self.assertEqual(len(splits[2][1]), 120)
        with wave.open(str(self.root / "preview.wav"), "rb") as wav:
            self.assertEqual(wav.getframerate(), 48000)
        self.assertEqual(record.count_clips(self.root / "positive", record.CLIP), 0)
        other = self.root.parent / "other"
        self.generate(other, "--positive", "15", "--negative", "15")
        clip = Path("positive/synth-0001.wav")
        self.assertEqual((self.root / clip).read_bytes(), (other / clip).read_bytes())

    def test_rejects_target_as_negative_and_existing_destinations(self):
        for label in ("Hey Bender", "Hey Wanze", "Hey Arschloch"):
            others = synth.negatives(label, "de", [])
            self.assertIn("Hey", others)
            self.assertIn(label.split()[1], others)
            self.assertNotIn(label, others)
        with self.assertRaises(SystemExit):
            self.generate(self.root, "--negative-phrase", "Hey, BENDER!")
        self.assertFalse(self.root.exists())
        self.root.mkdir()
        (self.root / "label.txt").write_text("Hey Wanze")
        with self.assertRaises(SystemExit):
            self.generate(self.root)
        self.assertEqual((self.root / "label.txt").read_text(), "Hey Wanze")

    def test_synthesis_error_leaves_no_incomplete_dataset(self):
        with mock.patch.object(synth.VoiceBank, "prefetch", side_effect=RuntimeError), \
                contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()), \
                self.assertRaises(SystemExit):
            synth.main(["Hey Bender", "--data", str(self.root)])
        self.assertEqual(list(self.root.parent.iterdir()), [])

    def test_trim_filter_and_retry_neural_audio(self):
        rng = np.random.default_rng(42)
        tone = 0.04 * np.sin(np.arange(28800) * 0.2)
        sample = np.pad(tone, 24000, constant_values=1e-6)
        bank = mock.Mock()
        bank.render.side_effect = [np.zeros(48), np.array([np.nan]), sample]
        pcm, speech, params = synth.make_clip(bank, "Hey Bender", "Mara", True, 821, 0, rng)
        self.assertEqual(params[0], 2)
        self.assertAlmostEqual(len(speech) / 48000, 0.76, places=3)
        self.assertEqual(len(pcm), 38400)
        self.assertGreater(np.max(np.abs(pcm)), 5000)
        train.speech_bounds(pcm.astype(np.float32))

    def test_preview_uses_cached_audio_without_loading_the_model(self):
        bank = synth.VoiceBank("de", self.root)
        tone = 0.1 * np.sin(np.arange(30000) * 0.15)
        for voice in synth.PREVIEW:
            synth.save_wav(bank.path(voice, "Hey Bender", 821, 0, 0), tone)
        path = self.root / "preview.wav"
        with mock.patch.object(synth.VoiceBank, "load", side_effect=AssertionError), \
                contextlib.redirect_stdout(io.StringIO()):
            synth.main(["Hey Bender", "--preview", str(path), "--cache", str(self.root)])
        self.assertTrue(path.exists())
        self.assertFalse((self.root / "positive").exists())

    def test_voice_schedule_even_when_counts_share_factors(self):
        choices = [str(i) for i in range(32)]
        voices = tuple(range(12))
        jobs = list(synth.schedule("example", choices, 384, voices, False))
        self.assertEqual(len(set(jobs)), len(jobs))

    def test_custom_focus_groups_keep_targets_out_of_distractors(self):
        for word, language in (("Marina", "de"), ("Hello little robot", "en"),
                               ("Hey Anna", "en-us"), ("Hey", "de"), ("! Marina", "de")):
            with self.subTest(word=word):
                groups = dict(synth.plan(word, language, ["Goodnight"], 600, 600))
                self.assertEqual(len(groups["focus/positive"]), 800)
                self.assertEqual(len(groups["focus/negative"]), 1500)
                for group, rows in groups.items():
                    if group.endswith("positive"):
                        self.assertTrue(all(text == word for text, _, _ in rows))
                    else:
                        self.assertTrue(all(synth.key(text) and synth.key(word) not in synth.key(text)
                                            for text, _, _ in rows))
                self.assertIn("Goodnight", {r[0] for r in groups["focus/negative"]})
                self.assertFalse(set(synth.RESERVED) & {r[1] for r in groups["focus/negative"]})

    def test_speaker_bank_is_balanced_and_disjoint(self):
        bank = neural_voices.load_speakers()
        self.assertEqual(set(bank), set(synth.VOICES + synth.RESERVED))
        self.assertEqual(len({ref.tobytes() for ref in bank.values()}), 360)
        for category in "MFC":
            self.assertEqual(sum(v.startswith(category) for v in synth.VOICES), 100)
            self.assertEqual(sum(v.startswith(category) for v in synth.RESERVED), 20)
            self.assertEqual(sum(v.startswith(category) for v in synth.PREVIEW), 4)


if __name__ == "__main__":
    unittest.main()
