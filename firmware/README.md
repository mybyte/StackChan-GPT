# StackChan-GPT Firmware (`Agent.ai` + OpenAI API)

Modified M5Stack **StackChan** firmware (`ESP32-S3` / `M5Stack CoreS3`) that replaces the original cloud-bound AI backend with a **direct, on-device OpenAI API integration** (`Whisper STT` + `Chat Completions with Function/Tool Calling` + low-latency OpenAI PCM voice streaming + `OpenAI Vision`), with support for **StackChan World** Bluetooth provisioning, Feetech SCS **servo motors**, and **12 RGB neon LEDs**.

---

## Key Features

1. **`Agent.ai` Launcher App**:
   - The main launcher app and settings menu are updated to **`Agent.ai`**.
   - Opening **`Agent.ai`** launches the OpenAI voice assistant directly on the device (`OpenaiProtocol`).
   - Build and switch [custom microSD avatars](avatars/README.md) using your own PNG artwork and animation.
   - **Local firmware updates**. Upload an application image in the [HTTPS admin portal](#firmware-updates-over-wi-fi). The firmware skips Xiaozhi activation and update checks and ignores old OTA server addresses stored in NVS.
2. **Full OpenAI Voice & Response Pipeline**:
   - **Wake word and head tap**. Say the [active wake phrase](#local-wake-word) or tap StackChan's face from standby, then wait for the chime. Wake detection runs locally and confirms candidates through the configured transcription endpoint. Tap while listening or thinking to return to standby. Tap during a spoken reply to interrupt it and start listening again.
   - **Speech-to-Text (`POST /v1/audio/transcriptions`)**: Captures 16 kHz, 16-bit mono PCM from the 4-mic array (`ES7210`) with hardware AFE beamforming, echo cancellation, and VAD, and sends WAV audio to OpenAI (`whisper-1` / `gpt-4o-mini-transcribe`).
   - **Chat Completions + Tool Calling (`POST /v1/chat/completions`)**: Sends conversation history and all hardware MCP tools to OpenAI (`gpt-4o-mini` / `gpt-4o`). See [conversation memory](#conversation-memory) for what is kept and for how long.
   - **Low-Latency OpenAI Voice (`POST /v1/audio/speech`)**: Requests raw 24 kHz PCM from OpenAI TTS (`tts-1` or a configured compatible model) and streams it directly to the `AW88298` speaker, avoiding Ogg demuxing and Opus decoding. `GPT-Live` uses OpenAI's direct speech-to-speech PCM stream.
3. **Servo Motors, Facial Expressions & RGB LED Integration**:
   - **Automatic State Feedback**:
     - **Standby** — Both strips turn yellow when the SCWAKE02 model detects speech. Purple means a local wake candidate is being checked by the transcription service. If the check fails or times out, the lights return to standby. Custom LED colors and dance patterns take priority.
     - **Listening** — All 12 RGB LEDs turn green when StackChan is ready for your question.
     - **Thinking** — The LEDs pulse blue while StackChan processes your question.
     - **Speaking**: RGB LEDs glow ocean cyan/blue (`0, 45, 95`), `SpeakingModifier` animates the mouth and performs natural speaking nods/yaw movements, and emotion tags (`[happy]`, `[laughing]`, `[sad]`, `[angry]`, `[doubtful]`, `[sleepy]`, `[neutral]`) drive facial decorators and servo postures.
   - **OpenAI Function Calling Tools**:
     - `self.robot.set_head_angles` / `self.robot.get_head_angles`: Move yaw (`-128°` to `128°`) and pitch (`0°` to `90°`) servos at custom speeds.
     - `self.robot.perform_gesture`: Trigger multi-keyframe animations (`nod`, `shake`, `happy_dance`, `robot_dance`, `look_around`, `panic`, `center`).
     - `self.robot.set_led_color` / `self.robot.set_led_side_color`: Set all 12 RGB LEDs or left/right 6-LED strips independently (`0-168` per channel). Custom LED colors set by the AI are preserved across states until turned off (`0, 0, 0`).
     - `self.robot.set_emotion`: Change facial emotion on screen.
     - `self.camera.take_photo`: Captures a JPEG photo from the CoreS3 GC0308 camera and analyzes it with OpenAI Vision (`gpt-4o-mini` / `gpt-4o`).
     - `self.robot.create_reminder` / `get_reminders` / `stop_reminder`, `self.audio_speaker.set_volume`, `self.screen.set_brightness`.
     - `self.robot.get_local_time`: Read the robot's local date and time. The time is also added to the model's instructions once the clock is set.
4. **Launcher and network services**
   - The source build includes Agent.ai and SETUP. **SETUP → Apps → App visibility** controls the Agent.ai icon independently of automatic startup. SETUP is always available.
   - Agent.ai keeps the animated face, camera and [voice-controlled music dance](#beat-synced-music-dance-v189). The separate Bluetooth choreography app and ESP-NOW remote have been removed.
   - Bluetooth remains available for Wi-Fi provisioning. Use the HTTPS portal to administer OpenAI settings.
   - Account features require an HTTPS backend configured through `CONFIG_STACKCHAN_SERVER_URL`. The default setting leaves this backend disabled.
   - These TLS settings govern application traffic over IP. DNS, SNTP and Bluetooth use separate protocols.

---

## HTTPS and admin access

When Agent.ai or its setup screen starts the portal with Wi-Fi connected, StackChan loads the HTTPS identity from NVS. If no identity exists, it generates a device-specific P-256 key and self-signed certificate. The encrypted microSD backup can restore the same certificate and private key before the portal starts, preserving the fingerprint.

The salted PBKDF2-HMAC-SHA256 admin password verifier stays in NVS only. After an NVS erase, set a new admin password even if the certificate was restored.

Port 80 only returns an [HTTP 308 redirect](https://developer.mozilla.org/en-US/docs/Web/HTTP/Reference/Status/308) to HTTPS on port 443 for all supported methods. **Start directly with HTTPS for credentials and API requests.** A redirect preserves the method and body, but the first HTTP request has already crossed the network in cleartext.

### Method 1: Configure OpenAI in the portal

1. Connect to 2.4 GHz Wi-Fi. You can use StackChan World under **SETUP → Wi-Fi → Change Wi-Fi**.
2. Open **SETUP → Agent.ai → OpenAI API**. Scan the QR code or open `https://<stackchan-ip>/` on the same network. You can also use `https://stackchan.local/` if your network resolves that name.
3. Browsers will initially warn about the self-signed certificate. Scroll down on the device and compare the SHA-256 fingerprint with the browser's certificate details before trusting it. Stop if they differ. The certificate covers `stackchan.local` and the initial IP. A DHCP reservation keeps the IP stable.
4. On first use, enter the eight-digit code shown while this screen is open and choose a password of 12–128 UTF-8 bytes. Closing the screen invalidates the code. Without a password, only the setup page and setup action are available.
5. Sign in on later visits. Paste the API key, choose your models and voice, and select **Save OpenAI Configuration**. The hardware test and most recent search result also require sign-in.
6. Use **Change admin password** with the current password, or **Sign out** to end access. Only one session is active. It expires after 30 minutes and is replaced on login or password change. Five failed attempts pause authentication for one minute.

**Settings storage (NVS)** shows how many entries are used and how many remain available after the system reserve. Each entry occupies 32 bytes including metadata. A single setting can span multiple entries. **Admin & TLS** includes the certificate, private key and password verifier. OpenAI settings, saved Wi-Fi networks and all remaining data are shown separately. Select **Refresh** to update the counts without changing unsaved form fields. The authenticated `GET /api/nvs` endpoint returns only the partition size and aggregate counts.

API clients must use the verified HTTPS connection and keep the secure session cookie from `POST /api/login` (JSON field `password`). Every POST requires `X-StackChan: 1`. Use `Content-Type: application/json` for JSON requests, including an empty JSON object for `/api/logout` or `/api/test_hardware`. The wake model and system prompt have separate upload endpoints.

### Streaming speech

For HTTP chat, StackChan waits for the final answer after tool calls, removes the avatar emotion tag and sends **one request containing the entire reply** to `/audio/speech`. This gives the voice model context across sentences. The speaker starts after two 60 ms PCM frames, or sooner if a short stream ends. The rest of the audio downloads during playback. The 120 ms target measures audio duration. Startup also depends on how quickly the server releases the first samples.

Leave **Speech base URL** blank to use the normal OpenAI endpoint and key. For a separate, keyless speech service, enter its HTTPS base, such as `https://speech.example.com/v1`, set **TTS Model** and **TTS Voice**, and save. StackChan appends `/audio/speech` itself. The separate service receives reply text, the model and the voice. The chat API key stays with the main endpoint. API clients can set or clear `ttsBaseUrl` through `/api/config`.

The speech service must accept `response_format: "pcm"` and `stream_format: "audio"` and return raw, signed 16-bit little-endian mono PCM at 24 kHz. Disable response buffering on any proxy. The 48-frame speaker queue limits playback buffering to about 2.9 seconds. A head or face tap cancels the download and clears playback. Only completed replies enter conversation history.

Live and Realtime models keep their own audio streams. A text-only fallback uses the same full-reply speech request.

### Spoken timers

Ask StackChan to set a timer or reminder and tell it what the timer is for. In standby, the agent starts speaking on its own when the timer expires. During a conversation, the timer interrupts listening, thinking, or an ordinary reply. Once the agent finishes the announcement, it listens for a follow-up for 10 seconds. Tap the head or face to dismiss the current announcement. For a repeating timer this dismisses the current occurrence. Ask the agent to stop the timer to cancel future occurrences.

Timers that expire together share one announcement. If the chat service truncates the answer, StackChan retries the group in smaller batches. If more timers expire while the agent is preparing or speaking an announcement, they wait and are announced together next. Previously announced repeats leave at least 10 seconds after the last announcement for a spoken response. A repeat that comes due during its own announcement waits another full interval after that announcement ends.

The device sends a one-time system message with each timer's ID, duration, description, and repeat setting. That turn skips microphone capture and tool calls. The agent uses HTTP chat and the configured speech service, including the text fallback model for Live and Realtime. Only the completed announcement goes into conversation history.

StackChan keeps pending timers through automatic idle shutdown by deferring power-off while timers are active. The display can still dim. With a writable microSD card, the robot's [backup key](#choose-how-to-provision-the-backup-key), and a valid clock, the robot saves the complete timer list to `timers.enc` in the card root. It encrypts descriptions, IDs, deadlines and repeat settings together using AES-256-GCM. The list supports up to 64 timers within an 8 KiB snapshot. Use short descriptions.

After each startup, StackChan waits for the first successful network time sync before reading or writing saved timers. This prevents an inaccurate hardware clock from triggering early or late announcements. New countdowns can run in memory while waiting. Once synchronized, StackChan resumes future timers and announces missed timers together. For a repeating timer it reports how many intervals passed and resumes the repeat. A clock adjustment during normal operation leaves running countdowns unchanged.

While Wi-Fi is down, due timers wait for reconnection. After a chat or speech failure, StackChan retries after 5, 20 and 60 seconds, then waits for a reconnect or restart. If an announcement fails in standby, the microphone stays closed. Spoken alerts require working chat and speech services. There is no separate alarm. Without usable storage, timers continue in memory and the robot retries the encrypted backup. An unreadable backup is preserved. Writes run in the background, so sudden power loss can lose the latest edit or replay a recently delivered reminder.

### Local wake word

To train a custom phrase with your own microphone or saved clips, open [Wake Studio](wakeword/README.md). On Windows, double-click `Wake Studio.cmd` in this folder.

In the HTTPS portal, **Local wake word** shows the active phrase. Choose a trained 74,000-byte SCWAKE01 or SCWAKE02 model and select **Upload and activate**. The device verifies the model, saves it as `wake.bin` in the microSD root and activates it immediately. With the device off you can also place the file on the card yourself. The model recognizes the phrase that starts a conversation. **Device name**, **Robot persona** and **TTS Voice** control the name, behavior and spoken voice independently.

The device prefers the model on the card. If the file is absent, a build may supply a fallback model with `idf.py -D STACKCHAN_FALLBACK_WAKE_MODEL=/absolute/path/to/Hey-Bender.bin build`. This model stays in the app image and never writes to the card. Without either model, the default detector listens for “Hi StackChan”. A damaged card model is left untouched and the detector falls back to “Hi StackChan”.

On the CoreS3, the SCWAKE02 detector suppresses persistent microphone noise concentrated between 6 and 8 kHz. It buffers 176 ms of frequency-band measurements, estimates the speech level above the room noise and boosts quiet speech by up to 16× before classification. The gain stays steady through short pauses and can drop if a later syllable is much louder.

The local detector looks for two consecutive scores at or above the candidate cutoff. At sensitivity 50, the SCWAKE02 cutoff is 1.0 below the stored model threshold, or 2.75 below it when the microphone noise filter is active. The minimum is 0.05. A local candidate still needs transcription confirmation.

A local wake candidate sends up to 2.8 seconds of audio to the configured transcription endpoint, including up to two seconds before the local match and 800 ms after it. The device starts listening when the transcript contains the active phrase, ignoring capitalization and punctuation. If the check fails or times out, the detector resumes standby. Tap-to-talk starts listening immediately.

In the portal, choose **Activation → Wake verification → Local model only** and **Save tuning** to start listening on a local match. This skips the wake audio upload and may increase false wakes. **Local model + transcription** is the default.

The **Noise gate** ranges from −6 to +24 dB. The optional **High-pass** and **Low-pass** filters shape the personalized detector's microphone input and the audio sent for wake verification. Set either filter to **Off** to bypass it. Conversation audio uses its existing path.

#### Tune activation

Open **Activation** in the HTTPS portal. Use the level meter to adjust the noise gate. Increase wake word sensitivity if diagnostics show that the best score pair falls just below the cutoff. Changes preview for two minutes and apply to the next eligible attempt. Select **Save tuning** to keep them. The **Activation** item under **Setup → Agent.ai** also saves the two room controls.

The wake service uses main transcription settings by default. To use a separate service, enter its HTTPS base URL and transcription model under **Wake transcription service**. Enter the service's key or select **Use without an API key** for a service that accepts unauthenticated HTTPS. Wake transcriptions include `match_speakers=true`, as does the connection check for a separate service. Optional wake audio normalization applies bounded gain to the candidate clip before sending it.

Use **Test wake transcription** from standby to check the saved service with one short recording from the robot. Speak when the page says **Recording now**. The test shows whether the service connected, returned a usable result and matched the phrase. The **Test connection** button checks HTTPS connectivity without sending audio. Enable the temporary transcript only when you want to inspect the returned words.

For API clients, `GET /api/config` reports `localWakeWord` and `canUploadWakeWord`. Send the binary as `application/octet-stream` to `POST /api/wake-word`. The existing `wakeWord` field identifies the device name.

### System prompt on microSD

Insert a writable microSD card. In **Robot persona**, enter your text and select **Save prompt to microSD**. You can also put a UTF-8 file named `system_prompt.txt` in the card's root directory. Try the [German Bender example](examples/bender/system_prompt.txt). The wake word is configured separately. The file is readable by anyone with the card, so keep secrets out of it.

StackChan rereads the file before each chat or voice turn. A changed prompt starts a new Live or Realtime session on the next turn. With no card or file, the built-in persona applies. An invalid file or a prompt too large for the available working memory produces an error instead of sending truncated instructions. The selected model's context window also applies.

On upgrade, an existing file takes priority. If it is missing, StackChan imports the old NVS prompt first, then tries a prompt from an older SD backup if NVS had none. The legacy NVS entry is removed only after a verified transfer, an identical file, or an explicit successful save. If the two differ, review the card version and save it in the portal to retire the old entry. New prompts are saved only in the text file. Back it up separately.

Use authenticated `GET /api/system-prompt` to read the prompt and `POST /api/system-prompt` with `Content-Type: text/plain; charset=utf-8` and a content length to replace it. The GET response header `X-Prompt-Source` is `sd`, `default`, or `no-card`. Transfer uses 1 KiB blocks and a verified temporary file. The 4,096-byte JSON limit applies to other settings only. The card shares pins with the display, so the portal times out slow transfers after about 15 seconds. For a slow connection, edit the card directly.

### Conversation memory

StackChan keeps completed turns locally. In Live and Realtime mode the server holds the conversation for the length of the session. A new connection receives up to 8 KiB of recent dialogue, including any delivered timer announcement, as background for follow-ups. The quiet-time reset and recaps work in both modes.

- **Summaries.** Once the conversation reaches 30,000 tokens, the model summarizes it in the background and the summary replaces the older messages. Between summaries the start of each request stays the same, so a server that caches prompts can reuse it.
- **Fresh starts.** After five quiet minutes the next conversation starts from scratch.
- **Recaps.** When a conversation ends this way, StackChan saves a short recap to `recaps.json` on the microSD card and keeps the newest 20. New conversations include the latest ones, up to about 2,000 tokens. A recap is lost if the robot is switched off before the quiet time has passed, or if the request for it fails.

Set the token limit and the quiet time under **Summarize chat at (tokens)** and **New chat after (quiet minutes)** in the portal. The portal also shows the number of recaps, the current turns and context size, and downloads the recaps as text.

Each recap is encrypted on the card with AES-256-GCM, using the [backup key](#choose-how-to-provision-the-backup-key) that stays in the robot. Removing the card does not reveal them. A robot without that key saves no recaps, and recaps encrypted with another key cannot be read and are replaced by new ones. At boot the firmware encrypts recaps that an earlier build saved in plain text, and zeroes the plain files before deleting them. Copies that the earlier build had already deleted may still be recoverable from the card.

Chat requests carry one random per-robot ID as `prompt_cache_key` and `x-session-affinity`, so a server that uses either can route them to where the prompt is cached.

Every request to your AI services, including transcription, speech, wake checks and a separate speech or wake server, carries these headers:

- `X-Client-Id`: the same per-robot ID.
- `X-Conversation-Id`: a random ID that lasts until the quiet time passes. A summary starts a new one, and so does a restart.
- `X-Predecessor-Conversation-Id`: sent after a summary, naming the conversation that was summarized.

### Firmware updates over Wi-Fi

Install an OTA-capable build once over USB. If the device already has the current partition layout and a rollback-enabled bootloader, flash the new image to the currently selected app slot. An older installation may require the [first-install partition migration](#method-3-encrypted-microsd-backup).

For each update, build a complete image from the latest combined source. In the HTTPS admin portal, sign in and open **Firmware update**. Select `build/stack-chan.bin` from that build and click **Upload and restart**. The repository's merged flash image is for initial USB installation. Reopen the portal and sign in after the robot restarts to check the installed version.

The device streams the upload to the inactive OTA application slot and checks the ESP32-S3 image before selecting it for the next boot. Interrupted or rejected uploads leave the current boot selection in place. The update preserves NVS, the microSD card and the assets partition. Updates that require a new partition table, bootloader or assets need those partitions installed separately. Upload firmware from a build you trust.

Authenticated API clients can read the installed version and slot size with `GET /api/firmware`. Send the application binary to `POST /api/firmware` with `Content-Type: application/octet-stream`, `Content-Length` and `X-StackChan: 1`. A successful response is followed by a restart.

### Private CAs for custom OpenAI endpoints

HTTPS and WSS verify the server's certificate chain, host name and validity dates. A previously saved HTTP URL will fail until you replace it with an HTTPS address. Use a DNS name or IPv4 address with an optional port and path. Check the device clock if verification fails after boot.

For a private CA, put its **public root certificate** in `firmware/certs/local-ca.pem`. Keep the signing key offline. Add the following to `firmware/sdkconfig.defaults.local` before building.

```ini
CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE=y
CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE_PATH="certs/local-ca.pem"
```

This extends the [ESP-IDF trust bundle](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-reference/protocols/esp_crt_bundle.html) for **all** clients using it, including OTA. Only add roots you trust for those services. Changing the bundle requires rebuilding and flashing. The portal certificate is independent and requires no files.

### Method 2: Compile-Time Configuration (`main/openai_config.h`)
Edit `firmware/main/openai_config.h` before building:
```cpp
#define OPENAI_API_KEY_DEFAULT       "sk-proj-YOUR_OPENAI_API_KEY"
#define OPENAI_BASE_URL_DEFAULT      "https://api.openai.com/v1"
#define OPENAI_CHAT_MODEL_DEFAULT    "gpt-4o-mini"
#define OPENAI_TTS_MODEL_DEFAULT     "tts-1"
#define OPENAI_TTS_VOICE_DEFAULT     "nova"
#define OPENAI_STT_MODEL_DEFAULT     "whisper-1"
#define OPENAI_WIFI_SSID_DEFAULT     "Your_2.4GHz_WiFi_SSID"
#define OPENAI_WIFI_PASSWORD_DEFAULT "Your_WiFi_Password"
```

### Method 3. Encrypted microSD backup

**First install.** Build from source and flash the updated partition table along with the firmware. An app-only update cannot add the key partition. The bundled v1.8.11 image predates encrypted backups. Remove the card before running older firmware, which can overwrite encrypted data with plaintext.

The firmware saves `/sdcard/stackchan_config.json` (version 2) when settings change or the portal first creates its HTTPS identity. At boot it restores the Wi-Fi list if empty, fills missing OpenAI settings and restores the HTTPS identity if absent from NVS.

| Backup field | Protection |
| --- | --- |
| Wi-Fi password | AES-256-GCM, bound to its SSID |
| OpenAI API key | AES-256-GCM, bound to the API base URL |
| HTTPS certificate and private key | AES-256-GCM, both stored in DER format |
| Wake word settings, including the wake service key | AES-256-GCM |
| SSIDs, base URL, model names, voice and device name | Readable JSON |

Use the HTTPS portal to change the base URL. Editing an SSID or URL in the file invalidates the associated encrypted field. Keep secrets out of the readable fields.

#### Choose how to provision the backup key

For ordinary updates, use `idf.py flash` from the firmware directory. On first boot, the device generates a random 32-byte key if the writable `backup_key` partition at `0xF00000` is blank. This partition is separate from NVS. The firmware does not burn eFuses. **Protection covers data on the card only.** Internal flash still contains readable credentials and the backup key.

For recovery after a full chip erase, provision a key you can archive **before the first backup**. Activate ESP-IDF and [fetch dependencies](#1-fetch-dependencies), then run these commands from the repository root. Replace `PORT` with the device's serial port.

```sh
cd firmware
python backup_key.py generate
idf.py build
python backup_key.py flash -p PORT
```

Generate the key only once. The command refuses to overwrite the Git-ignored file `.private/backup_key.bin`. Archive this file securely and separately from the card. Use a distinct key per device. Devices sharing a key can decrypt each other's backups and recaps.

The helper uses esptool 5 to check for a blank partition or a matching key before flashing. If the check fails, it stops without writing. Use the original key file to recover an existing backup. Standard `idf.py flash` and `idf.py merge-bin` never include the private key file.

**Changing keys can make old backups and recaps permanently unreadable.** To intentionally switch from a generated device key to a local key, first check that all settings and the HTTPS identity are present in NVS. Remove the old card, then use `python backup_key.py flash -p PORT --replace-key` without erasing NVS. Reboot with a fresh card to save a new backup. Keep the old card and any archived key until the new backup has been verified.

#### Updates, recovery and migration

- OTA and normal `idf.py flash` updates preserve NVS and the key. With the current layout, writing a merged image at `0x0` without erasing the entire chip overwrites NVS but leaves the key intact. Insert the backup card before boot to restore the saved settings.
- A full chip erase destroys both NVS and the key. Restore the original key file to `.private/backup_key.bin`, rebuild and run `python backup_key.py flash -p PORT` with the backup card inserted. Without the original key, start over with a fresh card and configure the device again. The SD backup cannot recover its own key.
- On boot, the firmware imports version 1 JSON and legacy `openai_key.txt` or `api_key.txt` files. It removes matching plaintext files only after verifying the encrypted backup. Check and handle any unmatched copies manually. Deletion can leave recoverable plaintext on flash media. Use a fresh card if old traces are a concern.

---

## Build & Flash Instructions

### 1. Fetch Dependencies
```bash
cd ~/Code/StackChan-GPT/firmware
python3 ./fetch_repos.py
```

### 2. Activate ESP-IDF v6.1 & Build

For an existing checkout, preserve your local configuration and migrate any overrides to `sdkconfig.defaults.local`. A previously generated `sdkconfig` takes precedence over defaults. Move the old file aside before configuring a fresh build, or update its settings in menuconfig. The build rejects insecure TLS options, missing certificate checks, HTTP provisioning and UDP audio debugging.

```bash
source ~/esp-idf/export.sh
idf.py build
```

### 3. Flash & Monitor
```bash
idf.py -p /dev/cu.usbmodem* flash monitor
```


## Live web search (v1.8.6)

Ask a self-contained question such as "Search the web for today's Los Angeles news" or
"What is the weather in Long Beach today?" The firmware exposes `self.web.search` to both
HTTPS chat and GPT-Live/Realtime voice. It calls `/v1/responses` with hosted `web_search`
using `gpt-4.1-mini`, independently of your selected voice/chat model. The existing API key
and base URL are reused. A custom base URL must support Responses and hosted web search.
Search calls incur additional OpenAI API charges and may take longer than ordinary replies.

No additional setup is needed with the standard OpenAI base URL. Your account must have
access to the search model. Builders may override `OPENAI_WEB_SEARCH_MODEL_DEFAULT` in
`main/openai_config.h` with another compatible non-reasoning model.

The tool returns explicit errors on HTTP failures, incomplete results, or missing sources.
It requests live access, requires search execution, and retains the most recent answer and
source links in RAM. Open `SETUP -> Agent.ai -> OpenAI API`, scan the QR code, then select
**Latest web search and source links**. This page is on your local network and is cleared
on restart. It is not a remotely accessible browsing service.

For host tests after dependencies have been downloaded, use the commands below. Add `-DMBEDTLS_SOURCE_DIR=/path/to/mbedtls-4.1.1` to the configure command with an extracted Mbed TLS release archive to include certificate, password and session tests.

```bash
cmake -S tests -B build-host -DCJSON_DIR="$PWD/managed_components/espressif__cjson/cJSON"
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

Alternatively set `CJSON_DIR` to a checkout of cJSON v1.7.19. See
[build and validation notes](../docs/WEB_SEARCH_v1.8.6.md) for the delivered images.

## Beat-synced music dance (v1.8.9)

Ask StackChan to dance (or dance to the music). The LLM calls `self.robot.dance`, which estimates
BPM from microphone onset energy (default 120), then drives Feetech yaw/pitch servos and the left/right
neon strips in sync with the beat for 45 seconds by default. Say “stop dancing” during follow-up listening or tap the head or face to stop early. Local wake detection pauses
for the dance and the dance lights take priority. See
[v1.8.9 dance notes](../docs/DANCE_v1.8.9.md).

## Deterministic idle camera tracking (v1.8.7)

This runs only when **Movement during rest** in Setup is **High**. The default is Medium.
When the assistant has remained idle with audio playback drained for 30 seconds, the firmware
checks the CoreS3 camera every 10 seconds. Each check compares the luma values of two raw frames
captured 250 ms apart. A quadrant triggers tracking only when strictly more than 10% of its pixels
change after global brightness compensation.

During a tracking session, StackChan estimates the centroid of the changed pixels and adjusts yaw
and pitch toward the center of the frame. It samples movement at approximately one-second intervals
and stops after 30 seconds. Listening, speaking, notification playback, touch interaction, or another
servo modifier cancels tracking. Camera frames remain in volatile memory and are neither encoded for
upload nor sent to an AI model. See the
[v1.8.7 behavior and validation notes](../docs/IDLE_CAMERA_TRACKING_v1.8.7.md).
