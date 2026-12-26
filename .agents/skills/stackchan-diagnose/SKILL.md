---
name: stackchan-diagnose
description: Diagnose StackChan startup, microphone, wake-word, transcription, touch interrupt and speech playback failures from bounded USB observations.
---

# Diagnose a live StackChan

From the StackChan-GPT checkout use `.\stackchan.cmd` in PowerShell or `sh ./stackchan` in a POSIX shell in place of `stackchan` below.

Run `stackchan device inspect` to enumerate ports. Use `stackchan device diagnose --profile wake --seconds 60` for a bounded, passive capture. Add `--port PORT` when more than one board is attached or an external USB adapter is in use. Start the monitor before reproducing the symptom.

- `boot` counts resets, download mode, panics, card mount, model selection, standby and HTTPS startup. To prove which build booted, use [device verify](../stackchan-device/SKILL.md).
- `wake` separates speech activity, model scores, hits, transcription attempts, skipped checks and confirmation. A yellow light alone only shows speech activity. Positive score margins can still miss the consecutive-hit requirement. Detailed level samples are time-limited after boot. Missing samples are inconclusive.
- `dialogue` correlates listening, speech detection, uploads, chat failures, queued speech, touch and abort events. Use the relative timestamps to distinguish interruption from timeout.

The timeline retains the last 120 recognized events. Counts cover the full capture. A successful capture can contain failures. Describe the last observed stage and remaining uncertainty. Keep raw logs, audio, transcript content and credentials out of reports.
