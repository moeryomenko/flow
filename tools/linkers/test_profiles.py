"""Offline profile and proof tests. No compiler, linker or sanitizer required."""
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import profiles as p


class ProfileFlags(unittest.TestCase):
    def test_exact_matrix_and_lto_alias(self):
        matrix = set()
        for cc, modes in (("gcc", (None, "lto")), ("clang", (None, "thin-lto", "full-lto"))):
            expected = {(mode, san) for mode in modes for san in (None, "asan", "ubsan", "tsan")}
            profiles = p.profiles_for(cc)
            self.assertEqual(len(profiles), len(expected))
            self.assertEqual({(p.lto_mode(x), p.sanitizer(x)) for x in profiles}, expected)
            for profile in profiles:
                self.assertEqual(p.canonical(profile, cc), profile)
                matrix.add((cc, profile))
        self.assertEqual(len(matrix) * 3, 60)
        self.assertEqual(len(p.PROFILES), 16)
        self.assertEqual(set(p.PROFILES), {x for _, x in matrix})
        self.assertEqual(p.canonical("lto", "clang"), "thin-lto")

    def test_combined_flags_and_invalid_cross_product(self):
        for cc, mode, ipo in (("gcc", "lto", ["-flto=auto", "-fno-fat-lto-objects"]),
                              ("clang", "thin-lto", ["-flto=thin"]),
                              ("clang", "full-lto", ["-flto=full"])):
            self.assertEqual(p.flags(mode, cc), ipo)
            for san in ("asan", "ubsan", "tsan"):
                name = f"{mode}-{san}"
                self.assertEqual(p.flags(name, cc), ipo + p.flags(san, cc))
                self.assertEqual(p.sanitizer_flags(name), p.flags(san, cc))
        for cc, name in (("clang", "lto-asan"), ("gcc", "full-lto"),
                         ("gcc", "thin-lto-tsan"), ("clang", "full-lto-asan-tsan"),
                         ("gcc", "lto-lto"), ("unknown", "tsan")):
            with self.assertRaises(ValueError):
                p.flags(name, cc)
        for fn in (p.sanitizer, p.lto_mode, p.sanitizer_flags, p.env_for):
            with self.assertRaises(ValueError):
                fn("thin-lto-asan-tsan")

    def test_isolated_profiles(self):
        self.assertEqual(p.flags("lto", "gcc"), ["-flto=auto", "-fno-fat-lto-objects"])
        self.assertEqual(p.flags("lto", "clang"), ["-flto=thin"])
        for cc in ("gcc", "clang"):
            self.assertEqual(p.flags("base", cc), [])
            for profile, kind in (("asan", "address"), ("tsan", "thread"), ("ubsan", "undefined")):
                args = p.flags(profile, cc)
                self.assertEqual([x for x in args if x.startswith("-fsanitize=")], ["-fsanitize="+kind])
                self.assertIn("-fno-omit-frame-pointer", args)
                self.assertEqual("-fno-sanitize-recover=all" in args, profile == "ubsan")
        for pair in [("asan+tsan", "gcc"), ("lto", "unknown")]:
            with self.assertRaises(ValueError):
                p.flags(*pair)

    def test_runtime_options_are_replaced(self):
        with patch.dict(os.environ, {"TSAN_OPTIONS": "halt_on_error=0:suppressions=prior",
                                    "LSAN_OPTIONS": "suppressions=old", "FOO": "bar"}):
            self.assertEqual(p.env_for("base")["FOO"], "bar")
            for profile in p.PROFILES:
                env = p.env_for(profile)
                for key in ("ASAN_OPTIONS", "TSAN_OPTIONS", "UBSAN_OPTIONS", "LSAN_OPTIONS"):
                    if key == (p.sanitizer(profile) or "").upper() + "_OPTIONS":
                        self.assertIn("halt_on_error=1", env[key])
                        self.assertNotIn("suppressions", env[key])
                    else:
                        self.assertNotIn(key, env)
            self.assertIn("detect_leaks=0", p.env_for("asan")["ASAN_OPTIONS"])
            self.assertIn("suppressions=prior", os.environ["TSAN_OPTIONS"])


class Diagnostics(unittest.TestCase):
    def test_specific_prerequisite_failure(self):
        for text in (
            "FATAL: ThreadSanitizer: unexpected memory mapping 0x10-0x20",
            "FATAL: ThreadSanitizer: memory layout is incompatible, even though ASLR is disabled.",
            "ThreadSanitizer: CHECK failed: tsan_platform_linux.cpp:290 "
            "((personality(old_personality | ADDR_NO_RANDOMIZE))) != ((-1))",
            "Shadow memory range interleaves with an existing memory mapping.",
            "/usr/bin/ld: /usr/lib/LLVMgold.so: error loading plugin: no such file or directory",
            "g++: fatal error: '-fuse-linker-plugin', but liblto_plugin.so not found",
            "clang++: error: no such file or directory: '/lib/libclang_rt.asan-x86_64.a'",
            "ld.bfd: cannot find -ltsan: No such file or directory",
            "error while loading shared libraries: libasan.so.8: cannot open shared object file",
        ):
            self.assertTrue(p.is_blocked(text), text)

    def test_real_failures_win_over_host_diagnostics(self):
        blocked = "FATAL: ThreadSanitizer: unexpected memory mapping 0x10-0x20"
        for text in ("ERROR: AddressSanitizer: example", "src.cpp:10: runtime error: example",
                     "WARNING: ThreadSanitizer: example", "AddressSanitizer:DEADLYSIGNAL"):
            self.assertFalse(p.is_blocked(blocked + "\n" + text))
        for text in ("error loading plugin: incompatible ABI", "undefined reference to __asan_init",
                     "linker lacks plugin support", "test timed out", "Segmentation fault",
                     "LLVMgold.so: undefined symbol: example", "error: libFlow not found"):
            self.assertFalse(p.is_blocked(text), text)


class ObjectEvidence(unittest.TestCase):
    def test_exact_summary_match(self):
        thin = "<GLOBALVAL_SUMMARY_BLOCK NumWords=8>\n</GLOBALVAL_SUMMARY_BLOCK>"
        full = thin.replace("GLOBALVAL", "FULL_LTO_GLOBALVAL")
        for mode, ok, wrong, value in (("thin-lto", thin, full, "GLOBALVAL_SUMMARY_BLOCK"),
                                        ("full-lto", full, thin, "FULL_LTO_GLOBALVAL_SUMMARY_BLOCK")):
            self.assertEqual(p._llvm_summary(ok, mode), value)
            for bad in ("", wrong, ok + wrong, "GLOBALVAL_SUMMARY_BLOCK", "<GLOBALVAL_SUMMARY_BLOCK_X>"):
                with self.assertRaises(RuntimeError):
                    p._llvm_summary(bad, mode)

    def test_instrumentation_call_in_probe_only(self):
        target = "0000000000005afa <flow_probe_read>:\n"
        other = "000000000000badd <other_function>:\n"
        for san, symbol, suffix in (("asan", "__asan_report_load4", "@plt"),
                                    ("asan", "__asan_report_load4", "$plt"),
                                    ("ubsan", "__ubsan_handle_add_overflow_abort", ""),
                                    ("tsan", "__tsan_read4", "@Base")):
            call = f"    1cc:   e8 fc ff ff ff    call   10a0 <{symbol}{suffix}>\n"
            self.assertEqual(p._instrumentation_calls(target + call, san), [symbol])
            for bad in (other + call, target + other + call, target + call.replace("call", "lea"),
                        target + call.replace(symbol, "__" + san + "_init")):
                with self.assertRaises(RuntimeError):
                    p._instrumentation_calls(bad, san)

    def test_combined_profiles_require_symbols_only_after_lto(self):
        with tempfile.TemporaryDirectory() as d:
            obj = Path(d) / "main.o"
            obj.write_bytes(b"BC\xc0\xdetest")
            for profile in ("thin-lto-asan", "full-lto-ubsan"):
                p.check_object(obj, profile, "clang")
            obj.write_bytes(b"\x7fELFtest")
            with patch.object(p, "_readelf", side_effect=["Type: REL", ".gnu.lto_.opts"]):
                p.check_object(obj, "lto-tsan", "gcc")
        for profile in p.PROFILES:
            if not p.lto_mode(profile) or not p.sanitizer(profile):
                continue
            row = f"  9: 00000000 0 FUNC GLOBAL DEFAULT UND __{p.sanitizer(profile)}_hit"
            with patch.object(p, "_readelf", side_effect=["Type: DYN", row]):
                p.check_binary(Path("test"), profile)
            with patch.object(p, "_readelf", side_effect=["Type: EXEC", ""]):
                with self.assertRaises(RuntimeError):
                    p.check_binary(Path("test"), profile)

    def test_bitcode_and_native_fallback(self):
        with tempfile.TemporaryDirectory() as d:
            obj = Path(d) / "main.o"
            obj.write_bytes(b"BC\xc0\xdetest")
            p.check_object(obj, "lto", "clang")
            obj.write_bytes(b"\x7fELFtest")
            with self.assertRaises(RuntimeError):
                p.check_object(obj, "lto", "clang")
            sections = "[ 1] .text PROGBITS 000000 000040 000000 00 AX 0 0 1\n" \
                       "[ 2] .gnu.lto_.opts PROGBITS 000000 000040 000012 00 E 0 0 1"
            with patch.object(p, "_readelf", side_effect=["Type: REL", sections]):
                p.check_object(obj, "lto", "gcc")
            for bad in (sections.replace("000000 00 AX", "000020 00 AX"),
                        sections.replace(".gnu.lto_", ".native_")):
                with patch.object(p, "_readelf", side_effect=["Type: REL", bad]):
                    with self.assertRaises(RuntimeError):
                        p.check_object(obj, "lto", "gcc")

    def test_dynamic_and_static_runtime(self):
        for sym in ("__asan_init", "__tsan_read4", "__ubsan_handle_add_overflow_abort"):
            key = sym.split("_")[2]
            for ndx in ("UND", "17"):
                row = f"  9: 00000000 0 FUNC GLOBAL DEFAULT {ndx} {sym}"
                with patch.object(p, "_readelf", side_effect=["Type: DYN", row]):
                    p.check_binary(Path("test"), key)
                with patch.object(p, "_readelf", side_effect=["Type: EXEC", row]):
                    with self.assertRaises(RuntimeError):
                        p.check_binary(Path("test"), "base")
            with patch.object(p, "_readelf", side_effect=["Type: EXEC", ""]):
                with self.assertRaises(RuntimeError):
                    p.check_binary(Path("test"), key)


if __name__ == "__main__":
    unittest.main()
