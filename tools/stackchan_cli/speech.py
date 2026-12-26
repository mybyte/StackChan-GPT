"""Measure speech delivery without playing, saving or printing the response."""
import http.client
import json
import os
from pathlib import Path
import re
import ssl
import time
from urllib.parse import urlsplit

from common import CommandError, input_file

FORMATS = ("pcm", "opus", "mp3", "aac", "flac", "wav")
TEXT = ("At the end of the garden a small bird landed on the fence. "
        "It looked around for a moment, then flew across the quiet street.")
BYTES_PER_MS = 48  # Firmware HTTP speech contract: mono 24 kHz, signed 16-bit.


def register_commands(commands):
    speech = commands.add_parser("speech", help="Measure incremental speech delivery")
    parser = speech.add_subparsers(required=True).add_parser("probe", help="Test speech format and timing")
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--fixture", choices=("smooth", "stalled", "buffered"), help="Offline PCM timing model")
    source.add_argument("--url", help="Exact authorized HTTPS speech endpoint, including /audio/speech")
    parser.add_argument("--api-key-env", metavar="KEY", help="Read an optional API credential by variable name")
    parser.add_argument("--ca-file", type=Path, help="Public CA certificate for a private HTTPS endpoint")
    parser.add_argument("--format", nargs="+", choices=FORMATS, default=["pcm"], help="One request per format")
    parser.add_argument("--model", default="tts-1")
    parser.add_argument("--voice", default="alloy")
    parser.add_argument("--paragraphs", type=int, default=1, choices=range(1, 17), metavar="1..16",
                        help="Size of the built-in, non-personal utterance in each request")
    parser.add_argument("--buffer-ms", type=int, default=120, choices=range(60, 3001, 60), metavar="60..3000",
                        help="Startup buffer in 60 ms frames")
    parser.set_defaults(handler=probe)


def codec(data, mime):
    if data.startswith(b"OggS") and b"OpusHead" in data:
        return "opus"
    if data.startswith(b"fLaC"):
        return "flac"
    if data.startswith(b"RIFF") and data[8:12] == b"WAVE":
        return "wav"
    if data.startswith(b"ID3"):
        return "mp3"
    if mime in ("audio/pcm", "audio/x-pcm") and not data.lstrip().startswith((b"{", b"[", b"<", b"OggS")):
        return "pcm"
    if len(data) >= 7 and data[0] == 255 and data[1] & 0xE0 == 0xE0:
        frame_bytes = (data[3] & 3) << 11 | data[4] << 3 | data[5] >> 5
        if data[1] & 0xF6 == 0xF0 and (data[2] >> 2 & 15) <= 12 and frame_bytes >= 7:
            return "aac"
        if (data[1] & 0x06 == 0x02 and data[1] & 0x18 != 0x08
                and data[2] >> 4 not in (0, 15) and data[2] & 0x0C != 0x0C):
            return "mp3"
    if (mime == "application/octet-stream" and len(data) >= 16
            and not data.lstrip().startswith((b"{", b"[", b"<", b"OggS"))):
        return "pcm"
    return "unknown"


class Delivery:
    """Estimate buffer starvation from complete frames, independent of HTTP chunk sizes."""
    def __init__(self, buffer_ms):
        self.buffer_ms = buffer_ms
        self.first_ms = self.last_ms = self.ready_ms = None
        self.bytes = self.reads = 0
        self.stalls = self.stall_ms = 0
        self.max_gap_ms = 0

    def add(self, ms, size):
        if self.first_ms is None:
            self.first_ms = ms
        else:
            self.max_gap_ms = max(self.max_gap_ms, ms - self.last_ms)
        self.last_ms = ms
        before = self.bytes // (60 * BYTES_PER_MS)
        self.bytes += size
        self.reads += 1
        after = self.bytes // (60 * BYTES_PER_MS)
        if self.ready_ms is None:
            if after * 60 >= self.buffer_ms:
                self.ready_ms = ms
        elif after > before:
            self.check_deadline(ms, before)

    def check_deadline(self, ms, frames):
        missed = ms - (self.ready_ms + frames * 60 + self.stall_ms)
        if missed > 0:
            self.stalls += 1
            self.stall_ms += missed

    def summary(self, requested, observed):
        valid = observed == requested and self.bytes > 0
        result = {"requested": requested, "observed": observed, "bytes": self.bytes, "reads": self.reads,
                  "first_byte_ms": self.first_ms, "last_byte_ms": self.last_ms, "max_read_gap_ms": self.max_gap_ms}
        if observed == "pcm":
            valid = valid and self.bytes % 2 == 0
            if self.ready_ms is not None and self.bytes % (60 * BYTES_PER_MS):
                self.check_deadline(self.last_ms, self.bytes // (60 * BYTES_PER_MS))
            ready = self.ready_ms if self.ready_ms is not None else self.last_ms
            result.update(assumed_pcm_rate_hz=24000, audio_ms=round(self.bytes / BYTES_PER_MS, 2),
                          buffer_ms=self.buffer_ms, playback_ready_ms=ready,
                          ready_before_end=ready is not None and ready < self.last_ms,
                          predicted_stalls=self.stalls, predicted_stall_ms=self.stall_ms)
        return {**result, "passed": valid}


def fixture(name, buffer_ms):
    delivery = Delivery(buffer_ms)
    if name == "buffered":
        delivery.add(1200, 1200 * BYTES_PER_MS)
    else:
        for index in range(20):
            delay = 400 if name == "stalled" and index >= 6 else 0
            delivery.add(100 + index * 45 + delay, 60 * BYTES_PER_MS)
    return delivery.summary("pcm", "pcm")


def request(args, endpoint, context, requested):
    headers = {"Content-Type": "application/json"}
    if args.api_key_env is not None:
        if not re.fullmatch(r"[a-zA-Z_][a-zA-Z0-9_]*", args.api_key_env) or args.api_key_env not in os.environ:
            raise CommandError("Supply the name of a provisioned speech API variable.")
        headers["Authorization"] = "Bearer " + os.environ[args.api_key_env]
    payload = json.dumps({"input": "\n\n".join([TEXT] * args.paragraphs), "model": args.model, "voice": args.voice,
                          "response_format": requested, "stream_format": "audio"}).encode()
    connection = http.client.HTTPSConnection(endpoint.hostname, endpoint.port, context=context, timeout=30)
    delivery = Delivery(args.buffer_ms)
    prefix = b""
    start = time.monotonic()
    try:
        connection.request("POST", endpoint.path, body=payload, headers=headers)
        response = connection.getresponse()
        if response.status != 200:
            return {"requested": requested, "passed": False, "http_status": response.status}
        mime = response.getheader("Content-Type", "").partition(";")[0].strip().lower()
        expected = response.length
        while chunk := response.read1(8192):
            elapsed = int((time.monotonic() - start) * 1000)
            if elapsed > 180000 or delivery.bytes + len(chunk) > 64 * 1024 * 1024:
                raise CommandError("Speech probe exceeded its response size or time budget.")
            if len(prefix) < 128:
                prefix += chunk[:128 - len(prefix)]
            delivery.add(elapsed, len(chunk))
        observed = codec(prefix, mime)
        result = delivery.summary(requested, observed)
        result["format_evidence"] = ("unrecognized" if observed == "unknown" else
                                     "assumed_raw" if observed == "pcm" and mime == "application/octet-stream" else
                                     "content_type" if observed == "pcm" else "header_signature")
        if expected is not None and delivery.bytes != expected:
            result.update(passed=False, incomplete=True)
        return result
    except (OSError, ValueError, http.client.HTTPException):
        # Never pass request headers, payloads, response bodies or server names to diagnostics.
        return {"requested": requested, "passed": False, "error": "HTTPS request or stream failed."}
    finally:
        connection.close()


def probe(args):
    if args.fixture:
        if args.format != ["pcm"] or args.ca_file or args.api_key_env is not None or args.paragraphs != 1:
            raise CommandError("Offline fixtures use fixed PCM timing. Network options require --url.")
        return {"source": "synthetic", "fixture": args.fixture, **fixture(args.fixture, args.buffer_ms)}
    endpoint = urlsplit(args.url)
    if (endpoint.scheme != "https" or not endpoint.hostname or endpoint.username is not None
            or endpoint.password is not None or endpoint.query or endpoint.fragment
            or not endpoint.path.endswith("/audio/speech")):
        raise CommandError("Use the full HTTPS /audio/speech endpoint without credentials, query or fragment.")
    ca = input_file(args.ca_file, public_certificate=True) if args.ca_file else None
    context = ssl.create_default_context(cafile=str(ca) if ca else None)
    results = [request(args, endpoint, context, fmt) for fmt in dict.fromkeys(args.format)]
    return {"source": "https", "results": results, "passed": all(item["passed"] for item in results)}
