"""Local StackChan test suites. Never forward test logs, shell output or tracebacks."""

import importlib.util
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import xml.etree.ElementTree as ET

from common import CommandError, FIRMWARE, ROOT, excluded
from host_tests import host_tests


SUITES = ("host", "portal", "simulator", "cli", "python")
IMAGE = "espressif/idf:v6.1"
CACHE = "stackchan-idf-6.1-cache"


def register_commands(commands):
    parser = commands.add_parser("test", help="Run local regression suites and report missing coverage")
    selection = parser.add_mutually_exclusive_group(required=True)
    selection.add_argument("--suite", action="append", choices=SUITES, help="May be repeated")
    selection.add_argument("--all", action="store_true", help="Run every suite")
    parser.add_argument("--sanitizers", action="store_true", help="Enable ASan and UBSan for the host suite")
    parser.add_argument("--host", choices=("auto", "docker", "native"), default="auto",
                        help="C++ backend, defaulting to native when CMake and cJSON are available")
    parser.add_argument("--cjson-dir", type=Path, help="cJSON 1.7.19 source directory")
    parser.add_argument("--mbedtls-dir", type=Path, help="Extracted Mbed TLS 4.1 release")
    parser.add_argument("--lvgl-dir", type=Path, help="LVGL 9.5 source directory")
    parser.add_argument("--strict", action="store_true", help="Fail if any tests are skipped")
    parser.set_defaults(handler=run_suites)


def invoke(command, cwd=ROOT, timeout=300):
    return subprocess.run(command, cwd=cwd, stdin=subprocess.DEVNULL,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)


def firmware_python():
    """Prefer the active interpreter, then try the existing wake trainer cache offline."""
    required = ("numpy", "PIL", "scipy", "soundfile")
    ready = all(importlib.util.find_spec(m) is not None for m in required)
    if (ready and importlib.util.find_spec("torch") is not None) or not shutil.which("uv"):
        return [sys.executable]
    cached = ["uv", "run", "--offline", "--no-env-file", "--no-project", "--no-config",
              "--no-python-downloads", "--with", "numpy==2.2.6", "--with", "Pillow",
              "--with", "scipy", "--with", "soundfile"]
    # Match the pinned version and wheel registry in firmware/wakeword/build.py.
    trainer = [*cached, "--python", "3.12", "--index", "https://download.pytorch.org/whl/cu128",
               "--with", "torch==2.8.0", "python"]
    if not invoke([*trainer, "-V"]).returncode:
        return trainer
    return [sys.executable] if ready else [*cached, "python"]


def python_suite(cli):
    directory = Path(__file__).parent if cli else FIRMWARE / "tests"
    pattern = "test_*.py" if cli else "*_test.py"
    if any(excluded(path) or excluded(path.resolve()) or not path.resolve().is_relative_to(directory)
           for path in directory.glob(pattern)):
        return {"error": "A Python test path resolves outside the suite or to an excluded file."}
    command = [sys.executable] if cli else firmware_python()
    proc = invoke([*command, "-B", "-m", "unittest", "discover", "-v",
                   "-s", str(directory), "-p", pattern])
    summary = re.search(rb"^Ran (\d+) tests? in ", proc.stdout, re.M)
    if not summary or not int(summary[1]):
        if command[0] == "uv":
            return {"error": "Python discovery failed. Check the offline uv cache or install "
                             "NumPy, Pillow, SciPy and soundfile."}
        return {"error": "Python discovery returned no tests."}
    counts = dict(re.findall(rb"(failures|errors|skipped|unexpected successes)=(\d+)", proc.stdout[summary.end():]))
    failures = sum(int(counts.get(k, 0)) for k in (b"failures", b"errors", b"unexpected successes"))
    skipped = int(counts.get(b"skipped", 0))
    report = {"passed": max(0, int(summary[1]) - failures - skipped), "failed": failures,
              "skipped": skipped}
    if skipped:
        missing_torch = proc.stdout.count(b"skipped 'Requires PyTorch'")
        report["skip_reasons"] = ["Requires PyTorch"] if missing_torch else []
        if missing_torch < skipped:
            report["skip_reasons"].append("Python unittest skip condition")
    if proc.returncode:
        report["error"] = "One or more Python tests failed."
        # Failures include arbitrary assertion data. Only return names defined by the suite.
        methods = {name for path in directory.glob(pattern)
                   for name in re.findall(rb"^\s*def (test_\w+)\(", path.read_bytes(), re.M)}
        failures = re.findall(rb"^(?:FAIL|ERROR): (test_\w+) ", proc.stdout, re.M)
        report["failed_tests"] = sorted({name.decode("ascii") for name in failures if name in methods})
        for module in (b"numpy", b"PIL", b"torch", b"scipy", b"soundfile"):
            if b"No module named '" + module + b"'" in proc.stdout:
                report["error"] = "Python dependency missing: " + module.decode()
                break
    return report


def node_suite(portal):
    root = FIRMWARE if portal else ROOT / "simulator"
    pattern = "tests/*_test.js" if portal else "test/*.test.js"
    files = sorted(str(path) for path in root.glob(pattern)
                   if not excluded(path) and not excluded(path.resolve()) and path.resolve().is_relative_to(root))
    if not files:
        return {"error": "No Node tests found."}
    proc = invoke(["node", "--test", "--test-reporter=tap", *files], root)
    counts = dict(re.findall(rb"^# (pass|fail|skipped|cancelled|todo) (\d+)\r?$", proc.stdout, re.M))
    if not {b"pass", b"fail"} <= counts.keys():
        return {"error": "Node produced no TAP summary. Check Node 22.12+ and package dependencies."}
    failures = int(counts[b"fail"]) + int(counts.get(b"cancelled", 0))
    skipped = int(counts.get(b"skipped", 0)) + int(counts.get(b"todo", 0))
    report = {"passed": int(counts[b"pass"]), "failed": failures, "skipped": skipped}
    if skipped:
        report["skip_reasons"] = ["Node test marked skip or TODO"]
    if proc.returncode or not (report["passed"] or failures or skipped):
        report["error"] = "Node tests failed or returned no cases."
        report["failed_cases"] = [int(n) for n in re.findall(rb"^not ok (\d+) ", proc.stdout, re.M)]
    return report


def archive_source(archive, directory, name):
    # Do not mount the checkout in a container. Stage only the source trees needed by CMake.
    for path in directory.rglob("*"):
        if (excluded(path) or path.is_symlink() or not path.is_file()
                or excluded(path.resolve()) or not path.resolve().is_relative_to(directory)):
            continue
        archive.add(path, arcname=name / path.relative_to(directory), recursive=False)


def docker_host(args, overrides):
    docker = shutil.which("docker")
    if not docker or invoke([docker, "image", "inspect", "--format", "{{.Id}}", IMAGE], timeout=15).returncode:
        return {"error": "Docker host tests require a running daemon and the local " + IMAGE + " image."}
    with tempfile.TemporaryDirectory(prefix="stackchan-test-") as directory:
        with tarfile.open(Path(directory) / "host.tar", "w") as archive:
            archive.add(Path(__file__).with_name("host_tests.py"), arcname="host_tests.py")
            for name in ("main", "tests", "components/smooth_ui_toolkit/src"):
                archive_source(archive, FIRMWARE / name, Path(name))
            for name, path in overrides.items():
                if path:
                    archive_source(archive, path, Path(name))
        command = [docker, "run", "--rm", "--pull", "never", "--network", "none", "--log-driver", "none",
                   "--mount", f"type=bind,source={directory},target=/inputs,readonly"]
        if not invoke([docker, "volume", "inspect", "--format", "{{.Name}}", CACHE], timeout=15).returncode:
            command.extend(["--mount", f"type=volume,source={CACHE},target=/cache,readonly"])
        command.extend(["--workdir", "/tmp/host", IMAGE, "bash", "-ec",
                        'tar -xf /inputs/host.tar && exec python3 -B host_tests.py "$@"', "host"])
        if args.sanitizers:
            command.append("--sanitizers")
        proc = invoke(command, timeout=1600)
        if proc.returncode or not proc.stdout.strip():
            return {"error": "Docker host test process failed."}
        return json.loads(proc.stdout.splitlines()[-1])


def host_suite(args):
    overrides = {}
    for name in ("cjson", "mbedtls", "lvgl"):
        option = getattr(args, name + "_dir")
        marker = "cJSON.c" if name == "cjson" else "CMakeLists.txt"
        if option and (excluded(option) or excluded(option.resolve()) or not (option / marker).is_file()
                       or (option / marker).is_symlink()):
            raise CommandError("A host dependency directory is invalid or excluded.")
        overrides[name] = option.resolve() if option else None
    managed = FIRMWARE / "managed_components"
    cjson = overrides["cjson"] or managed / "espressif__cjson/cJSON"
    native_ready = shutil.which("cmake") and shutil.which("ctest") and (cjson / "cJSON.c").is_file()
    if args.host == "docker" or (args.host == "auto" and not native_ready):
        return {"backend": "docker", **docker_host(args, overrides)}
    lvgl = overrides["lvgl"] or managed / "lvgl__lvgl"
    result = host_tests(FIRMWARE, cjson, overrides["mbedtls"], lvgl if lvgl.is_dir() else None, args.sanitizers)
    return {"backend": "native", **result}


def run_suites(args):
    selected = SUITES if args.all else dict.fromkeys(args.suite)
    if "host" not in selected and (args.sanitizers or args.host != "auto" or args.cjson_dir
                                   or args.mbedtls_dir or args.lvgl_dir):
        raise CommandError("Select the host suite to configure the C++ backend or sanitizers.")
    reports = {}
    for suite in selected:
        print(f"Running {suite} tests.", file=sys.stderr)
        try:
            if suite == "host":
                report = host_suite(args)
                report["sanitizers"] = args.sanitizers
            elif suite in ("portal", "simulator"):
                report = node_suite(suite == "portal")
            else:
                report = python_suite(suite == "cli")
        except CommandError as error:
            report = {"error": str(error)}
        except (OSError, ValueError, subprocess.TimeoutExpired, ET.ParseError):
            report = {"error": "Test tool or report unavailable, malformed or timed out."}
        reports[suite] = {"passed": 0, "failed": 0, "skipped": 0, **report}
    totals = {field: sum(r[field] for r in reports.values()) for field in ("passed", "failed", "skipped")}
    valid = all("error" not in r and r["passed"] and not r["failed"] for r in reports.values())
    return {"passed": valid and not (args.strict and totals["skipped"]),
            "complete": not totals["skipped"] and not any("error" in r for r in reports.values()),
            "totals": totals, "suites": reports}
