---
name: stackchan-build
description: Inventory StackChan firmware changes and build a fresh complete ESP32-S3 application for a specific robot.
---

# Build StackChan firmware

Run commands from the project root. Use `sh ./stackchan` in a POSIX shell and `.\stackchan.cmd` in PowerShell.

1. Run `stackchan build-app --target NAME --preflight` through the wrapper. Review the firmware conversations for the target and use the inventory to reconcile intended changes in both repositories and their active worktrees. Resolve missing or conflicting changes before starting the build.
2. With the ESP-IDF environment active, run `stackchan build-app --target NAME`. If this machine uses the local ESP-IDF 6.1 Docker image, add `--docker`. Use `--wake-model FILE` for the target's intentional firmware fallback, `--sdkconfig FILE` for a selected local configuration, and `--sim-image` when the simulator needs a merged flash image. The checkout's local SDK defaults overlay is applied when present.
3. Use the resulting manifest and app image together. If the build detects intervening source changes, review the inventory and build again. For installation, use the [device skill](../stackchan-device/SKILL.md).
