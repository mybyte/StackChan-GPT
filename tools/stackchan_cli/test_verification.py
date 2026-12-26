import argparse
from binascii import crc32
from pathlib import Path
import shutil
import struct
import tempfile
import unittest
from unittest.mock import patch

from common import CommandError, digest, write_json
import firmware
import verification


class VerificationFixture(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.project = self.root / "firmware"
        self.project.mkdir()
        for module in (firmware, verification):
            change = patch.multiple(module, ROOT=self.root, FIRMWARE=self.project)
            change.start()
            self.addCleanup(change.stop)
        self.parser = argparse.ArgumentParser()
        verification.register_commands(self.parser.add_subparsers())

    def command(self, *argv):
        args = self.parser.parse_args(argv)
        return args.handler(args)


class BuildVerificationTest(VerificationFixture):
    def setUp(self):
        super().setUp()
        self.build = self.project / "build/stackchan/robot/b"
        self.build.mkdir(parents=True)
        self.receipt = self.project / "build/stackchan/deployments/robot.json"
        self.receipt.parent.mkdir()
        self.path = self.build / "manifest.json"
        self.model = self.root / "wake.bin"
        payload = struct.pack("<8s64sf", b"SCWAKE02", b"example", 4) + bytes(73920)
        self.model.write_bytes(payload + struct.pack("<I", crc32(payload)))
        app = bytearray(288)
        app[0], app[12] = 0xE9, 9
        app[32:36] = b"\x32\x54\xcd\xab"
        app[80:90] = b"stack-chan"
        app[176:208] = bytes(range(32))
        app.extend(self.model.read_bytes())
        images = {}
        for kind in firmware.REQUIRED_IMAGES:
            path = self.build / (kind + ".bin")
            path.write_bytes(app if kind == "app" else kind.encode("ascii"))
            images[kind] = {"file": path.name, "bytes": path.stat().st_size, "sha256": digest(path)}
        self.record = {
            "schema": 1, "target": "robot", "checkout": str(self.root), "started_ns": 10,
            "images": images, "app_elf_sha256": bytes(range(32)).hex(),
            "wake_model": str(self.model), "sdkconfig": None, "inventory": [{"available": True}],
            "source": firmware.state({}, firmware.local_inputs(wake_model=self.model)),
        }
        write_json(self.path, self.record)
        for name, result in (("worktrees", [self.root]), ("build_inputs", {}), ("inventory", self.record["inventory"])):
            mock = patch.object(firmware, name, return_value=result)
            mock.start()
            self.addCleanup(mock.stop)

    def verify(self, *args):
        return self.command("build", "verify", "--manifest", str(self.path), *args)

    def test_receipt_is_optional_but_newer_different_build_blocks_handoff(self):
        self.assertEqual(self.verify()["deployment"], {"found": False})
        for when, same, passed in ((9, False, True), (11, False, False), (11, True, True)):
            with self.subTest(when=when, same=same):
                write_json(self.receipt, {"target": "robot", "started_ns": when,
                                           "app_elf_sha256": self.record["app_elf_sha256"] if same else "a" * 64,
                                           "boot_verified": True})
                result = self.verify()
                self.assertEqual(result["passed"], passed)
                self.assertEqual(result["deployment"], {"found": True, "same_app": same,
                                                        "newer_build": when > 10, "boot_verified": True})
        write_json(self.receipt, {"target": "other", "started_ns": 11, "app_elf_sha256": "b" * 64})
        with self.assertRaises(CommandError):
            self.verify()

    def test_validation_distinguishes_stale_sources_from_damaged_artifacts(self):
        write_json(self.path, {**self.record, "source": "changed"})
        result = self.verify()
        self.assertTrue(result["artifacts_verified"])
        self.assertFalse(result["sources_current"])
        self.assertFalse(result["passed"])
        with self.assertRaises(CommandError):
            firmware.validate_manifest(self.path)
        (self.build / "app.bin").write_bytes(b"damaged")
        with self.assertRaises(CommandError):
            self.verify()

    def test_embedded_model_compares_content(self):
        self.assertTrue(self.verify()["wake_model_verified"])
        other = self.root / "other.bin"
        other.write_bytes(b"x" * self.model.stat().st_size)
        result = self.verify("--wake-model", str(other))
        self.assertTrue(result["sources_current"])
        self.assertFalse(result["wake_model_verified"])
        self.assertFalse(result["passed"])

    def test_parallel_change_reports_affected_checkout_and_still_blocks_deploy(self):
        primary = {"checkout": str(self.root), "available": True}
        parallel = {"checkout": str(self.root / "other"), "available": True}
        write_json(self.path, {**self.record, "inventory": [primary, parallel]})
        edited = {**parallel, "changes": [{"path": "main/example.cpp"}]}
        with patch.object(firmware, "inventory", return_value=[primary, edited]):
            report = self.verify()
            self.assertTrue(report["build_inputs_current"])
            self.assertEqual(report["changed_worktrees"], [parallel["checkout"]])
            self.assertFalse(report["passed"])
            with self.assertRaises(CommandError):
                firmware.validate_manifest(self.path)

    def test_target_uses_build_time_and_rejects_ambiguous_selection(self):
        # A later directory name is not necessarily a later build.
        alternative = self.build.parent / "z" / "manifest.json"
        alternative.parent.mkdir()
        write_json(alternative, {**self.record, "started_ns": 2})
        result = self.command("build", "verify", "--target", "robot")
        self.assertEqual(result["manifest"], str(self.path))
        write_json(alternative, self.record)
        with self.assertRaises(CommandError):
            self.command("build", "verify", "--target", "robot")

    def test_optional_patch_verification_propagates_mismatch(self):
        with patch.object(verification, "verify_patches", return_value={"passed": False}) as replay:
            self.assertTrue(self.verify()["passed"])
            replay.assert_not_called()
            self.assertFalse(self.verify("--patches")["passed"])
            replay.assert_called_once()


@unittest.skipUnless(shutil.which("git"), "Git is required for patch replay")
class PatchVerificationTest(VerificationFixture):
    def setUp(self):
        super().setUp()
        self.nested = self.root / firmware.NESTED
        self.nested.mkdir()
        self.file = self.nested / "demo.cpp"
        self.file.write_bytes(b"original\n")
        firmware.git(self.nested, "init", "-q", "--template=")
        firmware.git(self.nested, "config", "core.autocrlf", "false")
        firmware.git(self.nested, "add", "demo.cpp")
        # A real Git tree suffices for read-tree. No identity or commits required.
        base = firmware.git(self.nested, "write-tree").strip()
        release = "v9.8.7"
        pins = patch.dict(verification.PINNED_COMMITS, {release: base})
        pins.start()
        self.addCleanup(pins.stop)
        self.entry = {"path": self.nested.name, "branch": release, "patch": ["patches/z.patch", "patches/a.patch"]}
        self.config = self.project / "repos.json"
        write_json(self.config, [self.entry])
        (self.project / "patches").mkdir()
        for patch_name, before, after in (("z", "original", "middle"), ("a", "middle", "final")):
            change = f"--- a/demo.cpp\n+++ b/demo.cpp\n@@ -1 +1 @@\n-{before}\n+{after}\n"
            (self.project / f"patches/{patch_name}.patch").write_bytes(change.replace("\n", "\r\n").encode())
        self.file.write_bytes(b"final\n")

    def test_ordered_replay_preserves_checkout_and_index(self):
        before = firmware.git(self.nested, "ls-files", "--stage", "demo.cpp")
        self.assertTrue(self.command("patches", "verify")["passed"])
        write_json(self.config, [{**self.entry, "patch": list(reversed(self.entry["patch"]))}])
        with self.assertRaises(CommandError):
            self.command("patches", "verify")
        self.assertEqual(firmware.git(self.nested, "ls-files", "--stage", "demo.cpp"), before)
        self.assertEqual(self.file.read_bytes(), b"final\n")

    def test_reports_staged_unstaged_untracked_and_deleted_files(self):
        self.file.write_bytes(b"staged mismatch\n")
        firmware.git(self.nested, "add", "demo.cpp")
        self.assertEqual(self.command("patches", "verify")["changed"], ["demo.cpp"])
        self.file.write_bytes(b"unstaged mismatch\n")
        (self.nested / "extra source.cpp").write_bytes(b"new\n")
        report = self.command("patches", "verify")
        self.assertFalse(report["passed"])
        self.assertEqual(report["changed"], ["demo.cpp"])
        self.assertEqual(report["extra"], ["extra source.cpp"])
        self.file.unlink()
        self.assertEqual(self.command("patches", "verify")["missing"], ["demo.cpp"])

    def test_patch_created_file_compares_against_untracked_working_copy(self):
        created = self.nested / "extra source.cpp"
        created.write_bytes(b"added\n")
        (self.project / "patches/new.patch").write_bytes(
            b"diff --git a/extra source.cpp b/extra source.cpp\nnew file mode 100644\n"
            b"--- /dev/null\n+++ b/extra source.cpp\n@@ -0,0 +1 @@\n+added\n")
        self.entry["patch"].append("patches/new.patch")
        write_json(self.config, [self.entry])
        self.assertTrue(self.command("patches", "verify")["passed"])
        created.write_bytes(b"different\n")
        self.assertEqual(self.command("patches", "verify")["changed"], ["extra source.cpp"])


if __name__ == "__main__":
    unittest.main()
