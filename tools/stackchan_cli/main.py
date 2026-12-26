import argparse
from contextlib import contextmanager, nullcontext
import csv
import hashlib
import http.client
import json
import os
from pathlib import Path
import secrets
import struct
import sys
import tempfile

import device
import firmware
import profiling
import scenarios
import speech
import test_runner
import verification
import wake
from common import CommandError, ROOT, excluded, executable, input_file, read_json, run


@contextmanager
def activation_fixture(image):
    """Provision an admin account on a disposable emulator-only flash copy."""
    data = bytearray(input_file(image).read_bytes())
    partition = firmware.partitions(data[0x8000:0x9000]).get("nvs")
    if not partition or (partition["type"], partition["subtype"], partition["flags"]) != (1, 2, 0):
        raise CommandError("The activation smoke test needs a standard NVS partition.")
    start = partition["offset"]
    size = partition["size"]
    if start < 0x9000 or start + size > len(data) or any(b != 255 for b in data[start:start + size]):
        raise CommandError("The activation smoke test needs a fresh image with erased NVS.")
    with tempfile.TemporaryDirectory(prefix="stackchan-activation-smoke-") as directory:
        fixture = Path(directory)
        password = secrets.token_urlsafe(24)
        salt = secrets.token_bytes(16)
        iterations = 30000
        verifier = hashlib.pbkdf2_hmac("sha256", password.encode("ascii"), salt, iterations)
        (fixture / "admin.bin").write_bytes(struct.pack("<I", iterations) + salt + verifier)
        (fixture / "login.json").write_text(json.dumps({"password": password}), encoding="ascii")
        # The ESP-IDF generator writes the standard NVS layout used by the guest.
        with (fixture / "nvs.csv").open("w", newline="", encoding="ascii") as output:
            csv.writer(output).writerows([
                ("key", "type", "encoding", "value"),
                ("web_admin", "namespace", "", ""),
                ("password_v1", "file", "binary", "/fixture/admin.bin"),
            ])
        run([executable("docker"), "run", "--rm", "--network", "none", "--log-driver", "none",
             "--mount", f"type=bind,source={fixture},target=/fixture", "--workdir", "/fixture",
             "espressif/idf:v6.1", "python",
             "/opt/esp/idf/components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py",
             "generate", "nvs.csv", "nvs.bin", str(size)],
            "Generate isolated emulator NVS", timeout=60)
        seed = (fixture / "nvs.bin").read_bytes()
        if len(seed) != size:
            raise CommandError("The generated emulator NVS has an unexpected size.")
        data[start:start + size] = seed
        seeded = fixture / "simulator.bin"
        seeded.write_bytes(data)
        yield seeded, fixture / "login.json"


def simulator_smoke(args):
    project = ROOT / "simulator"
    if not (project / "scripts/smoke.cjs").is_file():
        raise CommandError("The simulator source is missing from this checkout.")
    if not (project / "node_modules/electron").is_dir():
        raise CommandError("Install the simulator's locked dependencies with npm ci in simulator.")
    if sys.platform == "win32":
        npm = ["cmd.exe", "/d", "/c", "npm.cmd"]
    else:
        npm = ["npm"]
    if bool(args.firmware) != bool(args.sd_pack):
        raise CommandError("Pass both --firmware and --sd-pack for a custom simulator smoke test.")
    if args.activation and not args.firmware:
        raise CommandError("Pass a wake activation firmware image and avatar pack with --activation.")
    if args.activation_tls_fixture and not args.activation:
        raise CommandError("Use --activation-tls-fixture with --activation.")
    if args.activation_wake_clip and not args.activation_tls_fixture:
        raise CommandError("Use --activation-wake-clip with both activation and loopback TLS fixtures.")
    if args.timers and (not args.activation_tls_fixture or args.activation_wake_clip):
        raise CommandError("Use --timers with --activation and --activation-tls-fixture, without a wake clip.")
    if args.gateway and (not args.activation_tls_fixture or args.activation_wake_clip or args.timers):
        raise CommandError("Use --gateway with --activation and --activation-tls-fixture, without timers or a wake clip.")
    if bool(args.gateway_url) != bool(args.gateway_key_file) or (args.gateway_url and not args.gateway):
        raise CommandError("Test a real gateway with --gateway, --gateway-url and --gateway-key-file together.")
    if args.gateway_url and not args.gateway_url.startswith("https://"):
        raise CommandError("The gateway URL must use HTTPS.")
    output = args.output.resolve()
    if excluded(output):
        raise CommandError("Use a non-private directory for simulator results.")
    output.mkdir(parents=True, exist_ok=True)
    # Reserve a distinct result directory even when two smoke runs share an output root.
    results = Path(tempfile.mkdtemp(prefix="run-", dir=output))
    if not args.prepared:
        print("Preparing the simulator's pinned assets.", file=sys.stderr)
        run([*npm, "run", "setup"], "Simulator setup", cwd=project, timeout=300)
    electron = project / "node_modules/electron/dist"
    binary = {"win32": "electron.exe", "darwin": "Electron.app/Contents/MacOS/Electron"}.get(sys.platform, "electron")
    command = [str(electron / binary), ".", "--smoke-test", "--smoke-output", str(results)]
    print(f"Running isolated simulator smoke test. Results: {results}", file=sys.stderr)
    try:
        # Host launchers may set this for tooling. The simulator requires Electron's desktop runtime.
        os.environ.pop("ELECTRON_RUN_AS_NODE", None)
        with (activation_fixture(args.firmware) if args.activation else nullcontext((args.firmware, None))) as prepared:
            image, login = prepared
            if image:
                command.extend(("--smoke-firmware", str(input_file(image)),
                                "--smoke-sd-pack", str(input_file(args.sd_pack))))
            if login:
                command.extend(("--smoke-activation-login", str(login)))
            if args.activation_tls_fixture:
                tls = args.activation_tls_fixture.resolve()
                if excluded(tls) or not tls.is_dir():
                    raise CommandError("The emulator TLS fixture directory is unavailable.")
                command.extend(("--smoke-activation-tls", str(tls)))
            if args.activation_wake_clip:
                command.extend(("--smoke-activation-wake-clip", str(input_file(args.activation_wake_clip))))
            if args.timers:
                command.append("--smoke-timers")
            if args.gateway:
                command.append("--smoke-gateway")
            if args.gateway_url:
                # One token each: Electron on Windows refuses to start with arguments after a bare URL.
                command.extend((f"--smoke-gateway-url={args.gateway_url}",
                                f"--smoke-gateway-key-file={input_file(args.gateway_key_file)}"))
            # The gateway test waits out a quiet minute of guest time, among many dialogues.
            # A real model's replies are long to speak, so a live gateway gets twice as long.
            limit = 3600 if args.gateway_url else 1800 if args.gateway else 360
            run(command, "Simulator smoke test", cwd=project, timeout=limit)
    except CommandError:
        if (results / "result.json").is_file():
            return {**read_json(results / "result.json"), "output": str(results)}
        raise
    return {**read_json(results / "result.json"), "output": str(results)}


def portal_args(parser):
    parser.add_argument("--url", help="Verified HTTPS origin of the device")
    parser.add_argument("--ca-file", type=Path, help="Public CA certificate for the device")
    parser.add_argument("--password-env", metavar="KEY", help="Read the portal password from a named variable")


def argparse_cli():
    parser = argparse.ArgumentParser(prog="stackchan", description="Build, verify and test StackChan locally.")
    commands = parser.add_subparsers(dest="command", required=True)
    build = commands.add_parser("build-app", help="Inventory source or build a complete application")
    build.add_argument("--target", required=True, help="Robot name used for build and deployment history")
    build.add_argument("--preflight", action="store_true", help="List uncommitted firmware changes in this checkout and its dependency")
    build.add_argument("--idf", type=Path, help="Path to ESP-IDF build entry point in an activated ESP-IDF shell")
    build.add_argument("--docker", action="store_true", help="Build with the local espressif/idf:v6.1 Docker image")
    build.add_argument("--sdkconfig", type=Path, help="Preserve a selected local SDK configuration")
    build.add_argument("--wake-model", type=Path, help="Embed a selected local fallback wake model")
    build.add_argument("--sim-image", action="store_true", help="Also produce a merged simulator flash image")
    build.set_defaults(handler=firmware.build_app)
    device_cmd = commands.add_parser("device", help="Inspect or deploy to a StackChan")
    modes = device_cmd.add_subparsers(required=True)
    setup = modes.add_parser("setup-usb", help="Install the CLI's local USB serial support")
    setup.set_defaults(handler=device.setup_usb)
    inspect = modes.add_parser("inspect", help="List USB devices or query authenticated firmware status")
    inspect.add_argument("--port", help="Serial port")
    inspect.add_argument("--seconds", type=int, default=0, choices=range(301), metavar="0..300",
                         help="Count known boot and wake events over serial")
    portal_args(inspect)
    inspect.set_defaults(handler=device.inspect)
    deploy = modes.add_parser("deploy", help="Validate a fresh image and optionally install it")
    deploy.add_argument("--manifest", type=Path, required=True)
    deploy.add_argument("--via", choices=("usb", "ota"), required=True)
    deploy.add_argument("--port", help="Serial port for USB deployment")
    deploy.add_argument("--timeout", type=int, default=80, choices=range(20, 301), metavar="20..300",
                        help="Seconds to wait for confirmed boot")
    deploy.add_argument("--execute", action="store_true", help="Perform the verified application-only write")
    portal_args(deploy)
    deploy.set_defaults(handler=device.deploy)
    wake_command = commands.add_parser("wake", help="Evaluate a wake word locally")
    wake_modes = wake_command.add_subparsers(required=True)
    wake.register_commands(wake_modes)
    sim = commands.add_parser("sim", help="Test the project simulator")
    sim_modes = sim.add_subparsers(required=True)
    smoke = sim_modes.add_parser("smoke", help="Boot the simulator in a disposable profile and verify the display")
    smoke.add_argument("--firmware", type=Path, help="Merged ESP32-S3 flash image")
    smoke.add_argument("--sd-pack", type=Path, help="SCA avatar pack to install into the virtual card")
    smoke.add_argument("--output", type=Path, default=ROOT / "simulator/test-output",
                       help="Parent directory for this run's report and screenshots")
    smoke.add_argument("--prepared", action="store_true", help="Reuse prepared simulator assets")
    smoke.add_argument("--activation", action="store_true",
                       help="Test authenticated wake settings and restart with a disposable admin fixture (Docker)")
    smoke.add_argument("--activation-tls-fixture", type=Path,
                       help="Loopback test directory with server.crt and server.key trusted by the emulator image")
    smoke.add_argument("--activation-wake-clip", type=Path,
                       help="PCM WAV for the emulator's fake microphone in an automatic wake test")
    smoke.add_argument("--timers", action="store_true", help="Exercise timer dialogue and SD recovery on loopback")
    smoke.add_argument("--gateway", action="store_true",
                       help="Drive every AI endpoint against a fake gateway and check request identity")
    smoke.add_argument("--gateway-url", help="With --gateway, relay to this real HTTPS gateway instead")
    smoke.add_argument("--gateway-key-file", type=Path, help="File holding the real gateway's API key")
    smoke.set_defaults(handler=simulator_smoke)
    scenarios.register_commands(sim_modes, simulator_smoke)
    device.register_commands(modes)
    test_runner.register_commands(commands)
    verification.register_commands(commands)
    profiling.register_commands(commands)
    speech.register_commands(commands)
    return parser


def main():
    args = argparse_cli().parse_args()
    try:
        result = args.handler(args)
    except CommandError as error:
        print(f"stackchan: {error}", file=sys.stderr)
        return 1
    except (OSError, ValueError, KeyError, TypeError, http.client.HTTPException):
        # Underlying diagnostics can include private paths, headers or configuration values.
        print("stackchan: input, device or toolchain I/O failed. Check the command inputs and prerequisites.",
              file=sys.stderr)
        return 1
    print(json.dumps(result, indent=2))
    return int(result.get("boot_verified") is False and args.handler is device.deploy or result.get("passed") is False)


if __name__ == "__main__":
    raise SystemExit(main())
