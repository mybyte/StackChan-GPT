---
name: stackchan-sim-smoke
description: Test StackChan firmware in the ESP32-S3 emulator, including boot, activation, wake audio, spoken timers and microSD recovery.
---

# Smoke-test the simulator

Run commands from the project root. Use `sh ./stackchan` in a POSIX shell and `.\stackchan.cmd` in PowerShell in place of `stackchan` below.

- Run `stackchan sim smoke` for the bundled simulator smoke test.
- Run `stackchan sim smoke --firmware IMAGE --sd-pack PACK.sca` for a custom build and pack. Use the [build skill](../stackchan-build/SKILL.md) with `--sim-image` to create the merged flash image.
- For an already prepared simulator, use `--prepared` to skip setup. The simulator needs its locked dependencies and a graphical session. Use the run's JSON result and screenshot as the evidence for what displayed. Each run uses a fresh simulator profile.

For fresh isolated guest tests use `stackchan sim scenario timers --sd-pack PACK.sca`. Choose `boot`, `activation`, `wake`, `timers` or `gateway`. `timers` exercises dialogue, interruption and microSD recovery. `activation`, `wake` and `gateway` require `--wake-model FILE` with the tunable Hey Bender SCWAKE02 model expected by the fixture. Add `--wake-clip WAV` only for `wake` using mono 16 kHz PCM16. Use `--prepared` when the pinned assets are ready.

Use `gateway` after a change to what the robot sends. A fake gateway and a separate speech server answer every AI endpoint the firmware can reach: transcription, chat completions (replies, summaries, recaps, vision and timer announcements), Responses web search, speech, wake phrase checks, the portal connection test, GPT-Live and Realtime WebSockets and the Setup screen's network test. It checks request shapes and the client and conversation headers, and takes about 15 minutes. It does not show that a real gateway or model accepts the requests.

To check a real gateway, add `--gateway-url https://HOST:PORT/v1 --gateway-key-file FILE` to either command. The firmware then talks to that gateway and its models through a local relay, which keeps the key out of the guest and records each request's status and answer. It makes real, billable requests and needs the gateway's own speech endpoint to produce the test phrases. It also has the firmware verify the gateway's certificate directly. Allow 30 minutes. Model choices vary, so a step can fail because the model chose not to call a tool; read the recorded answers before blaming the gateway. The report contains the replies and transcripts.

The emulator keeps the Wi-Fi hardware state through a software restart and panics, then loops, on the next Wi-Fi start. A real chip resets that hardware. A test that crosses a restart, such as leaving the assistant for the Setup screen, must cycle the virtual power.

Add `--keep DIR` to save the emulator image and its loopback certificate, then repeat a run without rebuilding: `sim smoke --firmware DIR/simulator.bin --activation --activation-tls-fixture DIR --gateway`. The kept image trusts a test certificate, so never flash it.

Scenarios build disposable images without the machine's SDK overlay or deployment manifest. They check this checkout's compiled inputs and ignore unrelated worktree edits. Deployment builds still require the full inventory. Docker with the local ESP-IDF 6.1 image is the default and is required for HTTPS fixtures. Keep test trust roots off physical devices.

For an existing **emulator-only** image trusted by the local fixtures, `sim smoke` also accepts `--activation` to test admin settings and `--activation-tls-fixture DIR` to add loopback HTTPS. Add one of `--timers`, `--gateway` or `--activation-wake-clip WAV` with those two options. Keep simulated service coverage separate from physical behavior.
