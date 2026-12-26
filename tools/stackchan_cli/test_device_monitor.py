import argparse
import json
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, patch

from common import CommandError
import device
from serial_report import SerialReport


BOARD = SimpleNamespace(vid=0x303A, device="COM3", serial_number="board")
UART = SimpleNamespace(vid=None, device="COM1", serial_number=None)
OTHER = SimpleNamespace(vid=0x303A, device="COM5", serial_number="other")
BUILD = {"target": "robot", "app_elf_sha256": "a" * 64, "started_ns": 10}
BOOT = b"\x1b[0;32mI (20123) HAL: StackChan boot ready: " + b"a" * 64 + b"\x1b[0m\r\n"


def command(*argv):
    parser = argparse.ArgumentParser()
    device.register_commands(parser.add_subparsers())
    args = parser.parse_args(argv)
    return args.handler(args)


class ObservationTest(unittest.TestCase):
    def setUp(self):
        serial, self.ports = MagicMock(), MagicMock()
        self.ports.comports.return_value = [UART, BOARD]
        serial.SerialException = OSError
        self.open_port = serial.Serial
        self.stream = serial.Serial.return_value
        self.stream.in_waiting = 4096
        self.stream.read.return_value = b""
        self.clock = 0

        def tick():
            self.clock += 0.05
            return self.clock

        for mock in (patch.object(device, "serial_tools", return_value=(serial, self.ports)),
                     patch.object(device, "time", monotonic=tick),
                     patch.object(device.firmware, "validate_artifacts", return_value=(BUILD, None))):
            mock.start()
            self.addCleanup(mock.stop)

    def verify(self, *args):
        return command("verify", "--manifest", "manifest.json", "--wait", "1", *args)

    def test_receipt_requires_fresh_marker_without_rewriting_history(self):
        with tempfile.TemporaryDirectory() as temp, patch.object(device.firmware, "worktrees", return_value=[Path(temp)]):
            receipt = Path(temp) / "firmware/build/stackchan/deployments/robot.json"
            receipt.parent.mkdir(parents=True)
            data = json.dumps({**BUILD, "boot_verified": False, "app_readback_verified": True})
            receipt.write_text(data, encoding="utf-8")
            self.stream.read.side_effect = [BOOT[:25], BOOT[25:]]
            result = command("verify", "--target", "robot", "--wait", "1")
            self.assertTrue(result["passed"] and result["boot_verified"])
            self.assertTrue(result["receipt_readback_verified"])
            self.assertEqual(receipt.read_text(encoding="utf-8"), data)
            self.assertEqual(self.stream.port, "COM3")
            self.assertFalse(self.stream.dtr or self.stream.rts)
            self.stream.write.assert_not_called()
            self.assertNotIn(BUILD["app_elf_sha256"], json.dumps(result))

    def test_receipt_change_invalidates_observation(self):
        self.stream.read.return_value = BOOT
        with patch.object(device, "deployment_receipt", side_effect=[BUILD, {**BUILD, "started_ns": 11}]):
            result = command("verify", "--target", "robot")
        self.assertFalse(result["passed"])
        self.assertEqual(result["state"], "receipt_changed")

    def test_invalid_reference_never_opens_port(self):
        with self.assertRaises(CommandError):
            command("verify", "--target", "../other")
        self.open_port.assert_not_called()

    def test_no_guessing_on_ambiguous_or_non_usb_ports(self):
        self.ports.comports.return_value = [UART]
        self.assertEqual(self.verify()["state"], "disconnected")
        self.ports.comports.return_value = [BOARD, OTHER]
        with self.assertRaises(CommandError):
            self.verify()
        self.open_port.assert_not_called()
        self.stream.read.return_value = BOOT
        self.assertTrue(self.verify("--port", "COM5")["passed"])
        self.assertEqual(self.stream.port, "COM5")

    def test_reconnect_follows_same_board_and_discards_partial_line(self):
        moved = SimpleNamespace(vid=0x303A, device="COM7", serial_number=BOARD.serial_number)
        self.ports.comports.side_effect = [[BOARD], [OTHER], [OTHER, moved]]
        self.stream.read.side_effect = [BOOT[:35], OSError(), BOOT[35:], BOOT]
        result = self.verify()
        self.assertTrue(result["passed"])
        self.assertEqual(self.stream.port, "COM7")
        self.assertEqual(self.stream.read.call_count, 4)

    def test_non_matches_and_post_boot_faults(self):
        for line, state in (
            (b"", "silent"),
            (BOOT.replace(b"a" * 64, b"b" * 64), "mismatched"),
            (b"rst:0x1 (POWERON),boot:0x0 (DOWNLOAD_BOOT)\n", "bootloader"),
            (BOOT + b"rst:0x1 (POWERON)\n", "reset"),
            (BOOT + b"Guru Meditation Error\n", "panic"),
            (b"OpenaiProtocol: User said: " + BOOT, "unconfirmed"),
            (b"x" * 4097 + BOOT, "unconfirmed"),
        ):
            with self.subTest(state=state):
                self.stream.read.return_value = line
                result = self.verify()
                self.assertEqual(result["state"], state)
                self.assertFalse(result["passed"])

    def test_wake_diagnostics_separate_gate_local_and_remote(self):
        self.stream.read.side_effect = [
            b"I WakeMeasure: samples=8000 peak=400 power=166\nI WakeLED: yellow\n"
            b"I WakeMeasure: score=-507 cutoff=125 filtered=1 hit=0\n"
            b"I WakeMeasure: score=305 cutoff=125 filtered=1 hit=1\n"
            b"I OpenaiProtocol: Wake check skipped: cooldown\nI WakeLED: purple\n"
            b"I OpenaiProtocol: Checking local wake candidate (2200 ms of audio)\n"
            b"I OpenaiProtocol: Wake word confirmation: rejected\n",
            *([b""] * 30),
        ]
        result = command("diagnose", "--profile", "wake", "--seconds", "1")
        self.assertTrue(result["passed"])
        self.assertEqual((result["local_hits"], result["best_score_margin"]), (1, 1.8))
        self.assertEqual((result["peak_pcm"], result["microphone_samples"]), (400, 8000))
        for key in ("wake_led_yellow", "wake_led_purple", "skip_cooldown", "wake_rejected", "wake_candidate"):
            self.assertEqual(result["events"][key], 1)
        self.assertEqual(result["timeline"][-2]["clip_ms"], 2200)

    def test_silence_is_not_a_zero_score(self):
        result = command("diagnose", "--profile", "wake", "--seconds", "1")
        self.assertFalse(result["passed"])
        self.assertIsNone(result["best_score_margin"])
        self.assertIsNone(result["peak_pcm"])

    def test_dialogue_only_returns_allowlisted_events_and_numbers(self):
        report = SerialReport("dialogue")
        for t, line in enumerate([
            b"I (321) StateMachine: State: idle -> listening",
            b"[I] [HAL-HeadTouch] Head touch confirmed",
            b"I OpenaiProtocol: Abort speaking requested (reason=2)",
            b"I OpenaiProtocol: User said: private text",
            b"E OpenaiProtocol: TTS failed: private text",
            b"I OpenaiProtocol: First 120 ms of speech queued in 328 ms",
        ]):
            report.record(line, t)
        result = report.diagnostics()
        self.assertNotIn("private", json.dumps(result))
        self.assertEqual(result["events"]["head_touch"], 1)
        self.assertEqual(result["events"]["speech_failed"], 1)
        self.assertEqual(result["timeline"][-1], {"event": "speech_queued", "elapsed_ms": 5, "latency_ms": 328})
        self.assertEqual(result["timeline"][2]["reason"], 2)

    def test_boot_timeline_preserves_total_counts_when_bounded(self):
        report = SerialReport("boot")
        for i in range(150):
            report.record(BOOT, i)
        result = report.diagnostics()
        self.assertEqual(result["events"]["healthy"], 150)
        self.assertEqual(result["omitted_events"], 30)
        self.assertEqual(len(result["timeline"]), 120)
        self.assertNotIn(BUILD["app_elf_sha256"], json.dumps(result))


if __name__ == "__main__":
    unittest.main()
