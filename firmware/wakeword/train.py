#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fit and validate a personal, offline StackChan wake-word network."""

import argparse
import hashlib
import os
from pathlib import Path
import struct
import tempfile
import wave
import zlib

import numpy as np

if __package__:
    from .record import CLIP, sample_paths
    from .validation import problems
else:
    from record import CLIP, sample_paths
    from validation import problems

# Both formats share the audio frontend. Keep in sync with hal/local_wake.cpp.
RATE, FRAME, HOP = 16000, 256, 2
STEPS, POOL, BANDS = 24, 4, 16
FRAMES = STEPS * POOL
UNITS, GAMMA = 48, 5.0
EDGES = [1, 3, 5, 7, 10, 13, 17, 21, 26, 32, 39, 47, 56, 66, 78, 92, 108, 126]
HEADER = struct.Struct("<8s64sf")
MAGIC = b"SCWAKE01"


def filterbank():
    bins = np.arange(FRAME // 2 + 1)
    filters = []
    for a, b, c in zip(EDGES, EDGES[1:], EDGES[2:]):
        triangle = np.maximum(0, np.minimum((bins - a) / (b - a), (c - bins) / (c - b)))
        filters.append(triangle / triangle.sum())
    return np.array(filters).T


FILTERS = filterbank()


def speech_gain(energy):
    """Power multipliers for clean replay, matching local_wake::SpeechLevel."""
    floor, gain, hold = 400.0, 1.0, 0
    result = np.empty(max(len(energy) - 11, 0))
    for i in range(len(result)):
        window = energy[i:i+12]
        current = window[0]
        gate = max(60**2, 9 * floor)
        floor += (0.1 if current < floor else 0.01) * (min(current, 3 * floor) - floor)
        floor = max(25.0, floor)
        peak = window.max()
        if np.count_nonzero(window > gate) >= 3:
            if not hold:
                gain = min(256.0, max(1.0, 3200**2 / peak))
            hold = 20
        elif hold:
            hold -= 1
            if not hold:
                gain = 1.0
        if hold and peak * gain > 6400**2:
            gain = max(1.0, 6400**2 / peak)
        result[i] = gain
    return result


def spectrum(pcm, normalize=False):
    frames = pcm[:len(pcm) // FRAME * FRAME].reshape(-1, FRAME)
    power = np.abs(np.fft.rfft(frames * np.hamming(FRAME))) ** 2
    if normalize:
        gain = speech_gain(power[:, 2:64].sum(axis=1) / 12972.0)
        power = power[:len(gain)] * gain[:, None]
    log_energy = np.log(40000.0 + power @ FILTERS)
    return log_energy - 0.8 * log_energy.mean(axis=1, keepdims=True)


def features(frames):
    # Pool 64 ms at a time, subtract each band's stationary component, normalize gain.
    pooled = frames.reshape(-1, STEPS, POOL, BANDS).mean(axis=2)
    x = (pooled - pooled.mean(axis=1, keepdims=True)).reshape(-1, STEPS * BANDS)
    return x / np.maximum(4.0, np.linalg.norm(x, axis=1, keepdims=True))


def windows(pcm, startup=True):
    frames = spectrum(pcm)
    # Seed history with the first 64 ms of room tone. The first decision
    # follows 320 ms of real audio, even immediately after re-arming.
    if startup:
        frames = np.concatenate((np.tile(frames[:POOL], ((FRAMES - 20) // POOL, 1)), frames))
    chunks = np.lib.stride_tricks.sliding_window_view(frames, FRAMES, axis=0)
    return features(chunks[::HOP].transpose(0, 2, 1))


def read_wav(path):
    with wave.open(str(path), "rb") as wav:
        if (wav.getframerate(), wav.getnchannels(), wav.getsampwidth()) != (RATE, 1, 2):
            raise ValueError(f"{path.name} must be a 16 kHz mono PCM16 recording.")
        count = wav.getnframes()
        if not (FRAMES + HOP) * FRAME <= count <= 120 * RATE:
            raise ValueError(f"{path.name} must be 1.6 to 120 seconds long.")
        pcm = np.frombuffer(wav.readframes(count), dtype="<i2")
        if len(pcm) != count:
            raise ValueError(f"{path.name} is incomplete.")
        return pcm.astype(np.float32)


def speech_bounds(pcm):
    frames = pcm[:len(pcm) // FRAME * FRAME].reshape(-1, FRAME)
    rms = np.sqrt(np.mean(frames ** 2, axis=1))
    floor = np.percentile(rms, 10)
    active = np.flatnonzero(rms > max(60, floor * 3, rms.max() * 0.065))
    if not len(active):
        raise ValueError("No clear speech detected.")
    start, end = int(active[0]), int(active[-1] + 1)
    if not 19 <= end - start <= 88 or start < 4 or end + 4 > len(frames):
        raise ValueError("Say the phrase once in 0.3 to 1.4 seconds, with a short pause before and after.")
    return start, end


def wav_files(folder):
    if folder.is_symlink():
        raise ValueError("Choose local folders for recordings.")
    return [p for p in sorted(folder.glob("*.wav"))
            if ".env" not in p.name.lower() and not p.is_symlink()]


def load_data(root, rng):
    marker = root / "label.txt"
    if marker.is_symlink() or any(".env" in part.lower() for part in root.parts):
        raise ValueError("Choose a local folder for recordings.")
    label = marker.read_text(encoding="utf-8").strip()
    if not label.isprintable() or not 1 <= len(label.encode()) <= 63:
        raise ValueError("Use a printable wake phrase between 1 and 63 UTF-8 bytes long.")
    # Split by original recording, before making any augmented examples.
    groups = []
    seen = set()
    for kind in ("positive", "negative"):
        clips = []
        for path in wav_files(root / kind):
            try:
                pcm = read_wav(path)
                if kind == "positive":
                    speech_bounds(pcm)
            except ValueError as exc:
                raise ValueError(f"{kind}/{path.name} - {exc}") from exc
            fingerprint = hashlib.sha256(pcm).digest()
            if fingerprint in seen:
                raise ValueError(f"Duplicate recording in {kind}/{path.name}. Record a new clip.")
            seen.add(fingerprint)
            clips.append(pcm)
        if len(clips) < 15:
            raise ValueError(f"At least 15 distinct WAV files are required in {kind}/.")
        rng.shuffle(clips)
        size = len(clips) // 5
        groups.append((clips[2 * size:], clips[:size], clips[size:2 * size]))
    # Additional speaker-matched examples are for fitting only. Adding them
    # must leave all calibration and test assignments unchanged.
    for kind, group in (("contrast", 1), ("focus/positive", 0), ("focus/negative", 1)):
        for path in wav_files(root / kind):
            pcm = read_wav(path)
            if group == 0:
                speech_bounds(pcm)
            fingerprint = hashlib.sha256(pcm).digest()
            if fingerprint in seen:
                raise ValueError(f"Duplicate recording in {kind}/{path.name}.")
            seen.add(fingerprint)
            groups[group][0].append(pcm)
    return label, tuple(zip(*groups))


def load_samples(folder, label, splits, evaluation):
    """Keep personal examples out of all validation and threshold selection."""
    paths = sample_paths(folder, label)
    seen = {hashlib.sha256(pcm).digest() for split in splits for group in split for pcm in group}
    for kind in ("positive", "negative"):
        for path in wav_files(evaluation / kind):
            seen.add(hashlib.sha256(read_wav(path)).digest())
    personal = ([], [])
    for i, group in enumerate(paths):
        for path in group:
            pcm = read_wav(path)
            if len(pcm) != CLIP:
                raise ValueError("Personal samples must be 2.4 seconds long.")
            if i == 0:
                speech_bounds(pcm)
            fingerprint = hashlib.sha256(pcm).digest()
            if fingerprint in seen:
                raise ValueError("Duplicate recording in personal samples or the base dataset.")
            seen.add(fingerprint)
            personal[i].append(pcm)
    return personal


def examples(positives, negatives, rng):
    targets = []
    others = []
    for clip in positives:
        start, end = speech_bounds(clip)
        # Train on the whole phrase ending near the right edge of a sliding window.
        for i in range(32):
            speed = 1 if i < 4 else rng.uniform(0.90, 1.10)
            tail = rng.integers(2, 10) if i >= 4 else 3 + i * 2
            positions = end * FRAME + (np.arange(-FRAMES * FRAME, 0) + tail * FRAME) * speed
            # Use the surrounding room tone, including when a short clip needs more lead-in.
            x = np.interp(positions, np.arange(len(clip)), clip)
            before = positions < 0
            x[before] = np.resize(clip[:start * FRAME], before.sum())
            after = positions >= len(clip)
            x[after] = np.resize(clip[end * FRAME:], after.sum())
            if i >= 4:
                x *= rng.uniform(0.4, 1.5)
                # Vary room reflections and background level for other mic positions.
                if i % 2:
                    delay = rng.integers(80, 1100)
                    x[delay:] += rng.uniform(0.1, 0.45) * x[:-delay]
                x += rng.normal(0, np.std(x) * rng.uniform(0.005, 0.22), len(x))
            targets.append(features(spectrum(x)))
        # The beginning alone (e.g. "Hey") must not trigger the detector.
        prefix = clip[:(start + (end - start) * 2 // 3) * FRAME]
        others.append(windows(np.pad(prefix, (0, RATE // 4))))
    for clip in negatives:
        others.append(windows(clip))
    return np.vstack(targets), np.vstack(others)


def centers(x, count, rng):
    # Spherical k-means on unit-length spectrograms.
    c = x[rng.choice(len(x), count, replace=False)].copy()
    for _ in range(8):
        cluster = np.argmax(x @ c.T, axis=1)
        for i in range(count):
            members = x[cluster == i]
            if len(members):
                mean = members.mean(axis=0)
                c[i] = mean / max(np.linalg.norm(mean), 1e-8)
    return c


def activation(x, prototypes):
    # Gaussian radial basis functions on normalized input. Unfamiliar sounds
    # activate few units, unlike a classifier with a free output bias.
    return np.exp(GAMMA * (x @ prototypes.T - 1))


def fit(positives, negatives, rng):
    pos, neg = examples(positives, negatives, rng)
    positive_centers = centers(pos, 32, rng)
    # Concentrate the remaining units on the most confusing negative windows.
    similarity = (neg @ positive_centers.T).max(axis=1)
    hard = neg[np.argsort(similarity)[-max(64, len(neg) // 5):]]
    prototypes = np.vstack((positive_centers, centers(hard, 16, rng))).astype("<f4")
    yes, no = activation(pos, prototypes), activation(neg, prototypes)
    # Ridge regression for the output layer, balancing the two classes.
    gram = yes.T @ yes + no.T @ no * (len(yes) / len(no)) + 0.05 * np.eye(UNITS)
    weights = np.linalg.solve(gram, yes.sum(axis=0)).astype("<f4")
    return prototypes, weights


CNN_MAGIC = b"SCWAKE02"
CNN_PARAMS = 18081
CAPACITY = UNITS * (STEPS * BANDS + 1)


class Temporal:
    """NumPy reference for the streaming convolutions in local_wake.cpp."""

    def __init__(self, values):
        if (len(values) != CAPACITY or not np.all(np.abs(values) <= 100)
                or np.any(values[CNN_PARAMS:] != 0)):
            raise ValueError("Invalid temporal wake model.")
        self.values = values
        self.layers = []
        offset = 0
        for channels in (16, 32, 32, 32):
            end = offset + 32 * channels * 5
            self.layers.append((values[offset:end].reshape(32, -1), values[end:end + 32]))
            offset = end + 32
        self.output = values[offset:offset + 32]
        self.bias = values[offset + 32]

    def scores(self, clip, startup=True, normalize=False):
        frames = (spectrum(clip, normalize).astype(np.float32) - 2.2) * 0.5
        if len(frames) < (12 if startup else 76):
            return np.array([], dtype=np.float32)
        if startup:
            frames = np.pad(frames, ((64, 0), (0, 0)), mode="edge")
        for i, (weights, bias) in enumerate(self.layers):
            taps = np.lib.stride_tricks.sliding_window_view(frames, 5, axis=0)
            frames = np.maximum(0, taps.reshape(len(taps), -1) @ weights.T + bias)
            if i < 3:
                n = len(frames) // 2
                frames = np.maximum(frames[:2*n:2], frames[1:2*n:2])
        return frames @ self.output + self.bias


def cnn_pools(training, personal):
    # Keep all 32 targets before the 32 distractors, as required by the loss.
    # Avoid repeating the same take eight times per batch in small libraries.
    # Ramp up to a quarter of each class as the user adds more varied takes.
    for positive, base, extra in zip((True, False), training, personal):
        count = min(8, (len(extra) + 3) // 4)
        yield base, positive, 32 - count
        if extra:
            yield extra, positive, count


def level_for_training(pcm):
    """Make a second view of quiet speech while retaining the original mic level."""
    peak = float(np.max(np.abs(pcm)))
    if peak < 400 or peak >= 12000:
        return pcm
    return pcm * min(16.0, 12000.0 / peak)


def refresh_batch_norm(net, batch, steps=60):
    """Re-estimate inference statistics on the averaged weights, with dropout off."""
    import torch

    net.eval()
    for module in net.modules():
        if isinstance(module, torch.nn.BatchNorm1d):
            module.reset_running_stats()
            module.momentum = None
            module.train()
    with torch.no_grad():
        for _ in range(steps):
            net(batch())
    net.eval()


def fit_temporal(positives, negatives, personal=((), ())):
    """Learn a small temporal convolution network using clip-level labels."""
    import torch
    from torch import nn

    torch.manual_seed(42)
    device = "cuda" if torch.cuda.is_available() else "cpu"
    torch.set_num_threads(3)
    rng = np.random.default_rng(42)

    def room_audio(samples):
        # Mix a few early reflections and a diffuse tail into a quieter copy.
        # Apply this only to training clips, before computing the spectrum.
        size = RATE // 2
        decay = rng.uniform(0.16, 0.46) * RATE
        impulse = rng.normal(size=size) * np.exp(-6.908 * np.arange(size) / decay)
        impulse[:160] = 0
        impulse *= rng.uniform(0.15, 0.55) / np.linalg.norm(impulse)
        delays = rng.choice(np.arange(90, 1200), size=4, replace=False)
        impulse[delays] += rng.normal(0, 0.13, 4)
        impulse[0] = 1
        length = 1 << (len(samples) + size - 2).bit_length()
        result = np.fft.irfft(np.fft.rfft(samples, length) * np.fft.rfft(impulse, length), length)
        result = result[:len(samples)] * rng.uniform(0.2, 0.95)
        return result + rng.normal(0, rng.uniform(5, 65), len(samples))

    def inputs(clips, positive, personal=False):
        examples = []
        length = CLIP
        for clip in clips:
            if len(clip) > length and positive:
                _, end = speech_bounds(clip)
                start = max(0, end * FRAME - length + RATE // 5)
                clip = clip[start:start + length]
            for i in range(0, len(clip), length):
                part = clip[i:i + length]
                part = np.pad(part, (0, length - len(part)), mode="edge")
                examples.append(spectrum(part))
                # With a quiet USB mic, adding room noise before matching levels
                # can bury the entire phrase. Keep the clean take at both levels.
                matched = level_for_training(part) if personal else part
                if matched is not part:
                    examples.append(spectrum(matched))
                examples.append(spectrum(room_audio(matched)))
        data = torch.tensor(np.stack(examples), dtype=torch.float32).transpose(1, 2)
        return nn.functional.pad((data - 2.2) * 0.5, (64, 0), mode="replicate").to(device)

    # Keep the base room augmentation identical when personal clips are added.
    base = (inputs(positives, True), inputs(negatives, False))
    pools = [(data if isinstance(data, torch.Tensor) else inputs(data, positive, True), count)
             for data, positive, count in cnn_pools(base, personal)]

    def batch():
        return torch.cat([group[torch.randint(len(group), (count,))] for group, count in pools])

    layers = []
    for i, channels in enumerate((16, 32, 32, 32)):
        layers.extend([nn.Conv1d(channels, 32, 5, bias=False), nn.BatchNorm1d(32), nn.ReLU()])
        if i < 3:
            layers.extend([nn.MaxPool1d(2), nn.Dropout(0.08)])
    layers.append(nn.Conv1d(32, 1, 1))
    net = nn.Sequential(*layers).to(device)
    optimizer = torch.optim.AdamW(net.parameters(), lr=0.004)
    steps = 3600
    schedule = torch.optim.lr_scheduler.OneCycleLR(optimizer, max_lr=0.005, total_steps=steps, pct_start=0.1)
    centers = torch.tensor(EDGES[1:-1], dtype=torch.float32, device=device)
    average = torch.optim.swa_utils.AveragedModel(net)
    for step in range(steps):
        # Balance targets and distractors. Vary mic frequency response
        # and timing while keeping every original in its own split.
        x = batch()
        x = x + torch.randn(64, 16, 1, device=device) * 0.10 + torch.randn_like(x) * 0.08
        # Independently vary speaking rate and formant frequencies.
        scale = 1 + torch.randn(64, 1, device=device) * 0.1
        shifts = torch.randn(64, 1, device=device) * 10
        times = (torch.arange(x.shape[-1], device=device) - 137) * scale + 137 + shifts
        # Scale the FFT bin frequencies, then map them back to fractional band indices.
        ratio = (torch.rand(64, 1, device=device) * 2 - 1) * 0.12
        mapped = centers * ratio.exp()
        high = torch.searchsorted(centers, mapped).clamp(1, 15)
        low = high - 1
        freqs = low + (mapped - centers[low]) / (centers[high] - centers[low])
        grid = torch.stack(((times[:, None, :] * (2 / (x.shape[-1] - 1)) - 1).expand(-1, 16, -1),
                            (freqs[:, :, None] * (2 / 15) - 1).expand(-1, -1, x.shape[-1])), -1)
        x = nn.functional.grid_sample(x.unsqueeze(1), grid, align_corners=True, padding_mode="border")[:, 0]
        logits = net(x)[:, 0]
        # The device requires two adjacent hits anywhere in the stream.
        best = torch.minimum(logits[:, :-1], logits[:, 1:]).max(1)[0]
        # Penalize uncertain decisions on both sides of the wake threshold.
        loss = (nn.functional.softplus(2.0 - best[:32]).mean()
                + nn.functional.softplus(best[32:] + 1.0).mean())
        optimizer.zero_grad()
        loss.backward()
        optimizer.step()
        schedule.step()
        if step >= steps // 2 and step % 8 == 0:
            average.update_parameters(net)

    # Refresh the averaged model's batch statistics on unwarped training data.
    net = average.module
    refresh_batch_norm(net, batch)

    # Fold batch normalization into each convolution before exporting.
    params = []
    for index in (0, 5, 10, 15):
        layer = nn.utils.fusion.fuse_conv_bn_eval(net[index], net[index + 1])
        params.extend((layer.weight, layer.bias))
    params.extend((net[-1].weight, net[-1].bias))
    values = np.concatenate([p.detach().cpu().numpy().ravel() for p in params]).astype("<f4")
    return Temporal(np.pad(values, (0, CAPACITY - len(values))))


def peak(clip, network, startup=True, normalize=False):
    if isinstance(network, Temporal):
        scores = network.scores(clip, startup, normalize)
    else:
        prototypes, weights = network
        scores = activation(windows(clip, startup), prototypes) @ weights
    # Require two adjacent hits, just like the streaming firmware.
    return np.minimum(scores[:-1], scores[1:]).max(initial=-np.inf)


def measure(split, network, normalize=False):
    return tuple(np.array([peak(clip, network, normalize=normalize) for clip in clips]) for clips in split)


def clean_cutoff(network, threshold):
    """First-stage cutoff for clean firmware replay with transcription."""
    return max(0.05, threshold - 1.0) if isinstance(network, Temporal) else threshold


def report(title, scores, threshold, transcription_check=False):
    yes, no = scores
    hits, false = int((yes >= threshold).sum()), int((no >= threshold).sum())
    print(f"{title}  {hits}/{len(yes)} target clips detected, {false}/{len(no)} false triggers.")
    return not any(problems(hits, len(yes), false, len(no), transcription_check))


def evaluate_voices(folder, network, threshold, transcription_check=False):
    # These speakers play no part in fitting the network or choosing its threshold.
    scores = []
    for kind in ("positive", "negative"):
        paths = wav_files(folder / kind)
        if not paths:
            raise ValueError(f"No test clips found in evaluation/{kind}/.")
        values = np.array([peak(read_wav(p), network, normalize=transcription_check) for p in paths])
        scores.append(values)
        errors = (values >= threshold) != (kind == "positive")
        for i in np.flatnonzero(errors)[:5]:
            print(f"Check evaluation/{kind}/{paths[i].name} in manifest.csv (score {values[i]:.4f}).")
    return report("Reserved speakers", scores, threshold, transcription_check)


def serialize(label, network, threshold):
    if isinstance(network, Temporal):
        if not 0.05 <= threshold <= 64:
            raise ValueError("Temporal model threshold is out of range.")
        data = HEADER.pack(CNN_MAGIC, label.encode(), threshold) + network.values.tobytes()
        return data + struct.pack("<I", zlib.crc32(data))
    prototypes, weights = network
    if not 0.05 <= threshold <= 4 or not np.all(np.abs(weights) <= 100):
        raise ValueError("Model parameters are out of range.")
    data = HEADER.pack(MAGIC, label.encode(), threshold) + prototypes.tobytes() + weights.tobytes()
    return data + struct.pack("<I", zlib.crc32(data))


def train(root, threshold=None, detector="auto", samples=None, transcription_check=False):
    rng = np.random.default_rng(42)
    label, splits = load_data(root, rng)
    training, calibration, test = splits
    personal = ([], [])
    if samples is not None:
        personal = load_samples(samples, label, splits, root / "evaluation")
        print(f"Mixing {len(personal[0])} positive and {len(personal[1])} negative personal clips.", flush=True)
    temporal = detector == "cnn" or (detector == "auto" and (root / "manifest.csv").is_file())
    if temporal:
        network = fit_temporal(*training, personal)
    else:
        network = fit(training[0] + personal[0], training[1] + personal[1], rng)
    scores = measure(calibration, network)
    if threshold is None:
        # A low-scoring batch of distractors must not lower the logit cutoff
        # too far. Near matches can sound very close with another speaker.
        low = max(3.5, scores[1].max() + 0.25) if temporal else max(0.15, scores[1].max() + 0.04)
        # Keep some headroom for quiet or slow speech while preserving the negative margin.
        fraction = 0.35 if temporal else 0.5
        threshold = low + fraction * max(0, np.percentile(scores[0], 20) - low)
    threshold = float(np.float32(threshold))
    print(f'"{label}"  threshold {threshold:.4f}')
    # Detector::feed uses a lower clean-audio cutoff before transcription.
    # The binary stores the original threshold. Never apply the offset twice.
    candidate = clean_cutoff(network, threshold) if transcription_check else threshold
    if temporal and transcription_check:
        scores = measure(calibration, network, normalize=True)
    passed = report("Calibration", scores, candidate, transcription_check)
    passed &= report("Held-out test", measure(test, network, transcription_check), candidate, transcription_check)
    if (root / "evaluation").exists():
        passed &= evaluate_voices(root / "evaluation", network, candidate, transcription_check)
    if not passed:
        raise ValueError("Detection checks failed. Add more recordings of the phrase and similar-sounding alternatives.")
    return serialize(label, network, threshold)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data", type=Path, required=True, help="Folder from record.py or synthesize.py")
    parser.add_argument("--samples", type=Path, help="Mix personal samples for this phrase into training only")
    parser.add_argument("--output", type=Path, help="Model path, defaults to <data>/wake.bin")
    parser.add_argument("--threshold", type=float, help="Override the automatic detection threshold")
    parser.add_argument("--transcription-check", action="store_true",
                        help="Check first-stage candidates for firmware that confirms them via transcription")
    parser.add_argument("--detector", choices=("auto", "cnn", "rbf"), default="auto",
                        help="Default to CNN for neural speech and RBF for recordings alone")
    args = parser.parse_args()
    out = args.output or args.data / "wake.bin"
    if out.suffix.lower() != ".bin" or out.is_symlink() or any(".env" in p.lower() for p in out.parts):
        parser.error("Choose a regular .bin output file.")
    try:
        data = train(args.data, args.threshold, args.detector, args.samples, args.transcription_check)
        tmp = tempfile.NamedTemporaryFile(dir=out.parent, delete=False)
        path = Path(tmp.name)
        try:
            with tmp:
                tmp.write(data)
            os.replace(path, out)
        finally:
            path.unlink(missing_ok=True)
    except ImportError:
        parser.error("Install PyTorch for CNN training. See the wake-word guide.")
    except (ValueError, OSError, EOFError, wave.Error) as exc:
        parser.error(f"No new model saved. {exc}")
    print(f"Saved {out}.")


if __name__ == "__main__":
    main()
