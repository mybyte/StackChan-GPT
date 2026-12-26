import argparse
from array import array
from itertools import product
import math
import os
from pathlib import Path
import shutil
import sys
import tempfile
import wave

from common import CommandError, FIRMWARE, excluded, input_file, run


RATE = 16000


def register_commands(modes):
    base = argparse.ArgumentParser(add_help=False)
    base.add_argument("--model", type=Path, required=True)
    base.add_argument("--corpus", type=Path, required=True)
    base.add_argument("--baseline", type=Path, help="Replay a second model under identical conditions")
    base.add_argument("--noise-profile", type=Path, help="Recorded noise as mono 16 kHz PCM16 WAV")
    base.add_argument("--noise-snr-db", type=float, help="Mix at an explicit SNR instead of recorded level")
    base.add_argument("--runner", type=Path, help="An existing host wake replay executable")
    base.add_argument("--continuous", action="store_true", help="Count candidates throughout each clip")
    evaluate = modes.add_parser("eval", parents=[base], help="Replay a held-out corpus through the firmware detector")
    evaluate.add_argument("--parity", action="store_true", help="Compare firmware decisions with the trainer reference")
    evaluate.add_argument("--gate-db", type=int, choices=range(-6, 25), default=0, help="Gate offset in dB")
    evaluate.add_argument("--sensitivity", type=int, default=50, help="Local wake sensitivity from 0 to 100")
    evaluate.set_defaults(handler=evaluate_model)
    sweep = modes.add_parser("sweep", parents=[base], help="Compare combinations of gate and sensitivity")
    sweep.add_argument("--gate-db", type=int, nargs="+", default=[0, 6, 12], metavar="DB",
                       help="One or more offsets in -6..24 (default 0 6 12)")
    sweep.add_argument("--sensitivity", type=int, nargs="+", default=[50, 75], metavar="N",
                       help="One or more values in 0..100 (default 50 75)")
    sweep.set_defaults(handler=sweep_models, parity=False)


def clips(root):
    root = root.resolve()
    if excluded(root) or not root.is_dir():
        raise CommandError("The evaluation corpus directory is unavailable.")
    if (root / "evaluation/positive").is_dir():
        root = root / "evaluation"
    groups = {}
    for role in ("positive", "negative", "confusable", "noise"):
        folder = root / role
        groups[role] = sorted(input_file(path) for path in folder.glob("*.wav")
                              if not excluded(path) and not path.is_symlink())
    if not groups["positive"] or not groups["negative"]:
        raise CommandError("Use a held-out corpus with positive/ and negative/ WAV clips.")
    return groups


def pcm(path):
    try:
        with wave.open(str(input_file(path)), "rb") as wav:
            if (wav.getnchannels(), wav.getsampwidth(), wav.getframerate()) != (1, 2, RATE):
                raise CommandError("Evaluation clips must be mono 16 kHz PCM16 WAV files.")
            if not wav.getnframes() or wav.getnframes() > 5 * 60 * RATE:
                raise CommandError("Evaluation WAV files must be nonempty and at most five minutes each.")
            data = array("h")
            data.frombytes(wav.readframes(wav.getnframes()))
            if len(data) != wav.getnframes():
                raise CommandError("An evaluation WAV file is truncated.")
    except (wave.Error, EOFError):
        raise CommandError("An evaluation clip is not a valid WAV file.") from None
    if sys.byteorder == "big":
        data.byteswap()
    return data


def mix(samples, noise, start, snr):
    scale = 1.0
    selected = [noise[(start + index) % len(noise)] for index in range(len(samples))]
    if snr is not None:
        noise_energy = sum(value * value for value in selected)
        speech_energy = sum(value * value for value in samples)
        if not noise_energy:
            raise CommandError("Cannot set a signal-to-noise ratio from a silent noise recording.")
        scale = math.sqrt(speech_energy / noise_energy) * 10 ** (-snr / 20)
    return array("h", (max(-32768, min(32767, round(speech + scale * background)))
                      for speech, background in zip(samples, selected)))


def runner(directory, existing):
    if existing:
        return input_file(existing)
    compiler = next((path for name in ("c++", "g++", "clang++") if (path := shutil.which(name))), None)
    if not compiler:
        raise CommandError("Use a host C++ compiler, run the command in WSL, or pass --runner.")
    output = directory / ("wake_replay.exe" if os.name == "nt" else "wake_replay")
    run([compiler, "-std=c++17", "-O2", "-I", str(FIRMWARE / "main"),
         str(FIRMWARE / "tests/wake_replay.cpp"), str(FIRMWARE / "main/hal/local_wake.cpp"),
         "-o", str(output)], "Build the host wake replay target", timeout=120)
    return output


def replay(program, model, batch, tuning=None, continuous=False):
    decisions = []
    # Keep below Windows' argument-length limit even with long workspace paths.
    for start in range(0, len(batch), 16):
        paths = batch[start:start + 16]
        options = ["--tuning", str(tuning[0]), str(tuning[1])] if tuning else []
        if continuous:
            options.append("--continuous")
        raw = run([str(program), str(model), *options, *(str(path) for path in paths)],
                  "Firmware wake replay", timeout=180, capture=True)
        output = raw.split(b"\n")[1:]
        if output[-1:] == [b""]:
            output.pop()
        flags = [line.strip() for line in output]
        if len(flags) != len(paths) or any(not flag.isdigit() or len(flag) > 8 or
                                           (not continuous and flag not in (b"0", b"1")) for flag in flags):
            raise CommandError("The firmware replay returned an unexpected number of decisions.")
        decisions.extend(int(flag) for flag in flags)
    return decisions


def reference(model, batch):
    if not (FIRMWARE / "wakeword/train.py").is_file():
        raise CommandError("Reference parity needs the wake-word training checkout.")
    sys.path.insert(0, str(FIRMWARE))
    try:
        from wakeword import train
    except ImportError:
        raise CommandError("Reference parity needs the trainer's NumPy runtime.") from None
    raw = model.read_bytes()
    magic, _, threshold = train.HEADER.unpack_from(raw)
    values = train.np.frombuffer(raw, dtype="<f4", count=train.UNITS * (train.STEPS * train.BANDS + 1),
                                 offset=train.HEADER.size)
    if magic == train.CNN_MAGIC:
        network = train.Temporal(values)
    else:
        network = (values[:-train.UNITS].reshape(train.UNITS, -1), values[-train.UNITS:])
    cutoff = train.clean_cutoff(network, threshold)
    return [bool(train.peak(train.np.fromfile(path, dtype="<i2"), network, normalize=True) >= cutoff)
            for path in batch]


def evaluate_model(args):
    return evaluate_profiles(args, [(args.gate_db, args.sensitivity)])[0]["results"]


def sweep_models(args):
    profiles = list(product(dict.fromkeys(args.gate_db), dict.fromkeys(args.sensitivity)))
    return {"profiles": evaluate_profiles(args, profiles)}


def statistics(decisions, metric, seconds):
    stats = {metric: sum(bool(count) for count in decisions)}
    if seconds:
        stats.update(local_candidates=sum(decisions), candidates_per_hour=round(sum(decisions) * 3600 / seconds, 2))
    return stats


def evaluate_profiles(args, profiles):
    if any(not (-6 <= gate <= 24 and 0 <= sensitivity <= 100) for gate, sensitivity in profiles):
        raise CommandError("Use a gate offset from -6 to 24 and sensitivity from 0 to 100.")
    if args.parity and profiles != [(0, 50)]:
        raise CommandError("Trainer parity compares the neutral firmware profile.")
    model = input_file(args.model)
    baseline = input_file(args.baseline) if args.baseline else None
    noise = pcm(args.noise_profile) if args.noise_profile else None
    if args.noise_snr_db is not None and (noise is None or not -60 <= args.noise_snr_db <= 80):
        raise CommandError("Noise SNR requires --noise-profile and a value between -60 and 80 dB.")
    groups = clips(args.corpus)
    rows = [{"gate_db": g, "sensitivity": s, "results": {}} for g, s in profiles]
    with tempfile.TemporaryDirectory(prefix="stackchan-wake-") as temp:
        directory = Path(temp)
        program = runner(directory, args.runner)
        for scenario in ("clean", "with_noise") if noise else ("clean",):
            for row in rows:
                row["results"][scenario] = {}
            for role, files in groups.items():
                if not files or (scenario == "with_noise" and role == "noise"):
                    continue
                batch = []
                for index, file in enumerate(files):
                    audio = pcm(file)
                    if scenario == "with_noise":
                        audio = mix(audio, noise, index * 7919 % len(noise), args.noise_snr_db)
                    if sys.byteorder == "big":
                        audio.byteswap()
                    out = directory / f"{index}.pcm"
                    out.write_bytes(audio.tobytes())
                    batch.append(out)
                metric = "detections" if role == "positive" else "false_wakes"
                seconds = sum(path.stat().st_size for path in batch) / (RATE * 2) if args.continuous else None
                for profile, row in zip(profiles, rows):
                    tuning = profile if profile != (0, 50) else None
                    decisions = replay(program, model, batch, tuning, args.continuous)
                    stats = {"clips": len(files), **statistics(decisions, metric, seconds)}
                    if seconds:
                        stats["audio_seconds"] = round(seconds, 3)
                    if baseline:
                        previous = replay(program, baseline, batch, tuning, args.continuous)
                        stats.update({"baseline_" + k: v for k, v in statistics(previous, metric, seconds).items()})
                    if args.parity:
                        expected = reference(model, batch)
                        stats["reference_disagreements"] = sum(bool(a) != b for a, b in zip(decisions, expected))
                    row["results"][scenario][role] = stats
    return rows
