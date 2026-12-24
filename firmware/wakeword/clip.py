# SPDX-License-Identifier: MIT
"""Prepare a single mono, 16 kHz PCM16 recording for the wake-word trainer."""

from array import array
import math
import statistics
import sys

if __package__:
    from .record import CLIP, RATE, positive_problem
else:
    from record import CLIP, RATE, positive_problem


MAX_BYTES = 30 * RATE * 2
FRAME = 256  # Match train.speech_bounds without requiring NumPy for capture.
CLIP_FRAMES = CLIP // FRAME
PHRASE_LENGTH = "Say the phrase once in 0.3 to 1.4 seconds."


def _levels(pcm):
    samples = array("h", pcm)
    if sys.byteorder != "little":
        samples.byteswap()
    if sum(abs(x) >= 32760 for x in samples) >= 8:
        raise ValueError("The recording clipped. Reduce the microphone gain or move farther away.")
    return [math.sqrt(sum(x * x for x in samples[i:i + FRAME]) / FRAME)
            for i in range(0, len(samples), FRAME)]


def _bounds(levels):
    floor = statistics.quantiles(levels, n=10, method="inclusive")[0]
    threshold = max(60, floor * 3, max(levels) * 0.065)
    active = [i for i, level in enumerate(levels) if level > threshold]
    if not active:
        raise ValueError("No clear speech detected. Move closer to the microphone and try again.")
    start, end = active[0], active[-1] + 1
    if not 19 <= end - start <= 88:
        raise ValueError(PHRASE_LENGTH)
    return start, end


def _window(pcm, start, room=b"\0\0"):
    """Keep the original samples in the window, padding only missing context."""
    first = start * FRAME * 2
    audio = pcm[max(0, first):first + CLIP * 2]
    left = max(0, -first)
    right = CLIP * 2 - left - len(audio)
    padding = room * math.ceil(max(left, right) / len(room))
    return padding[:left] + audio + padding[:right]


def prepare_clip(pcm: bytes, kind: str) -> bytes:
    """Return 2.4 seconds of PCM16LE or raise ValueError with a recording tip."""
    if kind not in ("positive", "negative"):
        raise ValueError("Choose a wake phrase or a non-phrase recording.")
    if not isinstance(pcm, bytes) or not pcm or len(pcm) % 2:
        raise ValueError("Choose an audio clip with complete 16-bit samples.")
    if len(pcm) > MAX_BYTES:
        raise ValueError("Trim the recording to 30 seconds or less.")
    if kind == "positive" and len(pcm) < 2 * RATE * 3 // 10:
        raise ValueError(PHRASE_LENGTH)
    if len(pcm) < RATE // 10 * 2:
        raise ValueError("The clip is too short. Record at least 0.1 seconds.")

    levels = _levels(pcm)
    if kind == "negative":
        # A long import may have several seconds of silence before the sound.
        start = (len(levels) - CLIP_FRAMES) // 2
        if len(levels) > CLIP_FRAMES:
            peak = levels.index(max(levels))
            start = max(0, min(peak - CLIP_FRAMES // 2, len(levels) - CLIP_FRAMES))
        return _window(pcm, start)

    # A tightly trimmed import may contain no room tone to estimate a floor.
    # In that case preserve all the speech and check the padded result below.
    first, end = (0, len(levels)) if len(levels) <= 88 else _bounds(levels)
    room = pcm[:first * FRAME * 2] + pcm[end * FRAME * 2:]
    result = _window(pcm, (first + end - CLIP_FRAMES) // 2, room or b"\0\0")
    problem = positive_problem(result)
    if problem:
        raise ValueError(problem)
    # Check the final window, since changing the pauses changes the noise floor.
    first, end = _bounds(_levels(result))
    if first < 4 or end + 4 > CLIP_FRAMES:
        raise ValueError("Leave a short pause before and after the phrase.")
    return result
