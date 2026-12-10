#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Measured coverage of c/src under the fuzz corpus, and its ratchet.

Builds every harness in c/fuzz/harnesses.txt with LLVM source-based
coverage instrumentation, links c/src as separate units (not the
amalgamation, so numbers are per source file), replays the checked-in
corpus (c/fuzz/corpus) once per harness and reads line and branch
coverage per file of c/src from the merged profile.

Two builds are measured, because they answer different questions:

  real      the cipher that ships. The corpus was grown against the
            fuzzing-only identity cipher, so here its inputs fail
            authentication: this is what the corpus reaches of the
            product as shipped, plus the real-cipher stateful harness.
  identity  the fuzzing build (PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG): what
            the harnesses can reach once authentication is out of the way.

  scripts/fuzz-coverage.py check    measure and compare with the baseline
  scripts/fuzz-coverage.py update   measure and rewrite the baseline
  scripts/fuzz-coverage.py report   measure and list the uncovered lines
                                    per file (no baseline involved);
                                    `report --cached` reads the last
                                    measurement's lcov files instead

The baseline (c/fuzz/coverage-baseline.txt) is a ratchet in both
directions: a file whose coverage falls below it fails, and one whose
coverage rises fails too, telling the developer to raise the baseline.
The number therefore changes only by a commit. The baseline names the
toolchain and host it was measured on; LLVM versions count branches
differently, so a different clang major refuses to compare instead of
reporting noise.

Environment: FUZZ_CC (clang with libFuzzer; Homebrew LLVM on macOS),
LLVM_COV and LLVM_PROFDATA (default: next to FUZZ_CC), FUZZ_COVERAGE_WORK
(scratch directory, default c/fuzz/work-coverage).
"""
import os
import platform
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASELINE = "c/fuzz/coverage-baseline.txt"
HARNESSES = "c/fuzz/harnesses.txt"
CIPHERS = ("real", "identity")
VENDOR = "c/vendor/build"
# The core as the CMake build and the amalgamation compose it.
CORE_UNITS = [
    "pigeon", "crypto", "noise", "record", "session", "loopback",
    "pairingceremony_gen", "session_gen", "session_handshake", "listener",
    "pairing", "pairing_driver_fsm", "wire_gen",
]
IS_DARWIN = platform.system() == "Darwin"


def run(cmd, **kw):
    r = subprocess.run(cmd, cwd=ROOT, **kw)
    if r.returncode != 0:
        sys.exit(f"fuzz-coverage: {' '.join(cmd[:3])} ... failed ({r.returncode})")
    return r


def harness_table():
    out = []
    for line in open(os.path.join(ROOT, HARNESSES), encoding="utf-8"):
        line = line.split("#")[0].strip()
        if line:
            name, kind = line.split()
            out.append((name, kind))
    return out


def tools():
    cc = os.environ.get("FUZZ_CC")
    if not cc:
        for cand in ("/opt/homebrew/opt/llvm/bin/clang", "/usr/local/opt/llvm/bin/clang", "clang"):
            if shutil.which(cand):
                cc = cand
                break
    if not cc or not shutil.which(cc):
        sys.exit("fuzz-coverage: set FUZZ_CC to a clang with libFuzzer")
    real = os.path.realpath(shutil.which(cc))
    bindir = os.path.dirname(real)
    cov = os.environ.get("LLVM_COV") or os.path.join(bindir, "llvm-cov")
    prof = os.environ.get("LLVM_PROFDATA") or os.path.join(bindir, "llvm-profdata")
    for t in (cov, prof):
        if not os.path.exists(t):
            sys.exit(f"fuzz-coverage: {t} not found; set LLVM_COV / LLVM_PROFDATA")
    ver = subprocess.run([cc, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    major = re.search(r"version (\d+)", ver)
    return cc, cov, prof, ver, int(major.group(1)) if major else 0


def build(cc, cipher, work):
    """Compile the harnesses of one cipher; returns {name: binary}."""
    bdir = os.path.join(work, cipher)
    shutil.rmtree(bdir, ignore_errors=True)
    os.makedirs(bdir)
    flags = [
        "-g", "-O0", "-fprofile-instr-generate", "-fcoverage-mapping",
        "-fsanitize=fuzzer", "-DPIGEON_NOISE_TEST_HOOKS", "-DPIGEON_CRYPTO_LIBSODIUM",
        f"-I{VENDOR}/include",
    ]
    if cipher == "identity":
        flags += ["-DPIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG", "-DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION"]
    else:
        flags.append("-DPIGEON_FUZZ_REAL_CIPHER")
    if IS_DARWIN:
        flags.append("-fno-sanitize=function")
    # The units compile as the CMake build does; the harnesses see the
    # amalgamated header, as under scripts/fuzz.sh.
    unit_inc = ["-Ic/include", "-Ic/include/pigeon", "-Ic/src"]
    harness_inc = ["-Idist", "-Ic/src", "-Ic/include", "-Ic/fuzz"]
    objs = []
    for u in CORE_UNITS + ["ngtcp2_transport"]:
        o = os.path.join(bdir, u + ".o")
        run([cc, *flags, *unit_inc, "-c", f"c/src/{u}.c", "-o", o])
        objs.append(o)
    core = [o for o in objs if not o.endswith("ngtcp2_transport.o")]
    transport_obj = [o for o in objs if o.endswith("ngtcp2_transport.o")]
    sodium = [f"{VENDOR}/lib/libsodium.a"]
    ngtcp2 = [f"{VENDOR}/lib/libngtcp2_crypto_quictls.a", f"{VENDOR}/lib/libngtcp2.a",
              f"{VENDOR}/lib/libssl.a", f"{VENDOR}/lib/libcrypto.a"]
    if IS_DARWIN:
        ngtcp2 += ["-framework", "Security", "-framework", "CoreFoundation"]
    bins = {}
    for name, kind in harness_table():
        out = os.path.join(bdir, "fuzz_" + name)
        src = f"c/fuzz/fuzz_{name}.c"
        if kind == "real" and cipher != "real":
            continue # it exists to run the cipher that ships
        if kind in ("core", "real"):
            cmd = [cc, *flags, *harness_inc, src, *core, *sodium, "-lpthread", "-o", out]
        elif kind == "transport":
            cmd = [cc, *flags, *harness_inc, src, *core, *sodium, *ngtcp2, "-lpthread", "-ldl", "-o", out]
        elif kind == "lan":
            cmd = [cc, *flags, *harness_inc, src, *core, *transport_obj, *sodium, *ngtcp2, "-lpthread", "-ldl", "-o", out]
        else:
            sys.exit(f"fuzz-coverage: {HARNESSES}: unknown kind '{kind}' for {name}")
        run(cmd)
        bins[name] = out
    return bins


def replay(bins, cipher, work, prof):
    """Replay the checked-in corpus once per harness; returns the merged profile."""
    pdir = os.path.join(work, cipher + "-prof")
    shutil.rmtree(pdir, ignore_errors=True)
    os.makedirs(pdir)
    for name, binary in bins.items():
        env = dict(os.environ)
        env["LLVM_PROFILE_FILE"] = os.path.join(pdir, name + ".profraw")
        corpus = os.path.join(ROOT, "c/fuzz/corpus", name)
        r = subprocess.run([binary, "-runs=0", "-timeout=20", corpus], cwd=ROOT, env=env,
                           stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        if r.returncode != 0:
            sys.stderr.write(r.stderr[-3000:])
            sys.exit(f"fuzz-coverage: {cipher} replay of {name} exited {r.returncode}; "
                     "a corpus input fails (run scripts/fuzz.sh with FUZZ_REPLAY=1 for the report)")
    merged = os.path.join(work, cipher + ".profdata")
    run([prof, "merge", "-sparse", *[os.path.join(pdir, f) for f in sorted(os.listdir(pdir))],
         "-o", merged])
    return merged


def lcov(cov, bins, profdata):
    objs = list(bins.values())
    cmd = [cov, "export", "-format=lcov", f"-instr-profile={profdata}", objs[0]]
    for o in objs[1:]:
        cmd += ["-object", o]
    # Only the product's sources; harness and vendored code stay out.
    cmd += ["-ignore-filename-regex=(c/fuzz/|c/vendor/|/usr/|/Applications/|/opt/)"]
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit("fuzz-coverage: llvm-cov export failed:\n" + r.stderr[-2000:])
    return r.stdout


def parse_lcov(text):
    """{relative file: {lines: (hit, found), branches: (hit, found), uncovered: [line,...]}}"""
    out = {}
    cur = None
    for line in text.splitlines():
        if line.startswith("SF:"):
            path = os.path.relpath(line[3:], ROOT)
            cur = out.setdefault(path, {"da": {}, "br": {}})
        elif line.startswith("DA:") and cur is not None:
            n, c = line[3:].split(",")[:2]
            cur["da"][int(n)] = max(cur["da"].get(int(n), 0), int(c))
        elif line.startswith("BRDA:") and cur is not None:
            ln, blk, br, c = line[5:].split(",")
            key = (int(ln), blk, br)
            cur["br"][key] = max(cur["br"].get(key, 0), 0 if c == "-" else int(c))
    res = {}
    for path, d in out.items():
        if not path.startswith("c/src/"):
            continue
        da, br = d["da"], d["br"]
        res[path] = {
            "lines": (sum(1 for c in da.values() if c > 0), len(da)),
            "branches": (sum(1 for c in br.values() if c > 0), len(br)),
            "uncovered": sorted(n for n, c in da.items() if c == 0),
        }
    return res


def measure(ciphers):
    cc, cov, prof, ver, major = tools()
    work = os.environ.get("FUZZ_COVERAGE_WORK") or os.path.join(ROOT, "c/fuzz/work-coverage")
    os.makedirs(work, exist_ok=True)
    result = {}
    for cipher in ciphers:
        print(f"fuzz-coverage: building the {cipher}-cipher harnesses", file=sys.stderr)
        bins = build(cc, cipher, work)
        print(f"fuzz-coverage: replaying the corpus ({cipher})", file=sys.stderr)
        profdata = replay(bins, cipher, work, prof)
        text = lcov(cov, bins, profdata)
        with open(os.path.join(work, cipher + ".lcov"), "w", encoding="utf-8") as f:
            f.write(text)  # for `report --cached`, and for anyone reading it
        result[cipher] = parse_lcov(text)
    return result, ver, major


def host():
    return f"{platform.system().lower()}-{platform.machine()}"


def write_baseline(result, ver):
    lines = [
        "# Fuzz coverage of c/src under the checked-in corpus (c/fuzz/corpus).",
        "# Ratcheted by scripts/fuzz-coverage.py in both directions: a fall fails,",
        "# and a rise fails until this file is raised. Regenerate with",
        "#   scripts/fuzz-coverage.py update",
        "# and commit the change with the work that moved the number.",
        "#",
        "# cipher  file  lines_hit lines_total  branches_hit branches_total",
        f"# toolchain: {ver}",
        f"# host: {host()}",
    ]
    for cipher in CIPHERS:
        for path in sorted(result.get(cipher, {})):
            r = result[cipher][path]
            lines.append(f"{cipher} {path} {r['lines'][0]} {r['lines'][1]} "
                         f"{r['branches'][0]} {r['branches'][1]}")
    with open(os.path.join(ROOT, BASELINE), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


def read_baseline():
    base = {}
    meta = {}
    path = os.path.join(ROOT, BASELINE)
    if not os.path.exists(path):
        sys.exit(f"fuzz-coverage: no {BASELINE}; run scripts/fuzz-coverage.py update")
    for line in open(path, encoding="utf-8"):
        line = line.strip()
        m = re.match(r"# (toolchain|host): (.*)", line)
        if m:
            meta[m.group(1)] = m.group(2)
        if not line or line.startswith("#"):
            continue
        cipher, f, lh, lt, bh, bt = line.split()
        base.setdefault(cipher, {})[f] = {"lines": (int(lh), int(lt)), "branches": (int(bh), int(bt))}
    return base, meta


def cmp_ratio(now, then):
    """-1 fell, 0 same ratio, 1 rose (exact: cross-multiplied)."""
    (nh, nt), (bh, bt) = now, then
    a = nh * (bt or 1)
    b = bh * (nt or 1)
    if nt == 0 and bt == 0:
        return 0
    return (a > b) - (a < b)


def check():
    result, ver, major = measure(CIPHERS)
    base, meta = read_baseline()
    bmajor = re.search(r"version (\d+)", meta.get("toolchain", ""))
    if not bmajor or int(bmajor.group(1)) != major or meta.get("host") != host():
        sys.exit(f"fuzz-coverage: the baseline was measured with '{meta.get('toolchain')}' on "
                 f"{meta.get('host')}; this is '{ver}' on {host()}. LLVM counts branches "
                 "differently from release to release: measure with the baseline's toolchain, "
                 "or run `scripts/fuzz-coverage.py update` and commit the new baseline.")
    problems = []
    for cipher in CIPHERS:
        for path in sorted(set(result[cipher]) | set(base.get(cipher, {}))):
            now = result[cipher].get(path)
            then = base.get(cipher, {}).get(path)
            if now is None:
                problems.append(f"{cipher} {path}: in the baseline but no longer measured; run update")
                continue
            if then is None:
                problems.append(f"{cipher} {path}: new file with no baseline; run update and commit it")
                continue
            for kind in ("lines", "branches"):
                c = cmp_ratio(now[kind], then[kind])
                pct = lambda t: (100.0 * t[0] / t[1]) if t[1] else 100.0
                if c < 0:
                    problems.append(
                        f"{cipher} {path}: {kind} coverage FELL {pct(then[kind]):.2f}% -> "
                        f"{pct(now[kind]):.2f}% ({then[kind][0]}/{then[kind][1]} -> "
                        f"{now[kind][0]}/{now[kind][1]}); add corpus or harness coverage, "
                        "or lower the baseline deliberately")
                elif c > 0:
                    problems.append(
                        f"{cipher} {path}: {kind} coverage ROSE {pct(then[kind]):.2f}% -> "
                        f"{pct(now[kind]):.2f}%; raise the baseline: scripts/fuzz-coverage.py update, "
                        "then commit it with the change that did it")
                elif now[kind] != then[kind]:
                    problems.append(
                        f"{cipher} {path}: {kind} counts moved {then[kind]} -> {now[kind]} at the same "
                        "ratio; refresh the baseline: scripts/fuzz-coverage.py update")
    if problems:
        for p in problems:
            print("fuzz-coverage: " + p, file=sys.stderr)
        sys.exit(1)
    totals = {c: [sum(r["lines"][0] for r in result[c].values()), sum(r["lines"][1] for r in result[c].values()),
                  sum(r["branches"][0] for r in result[c].values()), sum(r["branches"][1] for r in result[c].values())]
              for c in CIPHERS}
    for c in CIPHERS:
        t = totals[c]
        print(f"fuzz-coverage: {c}: lines {t[0]}/{t[1]} ({100.0*t[0]/t[1]:.1f}%), "
              f"branches {t[2]}/{t[3]} ({100.0*t[2]/t[3]:.1f}%): at the baseline")


def ranges(nums):
    out = []
    for n in nums:
        if out and n == out[-1][1] + 1:
            out[-1][1] = n
        else:
            out.append([n, n])
    return ", ".join(str(a) if a == b else f"{a}-{b}" for a, b in out)


def report():
    if "--cached" in sys.argv[2:]:
        # The last measurement's lcov files, without a rebuild.
        work = os.environ.get("FUZZ_COVERAGE_WORK") or os.path.join(ROOT, "c/fuzz/work-coverage")
        result = {c: parse_lcov(open(os.path.join(work, c + ".lcov"), encoding="utf-8").read()) for c in CIPHERS}
        ver = "last measurement"
    else:
        result, ver, major = measure(CIPHERS)
    for cipher in CIPHERS:
        print(f"== {cipher} cipher ({ver})")
        for path in sorted(result[cipher]):
            r = result[cipher][path]
            lh, lt = r["lines"]
            bh, bt = r["branches"]
            print(f"{path}: lines {lh}/{lt} ({100.0*lh/max(lt,1):.1f}%) "
                  f"branches {bh}/{bt} ({100.0*bh/max(bt,1):.1f}%)")
            if r["uncovered"]:
                print(f"    uncovered lines: {ranges(r['uncovered'])}")


def update():
    result, ver, major = measure(CIPHERS)
    write_baseline(result, ver)
    print(f"fuzz-coverage: wrote {BASELINE}; commit it with the change that moved coverage")


if __name__ == "__main__":
    cmds = {"check": check, "update": update, "report": report}
    if len(sys.argv) < 2 or sys.argv[1] not in cmds or (len(sys.argv) > 2 and sys.argv[2:] != ["--cached"]):
        sys.exit(__doc__)
    cmds[sys.argv[1]]()
