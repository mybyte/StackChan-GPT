from http.server import BaseHTTPRequestHandler, HTTPServer
import json
from pathlib import Path
import socket
import ssl
import tempfile
from threading import Thread
import unittest
from unittest.mock import patch
import wave

from common import CommandError, executable, run
import main
from profiling import Metrics
import scenarios
import speech
import wake


def command(*argv):
    args = main.argparse_cli().parse_args([str(arg) for arg in argv])
    return args.handler(args)


class WakeTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        for group in ("positive", "negative", "noise"):
            (root / group).mkdir()
            with wave.open(str(root / group / "one.wav"), "wb") as file:
                file.setparams((1, 2, 16000, 0, "NONE", "NONE"))
                file.writeframes(b"\1\0" * 16000)
        model = root / "example.bin"
        model.touch()
        self.inputs = ["--model", model, "--baseline", model, "--corpus", root, "--runner", model]
        self.noise = root / "noise/one.wav"

    def test_sweep_reuses_runner_and_identical_audio(self):
        calls = []

        def observe(program, model, batch, tuning, continuous):
            calls.append((tuning, continuous, batch[0].read_bytes()))
            return [3]

        with patch.object(wake, "replay", side_effect=observe), patch.object(wake, "runner") as compiler:
            result = command("wake", "sweep", *self.inputs, "--gate-db", -2, 6, 6,
                             "--sensitivity", 50, 75, "--continuous", "--noise-profile", self.noise)
        compiler.assert_called_once()
        self.assertEqual(len(result["profiles"]), 4)
        self.assertEqual(len(calls), 4 * (3 + 2) * 2)
        self.assertEqual(calls[::2], calls[1::2])
        self.assertEqual({x[0] for x in calls}, {(-2, 50), (-2, 75), (6, 50), (6, 75)})
        for row in result["profiles"]:
            clean = row["results"]["clean"]["positive"]
            self.assertEqual(clean["detections"], 1)
            self.assertEqual(clean["baseline_detections"], 1)
            self.assertEqual(clean["baseline_local_candidates"], 3)
            self.assertEqual(clean["baseline_candidates_per_hour"], 10800)
            self.assertEqual(clean["candidates_per_hour"], clean["baseline_candidates_per_hour"])
            self.assertEqual(row["results"]["with_noise"]["negative"]["false_wakes"], 1)

    def test_eval_passes_tuning_to_both_and_preserves_old_shape(self):
        with patch.object(wake, "replay", return_value=[1]) as replay:
            result = command("wake", "eval", *self.inputs, "--sensitivity", 82, "--gate-db", 8)
        self.assertEqual(result["clean"]["positive"], {"clips": 1, "detections": 1, "baseline_detections": 1})
        self.assertEqual([call.args[-2:] for call in replay.call_args_list], [((8, 82), False)] * 6)

    def test_invalid_profiles_rejected_before_runner(self):
        for option, value in (("--sensitivity", 101), ("--gate-db", -7)):
            with self.assertRaises(CommandError):
                command("wake", "sweep", *self.inputs, option, value)


class ProfileTest(unittest.TestCase):
    def test_live_timing_never_pairs_across_disconnections_failures_or_clock_domains(self):
        metrics = Metrics()
        start = b"I (100) OpenaiProtocol: End of speech detected"
        ready = b"I (630) OpenaiProtocol: First 120 ms of speech queued in 150 ms"
        metrics.record(start, 900)
        metrics.record(ready, 900)
        metrics.record(start, 900)
        metrics.on_disconnect()
        metrics.record(ready, 1600)
        metrics.record(start, 1700)
        metrics.record(b"OpenaiProtocol: Empty transcription", 1800)
        metrics.record(ready, 2300)
        metrics.record(start, 2400)
        metrics.record(b"OpenaiProtocol: First 120 ms of speech queued in 150 ms", 2800)
        self.assertEqual(metrics.samples["reply_queue_ms"], [530])

    def test_log_metrics_and_comparable_baselines_only(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "current.log"
            baseline = Path(temp) / "before.log"
            baseline.write_text("SystemInfo: free sram: 35000 minimal sram: 3000\n"
                                "OpenaiProtocol: First 120 ms of speech queued in 300 ms\n")
            path.write_bytes(b"ignored text\nI (40) SystemInfo: free sram: 62000 minimal sram: 40000\n"
                             b"I (50) OpenaiProtocol: End of speech detected\n"
                             b"I (300) OpenaiProtocol: Uploading 12000 PCM samples\n"
                             b"I (550) OpenaiProtocol: First 120 ms of speech queued in 200 ms\n"
                             b"I (700) OpenaiProtocol: Speech stream received: 144000 bytes, 50 chunks\n"
                             b"| Task | Run Time | Percentage\n| IDLE0    | 2390 | 30%\n| IDLE1 | 2000 | 20%\n")
            result = command("profile", "--log", path, "--baseline", baseline)
        self.assertTrue(result["passed"])
        self.assertEqual(result["delta"]["low_water_internal_bytes_min"], 37000)
        self.assertEqual(result["delta"]["tts_start_ms_p95"], -100)
        self.assertEqual(result["metrics"]["busy_cpu_percent"]["max"], 50)
        self.assertEqual(result["metrics"]["reply_queue_ms"]["p95"], 500)
        self.assertEqual(result["metrics"]["stt_payload_bytes"]["total"], 24000)
        self.assertEqual(result["metrics"]["tts_payload_bytes"]["total"], 144000)
        self.assertNotIn("ignored text", json.dumps(result))

    def test_abort_discards_latency_and_oversized_lines(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "log"
            path.write_bytes(b"x" * 4097 + b"SystemInfo: free sram: 1 minimal sram: 1\n"
                             b"I (10) OpenaiProtocol: End of speech detected\n"
                             b"I (11) OpenaiProtocol: Abort speaking requested\n"
                             b"I (12) OpenaiProtocol: First 120 ms of speech queued in 20 ms\n")
            result = command("profile", "--log", path)
            self.assertEqual(set(result["metrics"]), {"tts_start_ms"})
            path.write_bytes(b"unknown\n")
            self.assertFalse(command("profile", "--log", path)["passed"])

    def test_live_observation_without_data_fails(self):
        with patch("device.observe_serial") as monitor:
            self.assertFalse(command("profile", "--live", "--seconds", 1)["passed"])
            monitor.assert_called_once()
            with self.assertRaises(CommandError):
                command("profile", "--live", "--seconds", 0)


class SpeechTest(unittest.TestCase):
    def test_https_chunked_speech_on_loopback(self):
        try:
            run([executable("docker"), "image", "inspect", "espressif/idf:v6.1"],
                "Local ESP-IDF prerequisite", timeout=10)
        except CommandError:
            self.skipTest("Local ESP-IDF 6.1 Docker image unavailable")

        class Fixture(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def log_message(self, *args):
                pass

            def do_POST(self):
                self.rfile.read(int(self.headers["Content-Length"]))
                self.send_response(200)
                self.send_header("Content-Type", "audio/pcm")
                self.send_header("Transfer-Encoding", "chunked")
                self.end_headers()
                for size in (121, 5639, 2880):
                    self.wfile.write(b"%x\r\n" % size + bytes(size) + b"\r\n")
                self.wfile.write(b"0\r\n\r\n")

        with tempfile.TemporaryDirectory() as directory, HTTPServer(("127.0.0.1", 0), Fixture) as server:
            root = Path(directory).resolve()
            scenarios.tls_config(root)
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.load_cert_chain(root / "server.crt", root / "server.key")
            server.socket = context.wrap_socket(server.socket, server_side=True)
            server.timeout = 5
            worker = Thread(target=server.handle_request, daemon=True)
            worker.start()
            connect = socket.create_connection
            # Keep TLS verification and the real HTTP parser. Route only to our local fixture.
            with patch("socket.create_connection", side_effect=lambda *a, **k: connect(server.server_address, 5)):
                report = command("speech", "probe", "--url", "https://main-fixture.invalid/v1/audio/speech",
                                 "--ca-file", root / "ca.crt")
            worker.join(timeout=5)
        self.assertTrue(report["passed"])
        self.assertEqual(report["results"][0]["audio_ms"], 180)
        self.assertGreaterEqual(report["results"][0]["reads"], 3)

    def test_offline_delivery_and_buffer(self):
        with patch("speech.http.client.HTTPSConnection") as net:
            smooth = command("speech", "probe", "--fixture", "smooth")
            stalled = command("speech", "probe", "--fixture", "stalled")
            buffered = command("speech", "probe", "--fixture", "buffered")
            deeper = command("speech", "probe", "--fixture", "stalled", "--buffer-ms", 480)
        net.assert_not_called()
        self.assertTrue(smooth["ready_before_end"])
        self.assertFalse(buffered["ready_before_end"])
        self.assertEqual(stalled["predicted_stall_ms"], 265)
        self.assertEqual(deeper["predicted_stalls"], 0)

    def test_codec_signatures(self):
        for data, fmt in ((b"OggS123OpusHead", "opus"), (b"fLaC", "flac"), (b"ID3", "mp3"),
                          (b"\xff\xf1\x50\x80\x20\x1f\xfc", "aac"), (b"RIFF1234WAVE", "wav"),
                          (b"\xff\xf1", "unknown"), (b"<html>", "unknown")):
            self.assertEqual(speech.codec(data, "application/octet-stream"), fmt)
        self.assertEqual(speech.codec(b"\xff\xf1" + bytes(32), "audio/pcm"), "pcm")

    @patch("speech.http.client.HTTPSConnection")
    def test_request_keeps_whole_text_and_checks_observed_format(self, net):
        connection = net.return_value
        response = connection.getresponse.return_value
        response.status = 200
        response.length = 5760
        response.getheader.return_value = "audio/pcm"
        response.read1.side_effect = [bytes(110), bytes(5650), b""]
        result = command("speech", "probe", "--url", "https://example.invalid/v1/audio/speech",
                         "--format", "opus", "--paragraphs", 4)
        connection.request.assert_called_once()
        body = json.loads(connection.request.call_args.kwargs["body"])
        self.assertEqual(len(body["input"].split("\n\n")), 4)
        self.assertFalse(result["passed"])
        self.assertEqual(result["results"][0]["observed"], "pcm")
        self.assertNotIn("example.invalid", json.dumps(result))

    def test_truncation_and_network_errors_fail_closed(self):
        with patch("speech.http.client.HTTPSConnection") as net:
            response = net.return_value.getresponse.return_value
            response.status = 200
            response.getheader.return_value = "audio/pcm"
            response.length = 20
            response.read1.side_effect = [bytes(12), b""]
            args = ["speech", "probe", "--url", "https://example.invalid/audio/speech"]
            self.assertFalse(command(*args)["passed"])
            net.return_value.request.side_effect = OSError("private diagnostic")
            result = command(*args)
            self.assertFalse(result["passed"])
            self.assertNotIn("private diagnostic", json.dumps(result))

    def test_rejects_cleartext_before_connecting(self):
        with self.assertRaises(CommandError):
            command("speech", "probe", "--url", "http://example.invalid/v1/audio/speech")


if __name__ == "__main__":
    unittest.main()
