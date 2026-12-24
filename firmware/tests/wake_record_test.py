#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Recorder tests with synthetic PCM only. No microphone or third-party modules needed."""

import contextlib
import importlib.util
import io
from pathlib import Path
import struct
import tempfile
import unittest
from unittest import mock
import wave


_path = Path(__file__).resolve().parents[1] / "wakeword" / "record.py"
_spec = importlib.util.spec_from_file_location("wake_record", _path)
record = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(record)


def signal(level):
    tone = struct.pack("<hh", level, -level) * 6400
    pad = bytes(12800 * 2)
    return pad + tone + pad


class RecorderTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name) / "data"
        capture = mock.patch.object(record, "capture", return_value=signal(1200))
        self.capture = capture.start()
        self.addCleanup(capture.stop)

    def run_cli(self, *args, phrase="Hey Bender", answers=()):
        with mock.patch("builtins.input", side_effect=answers), \
                contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            return record.main([phrase, "--data", str(self.root), *args])

    def test_default_targets_and_resume(self):
        self.assertEqual(self.run_cli(answers=[""] * 88), 0)
        self.assertEqual((self.root / "label.txt").read_text(encoding="utf-8"), "Hey Bender\n")
        for group, total in (("positive", 20), ("negative", 24)):
            self.assertEqual(len(list((self.root / group).glob("*.wav"))), total)
            with wave.open(str(self.root / group / "001.wav")) as wav:
                self.assertEqual(wav.getparams()[:4], (1, 2, 16000, 38400))
                self.assertEqual(wav.readframes(38400), signal(1200))
        self.capture.reset_mock()
        self.assertEqual(self.run_cli(phrase=" Hey  Bender "), 0)
        self.capture.assert_not_called()

    def test_rejects_mixed_labels_and_unlabelled_audio(self):
        self.assertEqual(self.run_cli(answers=["", "", "q"]), 0)
        self.capture.reset_mock()
        self.assertEqual(self.run_cli(phrase="Hey Wanze"), 1)
        (self.root / "label.txt").unlink()
        self.assertEqual(self.run_cli(), 1)
        self.capture.assert_not_called()

    def test_bad_wav_is_not_overwritten_or_counted(self):
        self.assertEqual(self.run_cli(answers=["q"]), 0)
        path = self.root / "positive" / "001.wav"
        path.write_bytes(b"")
        self.assertEqual(self.run_cli(), 1)
        self.assertEqual(path.read_bytes(), b"")
        self.capture.assert_not_called()

    def test_retries_quiet_clipped_and_discarded_clips(self):
        self.capture.side_effect = [signal(30), signal(32767), signal(360), signal(720)]
        answers = ["", "", "", "r", "", "", "s", "q"]
        self.assertEqual(self.run_cli("--device", "3", answers=answers), 0)
        self.assertEqual(self.capture.call_args_list, [mock.call(record.CLIP, 3)] * 4)
        with wave.open(str(self.root / "positive" / "001.wav")) as wav:
            self.assertEqual(wav.readframes(record.CLIP), signal(720))
        self.assertFalse((self.root / "positive" / "002.wav").exists())

    def test_background_separate_from_short_negatives_and_never_overwritten(self):
        args = ("--positive", "0", "--background", "1")
        self.capture.side_effect = lambda frames, device: bytes(2 * frames)
        self.assertEqual(self.run_cli(*args, "--negative", "0", answers=["", ""]), 0)
        self.assertEqual(self.run_cli(*args, "--negative", "1", answers=["", ""]), 0)
        self.assertEqual(self.run_cli(*args, "--negative", "1"), 0)
        for file, seconds in (("001.wav", 30), ("002.wav", 2.4)):
            with wave.open(str(self.root / "negative" / file)) as wav:
                self.assertEqual(wav.getnframes(), int(16000 * seconds))

    def test_negative_examples_exclude_the_target(self):
        for label in ("Hey Bender", "Hey Wanze", "Hey StackChan", "Hey Arschloch"):
            phrases = record.negative_prompts(label)
            self.assertTrue(all(label.casefold() not in prompt.casefold() for prompt in phrases))
            self.assertIn('Say "Hey".', phrases)
            self.assertIn(f'Say "{label.split()[1]}".', phrases)


if __name__ == "__main__":
    unittest.main()
