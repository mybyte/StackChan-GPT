"""Read-only checks of release evidence and the nested firmware checkout."""
import os
from pathlib import Path
import re
import subprocess
import tempfile

import device
import firmware
from common import CommandError, FIRMWARE, ROOT, excluded, input_file, read_json, run

# fetch_repos.py also supports shallow fetches without a local tag.
PINNED_COMMITS = {"v2.5.2": "49b4380b3faa0ceadd28a3e78aaf0f311c46c57e"}


def register_commands(commands):
    build = commands.add_parser("build", help="Verify an existing complete application build")
    check = build.add_subparsers(required=True).add_parser("verify", help="Check build and deployment evidence")
    source = check.add_mutually_exclusive_group(required=True)
    source.add_argument("--target", help="Newest build for this target in the current checkout")
    source.add_argument("--manifest", type=Path, help="Specific build manifest to validate")
    check.add_argument("--wake-model", type=Path, help="Require this exact embedded fallback model")
    check.add_argument("--patches", action="store_true", help="Also replay and verify the nested patch series")
    check.set_defaults(handler=verify_build)
    patches = commands.add_parser("patches", help="Check dependency reproducibility")
    verify = patches.add_subparsers(required=True).add_parser("verify", help="Compare nested sources to replay")
    verify.set_defaults(handler=verify_patches)


def latest_manifest(target):
    if not firmware.TARGET_NAME.fullmatch(target):
        raise CommandError("Use the lowercase robot name from build-app.")
    parent = FIRMWARE / "build/stackchan" / target
    # Compare start times, not directory mtimes or random suffixes of concurrent builds.
    candidates = []
    for path in parent.glob("*/manifest.json"):
        if excluded(path) or not path.resolve().is_relative_to(parent.resolve()):
            continue
        data = read_json(path)
        if not isinstance(data, dict) or data.get("target") != target or type(data.get("started_ns")) is not int:
            raise CommandError("An invalid target manifest prevents automatic selection. Specify --manifest.")
        candidates.append((data["started_ns"], path))
    if not candidates:
        raise CommandError("No complete application manifest found for that target.")
    candidates.sort()
    if len(candidates) > 1 and candidates[-2][0] == candidates[-1][0]:
        raise CommandError("Build start times are ambiguous. Specify --manifest.")
    return candidates[-1][1]


def receipt_status(manifest):
    receipt = device.deployment_receipt(manifest["target"])
    if receipt is None:
        return {"found": False}
    same = receipt["app_elf_sha256"] == manifest["app_elf_sha256"]
    return {"found": True, "same_app": same, "boot_verified": receipt.get("boot_verified") is True,
            "newer_build": receipt["started_ns"] > manifest["started_ns"]}


def verify_build(args):
    path = args.manifest or latest_manifest(args.target)
    manifest, directory = firmware.validate_artifacts(path)
    failures = []
    report = {"target": manifest["target"], "manifest": str(path.resolve()),
              "artifacts_verified": True, "app_elf_sha256": manifest["app_elf_sha256"],
              "app_bytes": manifest["images"]["app"]["bytes"]}
    before = manifest.get("inventory")
    if not isinstance(before, list) or not before or any(not isinstance(item, dict) for item in before):
        raise CommandError("The manifest has no usable worktree inventory.")
    try:
        same, current = firmware.source_comparison(manifest)
        report["build_inputs_current"] = same
        report["sources_current"] = same and current == before
        if not same:
            failures.append("The compiled sources or local build inputs have changed.")
        if current != before:
            # Only emit paths from the live inventory. Do not copy arbitrary
            # manifest fields or content fingerprints into a diagnostic.
            report["changed_worktrees"] = [entry["checkout"] for entry in current if entry not in before]
            remaining = {entry["checkout"] for entry in current}
            report["removed_worktrees"] = sum(entry.get("checkout") not in remaining for entry in before)
            failures.append("The worktree inventory has changed. Reconcile before deployment.")
    except (CommandError, OSError, TypeError, KeyError, ValueError):
        report["sources_current"] = False
        failures.append("Sources, worktrees or build inputs could not be verified.")
    if any(entry.get("available") is not True for entry in before):
        failures.append("One or more worktrees were unavailable at build time.")
    receipt = report["deployment"] = receipt_status(manifest)
    if receipt["found"] and receipt["newer_build"] and not receipt["same_app"]:
        failures.append("A newer build has been used for this target.")
    expected = args.wake_model or (Path(manifest["wake_model"]) if manifest["wake_model"] else None)
    report["custom_fallback"] = bool(manifest["wake_model"])
    if expected:
        model = input_file(expected)
        matches = (bool(manifest["wake_model"]) and model.stat().st_size == 74000
                   and model.read_bytes() in (directory / "app.bin").read_bytes())
        report["wake_model_verified"] = matches
        if not matches:
            failures.append("The expected fallback model is missing from the application.")
    if args.patches:
        report["patches"] = verify_patches(args)
        if not report["patches"]["passed"]:
            failures.append("The nested checkout differs from the patch series.")
    return {**report, "passed": not failures, "failures": failures}


def git_input(repo, args, data, label):
    try:
        return subprocess.run(["git", "-C", str(repo), *args], input=data, stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL, check=True, timeout=90).stdout
    except (OSError, subprocess.SubprocessError):
        raise CommandError(label) from None


def index_entries(repo):
    entries = {}
    raw = firmware.git(repo, "ls-files", "-s", "-z", "--", ".", *firmware.EXCLUDE)
    for record in raw.split("\0"):
        if not record:
            continue
        meta, name = record.split("\t", 1)
        mode, oid, stage = meta.split()
        if stage != "0":
            raise CommandError("Resolve nested checkout conflicts before verifying the series.")
        if not excluded(name):
            entries[name] = (mode, oid)
    return entries


def replay_series(nested, base, patches):
    # All index updates and new Git objects stay in the temporary repository.
    objects = firmware.git(nested, "rev-parse", "--path-format=absolute", "--git-path", "objects").strip()
    with tempfile.TemporaryDirectory(prefix="stackchan-patches-") as temp:
        scratch = Path(temp)
        run(["git", "init", "-q", str(scratch)], "Initialize patch replay")
        (scratch / ".git/objects/info/alternates").write_bytes((Path(objects).as_posix() + "\n").encode())
        run(["git", "-C", str(scratch), "read-tree", base], "Load the pinned dependency tree")
        for number, path in enumerate(patches, 1):
            data = input_file(path).read_bytes().replace(b"\r\n", b"\n")
            git_input(scratch, ["apply", "--cached", "--whitespace=nowarn", "-"], data,
                      f"Patch {number} could not be applied to the pinned dependency in series order.")
        return index_entries(scratch)


def compare_tree(nested, expected):
    indexed = index_entries(nested)
    dirty = set(firmware.git(nested, "diff", "--no-ext-diff", "--no-textconv", "--no-renames",
                             "--name-only", "-z", "--", ".", *firmware.EXCLUDE).split("\0"))
    files = {}
    for rel in firmware.targets(nested):
        name = rel.as_posix()
        path = nested / rel
        if path.is_symlink() or any(char in name for char in '\n\r"'):
            raise CommandError("Unsupported nested path or symbolic link.")
        if path.is_file():
            firmware.source_file(path, nested)
            mode = indexed.get(name, ("100644", None))[0]
            if os.name != "nt":
                mode = "100755" if path.stat().st_mode & 0o111 else "100644"
            files[name] = mode
    # Keep clean index blobs intact (including historical CRLF blobs). Let Git
    # apply the checkout's attributes to unstaged edits and untracked files.
    common = files.keys() & expected.keys()
    names = sorted(name for name in common if name not in indexed or name in dirty)
    data = "".join(name + "\n" for name in names).encode("utf-8", "surrogateescape")
    hashes = git_input(nested, ["hash-object", "--stdin-paths"], data,
                       "Could not compare the nested working files.").decode("ascii").splitlines()
    if len(hashes) != len(names):
        raise CommandError("Incomplete nested checkout comparison.")
    updated = dict(zip(names, hashes))
    changed = sorted(name for name in common
                     if expected[name] != (files[name], updated.get(name) or indexed[name][1]))
    missing = sorted(expected.keys() - files.keys())
    extra = sorted(files.keys() - expected.keys())
    return {"passed": not (changed or missing or extra), "files_compared": len(common),
            "changed": changed, "missing": missing, "extra": extra}


def verify_patches(_args):
    nested = ROOT / firmware.NESTED
    entries = [item for item in read_json(FIRMWARE / "repos.json")
               if isinstance(item, dict) and item.get("path") == nested.name]
    if len(entries) != 1 or not (nested / ".git").exists():
        raise CommandError("A single configured xiaozhi-esp32 checkout is required.")
    ref = entries[0]["branch"]
    if not re.fullmatch(r"v[0-9]+(?:\.[0-9]+){2}", ref):
        raise CommandError("Use a pinned dependency release.")
    base = PINNED_COMMITS.get(ref)
    if not base:
        base = firmware.git(nested, "rev-parse", "--verify", f"refs/tags/{ref}^{{commit}}").strip()
    series = entries[0]["patch"]
    if isinstance(series, str):
        series = [series]
    paths = [input_file(FIRMWARE / name) for name in series]
    if not paths or any(not p.is_relative_to((FIRMWARE / "patches").resolve()) for p in paths):
        raise CommandError("Expected an ordered series under firmware/patches.")
    expected = replay_series(nested, base, paths)
    return {"release": ref, "base": base, "patch_count": len(paths), **compare_tree(nested, expected)}
