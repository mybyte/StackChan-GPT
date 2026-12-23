import os
import subprocess
import json


def apply_repo_patch(path, patch_path):
    # Normalize Windows patch checkouts in memory; Git still handles the
    # dependency's own checkout line-ending rules.
    patches = []
    for filename in patch_path if isinstance(patch_path, list) else [patch_path]:
        with open(filename, "rb") as patch_file:
            patches.append(patch_file.read().replace(b"\r\n", b"\n"))

    command = ["git", "-C", path, "apply"]
    # Existing builds may already have the base patch. Verify the entire
    # applied prefix before applying any remaining patches in one operation.
    for split in range(len(patches), -1, -1):
        if split and subprocess.run(
            command + ["--reverse", "--check", "-"],
            input=b"".join(patches[:split]), capture_output=True
        ).returncode:
            continue
        if split == len(patches):
            print(f"Patches already applied to {path}")
            return
        remaining = b"".join(patches[split:])
        if subprocess.run(command + ["--check", "-"], input=remaining, capture_output=True).returncode == 0:
            subprocess.run(command + ["-"], input=remaining, check=True)
            print(f"Applied patches to {path}")
            return
        break

    raise RuntimeError(
        f"Patch {patch_path} cannot be applied to {path}. Resolve the dependency changes before retrying."
    )


def clone_or_update_repo(
    repo_url, path, ref=None, with_submodules=False, patch_path=None
):
    if not os.path.exists(path):
        subprocess.run(["git", "clone", repo_url, path], check=True)
    else:
        subprocess.run(["git", "-C", path, "fetch"], check=True)

    if ref:
        subprocess.run(["git", "-C", path, "checkout", ref], check=True)

    if with_submodules:
        subprocess.run(
            ["git", "-C", path, "submodule", "update", "--init", "--recursive"],
            check=True,
        )

    if patch_path:
        apply_repo_patch(path, patch_path)


def fetch_dependencies():
    script_dir = os.path.dirname(os.path.abspath(__file__))
    config_path = os.path.join(script_dir, "repos.json")

    with open(config_path) as f:
        repos = json.load(f)

    for repo in repos:
        repo_path = os.path.join(script_dir, repo["path"])
        branch = repo.get("branch")
        with_submodules = repo.get("with_submodules", False)
        patch = repo.get("patch")
        if patch:
            patch = [os.path.join(script_dir, p) for p in (patch if isinstance(patch, list) else [patch])]
        clone_or_update_repo(repo["url"], repo_path, branch, with_submodules, patch)


if __name__ == "__main__":
    fetch_dependencies()
