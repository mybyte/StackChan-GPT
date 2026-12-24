import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
FIRMWARE = ROOT / "firmware"


class CommandError(Exception):
    pass


def excluded(path, *, public_certificate=False):
    for part in Path(path).parts:
        name = part.casefold()
        if (name.startswith(".env") or name.endswith(".env") or ".env." in name
                or name in {".git", ".private", "__pycache__", "backup_key.bin"}
                or name.endswith((".key", ".p12", ".pfx"))
                or not public_certificate and (name == "certs" or name.endswith(".pem"))):
            return True
    return False


def input_file(path, *, public_certificate=False):
    resolved = path.resolve()
    if (excluded(path, public_certificate=public_certificate)
            or excluded(resolved, public_certificate=public_certificate) or not resolved.is_file()):
        raise CommandError("An input file is missing or is excluded from this workflow.")
    return resolved


def run(command, label, *, cwd=None, timeout=None, capture=False):
    try:
        result = subprocess.run(
            command, cwd=cwd, stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE if capture else subprocess.DEVNULL,
            stderr=subprocess.DEVNULL, check=False, timeout=timeout,
        )
    except (OSError, subprocess.TimeoutExpired):
        raise CommandError(f"{label} could not start or timed out.") from None
    if result.returncode:
        raise CommandError(f"{label} failed (exit {result.returncode}).")
    return result.stdout


def executable(name):
    result = shutil.which(name)
    if not result:
        raise CommandError(f"{name} is required and must be on PATH.")
    return result


def digest(path):
    checksum = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            checksum.update(block)
    return checksum.hexdigest()


def write_json(path, data):
    with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", dir=path.parent, delete=False) as file:
        temp = Path(file.name)
        json.dump(data, file, indent=2)
        file.write("\n")
    try:
        os.replace(temp, path)
    finally:
        temp.unlink(missing_ok=True)


def read_json(path):
    return json.loads(input_file(path).read_text(encoding="utf-8"))
