#!/usr/bin/env python3
"""Provision an optional local SD backup key separately from distributable images."""
import argparse
import hashlib
import importlib.util
import os
from pathlib import Path
import secrets
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
KEY_FILE = ROOT / ".private" / "backup_key.bin"
MAGIC = b"SCSDKEY1"
OFFSET = 0xF00000


def generate(path):
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    record = MAGIC + secrets.token_bytes(32)
    # Never rotate an existing key, including on accidental repeated invocation.
    with open(path, "xb", opener=lambda name, flags: os.open(name, flags, 0o600)) as stream:
        stream.write(record + hashlib.sha256(record).digest())
        stream.flush()
        os.fsync(stream.fileno())


def flash_command(build, path, port):
    record = path.read_bytes()
    if (len(record) != 72 or not record.startswith(MAGIC)
            or not secrets.compare_digest(record[40:], hashlib.sha256(record[:40]).digest())):
        raise ValueError("Invalid local key file. Restore your original copy.")
    # Refuse stale builds with the old partition table. Never append a key to
    # flash_args itself: idf.py merge-bin consumes that same file.
    table = (build / "partition_table" / "partition-table.bin").read_bytes()
    entry = struct.pack("<HBBII16sI", 0x50AA, 1, 0x40, OFFSET, 4096, b"backup_key", 0)
    if not any(table[i:i+32] == entry for i in range(0, len(table), 32)):
        raise ValueError("Missing backup_key partition. Run idf.py build first.")
    if not (build / "flash_args").is_file():
        raise ValueError("Missing flash arguments. Run idf.py build first.")
    # A standalone esptool is common on Windows outside the IDF virtualenv.
    tool = [sys.executable, "-m", "esptool"] if importlib.util.find_spec("esptool") else ["esptool"]
    return [*tool, "--chip", "esp32s3", "--port", port,
            "write-flash", "@flash_args", hex(OFFSET), str(path)]


def run_tool(command, build):
    return subprocess.run(command, cwd=build, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode


def can_provision(command, build):
    # Compare on the device. Never dump a device's key to disk. Keep the CPU in
    # the bootloader between operations so an empty device cannot generate a key.
    prefix = command[:command.index("write-flash")]
    verify = [*prefix, "--after", "no-reset", "verify-flash", hex(OFFSET)]
    if run_tool([*verify, str(KEY_FILE)], build) == 0:
        return True
    with tempfile.TemporaryDirectory() as directory:
        blank = Path(directory) / "blank.bin"
        blank.write_bytes(b"\xff" * 4096)
        return run_tool([*verify, str(blank)], build) == 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    actions.add_parser("generate", help="Create a new key once, refusing to replace an existing file")
    flash = actions.add_parser("flash", help="Flash the built firmware and the local SD backup key")
    flash.add_argument("-p", "--port", required=True)
    flash.add_argument("--replace-key", action="store_true",
                       help="Overwrite a different device key. Existing backups may become unreadable.")
    args = parser.parse_args()
    try:
        if args.action == "generate":
            generate(KEY_FILE)
            print("Created .private/backup_key.bin. Keep a secure offline copy.")
            return 0
        build = ROOT / "build"
        command = flash_command(build, KEY_FILE, args.port)
        if not args.replace_key and not can_provision(command, build):
            print("Device key differs or could not be checked. Nothing written. Check the connection and "
                  "original key, or use ordinary firmware flash to keep the device key.", file=sys.stderr)
            return 1
        print("Flashing firmware and local backup key.", flush=True)
        status = run_tool(command, build)
        if status:
            print("Flash failed. Check the ESP-IDF environment, build and serial connection.", file=sys.stderr)
        else:
            print("Firmware and backup key flashed.")
        return status
    except FileExistsError:
        print("Local key already exists. Left unchanged.", file=sys.stderr)
    except ValueError as error:
        print(error, file=sys.stderr)
    except OSError:
        print("Check the local key file, firmware build, esptool installation and permissions.", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
