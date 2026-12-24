# StackChan-GPT Firmware (`Agent.ai` + OpenAI API)

Modified M5Stack **StackChan** firmware (`ESP32-S3` / `M5Stack CoreS3`) that replaces the original cloud-bound AI backend with a **direct, on-device OpenAI API integration** (`Whisper STT` + `Chat Completions with Function/Tool Calling` + low-latency OpenAI PCM voice streaming + `OpenAI Vision`), with support for **StackChan World** Bluetooth provisioning, Feetech SCS **servo motors**, and **12 RGB neon LEDs**.

---

## Key Features

1. **`Agent.ai` Launcher App**:
   - The main launcher app and settings menu are updated to **`Agent.ai`**.
   - Opening **`Agent.ai`** launches the OpenAI voice assistant directly on the device (`OpenaiProtocol`).
   - Build and switch [custom microSD avatars](avatars/README.md) using your own PNG artwork and animation.
   - **No Xiaozhi activation or update checks**. The source build skips the startup check, omits the update button and ignores old OTA server addresses stored in NVS. Use [Build & Flash Instructions](#build--flash-instructions) to update the firmware. Local boot validation and rollback remain enabled.
2. **Full OpenAI Voice & Response Pipeline**:
   - **Wake word and head tap**. Say the active wake phrase or tap StackChan's face from standby, then wait for the chime. Wake detection runs locally and confirms candidates through the configured transcription endpoint. Tap while listening or thinking to return to standby. Tap during a spoken reply to interrupt it and start listening again.
   - **Speech-to-Text (`POST /v1/audio/transcriptions`)**: Captures 16 kHz, 16-bit mono PCM from the 4-mic array (`ES7210`) with hardware AFE beamforming, echo cancellation, and VAD, and sends WAV audio to OpenAI (`whisper-1` / `gpt-4o-mini-transcribe`).
   - **Chat Completions + Tool Calling (`POST /v1/chat/completions`)**: Sends conversation history and all hardware MCP tools to OpenAI (`gpt-4o-mini` / `gpt-4o`).
   - **Low-Latency OpenAI Voice (`POST /v1/audio/speech`)**: Requests raw 24 kHz PCM from OpenAI TTS (`tts-1` or a configured compatible model) and streams it directly to the `AW88298` speaker, avoiding Ogg demuxing and Opus decoding. `GPT-Live` uses OpenAI's direct speech-to-speech PCM stream.
3. **Servo Motors, Facial Expressions & RGB LED Integration**:
   - **Automatic State Feedback**:
     - **Listening**: All 12 RGB LEDs glow emerald green (`0, 75, 25`) and the pitch servo tilts up attentively.
     - **Thinking**: RGB LEDs glow purple (`50, 15, 85`) with a `"Thinking..."` speech bubble and doubtful expression.
     - **Speaking**: RGB LEDs glow ocean cyan/blue (`0, 45, 95`), `SpeakingModifier` animates the mouth and performs natural speaking nods/yaw movements, and emotion tags (`[happy]`, `[laughing]`, `[sad]`, `[angry]`, `[doubtful]`, `[sleepy]`, `[neutral]`) drive facial decorators and servo postures.
   - **OpenAI Function Calling Tools**:
     - `self.robot.set_head_angles` / `self.robot.get_head_angles`: Move yaw (`-128°` to `128°`) and pitch (`0°` to `90°`) servos at custom speeds.
     - `self.robot.perform_gesture`: Trigger multi-keyframe animations (`nod`, `shake`, `happy_dance`, `robot_dance`, `look_around`, `panic`, `center`).
     - `self.robot.set_led_color` / `self.robot.set_led_side_color`: Set all 12 RGB LEDs or left/right 6-LED strips independently (`0-168` per channel). Custom LED colors set by the AI are preserved across states until turned off (`0, 0, 0`).
     - `self.robot.set_emotion`: Change facial emotion on screen.
     - `self.camera.take_photo`: Captures a JPEG photo from the CoreS3 GC0308 camera and analyzes it with OpenAI Vision (`gpt-4o-mini` / `gpt-4o`).
     - `self.robot.create_reminder` / `get_reminders` / `stop_reminder`, `self.audio_speaker.set_volume`, `self.screen.set_brightness`.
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

API clients must use the verified HTTPS connection and keep the secure session cookie from `POST /api/login` (JSON field `password`). Every POST requires `Content-Type: application/json` and `X-StackChan: 1`. Send an empty JSON object for `/api/logout` or `/api/test_hardware`.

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
| SSIDs, base URL, models, voice, prompt and wake word | Readable JSON |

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

Generate the key only once. The command refuses to overwrite the Git-ignored file `.private/backup_key.bin`. Archive this file securely and separately from the card. Use a distinct key per device. Devices sharing a key can decrypt each other's backups.

The helper uses esptool 5 to check for a blank partition or a matching key before flashing. If the check fails, it stops without writing. Use the original key file to recover an existing backup. Standard `idf.py flash` and `idf.py merge-bin` never include the private key file.

**Changing keys can make old backups permanently unreadable.** To intentionally switch from a generated device key to a local key, first check that all settings and the HTTPS identity are present in NVS. Remove the old card, then use `python backup_key.py flash -p PORT --replace-key` without erasing NVS. Reboot with a fresh card to save a new backup. Keep the old card and any archived key until the new backup has been verified.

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
source links in RAM. Open `SETUP -> GPT-Live -> OpenAI API`, scan the QR code, then select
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
neon strips in sync with the beat for 45 seconds by default (`stop=true` ends early). Wake STT is paused
for the dance; listening and thinking LED patterns are overridden. See
[v1.8.9 dance notes](../docs/DANCE_v1.8.9.md).

## Deterministic idle camera tracking (v1.8.7)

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
