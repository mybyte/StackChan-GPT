"""Reproducible, disposable builds for the simulator's existing guest tests."""

import argparse
from binascii import crc32
import os
from pathlib import Path
import shutil
import struct
import tempfile

import firmware
import wake
from common import CommandError, ROOT, excluded, executable, input_file, run


# The signing key and CSR exist only in the container. Only the public CA goes
# into the isolated SDK build. The server key is used by the loopback fixtures.
_ISSUE_CERTIFICATE = r"""
umask 077
openssl req -x509 -newkey rsa:2048 -nodes -days 1 -sha256 \
    -subj '/CN=StackChan simulator test CA' -keyout /tmp/ca.key -out ca.crt \
    -addext 'basicConstraints=critical,CA:TRUE,pathlen:0' \
    -addext 'keyUsage=critical,keyCertSign,cRLSign'
openssl req -new -newkey rsa:2048 -nodes -sha256 -subj '/CN=main-fixture.invalid' \
    -keyout server.key -out /tmp/server.csr
cat > /tmp/server.ext <<'END'
basicConstraints=critical,CA:FALSE
keyUsage=critical,digitalSignature,keyEncipherment
extendedKeyUsage=serverAuth
subjectAltName=DNS:main-fixture.invalid,DNS:wake-fixture.invalid
END
openssl x509 -req -in /tmp/server.csr -days 1 -sha256 -CA ca.crt -CAkey /tmp/ca.key \
    -CAserial /tmp/serial -CAcreateserial -extfile /tmp/server.ext -out server.crt
for host in main-fixture.invalid wake-fixture.invalid; do
    openssl verify -purpose sslserver -CAfile ca.crt -verify_hostname "$host" server.crt
done
"""


def tls_config(directory):
    # On a Linux bind mount the private server key must belong to this user.
    user = ["--user", f"{os.getuid()}:{os.getgid()}"] if os.name == "posix" else []
    run([executable("docker"), "run", "--rm", "--pull=never", "--network", "none",
         "--log-driver", "none", "--mount", f"type=bind,source={directory},target=/fixture",
         "--workdir", "/fixture", *user, "--entrypoint", "/bin/sh", "espressif/idf:v6.1",
         "-ec", _ISSUE_CERTIFICATE],
        "Generate and verify isolated emulator certificates with the local ESP-IDF image", timeout=60)
    config = directory / "sdkconfig"
    ca = (directory / "ca.crt").as_posix()
    if any(char in ca for char in '"\r\n'):
        raise CommandError("The temporary directory cannot be used in an SDK configuration.")
    config.write_text('CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE=y\n'
                      f'CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE_PATH="{ca}"\n', encoding="utf-8")
    return config


def scenario_inputs(args):
    """Reject mistakes the guest tests cannot handle before the expensive build."""
    pack = input_file(args.sd_pack)
    if (pack.suffix.lower() != ".sca" or not 12 <= pack.stat().st_size <= 768 * 1024
            or pack.read_bytes()[:4] != b"SCA1"):
        raise CommandError("The simulator needs a valid SCA avatar pack up to 768 KiB.")
    if excluded(args.output) or excluded(args.output.resolve()):
        raise CommandError("Use a non-private directory for simulator results.")
    if args.gateway_url and args.scenario != "gateway":
        raise CommandError("Pass --gateway-url only for the gateway scenario.")
    if bool(args.wake_clip) != (args.scenario == "wake"):
        raise CommandError("Supply --wake-clip WAV only for the wake scenario, where it is required.")
    clip = input_file(args.wake_clip) if args.wake_clip else None
    if clip:
        if clip.suffix.lower() != ".wav" or clip.stat().st_size > 12 * 1024 * 1024:
            raise CommandError("Use a WAV file up to 12 MiB for the virtual microphone.")
        wake.pcm(clip)
    model = input_file(args.wake_model) if args.wake_model else None
    if args.keep and (args.scenario == "boot" or excluded(args.keep) or excluded(args.keep.resolve())):
        raise CommandError("Keep images of HTTPS scenarios only, in a non-private directory.")
    if args.scenario in ("activation", "wake", "gateway"):
        # These guest tests exercise wake checks and the fixture transcribes "Hey Bender".
        message = "This scenario requires --wake-model with a tunable Hey Bender SCWAKE02 model."
        if not model or model.stat().st_size != 74000:
            raise CommandError(message)
        data = model.read_bytes()
        if (data[:8] != b"SCWAKE02" or data[8:72].split(b"\0", 1)[0].lower() != b"hey bender"
                or crc32(data[:-4]) != struct.unpack("<I", data[-4:])[0]):
            raise CommandError(message)
    return pack, clip, model


def scenario(args):
    pack, clip, model = scenario_inputs(args)
    if not (ROOT / "simulator/node_modules/electron").is_dir():
        raise CommandError("Install the simulator's locked dependencies with npm ci in simulator.")
    activation = args.scenario != "boot"
    with tempfile.TemporaryDirectory(prefix="stackchan-scenario-") as directory:
        workspace = Path(directory).resolve()
        config = tls_config(workspace) if activation else None
        image = workspace / "simulator.bin"
        build = argparse.Namespace(target="simulator", preflight=False, sim_image=True,
                                   docker=not args.idf, idf=args.idf, sdkconfig=config, wake_model=model)
        firmware.build_app(build, emulator_image=image)
        if args.keep:
            # For reruns with sim smoke. The image trusts a test CA, so it must never reach a robot.
            args.keep.mkdir(parents=True, exist_ok=True)
            for name in ("simulator.bin", "server.crt", "server.key"):
                shutil.copyfile(workspace / name, args.keep / name)
        result = args.smoke_runner(argparse.Namespace(
            firmware=image, sd_pack=pack, output=args.output, prepared=args.prepared,
            activation=activation, activation_tls_fixture=workspace if activation else None,
            activation_wake_clip=clip, timers=args.scenario == "timers", gateway=args.scenario == "gateway",
            gateway_url=args.gateway_url, gateway_key_file=args.gateway_key_file))
        return {**result, "scenario": args.scenario, "passed": result.get("passed") is True}


def register_commands(smoke_modes, simulator_smoke):
    parser = smoke_modes.add_parser("scenario", help="Build and test fresh, simulator-only firmware",
                                    description="Build in temporary storage without the local SDK overlay. "
                                    "HTTPS scenarios use Docker and ephemeral loopback test services.")
    parser.add_argument("scenario", choices=("boot", "activation", "wake", "timers", "gateway"))
    parser.add_argument("--sd-pack", type=Path, required=True, help="SCA avatar for virtual microSD")
    parser.add_argument("--wake-model", type=Path, help="Hey Bender SCWAKE02 model for activation, wake and gateway")
    parser.add_argument("--wake-clip", type=Path, help="Mono 16 kHz PCM16 WAV required for wake only")
    parser.add_argument("--prepared", action="store_true", help="Reuse prepared simulator assets")
    parser.add_argument("--gateway-url", help="For gateway: relay to this real HTTPS gateway instead of the fake one")
    parser.add_argument("--gateway-key-file", type=Path, help="File holding the real gateway's API key")
    parser.add_argument("--keep", type=Path, help="Save the emulator image and test certificate here for reruns")
    parser.add_argument("--output", type=Path, default=ROOT / "simulator/test-output",
                        help="Parent directory for the smoke report and screenshots")
    builder = parser.add_mutually_exclusive_group()
    builder.add_argument("--docker", action="store_true", help="Use the local ESP-IDF 6.1 image (default)")
    builder.add_argument("--idf", type=Path, help="Use a local ESP-IDF build entry point instead")
    parser.set_defaults(handler=scenario, smoke_runner=simulator_smoke)
