#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Record examples of a personal wake phrase on this computer."""

import argparse
from array import array
import itertools
from pathlib import Path
import sys
import unicodedata
import wave


RATE = 16000
CLIP = 38400  # 2.4 seconds
BACKGROUND = 30 * RATE


def normalize(text):
    return unicodedata.normalize("NFC", " ".join(text.split()))


def speech_key(text):
    return "".join(c for c in unicodedata.normalize("NFKC", text.casefold()) if c.isalnum())


def sample_paths(root, phrase):
    """Check a personal sample collection without creating or changing any files."""
    marker = root / "label.txt"
    if (any(".env" in part.lower() for part in root.parts) or root.is_symlink()
            or marker.is_symlink() or not marker.is_file()):
        raise ValueError("Choose a local samples folder with a regular label.txt file.")
    if normalize(marker.read_text(encoding="utf-8")) != normalize(phrase):
        raise ValueError("The personal samples belong to a different wake phrase.")
    groups = []
    for kind in ("positive", "negative"):
        folder = root / kind
        if folder.is_symlink() or (folder.exists() and not folder.is_dir()):
            raise ValueError(f"Choose a regular {kind}/ folder for personal samples.")
        files = []
        if folder.is_dir():
            for path in sorted(folder.iterdir()):
                if ".env" in path.name.lower() or path.suffix.lower() != ".wav":
                    continue
                if path.is_symlink() or not path.is_file():
                    raise ValueError("Use regular WAV files for personal samples.")
                files.append(path)
        groups.append(files)
    if not any(groups):
        raise ValueError("Add at least one personal WAV file in positive/ or negative/.")
    return tuple(groups)


def prepare(root, label):
    if not label.isprintable() or not 1 <= len(label.encode()) <= 63:
        raise ValueError("Use a printable wake phrase between 1 and 63 UTF-8 bytes long.")
    if any(".env" in part.lower() for part in root.parts):
        raise ValueError("Choose a local folder for recordings.")
    root.mkdir(parents=True, exist_ok=True)
    marker = root / "label.txt"
    if marker.is_symlink():
        raise ValueError("Choose a folder where label.txt is a regular file.")
    if marker.exists():
        if normalize(marker.read_text(encoding="utf-8")) != label:
            raise ValueError("This folder belongs to a different wake phrase. Choose a new folder.")
    else:
        if any(any((root / group).glob("*.wav")) for group in ("positive", "negative")):
            raise ValueError("Found recordings without label.txt. Choose a new folder.")
        with marker.open("x", encoding="utf-8") as file:
            file.write(label + "\n")
    for group in ("positive", "negative"):
        (root / group).mkdir(exist_ok=True)


def count_clips(folder, frames):
    count = 0
    for path in folder.glob("*.wav"):
        if not path.stem.isdecimal() or path.is_symlink():
            continue
        try:
            with wave.open(str(path), "rb") as wav:
                if (wav.getframerate(), wav.getnchannels(), wav.getsampwidth()) != (RATE, 1, 2):
                    raise ValueError(f"{path.name} must be a 16 kHz mono PCM16 recording.")
                if wav.getnframes() == frames:
                    count += 1
        except (wave.Error, EOFError):
            raise ValueError(f"Cannot read {path.name} as a WAV file. Check the recording folder.") from None
    return count


def save_clip(folder, pcm):
    for index in itertools.count(1):
        path = folder / f"{index:03d}.wav"
        try:
            file = path.open("xb")
        except FileExistsError:
            continue
        with file, wave.open(file, "wb") as wav:
            wav.setnchannels(1)
            wav.setsampwidth(2)
            wav.setframerate(RATE)
            wav.writeframes(pcm)
        return path


def positive_problem(pcm):
    samples = array("h", pcm)
    if sys.byteorder != "little":
        samples.byteswap()
    if sum(abs(x) >= 32760 for x in samples) >= 8:
        return "The recording clipped. Reduce the microphone gain or move farther away."
    # Require sustained speech energy, so one bump on the mic cannot pass as a phrase.
    step = RATE // 50
    energy = [sum(x * x for x in samples[i:i + step]) / step
              for i in range(0, len(samples), step)]
    if sum(e >= 120 ** 2 for e in energy) < 10:
        return "Too quiet or too short. Move closer to the microphone and try again."
    if max(energy[:5] + energy[-5:]) > max(energy) * 0.1:
        return "Leave a short pause at the start and end."
    return None


def negative_prompts(label):
    words = label.split()
    alternatives = ["Hey Ben", "Hey Blender", "Hey Wanda", "Hey Bender", "Hey StackChan",
                    "Hey Alexa", "Hey wait a moment", "Hello everyone", "What time is it?"]
    if len(words) > 1:
        name = " ".join(words[1:])
        alternatives = [words[0], name, f"Hello {name}"] + alternatives
    prompts = [f'Say "{text}".' for text in alternatives
               if label.casefold() not in text.casefold()]
    return prompts + [
        "Say a different word that sounds similar to the wake phrase.",
        "Say a short everyday sentence without the wake phrase.",
        "Stay quiet and record the background sounds in the room.",
        "Make an everyday sound, such as typing or shuffling papers.",
    ]


def capture(frames, device):
    try:
        import sounddevice as sd
    except (ImportError, OSError):
        raise RuntimeError("Run 'python -m pip install numpy sounddevice' and check PortAudio.") from None
    try:
        audio = sd.rec(frames, samplerate=RATE, channels=1, dtype="int16", device=device)
        print("Recording...", flush=True)
        status = sd.wait()
        if status and status.input_overflow:
            raise RuntimeError("Audio dropped out. Close other audio applications and try again.")
        return audio.astype("<i2", copy=False).tobytes()
    except ImportError:
        raise RuntimeError("Run 'python -m pip install numpy sounddevice' first.") from None
    except (OSError, ValueError, sd.PortAudioError):
        raise RuntimeError("Microphone unavailable. Check microphone permissions and --device.") from None


def record_group(folder, total, frames, prompts, device, positive=False):
    for i in range(count_clips(folder, frames), total):
        print(f"\n{folder.name} {i + 1}/{total}  {prompts[i % len(prompts)]}")
        while True:
            choice = input("Enter to start, s to skip, q to quit > ").strip().lower()
            if choice == "q":
                return False
            if choice == "s":
                break
            if choice:
                continue
            pcm = capture(frames, device)
            problem = positive_problem(pcm) if positive else None
            if problem:
                print(problem)
                continue
            choice = input("Enter to save, r to retry, s to skip, q to quit > ").strip().lower()
            if choice == "q":
                return False
            if choice == "s":
                break
            if not choice:
                print("Saved", save_clip(folder, pcm).name)
                break
    return True


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("phrase", help='Wake phrase, e.g. "Hey Bender"')
    parser.add_argument("--data", type=Path, required=True, help="Use a separate folder for each phrase")
    parser.add_argument("--positive", type=int, default=20, help="Target clip count with the phrase (20)")
    parser.add_argument("--negative", type=int, default=24, help="Target clip count without the phrase (24)")
    parser.add_argument("--background", type=int, default=0, help="Target count of 30-second background clips (0)")
    parser.add_argument("--device", type=int, help="Microphone index from python -m sounddevice")
    args = parser.parse_args(argv)
    if min(args.positive, args.negative, args.background) < 0:
        parser.error("Clip counts must be zero or greater.")
    label = normalize(args.phrase)
    try:
        prepare(args.data, label)
        print("WAV files stay on this computer. Get permission from everyone you record.")
        print("Each clip lasts 2.4 seconds. Pause briefly, say the phrase once in 0.35 to 1.4 seconds,")
        print("then stay quiet. Save commands for later. Vary your distance and speaking rate.")
        styles = ["normally", "a little slower", "from the side", "from farther away", "a little faster"]
        prompts = [f'Say "{label}" {style}.' for style in styles]
        if not record_group(args.data / "positive", args.positive, CLIP, prompts, args.device, True):
            return 0
        if not record_group(args.data / "negative", args.negative, CLIP, negative_prompts(label), args.device):
            return 0
        record_group(args.data / "negative", args.background, BACKGROUND,
                     ["Record 30 seconds of everyday sounds without the wake phrase."], args.device)
        return 0
    except (KeyboardInterrupt, EOFError):
        print("\nRecording stopped. Saved clips are still available.")
        return 0
    except (ValueError, RuntimeError) as error:
        print(error, file=sys.stderr)
    except (OSError, wave.Error):
        print("Could not read or write the recordings. Check folder permissions.", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
