#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the one-command workflow without downloads or GPU access."""

import contextlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock


with mock.patch.object(sys, "path", [str(Path(__file__).resolve().parents[1] / "wakeword"), *sys.path]):
    import build


class BuildTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        for key, value in (("ROOT", self.root), ("PRIVATE", self.root / ".private")):
            patch = mock.patch.object(build, key, value)
            patch.start()
            self.addCleanup(patch.stop)

    def invoke(self, *args):
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            build.main(list(args))

    @mock.patch.object(build, "interpreter", return_value=Path(sys.executable))
    @mock.patch.object(build.subprocess, "run")
    def test_phrase_and_options_reach_both_steps(self, run, interpreter):
        output = self.root / "out" / "wakewords" / "Hey-Nova.bin"
        self.invoke(" Hey   Nova ", "--language", "en", "--negative-phrase", "Hey Nora",
                    "--negative-phrase", "Hey Noah", "--batch-size", "4", "--seed", "33")
        synth, train = run.call_args_list
        for command in (synth, train):
            self.assertEqual(command.kwargs, {"cwd": self.root, "check": True})
        first, second = synth.args[0], train.args[0]
        self.assertEqual(first[-2:], ["--", "Hey Nova"])
        self.assertEqual(first[first.index("--language") + 1], "en")
        self.assertEqual(first[first.index("--batch-size") + 1], "4")
        self.assertEqual(first[first.index("--seed") + 1], "33")
        self.assertIn("--negative-phrase=Hey Nora", first)
        self.assertIn("--negative-phrase=Hey Noah", first)
        data = first[first.index("--data") + 1]
        self.assertEqual(second[second.index("--data") + 1], data)
        self.assertEqual(second[second.index("--detector") + 1], "cnn")
        self.assertEqual(second[second.index("--output") + 1], output)
        self.assertNotIn("--samples", second)
        self.assertNotIn("--transcription-check", second)
        self.assertNotIn("--cache", first)
        self.assertFalse(data.parent.exists())

    @mock.patch.object(build, "interpreter", return_value=Path(sys.executable))
    @mock.patch.object(build.subprocess, "run")
    def test_samples_and_cache_go_only_to_their_own_steps(self, run, interpreter):
        samples = self.root / "my samples"
        (samples / "positive").mkdir(parents=True)
        (samples / "label.txt").write_text("  Hey   Nova\n", encoding="utf-8")
        (samples / "positive" / "001.wav").touch()
        cache = self.root / "new cache"
        with contextlib.chdir(self.root):
            self.invoke("Hey Nova", "--samples", samples.name, "--cache", cache.name, "--transcription-check")
        synth, train = (call.args[0] for call in run.call_args_list)
        self.assertEqual(synth[synth.index("--cache") + 1], cache)
        self.assertNotIn("--samples", synth)
        self.assertNotIn("--transcription-check", synth)
        self.assertEqual(train[train.index("--samples") + 1], samples)
        self.assertIn("--transcription-check", train)
        self.assertNotIn("--cache", train)

    @mock.patch.object(build, "interpreter")
    def test_samples_and_cache_checked_before_setup(self, interpreter):
        marker = self.root / "label.txt"
        clip = self.root / "positive" / "001.wav"
        clip.parent.mkdir()
        clip.touch()
        for label in (None, "Other", "Nova"):
            if label:
                marker.write_text(label, encoding="utf-8")
            if label == "Nova":
                clip.unlink()
            with self.subTest(label=label), self.assertRaises(SystemExit):
                self.invoke("Nova", "--samples", str(self.root))
        with self.assertRaises(SystemExit):
            self.invoke("Nova", "--cache", str(marker))
        interpreter.assert_not_called()

    @mock.patch.object(build, "interpreter", return_value=Path(sys.executable))
    @mock.patch.object(build.subprocess, "run")
    def test_interactive_word_and_custom_paths(self, run, interpreter):
        data = self.root / "custom clips"
        output = self.root / "model.bin"
        with mock.patch("builtins.input", return_value="Marina"):
            self.invoke("--data", str(data), "-o", str(output), "--model-dir", str(self.root))
        first, second = (call.args[0] for call in run.call_args_list)
        self.assertEqual(first[-1], "Marina")
        self.assertEqual(first[first.index("--model-dir") + 1], self.root)
        self.assertIn(data, first)
        self.assertIn(data, second)
        self.assertIn(output, second)

    @mock.patch.object(build, "interpreter")
    def test_bad_arguments_are_rejected_before_setup(self, interpreter):
        output = self.root / "existing.bin"
        output.write_bytes(b"old model")
        for args in (("",), ("!!!",), ("a" * 64,), ("Nova", "-o", "result.wav"),
                     ("Nova", "--negative-phrase", "hey NOVA!"), ("Nova", "--data", str(self.root)),
                     ("Nova", "-o", str(output)), ("Nova", "--seed", "-1")):
            with self.subTest(args=args), self.assertRaises(SystemExit):
                self.invoke(*args)
        interpreter.assert_not_called()
        self.assertEqual(output.read_bytes(), b"old model")

    def test_label_cannot_select_another_directory_or_windows_device(self):
        self.assertEqual(build.default_output("../../My: Voice?"), self.root / "out/wakewords/My-Voice.bin")
        self.assertEqual(build.default_output("Con").name, "Wake-Con.bin")

    @mock.patch.object(build, "interpreter", return_value=Path(sys.executable))
    @mock.patch.object(build.subprocess, "run")
    def test_synthesis_error_stops_before_training(self, run, interpreter):
        output = self.root / "previous.bin"
        output.write_bytes(b"previous")
        run.side_effect = subprocess.CalledProcessError(1, ["synthesize.py"])
        with self.assertRaises(SystemExit):
            self.invoke("Nova", "--force", "--output", str(output))
        run.assert_called_once()
        self.assertEqual(output.read_bytes(), b"previous")

    @mock.patch.object(build.shutil, "which", return_value="uv")
    @mock.patch.object(build.subprocess, "run")
    def test_setup_only_when_needed(self, run, which):
        python = self.root / "python"
        with mock.patch.object(build, "PYTHON", python):
            run.side_effect = [subprocess.CompletedProcess([], code) for code in (1, 0, 0, 0, 0, 0)]
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(build.interpreter(), python)
            self.assertEqual(run.call_args_list[1].args[0][1], "venv")
            self.assertEqual(run.call_args_list[2].args[0][4], python)
            python.touch()
            run.reset_mock()
            run.side_effect = [subprocess.CompletedProcess([], 0)]
            self.assertEqual(build.interpreter(), python)
            run.assert_called_once()


if __name__ == "__main__":
    unittest.main()
