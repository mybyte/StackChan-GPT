# Bender wake activation plan

**Proposed for review** · 24 December 2026 · StackChan-GPT on Bender with the personalized “Hey Bender” model

The portal, touchscreen settings, and wake confirmation changes are in the local firmware source. The hardware test sheet is open for Bender?s room tuning.

Bender should wake at normal speaking volume from across a desk. The owner should be able to tune it for a room, see exactly where an attempt stopped, and change the wake transcription service without retraining, reflashing, or changing the conversation provider.

**First milestone** — Run one clearly marked transcription test from the portal, using Bender’s own microphone at normal distance. Return a specific result even when the local model would have missed the phrase. This separates the purple-to-green problem from local sensitivity before increasing the number of remote requests.

[Current behavior](#current-behavior) · [Settings](#settings) · [Diagnostics](#diagnostics) · [Implementation checklist](#implementation-checklist) · [Hardware test sheet](#hardware-test-sheet) · [Release and recovery](#release-and-recovery)

## Current behavior

The owner sees yellow readily, usually needs to speak close to the microphone to reach purple, and has yet to see purple turn green during the reported tests. The cause of the last failure is still unknown.

| Stage | What the current firmware actually does | What to investigate |
| --- | --- | --- |
| Standby → yellow | The personal model’s speech detector sees enough energy above its adaptive noise floor and holds the speech level through brief pauses. | Is ordinary speech crossing the gate at the intended distance? Does the room alone trigger yellow? |
| Yellow → local candidate | The CNN scores continuously. Two consecutive scores must each pass the cutoff in effect at that moment. Yellow reflects the normalization state. It does not guarantee a high model score. | Compare the best adjacent scores with both cutoffs. Separate a near miss from an isolated spike. |
| Candidate → purple | The audio engine appends 800 ms of audio after the local match. The worker checks availability, cancellation, a three-second cooldown and a 4.5-second total deadline. Purple starts just before opening the HTTP connection. | Distinguish a skipped candidate from a request that failed to connect or upload. |
| Purple → green | The recognizer must return the full phrase as consecutive words. Case and punctuation are ignored. The result must still belong to the current standby session before listening starts. | Separate timeout, service failure, invalid response, empty speech, phrase mismatch and cancellation after acceptance. |

Two details affect tuning.

- **Audio level.** The local gain adjustment applies to spectral features. The remote service gets up to 2.8 seconds of microphone PCM from the audio front end, including the tail. The **Normalize wake audio before sending** option sets the level of that clip independently.
- **Calibration.** Personal takes contribute to training. Wake Studio selects and evaluates the cutoff on separate examples. Its two-stage validation measures local candidates, so its result cannot predict how often Bender will turn green in this room.

Code references · [speech level](../firmware/main/hal/local_wake_noise.h) · [CNN decisions](../firmware/main/hal/local_wake.cpp) · [audio capture and wake handoff](../firmware/patches/wake-transcription.patch) · [remote check](../firmware/main/hal/openai_protocol.cpp) · [phrase matching](../firmware/main/hal/wake_phrase.h) · [Wake Studio](../firmware/wakeword/README.md)

## Settings

Put **Activation** next to **Local wake word** in the existing authenticated web portal. Keep model upload separate so adjusting a slider can never replace `wake.bin`. Mirror the two room controls in the robot’s Agent.ai settings. Keep provider credentials in the portal.

### Room controls

These are proposed trial values. The first run should preserve existing behavior so we can record a baseline. Offer a one-tap **More sensitive** preset and show every value it will change before applying it.

| Control | Range or choices | Current-equivalent baseline | Suggested first trial |
| --- | --- | --- | --- |
| Noise gate | −6 to +24 dB in 1 dB steps | 0 dB | Start at 0 dB. Lower it only if speech misses yellow. |
| Wake word sensitivity | 0 to 100, higher is easier | 50 | 75, lowering the required score by 1.0 |
| High-pass | Off or 25–1500 Hz in 25 Hz steps | Off | Attenuate frequencies below the cutoff. |
| Low-pass | Off or 100–7800 Hz in 100 Hz steps | Off | Attenuate frequencies above the cutoff. |
| Normalize wake clip | Off or on | Off for remote PCM | On, with bounded gain and peak headroom |
| Confirmation timeout | 2 to 12 seconds | 4.5 seconds | 8 seconds |
| Request cooldown | 1 to 15 seconds | 3 seconds | 3 seconds |

**Noise gate** — Show a live voice-level meter, the estimated background level, and the gate on the same scale. Apply the dB adjustment to the existing power threshold using `max(60², 9 × backgroundPower) × 10^(offsetDb / 10)`. Preserve the three-of-twelve-frame decision, 16 ms frames, and 20-frame hold. Keep the CNN running through quiet lead-in audio so the first syllable stays available. Yellow must use this same decision.

The filters apply to the personalized model's wake input, including the gate and the captured PCM for wake tests and uploads. The high-pass cutoff must be below the low-pass cutoff when both are on. Applying a different filter starts a fresh rolling wake clip. An audio clip already being captured continues with its original filter.

**Wake word sensitivity** — Apply an offset to the runtime cutoff. Leave the uploaded binary and its stored calibration intact.

`effectiveCutoff = max(0.05, modelCutoff − filterAdjustment − (sensitivity − 50) × 0.04)`

The current filter adjustment is 1.0 on clean input and 2.75 with the treble filter active. For Bender’s current model, a trial at 75 would move the approximate cutoffs from **4.08 to 3.08** and **2.33 to 1.33** respectively. These numbers are model scores. The slider does not represent a probability or a promised detection rate.

Keep two consecutive hits. Measure false candidates with the lower setting. If background audio triggers excessive uploads, test requiring recent speech within the candidate window before forwarding. Compare missed quiet phrases before adopting that extra condition.

**Live changes** — Preview changes in memory at the next safe audio boundary. Prevent scores from different settings or model generations from forming a pair. An in-flight check keeps its original settings. **Save** persists changes. **Revert** restores the last saved values. **Restore defaults** previews the baseline. An abandoned preview expires automatically. Neither dragging a slider nor polling diagnostics writes to flash.

Keep the room gate device-wide. Associate sensitivity and optional aliases with the active model. When replacing a model, retain the provider and room settings, show the new model’s baseline, and prevent stale aliases or score history from carrying over. Hide unavailable controls for older detector formats and explain which model is active.

### Wake transcription provider

**Wake verification** defaults to **Local model + transcription**. Owners can preview or save **Local model only** to begin listening on a local match without sending wake audio. The Activation history reports when transcription was skipped. The one-shot test still uses the selected service on request.

Offer **Use main transcription settings** and **Use separate wake service**. Default to the main configuration on existing devices. The separate profile contains an HTTPS base URL, a model name and an optional independent write-only API key. Support a distinct model on the same server as well as a different server. **Use without an API key** selects unauthenticated HTTPS and removes the saved wake key.

| Operation | Main settings selected | Separate wake service selected |
| --- | --- | --- |
| Speech detection and local scoring | On device | On device |
| Wake phrase confirmation, including Live mode | Main STT | Wake STT only |
| Explicit wake transcription test | Selected main STT | Selected wake STT |
| Normal conversation STT, Live audio, reasoning, tools and speech output | Main provider | Main provider |

- Resolve the destination, model, credential and deadline together when admitting a candidate. Check the selected profile’s readiness. Never reuse the main key for a custom destination or silently retry a failed custom request with the main provider.
- Follow the OpenAI-compatible `POST /audio/transcriptions?match_speakers=true` contract for wake transcription. Send multipart `model` and `file` fields with a mono 16 kHz PCM16 WAV. Require a successful HTTP response and a JSON object with a string `text` field. Treat missing, invalid and blank text separately.
- **Test connection** checks the destination and TLS handshake without recording. It includes `match_speakers=true` when testing a separate wake service. **Test wake transcription** sends one explicitly requested microphone clip and exercises the same request, parser and phrase matcher used at runtime.
- Detect speech locally and match the returned words to the active phrase. The selected STT service handles the `match_speakers` option and any speaker profiles it supports.

## Diagnostics

Show the latest attempt and a rolling history of ten attempts in RAM. Update the portal while it is open. Keep the existing yellow, purple and green meanings. Custom colors and dance patterns retain priority, so report the internal listening state independently of the visible LED.

| What the owner sees | Information to show | Useful next action |
| --- | --- | --- |
| No yellow | Input level, estimated background, gate, detector readiness | Check microphone activity and adjust the gate. |
| Yellow only | Best adjacent score pair, corresponding cutoffs, filter state and margin | Raise sensitivity if the pair repeatedly falls just short. |
| Local pass, no purple | Skipped reason such as cooldown, busy, empty clip or unavailable service | Check the reason before changing sensitivity. |
| Purple, no usable response | Selected profile, clip duration, level before and after gain, time spent, HTTP status or failure category | Check audio, timeout, credentials, destination or response format. |
| Purple, phrase rejected | Expected phrase and optional temporary transcript | Check whether the phrase was quiet, cut short or consistently misheard. |
| Confirmed, no green | Accepted, cancelled, stale result, listening entered, LED override | Check tap/state changes and LED ownership. |

For each adjacent pair calculate `min(score₁ − cutoff₁, score₂ − cutoff₂)`. Keep the pair with the highest margin for the attempt. A negative margin tells us how far it missed. A single high score cannot qualify. Compute the margin before rounding for display.

Give each attempt an ID. Group activity from speech onset until the hold ends, a candidate fires, or a bounded window expires. Keep counters for candidates without a yellow event too. Follow a candidate through queueing, upload, response, phrase matching and entry into listening. Label manual tests separately and exclude them from automatic wake statistics.

**Privacy**

- Show outcome codes and timings by default. Allow temporary transcript display only in a clearly enabled diagnostic session. Clear it on exit, timeout or sign-out.
- On the device, keep audio in memory only for the current request. Exclude clips, transcripts, authorization headers and raw provider responses from logs, persistent history and backups.
- Keep credentials out of diagnostics, logs and API responses. Use the existing encrypted settings backup for saved credentials.
- Show the selected destination before a manual test. Explain that the chosen provider receives the clip and may apply its own retention policy.

## Implementation checklist

Work in this order so each phase answers a specific question. A phase is complete when its exit check passes. The values in this document remain proposals until tested on Bender.

### 1. Find out why a confirmation fails

- [x] Add a bounded attempt record and stable outcome codes. Distinguish queued, started, connected, uploaded, answered, matched and listening. Capture the reason whenever progress stops.
- [x] Track the effective cutoffs, speech decision, best pair and clip levels without blocking the audio task. Render the diagnostics panel from a snapshot. Avoid per-frame logging and repeated allocation.
- [x] Fix response classification. Valid JSON without a string `text` currently looks like a phrase mismatch. Cover connection failure, upload failure, timeout, HTTP error, malformed JSON, missing field, empty text and a real mismatch.
- [x] Add a one-shot test from standby. Show a countdown, clearly mark capture, record one short clip on Bender, then confirm the phrase without opening a conversation. Bypass the local classifier for that test only.
- [x] Reject concurrent tests. Suspend automatic wake uploads during the test so the same words cannot trigger two requests. Cancel on tap, dance, state change or expiry. Re-arm detection when back in standby. A late response cannot wake Bender.

**Exit check** — The owner can test “Hey Bender” from the desk once and see the exact outcome, even if the CNN would have rejected it.

### 2. Make remote audio and routing independently testable

- [x] Add the main/custom selector, endpoint, model, credential replacement and explicit clear action. Apply existing HTTPS validation and request-size limits. Keep the provider form separate from main settings.
- [x] Validate the complete profile before saving. Changing a destination must never forward a stored key to a new host without an explicit new credential. Show only whether a credential is configured.
- [x] Share one wake request path between the manual test and automatic candidates. Preserve normal conversation and Live routing. Bound the total deadline across queueing, connection, upload and response.
- [x] Measure active-speech RMS, peak, clipped samples and trailing speech in the candidate. Apply capped gain to the wake WAV only, leaving peak headroom. Skip amplification on silence and avoid changing the conversation stream.
- [ ] Compare the previous 320 ms tail with the new 800 ms tail on Bender. Two seconds of lead-in and a fixed 2.8-second limit preserve more of the phrase while bounding memory use and latency.
- [x] Keep full-phrase matching as the default. The emulator rejects a similar returned phrase.
- [ ] Consider explicit, model-specific alternatives if repeated tests on Bender reveal the same transcription error. Screen alternatives against similar-sounding negatives.

**Exit check** — Two independent test endpoints demonstrate correct routing in both modes. A failed custom request produces a specific error and zero fallback requests to the main provider.

### 3. Add live room tuning

- [x] Implement the gate and cutoff adjustments using the existing detector. Preserve continuous scoring, two-hit confirmation, treble filtering and the speech hold.
- [x] Add the portal sliders, level meters, numeric readouts, timeout, cooldown, normalization switch and preset. Explain which direction makes each control more sensitive.
- [x] Mirror the two sliders in the touchscreen menu. Use one settings source and prevent an older portal tab from overwriting a newer change without notice.
- [x] Support preview, save, revert and restore defaults. Clamp or reject invalid values consistently. Re-arm cleanly on model replacement and discard old scores.
- [x] Show the count of remote requests, including rejected candidates, so sensitivity can be weighed against latency, privacy and service usage.

**Exit check** — Adjustments change the next eligible attempt without a reboot. Saved changes survive restart. Returning to baseline restores the original decision on the same recorded inputs.

### 4. Integrate storage, API and compatibility

| Proposed portal API | Responsibility |
| --- | --- |
| `GET /api/activation` | Saved and effective settings, detector capabilities, active model and settings revision |
| `POST /api/activation` | Preview, save, revert or restore tuning with revision checking |
| `GET /api/activation/provider` and `POST /api/activation/provider` | Read non-secret settings and update the wake provider independently |
| `GET /api/activation/status` | Latest attempt, bounded history, counters and test progress |
| `POST /api/activation/test` | Start or cancel a connection check or one-shot transcription test |

- [x] Reuse the authenticated HTTPS portal, same-origin POST marker and 4 KiB JSON limit. Validate types, bounds, profile completeness and model names on the device. Return a test ID promptly and let the portal poll for completion.
- [x] Store committed tuning and provider settings in versioned nonvolatile storage. Keep credential, destination and model consistent through interrupted writes. Explicitly clearing a provider must survive a reboot.
- [x] Extend the existing encrypted settings backup and restore logic. Read older backups with baseline defaults. Restore a complete custom profile together or mark it incomplete. Keep an older backup from reviving a cleared credential.
- [x] Preserve `/api/config`, `/api/wake-word`, the active microSD model, system prompt, avatar selection, head taps, standby behavior, custom LED colors and dance controls.
- [x] Keep the portal usable on mobile. Show pending changes, validation failures and connection loss. Polling must preserve unsaved form entries.

**Exit check** — An existing device can upgrade with no configuration changes. Saving, rebooting, restoring, switching providers and clearing custom settings all have predictable results.

### 5. Verify before hardware tuning

| Area | Starting points | Required regression checks |
| --- | --- | --- |
| Detector | [Noise tests](../firmware/tests/wake_noise_test.cpp), [firmware replay](../firmware/tests/wake_replay.cpp) | Silence, isolated clicks, distant speech, short pauses, filter transitions, two adjacent hits, profile change during a pair |
| Audio and matching | [Phrase tests](../firmware/tests/wake_phrase_test.cpp), new clip and response fixtures | Silent and clipped input, quiet speech, no overflow, missing final syllable, malformed and empty results, exact words and confusable phrases |
| UI and LEDs | [Admin tests](../firmware/tests/wake_admin_test.js), [LED tests](../firmware/tests/wake_leds_test.cpp) | Preview/revert, stale tabs, unsaved edits, manual test cancellation, purple cleanup on every exit, listening green, dance and custom overrides |
| Provider and backup | [Endpoint tests](../firmware/tests/openai_endpoint_test.cpp), [backup codec](../firmware/tests/backup_codec_test.cpp), [backup storage](../firmware/tests/backup_store_test.cpp) | Isolated credentials, both routing modes, cancelled requests, legacy restore, explicit clearing, interrupted save and no secret output |

- [x] Run the project wake evaluation on the same independent positive, negative, confusable and room-tone fixtures for baseline and trial settings. The local verification below reports the generated-fixture results.
- [x] Add an opt-in tuning profile to replay. Preserve the current one-result-per-clip format for existing callers. Use continuous replay or hardware observation for remote candidates per hour.
- [x] Check that the neutral profile stays aligned with the trainer on the clean and noise-mixed fixtures. Report successes and misses with denominators.
- [ ] Test simultaneous portal polling, microphone processing and TLS requests on a real device. Check memory, response latency, resets and recovery after Wi-Fi loss.

### Local verification

- Portal tests covered tuning preview and revert, the independent provider form, manual test submission and existing model upload.
- Host tests covered the gate, cutoff, adjacent score pairs, bounded clip gain, phrase matching, LEDs, model upload, endpoint validation and encrypted backup round trips.
- A mock HTTPS test ran the firmware transcription function with separate main and wake destinations and verified failure classification and no fallback. The wake evaluation CLI exercised the neutral and tuned paths on silence fixtures.
- The neutral firmware and trainer agreed on all 28 clean and 24 noise-mixed synthetic fixtures. Both profiles produced zero candidates on these numerical fixtures. The model was trained for spoken “Hey Bender”, so the fixture results measure decision parity and do not estimate recall.
- On a separate set of generated spoken clips from two English voices, sensitivity 50 detected 5/8 clean wake phrases and 4/8 with generated room noise at 12 dB SNR. Sensitivity 75 detected 6/8 clean and 4/8 with added noise. Both settings forwarded 1/6 unrelated clips and 3/6 confusable clips in each condition. Neither forwarded a candidate from the three room-tone excerpts. The trainer and firmware agreed on all 23 clean and 20 noise-mixed decisions. The spoken corpus was generated independently of the personalized model's training set and has no physical-microphone recordings.
- Timing replay found no clipped trailing activity in the detected clean clips at either sensitivity. A 500 ms tail also preserved the trailing activity. With a two-second clip, the 320 ms tail excluded some earlier activity in one of five baseline detections and two of six trial detections. Check the lead-in on slower real utterances before changing the capture window.
- On Bender, multiple two-second automatic uploads still had signal at the end. Two returned an empty transcript with HTTP 200 and another timed out after upload. The new capture window is a follow-up test for timing. The server response alone does not establish that the speech was cut short.
- The fresh Bender firmware image passed the emulator smoke test. The emulated board booted, loaded the virtual microSD avatar and advanced its LCD animation.
- The authenticated emulator test exercised the real HTTPS portal. It verified session access, tuning preview and persistence, stale edits, the write-only provider key, credential clearing, cancellation, and capture from the virtual microphone. The isolated network let the test verify connection failures without contacting a service. Run it with the existing local ESP-IDF Docker image and a merged firmware image with erased NVS.

```powershell
.\stackchan.cmd sim smoke --prepared --activation --firmware path/to/simulator.bin --sd-pack simulator/defaults/bender.sca
```

- For successful HTTPS upload tests, add `--activation-tls-fixture path/to/fixture`. Use a separate emulator build that trusts the fixture's public CA. The fixture directory holds `server.crt` and `server.key` for `main-fixture.invalid` and `wake-fixture.invalid`. The two servers bind to loopback. Keep the fixture key outside the checkout.
- The loopback run verified the exact `match_speakers=true` query on the dedicated connection check and transcription upload, including a `/talktome/v1` base path. It verified 16 kHz mono PCM WAV uploads, independent credentials and both provider modes. It handled chunked and fixed-length responses, recorded zero main-provider fallback requests on a custom HTTP 503, rejected a similar phrase, and cleared the opt-in transcript.
- A separate loopback check restored a keyless dedicated service after restarting the emulator and confirmed an accepted wake WAV upload with no Authorization header.
- Direct replay of the existing Wake Studio takes detected 50/51 wake takes at sensitivity 50 and 51/51 at sensitivity 75, with 0/45 other takes flagged at either setting. These takes were available to the personalized model during training, so this measures replay through the firmware detector.
- A generated phrase that passed host replay missed the cutoff through the emulator microphone at its original level and with 9 dB of added gain. The emulator recorded speech activity and zero automatic wake candidates in both runs. Automatic wake through the microphone frontend still needs validation with Bender's input.
- A comparison with the WAV received by the loopback service found that the emulator capture of that same phrase also missed when replayed directly through the host detector at sensitivity 75 and 100. Matching the source's gain to the emulated capture still passed, and restoring gain on the captured clip still missed. The local miss appears before the remote service, and a gain change alone did not recover the capture.
- The same comparison with an existing personal take reproduced the miss. Direct replay detected the original take and a copy raised by 12 dB at sensitivity 75. Replay of the emulator's 16 kHz microphone capture of that take missed. The one-shot recording still reached the loopback wake service. The actual configured service and Bender's physical microphone were outside this test.
- Held-out recordings from Bender's room, tests with Bender's configured service, and the desk-distance acceptance trials remain open for calibration.

## Hardware test sheet

Use the same model, microphone position, room and speaking style for each comparison. Change one variable at a time. Wait for standby and the cooldown to finish between attempts. Skip extra takes when a repeatable service error already identifies the blocker.

1. **Check the service first.** Run the one-shot test at normal desk distance. If it fails, follow the reported reason. Compare unmodified and normalized clips, then compare providers if needed.
2. **Measure the baseline.** Observe a quiet room, ordinary speech and the wake phrase. Record the current settings before changing them.
3. **Tune yellow.** Lower the gate only if normal speech is missed. Raise it if background noise keeps the speech indication active.
4. **Tune purple.** Change sensitivity alone to 75. Compare the best pair margins for the phrase and other speech. Choose the lowest sensitivity that reliably forwards genuine attempts.
5. **Verify green.** Confirm the full flow in a fresh set of attempts. Check actual listening, response time, false wakes and unnecessary uploads. Repeat in representative background noise.

Copy the table for each run. Count each prompted attempt once per stage. For the continuous room-noise test, count individual events and record the time observed.

| Test condition | Attempts or duration | Yellow | Local passes | Remote requests | Phrase accepted | Green | Delay / notes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Desk distance, baseline | 10 | | | | | | |
| Same distance, tuned | 10 | | | | | | |
| Further away, tuned | 10 | | | | | | |
| Typical background noise, tuned | 10 | | | | | | |
| Similar phrases and ordinary speech | 20 | | | | | | |
| Room noise or TV without the phrase | 30 min | | | | | | |

**Proposed acceptance targets** — Aim for at least 8 of 10 normal-volume desk attempts reaching green, with 9 of 10 preferred. Aim for zero green wakes in the negative and room-noise trials. Report the remote request count even when every false candidate is rejected. These small batches guide tuning and do not establish a long-term false-wake rate.

Record model, distance, room conditions, gate offset, sensitivity, normalization setting, provider label, timeout and cooldown with each run. Keep manual tests separate. Measure time from phrase end to green and record the slowest attempt as well as the typical delay.

## Release and recovery

- [x] Review the combined firmware state and parallel work in both repositories and all active worktrees. If the nested audio engine or application changes, keep the corresponding firmware patches synchronized.
- [x] Follow the [build workflow](../.agents/skills/stackchan-build/SKILL.md) for a fresh complete Bender app with the intended fallback model and microSD preference.
- [ ] Recheck source freshness and deployment history immediately before installation.
- [ ] For an authorized installation, use the [device workflow](../.agents/skills/stackchan-device/SKILL.md) for an app-only update. Verify app identity, personal model, standby, portal access and tap-to-talk before collecting test results.
- [ ] Document final settings, trade-offs and unresolved misses. Update the portal guide and provider contract when behavior ships.

**Recovery without reflashing** — Revert previews or restore the baseline tuning and save it. If the custom provider is faulty, explicitly select the main provider before resuming remote checks. Clear the custom profile separately if it should be removed. Tap-to-talk stays available for conversation while wake detection is being diagnosed.
