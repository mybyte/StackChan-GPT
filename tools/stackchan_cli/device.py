from binascii import crc32
from contextlib import contextmanager
import getpass
import hashlib
import http.client
from http.cookies import SimpleCookie
import json
import os
from pathlib import Path
import re
import shutil
import ssl
import struct
import sys
import tempfile
import time
from urllib.parse import urlsplit

import firmware
from common import CommandError, FIRMWARE, ROOT, executable, input_file, read_json, run, write_json
from firmware import partitions, validate_manifest, verify_sources
from serial_report import SerialReport


COOKIE = "__Host-stackchan"
USB_LIB = FIRMWARE / "build/stackchan/usb-support"


def setup_usb(_args):
    USB_LIB.parent.mkdir(parents=True, exist_ok=True)
    if not (USB_LIB / "serial/__init__.py").is_file():
        run([sys.executable, "-m", "pip", "--isolated", "install", "--log", os.devnull,
             "--disable-pip-version-check", "--no-input",
             "--target", str(USB_LIB), "pyserial==3.5"], "USB serial support installation", timeout=120)
    serial_tools()
    return {"serial_ready": True, "esptool_on_path": bool(shutil.which("esptool"))}


def serial_tools():
    if USB_LIB.is_dir() and str(USB_LIB) not in sys.path:
        sys.path.insert(0, str(USB_LIB))
    try:
        import serial
        from serial.tools import list_ports
    except ImportError:
        raise CommandError("USB diagnostics need stackchan device setup-usb.") from None
    return serial, list_ports


def usb_tool(port):
    base = [executable("esptool"), "--chip", "esp32s3", "--port", port]

    def command(action, *args, after="hard-reset"):
        run([*base, "--after", after, action, *(str(arg) for arg in args)],
            f"ESP32-S3 {action}", timeout=180)

    return command


def same_bootloader(installed, built):
    """Allow only the ESP-IDF bootloader build date and its integrity fields to differ."""
    if installed == built:
        return True
    if (len(installed) != len(built) or len(built) < 128 or built[0] != 0xE9
            or built[12:14] != b"\x09\0" or built[23] != 1 or built[32] != 0x50
            or installed[:72] != built[:72] or installed[92:-33] != built[92:-33]):
        return False
    # ESP32-S3: 24-byte image header, 8-byte segment header, then the
    # bootloader descriptor. Its NUL-terminated date starts at byte 40.
    for data in (built, installed):
        if not re.fullmatch(rb"[A-Z][a-z]{2} [ \d]\d \d{4} \d\d:\d\d:\d\d\0", data[72:93]):
            return False
        if hashlib.sha256(data[:-32]).digest() != data[-32:]:
            return False
        end = 24
        checksum = 0xEF
        for index in range(data[1]):
            if end + 8 > len(data) - 33:
                return False
            length = struct.unpack_from("<I", data, end + 4)[0]
            start = end + 8
            end = start + length
            if end > len(data) - 33 or (index == 0 and end < 93):
                return False
            for byte in data[start:end]:
                checksum ^= byte
        if not data[1] or (end | 15) != len(data) - 33 or data[-33] != checksum:
            return False
    return True


def selected_slot(layout, ota):
    # ESP-IDF bootloader selects the highest valid sequence across the two sectors.
    # https://github.com/espressif/esp-idf/blob/v6.0.1/components/app_update/otatool.py
    if len(ota) != 0x2000:
        raise CommandError("The OTA selection area has an unexpected size.")
    slots = sorted((value["subtype"], name, value) for name, value in layout.items()
                   if value["type"] == 0 and 0x10 <= value["subtype"] <= 0x1F)
    if len(slots) < 2 or [s[0] for s in slots] != list(range(0x10, 0x10 + len(slots))):
        raise CommandError("The partition table does not have consecutive OTA slots.")
    valid = []
    for offset in (0, 0x1000):
        sequence, state, checksum = struct.unpack_from("<I20xII", ota, offset)
        if 0 < sequence < 0xFFFFFFFF and crc32(ota[offset:offset+4], 0xFFFFFFFF) == checksum:
            if state not in (3, 4):  # Invalid and aborted images are ineligible.
                valid.append((sequence, state))
    if not valid:
        if ota[:32] != b"\xff" * 32 or ota[0x1000:0x1020] != b"\xff" * 32:
            raise CommandError("The boot slot could not be established from OTA data.")
        if any(value["type"] == 0 and value["subtype"] == 0 for value in layout.values()):
            raise CommandError("The partition table uses a factory fallback. Use the board's recovery procedure.")
        return slots[0][1:]
    sequence, state = max(valid)
    if state not in (2, 0xFFFFFFFF):
        raise CommandError("The selected application has not reached a stable OTA state.")
    return slots[(sequence - 1) % len(slots)][1:]


def register_commands(modes):
    verify_cmd = modes.add_parser("verify", help="Passively match USB boot against a receipt or a build")
    reference = verify_cmd.add_mutually_exclusive_group(required=True)
    reference.add_argument("--target", help="Robot name from the last deployment receipt")
    reference.add_argument("--manifest", type=Path, help="Build manifest with its original application artifacts")
    verify_cmd.add_argument("--wait", type=int, default=120, choices=range(1, 301), metavar="1..300",
                            help="Seconds to wait for the boot ID (default 120)")
    verify_cmd.set_defaults(handler=verify)
    diagnose_cmd = modes.add_parser("diagnose", help="Summarize known USB events without logging console text")
    diagnose_cmd.add_argument("--profile", choices=("boot", "wake", "dialogue"), required=True)
    diagnose_cmd.add_argument("--seconds", type=int, default=60, choices=range(1, 301), metavar="1..300",
                              help="Capture duration in seconds (default 60)")
    diagnose_cmd.set_defaults(handler=diagnose)
    for parser in (verify_cmd, diagnose_cmd):
        parser.add_argument("--port", help="Serial port, defaults to a single native Espressif USB device")


def _select_port(ports, requested, previous):
    # Never guess among multiple boards, open a motherboard UART by default,
    # or follow a different board when one disappears during a reboot.
    candidates = []
    for port in ports.comports():
        if requested:
            if port.device != requested:
                continue
        elif port.vid != 0x303A:
            continue
        if previous:
            if previous.serial_number:
                if port.serial_number != previous.serial_number or port.vid != previous.vid:
                    continue
            elif port.device != previous.device or port.vid != previous.vid:
                continue
        candidates.append(port)
    if len(candidates) > 1:
        raise CommandError("Multiple USB boards are available. Select one with --port.")
    return candidates[0] if candidates else None


def observe_serial(port, seconds, report, *, discover=True):
    """Deliver complete lines to a fixed-schema report without logging any input."""
    serial, ports = serial_tools()
    start = time.monotonic()
    until = start + seconds
    previous = None
    while time.monotonic() < until:
        if discover:
            current = _select_port(ports, port, previous)
            if not current:
                report.state = "disconnected"
                time.sleep(0.25)
                continue
            previous = current
        connection = serial.Serial(port=None, baudrate=115200, timeout=0.25)
        connection.port = previous.device if discover else port
        connection.dtr = connection.rts = False
        try:
            with connection:
                report.state = "silent"
                buffer = b""
                while time.monotonic() < until:
                    chunk = connection.read(max(1, min(connection.in_waiting, 4096)))
                    if not chunk:
                        continue
                    if report.state == "silent":
                        report.state = "unconfirmed"
                    # Keep at most one bounded fragment. Never parse the tail
                    # of an oversized line as an independent boot message.
                    lines = (buffer + chunk).split(b"\n")
                    buffer = lines.pop()[:4097]
                    elapsed = int((time.monotonic() - start) * 1000)
                    for line in lines:
                        if len(line) <= 4096:
                            report.record(line, elapsed)
                    if report.state == "verified":
                        return
        except (serial.SerialException, OSError):
            report.state = "unavailable"
            if hasattr(report, "on_disconnect"):
                report.on_disconnect()
            time.sleep(0.25)


def watch_serial(port, seconds, expected=None):
    report = SerialReport("inspect", expected)
    observe_serial(port, seconds, report, discover=False)
    # Preserve the aggregate exposed by inspect and deploy before diagnostics.
    report.counts["wake_rejected"] += sum(n for k, n in report.counts.items() if k.startswith("skip_"))
    return {"boot_verified": report.state == "verified", "events": report.counts}


def _receipt_directory():
    return firmware.worktrees(ROOT)[0] / "firmware/build/stackchan/deployments"


def deployment_receipt(target):
    if not firmware.TARGET_NAME.fullmatch(target):
        raise CommandError("Use a short lowercase target name from a previous deployment.")
    path = _receipt_directory() / f"{target}.json"
    if not path.exists():
        return None
    record = read_json(path)
    if (not isinstance(record, dict) or record.get("target") != target
            or type(record.get("started_ns")) is not int or record["started_ns"] <= 0
            or not isinstance(record.get("app_elf_sha256"), str)
            or not re.fullmatch(r"[a-f0-9]{64}", record["app_elf_sha256"])):
        raise CommandError("The deployment receipt does not identify a build for this target.")
    return record


def verify(args):
    # Source may already have changed. This check is only about what
    # booted, never about whether a particular image is safe to deploy.
    if args.target is not None:
        record = deployment_receipt(args.target)
        if record is None:
            raise CommandError("No deployment receipt found for this target. Specify --manifest instead.")
    else:
        record, _ = firmware.validate_artifacts(args.manifest)
    report = SerialReport("boot", record["app_elf_sha256"])
    observe_serial(args.port, args.wait, report)
    result = {"target": record["target"], "reference": "receipt" if args.target else "manifest"}
    if args.target:
        current = deployment_receipt(args.target)
        if not current or any(record[k] != current[k] for k in ("app_elf_sha256", "started_ns")):
            report.state = "receipt_changed"
        readback = record.get("app_readback_verified")
        result["receipt_readback_verified"] = readback if isinstance(readback, bool) else None
    matched = report.state == "verified"
    return {**result, "state": report.state, "boot_verified": matched, "passed": matched,
            "events": report.counts}


def diagnose(args):
    report = SerialReport(args.profile)
    observe_serial(args.port, args.seconds, report)
    captured = bool(report.timeline)
    state = "no_events" if report.state == "unconfirmed" else report.state
    return {**report.diagnostics(), "passed": captured, "state": "captured" if captured else state}


def install_usb(args, manifest, directory, begin):
    serial_tools()
    tool = usb_tool(args.port)
    images = manifest["images"]
    expected_table = (directory / images["partition-table"]["file"]).read_bytes()
    layout = partitions(expected_table)
    ota = layout.get("otadata")
    if not ota or (ota["type"], ota["subtype"], ota["size"]) != (1, 0, 0x2000):
        raise CommandError("This partition layout requires the board's recovery procedure.")
    with tempfile.TemporaryDirectory(prefix="stackchan-usb-") as temp:
        table_file = Path(temp) / "table.bin"
        ota_file = Path(temp) / "ota.bin"
        tool("read-flash", hex(images["partition-table"]["offset"]), len(expected_table), table_file)
        if table_file.read_bytes() != expected_table:
            raise CommandError("The connected board's partition table differs from the build.")
        boot = images["bootloader"]
        boot_file = Path(temp) / "bootloader.bin"
        tool("read-flash", hex(boot["offset"]), boot["bytes"], boot_file)
        if not same_bootloader(boot_file.read_bytes(), (directory / boot["file"]).read_bytes()):
            raise CommandError("The connected board's bootloader differs from the build.")
        assets = images["assets"]
        tool("verify-flash", hex(assets["offset"]), directory / assets["file"])
        tool("read-flash", hex(ota["offset"]), ota["size"], ota_file)
        name, slot = selected_slot(layout, ota_file.read_bytes())
        image = images["app"]
        if slot["flags"] or image["bytes"] > slot["size"]:
            raise CommandError("The application does not fit the selected app partition or the slot requires encryption.")
        app = Path(temp) / "app.bin"
        app.write_bytes(deployment_image(directory, image))
        begin()
        tool("write-flash", "--flash-mode", "keep", "--flash-size", "keep", "--flash-freq", "keep",
             hex(slot["offset"]), app, after="no-reset")
        tool("verify-flash", hex(slot["offset"]), app)
    result = watch_serial(args.port, args.timeout, manifest["app_elf_sha256"])
    return {"slot": name, "app_readback_verified": True, **result}


def deployment_image(directory, image):
    data = input_file(directory / image["file"]).read_bytes()
    if hashlib.sha256(data).hexdigest() != image["sha256"]:
        raise CommandError("The application artifact changed before installation.")
    return data


class PortalStatus(CommandError):
    def __init__(self, status):
        super().__init__(f"Device portal returned HTTP {status}.")
        self.status = status


class Portal:
    def __init__(self, args):
        url = urlsplit(args.url)
        if (url.scheme != "https" or not url.hostname or url.username or url.password
                or url.path not in ("", "/") or url.query or url.fragment):
            raise CommandError("Pass the device's verified HTTPS origin, without credentials or a path.")
        self.host = url.hostname
        self.port = url.port or 443
        certificate = input_file(args.ca_file, public_certificate=True) if args.ca_file else None
        self.tls = ssl.create_default_context(cafile=str(certificate) if certificate else None)
        if args.password_env:
            self.password = os.environ.get(args.password_env)
        elif sys.stdin.isatty():
            self.password = getpass.getpass("StackChan admin password: ")
        else:
            self.password = None
        if not self.password:
            raise CommandError("Use a terminal password prompt or pass the name of a provisioned password variable.")
        self.cookie = None

    def request(self, method, path, *, body=None, headers=None, timeout=8):
        headers = dict(headers or {})
        if method == "POST":
            headers["X-StackChan"] = "1"
        if self.cookie:
            headers["Cookie"] = self.cookie
        connection = http.client.HTTPSConnection(self.host, self.port, context=self.tls, timeout=timeout)
        try:
            connection.request(method, path, body=body, headers=headers)
            response = connection.getresponse()
            payload = response.read(16 * 1024)
            if response.status != 200:
                raise PortalStatus(response.status)
            return json.loads(payload), response.getheader("Set-Cookie")
        finally:
            connection.close()

    def login(self):
        self.cookie = None
        _, cookie = self.request("POST", "/api/login",
                                 body=json.dumps({"password": self.password}).encode(),
                                 headers={"Content-Type": "application/json"})
        session = SimpleCookie(cookie or "")
        if COOKIE not in session:
            raise CommandError("The authenticated portal did not issue a session cookie.")
        self.cookie = session[COOKIE].OutputString(attrs=[])

    def firmware(self):
        result, _ = self.request("GET", "/api/firmware")
        return result


def safe_firmware_info(status):
    version = status.get("version")
    identity = status.get("appElfSha256")
    return {
        "version": version if isinstance(version, str) and re.fullmatch(r"[a-zA-Z0-9.+-]{1,32}", version) else None,
        "max_bytes": status.get("maxBytes") if type(status.get("maxBytes")) is int else None,
        "app_elf_sha256": identity if isinstance(identity, str) and re.fullmatch(r"[a-f0-9]{64}", identity) else None,
        "confirmed": status.get("confirmed") is True,
    }


def install_ota(args, manifest, directory, begin):
    portal = Portal(args)
    portal.login()
    status = safe_firmware_info(portal.firmware())
    image = manifest["images"]["app"]
    expected = manifest["app_elf_sha256"]
    if status["app_elf_sha256"] == expected and status["confirmed"]:
        return {"boot_verified": True, "already_installed": True}
    if (status["max_bytes"] or 0) < image["bytes"]:
        raise CommandError("The device has no inactive OTA slot large enough for this application.")
    data = deployment_image(directory, image)
    begin()
    acknowledged = None
    try:
        reply, _ = portal.request("POST", "/api/firmware", body=data, timeout=120,
                                  headers={"Content-Type": "application/octet-stream",
                                           "Content-Length": str(image["bytes"])})
        if reply.get("ok") is not True:
            raise CommandError("The device did not acknowledge the OTA upload.")
        acknowledged = True
    except (OSError, ValueError, http.client.HTTPException):
        # A dropped response may be the reboot. Establish the running state before any retry.
        pass
    until = time.monotonic() + args.timeout
    while time.monotonic() < until:
        try:
            try:
                status = safe_firmware_info(portal.firmware())
            except PortalStatus as error:
                if error.status != 401:
                    raise
                portal.login()
                status = safe_firmware_info(portal.firmware())
            if status["app_elf_sha256"] == expected and status["confirmed"]:
                return {"boot_verified": True, "update_accepted": acknowledged}
        except (CommandError, OSError, ValueError, http.client.HTTPException):
            pass
        time.sleep(2)
    return {"boot_verified": False, "update_accepted": acknowledged}


def inspect(args):
    if args.url:
        portal = Portal(args)
        portal.login()
        return safe_firmware_info(portal.firmware())
    _, ports = serial_tools()
    devices = [{"port": port.device, "vid": port.vid, "pid": port.pid}
               for port in ports.comports() if not args.port or port.device == args.port]
    if args.port and args.seconds:
        return {"devices": devices, **watch_serial(args.port, args.seconds)}
    return {"devices": devices}


@contextmanager
def lock(path):
    with path.open("a+b") as file:
        try:
            if os.name == "nt":
                import msvcrt
                file.seek(0)
                msvcrt.locking(file.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(file, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            raise CommandError("A deployment for this target is already running.") from None
        yield


def deploy(args):
    if (args.via == "usb" and not args.port) or (args.via == "ota" and not args.url):
        raise CommandError("USB deployment requires --port and OTA deployment requires --url.")
    manifest, directory = validate_manifest(args.manifest)
    result = {"target": manifest["target"], "via": args.via, "app_elf_sha256": manifest["app_elf_sha256"]}
    if not args.execute:
        return {**result, "mode": "preflight", "manifest_verified": True}
    receipts = _receipt_directory()
    receipts.mkdir(parents=True, exist_ok=True)
    target = manifest["target"]
    receipt = receipts / f"{target}.json"
    with lock(receipts / f"{target}.lock"):
        previous = read_json(receipt) if receipt.is_file() else {}
        if (previous.get("started_ns", 0) > manifest["started_ns"]
                and previous.get("app_elf_sha256") != manifest["app_elf_sha256"]):
            raise CommandError("A newer build has already been used for this target. Reconcile and rebuild.")
        if args.via == "ota" and previous:
            dependencies = {key: value["sha256"] for key, value in manifest["images"].items() if key != "app"}
            if previous.get("dependencies") and previous["dependencies"] != dependencies:
                raise CommandError("The build changes bootloader, partition table, or assets. Review the required USB migration.")
        def begin():
            verify_sources(manifest)
            write_json(receipt, {**result, "started_ns": manifest["started_ns"],
                                 "dependencies": {key: value["sha256"] for key, value in manifest["images"].items() if key != "app"},
                                 "boot_verified": False})

        operation = install_usb if args.via == "usb" else install_ota
        outcome = operation(args, manifest, directory, begin)
        record = {**result, **outcome, "started_ns": manifest["started_ns"],
                  "dependencies": {key: value["sha256"] for key, value in manifest["images"].items() if key != "app"}}
        write_json(receipt, record)
    return {**result, **outcome, "receipt": str(receipt)}
