#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Test a wake model locally without saving recordings."""

import argparse
from pathlib import Path
import struct
import wave
import zlib

import numpy as np

import train


def load_model(path):
    size = train.HEADER.size + train.UNITS * (train.STEPS * train.BANDS + 1) * 4 + 4
    with path.open("rb") as file:
        blob = file.read(size + 1)
    if len(blob) != size or zlib.crc32(blob[:-4]) != struct.unpack("<I", blob[-4:])[0]:
        raise ValueError("The model file is incomplete or corrupt.")
    magic, phrase, threshold = train.HEADER.unpack_from(blob)
    values = np.frombuffer(blob[train.HEADER.size:-4], dtype="<f4")
    if magic == train.CNN_MAGIC and 0.05 <= threshold <= 64:
        network = train.Temporal(values)
    else:
        centers = values[:-train.UNITS].reshape(train.UNITS, -1)
        weights = values[-train.UNITS:]
        if (magic != train.MAGIC or not 0.05 <= threshold <= 4 or
                not np.all(np.abs(weights) <= 100) or not np.all((centers ** 2).sum(axis=1) <= 1.001)):
            raise ValueError("Invalid or incompatible model.")
        network = centers, weights
    label = phrase.partition(b"\0")[0].decode()
    if not label or not label.isprintable() or b"\0" not in phrase:
        raise ValueError("Invalid model label.")
    return label, threshold, network


def listen(network, threshold, device):
    try:
        import sounddevice as sd
    except (ImportError, OSError):
        raise ValueError("Install sounddevice and check PortAudio.") from None
    print("Microphone active. Press Ctrl+C to stop.")
    try:
        with sd.InputStream(samplerate=train.RATE, channels=1, dtype="int16", device=device) as mic:
            while True:
                # After startup, keep the last full window for the next pair of hits.
                # Align every read with the CNN's eight-frame stride.
                frames = train.FRAMES if isinstance(network, train.Temporal) else train.FRAMES + train.HOP
                samples, lost = mic.read(frames * train.FRAME)
                if lost:
                    continue
                pcm = samples[:, 0]
                startup = True
                while True:
                    score = train.peak(pcm, network, startup)
                    print(f"{score:6.3f}  {'DETECTED' if score >= threshold else ''}", flush=True)
                    if score >= threshold:
                        break
                    samples, lost = mic.read(16 * train.FRAME)
                    if lost:
                        print("Audio dropped out. Restarting detection.")
                        break
                    pcm = np.concatenate((pcm[-train.FRAMES * train.FRAME:], samples[:, 0]))
                    startup = False
    except sd.PortAudioError:
        raise ValueError("Microphone unavailable. Check microphone permissions and --device.") from None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", type=Path, help="Path to wake.bin")
    parser.add_argument("--device", type=int, help="Microphone index from python -m sounddevice")
    parser.add_argument("--wav", type=Path, nargs="+", help="Evaluate local WAV files without the microphone")
    args = parser.parse_args()
    try:
        label, threshold, network = load_model(args.model)
        print(f'"{label}"  threshold {threshold:.4f}')
        if args.wav:
            for path in args.wav:
                score = train.peak(train.read_wav(path), network)
                verdict = "detected" if score >= threshold else "no match"
                print(f"{path.name}  {score:.3f}  {verdict}")
        else:
            listen(network, threshold, args.device)
    except KeyboardInterrupt:
        print("Test stopped.")
    except (OSError, EOFError, wave.Error, ValueError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
