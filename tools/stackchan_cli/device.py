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

from common import CommandError, FIRMWARE, ROOT, executable, input_file, read_json, run, write_json
from firmware import partitions, validate_manifest, verify_sources, worktrees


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


def watch_serial(port, seconds, expected=None):
    serial, _ = serial_tools()
    events = {
        "healthy": rb"StackChan boot ready: ([0-9a-f]{64})(?![0-9a-f])",
        "bootloader": rb"waiting for download|DOWNLOAD_BOOT",
        "reset": rb"rst:0x[0-9a-f]+",
        "panic": rb"Guru Meditation|panic'ed|Brownout detector was triggered|assert failed",
        "sd_mounted": rb"SD card mounted",
        "wake_model_bundled": rb"LocalWake: Loaded bundled wake model",
        "wake_model_sd": rb"LocalWake: Loaded personal wake word from microSD",
        "wake_model_sd_matches": rb"LocalWake: Card model matches bundled wake model",
        "wake_model_error": rb"LocalWake: (?:Invalid bundled wake model|Could not load wake\.bin|Insufficient memory)",
        "standby": rb"StateMachine: State: [a-z_]+ -> idle",
        "https_started": rb"httpd_ssl: (?:Starting server|Server listening|Server started)",
        "portal_error": rb"Admin: (?:Failed to start HTTPS portal|Could not initialize device identity)",
        "wake_candidate": rb"wake.{0,30}candidate",
        "wake_led_yellow": rb"WakeLED: yellow",
        "wake_led_purple": rb"WakeLED: purple",
        "wake_rejected": rb"wake.{0,30}(?:rejected|skip)",
    }
    counts = dict.fromkeys(events, 0)
    until = time.monotonic() + seconds
    healthy = False
    buffer = b""
    while time.monotonic() < until:
        connection = serial.Serial(port=None, baudrate=115200, timeout=0.25)
        connection.port, connection.dtr, connection.rts = port, False, False
        try:
            with connection:
                while time.monotonic() < until:
                    buffer += connection.read(max(1, min(connection.in_waiting, 4096)))
                    lines = buffer.split(b"\n")
                    buffer = lines.pop()[-4096:]
                    for line in lines:
                        for label, pattern in events.items():
                            match = re.search(pattern, line, re.I)
                            if match:
                                counts[label] += 1
                                if label in ("reset", "panic", "bootloader"):
                                    healthy = False
                                if label == "healthy" and expected:
                                    healthy = match[1].decode("ascii").lower() == expected
                        if healthy:
                            return {"boot_verified": True, "events": counts}
        except serial.SerialException:
            buffer = b""
            time.sleep(0.25)
    return {"boot_verified": False, "events": counts}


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
    receipts = worktrees(ROOT)[0] / "firmware/build/stackchan/deployments"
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
