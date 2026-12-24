# SPDX-License-Identifier: MIT
"""Synthesize speech locally from a bank of fictional VoxCPM2 speakers."""

import hashlib
import json
from pathlib import Path
import tempfile

import numpy as np


MODEL = "openbmb/VoxCPM2"
REVISION = "7936080b41163874f38610f46f438e2c0757f9fd"
NATIVE_RATE = 48000


def speaker_ids(first, last):
    return tuple(f"{group}{number:03d}" for number in range(first, last + 1) for group in "MFC")


VOICES = speaker_ids(1, 100)
RESERVED = speaker_ids(101, 120)
PREVIEW = ("M019", "F067", "C038", "M087", "F022", "C090",
           "M086", "F091", "C073", "M024", "F009", "C064")


def save_wav(path, samples):
    import soundfile as sf

    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as file:
        tmp = Path(file.name)
    try:
        sf.write(tmp, samples, NATIVE_RATE, format="WAV", subtype="PCM_16")
        tmp.replace(path)
    finally:
        tmp.unlink(missing_ok=True)


def identifier(*parts):
    return hashlib.sha256(json.dumps(parts).encode()).hexdigest()[:32]


def utterance(text, take, speaker):
    # Use the same mix of delivery styles for targets and distractors.
    if text.endswith((".", "!", "?")):
        return text
    number = int(speaker[1:])
    if take % 2:
        if number % 2 == 0 and text.lower().startswith("hey "):
            text = text.replace(" ", ", ", 1)
        return text + ("?" if number % 3 == 0 else ".")
    return text + ("." if number % 4 == 0 else "!")


def load_speakers():
    with np.load(Path(__file__).with_name("voices-de.npz"), allow_pickle=False) as archive:
        names = archive["names"].tolist()
        values = archive["features"]
    if (names != list(VOICES + RESERVED) or values.shape != (360, 14, 4, 64)
            or not np.isfinite(values).all()):
        raise ValueError("Invalid voice bank. Restore voices-de.npz from the package.")
    return dict(zip(names, values))


class VoiceBank:
    def __init__(self, language, cache, model_dir=None, batch=16):
        self.cache = cache / "voxcpm2-360-v1" / language
        self.model_dir = model_dir
        self.batch = batch
        self.model = None
        self.prompts = None

    def load(self):
        if self.model is not None:
            return
        import torch
        from voxcpm import VoxCPM
        from huggingface_hub import snapshot_download
        from voice_batch import configure

        if not torch.cuda.is_available():
            raise ValueError("Install the NVIDIA build of PyTorch and check the GPU driver.")
        if self.model_dir and not self.model_dir.is_dir():
            raise ValueError("The specified local VoxCPM2 directory does not exist.")
        torch.set_num_threads(4)
        folder = self.model_dir
        local = Path(".private/VoxCPM2")
        if folder is None and (local / "model.safetensors").is_file():
            folder = local
        folder = folder or snapshot_download(
            MODEL, revision=REVISION, token=False,
            allow_patterns=["*.json", "model.safetensors", "audiovae.pth"],
        )
        self.model = VoxCPM.from_pretrained(str(folder), device="cuda", load_denoiser=False,
                                           optimize=False, local_files_only=True).tts_model
        if self.model.sample_rate != NATIVE_RATE:
            raise ValueError("Unexpected VoxCPM2 sample rate. Check the model revision.")
        configure(self.model, self.batch)
        self.prompts = {key: torch.from_numpy(row).float() for key, row in load_speakers().items()}

    def path(self, voice, text, seed, take, attempt):
        return self.cache / (identifier(voice, text, take, seed + attempt * 1000003) + ".wav")

    def prefetch(self, jobs, seed, attempt=0):
        missing = {self.path(voice, text, seed, take, attempt): (voice, text, take)
                   for text, voice, take in jobs}
        missing = [(path, job) for path, job in missing.items() if not path.exists()]
        if not missing:
            return
        import torch
        from voice_batch import buckets, render_batch

        self.load()
        rows = [(path, utterance(text, take, voice), self.prompts[voice])
                for path, (voice, text, take) in missing]
        total = 0
        for paths, entries in buckets(self.model, rows, self.batch):
            draw = int(identifier(seed, attempt, [p.stem for p in paths])[:15], 16)
            torch.manual_seed(draw)
            if len(self.model.text_tokenizer(entries[0][0])) > 180:
                raise ValueError("The phrase is too long. Use a short spoken phrase.")
            for path, audio in zip(paths, render_batch(self.model, entries, max_len=16)):
                save_wav(path, audio)
            total += len(paths)
            print(f"Rendered {total}/{len(missing)} new clips", flush=True)

    def render(self, voice, text, seed, take, attempt):
        import soundfile as sf

        path = self.path(voice, text, seed, take, attempt)
        if not path.exists():
            self.prefetch([(text, voice, take)], seed, attempt)
        data, rate = sf.read(path, dtype="float32")
        if rate != NATIVE_RATE or data.ndim != 1:
            raise ValueError("Invalid cached speech. Choose a new --cache directory.")
        return data
