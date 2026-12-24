# Wake Studio

Collect samples for a custom StackChan wake phrase using a microphone or audio files. Each phrase has a separate library. Record and import as many examples as you like, limited by available storage.

## Open the app

Extract the ZIP first if you are using a packaged copy. Use a writable folder and keep the launcher beside the `wakeword` folder. Recording and importing require Python 3.10 or later and a current browser with Web Audio support. They work offline without installing any Python packages.

- **Windows** — Double-click **Wake Studio.cmd**.
- **macOS or Linux** — From the folder containing `wakeword`, run `python3 wakeword/studio.py`.

The launcher opens a private server on this computer at `127.0.0.1` and prints its address. If the browser does not open, paste that address into Chrome or Edge. Keep the terminal open while you work. Press Ctrl+C there to exit after training finishes.

## Collect examples

1. Select **Hey Bender** if present, or click **New phrase** and enter the words you want to say.
2. Select **Wake phrase**. Use **Choose microphone** to allow microphone access and select a device from the menu. If the browser already has permission, use the menu directly.
3. Click **Record take**. When the cue appears, say the phrase once at a normal volume, leaving a short pause at either end. Each take lasts 2.4 seconds. Try varying distance, speed and direction. Enable **Repeat takes** to keep recording with a brief break between takes. **Stop** discards the unfinished take.
4. To add files instead, click **Import clips** or drop multiple audio files onto the page. Use one example per file, up to 30 seconds. WAV is a reliable choice. MP3, FLAC, M4A and other formats depend on your browser. The app converts, trims or pads a copy to 16 kHz mono PCM16 and leaves original files alone.
5. Under **Other sounds**, add examples that should *not* wake the robot. For “Hey Bender”, try “Bender”, “Hey Blender”, normal conversation and room noise. Keep the full wake phrase out of this group.
6. Play the saved samples back. Delete mistakes with **×**. The app checks duration, level, clipping and duplicates. It cannot verify the words you spoke. Aim for roughly 0.3 to 1.4 seconds of speech in a positive example.

## Train and use a model

Click **Train model**, select the language of the comparison phrases and choose **Start training**. You can start with just one example. The app snapshots the selected phrase's two groups when you start. Edits during training are included in the next run.

Leave **My StackChan confirms wakes by transcription** checked for firmware with two-stage wake detection. Studio checks the first stage on clean audio at the device's candidate cutoff. Calibration, held-out tests and reserved speakers must each reach 80% detection with at most 1% false candidates. For example, 96 of 120 correct detections and one false candidate in 120 other clips pass. The second stage checks candidate audio against the active phrase using your configured transcription service. The validation run does not contact that service. For older single-stage devices, clear the checkbox to require zero false triggers and at least 75% detection at the stored cutoff.

For quiet recordings, training retains the original take and adds a louder copy, limited to 16× gain. The source WAV stays unchanged. Two-stage validation models the firmware's level adjustment after it detects sustained speech above the local noise floor. The firmware needs this update for live level adjustment. Installing a model alone cannot change how the microphone signal is processed.

The local CNN trainer mixes personal examples with its existing multi-speaker dataset. For every four personal recordings, rounded up, it reserves one of the 32 training slots for that class, up to eight slots. All examples in a group are eligible for sampling. Personal clips stay out of calibration and evaluation. The reserved-speaker figures measure performance on separate synthetic voices. Check actual performance on the robot in your room.

A new dataset uses the bundled 360 fictional speaker profiles, the local VoxCPM2 generator and an NVIDIA GPU with a CUDA driver on Windows or Linux. First setup uses `uv` and downloads several GB of dependencies and weights. If needed, install uv with `python -m pip install uv`. Cached voices can be reused. You can also collect samples on a computer without an NVIDIA GPU and copy the library to a training computer.

When checks pass, click **Download last model**. In the robot's HTTPS portal, open **Local wake word**, select the downloaded `wake.bin`, then click **Upload and activate**. The app never changes the robot itself. A failed training run leaves the previous successful model available. If validation fails, review the labels and add more varied examples or near misses.

## Files and privacy

Everything you record or import stays on the computer. The browser sends the processed audio to the loopback server. Personal clips are used for fitting the detector only. The speech generator receives the phrase text and uses its own speaker bank. Downloads for trainer setup do not include your recordings.

- `.private/wake-studio/` next to the launcher contains a folder for each phrase. Its `label.txt` identifies the phrase. The `positive/` and `negative/` folders hold the recordings and `wake.bin` is the latest successful model. The library persists after exit. Deleting a sample removes the library copy. Retrain to replace a model that used it.
- To move a collection, close the app and copy the desired phrase folder into the other installation's `.private/wake-studio/`. Keep its folder name. Avoid overwriting an existing collection. For a different library location, launch `python wakeword/studio.py --library "path/to/library"`.
- The optional local `trainer.json` in the library can point `resources` to an existing trainer's `.private` folder with `tts-venv`, `voice-cache` and optional `VoxCPM2`. A `dataset` path to a prepared German dataset with matching `label.txt` and `manifest.csv` allows direct retraining. These paths are specific to the machine.

## Command-line training

From the launcher's folder, replace `PATH_TO_PHRASE` with the folder containing the matching `label.txt`. Wake Studio passes this collection automatically when started from the app.

```text
python wakeword/build.py --samples "PATH_TO_PHRASE" --language de --transcription-check --output "custom.bin" -- "Hey Bender"
```

For a smaller GPU, add `--batch-size 4` or `--batch-size 1` before `--`. To reuse a prepared dataset with a configured Python interpreter, run the following command.

```text
python wakeword/train.py --data "PATH_TO_DATASET" --samples "PATH_TO_PHRASE" --detector cnn --transcription-check --output "custom.bin"
```

For manual setup, use Python 3.12 in a separate environment. Install CUDA-enabled PyTorch 2.8.0 and torchaudio 2.8.0, then run `python -m pip install -r wakeword/requirements.txt` and `python -m pip install --no-deps voxcpm==2.0.3`. Run the builder with that interpreter. The automatic setup uses the same packages.
