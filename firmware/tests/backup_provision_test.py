#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline tests for backup_key.py. No device or local key is required."""
import contextlib
import hashlib
import importlib.util
import io
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock


_source = Path(__file__).resolve().parents[1] / "backup_key.py"
_spec = importlib.util.spec_from_file_location("backup_key", _source)
provision = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(provision)


class ProvisionTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.key = self.root / ".private" / "backup_key.bin"
        self.build = self.root / "build"
        self.args = self.build / "flash_args"
        self.table = self.build / "partition_table" / "partition-table.bin"
        self.table.parent.mkdir(parents=True)
        self.args.write_bytes(b"0x8000 partition_table/partition-table.bin\n0x20000 app.bin\n")
        (self.build / "app.bin").write_bytes(b"fixture")
        self.entry = struct.pack("<HBBII16sI", 0x50AA, 1, 0x40, 0xF00000, 4096, b"backup_key", 0)
        self.table.write_bytes(self.entry + b"\xff" * 32)

        self.fixture = b"fixture-" * 4
        self.record = b"SCSDKEY1" + self.fixture
        self.record += hashlib.sha256(self.record).digest()
        for patcher in (
            mock.patch.multiple(provision, ROOT=self.root, KEY_FILE=self.key),
            mock.patch.object(provision.importlib.util, "find_spec", return_value=True),
            mock.patch.object(provision.secrets, "token_bytes", return_value=self.fixture),
        ):
            patcher.start()
            self.addCleanup(patcher.stop)
        runner = mock.patch.object(provision.subprocess, "run")
        self.run_mock = runner.start()
        self.addCleanup(runner.stop)
        self.run_mock.return_value.returncode = 0

    def invoke(self, *args):
        output = io.StringIO()
        with mock.patch.object(sys, "argv", ["backup_key.py", *args]), \
                contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
            status = provision.main()
        self.assertTrue(self.fixture.decode() not in output.getvalue())
        self.assertTrue(self.fixture.hex() not in output.getvalue())
        return status

    def test_generate_never_overwrites(self):
        self.assertEqual(self.invoke("generate"), 0)
        provision.secrets.token_bytes.assert_called_once_with(32)
        self.assertTrue(self.key.read_bytes() == self.record)
        self.key.write_bytes(b"existing")
        self.assertNotEqual(self.invoke("generate"), 0)
        self.assertTrue(self.key.read_bytes() == b"existing")
        self.run_mock.assert_not_called()

    def test_missing_or_damaged_key(self):
        self.assertNotEqual(self.invoke("flash", "-p", "TEST"), 0)
        self.assertFalse(self.key.exists())
        self.key.parent.mkdir(exist_ok=True)
        bad_magic = b"X" + self.record[1:40]
        for malformed in (b"", self.record[:-1], self.record + b"x",
                          bad_magic + hashlib.sha256(bad_magic).digest(),
                          self.record[:8] + b"X" + self.record[9:]):
            self.key.write_bytes(malformed)
            self.assertNotEqual(self.invoke("flash", "-p", "TEST"), 0)
            self.assertTrue(self.key.read_bytes() == malformed)
        self.run_mock.assert_not_called()

    def test_invalid_build(self):
        self.assertEqual(self.invoke("generate"), 0)
        self.table.unlink()
        self.assertNotEqual(self.invoke("flash", "-p", "TEST"), 0)
        for malformed in (b"", self.entry[:-1], b"x" + self.entry,
                          self.entry.replace(b"backup_key", b"backup_old"),
                          self.entry[:4] + struct.pack("<I", 0xF01000) + self.entry[8:]):
            self.table.write_bytes(malformed)
            self.assertNotEqual(self.invoke("flash", "-p", "TEST"), 0)
        self.table.write_bytes(self.entry)
        self.args.unlink()
        self.assertNotEqual(self.invoke("flash", "-p", "TEST"), 0)
        self.run_mock.assert_not_called()

    def test_flash_references_file_and_preserves_build(self):
        self.assertEqual(self.invoke("generate"), 0)

        def snapshot():
            return {p: p.read_bytes() for p in self.build.rglob("*") if p.is_file()}

        original = snapshot()
        self.assertEqual(self.invoke("flash", "-p", "TEST"), 0)
        self.assertEqual(self.run_mock.call_count, 2)
        self.assertIn("verify-flash", self.run_mock.call_args_list[0].args[0])
        self.run_mock.assert_called_with(
            [sys.executable, "-m", "esptool", "--chip", "esp32s3", "--port", "TEST",
             "write-flash", "@flash_args", "0xf00000", str(self.key)],
            cwd=self.build, stdout=provision.subprocess.DEVNULL, stderr=provision.subprocess.DEVNULL,
        )
        self.assertTrue(snapshot() == original)
        self.assertTrue(self.key.read_bytes() == self.record)
        self.run_mock.side_effect = [mock.Mock(returncode=i) for i in (0, 7, 0, 7)]
        self.assertEqual(self.invoke("flash", "-p", "TEST"), 7)
        provision.importlib.util.find_spec.return_value = None
        self.assertEqual(self.invoke("flash", "-p", "TEST"), 7)
        self.assertEqual(self.run_mock.call_args.args[0][:2], ["esptool", "--chip"])

    def test_blank_or_conflicting_device(self):
        self.assertEqual(self.invoke("generate"), 0)
        self.run_mock.side_effect = [mock.Mock(returncode=i) for i in (1, 0, 0)]
        self.assertEqual(self.invoke("flash", "-p", "TEST"), 0)
        self.assertIn("write-flash", self.run_mock.call_args.args[0])
        self.run_mock.reset_mock()
        self.run_mock.side_effect = [mock.Mock(returncode=i) for i in (1, 1, 0)]
        self.assertNotEqual(self.invoke("flash", "-p", "TEST"), 0)
        self.assertTrue(all("verify-flash" in c.args[0] for c in self.run_mock.call_args_list))
        self.assertEqual(self.invoke("flash", "-p", "TEST", "--replace-key"), 0)
        self.assertIn("write-flash", self.run_mock.call_args.args[0])


if __name__ == "__main__":
    unittest.main()
