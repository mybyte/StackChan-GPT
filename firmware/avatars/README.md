# Custom microSD avatars

Agent.ai can play an animated face from the microSD card. [Build and flash the firmware from source](../README.md#build--flash-instructions). The bundled v1.8.11 image predates avatar support.

## Select an avatar

1. Create an `avatars` folder at the root of the card. Copy a pack such as `robot.sca` into it.
2. Save `robot` on its own line in `/avatars/active.txt`. Use the filename without the extension, with 1–8 ASCII letters, digits, underscores or hyphens.
3. Insert the card, restart StackChan and open **Agent.ai**. SETUP keeps the built-in face.

The firmware loads the selected pack into memory once. To switch packs, edit `active.txt` and restart. Remove the selector to restore the built-in face. StackChan also uses that face if it cannot load the pack.

## Make a pack

From the `firmware` directory, install Pillow and list the required reactions.

```sh
python -m pip install "Pillow>=9.1"
python tools/pack_avatar.py --help
```

Create one subfolder under `frames/` for each reaction. Put 1–64 PNG frames of 320 × 240 pixels in each folder, such as `frames/neutral/00.png` and `frames/neutral/01.png`. Frames play in filename order. A single frame works for a still expression. Then build the pack.

```sh
python tools/pack_avatar.py frames avatars/robot.sca
```

Frames last 125 ms by default. To change the timing, add `frames/timing.json` with entries such as `{"neutral":240,"speaking":90}` (50–3000 ms per frame). Reuse backgrounds to keep the pack within 768 KiB. Open [preview.html](preview.html) locally and choose **Open pack** to check the animations.

The neutral face switches to listening and speaking as you chat. A specific expression takes priority. Trigger one with the `self.robot.set_emotion` tool or a leading tag such as `[wink]` in a text reply.
