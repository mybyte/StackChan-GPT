#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline tests for the trainer using synthetic, non-identical recordings."""

import contextlib
import importlib.util
import io
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock
import wave
import zlib

import numpy as np


_path = Path(__file__).resolve().parents[1] / "wakeword" / "train.py"
_spec = importlib.util.spec_from_file_location("wake_train", _path)
train = importlib.util.module_from_spec(_spec)
with mock.patch.object(sys, "path", [str(_path.parent), *sys.path]):
    _spec.loader.exec_module(train)
_listen_spec = importlib.util.spec_from_file_location("wake_listen", _path.with_name("listen.py"))
listen = importlib.util.module_from_spec(_listen_spec)
with mock.patch.dict(sys.modules, {"train": train}):
    _listen_spec.loader.exec_module(listen)


def fixture(positive, index):
    """Four voiced syllables with a shared first syllable, varying gain, onset and noise."""
    rng = np.random.default_rng(index + 1000 * positive)
    pcm = rng.normal(0, 15, 38400)
    start = rng.integers(5500, 8500)
    tones = (270, 580, 830, 420) if positive else (270, 930, 390, 720)
    for hz in tones:
        n = rng.integers(3000, 3300)
        t = np.arange(n) / 16000
        phase = 2 * np.pi * hz * rng.uniform(.98, 1.02) * (t + .2 * t**2)
        sound = np.sin(phase) + .6 * np.sin(2 * phase) + .3 * np.sin(5 * phase)
        pcm[start:start + n] += rng.uniform(2200, 4300) * np.hanning(n) * sound
        start += n + 320
    return pcm.astype("<i2")


def write_wav(path, pcm, rate=16000):
    with wave.open(str(path), "wb") as wav:
        wav.setparams((1, 2, rate, 0, "NONE", ""))
        wav.writeframes(pcm.astype("<i2").tobytes())


def make_data(root):
    root.mkdir(exist_ok=True, parents=True)
    (root / "label.txt").write_text("Hey Bender\n", encoding="utf-8")
    for group in ("positive", "negative"):
        folder = root / group
        folder.mkdir(exist_ok=True)
        for i in range(15):
            write_wav(folder / f"{i:03d}.wav", fixture(group == "positive", i))


class TrainingTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        make_data(self.root)
        self.model = self.root / "wake.bin"
        self.model.write_bytes(b"previous model")

    def run_cli(self, *args):
        with mock.patch.object(sys, "argv", ["train.py", "--data", str(self.root), *args]), \
                contextlib.redirect_stdout(io.StringIO()) as output, contextlib.redirect_stderr(io.StringIO()):
            train.main()
        return output.getvalue()

    def personal_folder(self):
        folder = self.root / "personal"
        folder.mkdir()
        (folder / "label.txt").write_text("  Hey    Bender\n", encoding="utf-8")
        return folder

    def test_two_stage_limits_are_per_split_and_strict_mode_stays_strict(self):
        self.assertEqual(train.problems(96, 120, 1, 120, True), (False, False))
        self.assertEqual(train.problems(95, 120, 1, 120, True), (True, False))
        self.assertEqual(train.problems(105, 120, 2, 120, True), (False, True))
        self.assertEqual(train.problems(10, 10, 1, 10, True), (False, True))
        self.assertEqual(train.problems(105, 120, 1, 120, False), (False, True))
        self.assertEqual(train.problems(90, 120, 0, 120, False), (False, False))

    def test_two_stage_validation_applies_offset_once_and_does_not_change_file_cutoff(self):
        network = train.Temporal(np.zeros(train.CAPACITY, dtype="<f4"))
        with mock.patch.object(train, "fit_temporal", return_value=network), \
                mock.patch.object(train, "measure", return_value=(np.full(3, 4.1), np.zeros(3))) as measure:
            self.run_cli("--detector", "cnn", "--threshold", "5", "--transcription-check")
            self.assertEqual(train.HEADER.unpack_from(self.model.read_bytes())[2], 5)
            self.assertTrue(measure.call_args_list[1].kwargs["normalize"])
            self.assertEqual(train.clean_cutoff(network, 5), 4)
            with self.assertRaises(SystemExit):
                self.run_cli("--detector", "cnn", "--threshold", "5")

    def test_quiet_training_views_keep_original_and_skip_very_low_noise(self):
        pcm = np.array([0, 500, -1000], dtype=np.float32)
        louder = train.level_for_training(pcm)
        np.testing.assert_array_equal(louder, [0, 6000, -12000])
        np.testing.assert_array_equal(pcm, [0, 500, -1000])
        self.assertIs(train.level_for_training(louder), louder)
        noise = pcm / 10
        self.assertIs(train.level_for_training(noise), noise)

    def test_speech_level_requires_sustained_activity_and_releases_between_phrases(self):
        rms = np.array([20.] * 30 + [1000] + [20] * 30 + [200] * 8 + [20] * 50)
        gain = train.speech_gain(rms**2)
        self.assertEqual(len(gain), len(rms) - 11)
        self.assertTrue(np.all(gain[:50] == 1))
        self.assertTrue(np.all(gain[61:69] == 256))
        self.assertEqual(gain[-1], 1)

    @unittest.skipUnless(importlib.util.find_spec("torch"), "Requires PyTorch")
    def test_final_batch_norm_uses_unmasked_input(self):
        import torch
        layers = torch.nn.Sequential(torch.nn.Dropout(1.0), torch.nn.BatchNorm1d(2))
        train.refresh_batch_norm(layers, lambda: torch.full((4, 2), 3.0), steps=2)
        np.testing.assert_array_equal(layers[1].running_mean.numpy(), [3, 3])
        self.assertFalse(any(m.training for m in layers.modules()))

    def test_cnn_mix_keeps_class_order_and_limits_personal_weight(self):
        base = (["yes"], ["no"])
        for yes, no in ((0, 0), (1, 0), (0, 1), (2, 1000)):
            with self.subTest(yes=yes, no=no):
                personal = (["my yes"] * yes, ["my no"] * no)
                pools = train.cnn_pools(base, personal)
                batch = [(group[0], target) for group, target, n in pools for _ in range(n)]
                self.assertEqual([target for _, target in batch], [True] * 32 + [False] * 32)
                self.assertEqual(batch.count(("my yes", True)), min(8, (yes + 3) // 4))
                self.assertEqual(batch.count(("my no", False)), min(8, (no + 3) // 4))

    def test_cnn_personal_samples_do_not_change_any_base_split(self):
        folder = self.personal_folder()
        (self.root / "manifest.csv").touch()
        for positive, kind in ((True, "positive"), (False, "negative")):
            (folder / kind).mkdir()
            write_wav(folder / kind / "take.wav", fixture(positive, 25))
        _, expected = train.load_data(self.root, np.random.default_rng(42))
        network = train.Temporal(np.zeros(train.CAPACITY, dtype="<f4"))
        with mock.patch.object(train, "fit_temporal", return_value=network) as fit, \
                mock.patch.object(train, "measure", return_value=(np.ones(3) * 9, np.zeros(3))) as measure:
            output = self.run_cli("--samples", str(folder))
        self.assertIn("Mixing 1 positive and 1 negative personal clips.\n", output)
        pos, neg, extra = fit.call_args.args
        np.testing.assert_array_equal((pos, neg), expected[0])
        np.testing.assert_array_equal(extra, [[fixture(True, 25)], [fixture(False, 25)]])
        self.assertEqual(measure.call_count, 2)
        for call, split in zip(measure.call_args_list, expected[1:]):
            np.testing.assert_array_equal(call.args[0], split)

    def test_only_negative_samples_can_be_added_to_rbf_without_rewriting_data(self):
        folder = self.personal_folder()
        (folder / "negative").mkdir()
        write_wav(folder / "negative" / "new.wav", fixture(False, 22))

        def originals():
            return {p: p.read_bytes() for pattern in ("*.wav", "label.txt") for p in self.root.rglob(pattern)}

        before = originals()
        with mock.patch.object(train, "fit", wraps=train.fit) as fit:
            output = self.run_cli("--samples", str(folder))
        self.assertIn("Mixing 0 positive and 1 negative personal clips.\n", output)
        self.assertEqual([len(group) for group in fit.call_args.args[:2]], [9, 10])
        self.assertTrue(self.model.read_bytes().startswith(train.MAGIC))
        self.assertEqual(originals(), before)

    def test_duplicate_samples_rejected_before_training(self):
        folder = self.personal_folder()
        (folder / "positive").mkdir()
        (folder / "negative").mkdir()
        write_wav(folder / "positive" / "new.wav", fixture(True, 24))
        for subdir, index in (("evaluation/negative", 25), ("focus/negative", 26)):
            (self.root / subdir).mkdir(parents=True)
            write_wav(self.root / subdir / "extra.wav", fixture(False, index))
        for target, index in ((True, 24), (False, 1), (False, 25), (False, 26)):
            write_wav(folder / "negative" / "copy.wav", fixture(target, index))
            with self.subTest(index=index), mock.patch.object(train, "fit") as fit:
                with self.assertRaisesRegex(ValueError, "Duplicate recording"):
                    train.train(self.root, samples=folder)
                fit.assert_not_called()
        self.assertEqual(self.model.read_bytes(), b"previous model")

    def test_invalid_personal_collection_preserves_previous_model(self):
        folder = self.personal_folder()
        (folder / "positive").mkdir()
        clip = folder / "positive" / "new.wav"
        args = ("--samples", str(folder))
        with self.assertRaises(SystemExit):
            self.run_cli(*args)
        for pcm, rate in ((fixture(True, 21), 8000), (fixture(True, 21)[:-1], 16000),
                          (np.zeros(38400), 16000)):
            write_wav(clip, pcm, rate)
            with self.subTest(rate=rate, length=len(pcm)), self.assertRaises(SystemExit):
                self.run_cli(*args)
        write_wav(clip, fixture(True, 21))
        (folder / "label.txt").write_text("Hey Nova\n", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "different wake phrase"):
            train.train(self.root, samples=folder)
        self.assertEqual(self.model.read_bytes(), b"previous model")

    def test_export_and_unseen_recordings(self):
        self.run_cli()
        blob = self.model.read_bytes()
        magic, label, threshold = struct.unpack_from("<8s64sf", blob)
        self.assertEqual((magic, label.rstrip(b"\0")), (b"SCWAKE01", b"Hey Bender"))
        self.assertEqual(len(blob), 76 + 4 * 48 * (384 + 1) + 4)
        self.assertEqual(zlib.crc32(blob[:-4]), struct.unpack("<I", blob[-4:])[0])
        values = np.frombuffer(blob[76:-4], dtype="<f4")
        network = (values[:-48].reshape(48, 384), values[-48:])
        split = [[fixture(is_target, i) for i in range(15, 20)] for is_target in (True, False)]
        yes, no = train.measure(split, network)
        self.assertGreaterEqual(yes.min(), threshold)
        self.assertLess(no.max(), threshold)
        name, cutoff, loaded = listen.load_model(self.model)
        self.assertEqual((name, cutoff), ("Hey Bender", threshold))
        # A phrase across two microphone reads must match continuous replay.
        pcm = np.concatenate((fixture(False, 16), fixture(True, 17)))
        block = 16 * train.FRAME
        history = train.FRAMES * train.FRAME
        start = history + train.HOP * train.FRAME
        peaks = [train.peak(pcm[:start], loaded)]
        for offset in range(start, len(pcm), block):
            part = pcm[offset - history:offset + block]
            if len(part) >= start:
                peaks.append(train.peak(part, loaded, startup=False))
        self.assertAlmostEqual(max(peaks), train.peak(pcm, loaded), places=5)

    def test_preview_rejects_bad_checksum(self):
        blob = bytearray(train.HEADER.size + train.UNITS * (train.STEPS * train.BANDS + 1) * 4 + 4)
        self.model.write_bytes(blob)
        with self.assertRaisesRegex(ValueError, "corrupt"):
            listen.load_model(self.model)

    def test_reserved_voices_are_checked_after_training(self):
        folder = self.root / "evaluation"
        for kind in ("positive", "negative"):
            (folder / kind).mkdir(parents=True)
            write_wav(folder / kind / "test.wav", fixture(kind == "positive", 19))
        self.run_cli()
        original = self.model.read_bytes()
        write_wav(folder / "negative" / "test.wav", fixture(True, 20))
        with self.assertRaises(SystemExit):
            self.run_cli()
        self.assertEqual(self.model.read_bytes(), original)

    def test_conflicting_calibration_labels_keep_previous_model(self):
        # Simulate different recordings of the same words marked both yes and no.
        load = train.load_data

        def conflicting(root, rng):
            label, splits = load(root, rng)
            yes, no = splits[1]
            no[:] = [clip * .99 for clip in yes]
            return label, splits

        with mock.patch.object(train, "load_data", conflicting), self.assertRaises(SystemExit) as failure:
            self.run_cli()
        self.assertEqual(failure.exception.code, 2)
        self.assertEqual(self.model.read_bytes(), b"previous model")

    def test_failed_replace_leaves_no_temporary_model(self):
        before = set(self.root.iterdir())
        with mock.patch.object(train, "train", return_value=b"new"), \
                mock.patch.object(train.os, "replace", side_effect=PermissionError), self.assertRaises(SystemExit):
            self.run_cli()
        self.assertEqual(set(self.root.iterdir()), before)
        self.assertEqual(self.model.read_bytes(), b"previous model")

    def test_rejects_duplicate_across_classes(self):
        write_wav(self.root / "negative" / "001.wav", fixture(True, 0))
        with self.assertRaisesRegex(ValueError, "Duplicate recording"):
            train.load_data(self.root, np.random.default_rng(42))

    def test_rejects_invalid_recordings(self):
        path = self.root / "positive" / "000.wav"
        for pcm, rate in ((np.zeros(38400), 16000), (fixture(True, 0), 8000), (np.zeros(400), 16000)):
            with self.subTest(rate=rate, length=len(pcm)):
                write_wav(path, pcm, rate)
                with self.assertRaisesRegex(ValueError, "positive/000.wav"):
                    train.load_data(self.root, np.random.default_rng(42))

    def test_minimum_distinct_recordings(self):
        (self.root / "positive" / "000.wav").unlink()
        with self.assertRaisesRegex(ValueError, "At least 15"):
            train.load_data(self.root, np.random.default_rng(42))


if __name__ == "__main__":
    unittest.main()
