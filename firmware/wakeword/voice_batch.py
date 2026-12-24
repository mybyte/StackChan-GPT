# SPDX-License-Identifier: MIT
"""Fixed-length VoxCPM2 batches for CUDA inference (voxcpm 2.0.3)."""

from collections import defaultdict

import torch


def configure(tts, batch):
    for lm in (tts.base_lm, tts.residual_lm):
        lm.setup_cache(batch, 256, tts.device, next(lm.parameters()).dtype)


@torch.inference_mode()
def render_batch(tts, jobs, max_len=26):
    rows = []
    for text, ref in jobs:
        tokens = torch.tensor([*tts.text_tokenizer(text), tts.audio_start_token], dtype=torch.long)
        features = torch.zeros(len(tokens), tts.patch_size, tts.audio_vae.latent_dim)
        mask = torch.ones_like(tokens, dtype=torch.int32)
        if ref is not None:
            prefix, audio, text_mask, _ = tts._make_ref_prefix(ref, tokens.device)
            tokens = torch.cat((prefix, tokens))
            features = torch.cat((audio, features))
            mask = torch.cat((text_mask, mask))
        rows.append((tokens, mask, features))
    tokens, mask, features = [torch.stack(tensors).to(tts.device) for tensors in zip(*rows)]
    features = features.to(next(tts.base_lm.parameters()).dtype)
    done = torch.zeros(len(jobs), dtype=torch.long, device=tts.device)
    step = 0

    # VoxCPM checks the first row's stop token. Remember each true end
    # position and let the longest item finish before decoding the batch.
    def stop(module, inputs, output):
        nonlocal step
        step += 1
        if step >= 4:
            done.masked_fill_((output.argmax(-1) == 1) & (done == 0), step)
        flag = (done != 0).all().to(output.dtype)
        return torch.stack((1 - flag, flag)).expand(len(jobs), -1)

    hook = tts.stop_head.register_forward_hook(stop)
    try:
        latent, _ = tts.inference(tokens, mask, features, 1 - mask, max_len=max_len, inference_timesteps=10)
    finally:
        hook.remove()
    output = tts.audio_vae.decode(latent.float()).squeeze(1).cpu().numpy()
    width = tts._decode_chunk_size * tts.patch_size
    return [audio[:(n or step) * width] for audio, n in zip(output, done.tolist())]


def buckets(tts, jobs, batch):
    # Group equal token lengths to avoid padding the model's attention input.
    groups = defaultdict(list)
    for name, text, ref in jobs:
        n = len(tts.text_tokenizer(text)) + (len(ref) + 2 if ref is not None else 0)
        groups[n].append((name, text, ref))
    for group in groups.values():
        for i in range(0, len(group), batch):
            part = group[i:i + batch]
            names = [name for name, *_ in part]
            entries = [(s, r) for _, s, r in part]
            yield names, entries + [entries[-1]] * (batch - len(part))
