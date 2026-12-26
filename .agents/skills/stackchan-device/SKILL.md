---
name: stackchan-device
description: Inspect a StackChan over USB or its HTTPS admin portal, monitor boot and wake events, and verify an authorized app-only deployment.
---

# Inspect or deploy to StackChan

Run commands from the project root. Use `sh ./stackchan` in a POSIX shell and `.\stackchan.cmd` in PowerShell in place of `stackchan` below.

- If the CLI reports missing USB serial support, run `stackchan device setup-usb`. USB writes also require Espressif's `esptool` on PATH.
- Use `stackchan device inspect` to list USB ports, or add `--port PORT --seconds 30` for boot and wake event counts. For an authenticated portal query, use `stackchan device inspect --url HTTPS_ORIGIN`. The command accepts a terminal prompt or a provisioned password variable by key name via `--password-env KEY`. Supply `--ca-file FILE` when the portal uses a private CA.
- For an authorized installation, confirm the robot and latest intended changes with the [build skill](../stackchan-build/SKILL.md). Run `stackchan device deploy --manifest FILE --via usb --port PORT` or `stackchan device deploy --manifest FILE --via ota --url HTTPS_ORIGIN` to check the artifact and source. Before OTA, check that the target already has the required bootloader, partition table, and assets.
- Add `--execute` when the user has authorized the installation. Report success only with confirmed boot evidence. After OTA, authenticated `device inspect` must show the expected application ID and confirmation.
- If USB readback succeeded but boot is uncertain, run `stackchan device verify --target NAME --wait 120` to match the deployment receipt, or replace `--target NAME` with `--manifest FILE` for a specific build. Use `--port PORT` for multiple boards or a separate USB adapter. Wait for `boot_verified: true`. This passive check makes no writes and can verify an older installation after sources change.
- A silent port can mean the startup announcement has already passed. Start monitoring before a coordinated restart. Investigate disconnects, bootloader mode, panic or a mismatch with the [diagnostic skill](../stackchan-diagnose/SKILL.md) before considering any further write.
