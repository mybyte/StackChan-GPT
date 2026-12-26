import argparse
from binascii import crc32
from contextlib import nullcontext
from pathlib import Path
import re
import ssl
import struct
import tempfile
import unittest
from unittest.mock import Mock, patch
import wave

import firmware
import main
import scenarios
from common import CommandError, executable, run


class ScenarioTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        (self.root / "simulator/node_modules/electron").mkdir(parents=True)
        self.pack = self.root / "test.sca"
        self.pack.write_bytes(b"SCA1" + bytes(8))
        self.clip = self.root / "clip.wav"
        with wave.open(str(self.clip), "wb") as stream:
            stream.setparams((1, 2, 16000, 0, "NONE", "NONE"))
            stream.writeframes(bytes(3200))
        self.model = self.root / "model.bin"
        model = struct.pack("<8s64sf", b"SCWAKE02", b"Hey Bender", 4) + bytes(73920)
        self.model.write_bytes(model + struct.pack("<I", crc32(model)))
        self.parser = argparse.ArgumentParser()
        self.runner = Mock(return_value={"passed": True, "checks": ["done"]})
        scenarios.register_commands(self.parser.add_subparsers(), self.runner)

    def args(self, *args):
        return self.parser.parse_args(["scenario", *args, "--sd-pack", str(self.pack), "--prepared"])

    def test_guest_inputs_checked_before_build(self):
        for options in [("wake",), ("wake", "--wake-clip", str(self.clip)), ("activation",),
                        ("timers", "--wake-clip", str(self.clip)), ("activation", "--wake-model", str(self.pack)),
                        ("gateway",), ("boot", "--keep", str(self.root / "kept")),
                        ("timers", "--gateway-url", "https://gateway.invalid/v1")]:
            with self.subTest(options=options), self.assertRaises(CommandError):
                scenarios.scenario_inputs(self.args(*options))

    def test_scenario_routes_and_disposes_images(self):
        for name in ("boot", "timers", "activation", "wake", "gateway"):
            flags = ["--wake-model", str(self.model)] if name in ("activation", "wake", "gateway") else []
            if name == "wake":
                flags.extend(["--wake-clip", str(self.clip)])
            args = self.args(name, *flags)
            with (self.subTest(scenario=name), patch.object(scenarios, "ROOT", self.root),
                  patch.object(scenarios, "tls_config", side_effect=lambda d: d / "sdkconfig") as tls,
                  patch.object(firmware, "build_app") as build):
                result = args.handler(args)
                self.assertTrue(result["passed"])
                request = build.call_args.args[0]
                guest = self.runner.call_args.args[0]
                self.assertTrue(request.sim_image and request.docker and guest.prepared)
                self.assertEqual(request.wake_model, self.model if flags else None)
                self.assertEqual(guest.firmware, build.call_args.kwargs["emulator_image"])
                self.assertEqual(guest.activation, name != "boot")
                self.assertEqual(guest.timers, name == "timers")
                self.assertEqual(guest.gateway, name == "gateway")
                self.assertEqual(guest.activation_wake_clip, self.clip if name == "wake" else None)
                self.assertEqual(tls.called, guest.activation)
                if guest.activation:
                    self.assertEqual(request.sdkconfig.parent, guest.activation_tls_fixture)
                self.assertFalse(guest.firmware.parent.exists())

    def test_keep_saves_only_the_image_and_loopback_certificate(self):
        kept = self.root / "kept"
        args = self.args("timers", "--keep", str(kept))

        def certificates(directory):
            for name in ("server.crt", "server.key", "ca.crt"):
                (directory / name).write_text(name)
            return directory / "sdkconfig"

        with (patch.object(scenarios, "ROOT", self.root), patch.object(scenarios, "tls_config", certificates),
              patch.object(firmware, "build_app",
                           side_effect=lambda _, emulator_image: emulator_image.write_bytes(b"image"))):
            args.handler(args)
        self.assertEqual(sorted(p.name for p in kept.iterdir()), ["server.crt", "server.key", "simulator.bin"])

    def test_live_gateway_address_and_key_file_reach_the_smoke_run(self):
        key = self.root / "key"
        args = self.args("gateway", "--wake-model", str(self.model), "--gateway-url", "https://gateway.invalid/v1",
                         "--gateway-key-file", str(key))
        with (patch.object(scenarios, "ROOT", self.root),
              patch.object(scenarios, "tls_config", side_effect=lambda d: d / "sdkconfig"),
              patch.object(firmware, "build_app")):
            args.handler(args)
        guest = self.runner.call_args.args[0]
        self.assertEqual((guest.gateway_url, guest.gateway_key_file), ("https://gateway.invalid/v1", key))

    def test_a_real_gateway_needs_https_and_a_key_file(self):
        (self.root / "simulator/scripts").mkdir()
        (self.root / "simulator/scripts/smoke.cjs").write_text("")
        base = dict(firmware=self.pack, sd_pack=self.pack, activation=True, activation_tls_fixture=self.root,
                    activation_wake_clip=None, timers=False, gateway=True, output=self.root / "out")
        for url, key in (("https://gateway.invalid/v1", None), (None, self.pack), ("http://gateway.invalid", self.pack)):
            args = argparse.Namespace(**base, gateway_url=url, gateway_key_file=key)
            with (self.subTest(url=url), patch.object(main, "ROOT", self.root),
                  self.assertRaisesRegex(CommandError, "gateway")):
                main.simulator_smoke(args)

    def test_the_gateway_address_is_never_a_bare_argument(self):
        (self.root / "simulator/scripts").mkdir()
        (self.root / "simulator/scripts/smoke.cjs").write_text("")
        commands = []

        def launch(command, *args, **kwargs):
            commands.append(command)
            results = Path(command[command.index("--smoke-output") + 1])
            (results / "result.json").write_text('{"passed": true}')

        args = argparse.Namespace(firmware=self.pack, sd_pack=self.pack, activation=True, prepared=True,
                                  activation_tls_fixture=self.root, activation_wake_clip=None, timers=False,
                                  gateway=True, gateway_url="https://gateway.invalid:8443/v1",
                                  gateway_key_file=self.pack, output=self.root / "out")
        with (patch.object(main, "ROOT", self.root), patch.object(main, "run", launch),
              patch.object(main, "activation_fixture", lambda image: nullcontext((image, self.pack)))):
            self.assertTrue(main.simulator_smoke(args)["passed"])
        # Electron on Windows will not start if anything follows an argument shaped like scheme:rest.
        self.assertFalse([part for part in commands[0][1:] if re.match(r"[a-z][a-z0-9+.-]+:", part, re.I)])
        self.assertIn("--smoke-gateway-url=https://gateway.invalid:8443/v1", commands[0])

    def test_cleanup_on_emulator_error_and_missing_verdict(self):
        args = self.args("boot")
        with patch.object(scenarios, "ROOT", self.root), patch.object(firmware, "build_app") as build:
            self.runner.side_effect = [CommandError("test"), {}]
            with self.assertRaises(CommandError):
                args.handler(args)
            self.assertFalse(build.call_args.kwargs["emulator_image"].parent.exists())
            self.assertFalse(args.handler(args)["passed"])

    def test_build_hook_exports_only_merged_image_and_ignores_local_overlay(self):
        project = self.root / "firmware"
        project.mkdir()
        (project / "sdkconfig.defaults.local").write_text("fixture defaults")
        image = self.root / "simulator.bin"
        merged = self.root / "merged.bin"
        merged.write_bytes(b"merged")
        args = argparse.Namespace(target="simulator", sim_image=True, preflight=False,
                                  docker=False, idf=self.pack, wake_model=None, sdkconfig=None)
        with (patch.object(firmware, "FIRMWARE", project),
              patch.object(firmware, "inventory", side_effect=AssertionError("unrelated worktree queried")),
              patch.object(firmware, "build_inputs", return_value={}),
              patch.object(firmware, "stage_local_inputs") as stage,
              patch.object(firmware, "run_idf"),
              patch.object(firmware, "collect", return_value=({}, "test", merged))):
            result = firmware.build_app(args, emulator_image=image)
            with patch.object(firmware, "state", side_effect=["before", "after"]):
                second = self.root / "second.bin"
                with self.assertRaises(CommandError):
                    firmware.build_app(args, emulator_image=second)
                self.assertFalse(second.exists())
        self.assertIsNone(stage.call_args.args[1]["overlay"])
        self.assertEqual(result, {"simulator_image": str(image)})
        self.assertEqual(image.read_bytes(), b"merged")
        self.assertFalse((project / "build").exists())

    def test_isolated_issuer_produces_a_matching_server_key_and_public_trust_bundle(self):
        try:
            run([executable("docker"), "image", "inspect", "espressif/idf:v6.1"],
                "Local ESP-IDF prerequisite", timeout=10)
        except CommandError:
            self.skipTest("Local ESP-IDF 6.1 Docker image unavailable")
        config = scenarios.tls_config(self.root)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(self.root / "server.crt", self.root / "server.key")
        self.assertFalse((self.root / "ca.key").exists())
        inputs = firmware.local_inputs(config, allow_overlay=False)
        self.assertIsNone(inputs["overlay"])
        snapshot = self.root / "snapshot"
        snapshot.mkdir()
        firmware.stage_local_inputs(snapshot, inputs)
        self.assertEqual({f.name for f in snapshot.rglob("*") if f.is_file()},
                         {"sdkconfig", "sdkconfig-ca.pem"})


if __name__ == "__main__":
    unittest.main()
