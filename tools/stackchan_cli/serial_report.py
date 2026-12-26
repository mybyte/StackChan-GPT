"""Summarize known StackChan serial events without returning any console text."""

from collections import deque
import re


_COLOR = re.compile(rb"\x1b\[[\d;]*m")
_PREFIX = re.compile(rb"^[DIWEV] (?:\(\d+\) )?")
_BOOT = {
    "healthy": rb"(?:HAL: )?StackChan boot ready: ([0-9a-f]{64})$",
    "reset": rb"rst:0x[0-9a-f]+",
    "bootloader": rb"waiting for download|(?:rst:0x.*)?DOWNLOAD_BOOT",
    "panic": rb"Guru Meditation|(?:Core\s+\d+ )?panic'ed|Brownout detector was triggered|assert failed",
    "sd_mounted": rb"(?:M5Stack-StackChan-Board: )?SD card mounted",
    "wake_model_bundled": rb"LocalWake: Loaded bundled wake model",
    "wake_model_sd": rb"LocalWake: Loaded personal wake word from microSD",
    "wake_model_sd_matches": rb"LocalWake: Card model matches bundled wake model",
    "wake_model_error": rb"LocalWake: (?:Invalid bundled wake model|Could not load wake\.bin|Insufficient memory)",
    "standby": rb"StateMachine: State: [a-z_]+ -> idle",
    "listening": rb"StateMachine: State: [a-z_]+ -> listening",
    "https_started": rb"httpd_ssl: (?:Starting server|Server listening|Server started)",
    "portal_error": rb"Admin: (?:Failed to start HTTPS portal|Could not initialize device identity)",
}
_WAKE = {
    "wake_detected": rb"Application: Wake word detected:",
    "wake_led_yellow": rb"WakeLED: yellow",
    "wake_led_purple": rb"WakeLED: purple",
    "wake_candidate": rb"OpenaiProtocol: Checking local wake candidate \((\d{1,6}) ms of audio\)",
    "wake_accepted": rb"OpenaiProtocol: Wake word confirmation: accepted",
    "wake_rejected": rb"OpenaiProtocol: Wake word confirmation: rejected",
    "skip_empty": rb"OpenaiProtocol: Wake check skipped: empty audio",
    "skip_unavailable": rb"OpenaiProtocol: Wake check skipped: transcription unavailable",
    "skip_busy": rb"OpenaiProtocol: Wake check skipped: busy",
    "skip_cooldown": rb"OpenaiProtocol: Wake check skipped: cooldown",
    "microphone": rb"WakeMeasure: samples=(\d{1,6}) peak=(\d{1,5}) power=(\d{1,10})$",
    "detector": rb"WakeMeasure: score=(-?\d{1,10}) cutoff=(-?\d{1,10}) filtered=([01]) hit=([01])$",
}
_DIALOGUE = {
    "head_touch": rb"(?:\[I\] )?\[HAL-HeadTouch\] Head touch confirmed$",
    "speaking": rb"StateMachine: State: [a-z_]+ -> speaking",
    "abort": rb"OpenaiProtocol: Abort speaking requested \(reason=(\d)\)",
    "listening_started": rb"OpenaiProtocol: Start listening \(mode=\d+, window=(\d{1,6}) ms\)",
    "listening_stopped": rb"OpenaiProtocol: Stop listening requested",
    "speech_started": rb"OpenaiProtocol: Speech start detected \(rms=(\d{1,5}), thr=(\d{1,5}), afe_vad=([01])\)",
    "speech_timeout": rb"OpenaiProtocol: No speech detected within (\d{1,6}) ms",
    "speech_ended": rb"OpenaiProtocol: End of speech detected",
    "transcription_started": rb"OpenaiProtocol: Uploading (\d{1,9}) PCM samples",
    "transcription_failed": rb"OpenaiProtocol: Whisper transcription failed:",
    "transcription_empty": rb"OpenaiProtocol: Empty transcription;",
    "chat_failed": rb"OpenaiProtocol: Chat completion failed:",
    "speech_failed": rb"OpenaiProtocol: TTS failed:",
    "speech_queued": rb"OpenaiProtocol: First 120 ms of speech queued in (\d{1,9}) ms",
    "speech_received": rb"OpenaiProtocol: Speech stream received: (\d{1,10}) bytes, (\d{1,9}) chunks",
    "network_lost": rb"Application: Closing audio channel due to network disconnection",
    "live_error": rb"OpenaiProtocol: (?:Live WebSocket error|GPT-Live error:)",
}
_FIELDS = {
    "wake_candidate": ("clip_ms",),
    "microphone": ("samples", "peak", "power"),
    "detector": ("score", "cutoff", "filtered", "hit"),
    "abort": ("reason",),
    "listening_started": ("window_ms",),
    "speech_started": ("rms", "threshold", "afe_vad"),
    "speech_timeout": ("timeout_ms",),
    "transcription_started": ("samples",),
    "speech_queued": ("latency_ms",),
    "speech_received": ("bytes", "chunks"),
}


def normalize(line):
    """Strip ESP-IDF severity, timestamp, terminal colors and whitespace."""
    return _PREFIX.sub(b"", _COLOR.sub(b"", line).strip())


class SerialReport:
    def __init__(self, profile, expected=None):
        events = dict(_BOOT)
        if profile in ("wake", "inspect"):
            events.update(_WAKE)
        if profile == "dialogue":
            events.update(_DIALOGUE)
        self.patterns = {label: re.compile(pattern, re.I) for label, pattern in events.items()}
        self.expected = expected
        self.counts = dict.fromkeys(events, 0)
        self.timeline = deque(maxlen=120)
        self.state = "disconnected"
        self.profile = profile
        self.hits = self.samples = 0
        self.max_peak = self.best_margin = None

    def record(self, line, elapsed_ms):
        line = normalize(line)
        for label, pattern in self.patterns.items():
            match = pattern.match(line)
            if not match:
                continue
            self.counts[label] += 1
            entry = {"elapsed_ms": elapsed_ms, "event": label}
            if label == "healthy" and self.expected:
                self.state = "verified" if match[1].decode("ascii").lower() == self.expected else "mismatched"
                entry["matches"] = self.state == "verified"
            elif label in ("reset", "panic", "bootloader"):
                self.state = label
            elif label in _FIELDS:
                entry.update(zip(_FIELDS[label], map(int, match.groups())))
            if label == "microphone":
                self.samples += entry["samples"]
                self.max_peak = max(self.max_peak or 0, entry["peak"])
            elif label == "detector":
                # The firmware emits hundredths and requires two consecutive passes for hit=1.
                margin = (entry["score"] - entry["cutoff"]) / 100
                entry["score"] /= 100
                entry["cutoff"] /= 100
                self.best_margin = margin if self.best_margin is None else max(self.best_margin, margin)
                self.hits += entry["hit"]
            self.timeline.append(entry)

    def diagnostics(self):
        # A successful capture can itself demonstrate a fault, e.g. a rejected wake.
        result = {"profile": self.profile, "events": self.counts, "timeline": list(self.timeline),
                  "omitted_events": sum(self.counts.values()) - len(self.timeline)}
        if self.profile == "wake":
            result.update(microphone_samples=self.samples, peak_pcm=self.max_peak,
                          best_score_margin=self.best_margin, local_hits=self.hits)
        return result
