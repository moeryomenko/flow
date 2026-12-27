"""Apply a single profile to isolated builds. Audit actual commands and IR."""
import json
import os
from pathlib import Path
import re
import shlex
import shutil

import profiles as pf


def cmake_options(build, family, profile):
    """Use native CMake IPO so each Flow target retains its IPO OFF opt-out."""
    profile = pf.canonical(profile, family)
    # Sanitizer instrumentation is independent of IPO. It must reach both
    # native-only targets and the final link, including installed consumers.
    common = pf.sanitizer_flags(profile)
    sanitize = ["-DCMAKE_CXX_FLAGS:STRING=" + " ".join(common)] if common else []
    if not pf.lto_mode(profile):
        return ["-DCMAKE_INTERPROCEDURAL_OPTIMIZATION:BOOL=OFF", *sanitize]

    # Flow already passes CMAKE_TOOLCHAIN_FILE to its isolated package consumers.
    # Mixed native/IR archives need the ordinary archiver to understand IR as well.
    prefix = {"gcc": "gcc-", "clang": "llvm-"}[family]
    commands = ['set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON CACHE BOOL "Enable IPO")']
    for name in ("ar", "ranlib"):
        tool = shutil.which(prefix + name)
        if not tool:
            raise pf.Blocked(f"missing LTO archive tool {prefix + name}")
        path = os.path.abspath(tool)  # Keep symlink basename for llvm-ranlib.
        if any(c in path for c in ("\n", ";", "]==]")):
            raise ValueError(f"unsupported tool path {path!r}")
        for key in ("CMAKE_", "CMAKE_CXX_COMPILER_"):
            commands.append(f'set({key}{name.upper()} [==[{path}]==] CACHE FILEPATH "LTO tool")')

    build = build.absolute()
    build.mkdir(parents=True, exist_ok=True)
    if family == "clang":
        # CMake 4.4.5 loads the CXX override after Compiler/Clang.cmake.
        # cmLocalGenerator uses COMPILE_OPTIONS_IPO for BOTH the C++ compile
        # and driver link. Adding a second -flto via LINK_OPTIONS_IPO or
        # CMAKE_CXX_FLAGS would permit conflicting modes or ignore IPO OFF.
        option = pf.flags(profile, family)[0]
        (build / "flow-clang-ipo.cmake").write_text(
            'if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")\n'
            '  message(FATAL_ERROR "Clang required for the selected IPO mode")\n'
            'endif()\n'
            f'set(CMAKE_CXX_COMPILE_OPTIONS_IPO "{option}")\n')
        commands.append('set(CMAKE_USER_MAKE_RULES_OVERRIDE_CXX '
                        '"${CMAKE_CURRENT_LIST_DIR}/flow-clang-ipo.cmake" '
                        'CACHE FILEPATH "Select the Clang IPO mode")')
    file = build / "flow-ipo.cmake"
    file.write_text("\n".join(commands) + "\n")
    return [f"-DCMAKE_TOOLCHAIN_FILE:FILEPATH={file}", *sanitize]


def check_options(args, family, profile):
    """Require the same unambiguous mode at compilation and driver link."""
    profile = pf.canonical(profile, family)
    expected = pf.flags(profile, family)
    ipo = bool(pf.lto_mode(profile))
    lto = [x for x in args if x == "-flto" or x.startswith("-flto=")]
    if (lto != (expected[:1] if ipo else []) or
            (ipo and ("-fno-lto" in args or "-ffat-lto-objects" in args))):
        raise RuntimeError(f"missing or conflicting {family} IPO for {profile} in {args}")
    san = [x for x in args if x.startswith("-fsanitize=")]
    wanted = pf.sanitizer_flags(profile)
    if (san != wanted[:1] or any(x not in args for x in expected)
            or (wanted and ("-fomit-frame-pointer" in args or
                            any(x.startswith(("-fno-sanitize=", "-fsanitize-recover=",
                                              "-fsanitize-trap=")) for x in args)))):
        raise RuntimeError(f"missing or conflicting {profile} flags in {args}")


def check_profile_cache(cache, family, profile):
    profile = pf.canonical(profile, family)
    values = dict(re.findall(r"^([A-Z0-9_]+):[^=\n]+=(.*)$", cache.read_text(), re.M))
    ipo = bool(pf.lto_mode(profile))
    for key in ("CMAKE_INTERPROCEDURAL_OPTIMIZATION", "CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE"):
        if key.endswith("_RELEASE") and key not in values:
            continue
        if (values.get(key, "OFF").upper() in ("TRUE", "ON", "YES", "1")) != ipo:
            raise RuntimeError(f"{cache}: unexpected {key} for {profile}")
    # CMake owns -flto per target. Global flags may only select the sanitizer.
    common = shlex.split(values.get("CMAKE_CXX_FLAGS", ""))
    check_options(common, family, pf.sanitizer(profile) or "base")
    if ipo:
        for key in ("CMAKE_AR", "CMAKE_RANLIB", "CMAKE_TOOLCHAIN_FILE"):
            if not values.get(key) or values[key].endswith("-NOTFOUND"):
                raise RuntimeError(f"{cache}: missing {key}")
        prefix = "gcc-" if family == "gcc" else "llvm-"
        for key in ("AR", "RANLIB"):
            for scope in ("CMAKE_", "CMAKE_CXX_COMPILER_"):
                name = scope + key
                if Path(values.get(name, "")).name != prefix + key.lower():
                    raise RuntimeError(f"{cache}: unexpected {name} for {profile}")
        if family == "clang":
            override = Path(values.get("CMAKE_USER_MAKE_RULES_OVERRIDE_CXX", ""))
            option = pf.flags(profile, family)[0]
            line = f'set(CMAKE_CXX_COMPILE_OPTIONS_IPO "{option}")'
            if not override.is_file() or line not in override.read_text().splitlines():
                raise RuntimeError(f"{cache}: missing Clang IPO override for {profile}")


def verify_compile(build, target, family, profile, full=False):
    profile = pf.canonical(profile, family)
    ipo = pf.lto_mode(profile)
    san = pf.sanitizer(profile)
    data = json.loads((build / "compile_commands.json").read_text())
    selected, isolated = [], set()
    for entry in data:
        args = entry.get("arguments") or shlex.split(entry["command"])
        if "-o" not in args:
            continue
        name = args[args.index("-o") + 1]
        if f"CMakeFiles/{target}.dir/" in name or (ipo and "CMakeFiles/flow-fabric.dir/" in name):
            check_options(args, family, profile)
            path = Path(entry["directory"]) / name
            pf.check_object(path, profile, family)
            selected.append(name)
        if ipo:
            match = re.search(r"CMakeFiles/(flow-(?:coroutine-observer|hosted|kernel-[^/]+))\.dir/", name)
            if match:
                check_options(args, family, san or "base")
                isolated.add(match[1])
    if not any(f"CMakeFiles/{target}.dir/" in n for n in selected):
        raise RuntimeError(f"compile evidence missing for {target}")
    if ipo:
        if not any("CMakeFiles/flow-fabric.dir/" in n for n in selected):
            raise RuntimeError("missing flow-fabric IR")
        required = {"flow-hosted", "flow-kernel-avx2", "flow-kernel-avx512", "flow-kernel-fma"}
        if full:
            required.add("flow-coroutine-observer")
        if not required <= isolated:
            raise RuntimeError(f"missing IPO exclusions: {sorted(required - isolated)}")
    (build / "compile-proof.json").write_text(json.dumps({
        "profile": profile, "lto": ipo, "sanitizer": san,
        "checked_objects": selected, "ipo_excluded": sorted(isolated)
    }, indent=2) + "\n")


def consumer_compiles(database, family, profile):
    entries = json.loads(database.read_text())
    if not entries:
        raise RuntimeError(f"{database}: no consumer compilations")
    for entry in entries:
        args = entry.get("arguments") or shlex.split(entry["command"])
        check_options(args, family, profile)
    return len(entries)


def consumer_links(log, selector, family, profile):
    count = 0
    for line in log.splitlines():
        if " -o " not in line:
            continue
        args = shlex.split(line)
        # GCC's C++ dependency scan uses -E and -fdeps-target=...cpp.o.
        if "-c" in args or "-E" in args:
            continue
        selectors = [x for x in args if x.startswith(("-fuse-ld=", "--ld-path="))]
        if not selectors and not any(x.endswith((".o", ".a")) for x in args):
            continue
        if selectors != [selector]:
            raise RuntimeError(f"missing or ambiguous consumer linker in {line}")
        check_options(args, family, profile)
        count += 1
    if not count:
        raise RuntimeError(f"no consumer link with {selector} / {profile}")
    return count
