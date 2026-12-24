---
name: stackchan-device
description: Inspect a StackChan over USB or its HTTPS admin portal, monitor boot and wake events, and verify an authorized app-only deployment.
---

# Inspect or deploy to StackChan

Run commands from the project root. Use `sh ./stackchan` in a POSIX shell and `.\stackchan.cmd` in PowerShell in place of `stackchan` below.

- If the CLI reports missing USB serial support, run `./stackchan device setup-usb`. USB writes also require Espressif's `esptool` on PATH.
- Use `stackchan device inspect` to list USB ports, or add `--port PORT --seconds 30` for boot and wake event counts. For an authenticated portal query, use `stackchan device inspect --url HTTPS_ORIGIN`. The command accepts a terminal prompt or a provisioned password variable by key name via `--password-env KEY`. Supply `--ca-file FILE` when the portal uses a private CA.
- For an authorized installation, confirm the robot and latest intended changes with the [build skill](../stackchan-build/SKILL.md). Run `stackchan device deploy --manifest FILE --via usb --port PORT` or `stackchan device deploy --manifest FILE --via ota --url HTTPS_ORIGIN` to check the artifact and source. Before OTA, check that the target already has the required bootloader, partition table, and assets.
- Add `--execute` when the user has authorized the installation. Report success only when the command reports `boot_verified: true`. If an upload was accepted or readback passed and boot is unverified, use inspect to establish the running state before retrying.
