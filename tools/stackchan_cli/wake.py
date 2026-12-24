from array import array
import math
import os
from pathlib import Path
import shutil
import sys
import tempfile
import wave

from common import CommandError, FIRMWARE, excluded, input_file, run


RATE = 16000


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


def evaluate(args):
    gate_db = getattr(args, "gate_db", 0)
    sensitivity = getattr(args, "sensitivity", 50)
    continuous = getattr(args, "continuous", False)
    if not 0 <= sensitivity <= 100:
        raise CommandError("Sensitivity must be between 0 and 100.")
    tuning = (gate_db, sensitivity) if (gate_db, sensitivity) != (0, 50) else None
    if tuning and args.parity:
        raise CommandError("Trainer parity compares the neutral firmware profile.")
    model = input_file(args.model)
    baseline = input_file(args.baseline) if args.baseline else None
    noise = pcm(args.noise_profile) if args.noise_profile else None
    if args.noise_snr_db is not None and (noise is None or not -60 <= args.noise_snr_db <= 80):
        raise CommandError("Noise SNR requires --noise-profile and a value between -60 and 80 dB.")
    groups = clips(args.corpus)
    report = {}
    with tempfile.TemporaryDirectory(prefix="stackchan-wake-") as temp:
        directory = Path(temp)
        program = runner(directory, args.runner)
        for scenario in ("clean", "with_noise") if noise else ("clean",):
            summary = {}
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
                decisions = replay(program, model, batch, tuning, continuous)
                metric = "detections" if role == "positive" else "false_wakes"
                stats = {"clips": len(files), metric: sum(bool(count) for count in decisions)}
                if continuous:
                    seconds = sum(path.stat().st_size for path in batch) / 32000
                    stats.update(local_candidates=sum(decisions), audio_seconds=round(seconds, 3),
                                 candidates_per_hour=round(sum(decisions) * 3600 / seconds, 2))
                if baseline:
                    stats["baseline_" + metric] = sum(replay(program, baseline, batch))
                if args.parity:
                    expected = reference(model, batch)
                    stats["reference_disagreements"] = sum(bool(a) != b for a, b in zip(decisions, expected))
                summary[role] = stats
            report[scenario] = summary
    return report
