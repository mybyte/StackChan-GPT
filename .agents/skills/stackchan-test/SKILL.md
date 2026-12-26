---
name: stackchan-test
description: Run StackChan regression suites, select relevant coverage, check sanitizer results and report any skipped tests.
---

# Run StackChan tests

From the StackChan-GPT checkout use `.\stackchan.cmd` in PowerShell or `sh ./stackchan` in a POSIX shell in place of `stackchan` below.

Run `stackchan test --all` for the integrated regression suite. Use `--strict` to make skipped cases fail the run. For targeted checks repeat `--suite` as needed.

- `host` builds the C++ tests. Add `--sanitizers` for ASan and UBSan. The automatic backend prefers a prepared native CMake installation and otherwise uses the local ESP-IDF 6.1 Docker image and cached dependencies. Use `--host docker` to reproduce that build.
- `portal` covers the admin UI. `simulator` runs the Node simulator tests. Use the [simulator skill](../stackchan-sim-smoke/SKILL.md) for a firmware boot or full interaction scenario.
- `cli` tests the shared tools. `python` covers the firmware's training, packing and provisioning utilities.

Read each suite's pass, fail and skip counts. If coverage is incomplete, report the reason. For missing optional host libraries, pass extracted sources with `--cjson-dir`, `--lvgl-dir` or `--mbedtls-dir` as appropriate. Do not equate mocked network, serial or audio tests with a hardware result.
