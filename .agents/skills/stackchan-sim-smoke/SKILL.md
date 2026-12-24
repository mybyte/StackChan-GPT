---
name: stackchan-sim-smoke
description: Run the StackChan simulator smoke test with its bundled setup or verify a specified firmware and virtual microSD avatar pack.
---

# Smoke-test the simulator

Run commands from the project root. Use `sh ./stackchan` in a POSIX shell and `.\stackchan.cmd` in PowerShell in place of `stackchan` below.

- Run `stackchan sim smoke` for the bundled simulator smoke test.
- Run `stackchan sim smoke --firmware IMAGE --sd-pack PACK.sca` for a custom build and pack. Use the [build skill](../stackchan-build/SKILL.md) with `--sim-image` to create the merged flash image.
- For an already prepared simulator, use `--prepared` to skip setup. The simulator needs its locked dependencies and a graphical session. Use the run's JSON result and screenshot as the evidence for what displayed. Each run uses a fresh simulator profile.
