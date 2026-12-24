# Custom microSD avatars

Agent.ai loads custom artwork and animation from the microSD card. Use firmware with avatar support. Once that firmware is installed, you can build, replace, or switch avatars from the card. [Firmware build and flash instructions](../README.md#build--flash-instructions)

## 1. Export your artwork

Use any drawing or animation tool that exports PNG. Make each frame a full 320 × 240 image. Transparent pixels become black when packed. Keep the face in the same position between frames and reuse the background to reduce the pack size.

In the `firmware` directory, create a source folder such as `frames`. Put PNG sequences in lowercase folders named for each reaction. Start with one PNG in `neutral`. Add `listening`, `speaking`, and `thinking` next if you want distinct conversation states. Each supplied folder needs 1–64 frames. The packer plays frames in filename order, so use zero-padded names such as `001.png` and `002.png`.

```text
frames/
  neutral/001.png
  listening/001.png
  speaking/001.png
  speaking/002.png
  timing.json
```

Each clip loops while active. Frames last 125 ms by default. To set a uniform duration for a supplied clip, put a `timing.json` file in the source folder. Durations are whole milliseconds from 50 to 3000.

```json
{
  "neutral": 240,
  "speaking": 90
}
```

Every omitted reaction uses the first neutral frame as a still image. Use only these names for clip folders, emotion tags, and timing entries.

| Kind | Clip names |
| --- | --- |
| Conversation | `neutral`, `listening`, `thinking`, `speaking` |
| Expressions | `happy`, `laughing`, `angry`, `sad`, `crying`, `sleepy`, `doubtful`, `smug`, `wink`, `love`, `surprised`, `scared`, `confused`, `annoyed`, `bored`, `rollingeyes`, `suspicious`, `embarrassed`, `dizzy`, `sick`, `cool`, `greedy`, `furious`, `evil`, `shocked` |
| Reactions | `cheering`, `waving`, `facepalm`, `shrug`, `thumbsup`, `dancing`, `toasting` |

## 2. Pack and preview

Run the packer from `firmware`.

```sh
python -m pip install "Pillow>=9.1"
python tools/pack_avatar.py frames avatars/robot.sca
```

The `.sca` pack uses a shared palette of up to 256 colors and must fit within 768 KiB. If it exceeds the limit, shorten clips, reuse static areas, or simplify gradients and noisy textures. Review the packed colors and playback by opening [preview.html](preview.html) in a browser and choosing **Open pack**. The preview reads the file locally.

## 3. Install and try it

1. Make an `avatars` folder at the root of the microSD card and copy `robot.sca` into it.
2. Save `robot` on its own line in a plain text file named `active.txt` in the same folder. The selector holds the pack's basename, with 1–8 ASCII letters, digits, underscores, or hyphens.
3. Insert the card, restart StackChan, and open **Agent.ai**. Look for the idle face, start listening, and ask a short question to exercise the conversation clips.

```text
<microSD>/avatars/
  active.txt
  robot.sca
```

A specific expression can take priority over the conversation state. Trigger one with `self.robot.set_emotion` or a leading tag such as `[wink]` in a text reply. Captions are drawn by the firmware.

Keep several packs on the card and change `active.txt` to switch between them at the next restart. If Agent.ai shows the built-in face, check that the card is readable, the name in `active.txt` matches the file, and the pack opens in the preview. Removing `active.txt` restores the built-in face. SETUP always uses the built-in face.
