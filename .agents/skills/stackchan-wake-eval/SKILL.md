---
name: stackchan-wake-eval
description: Measure StackChan wake-word detections and false wakes with held-out speech, similar-sounding phrases, and recorded microphone noise.
---

# Evaluate a wake model

Run commands from the project root. Use `sh ./stackchan` in a POSIX shell and `.\stackchan.cmd` in PowerShell in place of `stackchan` below.

Run `stackchan wake eval --model FILE --corpus DIR`. Use held-out mono 16 kHz PCM16 WAV files under `positive/` and `negative/`. The command also accepts the trainer's `evaluation/` layout and optional `confusable/` and `noise/` groups. It builds the existing firmware replay target with a host C++ compiler. Use `--runner FILE` when reusing an existing host replay executable.

For a regression, add `--baseline FILE --noise-profile WAV` and compare the models on the same clean and noisy clips. The default mix preserves the recorded noise level. Use `--noise-snr-db DB` for a controlled sweep and `--parity` when checking agreement with the trainer reference. Report detection and false-wake counts with their denominators. Keep verification on a physical robot separate from replay results.
