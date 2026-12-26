# StackChan-GPT

## Build a complete application image for every firmware update

Patch-by-patch firmware updates are unreliable, especially when concurrent tasks start from different snapshots. Applying those patches in sequence can drop fixes, overwrite another task's changes or leave the installed app dependent on which patches were applied. Build a fresh, complete application image from the latest combined source for every firmware update. Ship that image as a standalone replacement for the installed app. Use OTA or app-only flashing for routine updates. Flash other partitions only when the change requires it.

Treat each firmware request as a change to the robot's latest combined working state. Review all available StackChan-GPT conversations relevant to that robot, including parallel work. Preserve previous features, fixes and device-specific choices unless the user explicitly supersedes them.

Before flashing, uploading via OTA or handing off an image for installation, verify those changes in the actual code. Check the primary checkout and active worktrees, including staged, unstaged and untracked work in both `firmware/` and the separate `firmware/xiaozhi-esp32/` repository. Respect the user's secret and `.env` exclusions throughout.

Include all intended changes for the target robot. Keep unrelated experiments separate. If conversation history is unavailable, use the code, diffs and handoff notes to verify coverage. Resolve discrepancies before deployment. If the intended state is still unclear, pause the upload and identify the specific gap.

Build fresh from that combined state and deploy only the image from that build. Immediately before uploading, check for intervening changes or a newer deployment from another conversation. If the build is out of date, reconcile and rebuild. Never fall back to an older binary after a build failure.

## Project skills

Use the matching skill and its StackChan CLI command for repeatable project work. From the project root run `.\stackchan.cmd` in PowerShell or `sh ./stackchan` in a POSIX shell. Check the command's `--help` for current options.

Do not import CLI internals from inline scripts. When a recurring operation is missing, extend the shared CLI with a tested command and update the corresponding skill. Reserve ad-hoc scripts for genuinely exploratory analysis. During a read-only investigation, report a missing command without changing the project.

- [Build StackChan firmware](.agents/skills/stackchan-build/SKILL.md)
- [Inspect or deploy to StackChan](.agents/skills/stackchan-device/SKILL.md)
- [Evaluate a wake model](.agents/skills/stackchan-wake-eval/SKILL.md)
- [Smoke-test the simulator](.agents/skills/stackchan-sim-smoke/SKILL.md)
- [Run regression suites](.agents/skills/stackchan-test/SKILL.md)
- [Diagnose boot, wake and dialogue behavior](.agents/skills/stackchan-diagnose/SKILL.md)
- [Profile resources and speech delivery](.agents/skills/stackchan-profile/SKILL.md)
- [Verify the nested dependency patches](.agents/skills/stackchan-dependencies/SKILL.md)
