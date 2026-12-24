#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the local Wake Studio HTTP interface without a microphone or trainer."""

import http.client
import io
import json
from pathlib import Path
import struct
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock
import wave
import zlib


with mock.patch.object(sys, "path", [str(Path(__file__).resolve().parents[1] / "wakeword"), *sys.path]):
    import studio


def model(phrase, threshold=5.0):
    header = struct.pack("<8s64sf", b"SCWAKE02", phrase.encode(), threshold)
    data = header + bytes(74000 - len(header) - 4)
    return data + struct.pack("<I", zlib.crc32(data))


class StudioTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.server = studio.ThreadingHTTPServer(("127.0.0.1", 0), studio.Handler)
        self.server.studio = studio.Studio(self.root / "library")
        self.addCleanup(self.server.server_close)
        thread = threading.Thread(target=self.server.serve_forever, kwargs={"poll_interval": 0.02})
        thread.start()
        self.addCleanup(thread.join)
        self.addCleanup(self.server.shutdown)
        self.origin = f"http://127.0.0.1:{self.server.server_port}"

    def request(self, method, path, body=b"", *, status=200, headers=None, mime="application/json"):
        connection = http.client.HTTPConnection(*self.server.server_address, timeout=5)
        try:
            if headers is None:
                headers = {"Origin": self.origin, "X-Wake-Studio": "1"}
            connection.request(method, path, body, headers)
            response = connection.getresponse()
            data = response.read()
            self.assertEqual(response.status, status)
            self.assertEqual(response.headers.get_content_type(), mime)
            self.assertEqual(response.headers["Cache-Control"], "no-store")
            return json.loads(data) if mime == "application/json" else data
        finally:
            connection.close()

    def project(self, phrase="Hey Nova"):
        result = self.request("POST", "/api/projects", phrase.encode())
        return "/api/" + result["id"]

    def wait_for_job(self):
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            job = self.request("GET", "/api/job")
            if not job["running"]:
                return job
            time.sleep(0.01)
        self.fail("The mocked trainer did not finish.")

    def test_serves_the_studio_and_checks_local_requests(self):
        page = self.request("GET", "/", mime="text/html")
        self.assertIn(b"Wake Studio", page)
        self.assertIn(b"/studio.css", page)
        self.assertIn(b'id="transcription-check" type="checkbox" checked', page)
        self.assertTrue(self.request("GET", "/studio.css", mime="text/css"))
        for headers in ({"Origin": self.origin},
                        {"Origin": "https://example.org", "X-Wake-Studio": "1"},
                        {"Host": "example.org", "X-Wake-Studio": "1"}):
            with self.subTest(headers=headers):
                self.request("POST", "/api/projects", b"Nova", status=403, headers=headers)
        self.assertEqual(self.request("GET", "/api/projects")["projects"], [])

    def test_recordings_belong_to_one_project_and_download_as_pcm_wav(self):
        url = self.project("  Hey    Nova  ")
        self.assertEqual(self.project("hey nova"), url)
        other = self.project("Hey Milo")
        posted = self.request("POST", url + "/negative", bytes(76800),
                              headers={"X-Wake-Studio": "1", "X-Clip-Name": "Room%20tone"})
        self.assertEqual(posted["name"], "Room tone")
        self.assertEqual(posted["kind"], "negative")
        self.assertEqual(self.request("GET", url)["clips"], [posted])
        self.assertEqual(self.request("GET", other)["clips"], [])
        path = "/negative/" + posted["id"]
        wav = self.request("GET", url + path, mime="audio/wav")
        with wave.open(io.BytesIO(wav), "rb") as file:
            self.assertEqual(file.getparams()[:4], (1, 2, 16000, 38400))
            self.assertEqual(file.readframes(38400), bytes(76800))
        for method in ("GET", "DELETE"):
            self.request(method, other + path, status=400)
        self.request("POST", url + "/negative", bytes(76800), status=400)
        with mock.patch.object(studio, "prepare_clip", return_value=bytes(76800)):
            self.request("POST", url + "/positive", b"same clip", status=400)
        projects = self.request("GET", "/api/projects")["projects"]
        self.assertEqual([p["phrase"] for p in projects], ["Hey Milo", "Hey Nova"])
        self.assertEqual(projects[1]["counts"], {"positive": 0, "negative": 1})
        self.assertTrue(self.request("DELETE", url + path)["deleted"])
        self.assertEqual(self.request("GET", url)["clips"], [])
        self.request("GET", url + path, status=400)

    def test_rejects_bad_recordings_and_empty_training_runs(self):
        self.request("POST", "/api/projects", b"  ", status=400)
        url = self.project()
        self.request("POST", url + "/positive", bytes(76800), status=400)
        self.request("POST", url + "/negative", b"x", status=400)
        self.request("POST", url + "/train", b"en", status=400)
        self.assertEqual(self.request("GET", "/api/job"), {})
        self.assertEqual(self.request("GET", url)["clips"], [])

    @mock.patch.object(studio.subprocess, "Popen")
    def test_training_uses_an_isolated_snapshot_and_publishes_the_model(self, popen):
        url = self.project()
        sample = self.request("POST", url + "/negative", bytes(76800))
        process = popen.return_value.__enter__.return_value
        process.stdout = [b"Training and checking the detector...\n"]
        started = threading.Event()
        finish = threading.Event()

        def wait():
            started.set()
            return 0 if finish.wait(5) else 1

        process.wait.side_effect = wait
        trained = model("Hey Nova")
        try:
            job = self.request("POST", url + "/train", b"en")
            self.assertTrue(job["running"])
            self.assertEqual(job["count"], 1)
            self.assertTrue(started.wait(5))
            command = popen.call_args.args[0]
            self.assertIn("wakeword/build.py", command)
            self.assertNotIn("--transcription-check", command)
            self.assertEqual(command[-2:], ["--", "Hey Nova"])
            self.assertEqual(command[command.index("--language") + 1], "en")
            snapshot = Path(command[command.index("--samples") + 1])
            self.request("POST", url + "/train", b"en", status=400)
            self.request("DELETE", url + "/negative/" + sample["id"])
            self.assertEqual(self.request("GET", url)["clips"], [])
            self.assertEqual(studio.read_label(snapshot), "Hey Nova")
            self.assertEqual(len(list((snapshot / "negative").glob("*.wav"))), 1)
            Path(command[command.index("--output") + 1]).write_bytes(trained)
        finally:
            finish.set()
            job = self.wait_for_job()
        self.assertTrue(job["success"])
        self.assertFalse(snapshot.exists())
        self.assertEqual(self.request("GET", url + "/model", mime="application/octet-stream"), trained)

    @mock.patch.object(studio.subprocess, "Popen")
    def test_transcription_mode_passes_to_both_trainers_and_reports_every_split(self, popen):
        url = self.project()
        self.request("POST", url + "/negative", bytes(76800))
        for invalid in (b"de+other", b"en+check+check", b"xx+check"):
            self.request("POST", url + "/train", invalid, status=400)
        popen.assert_not_called()
        dataset = self.root / "dataset"
        dataset.mkdir()
        (dataset / "label.txt").write_text("Hey Nova\n", encoding="utf-8")
        (dataset / "manifest.csv").touch()
        self.server.studio.dataset = dataset
        process = popen.return_value.__enter__.return_value
        process.stdout = [
            b"Calibration  96/120 target clips detected, 0/120 false triggers.\n",
            b"Held-out test  104/120 target clips detected, 1/120 false triggers.\n",
            b"Reserved speakers  105/120 target clips detected, 1/120 false triggers.\n",
            b"Calibration  4/120 target clips detected, 1/120 false triggers. extra output\n",
            b"Held-out test  121/120 target clips detected, 1/120 false triggers.\n",
            b"Other  100/120 target clips detected, 1/120 false triggers.\n",
        ]
        process.wait.return_value = 0

        def launch(command, **kwargs):
            Path(command[command.index("--output") + 1]).write_bytes(model("Hey Nova"))
            return popen.return_value

        popen.side_effect = launch
        for body, program in ((b"de+check", "wakeword/train.py"), (b"en+check", "wakeword/build.py")):
            with self.subTest(program=program):
                self.request("POST", url + "/train", body)
                job = self.wait_for_job()
                command = popen.call_args.args[0]
                self.assertIn(program, command)
                self.assertIn("--transcription-check", command)
                self.assertTrue(job["success"])
                self.assertIn("Transcription required", job["message"])
                self.assertEqual(job["evaluation"].splitlines(), [
                    "Calibration · 96/120 detected · 0/120 false candidates",
                    "Held-out test · 104/120 detected · 1/120 false candidates",
                    "Reserved speakers · 105/120 detected · 1/120 false candidates",
                ])

    @mock.patch.object(studio.subprocess, "Popen")
    def test_validation_failure_explains_only_the_actual_misses(self, popen):
        url = self.project()
        self.request("POST", url + "/negative", bytes(76800))
        process = popen.return_value.__enter__.return_value
        process.stdout = [
            b"Calibration  95/120 target clips detected, 0/120 false triggers.\n",
            b"Held-out test  105/120 target clips detected, 2/120 false triggers.\n",
            b"Reserved speakers  105/120 target clips detected, 1/120 false triggers.\n",
            b"Detection checks failed.\n",
        ]
        process.wait.return_value = 1
        self.request("POST", url + "/train", b"en+check")
        job = self.wait_for_job()
        self.assertFalse(job["success"])
        self.assertIn("No new model", job["message"])
        calibration, test, reserved = job["evaluation"].splitlines()
        self.assertIn("too few detections", calibration)
        self.assertNotIn("too many", calibration)
        self.assertIn("too many false candidates", test)
        self.assertNotIn("too few", test)
        self.assertNotIn("too ", reserved)
        self.request("POST", url + "/train", b"en")
        strict = self.wait_for_job()
        calibration, _, reserved = strict["evaluation"].splitlines()
        self.assertNotIn("too ", calibration)
        self.assertIn("too many false candidates", reserved)

    @mock.patch.object(studio.subprocess, "Popen")
    def test_failed_or_incomplete_cached_training_preserves_the_previous_model(self, popen):
        url = self.project()
        self.request("POST", url + "/negative", bytes(76800))
        folder = self.server.studio.project(url.split("/")[-1])
        previous = model("Hey Nova", threshold=4.0)
        (folder / "wake.bin").write_bytes(previous)
        dataset = self.root / "dataset"
        dataset.mkdir()
        (dataset / "label.txt").write_text("Hey Nova\n", encoding="utf-8")
        (dataset / "manifest.csv").touch()
        self.server.studio.dataset = dataset
        corrupt = model("Hey Nova")[:-4] + bytes(4)
        for code, output in ((1, model("Hey Nova")), (0, b"partial"), (0, corrupt), (0, model("Hey Milo"))):
            with self.subTest(code=code):
                process = popen.return_value.__enter__.return_value
                process.stdout = [b"Detection checks failed\n"]
                process.wait.return_value = code

                def launch(command, **kwargs):
                    Path(command[command.index("--output") + 1]).write_bytes(output)
                    return popen.return_value

                popen.side_effect = launch
                self.request("POST", url + "/train", b"de")
                self.assertFalse(self.wait_for_job()["success"])
                command = popen.call_args.args[0]
                self.assertIn("wakeword/train.py", command)
                self.assertNotIn("--transcription-check", command)
                self.assertEqual(command[command.index("--data") + 1], dataset)
                self.assertIn("--samples", command)
                self.assertEqual(self.request("GET", url + "/model", mime="application/octet-stream"), previous)


if __name__ == "__main__":
    unittest.main()
