# StackChan-GPT (`GPT-Live` OpenAI Integration)

<img src="https://github.com/j15marti/StackChan-GPT/blob/main/docs/agent_ai.png?raw=true" width="300" alt="StackChan-GPT">

This repository contains the official [m5stack/StackChan](https://github.com/m5stack/StackChan) firmware modified to use the **OpenAI API** directly when the **`GPT-Live`** (`Agent.ai`) app is selected on the device, without signing into or activating against the original Xiaozhi / M5Stack AI server.

## Desktop simulator

Run the [StackChan Simulator](simulator/README.md) on Windows, Linux or macOS with Node.js 22.12 or newer. In `simulator/`, run `npm ci` followed by `npm start`. It boots the bundled v1.8.11 image locally and supports a mouse-operated 3D model, audio devices and an optional webcam. The simulated board automatically uses the computer’s internet connection over virtual Wi-Fi. The network menu also offers local API and LAN access or offline mode. Use test data only. This image uses plaintext backups.

## HTTPS administration (source build)

**The bundled v1.8.11 binary predates the security changes.** Build and flash the [current firmware](firmware/README.md#build--flash-instructions) to use verified HTTPS/WSS, the device-specific certificate, and password-protected administration.

Open **SETUP → Agent.ai → OpenAI API** on the device. Scan the HTTPS QR code, compare the certificate fingerprint on the display, and enter the setup code to choose an admin password. See [HTTPS setup and private CAs](firmware/README.md#https-and-admin-access).

## Quick Flash (`StackChan-GPT-v1.8.11.bin`)

**Legacy image.** This release writes plaintext backups. Remove any card containing an encrypted backup before running older firmware to prevent it from overwriting the backup.

**Easiest method:** Download/flash the firmware from the [`m5stack burner page`](https://burner.m5stack.com/device/stackchan)

**From terminal:**
A pre-built merged firmware image for the 16 MB ESP32-S3 board ([`StackChan-GPT-v1.8.11.bin`](StackChan-GPT-v1.8.11.bin)) is included in the repository root:

```bash
esptool.py --chip esp32s3 -p /dev/cu.usbmodem* -b 460800 write_flash 0x0 StackChan-GPT-v1.8.11.bin
```

Flashing this merged image at `0x0` overwrites the NVS settings area. The binary contains no API key or Wi-Fi credentials. See [v1.8.9 dance notes](docs/DANCE_v1.8.9.md), [v1.8.7 web search notes](docs/WEB_SEARCH_v1.8.7.md), and [idle camera notes](docs/IDLE_CAMERA_TRACKING_v1.8.7.md).

<img src="https://github.com/j15marti/StackChan-GPT/blob/main/docs/settings_page.png?raw=true" width="300" alt="Settings_Page">
<img src="https://github.com/j15marti/StackChan-GPT/blob/main/docs/settings2.png?raw=true" width="300" alt="Settings_Page">
## Settings persistence (NVS + microSD)

The current source build keeps settings in the ESP32's NVS and saves a version 2 backup to `/sdcard/stackchan_config.json`. AES-256-GCM protects Wi-Fi passwords, the OpenAI API key and the HTTPS certificate and private key. Network names, the API base URL, prompts and other settings remain readable. Use the HTTPS portal to change the base URL.

**First installation requires the new partition table.** An app-only update cannot add the separate `backup_key` partition. Build from source and choose how to store the key before first boot.

- **For ordinary updates**, use `idf.py flash`. On first boot the device generates a key in the blank partition. OTA and ordinary updates preserve it.
- **For recovery after a full chip erase**, [provision and securely archive a key](firmware/README.md#method-3-encrypted-microsd-backup) before creating the backup. A full erase destroys the device's copy. The card alone cannot recover it.

Encryption protects the removable card only. Anyone able to read internal flash can still read the settings and key.

The firmware imports older plaintext backups on boot. Check the card for leftover plaintext files after migration. Deleting a file may leave recoverable data on the card.

## Highlights (`v1.8.11`)

- **Configurable Rest Movement (`SETUP -> Agent.ai -> Movement`)**: Choose how much head movement StackChan performs during rest periods when no chat input or output is active: **None** (no movement), **Little** (brief movement every 5 minutes for $\le$ 10 seconds), **Medium** (brief movement every 3 minutes for $\le$ 20 seconds), or **High** (continuous idle movement).

- **Lower-latency OpenAI voice output**: Non-live models now request OpenAI Speech API audio as raw 24 kHz PCM and stream it directly to the CoreS3 speaker. This removes Ogg demuxing and Opus decoding. GPT-Live continues to use OpenAI's direct speech-to-speech PCM stream.

- **Beat-synced music dance**: Say “dance” / “dance to the music” to call `self.robot.dance`. Mic PCM onset energy estimates BPM (default 120), then the head alternates up/down for 16 beats and right/left for 16, while left/right neon halves flash red → blue → green → purple. Default duration **45 s** (`stop=true` ends early). Listening/thinking LEDs are overridden for the dance. See [docs/DANCE_v1.8.9.md](docs/DANCE_v1.8.9.md).



See [`firmware/README.md`](firmware/README.md) for complete setup, OpenAI API connection methods, build, and flash instructions.

## License

StackChan-GPT original modifications are MIT (`Copyright (c) 2026 StackChan-GPT Contributors`). This project is a modified fork of [M5Stack StackChan](https://github.com/m5stack/StackChan) (MIT, `Copyright (c) 2026 M5Stack Technology CO LTD`). See [LICENSE](LICENSE), third-party attribution in [NOTICE](NOTICE), and website-ready copy in [docs/LICENSE_WEBSITE.md](docs/LICENSE_WEBSITE.md). This firmware is not affiliated with or endorsed by OpenAI; users supply their own API key.
