import argparse
from binascii import crc32
import hashlib
from pathlib import Path
import re
import shlex
import struct
import tempfile
import unittest
from unittest.mock import MagicMock, patch

import device
import firmware
import main
from common import CommandError, ROOT, excluded


class CommandExamplesTest(unittest.TestCase):
    def test_published_commands_route_to_cli_handlers_without_running_them(self):
        parser = main.argparse_cli()
        paths = [ROOT / "README.md", *sorted((ROOT / ".agents/skills").glob("stackchan-*/SKILL.md"))]
        for path in paths:
            if excluded(path) or excluded(path.resolve()):
                continue
            examples = re.findall(r"`(?:\./)?stackchan ([^`\n]+)`", path.read_text(encoding="utf-8"))
            for example in examples:
                with self.subTest(document=path.name, example=example):
                    args = parser.parse_args(shlex.split(example))
                    self.assertTrue(callable(args.handler))


class DeviceWorkflowTest(unittest.TestCase):
    layout = {
        "ota_0": {"type": 0, "subtype": 0x10, "offset": 0x20000, "size": 0x4F0000},
        "ota_1": {"type": 0, "subtype": 0x11, "offset": 0x510000, "size": 0x4F0000},
    }

    def test_bootloader_timestamp_only_with_valid_integrity_fields(self):
        def image(date, code=0, corrupt=False):
            body = bytearray(128)
            body[0:2] = b"\xe9\x01"
            body[12], body[23], body[32] = 9, 1, 0x50
            struct.pack_into("<I", body, 28, 80)
            body[72:92] = date
            body[108] = code
            body[-1] = 0xEF
            for byte in body[32:112]:
                body[-1] ^= byte
            if corrupt:
                body[-1] ^= 1
            return body + hashlib.sha256(body).digest()

        old = image(b"Dec 23 2026 10:11:12")
        date = b"Dec 24 2026 15:16:17"
        new = image(date)
        self.assertTrue(device.same_bootloader(old, new))
        self.assertTrue(device.same_bootloader(new, new))
        self.assertFalse(device.same_bootloader(old, image(date, code=1)))
        self.assertFalse(device.same_bootloader(old, image(date, corrupt=True)))
        self.assertFalse(device.same_bootloader(old, image(b"X" * 20)))
        new[-1] ^= 1
        self.assertFalse(device.same_bootloader(old, new))
        self.assertFalse(device.same_bootloader(old, new[:-1]))

    def selection(self, *entries):
        ota = bytearray(b"\xff" * 8192)
        for sector, sequence, state, valid_crc in entries:
            checksum = crc32(struct.pack("<I", sequence), 0xFFFFFFFF)
            struct.pack_into("<I20xII", ota, sector * 4096, sequence, state, checksum ^ int(not valid_crc))
        return device.selected_slot(self.layout, ota)[0]

    def test_selects_boot_slot_without_changing_ota_metadata(self):
        self.assertEqual(self.selection(), "ota_0")
        self.assertEqual(self.selection((0, 1, 2, True), (1, 2, 2, True)), "ota_1")
        self.assertEqual(self.selection((0, 1, 2, True), (1, 2, 4, True)), "ota_0")
        self.assertEqual(self.selection((0, 1, 2, True), (1, 2, 2, False)), "ota_0")
        with self.assertRaises(CommandError):
            self.selection((0, 1, 2, True), (1, 2, 1, True))

    def test_only_matching_build_verifies_boot_and_counts_card_model(self):
        serial = MagicMock()
        stream = serial.Serial.return_value
        stream.in_waiting = 200
        stream.read.side_effect = [
            b"I LocalWake: Loaded personal wake word from microSD\n"
            b"I WakeLED: yellow\nI WakeLED: purple\nI WakeLED: yellow\n"
            b"I HAL: StackChan boot ready: " + b"b" * 64 + b"\n",
            b"I StateMachine: State: boot -> idle\nI HAL: StackChan boot ready: " + b"a" * 64 + b"\n",
        ]
        with patch.object(device, "serial_tools", return_value=(serial, None)):
            result = device.watch_serial("mock", 1, "a" * 64)
        self.assertTrue(result["boot_verified"])
        self.assertEqual(result["events"]["wake_model_sd"], 1)
        self.assertEqual(result["events"]["wake_model_sd_matches"], 0)
        self.assertEqual(result["events"]["wake_led_yellow"], 2)
        self.assertEqual(result["events"]["wake_led_purple"], 1)
        self.assertEqual(result["events"]["standby"], 1)
        self.assertEqual(result["events"]["healthy"], 2)

    @patch.object(device, "validate_manifest")
    @patch.object(device, "install_usb")
    def test_deploy_defaults_to_validation_without_opening_usb(self, usb, manifest):
        manifest.return_value = ({"target": "robot", "app_elf_sha256": "a" * 64}, Path("."))
        args = argparse.Namespace(manifest=Path("manifest.json"), via="usb", port="COM3", execute=False)
        self.assertEqual(device.deploy(args)["mode"], "preflight")
        usb.assert_not_called()

    @patch.object(device.time, "sleep")
    @patch.object(device, "Portal")
    def test_ota_polls_until_the_new_app_is_confirmed(self, portal_class, _sleep):
        identity = "c" * 64
        portal = portal_class.return_value
        portal.firmware.side_effect = [
            {"version": "1.8.11", "maxBytes": 50},
            device.PortalStatus(401),
            {"version": "1.8.11", "appElfSha256": identity, "confirmed": False},
            {"version": "1.8.11", "appElfSha256": identity, "confirmed": True},
        ]
        portal.request.return_value = ({"ok": True}, None)
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            data = b"fixture application"
            (path / "app.bin").write_bytes(data)
            image = {"file": "app.bin", "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
            manifest = {"app_elf_sha256": identity, "images": {"app": image}}
            seen = []
            outcome = device.install_ota(argparse.Namespace(timeout=20), manifest, path, lambda: seen.append(True))
        self.assertTrue(outcome["boot_verified"])
        self.assertEqual(portal.login.call_count, 2)
        self.assertEqual(portal.request.call_count, 1)
        self.assertEqual(seen, [True])


class BuildWorkflowTest(unittest.TestCase):
    def test_identifies_app_and_rejects_a_merged_image(self):
        with tempfile.TemporaryDirectory() as temp:
            data = bytearray(288)
            data[0] = 0xE9
            data[12] = 9
            data[32:36] = b"\x32\x54\xcd\xab"
            data[80:90] = b"stack-chan"
            data[176:208] = bytes(range(32))
            image = Path(temp) / "app.bin"
            image.write_bytes(data)
            self.assertEqual(firmware.app_identity(image), bytes(range(32)).hex())
            data[32:36] = bytes(4)
            image.write_bytes(data)
            with self.assertRaises(CommandError):
                firmware.app_identity(image)

    def test_excludes_environment_files_before_selecting_inputs(self):
        for path in (".env", "nested/.ENV.local", "options.env", "options.env.test", "firmware/.private/file"):
            self.assertTrue(excluded(path))
        self.assertFalse(excluded("firmware/sdkconfig.defaults"))

    def test_build_freshness_tracks_app_sources_without_host_only_churn(self):
        self.assertTrue(firmware.affects_app(Path("firmware/main/hal/local_wake.cpp")))
        self.assertTrue(firmware.affects_app(Path("firmware/dependencies.lock")))
        self.assertFalse(firmware.affects_app(Path("firmware/wakeword/studio.py")))
        self.assertFalse(firmware.affects_app(Path("firmware/README.md")))

    def test_isolated_build_keeps_custom_public_trust_bundle(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            project = path / "snapshot"
            project.mkdir()
            config = path / "sdkconfig.defaults.local"
            config.write_bytes(b'CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE_PATH="certs/local-ca.pem"\n')
            ca = path / "test-ca.pem"
            ca.write_bytes(b"fixture public certificate")
            firmware.stage_local_inputs(project, {
                "overlay": config, "overlay_ca": ca, "sdkconfig": None, "wake_model": None,
            })
            self.assertIn(b'"certs/overlay-ca.pem"', (project / config.name).read_bytes())
            self.assertEqual((project / "certs/overlay-ca.pem").read_bytes(), ca.read_bytes())
            self.assertIn(b'"certs/local-ca.pem"', config.read_bytes())


if __name__ == "__main__":
    unittest.main()
