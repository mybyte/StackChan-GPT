#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate local speech, train a StackChan wake detector and export a validated .bin."""

import argparse
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

if __package__:
    from .record import normalize, sample_paths, speech_key
else:
    from record import normalize, sample_paths, speech_key


ROOT = Path(__file__).resolve().parents[1]
PRIVATE = ROOT / ".private"
VENV = PRIVATE / "tts-venv"
PYTHON = VENV / ("Scripts/python.exe" if sys.platform == "win32" else "bin/python")


def setup():
    """Keep the CUDA packages isolated, including when setup was interrupted."""
    uv = shutil.which("uv")
    if not uv:
        raise ValueError("Install uv (python -m pip install uv) and run this command again. "
                         "Alternatively, see the manual setup in wakeword/README.md.")

    def install(message, *args):
        print(message, flush=True)
        if subprocess.run([uv, *args], cwd=ROOT, stdout=subprocess.DEVNULL,
                          stderr=subprocess.DEVNULL).returncode:
            raise ValueError("Setup failed. Check your connection and free space, or follow "
                             "the manual setup in wakeword/README.md.")

    if not PYTHON.is_file():
        install("Creating a private Python 3.12 environment...", "venv", "--python", "3.12", VENV)
    pip = ("pip", "install", "--python", PYTHON)
    install("Installing CUDA PyTorch. The first download is several GB...", *pip,
            "torch==2.8.0", "torchaudio==2.8.0", "--index-url", "https://download.pytorch.org/whl/cu128")
    install("Installing speech dependencies...", *pip, "-r", "wakeword/requirements.txt")
    install("Installing VoxCPM2...", *pip, "--no-deps", "voxcpm==2.0.3")


def interpreter():
    # A configured environment runs offline without invoking a package manager.
    def probe(python):
        check = ("import torch, numpy, scipy, soundfile; from voxcpm import VoxCPM; "
                 "from importlib.metadata import version; "
                 "assert version('voxcpm') == '2.0.3'; "
                 "raise SystemExit(0 if torch.cuda.is_available() else 3)")
        return subprocess.run([python, "-I", "-c", check], cwd=ROOT,
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode

    if PYTHON.is_file():
        status = probe(PYTHON)
    elif probe(sys.executable) == 0:
        return Path(sys.executable)
    else:
        status = 1
    if status not in (0, 3):
        setup()
        status = probe(PYTHON)
    if status == 3:
        raise ValueError("CUDA is unavailable. Check your NVIDIA GPU and driver.")
    if status:
        raise ValueError("Speech dependencies unavailable. See wakeword/README.md.")
    return PYTHON


def default_output(phrase):
    # Never interpret a spoken phrase as a path or a Windows device name.
    stem = re.sub(r"\W+", "-", phrase).strip("-")
    if re.fullmatch(r"CON|PRN|AUX|NUL|COM\d|LPT\d", stem, re.IGNORECASE):
        stem = "Wake-" + stem
    return ROOT / "out" / "wakewords" / (stem + ".bin")


def build(args):
    phrase = normalize(args.phrase if args.phrase is not None else input("Wake word or phrase: "))
    key = speech_key(phrase)
    if not key or not phrase.isprintable() or len(phrase.encode()) > 63:
        raise ValueError("Enter a short spoken word or phrase with at most 63 UTF-8 bytes.")
    if any(not speech_key(text) or key in speech_key(text) for text in args.negative_phrase):
        raise ValueError("Each negative phrase must contain speech and exclude the wake phrase.")
    output = args.output or default_output(phrase)
    for path in (output, args.data, args.model_dir, args.cache):
        if path and any(".env" in part.lower() for part in path.parts):
            raise ValueError("Choose local folders for speech and model files.")
    if output.suffix.lower() != ".bin" or output.is_symlink() or output.is_dir():
        raise ValueError("Choose a regular .bin output file.")
    if output.exists() and not args.force:
        raise ValueError(f"{output} already exists. Use --force to replace it or choose another --output.")
    if args.data and (args.data.exists() or args.data.is_symlink()):
        raise ValueError("Choose a new --data folder. Reuse an existing dataset with train.py.")
    if args.model_dir and not args.model_dir.is_dir():
        raise ValueError("Choose an existing VoxCPM2 checkpoint directory.")
    if args.cache and (args.cache.is_symlink() or (args.cache.exists() and not args.cache.is_dir())):
        raise ValueError("Choose a directory for the voice cache.")
    if args.samples:
        sample_paths(args.samples, phrase)
    if args.seed < 0:
        raise ValueError("Use a nonnegative seed.")

    print(f'Preparing to build "{phrase}"...', flush=True)
    PRIVATE.mkdir(exist_ok=True)
    python = interpreter()
    with tempfile.TemporaryDirectory(dir=PRIVATE) as work:
        data = args.data.absolute() if args.data else Path(work) / "data"
        synth = [python, "-u", "wakeword/synthesize.py", "--data", data,
                 "--language", args.language, "--batch-size", str(args.batch_size), "--seed", str(args.seed)]
        if args.model_dir:
            synth.extend(["--model-dir", args.model_dir.absolute()])
        if args.cache:
            synth.extend(["--cache", args.cache.absolute()])
        for text in args.negative_phrase:
            synth.append("--negative-phrase=" + text)
        # Separate processes release the speech model's GPU memory before fitting.
        print("Generating speech with 360 voice profiles. New weights may take several GB.", flush=True)
        subprocess.run([*synth, "--", phrase], cwd=ROOT, check=True)
        print("Training and checking the detector...", flush=True)
        output.parent.mkdir(parents=True, exist_ok=True)
        train = [python, "-u", "wakeword/train.py", "--data", data, "--detector", "cnn",
                 "--output", output.absolute()]
        if args.samples:
            train.extend(["--samples", args.samples.absolute()])
        if args.transcription_check:
            train.append("--transcription-check")
        subprocess.run(train, cwd=ROOT, check=True)
    return output.absolute()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("phrase", nargs="?", help='A word or short phrase, e.g. "Hey Nova". Omit to type it.')
    parser.add_argument("-o", "--output", type=Path, help="Destination .bin file (default: out/wakewords/<phrase>.bin)")
    parser.add_argument("--force", action="store_true", help="Replace an existing model only after validation")
    parser.add_argument("--language", choices=("de", "en", "en-us"), default="de", help="Distractor language (default: de)")
    parser.add_argument("--negative-phrase", action="append", default=[], help="Similar phrase to reject. Repeat as needed.")
    parser.add_argument("--data", type=Path, help="Keep the preview and training clips in this new folder")
    parser.add_argument("--samples", type=Path, help="Mix personal samples for this phrase into training")
    parser.add_argument("--transcription-check", action="store_true",
                        help="Validate for robots that confirm wake candidates by transcription")
    parser.add_argument("--batch-size", type=int, choices=(1, 2, 4, 8, 16), default=16, help="Lower for smaller GPUs")
    parser.add_argument("--model-dir", type=Path, help="Local VoxCPM2 checkpoint for offline synthesis")
    parser.add_argument("--cache", type=Path, help="Folder for the reusable voice and clip cache")
    parser.add_argument("--seed", type=int, default=821, help="Seed for synthetic recordings")
    args = parser.parse_args(argv)
    try:
        output = build(args)
    except ValueError as exc:
        parser.error(str(exc))
    except subprocess.CalledProcessError:
        parser.exit(1, "Build failed. No new model published. You can retry with the cached voices.\n")
    except (OSError, EOFError):
        parser.exit(1, "Check the input, file permissions and free space.\n")
    except KeyboardInterrupt:
        parser.exit(130, "Build interrupted. Cached speech can be reused.\n")
    print(f"Upload this file under Local wake word in the admin portal:\n{output}")


if __name__ == "__main__":
    main()
