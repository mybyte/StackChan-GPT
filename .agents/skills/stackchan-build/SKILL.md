---
name: stackchan-build
description: Build a complete StackChan ESP32-S3 application or verify its manifest, wake fallback and deployment history.
---

# Build StackChan firmware

Run commands from the project root. Use `sh ./stackchan` in a POSIX shell and `.\stackchan.cmd` in PowerShell.

1. Run `stackchan build-app --target NAME --preflight` through the wrapper to list uncommitted work in this checkout and its nested dependency. Review the firmware conversations for the target and resolve missing or conflicting changes before starting the build. A build compiles this checkout only, and edits in other worktrees do not affect it.
2. With the ESP-IDF environment active, run `stackchan build-app --target NAME`. If this machine uses the local ESP-IDF 6.1 Docker image, add `--docker`. Use `--wake-model FILE` for the target's intentional firmware fallback, `--sdkconfig FILE` for a selected local configuration, and `--sim-image` when the simulator needs a merged flash image. The checkout's local SDK defaults overlay is applied when present.
3. Keep the resulting manifest and standalone application together. Run `stackchan build verify --manifest FILE --patches` to validate the artifacts, source freshness, latest deployment receipt and [nested patch series](../stackchan-dependencies/SKILL.md). Add `--wake-model FILE` to require a specific embedded fallback. The microSD model takes precedence at runtime.
4. To audit the newest existing build use `stackchan build verify --target NAME`. A receipt records the last deployment attempt and may have an unconfirmed boot. Reconcile any changes and build fresh before installing. Use the [device skill](../stackchan-device/SKILL.md) with the explicit new manifest.
