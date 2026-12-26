import argparse
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from common import CommandError
import host_tests
import test_runner


def run(*options):
    parser = argparse.ArgumentParser()
    test_runner.register_commands(parser.add_subparsers())
    args = parser.parse_args(["test", *options])
    return args.handler(args)


class SuiteTests(unittest.TestCase):
    @patch.object(test_runner.importlib.util, "find_spec", return_value=None)
    @patch.object(test_runner.shutil, "which", return_value="uv")
    @patch.object(test_runner, "invoke")
    def test_python_uses_only_cached_dependencies_and_can_omit_torch(self, invoke, _which, _spec):
        invoke.return_value = subprocess.CompletedProcess([], 0)
        command = test_runner.firmware_python()
        self.assertIn("--offline", command)
        self.assertIn("--no-python-downloads", command)
        self.assertIn("torch==2.8.0", command)
        invoke.return_value = subprocess.CompletedProcess([], 1)
        fallback = test_runner.firmware_python()
        self.assertIn("--offline", fallback)
        self.assertNotIn("torch==2.8.0", fallback)

    @patch.object(test_runner, "invoke")
    def test_tap_reports_all_counts_without_test_output(self, invoke):
        invoke.return_value = subprocess.CompletedProcess([], 1, stdout=(
            b"private fixture payload\n# pass 5\r\n# fail 1\r\n"
            b"# skipped 2\r\n# cancelled 1\r\n# todo 1\r\n"))
        result = run("--suite", "portal")
        self.assertFalse(result["passed"])
        self.assertEqual(result["totals"], {"passed": 5, "failed": 2, "skipped": 3})
        self.assertNotIn("private fixture", str(result))

    @patch.object(test_runner, "invoke")
    def test_skipped_test_fails_only_in_strict_mode(self, invoke):
        invoke.return_value = subprocess.CompletedProcess([], 0, stdout=(
            b"... skipped 'Requires PyTorch'\nRan 10 tests in 0.225s\nOK (skipped=1)\n"))
        result = run("--suite", "cli")
        self.assertTrue(result["passed"])
        self.assertFalse(result["complete"])
        self.assertEqual(result["suites"]["cli"]["skip_reasons"], ["Requires PyTorch"])
        self.assertEqual(result["totals"], {"passed": 9, "failed": 0, "skipped": 1})
        self.assertFalse(run("--suite", "cli", "--strict")["passed"])

    @patch.object(test_runner, "invoke")
    def test_missing_tool_does_not_prevent_later_suites(self, invoke):
        invoke.side_effect = [OSError("private failure"), subprocess.CompletedProcess(
            [], 0, stdout=b"Ran 3 tests in 1.5s\nOK\n")]
        result = run("--suite", "simulator", "--suite", "cli", "--suite", "cli")
        self.assertEqual(invoke.call_count, 2)
        self.assertFalse(result["passed"])
        self.assertEqual(result["totals"]["passed"], 3)
        self.assertNotIn("private failure", str(result))

    @patch.object(test_runner, "invoke")
    def test_no_tests_never_means_success(self, invoke):
        invoke.return_value = subprocess.CompletedProcess([], 0, stdout=b"# pass 0\n# fail 0\n")
        self.assertFalse(run("--suite", "portal")["passed"])
        self.assertFalse(run("--suite", "cli")["passed"])

    def test_sanitizers_require_host(self):
        with self.assertRaises(CommandError):
            run("--suite", "cli", "--sanitizers")

    def test_ctest_accounts_for_optional_and_failed_cases(self):
        def fake_cmake(command, **kwargs):
            if command[0] == "ctest":
                (Path(kwargs["cwd"]) / "tests.xml").write_text(
                    '<testsuite><testcase name="first_test"/>'
                    '<testcase name="second_test"><failure>private detail</failure></testcase>'
                    '</testsuite>')
                return subprocess.CompletedProcess(command, 8)
            return subprocess.CompletedProcess(command, 0)

        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            (path / "cJSON.c").touch()
            (path / "tests").mkdir()
            for test in ("first", "second", "backup_key", "speech_bubble"):
                (path / "tests" / (test + "_test.cpp")).touch()
            with patch.object(host_tests.subprocess, "run", side_effect=fake_cmake):
                result = host_tests.host_tests(path, path, None, None, True)
        self.assertEqual(result["passed"], 1)
        self.assertEqual(result["failed_tests"], ["second_test"])
        self.assertEqual(result["skipped"], 2)
        self.assertNotIn("private detail", str(result))
