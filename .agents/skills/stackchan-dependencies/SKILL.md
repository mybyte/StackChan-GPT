---
name: stackchan-dependencies
description: Verify whether StackChan's ordered dependency patches reproduce the current xiaozhi-esp32 checkout, including local edits.
---

# Verify StackChan dependency patches

From the StackChan-GPT checkout use `.\stackchan.cmd` in PowerShell or `sh ./stackchan` in a POSIX shell in place of `stackchan` below.

Run `stackchan patches verify` after nested firmware changes or before handing off changes to the parent repository. The command reconstructs the pinned xiaozhi-esp32 release in a temporary Git repository, applies the patch series in configured order and compares it with the current working files. It does not fetch, switch branches, stage changes or update either real checkout.

Check `changed`, `missing` and `extra` paths. A failure during replay identifies the patch number. Reconcile intentional changes in the dependency and the parent patch series, preserving unrelated work. If the release pin changes, ensure its verified tag or matching commit is available locally.

For the staged and unstaged split and other active worktrees use `stackchan build-app --target NAME --preflight`. Run `stackchan build verify --manifest FILE --patches` to combine patch and artifact checks. Patch files reproduce dependency sources. Install only a fresh complete application via the [build skill](../stackchan-build/SKILL.md).
