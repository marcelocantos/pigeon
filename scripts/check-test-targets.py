#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Fail when a Makefile target that runs tests is called by no gate.

`make test-c-ngtcp2` was a real test target that nothing called for
months. This finds that kind of target from the Makefile itself, never
from a list kept by hand:

  A target runs tests when its recipe invokes `go test`, a `./c/test/...`
  binary, `swift test`, `gradlew ... test`, `npm test` (or `npm run
  test...`), a Playwright run, a script under scripts/tests/, one of the
  harness binaries listed in RUNNERS below, or `$(MAKE)` of a target that
  runs tests; and when it names a target that runs tests as a
  prerequisite.

  A target is called when it is reachable from `make bullseye`, or from a
  `make` call in a CI workflow (.github/workflows/*.yml). Reachable means
  by prerequisites, by `$(MAKE) <target>` in a recipe, and by `make
  <target>` in a script that a recipe or a workflow runs (followed to any
  depth, as `scripts/<file>.sh`; other languages are not followed).

A test target that is not called must be listed in
scripts/test-target-exclusions.txt as `target | reason`. The check also
fails on a stale exclusion (the target is gone, no longer runs tests, or
is called now), so the list cannot rot.

  scripts/check-test-targets.py            check, exit 1 on a gap
  scripts/check-test-targets.py --list     print every target that runs
                                           tests and what calls it
  scripts/check-test-targets.py --root D   check the tree under D (the
                                           script's own tests use this)
"""
import argparse
import glob
import os
import re
import sys

DEFAULT_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MAKEFILE = "Makefile"
WORKFLOWS = ".github/workflows/*.yml"
EXCLUSIONS = "scripts/test-target-exclusions.txt"
GATE = "bullseye"

# What a recipe line runs, when it runs tests. (name, pattern)
RUNNERS = [
    ("go test", re.compile(r"\bgo test\b")),
    ("c test binary", re.compile(r"(?<![\w/.-])\./c/test/")),
    ("go run c/test", re.compile(r"\bgo run \./c/test/")),
    ("swift test", re.compile(r"\bswift test\b")),
    ("swift e2e", re.compile(r"\bswift run pigeon-e2e-swift\b")),
    ("gradle test", re.compile(r"\bgradlew\b[^\n]*\btest\b|:pigeon:test\b")),
    ("npm test", re.compile(r"\bnpm (?:run )?test\b")),
    ("playwright", re.compile(r"\bplaywright test\b")),
    ("python tests", re.compile(r"\bpython3\b[^\n]*\bscripts/tests/")),
    ("journey", re.compile(r"\bpigeon-journey\b")),
]

# `make` words that are not targets: flags and variable assignments.
SHELL_STOPS = re.compile(r"[;&|<>()`]|\\$")


class Target:
    def __init__(self, name):
        self.name = name
        self.prereqs = []
        self.recipe = []  # logical lines, comments removed
        self.line = 0


def logical_lines(text):
    """Physical lines joined across trailing backslashes, with their
    first line number."""
    out, cur, start = [], "", 0
    for n, raw in enumerate(text.splitlines(), 1):
        if not cur:
            start = n
        if raw.endswith("\\"):
            cur += raw[:-1] + " "
            continue
        out.append((start, cur + raw))
        cur = ""
    if cur:
        out.append((start, cur))
    return out


def parse_makefile(text):
    """name -> Target. Variable assignments, pattern rules, special
    targets and targets named by a variable are skipped."""
    targets = {}
    current = []
    rule = re.compile(r"^([^\s:=#$][^:=]*?)\s*:(?![:=])\s*([^#]*)")
    for n, line in logical_lines(text):
        if line.startswith("\t"):
            body = line.strip()
            if body.startswith(("#", "@#")):
                continue
            for t in current:
                t.recipe.append(body)
            continue
        current = []
        m = rule.match(line)
        if not m or line.startswith(("ifeq", "ifneq", "ifdef", "ifndef", "else", "endif")):
            continue
        names = m.group(1).split()
        if any(nm.startswith(".") or "%" in nm or "$" in nm for nm in names):
            continue
        prereqs = [p for p in m.group(2).replace("|", " ").split() if "$" not in p]
        for nm in names:
            t = targets.setdefault(nm, Target(nm))
            t.line = t.line or n
            t.prereqs += prereqs
            current.append(t)
    return targets


def make_calls(command):
    """Targets named by `make ...` / `$(MAKE) ...` calls in a command."""
    found = []
    for m in re.finditer(r"(?:(?<![\w./-])make|\$\(MAKE\))((?:\s+[^\s;&|<>()`]+)*)", command):
        for word in m.group(1).split():
            if word.startswith("-") or "=" in word or "$" in word:
                continue
            found.append(word)
    return found


def script_refs(command):
    return re.findall(r"(?<![\w./-])((?:\./)?scripts/[\w./-]+\.sh)", command)


def strip_comments(text):
    return "\n".join(l for l in text.splitlines() if not l.lstrip().startswith("#"))


def script_calls(root, ref, seen):
    """Make targets called by a script, and by the scripts it runs."""
    ref = ref.removeprefix("./")
    if ref in seen:
        return []
    seen.add(ref)
    path = os.path.join(root, ref)
    if not os.path.isfile(path):
        return []
    with open(path, encoding="utf-8") as f:
        body = strip_comments(f.read())
    found = []
    for line in body.splitlines():
        found += make_calls(line)
        for sub in script_refs(line):
            found += script_calls(root, sub, seen)
    return found


def runs_tests(targets):
    """name -> why, for every target that runs tests."""
    why = {}
    for t in targets.values():
        for line in t.recipe:
            for label, pat in RUNNERS:
                if pat.search(line):
                    why.setdefault(t.name, label)
    changed = True
    while changed:
        changed = False
        for t in targets.values():
            if t.name in why:
                continue
            callee = next(
                (c for line in t.recipe for c in make_calls(line) if c in why), None
            ) or next((p for p in t.prereqs if p in why), None)
            if callee:
                why[t.name] = "calls " + callee
                changed = True
    return why


def reachable(root, targets, roots):
    """Targets reachable from roots (a dict, root -> where it is named),
    each with where its root is named."""
    origin = {}
    queue = list(roots.items())
    seen_scripts = set()
    while queue:
        name, label = queue.pop()
        if name in origin:
            continue
        origin[name] = label
        t = targets.get(name)
        if not t:
            continue
        for p in t.prereqs:
            queue.append((p, label))
        for line in t.recipe:
            for c in make_calls(line):
                queue.append((c, label))
            for ref in script_refs(line):
                for c in script_calls(root, ref, seen_scripts):
                    queue.append((c, label))
    return origin


def ci_roots(root):
    """Targets named by `make` calls in the CI workflows, directly or
    through the scripts they run, with the file that names each."""
    roots = {}
    seen = set()
    for wf in sorted(glob.glob(os.path.join(root, WORKFLOWS))):
        rel = os.path.relpath(wf, root)
        with open(wf, encoding="utf-8") as f:
            body = strip_comments(f.read())
        for line in body.splitlines():
            for c in make_calls(line):
                roots.setdefault(c, rel)
            for ref in script_refs(line):
                for c in script_calls(root, ref, seen):
                    roots.setdefault(c, rel + " via " + ref)
    return roots


def read_exclusions(root):
    out = {}
    path = os.path.join(root, EXCLUSIONS)
    if not os.path.isfile(path):
        return out, []
    errors = []
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            name, sep, reason = (s.strip() for s in line.partition("|"))
            if not sep or not name or len(reason) < 10:
                errors.append(f"{EXCLUSIONS}:{n}: want `target | reason` (a real reason)")
                continue
            out[name] = reason
    return out, errors


def check(root, list_only=False):
    with open(os.path.join(root, MAKEFILE), encoding="utf-8") as f:
        targets = parse_makefile(f.read())
    if GATE not in targets:
        return [f"{MAKEFILE} has no {GATE} target"]
    tests = runs_tests(targets)
    gate = reachable(root, targets, {GATE: "make " + GATE})
    ci = reachable(root, targets, {k: "CI: " + v for k, v in ci_roots(root).items()})
    called = {n: gate.get(n) or ci[n] for n in tests if n in gate or n in ci}
    exclusions, problems = read_exclusions(root)

    if list_only:
        for n in sorted(tests):
            state = called.get(n) or ("excluded: " + exclusions[n] if n in exclusions else "NOT CALLED")
            print(f"{n:32} {tests[n]:20} {state}")
    for n in sorted(tests):
        if n in called or n in exclusions:
            continue
        problems.append(
            f"{MAKEFILE}:{targets[n].line}: `make {n}` runs tests ({tests[n]}) but neither "
            f"`make {GATE}` nor a CI workflow calls it. Call it from a gate, or list it in "
            f"{EXCLUSIONS} as `{n} | reason`."
        )
    for n in sorted(exclusions):
        if n not in targets:
            problems.append(f"{EXCLUSIONS}: `{n}` is not a Makefile target any more; remove it")
        elif n not in tests:
            problems.append(f"{EXCLUSIONS}: `{n}` does not run tests; remove it")
        elif n in called:
            problems.append(f"{EXCLUSIONS}: `{n}` is called now ({called[n]}); remove it")
    return problems


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--root", default=DEFAULT_ROOT)
    args = ap.parse_args()
    problems = check(args.root, args.list)
    for p in problems:
        print("check-test-targets: " + p, file=sys.stderr)
    if problems:
        return 1
    if not args.list:
        print("check-test-targets: every target that runs tests is called by a gate or excluded with a reason")
    return 0


if __name__ == "__main__":
    sys.exit(main())
