#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate a wake-word dataset or audition local neural voices."""

import argparse
import csv
from difflib import SequenceMatcher
from pathlib import Path
import re
import tempfile
import wave

import numpy as np

from neural_voices import NATIVE_RATE, PREVIEW, RESERVED, VOICES, VoiceBank, save_wav
from record import CLIP, RATE, normalize, prepare, speech_key as key
from train import speech_bounds


def negatives(label, language, extra):
    target = key(label)
    if not target:
        raise ValueError("The phrase needs at least one letter or digit.")
    if any(not key(text) or target in key(text) for text in extra):
        raise ValueError("Each negative phrase must contain speech and exclude the wake phrase.")
    first, _, rest = label.partition(" ")
    corpus = Path(__file__).with_name(f"negatives-{language.split('-')[0]}.txt")
    phrases = [*extra, first, rest, *corpus.read_text(encoding="utf-8").splitlines()]
    return list(dict.fromkeys(text for text in phrases if key(text) and target not in key(text)))


def confusables(label, choices, extra):
    """Spend additional renders on the bare name and likely near matches."""
    first, _, name = label.partition(" ")
    if name not in choices:
        return list(extra)

    def sounds(text):
        # A rough spelling heuristic, used only to prioritize training examples.
        text = key(text).replace("er", "a").translate(str.maketrans("pdtzfsw", "btdsssv"))
        return re.sub("[aeiou]+", "a", text)

    def similarity(phrase):
        word = phrase.partition(" ")[2]
        return sum(SequenceMatcher(None, fn(name), fn(word)).ratio() for fn in (key, sounds))

    near = [p for p in choices if p.startswith(first + " ") and similarity(p) >= 1.1]
    ranked = sorted(near, key=similarity, reverse=True)
    return list(dict.fromkeys([name, *extra, *ranked[:4]]))


def trim_speech(samples):
    """Keep 80 ms of context around audible speech, including soft consonants."""
    if not len(samples) or not np.isfinite(samples).all():
        raise ValueError("Invalid synthesized speech.")
    peak = np.max(np.abs(samples))
    if peak < 0.005:
        raise ValueError("Silent synthesized speech.")
    active = np.flatnonzero(np.abs(samples) > peak * 0.015)
    margin = NATIVE_RATE * 80 // 1000
    return samples[max(0, active[0] - margin):active[-1] + margin + 1] / peak


def make_clip(bank, text, voice, positive, seed, take, rng):
    from scipy.signal import resample_poly

    for attempt in range(6):
        raw = bank.render(voice, text, seed, take, attempt)
        try:
            speech = trim_speech(raw)
        except ValueError:
            continue
        # Anti-alias before downsampling. Only the detector input gets room noise.
        audio = resample_poly(speech, RATE, NATIVE_RATE)
        latest = min(11400, CLIP - len(audio) - 1600)
        if latest < 4800 or len(audio) < RATE // 6:
            continue
        start = rng.integers(4800, latest + 1)
        gain = rng.uniform(0.28, 0.85)
        noise = rng.uniform(12, 65)
        pcm = rng.normal(0, noise, CLIP)
        pcm[start:start + len(audio)] += audio * (32767 * gain / np.max(np.abs(audio)))
        pcm = pcm.clip(-32768, 32767).astype("<i2")
        if positive:
            try:
                speech_bounds(pcm.astype(np.float32))
            except ValueError:
                continue
        return pcm, speech, (attempt, start, gain, noise)
    raise ValueError(f'Could not obtain a clean short clip of "{text}" from {voice}. '
                     "Try a different seed or a shorter phrase.")


def write_preview(path, samples):
    pause = np.zeros(NATIVE_RATE // 4, dtype=np.float32)
    save_wav(path, np.concatenate([np.concatenate((clip * 0.78, pause)) for clip in samples]))


def schedule(label, choices, count, voices, positive):
    for i in range(count):
        take, index = divmod(i, len(voices))
        text = label if positive else choices[(index + take * 7) % len(choices)]
        yield text, voices[index], take


def focus_groups(label, voices, first_positive, first_negative, language, choices, extra):
    """Pair each speaker with the same opening words and a different ending."""
    prefix, _, ending = label.rpartition(" ")
    target = key(label)
    corpus = Path(__file__).with_name(f"alternatives-{language.split('-')[0]}.txt")
    alternatives = [f"{prefix} {word}".strip() for word in corpus.read_text(encoding="utf-8").splitlines()]
    hard = list(dict.fromkeys(p for p in [*extra, *alternatives] if key(p) and target not in key(p)))
    hard = hard or choices
    stride = 5 if len(hard) % 5 else 1
    # A single word must never serve as its own negative example.
    partial = ending if prefix and key(ending) and target not in key(ending) else None
    targets, distractors = [], []
    for i, speaker in enumerate(voices):
        # Child profiles had the most misses, especially with longer pauses.
        count = 4 if speaker.startswith("C") else 2
        targets.extend((label, speaker, first_positive + j) for j in range(count))
        distractors.append((partial or choices[i % len(choices)], speaker, first_negative + 4))
        for j in range(4):
            distractors.append((hard[(i + stride * j) % len(hard)], speaker, first_negative + j))
    yield "focus/positive", targets
    yield "focus/negative", distractors


def plan(label, language, extra, positive, negative):
    choices = negatives(label, language, extra)
    hard = confusables(label, choices, extra)
    # A separate set of synthetic voices speaks both classes during evaluation.
    for group, count, voices in (("positive", positive, VOICES), ("negative", negative, VOICES),
                                 ("evaluation/positive", 120, RESERVED), ("evaluation/negative", 120, RESERVED)):
        yield group, list(schedule(label, choices, count, voices, group.endswith("positive")))
    take = max(2, 1 + (negative - 1) // len(VOICES))
    if hard:
        yield "contrast", [(hard[i % len(hard)], voice, take) for i, voice in enumerate(VOICES)]
    first = max(2, 1 + (positive - 1) // len(VOICES))
    yield from focus_groups(label, VOICES[:min(positive, negative)], first, take + 1, language, choices, extra)


def generate(args):
    label = normalize(args.phrase)
    extra = [normalize(text) for text in args.negative_phrase]
    choices = negatives(label, args.language, extra)
    if not label.isprintable() or len(label.encode()) > 63 or not choices:
        raise ValueError("Use a short printable phrase with at most 63 UTF-8 bytes.")
    for path in (args.data, args.preview, args.cache, args.model_dir):
        if path and any(".env" in p.lower() for p in path.parts):
            raise ValueError("Choose local folders for speech and model files.")
    if args.seed < 0 or min(args.positive, args.negative) < 15:
        raise ValueError("Use a nonnegative seed and at least 15 clips per class.")
    if len(extra) > args.negative:
        raise ValueError("Increase --negative to include all custom negative phrases.")
    bank = VoiceBank(args.language, args.cache, args.model_dir, args.batch_size)
    preview = {}
    if args.preview:
        if args.preview.suffix.lower() != ".wav" or args.preview.exists() or args.preview.is_symlink():
            raise ValueError("Choose a new WAV file for the preview.")
        bank.prefetch([(label, v, 0) for v in PREVIEW], args.seed)
        for voice in PREVIEW:
            rng = np.random.default_rng([args.seed, 0, VOICES.index(voice)])
            _, audio, _ = make_clip(bank, label, voice, True, args.seed, 0, rng)
            preview[voice] = audio
        write_preview(args.preview, list(preview.values()))
        return
    root = args.data
    if root.exists() or root.is_symlink():
        raise ValueError("Choose a new dataset directory. Existing data will not be overwritten.")
    if args.cache.resolve().is_relative_to(root.resolve()):
        raise ValueError("Choose a cache outside the new dataset directory.")
    groups = list(plan(label, args.language, extra, args.positive, args.negative))
    sample_ids = PREVIEW if args.positive >= len(VOICES) else VOICES[:12]
    root.parent.mkdir(parents=True, exist_ok=True)
    # A retry reuses completed renders without publishing a partial dataset.
    with tempfile.TemporaryDirectory(dir=root.parent) as tmp:
        work = Path(tmp) / "data"
        prepare(work, label)
        with (work / "manifest.csv").open("x", encoding="utf-8", newline="") as file:
            rows = csv.writer(file)
            rows.writerow(("file", "text", "seed", "voice", "take", "attempt", "start_sample", "gain", "noise_rms"))
            for group_id, (group, jobs) in enumerate(groups):
                folder = work / group
                folder.mkdir(parents=True, exist_ok=True)
                positive = folder.name == "positive"
                count = len(jobs)
                bank.prefetch(jobs, args.seed)
                for i, (text, voice, take) in enumerate(jobs):
                    if i % 16 == 0:
                        print(f"Generating {group} ({i + 1}/{count})", flush=True)
                    rng = np.random.default_rng([args.seed, group_id, i])
                    pcm, audio, params = make_clip(bank, text, voice, positive, args.seed, take, rng)
                    if group_id == 0 and voice in sample_ids and take == 0:
                        preview[voice] = audio
                    path = folder / f"synth-{i + 1:04}.wav"
                    with wave.open(str(path), "wb") as wav:
                        wav.setparams((1, 2, RATE, 0, "NONE", ""))
                        wav.writeframes(pcm.tobytes())
                    rows.writerow((path.relative_to(work).as_posix(), text, args.seed, voice, take, *params))
        write_preview(work / "preview.wav", [preview[v] for v in sample_ids])
        work.rename(root)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.ArgumentDefaultsHelpFormatter)
    parser.add_argument("phrase", help='Phrase to synthesize, e.g. "Hey Nova"')
    output = parser.add_mutually_exclusive_group(required=True)
    output.add_argument("--data", type=Path, help="New dataset directory")
    output.add_argument("--preview", type=Path, help="Only render a clean 48 kHz WAV of 12 selected voices")
    parser.add_argument("--language", choices=("de", "en", "en-us"), default="de", help="Pronunciation and speech corpus")
    parser.add_argument("--model-dir", type=Path, help="Existing local VoxCPM2 checkpoint for offline use")
    parser.add_argument("--cache", type=Path, default=Path(".private/voice-cache"), help="Local voice and clip cache")
    parser.add_argument("--batch-size", type=int, default=16, choices=(1, 2, 4, 8, 16), help="Lower for smaller GPUs")
    parser.add_argument("--positive", type=int, default=600, help="Target clip count")
    parser.add_argument("--negative", type=int, default=600, help="Negative clip count")
    parser.add_argument("--negative-phrase", action="append", default=[], help="Extra confusable phrase. Repeat as needed")
    parser.add_argument("--seed", type=int, default=821, help="Seed for clip variations")
    args = parser.parse_args(argv)
    try:
        generate(args)
    except ValueError as exc:
        parser.error(str(exc))
    except ImportError:
        parser.error("Install the neural speech dependencies from the wake-word guide.")
    except (OSError, RuntimeError):
        parser.error("Check the VoxCPM2 download, CUDA memory, file permissions and free space. "
                     "You can retry with the same cache.")
    if args.preview:
        print(f"Saved {args.preview}. Voice order: {', '.join(PREVIEW)}.")
    else:
        print(f"Dataset ready. Preview saved to {args.data / 'preview.wav'}.")


if __name__ == "__main__":
    main()
