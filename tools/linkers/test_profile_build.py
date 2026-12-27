"""Profile integration checks with explicit fixtures. No dependency downloads."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import benchmark as bench
import profile_build as pb
import profiles as pf
import verify


class ProfilesAndConsumers(unittest.TestCase):
    def test_native_ipo_toolchain(self):
        for cc, prefix in [("gcc", "gcc"), ("clang", "llvm")]:
            with tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                with patch("shutil.which", side_effect=lambda n: "/opt/tools/" + n):
                    opts = pb.cmake_options(root, cc, "lto")
                script = (root / "flow-ipo.cmake").read_text()
                self.assertIn("INTERPROCEDURAL_OPTIMIZATION ON", script)
                self.assertIn(prefix+"-ar", script)
                self.assertIn(prefix+"-ranlib", script)
                self.assertIn("CMAKE_TOOLCHAIN_FILE", opts[0])
                self.assertNotIn("CMAKE_CXX_FLAGS", script)
                self.assertNotIn("-flto", " ".join(opts))
                with patch("shutil.which", return_value=None):
                    with self.assertRaises(pf.Blocked):
                        pb.cmake_options(root, cc, "lto")

    def test_explicit_clang_modes(self):
        for mode, value in [("thin-lto", "thin"), ("full-lto", "full"), ("lto", "thin")]:
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp) / "build with spaces"
                with patch("shutil.which", side_effect=lambda n: "/opt/tools/" + n):
                    opts = pb.cmake_options(root, "clang", mode)
                self.assertEqual(opts, [f"-DCMAKE_TOOLCHAIN_FILE:FILEPATH={root}/flow-ipo.cmake"])
                script = (root / "flow-ipo.cmake").read_text()
                self.assertIn("CMAKE_USER_MAKE_RULES_OVERRIDE_CXX", script)
                self.assertIn("${CMAKE_CURRENT_LIST_DIR}/flow-clang-ipo.cmake", script)
                override = (root / "flow-clang-ipo.cmake").read_text()
                self.assertIn(f'set(CMAKE_CXX_COMPILE_OPTIONS_IPO "-flto={value}")', override)
                self.assertEqual(override.count("-flto"), 1)
                self.assertNotIn("CMAKE_CXX_LINK_OPTIONS_IPO", override)

    def test_sanitizer_separate_from_ipo(self):
        with tempfile.TemporaryDirectory() as tmp, patch("shutil.which", side_effect=lambda n: "/bin/" + n):
            for family in ("gcc", "clang"):
                for profile in pf.profiles_for(family):
                    with self.subTest(family=family, profile=profile):
                        path = Path(tmp) / family / profile
                        opts = pb.cmake_options(path, family, profile)
                        common = pf.sanitizer_flags(profile)
                        flags = [x for x in opts if x.startswith("-DCMAKE_CXX_FLAGS:")]
                        expected = ["-DCMAKE_CXX_FLAGS:STRING=" + " ".join(common)] if common else []
                        self.assertEqual(flags, expected)
                        self.assertNotIn("-flto", " ".join(opts))
                        self.assertEqual((path / "flow-ipo.cmake").exists(), bool(pf.lto_mode(profile)))

    def test_60_configurations(self):
        rows = set()
        for pair in verify.PAIRS:
            family = pair.split("-")[0]
            selector = verify.settings(pair)[2]
            for profile in pf.profiles_for(family):
                rows.add((pair, profile))
                args = pf.flags(profile, family)
                cmd = " ".join(["c++", selector, *args, "x.o", "-o", "consumer"])
                self.assertEqual(pb.consumer_links(cmd, selector, family, profile), 1)
                other = "asan" if profile == "base" else "base"
                with self.assertRaises(RuntimeError):
                    pb.consumer_links(cmd, selector, family, other)
                for replacement in ("-fuse-ld=lld", ""):
                    with self.assertRaises(RuntimeError):
                        pb.consumer_links(cmd + "\n" + cmd.replace(selector, replacement),
                                          selector, family, profile)
        self.assertEqual(len(rows), 60)
        self.assertEqual(sum(bool(pf.sanitizer(p) and pf.lto_mode(p)) for _, p in rows), 27)

    def test_disabled_or_mixed_flags(self):
        cases = [("lto", "-fno-lto"), ("lto", "-ffat-lto-objects"),
                 ("asan", "-fsanitize=thread"), ("ubsan", "-fsanitize-recover=all"),
                 ("tsan", "-fno-sanitize=thread"), ("base", "-flto=thin"),
                 ("lto-ubsan", "-fsanitize-trap=undefined"),
                 ("lto-tsan", "-fno-sanitize=all"), ("lto-asan", "-fomit-frame-pointer")]
        for profile, extra in cases:
            with self.assertRaises(RuntimeError):
                pb.check_options(pf.flags(profile, "gcc") + [extra], "gcc", profile)

    def test_combined_requires_both_flags_and_right_mode(self):
        for family in ("gcc", "clang"):
            for profile in pf.profiles_for(family):
                if not (pf.sanitizer(profile) and pf.lto_mode(profile)):
                    continue
                args = pf.flags(profile, family)
                for i in range(len(args)):
                    with self.assertRaises(RuntimeError):
                        pb.check_options(args[:i] + args[i+1:], family, profile)
                with self.assertRaises(RuntimeError):
                    pb.check_options(args + ["-flto"], family, profile)
        for actual, expected in [("thin-lto-asan", "full-lto-asan"), ("full-lto-tsan", "thin-lto-tsan")]:
            with self.assertRaises(RuntimeError):
                pb.check_options(pf.flags(actual, "clang"), "clang", expected)

    def test_nested_cache(self):
        with tempfile.TemporaryDirectory() as tmp:
            cache = Path(tmp) / "CMakeCache.txt"
            cache.write_text("CMAKE_INTERPROCEDURAL_OPTIMIZATION:BOOL=ON\n"
                             "CMAKE_TOOLCHAIN_FILE:FILEPATH=/path/flow-ipo.cmake\n"
                             "CMAKE_CXX_COMPILER_AR:FILEPATH=/path/gcc-ar\n"
                             "CMAKE_CXX_COMPILER_RANLIB:FILEPATH=/path/gcc-ranlib\n"
                             "CMAKE_AR:FILEPATH=/path/gcc-ar\nCMAKE_RANLIB:FILEPATH=/path/gcc-ranlib\n")
            pb.check_profile_cache(cache, "gcc", "lto")
            with self.assertRaises(RuntimeError):
                pb.check_profile_cache(cache, "gcc", "base")
            cache.write_text("CMAKE_CXX_FLAGS:STRING=" + " ".join(pf.flags("tsan", "gcc")) + "\n")
            pb.check_profile_cache(cache, "gcc", "tsan")
            with self.assertRaises(RuntimeError):
                pb.check_profile_cache(cache, "gcc", "lto")

    def test_combined_consumer_cache(self):
        with tempfile.TemporaryDirectory() as tmp, patch("shutil.which", side_effect=lambda n: "/bin/" + n):
            root = Path(tmp)
            pb.cmake_options(root, "clang", "full-lto-ubsan")
            cache = root / "CMakeCache.txt"
            data = ("CMAKE_INTERPROCEDURAL_OPTIMIZATION:BOOL=ON\n"
                    "CMAKE_CXX_COMPILER_AR:FILEPATH=/bin/llvm-ar\n"
                    "CMAKE_CXX_COMPILER_RANLIB:FILEPATH=/bin/llvm-ranlib\n"
                    "CMAKE_AR:FILEPATH=/bin/llvm-ar\nCMAKE_RANLIB:FILEPATH=/bin/llvm-ranlib\n"
                    f"CMAKE_TOOLCHAIN_FILE:FILEPATH={root}/flow-ipo.cmake\n"
                    f"CMAKE_USER_MAKE_RULES_OVERRIDE_CXX:FILEPATH={root}/flow-clang-ipo.cmake\n"
                    "CMAKE_CXX_FLAGS:STRING=" + " ".join(pf.sanitizer_flags("ubsan")) + "\n")
            cache.write_text(data)
            pb.check_profile_cache(cache, "clang", "full-lto-ubsan")
            for other in ("full-lto", "thin-lto-ubsan", "full-lto-asan"):
                with self.assertRaises(RuntimeError):
                    pb.check_profile_cache(cache, "clang", other)
            for broken in (data.replace("llvm-ar", "ar"), data.replace("llvm-ranlib", "ranlib"),
                           data.replace("CMAKE_TOOLCHAIN_FILE", "DROPPED"),
                           data.replace("-fsanitize=", "-flto=full -fsanitize="),
                           data.replace("flow-clang-ipo.cmake", "missing.cmake"),
                           data + "CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE:BOOL=OFF\n"):
                cache.write_text(broken)
                with self.assertRaises(RuntimeError):
                    pb.check_profile_cache(cache, "clang", "full-lto-ubsan")

    def test_ipo_exclusions(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(pf, "check_object"):
            b = Path(tmp)
            path = b / "compile_commands.json"
            for family, profile in [("gcc", "lto"), ("gcc", "lto-tsan"),
                                    ("clang", "thin-lto-ubsan"), ("clang", "full-lto-asan")]:
                data = []
                for name in ("app", "flow-coroutine-observer", "flow-hosted",
                             "flow-kernel-avx2", "flow-kernel-fma", "flow-kernel-avx512", "flow-fabric"):
                    args = ["c++", "-c", "main.cpp", "-o", f"CMakeFiles/{name}.dir/main.cpp.o"]
                    args += pf.flags(profile, family) if name in ("app", "flow-fabric") else pf.sanitizer_flags(profile)
                    data.append({"directory": tmp, "arguments": args})
                path.write_text(json.dumps(data))
                pb.verify_compile(b, "app", family, profile, True)
                proof = json.loads((b / "compile-proof.json").read_text())
                self.assertEqual(len(proof["ipo_excluded"]), 5)
                self.assertEqual(proof["sanitizer"], pf.sanitizer(profile))
                data[1]["arguments"].append("-flto")
                path.write_text(json.dumps(data))
                with self.assertRaises(RuntimeError):
                    pb.verify_compile(b, "app", family, profile, True)
                data[1]["arguments"].pop()
                if pf.sanitizer(profile):
                    data[1]["arguments"].pop()
                    path.write_text(json.dumps(data))
                    with self.assertRaises(RuntimeError):
                        pb.verify_compile(b, "app", family, profile, True)

    def test_missing_consumer_instrumentation(self):
        with tempfile.TemporaryDirectory() as tmp:
            db = Path(tmp) / "compile_commands.json"
            args = ["clang++", "-c", "a.cpp", *pf.flags("thin-lto-asan", "clang")]
            db.write_text(json.dumps([{"arguments": args}]))
            self.assertEqual(pb.consumer_compiles(db, "clang", "thin-lto-asan"), 1)
            db.write_text(json.dumps([{"arguments": args}, {"arguments": args[:-1]}]))
            with self.assertRaises(RuntimeError):
                pb.consumer_compiles(db, "clang", "thin-lto-asan")

    def test_preprocessing_is_not_a_consumer_link(self):
        scan = "g++ -E input.cpp -fdeps-target=a.cpp.o -o a.cpp.o.ddi.i"
        link = "g++ -fuse-ld=bfd a.cpp.o -o consumer"
        self.assertEqual(pb.consumer_links(scan + "\n" + link, "-fuse-ld=bfd", "gcc", "base"), 1)
        with self.assertRaises(RuntimeError):
            pb.consumer_links(scan, "-fuse-ld=bfd", "gcc", "base")

    def test_driver_lto_flags(self):
        for cc in ("gcc", "clang"):
            for profile in pf.profiles_for(cc):
                opts = bench.driver_flags(profile, cc)
                self.assertEqual("-fno-lto" in opts, not pf.lto_mode(profile))
                pb.check_options(opts, cc, profile)

    def test_profile_selection(self):
        self.assertEqual(bench.parse(["--out", "a"]).profile, "base")
        for value in ("all", "lto-asan", "thin-lto-ubsan", "full-lto-tsan"):
            self.assertEqual(bench.parse(["--out", "a", "--profile", value]).profile, value)


if __name__ == "__main__":
    unittest.main()
