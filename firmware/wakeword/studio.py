#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Local microphone recorder, sample library and training launcher for StackChan."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import wave
import webbrowser
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import unquote

if __package__:
    from .clip import MAX_BYTES, prepare_clip
    from .record import RATE, normalize, prepare, speech_key
    from .validation import problems
else:
    from clip import MAX_BYTES, prepare_clip
    from record import RATE, normalize, prepare, speech_key
    from validation import problems


ROOT = Path(__file__).resolve().parents[1]
WEB = Path(__file__).with_name("studio")
KINDS = ("positive", "negative")
PROJECT = r"[0-9a-f]{24}"
CLIP = r"[0-9a-f]{64}"
STATIC = {
    "/": ("index.html", "text/html; charset=utf-8"),
    "/studio.css": ("studio.css", "text/css"),
    "/studio.js": ("studio.js", "text/javascript"),
    "/capture.js": ("capture.js", "text/javascript"),
}


def clip_files(folder):
    return [path for path in folder.glob("*.wav")
            if not path.is_symlink() and ".env" not in path.name.lower()
            and re.fullmatch(CLIP + r"--.+", path.stem)]


def locate_clip(project, kind, key):
    path = next((p for p in (project / kind).glob(key + "--*.wav")
                 if not p.is_symlink() and ".env" not in p.name.lower()), None)
    if path is None:
        raise ValueError("This sample is no longer available. Refresh the library.")
    return path


def read_label(folder):
    return (folder / "label.txt").read_text(encoding="utf-8").strip()


def valid_model(path, phrase):
    if not path.is_file() or path.is_symlink() or path.stat().st_size != 74000:
        return False
    data = path.read_bytes()
    magic, label, threshold = struct.unpack_from("<8s64sf", data)
    return (magic == b"SCWAKE02" and label.rstrip(b"\0") == phrase.encode()
            and 0.05 <= threshold <= 64
            and struct.unpack_from("<I", data, len(data) - 4)[0] == zlib.crc32(data[:-4]))


def project_summary(folder):
    return {"id": folder.name, "phrase": read_label(folder),
            "counts": {kind: len(clip_files(folder / kind)) for kind in KINDS},
            "model": (folder / "wake.bin").is_file()}


def describe(path, kind):
    key, name = path.stem.split("--", 1)
    return {"id": key, "name": name, "kind": kind, "time": int(path.stat().st_mtime * 1000)}


def save_sample(project, kind, pcm, name):
    pcm = prepare_clip(pcm, kind)
    key = hashlib.sha256(pcm).hexdigest()
    if any(any((project / group).glob(key + "--*.wav")) for group in KINDS):
        raise ValueError("This audio is already in the phrase library.")
    if name:
        name = re.sub(r"[^\w ()-]+", " ", name).strip()[:64] or "Imported clip"
    else:
        name = time.strftime("Take %H.%M.%S")
    target = project / kind / f"{key}--{name}.wav"
    with tempfile.NamedTemporaryFile(dir=target.parent, delete=False) as file:
        tmp = Path(file.name)
    try:
        with wave.open(str(tmp), "wb") as wav:
            wav.setparams((1, 2, RATE, 0, "NONE", ""))
            wav.writeframes(pcm)
        tmp.replace(target)
    finally:
        tmp.unlink(missing_ok=True)
    return describe(target, kind)


def training_stage(line):
    # Keep external dependency diagnostics out of the web UI and terminal.
    rendered = re.fullmatch(r"Rendered (\d+)/(\d+) new clips", line)
    if rendered:
        return f"Generating speech · {rendered[1]} of {rendered[2]} clips"
    if line.startswith("Generating "):
        progress = re.fullmatch(r"Generating ([a-z/]+) \((\d+)/(\d+)\)", line)
        if progress:
            group, done, total = progress.groups()
            return f"Preparing {group} examples · {done} of {total}"
    if line.startswith(("Installing ", "Creating a private ")):
        return "Setting up the local trainer"
    if line.startswith("Generating speech"):
        return "Preparing the 360-speaker dataset"
    if line.startswith(("Training and checking", "Mixing ")):
        return "Training with your samples"
    return None


def validation_result(line, transcription_check):
    # Only publish known split names and valid counts, never arbitrary trainer output.
    row = re.fullmatch(
        r"(Calibration|Held-out test|Reserved speakers)  ([0-9]{1,9})/([1-9][0-9]{0,8}) target clips detected, "
        r"([0-9]{1,9})/([1-9][0-9]{0,8}) false triggers\.", line)
    if not row:
        return None
    hits, positives, false, negatives = map(int, row.groups()[1:])
    if hits > positives or false > negatives:
        return None
    low, excessive = problems(hits, positives, false, negatives, transcription_check)
    summary = f"{row[1]} · {hits}/{positives} detected · {false}/{negatives} false candidates"
    if low:
        summary += " · too few detections"
    if excessive:
        summary += " · too many false candidates"
    return row[1], summary


class Studio:
    def __init__(self, library, resources=None, dataset=None):
        self.library = library
        self.library.mkdir(parents=True, exist_ok=True)
        self.resources = resources
        self.dataset = dataset
        self.lock = threading.Lock()
        self.job = {}

    def projects(self):
        folders = [folder for folder in self.library.iterdir()
                   if re.fullmatch(PROJECT, folder.name) and not folder.is_symlink()
                   and (folder / "label.txt").is_file()]
        return sorted(map(project_summary, folders), key=lambda p: p["phrase"].casefold())

    def create(self, phrase):
        phrase = normalize(phrase)
        if not speech_key(phrase) or not phrase.isprintable() or len(phrase.encode()) > 63:
            raise ValueError("Enter a short spoken phrase of up to 63 UTF-8 bytes.")
        key = hashlib.sha256(phrase.casefold().encode()).hexdigest()[:24]
        folder = self.library / key
        if not folder.exists():
            with tempfile.TemporaryDirectory(dir=self.library) as staging:
                work = Path(staging) / "samples"
                prepare(work, phrase)
                work.rename(folder)
        return project_summary(self.project(key))

    def project(self, key):
        folder = self.library / key
        if (not re.fullmatch(PROJECT, key) or not folder.is_dir() or folder.is_symlink()
                or any((folder / part).is_symlink() for part in (*KINDS, "label.txt", "wake.bin"))):
            raise ValueError("Select an existing wake phrase.")
        return folder

    def start_training(self, folder, language, transcription_check=False):
        if self.job.get("running"):
            raise ValueError("A model is already training. Let it finish first.")
        if language not in ("de", "en"):
            raise ValueError("Select a language for the other phrases.")
        samples = [(kind, path) for kind in KINDS for path in clip_files(folder / kind)]
        if not samples:
            raise ValueError("Record or import at least one sample first.")
        work = tempfile.TemporaryDirectory(dir=self.library)
        try:
            # Freeze this run's inputs so recording another take or removing one is safe.
            snapshot = Path(work.name) / "samples"
            prepare(snapshot, read_label(folder))
            for kind, path in samples:
                shutil.copyfile(path, snapshot / kind / path.name)
            self.job = {"project": folder.name, "running": True, "count": len(samples),
                        "message": "Starting local training"}
            threading.Thread(target=self.train, args=(work, folder, language, transcription_check),
                             daemon=False).start()
        except Exception:
            work.cleanup()
            self.job = {}
            raise
        return self.job

    def command(self, snapshot, output, language, transcription_check=False):
        python = Path(sys.executable)
        if self.resources:
            venv = self.resources / "tts-venv" / ("Scripts/python.exe" if os.name == "nt" else "bin/python")
            if venv.is_file():
                python = venv
        phrase = read_label(snapshot)
        common = ["--samples", snapshot, "--output", output]
        if transcription_check:
            common.append("--transcription-check")
        if (self.dataset and language == "de" and (self.dataset / "manifest.csv").is_file()
                and read_label(self.dataset) == phrase):
            return [python, "-u", "wakeword/train.py", "--data", self.dataset, "--detector", "cnn", *common]
        cmd = [python, "-u", "wakeword/build.py", "--language", language, *common]
        if self.resources and self.resources.is_dir():
            cmd.extend(["--cache", self.resources / "voice-cache"])
            model = self.resources / "VoxCPM2"
            if (model / "model.safetensors").is_file():
                cmd.extend(["--model-dir", model])
        return [*cmd, "--", phrase]

    def train(self, work, folder, language, transcription_check):
        error = "Training failed. Check the trainer setup and available GPU memory."
        success = False
        results = {}
        try:
            with work as tmp:
                output = Path(tmp) / "wake.bin"
                command = self.command(Path(tmp) / "samples", output, language, transcription_check)
                with subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                                      stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as proc:
                    for raw in proc.stdout:
                        line = raw.decode("utf-8", errors="replace").strip()
                        result = validation_result(line, transcription_check)
                        message = "Checking detections and false candidates" if result else training_stage(line)
                        if message:
                            with self.lock:
                                self.job["message"] = message
                                if result:
                                    results[result[0]] = result[1]
                                    self.job["evaluation"] = "\n".join(results.values())
                        if "Detection checks failed" in line:
                            error = "Validation failed. No new model was saved."
                        elif "CUDA is unavailable" in line:
                            error = "Training needs an NVIDIA GPU with a working CUDA driver."
                        elif "Install uv" in line:
                            error = "Install uv to set up the local trainer, then retry."
                        elif "Duplicate recording" in line:
                            error = "A sample is already in the training dataset. Use a new recording."
                    if proc.wait() == 0:
                        if valid_model(output, read_label(folder)):
                            output.replace(folder / "wake.bin")
                            success = True
                        else:
                            error = "The trainer returned an invalid model. No new model was saved."
        except (OSError, ValueError):
            error = "Could not run the local trainer. Check the setup and free disk space."
        finally:
            ready = "Model ready. Transcription required." if transcription_check else "Model ready"
            with self.lock:
                self.job.update(running=False, success=success, message=ready if success else error)


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, body, mime="application/json", status=200):
        if isinstance(body, dict):
            body = json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", mime)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Cross-Origin-Resource-Policy", "same-origin")
        self.send_header("Content-Security-Policy", "default-src 'self'; frame-ancestors 'none'; base-uri 'none'")
        if mime == "application/octet-stream":
            self.send_header("Content-Disposition", 'attachment; filename="wake.bin"')
        self.end_headers()
        self.wfile.write(body)

    def handle_request(self):
        origin = f"http://127.0.0.1:{self.server.server_port}"
        if ("http://" + self.headers.get("Host", "") != origin
                or self.headers.get("Origin", origin) != origin
                or (self.command != "GET" and self.headers.get("X-Wake-Studio") != "1")):
            self.reply({"error": "Open the local Studio address."}, status=403)
            return
        if self.command == "GET" and self.path in STATIC:
            name, mime = STATIC[self.path]
            self.reply((WEB / name).read_bytes(), mime)
            return
        try:
            length = int(self.headers.get("Content-Length", "0"))
            if length < 0 or length > MAX_BYTES:
                raise ValueError("Choose one clip of at most 30 seconds.")
            body = self.rfile.read(length)
            if len(body) != length:
                raise ValueError("Incomplete upload. Please try again.")
            with self.server.studio.lock:
                response, mime = self.route(self.server.studio, body)
            self.reply(response, mime)
        except (UnicodeError, json.JSONDecodeError):
            self.reply({"error": "Invalid request."}, status=400)
        except ValueError as exc:
            self.reply({"error": str(exc)}, status=400)
        except OSError:
            self.reply({"error": "Cannot access local files. Check folder permissions and free space."}, status=500)

    def route(self, studio, body):
        json_type = "application/json"
        if self.path == "/api/projects":
            if self.command == "GET":
                return {"projects": studio.projects(), "job": studio.job.copy()}, json_type
            if self.command == "POST":
                return studio.create(body.decode()), json_type
        if self.path == "/api/job" and self.command == "GET":
            return studio.job.copy(), json_type
        match = re.fullmatch(rf"/api/({PROJECT})(?:/(positive|negative|train|model)(?:/({CLIP}))?)?", self.path)
        if not match:
            raise ValueError("Unknown request.")
        key, action, clip_id = match.groups()
        project = studio.project(key)
        if self.command == "GET" and not action:
            clips = [describe(path, kind) for kind in KINDS for path in clip_files(project / kind)]
            return {"clips": sorted(clips, key=lambda c: -c["time"])}, json_type
        if action in KINDS:
            if self.command == "POST" and not clip_id:
                name = unquote(self.headers.get("X-Clip-Name", ""))
                return save_sample(project, action, body, name), json_type
            if clip_id:
                path = locate_clip(project, action, clip_id)
                if self.command == "GET":
                    return path.read_bytes(), "audio/wav"
                if self.command == "DELETE":
                    path.unlink()
                    return {"deleted": True}, json_type
        if action == "train" and self.command == "POST" and not clip_id:
            option = body.decode()
            return studio.start_training(project, option.removesuffix("+check"),
                                         transcription_check=option.endswith("+check")).copy(), json_type
        if action == "model" and self.command == "GET" and not clip_id:
            return (project / "wake.bin").read_bytes(), "application/octet-stream"
        raise ValueError("Unknown request.")

    do_GET = do_POST = do_DELETE = handle_request


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--no-browser", action="store_true")
    parser.add_argument("--library", type=Path, default=ROOT / ".private" / "wake-studio")
    args = parser.parse_args()
    library = args.library.absolute()
    if any(".env" in p.lower() for p in library.parts):
        parser.error("Choose a local sample library.")
    settings = library / "trainer.json"
    config = json.loads(settings.read_text(encoding="utf-8")) if settings.is_file() else {}
    paths = {key: Path(config[key]).absolute() for key in ("resources", "dataset") if key in config}
    if any(".env" in p.lower() for folder in paths.values() for p in folder.parts):
        parser.error("Choose local trainer directories.")
    with ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
        server.studio = Studio(library, **paths)
        url = f"http://127.0.0.1:{server.server_port}/"
        print(f"Wake Studio  {url}\nKeep this window open. Press Ctrl+C to exit.", flush=True)
        if not args.no_browser:
            webbrowser.open(url)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
