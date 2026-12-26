"""CMake/CTest driver shared between the native and offline Docker test paths."""

import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET


MBED_TESTS = ("admin_security", "backup_key", "backup_cipher", "backup_codec",
              "backup_store", "recap_store", "reminder_store")
LVGL_TESTS = ("sd_avatar", "speech_bubble")


def host_tests(source, cjson, mbedtls, lvgl, sanitizers):
    """Keep compiler and test logs private, returning only test identifiers and counts."""
    expected = {p.stem for p in (source / "tests").glob("*_test.cpp") if p.stem.isidentifier()}
    skipped = {}
    if not cjson or not (cjson / "cJSON.c").is_file():
        return {"error": "cJSON missing. Supply --cjson-dir or populate the IDF cache.",
                "skipped": len(expected)}
    with tempfile.TemporaryDirectory(prefix="stackchan-host-") as directory:
        build = Path(directory)
        configure = ["cmake", "-S", str(source / "tests"), "-B", directory,
                     "-DCJSON_DIR=" + str(cjson), "-DCMAKE_BUILD_TYPE=Debug"]
        if mbedtls:
            configure.append("-DMBEDTLS_SOURCE_DIR=" + str(mbedtls))
        else:
            skipped.update({name + "_test": "Mbed TLS unavailable" for name in MBED_TESTS})
        if lvgl and (source / "components/smooth_ui_toolkit/src").is_dir():
            configure.extend(["-DLVGL_SOURCE_DIR=" + str(lvgl),
                              "-DLV_BUILD_CONF_PATH=" + str(source / "tests/lv_conf.h")])
        else:
            skipped.update({name + "_test": "LVGL or Smooth UI unavailable" for name in LVGL_TESTS})
        flags = ""
        if mbedtls == Path("/opt/esp/idf/components/mbedtls/mbedtls"):
            # IDF's Mbed TLS sources include ESP-only wrappers around the normal host headers.
            # Expose just those headers in this temporary build, leaving the image unmodified.
            compat = build / "compat/mbedtls"
            compat.mkdir(parents=True)
            for name in ("bignum.h", "ecp.h"):
                (compat / name).write_text(f'#include "mbedtls/private/{name}"\n')
            flags = "-I" + str(compat.parent)
        if sanitizers:
            flags += " -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all"
            if sys.platform == "linux":
                # Avoid address-space collisions between PIE and ASan shadow memory.
                flags += " -fno-pie"
                configure.append("-DCMAKE_EXE_LINKER_FLAGS=-no-pie")
        if flags:
            configure.extend(["-DCMAKE_C_FLAGS=" + flags, "-DCMAKE_CXX_FLAGS=" + flags])

        for stage, command in (("configure", configure), ("build", [
                "cmake", "--build", directory, "--config", "Debug", "--parallel", "4"])):
            result = subprocess.run(command, cwd=directory, stdin=subprocess.DEVNULL,
                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=600)
            if result.returncode:
                return {"error": "Host CMake " + stage + " failed.", "skipped": len(expected)}
        report = build / "tests.xml"
        result = subprocess.run(["ctest", "-C", "Debug", "--timeout", "60", "--output-junit", str(report)],
                                cwd=directory, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL, timeout=300)
        if not report.is_file():
            return {"error": "CTest did not produce a report. Use CMake 3.21 or later."}
        tests = ET.parse(report).findall("testcase")
        failed = []
        seen = set()
        for test in tests:
            name = test.get("name", "")
            if not re.fullmatch(r"[a-zA-Z0-9_]+_test", name):
                return {"error": "Unexpected CTest identifier."}
            seen.add(name)
            if test.find("skipped") is not None:
                skipped[name] = "CTest skipped this test"
            elif test.find("failure") is not None or test.find("error") is not None:
                failed.append(name)
        for name in expected - seen - skipped.keys():
            skipped[name] = "Missing from the CTest build"
        skipped = {k: v for k, v in skipped.items() if k in expected or k in seen}
        counts = {"passed": len(seen - skipped.keys()) - len(failed), "failed": len(failed),
                  "skipped": len(skipped), "skip_reasons": skipped, "failed_tests": failed}
        if not seen or (result.returncode and not failed):
            counts["error"] = "CTest execution failed or found no tests."
        return counts


if __name__ == "__main__":
    # This entry point runs only in the IDF container. All build output lives in /tmp.
    root = Path.cwd()
    cache = Path("/cache")
    cjson = next(cache.glob("*/espressif__cjson_1.7.19*/cJSON"), None)
    lvgl = next(cache.glob("*/lvgl__lvgl_9.5.0*"), None)
    mbedtls = Path("/opt/esp/idf/components/mbedtls/mbedtls")
    options = [root / name if (root / name).is_dir() else default
               for name, default in (("cjson", cjson), ("mbedtls", mbedtls), ("lvgl", lvgl))]
    print(json.dumps(host_tests(root, *options, "--sanitizers" in sys.argv)))
