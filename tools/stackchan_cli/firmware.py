from datetime import datetime, timezone
import hashlib
import os
from pathlib import Path
import re
import shutil
import ssl
import struct
import subprocess
import sys
import tarfile
import tempfile
import time

from common import CommandError, FIRMWARE, ROOT, digest, excluded, executable, input_file, read_json, run, write_json


NESTED = Path("firmware/xiaozhi-esp32")
EXCLUDE = (
    ":(exclude,icase,glob)**/.env*", ":(exclude,icase,glob)**/*.env",
    ":(exclude,icase,glob)**/*.env.*", ":(exclude,icase,glob)**/.private/**",
)
REQUIRED_IMAGES = ("app", "partition-table", "bootloader", "assets")
TARGET_NAME = re.compile(r"[a-z0-9][a-z0-9-]{0,47}")
HOST_FOLDERS = {"avatars", "examples", "patches", "tests", "tools", "wakeword"}
HOST_FILES = {"backup_key.py", "fetch_repos.py", "scan_secrets.py"}
CA_SETTING = re.compile(rb'(?m)^CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE_PATH="([^"\r\n]+)"')


def git(repo, *args):
    data = run(["git", "-C", str(repo), *args], "Git inventory", capture=True)
    return data.decode("utf-8", errors="surrogateescape")


def worktrees(repo):
    return [Path(field[9:]).resolve() for field in
            git(repo, "worktree", "list", "--porcelain", "-z").split("\0")
            if field.startswith("worktree ")]


def status(repo, scope):
    raw = git(repo, "status", "--porcelain=v1", "--no-renames", "-z", "-uall", "--", scope, *EXCLUDE)
    return sorted((entry[:2], Path(entry[3:])) for entry in raw.split("\0") if entry and not excluded(entry[3:]))


def source_file(path, base):
    source = path.resolve()
    if excluded(source) or not source.is_relative_to(base.resolve()) or not source.is_file():
        raise CommandError("A source path resolves outside its repository or into an excluded file.")
    return source


def affects_app(path):
    if path.parts[:1] != ("firmware",) or len(path.parts) < 2:
        return False
    category = path.parts[1]
    return (path.is_relative_to(NESTED) or
            category not in HOST_FOLDERS | HOST_FILES and not category.lower().endswith((".md", ".cmd")))


def build_tree(repo):
    fingerprint = hashlib.sha256()
    for item in git(repo, "ls-tree", "-r", "-z", "HEAD", "--", "firmware").split("\0"):
        if not item:
            continue
        _, path = item.split("\t", 1)
        if not excluded(path) and affects_app(Path(path)):
            fingerprint.update(item.encode("utf-8", "surrogateescape") + b"\0")
    return fingerprint.hexdigest()


def inventory(*, app_only=False):
    checkout_list = [(path, "firmware") for path in worktrees(ROOT)]
    checkout_list += [(path, ".") for path in worktrees(ROOT / NESTED)]
    result = []
    for path, scope in checkout_list:
        if not path.is_dir() or not (path / ".git").exists():
            result.append({"checkout": str(path), "scope": scope, "available": False})
            continue
        files = []
        for flags, rel in status(path, scope):
            if scope == "firmware" and (rel.is_relative_to(NESTED) or app_only and not affects_app(rel)):
                continue
            working_file = path / rel
            change = {"path": rel.as_posix(), "status": flags,
                      "content": digest(source_file(working_file, path)) if working_file.exists() else None}
            if flags[0] not in (" ", "?"):
                change["index"] = git(path, "ls-files", "-s", "--", rel.as_posix()).split("\t", 1)[0].strip()
            files.append(change)
        ref = build_tree(path) if app_only and scope == "firmware" else git(path, "rev-parse", "HEAD").strip()
        result.append({"checkout": str(path), "scope": scope, "available": True,
                       "head": ref, "changes": files})
    return result


def targets(repo, scope="."):
    entries = git(repo, "ls-files", "-z", "--cached", "--others", "--exclude-standard",
                  "--", scope, *EXCLUDE).split("\0")
    return sorted({Path(entry) for entry in entries if entry and not excluded(entry)})


def build_inputs():
    sources = {}
    repositories = [(ROOT, Path("."), "firmware"), (ROOT / NESTED, NESTED, ".")]
    for repo in read_json(FIRMWARE / "repos.json"):
        relative = Path(repo["path"])
        if relative.parts[:1] == ("components",) and ".." not in relative.parts:
            path = FIRMWARE / relative
            if not (path / ".git").exists():
                raise CommandError("A firmware component checkout is missing. Fetch the project's pinned dependencies.")
            repositories.append((path, Path("firmware") / relative, "."))
    for base, prefix, scope in repositories:
        for rel in targets(base, scope):
            if base == ROOT and not affects_app(rel):
                continue
            path = base / rel
            if path.is_file():
                sources[prefix / rel] = source_file(path, base)
    return sources


def state(sources, extra):
    fingerprint = hashlib.sha256()
    for name, path in sorted(sources.items()):
        fingerprint.update(f"{name.as_posix()}\0{digest(path)}\0".encode("utf-8", "surrogateescape"))
    for name, path in sorted(extra.items()):
        # Local configuration may carry private values. Track its revision without hashing its contents.
        if path and (name.endswith("_ca") or name == "wake_model"):
            revision = digest(path)
        else:
            revision = path.stat().st_mtime_ns if path else None
        fingerprint.update(f"{name}\0{revision}\0".encode())
    return fingerprint.hexdigest()


def local_inputs(sdkconfig=None, wake_model=None, *, allow_overlay=True):
    overlay = FIRMWARE / "sdkconfig.defaults.local"
    result = {
        "overlay": input_file(overlay) if allow_overlay and overlay.is_file() else None,
        "sdkconfig": input_file(sdkconfig) if sdkconfig else None,
        "wake_model": input_file(wake_model) if wake_model else None,
    }
    for key in ("overlay", "sdkconfig"):
        config = result[key]
        setting = CA_SETTING.search(config.read_bytes()) if config else None
        if setting:
            path = input_file(FIRMWARE / os.fsdecode(setting[1]), public_certificate=True)
            certificate = path.read_bytes()
            if b"PRIVATE KEY" in certificate:
                raise CommandError("The custom trust bundle must only contain public certificates.")
            try:
                ssl.create_default_context(cadata=certificate.decode("ascii") if b"-----BEGIN CERTIFICATE-----" in certificate
                                           else certificate)
            except (ssl.SSLError, ValueError):
                raise CommandError("The custom trust bundle does not contain a valid public certificate.") from None
            result[key + "_ca"] = path
    return result


def stage_local_inputs(project, inputs):
    for key, name in (("overlay", "sdkconfig.defaults.local"), ("sdkconfig", "sdkconfig"),
                      ("wake_model", "fallback-wake.bin")):
        if not inputs[key]:
            continue
        target = project / name
        certificate = inputs.get(key + "_ca")
        if certificate:
            suffix = certificate.suffix.lower()
            local = Path("certs") / (key + ("-ca.der" if suffix == ".der" else "-ca.pem"))
            bundled = project / local
            bundled.parent.mkdir(exist_ok=True)
            shutil.copyfile(certificate, bundled)
            content = CA_SETTING.sub(b'CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE_PATH="' +
                                     local.as_posix().encode() + b'"', inputs[key].read_bytes())
            target.write_bytes(content)
        else:
            shutil.copyfile(inputs[key], target)


def app_identity(path):
    with path.open("rb") as stream:
        header = stream.read(288)
    if (len(header) < 288 or header[0] != 0xE9 or header[12:14] != b"\x09\0"
            or header[32:36] != b"\x32\x54\xcd\xab"
            or header[80:112].split(b"\0", 1)[0] != b"stack-chan"):
        raise CommandError("The image is not a standalone StackChan ESP32-S3 application.")
    app_id = header[176:208]
    if not any(app_id):
        raise CommandError("The image is missing its build identity.")
    return app_id.hex()


def partitions(data):
    entries = {}
    for index in range(0, len(data) - 31, 32):
        magic, kind, subtype, offset, size, label, flags = struct.unpack_from("<HBBII16sI", data, index)
        if magic in (0xFFFF, 0xEBEB):
            break
        if magic != 0x50AA or not size:
            raise CommandError("The ESP-IDF partition table is invalid.")
        name = label.split(b"\0", 1)[0].decode("ascii")
        entries[name] = {"type": kind, "subtype": subtype, "offset": offset, "size": size, "flags": flags}
    if not entries:
        raise CommandError("The ESP-IDF partition table is empty.")
    return entries


def build_command(path):
    if path:
        command = str(input_file(path))
    else:
        command = shutil.which("idf.py")
        if not command and os.environ.get("IDF_PATH"):
            candidate = Path(os.environ["IDF_PATH"]) / "tools/idf.py"
            command = str(candidate) if candidate.is_file() else None
        if not command:
            raise CommandError("ESP-IDF is unavailable. Activate its toolchain shell or supply --idf.")
    return [sys.executable, command] if command.endswith(".py") else [command]


def run_idf(command, project):
    milestone = -1
    largest_total = 0
    phase = "configuration"
    try:
        with subprocess.Popen(command, cwd=project, stdin=subprocess.DEVNULL,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as process:
            for line in process.stdout:
                if b"Processing " in line and b"dependencies" in line:
                    phase = "dependency resolution"
                elif progress := re.match(rb"^\[(\d+)/(\d+)\]", line):
                    phase = "compilation"
                    done, total = map(int, progress.groups())
                    if total < largest_total:
                        continue
                    if total > largest_total:
                        largest_total, milestone = total, -1
                    bucket = done * 4 // max(total, 1)
                    if bucket > milestone:
                        print(f"ESP-IDF compilation: {done}/{total} steps.", file=sys.stderr)
                        milestone = bucket
            code = process.wait()
    except OSError:
        raise CommandError("ESP-IDF could not start.") from None
    if code:
        raise CommandError(f"ESP-IDF failed during {phase} (exit {code}).")


def docker_command(docker, staging, directory):
    return [docker, "run", "--rm", "--log-driver", "none",
            "--mount", f"type=bind,source={staging},target=/handoff",
            "--mount", "type=volume,source=stackchan-idf-6.1-cache,target=/component-cache",
            "--env", "IDF_COMPONENT_CACHE_PATH=/component-cache",
            "--workdir", directory, "espressif/idf:v6.1"]


COPY_FLASH_FILES = """
import json
from pathlib import Path
import shutil

build = Path.cwd()
manifest = Path('flasher_args.json')
artifacts = json.loads(manifest.read_text())['flash_files'].values()
for name in [manifest, *(Path(file) for file in artifacts)]:
    if not name.resolve().is_relative_to(build):
        raise ValueError('Invalid build artifact path')
    destination = Path('/handoff/b') / name
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(name, destination)
"""


def build_in_docker(docker, staging, project, arguments):
    with tarfile.open(staging / "source.tar", "w") as archive:
        archive.add(project, arcname="firmware")
    # Keep compilation and managed-component extraction on Docker's Linux filesystem.
    command = 'mkdir -p /tmp/stackchan && tar -xf /handoff/source.tar -C /tmp/stackchan && ' \
              'cd /tmp/stackchan/firmware && idf.py "$@" build && ' \
              'cd /tmp/stackchan/b && python -c "$0"'
    run_idf([*docker_command(docker, staging, "/handoff"), "bash", "-ec", command,
             COPY_FLASH_FILES, *arguments], project)


def collect(build, destination, simulator_image, docker=None):
    arguments = read_json(build / "flasher_args.json")
    images = {}
    for kind in REQUIRED_IMAGES:
        value = arguments[kind]
        source = input_file(build / value["file"])
        if not source.is_relative_to(build.resolve()):
            raise CommandError("A build image resolves outside the fresh build directory.")
        output = destination / (kind + ".bin")
        shutil.copyfile(source, output)
        images[kind] = {"file": output.name, "offset": int(value["offset"], 0),
                        "sha256": digest(output), "bytes": output.stat().st_size}
    table = partitions((destination / "partition-table.bin").read_bytes())
    slots = [slot for slot in table.values() if slot["type"] == 0 and 0x10 <= slot["subtype"] <= 0x1F]
    if len(slots) < 2 or any(slot["size"] < images["app"]["bytes"] for slot in slots):
        raise CommandError("The fresh application does not fit the OTA slots.")
    identity = app_identity(destination / "app.bin")
    merged = None
    if simulator_image:
        merged = destination / "simulator.bin"
        output = "/handoff/b/simulator.bin" if docker else str(merged)
        tool = [*docker, "esptool"] if docker else [executable("esptool")]
        merge = [*tool, "--chip", "esp32s3", "merge-bin", "-o", output,
                 *arguments["write_flash_args"]]
        for offset, filename in arguments["flash_files"].items():
            path = input_file(build / filename)
            if not path.is_relative_to(build.resolve()):
                raise CommandError("A simulator image component resolves outside the fresh build directory.")
            merge.extend((offset, path.relative_to(build.resolve()).as_posix()))
        run(merge, "Simulator flash image merge", cwd=build)
        if docker:
            shutil.copyfile(build / "simulator.bin", merged)
    return images, identity, merged


def build_app(args, *, emulator_image=None):
    if emulator_image is not None and not args.sim_image:
        raise CommandError("An isolated emulator build requires a merged simulator image.")
    if not TARGET_NAME.fullmatch(args.target):
        raise CommandError("Use a short lowercase target name such as bender.")
    if args.preflight:
        public = [{**item, "changes": [{"path": entry["path"], "status": entry["status"]}
                                      for entry in item.get("changes", [])]} for item in inventory()]
        return {"target": args.target, "checkouts": public}
    # A disposable guest tests this checkout's exact build inputs. Deployment
    # manifests additionally track parallel work in every other checkout.
    checkouts = inventory(app_only=True) if emulator_image is None else None
    if args.docker and args.idf:
        raise CommandError("Choose either --docker or --idf.")
    if args.docker:
        docker = executable("docker")
        run([docker, "image", "inspect", "--format", "{{.Id}}", "espressif/idf:v6.1"],
            "Local ESP-IDF 6.1 Docker image", timeout=15)
    else:
        idf = build_command(args.idf)
    def selected_inputs():
        return local_inputs(args.sdkconfig, args.wake_model, allow_overlay=emulator_image is None)

    sources = build_inputs()
    extra = selected_inputs()
    fingerprint = state(sources, extra)
    parent = FIRMWARE / "build" / "stackchan" / args.target
    timestamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    started = time.time_ns()
    # Keep CMake-generated files and dependency resolution out of the selected checkout.
    with tempfile.TemporaryDirectory(prefix="stackchan-source-") as directory:
        staging = Path(directory)
        project = staging / "firmware"
        build = staging / "b"
        release = staging / "release"
        release.mkdir()
        for name, path in sources.items():
            target = staging / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, target)
        stage_local_inputs(project, extra)
        project_path = "/tmp/stackchan/firmware" if args.docker else project.as_posix()
        build_path = "/tmp/stackchan/b" if args.docker else build.as_posix()
        idf_args = ["-B", build_path, "-D", f"SDKCONFIG_DEFAULTS={project_path}/sdkconfig.defaults"]
        if extra["wake_model"]:
            idf_args.extend(("-D", f"STACKCHAN_FALLBACK_WAKE_MODEL={project_path}/fallback-wake.bin"))
        print("Building the complete ESP32-S3 application in an isolated source snapshot.", file=sys.stderr)
        if args.docker:
            build_in_docker(docker, staging, project, idf_args)
        else:
            run_idf([*idf, *idf_args, "build"], project)
        merge_runtime = docker_command(docker, staging, "/handoff/b") if args.docker and args.sim_image else None
        images, identity, merged = collect(build, release, args.sim_image, merge_runtime)
        if (fingerprint != state(build_inputs(), selected_inputs())
                or (checkouts is not None and checkouts != inventory(app_only=True))):
            raise CommandError("Firmware source or worktree state changed during the build. Reconcile and build again.")
        if emulator_image is not None:
            # A test trust root must never enter a deployment directory or receipt.
            with merged.open("rb") as source, emulator_image.open("xb") as target:
                shutil.copyfileobj(source, target)
            return {"simulator_image": str(emulator_image)}
        parent.mkdir(parents=True, exist_ok=True)
        destination = Path(tempfile.mkdtemp(prefix=timestamp + "-", dir=parent))
        for artifact in release.iterdir():
            shutil.copyfile(artifact, destination / artifact.name)
    manifest = destination / "manifest.json"
    write_json(manifest, {
        "schema": 1, "target": args.target, "started_ns": started, "source": fingerprint,
        "checkout": str(ROOT), "inventory": checkouts,
        "sdkconfig": str(extra["sdkconfig"]) if extra["sdkconfig"] else None,
        "wake_model": str(extra["wake_model"]) if extra["wake_model"] else None,
        "images": images, "app_elf_sha256": identity,
    })
    return {"target": args.target, "manifest": str(manifest), "app": str(destination / "app.bin"),
            "simulator_image": str(destination / merged.name) if merged else None}


def validate_artifacts(path):
    path = input_file(path)
    manifest = read_json(path)
    if (not isinstance(manifest, dict) or manifest.get("schema") != 1 or manifest.get("checkout") != str(ROOT)
            or not TARGET_NAME.fullmatch(manifest.get("target", ""))):
        raise CommandError("Use a manifest from a fresh build in this checkout.")
    if type(manifest.get("started_ns")) is not int or not 0 < manifest["started_ns"] <= time.time_ns():
        raise CommandError("The manifest build time is invalid.")
    for kind in REQUIRED_IMAGES:
        expected = manifest["images"][kind]
        if expected["file"] != kind + ".bin":
            raise CommandError("The manifest contains an invalid artifact name.")
        image = input_file(path.parent / expected["file"])
        if image.parent != path.parent or digest(image) != expected["sha256"] or image.stat().st_size != expected["bytes"]:
            raise CommandError("A firmware artifact changed after the build.")
    if app_identity(path.parent / "app.bin") != manifest["app_elf_sha256"]:
        raise CommandError("The application identity does not match the manifest.")
    return manifest, path.parent


def validate_manifest(path):
    manifest, directory = validate_artifacts(path)
    verify_sources(manifest)
    return manifest, directory


def source_comparison(manifest):
    sdkconfig = Path(manifest["sdkconfig"]) if manifest["sdkconfig"] else None
    wake_model = Path(manifest["wake_model"]) if manifest["wake_model"] else None
    same = manifest["source"] == state(build_inputs(), local_inputs(sdkconfig, wake_model))
    current = inventory(app_only=True)
    return same, current


def verify_sources(manifest):
    same, current = source_comparison(manifest)
    if not same or manifest["inventory"] != current:
        raise CommandError("Firmware source or worktree state changed. Reconcile and build again before deploying.")
