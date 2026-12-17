"""Check the installed registry and a relocated, self-contained ELF bundle."""

import ctypes
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def dynamic(image):
    return subprocess.check_output([reader, "-d", image], text=True)


def check_load(success):
    result = subprocess.run([app], capture_output=True, text=True)
    if success:
        require(result.returncode == 0, result.stderr)
    else:
        require(result.returncode != 0 and soname in result.stderr, result)
    try:
        module = ctypes.CDLL(str(plugin))
    except OSError as error:
        require(not success and soname in str(error), error)
    else:
        require(success and module.deployment_check() == 1, "Unexpected plugin")
        require(str(library.resolve()) in Path("/proc/self/maps").read_text(), library)


_, reader, prefix, libdir, artifact, soname, executable, source_plugin = sys.argv
registry = Path(artifact)
installed = Path(prefix, libdir).resolve()
require(registry.resolve().parent == installed, registry)
require((installed / soname).samefile(registry), soname)
tags = dynamic(registry)
require("SONAME" in tags and f"[{soname}]" in tags and "NODELETE" in tags, tags)

with tempfile.TemporaryDirectory() as work:
    stage = Path(work, "stage")
    (stage / "bin").mkdir(parents=True)
    (stage / libdir / "plugins").mkdir(parents=True)
    shutil.copy2(executable, stage / "bin/app")
    shutil.copy2(source_plugin, stage / libdir / "plugins/test.so")
    shutil.copy2(registry, stage / libdir / soname)
    bundle = stage.rename(Path(work, "moved bundle"))
    app = bundle / "bin/app"
    plugin = bundle / libdir / "plugins/test.so"
    library = bundle / libdir / soname
    for image, path in [(app, f"$ORIGIN/../{libdir}"), (plugin, "$ORIGIN/..")]:
        tags = dynamic(image)
        require("NODELETE" not in tags, tags)
        for key, value in [("NEEDED", soname), ("RUNPATH", path)]:
            require(
                any(key in line and f"[{value}]" in line for line in tags.splitlines()),
                tags,
            )
    # Use a fresh loader for the initial success so NODELETE cannot mask loss.
    subprocess.run([app], check=True)
    missing = library.rename(library.with_suffix(".missing"))
    check_load(False)
    missing.rename(library)
    check_load(True)
