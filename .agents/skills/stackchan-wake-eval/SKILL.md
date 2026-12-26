---
name: stackchan-wake-eval
description: Measure StackChan wake-word detections and false wakes with held-out speech, similar-sounding phrases, and recorded microphone noise.
---

# Evaluate a wake model

Run commands from the project root. Use `sh ./stackchan` in a POSIX shell and `.\stackchan.cmd` in PowerShell in place of `stackchan` below.

Run `stackchan wake eval --model FILE --corpus DIR`. Use held-out mono 16 kHz PCM16 WAV files under `positive/` and `negative/`. The command also accepts the trainer's `evaluation/` layout and optional `confusable/` and `noise/` groups. It builds the existing firmware replay target with a host C++ compiler. Use `--runner FILE` when reusing an existing host replay executable.

For a regression, add `--baseline FILE --noise-profile WAV` and compare the models on the same clean and noisy clips. The default mix preserves the recorded noise level. Use `--noise-snr-db DB` for a controlled level. Use `wake eval --parity` at neutral tuning to check agreement with the trainer.

For tuning use `stackchan wake sweep --model FILE --corpus DIR --gate-db 0 6 12 --sensitivity 50 75 --continuous`. This reuses the runner and recordings across all combinations. A single `wake eval` accepts one value per setting. Tuned replay requires a tunable model. Both models receive identical settings. Continuous mode adds candidate counts and candidates per hour.

Report clip counts with denominators and separate false activations on similar speech from background noise. Label training-set replays explicitly. Check live behavior with the [diagnostic skill](../stackchan-diagnose/SKILL.md) and distinguish local candidates from transcription-confirmed wakes.
