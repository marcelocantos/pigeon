# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""scripts/check-hardening.py against files built with and without each flag.

Each negative test builds the same program with exactly one hardening
flag removed and expects the check to fail on that property alone, so a
check that went quietly vacuous (always passing, or failing on
something else) is caught. ELF files are built for Linux whichever host
this runs on: with the host compiler on Linux, with `zig cc` elsewhere;
a host with neither skips the ELF tests and says so (CI has a compiler).
"""
import importlib.util
import os
import platform
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

spec = importlib.util.spec_from_file_location(
    "hardening", Path(__file__).resolve().parents[1] / "check-hardening.py")
hardening = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hardening)

PROGRAM = r"""
#include <string.h>
#include <stdio.h>
int main(int argc, char **argv)
{
    char buf[64];
    strcpy(buf, argv[argc > 1 ? 1 : 0]);   /* fortifiable, and a buffer to protect */
    puts(buf);
    return 0;
}
"""
GOOD = ["-O2", "-fstack-protector-strong", "-D_FORTIFY_SOURCE=2"]
ELF_GOOD = GOOD + ["-fPIE", "-pie", "-Wl,-z,relro,-z,now,-z,noexecstack"]
IS_LINUX = platform.system() == "Linux"


def elf_compiler():
    """Command prefix that builds a dynamic glibc x86_64 ELF, or None."""
    if IS_LINUX and shutil.which("cc"):
        return ["cc"]
    if shutil.which("zig"):
        return ["zig", "cc", "-target", "x86_64-linux-gnu.2.31"]
    return None


def failures(results):
    return sorted(prop for prop, ok, _ in results if ok is False)


class Fixture(unittest.TestCase):
    def build(self, cc, flags, name="a.out", extra=None):
        d = Path(self.tmp.name)
        src = d / "p.c"
        src.write_text(PROGRAM)
        out = d / name
        cmd = cc + flags + [str(src), "-o", str(out)] + (extra or [])
        r = subprocess.run(cmd, capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        return str(out)

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)


class NativeTest(Fixture):
    """Mach-O on macOS, ELF on Linux: the host's own format."""

    def setUp(self):
        super().setUp()
        if not shutil.which("cc"):
            self.skipTest("no host cc")
        self.cc = ["cc"]
        self.good = GOOD + (["-Wl,-z,relro,-z,now,-z,noexecstack", "-pie"] if IS_LINUX else [])

    def test_hardened_build_passes(self):
        self.assertEqual(failures(hardening.inspect(self.build(self.cc, self.good))), [])

    def test_no_stack_protector_fails(self):
        flags = [f for f in self.good if "stack-protector" not in f] + ["-fno-stack-protector"]
        self.assertEqual(failures(hardening.inspect(self.build(self.cc, flags))), ["stack protector"])

    def test_no_fortify_fails(self):
        flags = [f for f in self.good if "FORTIFY" not in f] + ["-U_FORTIFY_SOURCE", "-D_FORTIFY_SOURCE=0"]
        self.assertEqual(failures(hardening.inspect(self.build(self.cc, flags))), ["fortified libc calls"])

    def test_archive_members_are_checked(self):
        d = Path(self.tmp.name)
        for name, flags in (("good", self.good), ("bad", ["-O2", "-fno-stack-protector", "-D_FORTIFY_SOURCE=0"])):
            (d / "p.c").write_text(PROGRAM.replace("main", "entry_" + name))
            obj = d / f"{name}.o"
            subprocess.run(self.cc + flags + ["-c", str(d / "p.c"), "-o", str(obj)], check=True)
            lib = d / f"lib{name}.a"
            subprocess.run(["ar", "rcs", str(lib), str(obj)], check=True)
            res = failures(hardening.inspect(str(lib)))
            self.assertEqual(res, [] if name == "good" else ["fortified libc calls", "stack protector"])

    def test_cli_exit_status(self):
        good = self.build(self.cc, self.good, "good")
        bad = self.build(self.cc, ["-O2", "-fno-stack-protector"], "bad")
        script = str(Path(__file__).resolve().parents[1] / "check-hardening.py")
        self.assertEqual(subprocess.run(["python3", "-I", script, good], capture_output=True).returncode, 0)
        r = subprocess.run(["python3", "-I", script, bad], capture_output=True, text=True)
        self.assertEqual(r.returncode, 1)
        self.assertIn("FAIL", r.stdout)
        self.assertIn("stack protector", r.stdout)


@unittest.skipIf(elf_compiler() is None, "no compiler for Linux ELF (needs Linux cc or zig)")
class ElfTest(Fixture):
    def setUp(self):
        super().setUp()
        self.cc = elf_compiler()

    def flags_without(self, *drop, add=()):
        return [f for f in ELF_GOOD if f not in drop] + list(add)

    def test_hardened_build_passes(self):
        self.assertEqual(failures(hardening.inspect(self.build(self.cc, ELF_GOOD))), [])

    def test_no_stack_protector_fails(self):
        flags = self.flags_without("-fstack-protector-strong", add=["-fno-stack-protector"])
        self.assertEqual(failures(hardening.inspect(self.build(self.cc, flags))), ["stack protector"])

    def test_no_fortify_fails(self):
        flags = self.flags_without("-D_FORTIFY_SOURCE=2", add=["-U_FORTIFY_SOURCE", "-D_FORTIFY_SOURCE=0"])
        self.assertEqual(failures(hardening.inspect(self.build(self.cc, flags))), ["fortified libc calls"])

    def test_no_relro_fails(self):
        flags = self.flags_without("-Wl,-z,relro,-z,now,-z,noexecstack", add=["-Wl,-z,norelro", "-Wl,-z,now", "-Wl,-z,noexecstack"])
        self.assertEqual(failures(hardening.inspect(self.build(self.cc, flags))), ["full RELRO"])

    def test_partial_relro_fails(self):
        flags = self.flags_without("-Wl,-z,relro,-z,now,-z,noexecstack", add=["-Wl,-z,relro", "-Wl,-z,lazy", "-Wl,-z,noexecstack"])
        self.assertEqual(failures(hardening.inspect(self.build(self.cc, flags))), ["full RELRO"])

    def test_executable_stack_fails(self):
        # Not every linker will build an executable stack on request (lld
        # refuses `-z execstack`), so take a good file and set the one
        # flag a `-z execstack` link would: PF_X on PT_GNU_STACK.
        path = self.build(self.cc, ELF_GOOD)
        data = bytearray(Path(path).read_bytes())
        e_phoff, = struct.unpack_from("<Q", data, 32)
        e_phentsize, e_phnum = struct.unpack_from("<HH", data, 54)
        patched = False
        for i in range(e_phnum):
            off = e_phoff + i * e_phentsize
            p_type, p_flags = struct.unpack_from("<II", data, off)
            if p_type == hardening.PT_GNU_STACK:
                struct.pack_into("<I", data, off + 4, p_flags | hardening.PF_X)
                patched = True
        self.assertTrue(patched, "no PT_GNU_STACK in the good build")
        Path(path).write_bytes(bytes(data))
        self.assertEqual(failures(hardening.inspect(path)), ["non-executable stack"])

    def test_unoptimised_build_fails_fortify(self):
        # glibc's fortified headers need optimisation: at -O0 they do nothing.
        flags = ["-O0" if f == "-O2" else f for f in ELF_GOOD]
        self.assertIn("fortified libc calls", failures(hardening.inspect(self.build(self.cc, flags))))

    def test_no_pie_fails(self):
        flags = self.flags_without("-fPIE", "-pie", add=["-no-pie", "-fno-PIE"])
        self.assertEqual(failures(hardening.inspect(self.build(self.cc, flags))), ["PIE"])

    def test_shared_object(self):
        d = Path(self.tmp.name)
        (d / "so.c").write_text("int f(int x) { return x + 1; }\n")
        out = d / "lib.so"
        flags = ["-O2", "-fPIC", "-shared", "-Wl,-z,relro,-z,now,-z,noexecstack"]
        r = subprocess.run(self.cc + flags + [str(d / "so.c"), "-o", str(out)], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        # No stack buffer and no fortifiable call: the compile-time checks fail
        # honestly, while the load-time ones pass.
        res = {p: ok for p, ok, _ in hardening.inspect(str(out))}
        self.assertTrue(res["full RELRO"] and res["non-executable stack"] and res["PIE"])
        self.assertFalse(res["stack protector"])


if __name__ == "__main__":
    unittest.main()
