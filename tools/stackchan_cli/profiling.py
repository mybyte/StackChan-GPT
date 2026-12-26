"""Allowlisted device metrics and a host benchmark for the production speech pump."""
from collections import defaultdict
import math
import os
from pathlib import Path
import re
import shutil
import tempfile

import device
from common import CommandError, FIRMWARE, executable, input_file, run
from serial_report import normalize


def register_commands(commands):
    parser = commands.add_parser("profile", help="Summarize firmware measurements or benchmark the PCM pump")
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--log", type=Path, help="Local ESP-IDF serial log")
    source.add_argument("--live", action="store_true", help="Passively observe USB performance data")
    source.add_argument("--benchmark", choices=["speech"], help="Run the real frame pump with synthetic PCM")
    parser.add_argument("--port", help="With --live, defaults to a single native Espressif USB device")
    parser.add_argument("--seconds", type=int, help="USB observation time (1..300) or synthetic audio duration (1..3600)")
    parser.add_argument("--docker", action="store_true", help="Compile host benchmark using the local ESP-IDF image")
    parser.add_argument("--baseline", type=Path, help="Reference serial log to compare with --log or --live")
    parser.set_defaults(handler=profile)


def speech_benchmark(seconds, docker):
    if not 1 <= seconds <= 3600:
        raise CommandError("Use 1 to 3600 seconds of synthetic speech.")
    source = Path(__file__).with_name("speech_profile.cpp")
    header = FIRMWARE / "main/hal/openai_speech.h"
    compiler = next((name for name in ("c++", "g++", "clang++") if shutil.which(name)), None)
    with tempfile.TemporaryDirectory(prefix="stackchan-profile-") as directory:
        root = Path(directory)
        if docker or not compiler:
            for path in (source, header):
                shutil.copyfile(input_file(path), root / path.name)
            command = [executable("docker"), "run", "--rm", "--pull=never", "--network", "none",
                       "--log-driver", "none", "--mount", f"type=bind,source={root},target=/src,readonly",
                       "--workdir", "/src", "espressif/idf:v6.1", "sh", "-ec",
                       'g++ -std=c++17 -O2 speech_profile.cpp -o /tmp/pump && exec /tmp/pump "$1"',
                       "benchmark", str(seconds)]
            backend = "docker"
        else:
            binary = root / ("pump.exe" if os.name == "nt" else "pump")
            run([compiler, "-std=c++17", "-O2", "-I", str(header.parent), str(source), "-o", str(binary)],
                "Build PCM benchmark", timeout=90)
            command = [str(binary), str(seconds)]
            backend = "native"
        result = run(command, "Run PCM benchmark", timeout=120, capture=True).strip().splitlines()
    if not result or not re.fullmatch(rb"\d+( \d+){5}", result[-1]):
        raise CommandError("The host benchmark returned an invalid measurement.")
    size, frames, allocations, peak, elapsed, cpu = map(int, result[-1].split())
    return {"passed": size == seconds * 48000 and frames == math.ceil(size / 2880),
            "source": "host_pcm_pump", "backend": backend, "audio_seconds": seconds,
            "queue_frames": 48, "frames": frames, "pcm_bytes": size, "allocations": allocations,
            "peak_dynamic_bytes": peak, "elapsed_us": elapsed, "process_cpu_us": cpu}


class Metrics:
    """Collect numerical telemetry only. Never retain raw lines or task names."""
    def __init__(self):
        self.state = "disconnected"
        self.samples = defaultdict(list)
        self.idle = {}
        self.end_of_speech = None
        self.in_task_table = False

    def on_disconnect(self):
        self.end_of_speech = None
        self.in_task_table = False

    def record(self, line, elapsed_ms=None):
        timestamp = re.search(rb"^[DIWEV] \((\d{1,12})\)", re.sub(rb"\x1b\[[\d;]*m", b"", line).strip())
        # A USB read may contain many messages. Prefer firmware time and never mix clocks.
        now = int(timestamp[1]) if timestamp else elapsed_ms
        line = normalize(line)
        s = self.samples
        if line.startswith(b"| Task | Run Time | Percentage"):
            self.idle.clear()
            self.in_task_table = True
        elif self.in_task_table and line.startswith(b"|"):
            row = re.fullmatch(rb"\|\s*IDLE([01])\s*\|\s*\d+\s*\|\s*(\d{1,3})%", line)
            if row and int(row[2]) <= 100:
                self.idle[row[1]] = int(row[2])
                if len(self.idle) == 2 and sum(self.idle.values()) <= 100:
                    s["busy_cpu_percent"].append(100 - sum(self.idle.values()))
                    self.in_task_table = False
        else:
            self.in_task_table = False
        if match := re.fullmatch(rb"SystemInfo: free sram: (\d{1,9}) minimal sram: (\d{1,9})", line):
            s["free_internal_bytes"].append(int(match[1]))
            s["low_water_internal_bytes"].append(int(match[2]))
        elif match := re.fullmatch(rb"OpenaiProtocol: (?:Retrying Whisper STT request \(attempt \d+, "
                                   rb"free internal SRAM=(\d+)\)\.\.\.|Whisper HTTP fetch_headers=-?\d+ "
                                   rb"status=-?\d+ \(free internal=(\d+)\))", line):
            s["free_internal_bytes"].append(int(match[1] or match[2]))
        elif line.startswith(b"OpenaiProtocol: End of speech detected"):
            self.end_of_speech = (bool(timestamp), now) if now is not None else None
        elif line.startswith((b"rst:", b"OpenaiProtocol: Start listening", b"OpenaiProtocol: Abort speaking",
                              b"OpenaiProtocol: TTS failed", b"OpenaiProtocol: Chat completion failed",
                              b"OpenaiProtocol: Whisper transcription failed", b"OpenaiProtocol: Empty transcription",
                              b"Application: Closing audio channel due to network disconnection")):
            self.end_of_speech = None
        elif match := re.fullmatch(rb"OpenaiProtocol: First 120 ms of speech queued in (\d{1,9}) ms", line):
            s["tts_start_ms"].append(int(match[1]))
            if now is not None and self.end_of_speech is not None:
                stamped, start = self.end_of_speech
                if stamped == bool(timestamp) and now >= start:
                    s["reply_queue_ms"].append(now - start)
            self.end_of_speech = None
        elif match := re.fullmatch(rb"OpenaiProtocol: Speech stream received: (\d{1,10}) bytes, (\d{1,9}) chunks", line):
            s["tts_payload_bytes"].append(int(match[1]))
            s["tts_chunks"].append(int(match[2]))
        elif match := re.match(rb"OpenaiProtocol: Uploading (\d{1,9}) PCM samples\b", line):
            s["stt_payload_bytes"].append(2 * int(match[1]))

    def summary(self):
        metrics = {}
        for label, series in self.samples.items():
            ordered = sorted(series)
            values = {"count": len(series), "min": ordered[0], "max": ordered[-1],
                      "p95": ordered[math.ceil(0.95 * len(series)) - 1]}
            if label.endswith(("_payload_bytes", "_chunks")):
                values["total"] = sum(series)
            metrics[label] = values
        return metrics


def from_log(path):
    report = Metrics()
    with input_file(path).open("rb") as stream:
        while line := stream.readline(4097):
            if len(line) > 4096:
                while line and not line.endswith(b"\n"):
                    line = stream.readline(4097)
                continue
            report.record(line)
    return report.summary()


def profile(args):
    if (args.docker and not args.benchmark or args.port and not args.live
            or args.log and args.seconds is not None or args.baseline and args.benchmark):
        raise CommandError("Check profile options for the selected source with profile --help.")
    if args.benchmark:
        return speech_benchmark(args.seconds if args.seconds is not None else 900, args.docker)
    previous = from_log(args.baseline) if args.baseline else None
    if args.live:
        seconds = args.seconds if args.seconds is not None else 60
        if not 1 <= seconds <= 300:
            raise CommandError("Use 1 to 300 seconds for USB profiling.")
        report = Metrics()
        device.observe_serial(args.port, seconds, report)
        current = report.summary()
    else:
        current = from_log(args.log)
    result = {"source": "usb" if args.live else "log", "metrics": current, "passed": bool(current)}
    if args.live:
        result["state"] = report.state
    if previous is not None:
        delta = {}
        for name in current.keys() & previous.keys():
            metric = "min" if name.endswith("_internal_bytes") else "p95"
            delta[f"{name}_{metric}"] = current[name][metric] - previous[name][metric]
        result.update(baseline=previous, delta=delta, passed=bool(delta))
    if not result["passed"]:
        result["reason"] = "No comparable measurements observed." if previous is not None else "No measurements observed."
    return result
