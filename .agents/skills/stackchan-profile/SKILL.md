---
name: stackchan-profile
description: Measure StackChan RAM, task CPU, speech bandwidth, buffering and latency, compare logs or benchmark long PCM playback.
---

# Profile StackChan responsiveness

From the StackChan-GPT checkout use `.\stackchan.cmd` in PowerShell or `sh ./stackchan` in a POSIX shell in place of `stackchan` below.

- Run `stackchan profile --log FILE --baseline BEFORE` for comparable ESP-IDF traces. For a live sample use `stackchan profile --live --seconds 60` with optional `--port PORT` and `--baseline BEFORE`. Compare identical workloads. The report uses minimum free internal memory and p95 for other deltas. Only emitted metrics are available. CPU needs a complete pair of idle-task percentages.
- Run `stackchan profile --benchmark speech --seconds 900` for the host PCM frame pump with synthetic data and a modeled 48-frame queue. It measures allocations, peak dynamic storage and host timing. Use `--docker` to force the local ESP-IDF 6.1 image. Host throughput does not establish physical speaker timing.
- Run `stackchan speech probe --fixture stalled --buffer-ms 120` to model startup and starvation. Compare `smooth` and `buffered`. For an authorized live endpoint use `stackchan speech probe --url HTTPS_SPEECH_ENDPOINT --api-key-env KEY --format pcm opus --paragraphs 4`. Supply the full HTTPS path ending in `/audio/speech`. Omit the variable option for an unauthenticated service. Each requested format sends a complete fixed test utterance once and may incur charges. Never print or pass the credential value in a command.
- Distinguish observed container signatures from actual decoder support. PCM timing assumes 24 kHz mono PCM16. Check time to the first playable buffer, interruptions and long responses alongside RAM. Preserve immediate camera access, responsive head taps and smooth animation when evaluating tradeoffs.
