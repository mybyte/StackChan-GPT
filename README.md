# StackChan-GPT

<img src="docs/agent_ai.png" width="300" alt="The Agent.ai app on StackChan">

Firmware that makes an [M5Stack StackChan](https://github.com/m5stack/StackChan) (CoreS3) a voice assistant. The robot talks to the OpenAI API, or a compatible service, directly.

This is a fork of [j15marti/StackChan-GPT](https://github.com/j15marti/StackChan-GPT), which added the direct OpenAI integration to M5Stack's firmware. It starts from that project's v1.8.11 and adds security, a choice of services and a more configurable assistant.

> **Build from source.** `StackChan-GPT-v1.8.11.bin` in this repository and the M5Burner image are the original project's release. They contain none of the changes below.

## What this fork changes

### Security

| | Original v1.8.11 | This fork |
| --- | --- | --- |
| Settings web page | Plain HTTP without a password | HTTPS with a per-robot certificate and an admin password |
| Server certificates | Not checked | Always checked. Only HTTPS and WSS are accepted |
| Bluetooth | Could change the API key and server address | Wi-Fi setup only |
| microSD card | API key and Wi-Fi passwords in plain text | Secrets and conversation recaps encrypted with a key kept on the robot |
| Extra network features | Avatar and Dance remote control, ESP-NOW remote, App Center, EzData, Xiaozhi update checks | Removed |

The portal shows its certificate fingerprint on the robot's screen, asks for a code from that screen on first use, limits failed sign-ins and expires sessions. The build refuses insecure TLS settings. See [HTTPS and admin access](firmware/README.md#https-and-admin-access) and [encrypted backup](firmware/README.md#method-3-encrypted-microsd-backup).

**What is still exposed**

- Secure boot and flash encryption are off. Someone holding the robot can read its settings, API key and backup key from flash, and with that key decrypt the card.
- Bluetooth Wi-Fi setup needs no pairing. While it is running, anyone in range can send the robot Wi-Fi credentials.
- The system prompt on the microSD card is not encrypted, so you can edit it there. Settings that are not secret, such as Wi-Fi names and the server address, are readable too.

### Your choice of services

- **Main endpoint.** Set the HTTPS base URL, API key and models used for chat, transcription and speech.
- **Separate speech server (optional).** Use your own text-to-speech service. It receives the reply text and never your API key, so it must accept requests without one.
- **Separate wake-check server (optional).** Its own URL, model and key for confirming the wake phrase.
- **Private certificate authority.** Add your own root certificate to [reach services on your network](firmware/README.md#private-cas-for-custom-openai-endpoints).

A replacement server has to support the calls you use. The speech server must return [raw 24 kHz PCM](firmware/README.md#streaming-speech), and web search needs the Responses API.

### Personality and memory

- **Editable system prompt.** Edit it in the portal or in `system_prompt.txt` on the microSD card. Changes apply on the next turn, without reflashing.
- **Date and time.** The model is told the robot's local time.
- **Longer conversations.** The original kept the last eight messages. This fork keeps the whole conversation and summarizes it in the background once it gets large.
- **Fresh starts with recaps.** After a quiet spell a new conversation begins, carrying short recaps of earlier ones. They are saved on the card, encrypted.
- Both limits are set in the portal. See [conversation memory](firmware/README.md#conversation-memory).

### Wake word and controls

- **Your own wake phrase.** Train it with [Wake Studio](firmware/wakeword/README.md). Detection runs on the robot, with "Hi StackChan" as the fallback.
- **Fewer false wakes.** By default the transcription service confirms the phrase before the robot starts listening.
- **Tuning in the portal.** Sensitivity, noise gate, audio filters and test tools.
- **Head tap.** Interrupt a spoken reply, or cancel listening and thinking.

### Face and voice

- [Custom avatars](firmware/avatars/README.md) from your own PNG artwork, loaded from the microSD card.
- The whole reply goes to the speech service at once, for natural intonation, and playback starts while it downloads.

### Upkeep

- **Updates over Wi-Fi.** Upload a new firmware image in the portal.
- **A `stackchan` command** to build, inspect and deploy, and to test wake models.
- **A desktop [simulator](simulator/README.md)** and tests that run on your computer.
- **Lower internal memory use**, which limits what the firmware can run at once.

Servo gestures, LEDs, camera vision, web search, reminders, [music dance](docs/DANCE_v1.8.9.md), rest movement and GPT-Live come from the original.

## Getting started

You need a StackChan, an API key, 2.4 GHz Wi-Fi and ESP-IDF v6.1. A microSD card is needed for backups, the system prompt, recaps, custom wake words and avatars.

### First install (USB)

This fork uses a different partition table, so the first install must be a full flash rather than an app-only update. If you want to be able to recover the backup and recaps after erasing the chip, [create your backup key](firmware/README.md#choose-how-to-provision-the-backup-key) first.

```sh
cd firmware
python3 ./fetch_repos.py
idf.py build
idf.py -p PORT flash monitor
```

On the robot, connect Wi-Fi under **SETUP → Wi-Fi**, then open **SETUP → Agent.ai → OpenAI API**. Scan the QR code, check that the certificate fingerprint matches the screen, choose a password and enter your API key.

### Updates

Upload `build/stack-chan.bin` under **Firmware update** in the portal, or use the `stackchan` command from the repository root. It can build in Docker (`espressif/idf:v6.1`):

```sh
./stackchan build-app --target mybot --docker
./stackchan device setup-usb
./stackchan device deploy --manifest firmware/build/stackchan/mybot/BUILD/manifest.json --via usb --port PORT --execute
```

On Windows use `.\stackchan.cmd`. USB writes also need `esptool` on your PATH. Without `--execute`, `deploy` only checks the build.

### Local checks

Run these commands from the project root. Add `--help` to any command for options. The tools report JSON on standard output and return a nonzero exit code for failed checks.

| Task | Example |
| --- | --- |
| [Check the newest local build](.agents/skills/stackchan-build/SKILL.md) and its last deployment receipt | `./stackchan build verify --target mybot --patches` |
| [Reproduce the dependency checkout](.agents/skills/stackchan-dependencies/SKILL.md) in temporary storage | `./stackchan patches verify` |
| [Match a fresh USB boot announcement](.agents/skills/stackchan-device/SKILL.md) after an uncertain install | `./stackchan device verify --target mybot --wait 120` |
| [Trace a wake attempt](.agents/skills/stackchan-diagnose/SKILL.md) without printing raw serial data | `./stackchan device diagnose --profile wake --seconds 60` |
| [Run the five regression suites](.agents/skills/stackchan-test/SKILL.md) and fail on skipped coverage | `./stackchan test --all --strict --sanitizers` |
| [Exercise timer recovery](.agents/skills/stackchan-sim-smoke/SKILL.md) with a disposable emulator build | `./stackchan sim scenario timers --sd-pack PACK.sca` |
| [Compare wake settings](.agents/skills/stackchan-wake-eval/SKILL.md) using held-out clips | `./stackchan wake sweep --model MODEL.bin --corpus DIR --continuous` |
| [Profile memory and reply latency](.agents/skills/stackchan-profile/SKILL.md) | `./stackchan profile --log current.log --baseline previous.log` |
| Measure host allocations in the firmware PCM pump | `./stackchan profile --benchmark speech --seconds 900` |
| Model a pause in speech delivery offline | `./stackchan speech probe --fixture stalled` |

Build verification checks local evidence. USB verification listens for a new build identifier and never flashes or resets the board. A running robot can be silent once its startup announcements end.

### Simulator

With Node.js 22.12 or newer, run `npm ci` and `npm start` in `simulator/`. The [guide](simulator/README.md) is in German. The bundled firmware image is older than the current source, so open your own build to test changes.

## Repository layout

| Folder | Contents |
| --- | --- |
| `firmware/` | Robot firmware. Setup and features are described in [its README](firmware/README.md) |
| `tools/` | The `stackchan` command |
| `simulator/` | Desktop simulator |
| `docs/` | Design and release notes |
| `app/`, `server/`, `remote/` | M5Stack's phone app, server and remote, unchanged here |

## License

StackChan-GPT original modifications are MIT (`Copyright (c) 2026 StackChan-GPT Contributors`). This project is a modified fork of [M5Stack StackChan](https://github.com/m5stack/StackChan) (MIT, `Copyright (c) 2026 M5Stack Technology CO LTD`). See [LICENSE](LICENSE), third-party attribution in [NOTICE](NOTICE), and website-ready copy in [docs/LICENSE_WEBSITE.md](docs/LICENSE_WEBSITE.md). This firmware is not affiliated with or endorsed by OpenAI; users supply their own API key.
