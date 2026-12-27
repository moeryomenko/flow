"""Profile selection and positive evidence for native Linux toolchain probes."""
import json
import os
from pathlib import Path
import re
import shlex
import subprocess as sp

_SAN = {"asan": "address", "ubsan": "undefined", "tsan": "thread"}
_LTO_FLAGS = {
    "lto": ("-flto=auto", "-fno-fat-lto-objects"),
    "thin-lto": ("-flto=thin",),
    "full-lto": ("-flto=full",),
}
_MODES = {"gcc": (None, "lto"), "clang": (None, "thin-lto", "full-lto")}
_SPECS = {
    "-".join(x for x in (mode, san) if x) or "base": (mode, san)
    for mode in (None, *_LTO_FLAGS) for san in (None, *_SAN)
}
PROFILES = tuple(_SPECS)
_RUNTIME = {
    "asan": "ASAN_OPTIONS=halt_on_error=1:detect_leaks=0:exitcode=71",
    "ubsan": "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1:exitcode=72",
    "tsan": "TSAN_OPTIONS=halt_on_error=1:exitcode=73",
}


class Blocked(RuntimeError):
    """A missing prerequisite or known host mapping problem. Never a pass."""


def profiles_for(family: str) -> tuple[str, ...]:
    if family not in _MODES:
        raise ValueError(f"unknown compiler {family}")
    return tuple(p for p, (mode, _) in _SPECS.items() if mode in _MODES[family])


def canonical(profile: str, family: str) -> str:
    # Compatibility with the original --profile lto option on Clang.
    if profile == "lto" and family == "clang":
        return "thin-lto"
    if profile not in profiles_for(family):
        raise ValueError(f"unsupported compiler/profile {family}/{profile}")
    return profile


def lto_mode(profile: str) -> str | None:
    if profile not in _SPECS:
        raise ValueError(f"unknown profile {profile}")
    return _SPECS[profile][0]


def sanitizer(profile: str) -> str | None:
    if profile not in _SPECS:
        raise ValueError(f"unknown profile {profile}")
    return _SPECS[profile][1]


def sanitizer_flags(profile: str) -> list[str]:
    san = sanitizer(profile)
    if not san:
        return []
    opts = ["-fsanitize=" + _SAN[san], "-fno-omit-frame-pointer"]
    if san == "ubsan":
        opts.append("-fno-sanitize-recover=all")
    return opts


def flags(profile: str, family: str) -> list[str]:
    profile = canonical(profile, family)
    mode = lto_mode(profile)
    return [*_LTO_FLAGS.get(mode, ()), *sanitizer_flags(profile)]


def env_for(profile: str) -> dict[str, str]:
    san = sanitizer(profile)
    env = dict(os.environ, LC_ALL="C")
    for option in ("ASAN_OPTIONS", "UBSAN_OPTIONS", "TSAN_OPTIONS", "LSAN_OPTIONS"):
        env.pop(option, None)
    if san:
        key, value = _RUNTIME[san].split("=", 1)
        env[key] = value
    return env


def is_blocked(text: str) -> bool:
    """Classify a failed command's diagnostic. A detected finding always takes precedence."""
    if re.search(r"(?:ERROR|WARNING|SUMMARY): (?:Address|Thread|UndefinedBehavior|Leak)Sanitizer:"
                 r"|runtime error:|AddressSanitizer:DEADLYSIGNAL", text, re.I):
        return False
    mapping = (r"FATAL: ThreadSanitizer: (?:unexpected memory mapping|memory layout is incompatible)"
               r"|ThreadSanitizer: CHECK failed: [^\n]*personality\([^\n]*ADDR_NO_RANDOMIZE"
               r"|Shadow memory range interleaves with an existing memory mapping")
    missing = (r"cannot find -l(?:asan|ubsan|tsan)(?:\b|:)"
               r"|(?:LLVMgold\.so|liblto_plugin\.so|libclang_rt\.(?:a|ub|t)san[^\s:]*"
               r"|lib(?:a|ub|t)san\.so[^\s:]*)[^\n]*(?:no such file|not found|cannot open shared object)"
               r"|(?:cannot find|no such file or directory|not found)[^\n]*"
               r"(?:libclang_rt\.(?:a|ub|t)san|LLVMgold\.so|liblto_plugin\.so)"
               r"|liblto_plugin\.so not found")
    return bool(re.search(mapping, text, re.I) or re.search(missing, text, re.I))


def _readelf(option, path):
    return sp.check_output(["readelf", "-W", option, path], text=True,
                           errors="replace", env=dict(os.environ, LC_ALL="C"))


def _sanitizer_symbols(path, profile, relocatable):
    # GCC can use shared runtimes, Clang often links compiler-rt statically.
    # Inspect unstripped symbols instead of requiring a particular DT_NEEDED.
    symbols = _readelf("-s", path)
    names = {cols[7].split("@")[0] for line in symbols.splitlines()
             if len(cols := line.split()) >= 8 and cols[0].endswith(":")
             and (not relocatable or cols[6] == "UND") and cols[7].startswith("__")}
    expected = sanitizer(profile)
    for san in _SAN:
        hits = sorted(s for s in names if s.startswith("__" + san + "_"))
        if expected == san:
            if not hits:
                raise RuntimeError(f"{path}: missing {san} instrumentation symbols")
            return hits
        if not expected and hits:
            raise RuntimeError(f"{path}: unexpected {san} symbols in {profile}")
    return []


def check_object(path: Path, profile: str, family: str) -> None:
    mode = lto_mode(canonical(profile, family))
    with Path(path).open("rb") as stream:
        magic = stream.read(4)
    if mode and family == "clang":
        if magic not in (b"BC\xc0\xde", b"\xde\xc0\x17\x0b"):
            raise RuntimeError(f"{path}: expected LLVM bitcode")
        return
    if magic != b"\x7fELF" or not re.search(r"Type:\s+REL\b", _readelf("-h", path)):
        raise RuntimeError(f"{path}: expected an ELF relocatable object")
    sections = _readelf("-S", path)
    if mode:
        # A GCC fat object can silently link its ordinary .text without LTO.
        if ".gnu.lto_" not in sections:
            raise RuntimeError(f"{path}: GCC LTO sections missing")
        for line in sections.splitlines():
            match = re.match(r"\s*\[\s*\d+\]\s+(\S+)\s+PROGBITS\s+\S+\s+\S+\s+"
                             r"([0-9a-fA-F]+)\s+\S+\s+(\S+)", line)
            if match and "X" in match[3] and int(match[2], 16):
                raise RuntimeError(f"{path}: native code in {match[1]}, expected slim GCC LTO")
    else:
        if ".gnu.lto_" in sections:
            raise RuntimeError(f"{path}: unexpected LTO input in {profile}")
        _sanitizer_symbols(path, profile, True)


def check_binary(path: Path, profile: str) -> None:
    if profile not in PROFILES:
        raise ValueError(f"unknown profile {profile}")
    if not re.search(r"Type:\s+(?:EXEC|DYN)\b", _readelf("-h", path)):
        raise RuntimeError(f"{path}: expected a linked ELF image")
    _sanitizer_symbols(path, profile, False)


_SOURCES = {
    "main": """extern "C" int flow_probe_read(const int*, int);
int main(int argc, char**) {
  if (argc != 1) return 2;
  volatile int n = argc;
  int values[] = {40, 41};
  auto* volatile read = flow_probe_read;
  return read(values, n) + n == 43 ? 0 : 1;
}
""",
    "entry": """extern "C" __attribute__((used, noinline))
int flow_probe_read(const int* p, int i) { return p[i] + i; }
""",
}


def _llvm_summary(dump: str, mode: str) -> str:
    # Clang's Linux contract in clang/test/CodeGen/emit-summary-index.c.
    # We request ordinary, non-unified LTO on two small, single-module probes.
    expected = {"thin-lto": "GLOBALVAL_SUMMARY_BLOCK",
                "full-lto": "FULL_LTO_GLOBALVAL_SUMMARY_BLOCK"}[mode]
    blocks = re.findall(r"<((?:FULL_LTO_)?GLOBALVAL_SUMMARY_BLOCK)\b", dump)
    if blocks != [expected]:
        raise RuntimeError(f"{mode}: expected {expected} in LLVM bitcode, found {blocks}")
    return expected


def _instrumentation_calls(disassembly: str, san: str) -> list[str]:
    # Looking at the whole symbol table alone would count an unused static
    # runtime. Check the user function containing the load and signed addition.
    pattern = {
        "asan": r"__asan_(?:report_)?load\w*",
        "tsan": r"__tsan_(?:unaligned_|volatile_)?read\w*",
        "ubsan": r"__ubsan_handle_\w+",
    }[san]
    calls = set()
    inside = False
    for line in disassembly.splitlines():
        header = re.match(r"^\s*[\da-fA-F]+\s+<([^>]+)>:", line)
        if header:
            inside = header[1] == "flow_probe_read"
        elif inside and re.search(r"\b(?:call|jmp)q?\s", line):
            calls.update(re.findall(r"<(" + pattern + r")(?=\$plt>|[@+>])", line))
    if not calls:
        raise RuntimeError(f"no {san} instrumentation in flow_probe_read")
    return sorted(calls)


def preflight(b: Path, pair: str, profile: str) -> None:
    """Link and run two independent translation units outside all timers."""
    from verify import marker, settings

    compiler, linker, selector, _ = settings(pair)
    family = pair.split("-")[0]
    profile = canonical(profile, family)
    mode, san = lto_mode(profile), sanitizer(profile)
    opts = flags(profile, family)
    env = env_for(profile)
    root = Path(b).resolve() / "profiles"
    root.mkdir(parents=True, exist_ok=True)
    evidence = dict(profile=profile, pair=pair, flags=opts, runtime=_RUNTIME.get(san),
                    lto_mode=mode, sanitizer=san, objects={}, status="incomplete")
    proof = root / "probe.json"
    proof.write_text(json.dumps(evidence, indent=2) + "\n")

    def execute(stage, argv):
        cmd = [str(x) for x in argv]
        log = root / (stage + ".log")
        log.write_text(shlex.join(cmd) + "\n")
        try:
            child = sp.run(cmd, env=env, text=True, errors="replace", stdout=sp.PIPE,
                           stderr=sp.STDOUT, timeout=90)
        except FileNotFoundError as e:
            if stage != "run":
                raise Blocked(str(e)) from e
            raise
        text = child.stdout
        with log.open("a") as sink:
            sink.write(text + f"\nexit {child.returncode}\n")
        if child.returncode:
            error = Blocked if is_blocked(text) else RuntimeError
            raise error(f"{stage} failed ({child.returncode}), see {log}\n{text[-2000:]}")
        return text

    objects = []
    for name, body in _SOURCES.items():
        src, obj = root / (name + ".cpp"), root / (name + ".o")
        src.write_text(body)
        execute("compile-" + name, [compiler, "-std=c++23", "-O2", *opts, "-c", src, "-o", obj])
        check_object(obj, profile, family)
        if mode and family == "clang":
            dump = execute("bitcode-" + name, ["llvm-bcanalyzer", "-dump", obj])
            evidence["objects"][obj.name] = _llvm_summary(dump, mode)
        elif mode:
            evidence["objects"][obj.name] = "GCC slim IR"
        elif san:
            evidence["objects"][obj.name] = _sanitizer_symbols(obj, profile, True)
        else:
            evidence["objects"][obj.name] = "native"
        objects.append(obj)
    proof.write_text(json.dumps(evidence, indent=2) + "\n")
    exe = root / "probe"
    verbose = ["-v", "-Wl,-v"] if linker == "bfd" else ["-v"]
    text = execute("link", [compiler, "-O2", selector, *opts, *verbose, *objects, "-o", exe])
    if linker == "bfd" and not re.search(r"(?m)^GNU ld\b", text):
        raise RuntimeError("link command failed to identify GNU ld.bfd")
    marker(exe, linker)
    check_binary(exe, profile)
    if san:
        evidence["runtime_symbols"] = _sanitizer_symbols(exe, profile, False)[:20]
        dump = execute("instrumentation", ["objdump", "-d", "--disassemble=flow_probe_read", exe])
        evidence["instrumentation_calls"] = _instrumentation_calls(dump, san)
        proof.write_text(json.dumps(evidence, indent=2) + "\n")
    execute("run", [exe])
    evidence["status"] = "passed"
    proof.write_text(json.dumps(evidence, indent=2) + "\n")
