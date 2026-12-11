#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Every security claim pigeon publishes names a check (🎯T97.9).

The claims are listed in docs/security-claims.yaml, one entry each. A claim
is made in README.md, SECURITY.md, CLAUDE.md or docs/protocol-v2.md
(sections 17 and 18); the sentence carries an HTML comment tag
`<!-- claim: id -->` and the entry's `where` quotes it. This script fails
when:

  * a tag has no entry, or an entry's tag (or quoted phrase) is gone;
  * a check named by an entry is not in the source (the Go test, ProVerif
    lemma, TLA+ invariant, C test, script, fuzz harness, ... is missing);
  * a named check did not run in this gate run, or was skipped: decided
    from the gate's own logs (default `.build/bullseye`), never from a list
    kept here;
  * a check has no recorded red run (a mutant the gate saw falsify it, or a
    commit that records the defect planted) and is not marked
    `kind: none` with a reason;
  * docs/threat-model.md, generated from the claims file, is stale;
  * the number of entries with `check: none`, or of checks with no
    recorded red run, differs from docs/security-claims-baseline.txt.

Entries with `check: none` do not fail the gate; they are printed every run.

    python3 -I scripts/check-security-claims.py            # the gate
    python3 -I scripts/check-security-claims.py --write    # regenerate threat-model.md
    python3 -I scripts/check-security-claims.py --update-baseline
    python3 -I scripts/check-security-claims.py --list-red # name every check never seen red
    python3 -I scripts/check-security-claims.py --steps proverif,tlc --no-git
    python3 -I scripts/check-security-claims.py --steps none

`--steps` names the gate steps whose logs this run holds, for a CI job that
produces only some of them: a check whose evidence is another step is counted
as "not evaluated in this run" (a Go test that no held log shows may be run by
a step that is not held, so it is not blamed either); `none` checks only the
source: the tags, the existence of every named check, the recorded red runs,
the threat model and the ratchet. `--no-git` skips the lookup of the commits
that record red runs, for a shallow clone; the sdlc job, which has the whole
history, does not use it.

Check kinds (the `check:` string of a check):

    go:<dir>:<Test>[/<sub>]          a Go test, in <dir> (`.` for the root package); a name ending
                                     in /* is every subtest under it (at least one, none skipped)
    ctest:<file>:<name>              a C test in c/test/<file>, by the name it prints
    proverif:<model>:<lemma>[=false] a ProVerif lemma, with the verdict the model expects
    tlc:<Model>:<Invariant>          a TLA+ invariant or property
    swift:<Class>.<method>           an XCTest case
    kotlin:<Class>.<method>          a JUnit test
    web:<file>:<name>                a node:test case in web/src/<file>
    journey:<regex>                  a line of the journey's log
    script:<path>:<step>:<regex>     a script, shown to have run by a line in <step>'s log
    fuzz:<harness>                   a libFuzzer harness listed in c/fuzz/harnesses.txt

Red runs (`red:` of a check): kind proverif-mutant (id, lemma), tlc-mutant
(model, invariant), mutation (name, commit, quote; scenario optional: a
`make tamper-mutations` defect), commit (commit, quote: a commit message that
records the red run), log (step, pattern: a planted failure the step's own
script shows on every run) and none (reason).

The claims file is YAML, read by the subset reader below (block mappings and
sequences, plain, "double" and 'single' quoted scalars, and `>` / `|` block
scalars), because nothing in scripts/ may depend on PyYAML.
"""

import argparse
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

CLAIMS_FILE = "docs/security-claims.yaml"
THREAT_MODEL_FILE = "docs/threat-model.md"
BASELINE_FILE = "docs/security-claims-baseline.txt"
DOC_FILES = ("README.md", "SECURITY.md", "CLAUDE.md", "docs/protocol-v2.md")

# The attackers a claim can be against, in the order the threat model lists
# them, with what each one is.
ATTACKERS = {
    "network": "An attacker on the network path between the endpoints and the relay, or between the endpoints.",
    "relay": "The relay itself, or an attacker who controls it: it sees every connection and byte, and can drop, delay, reorder, replay, inject and truncate.",
    "stranger": "A stranger who knows an instance ID but holds no pairing record and no token.",
    "token-holder": "A holder of a copied pairing token (a QR code seen or copied before it is used or expires).",
    "device-key": "A holder of a stolen device key: an endpoint's static private key, its pairing records, or both.",
    "hostile-input": "Anyone who can put bytes in front of a parser: a peer, the relay, the network, or a file.",
    "other-relay": "Another relay that an endpoint also uses, or that a client connects through.",
    "build": "Whoever supplies the software to the user: the build, its dependencies, and the release path.",
    "assurance": "Nobody: a claim about the verification itself (how the checks are run, and that they can fail), which every other claim relies on.",
}

STEP_STATUS_OK = "ok"

# The gate's steps that run Go tests, and the logs a Go check can be found in.
GO_STEPS = ("gotest", "interop", "flood", "tamper", "tamper-clients")

ID_RE = re.compile(r"^[a-z0-9][a-z0-9-]*$")
TAG_RE = re.compile(r"<!--\s*claim:\s*([a-z0-9-]+(?:\s*,\s*[a-z0-9-]+)*)\s*-->")
LIST_ITEM_RE = re.compile(r"^\s*(?:[-*+]|\d+\.)\s")


class Failure(Exception):
    pass


# ---------------------------------------------------------------------------
# The YAML subset
# ---------------------------------------------------------------------------

KEY_RE = re.compile(r"^([A-Za-z0-9_.-]+):(?: +(.*))?$")


class YamlError(Exception):
    pass


class Yaml:
    """Block mappings and sequences, scalars and block scalars. Nothing else:
    anything outside the subset is an error, never a silent misreading."""

    def __init__(self, text):
        self.lines = text.split("\n")
        self.i = 0

    @staticmethod
    def indent_of(line):
        stripped = line.lstrip(" ")
        if stripped.startswith("\t"):
            raise YamlError("tab in indentation")
        return len(line) - len(stripped)

    def skip_blank(self):
        while self.i < len(self.lines):
            s = self.lines[self.i].strip()
            if s and not s.startswith("#"):
                return
            self.i += 1

    def fail(self, msg):
        raise YamlError("line %d: %s" % (self.i + 1, msg))

    def parse(self):
        self.skip_blank()
        if self.i >= len(self.lines):
            return None
        value = self.block(self.indent_of(self.lines[self.i]))
        self.skip_blank()
        if self.i < len(self.lines):
            self.fail("unexpected content after the document")
        return value

    def block(self, indent):
        line = self.lines[self.i]
        body = line.strip()
        if body == "-" or body.startswith("- "):
            return self.sequence(indent)
        return self.mapping(indent)

    def mapping(self, indent):
        out = {}
        while True:
            self.skip_blank()
            if self.i >= len(self.lines):
                return out
            line = self.lines[self.i]
            ind = self.indent_of(line)
            if ind < indent:
                return out
            if ind > indent:
                self.fail("unexpected indentation")
            body = line.strip()
            if body == "-" or body.startswith("- "):
                self.fail("a sequence item where a key was expected")
            m = KEY_RE.match(body)
            if not m:
                self.fail("not a `key: value` line: %r" % body)
            key, rest = m.group(1), m.group(2) or ""
            if key in out:
                self.fail("duplicate key %r" % key)
            self.i += 1
            out[key] = self.value(rest, indent)

    def sequence(self, indent):
        out = []
        while True:
            self.skip_blank()
            if self.i >= len(self.lines):
                return out
            line = self.lines[self.i]
            ind = self.indent_of(line)
            if ind < indent:
                return out
            if ind > indent:
                self.fail("unexpected indentation")
            body = line.strip()
            if not (body == "-" or body.startswith("- ")):
                return out
            rest = body[1:].lstrip(" ")
            if rest == "":
                self.i += 1
                out.append(self.nested(indent))
            elif KEY_RE.match(rest) and not rest.startswith(('"', "'")):
                # `- key: v` starts a mapping whose keys sit two columns in.
                offset = len(line) - len(rest)
                self.lines[self.i] = " " * offset + rest
                out.append(self.mapping(offset))
            else:
                self.i += 1
                out.append(self.scalar(rest))

    def nested(self, indent):
        self.skip_blank()
        if self.i >= len(self.lines) or self.indent_of(self.lines[self.i]) <= indent:
            return None
        return self.block(self.indent_of(self.lines[self.i]))

    def value(self, rest, indent):
        if rest == "":
            return self.nested(indent)
        if rest[0] in "|>":
            return self.block_scalar(rest, indent)
        return self.scalar(rest)

    def block_scalar(self, header, indent):
        if header not in ("|", "|-", ">", ">-"):
            self.fail("unsupported block scalar header %r" % header)
        raw = []
        content_indent = None
        while self.i < len(self.lines):
            line = self.lines[self.i]
            if line.strip() == "":
                raw.append("")
                self.i += 1
                continue
            ind = self.indent_of(line)
            if ind <= indent:
                break
            if content_indent is None:
                content_indent = ind
            if ind < content_indent:
                self.fail("block scalar indentation")
            raw.append(line[content_indent:])
            self.i += 1
        while raw and raw[-1] == "":
            raw.pop()
        if header[0] == "|":
            return "\n".join(raw)
        paragraphs, cur = [], []
        for line in raw:
            if line == "":
                paragraphs.append(" ".join(cur))
                cur = []
            else:
                cur.append(line)
        paragraphs.append(" ".join(cur))
        return "\n".join(p for p in paragraphs)

    def scalar(self, text):
        text = text.strip()
        if text.startswith('"'):
            out, k = [], 1
            while k < len(text):
                c = text[k]
                if c == "\\":
                    k += 1
                    esc = text[k] if k < len(text) else ""
                    mapped = {"n": "\n", "t": "\t", '"': '"', "\\": "\\", "/": "/"}.get(esc)
                    if mapped is None:
                        self.fail("unsupported escape \\%s" % esc)
                    out.append(mapped)
                elif c == '"':
                    if text[k + 1:].strip():
                        self.fail("text after a quoted scalar")
                    return "".join(out)
                else:
                    out.append(c)
                k += 1
            self.fail("unterminated quoted scalar (multi-line scalars are not supported)")
        if text.startswith("'"):
            out, k = [], 1
            while k < len(text):
                c = text[k]
                if c == "'":
                    if text[k + 1:k + 2] == "'":
                        out.append("'")
                        k += 2
                        continue
                    if text[k + 1:].strip():
                        self.fail("text after a quoted scalar")
                    return "".join(out)
                out.append(c)
                k += 1
            self.fail("unterminated quoted scalar")
        if text == "[]":
            return []
        if text == "{}":
            return {}
        if text in ("true", "false"):
            return text == "true"
        if text == "null" or text == "~":
            return None
        if text[0] in "&*!%@`[]{}|>,":
            self.fail("unsupported scalar %r" % text)
        if " #" in text:
            self.fail("a comment after a value is not supported: %r" % text)
        return text


def parse_yaml(text):
    return Yaml(text).parse()


# ---------------------------------------------------------------------------
# The claims file
# ---------------------------------------------------------------------------


def read(root, rel):
    with open(os.path.join(root, rel), encoding="utf-8") as f:
        return f.read()


def exists(root, rel):
    return os.path.exists(os.path.join(root, rel))


def norm(text):
    return re.sub(r"\s+", " ", text).strip()


def need_str(entry, key, where, errs, allow_empty=False):
    v = entry.get(key)
    if not isinstance(v, str) or (not allow_empty and not v.strip()):
        errs.append("%s: `%s` must be a non-empty string" % (where, key))
        return ""
    return v


def validate_claims(doc):
    """Schema checks; returns (claims, errors)."""
    errs = []
    if not isinstance(doc, dict) or doc.get("version") != "1" and doc.get("version") != 1:
        return [], ["%s: top level must be a mapping with `version: 1`" % CLAIMS_FILE]
    claims = doc.get("claims")
    if not isinstance(claims, list) or not claims:
        return [], ["%s: `claims` must be a non-empty list" % CLAIMS_FILE]
    seen = set()
    for n, c in enumerate(claims):
        if not isinstance(c, dict):
            errs.append("claims[%d]: not a mapping" % n)
            continue
        cid = c.get("id")
        where = "claim %s" % (cid if isinstance(cid, str) else "#%d" % n)
        if not isinstance(cid, str) or not ID_RE.match(cid):
            errs.append("%s: `id` must match %s" % (where, ID_RE.pattern))
            continue
        if cid in seen:
            errs.append("%s: duplicate id" % where)
        seen.add(cid)
        known = {"id", "claim", "concession", "attacker", "attack", "defence",
                 "where", "checks", "check", "reason", "residue"}
        for k in c:
            if k not in known:
                errs.append("%s: unknown field `%s`" % (where, k))
        need_str(c, "claim", where, errs)
        need_str(c, "attack", where, errs)
        need_str(c, "defence", where, errs)
        need_str(c, "residue", where, errs)
        if "concession" in c and not isinstance(c["concession"], bool):
            errs.append("%s: `concession` must be true or false" % where)
        if c.get("attacker") not in ATTACKERS:
            errs.append("%s: `attacker` must be one of %s" % (where, ", ".join(ATTACKERS)))
        wh = c.get("where")
        if not isinstance(wh, list) or not wh:
            errs.append("%s: `where` must list the places the claim is made" % where)
        else:
            for w in wh:
                if not isinstance(w, dict) or w.get("file") not in DOC_FILES or not isinstance(w.get("phrase"), str) or not w["phrase"].strip():
                    errs.append("%s: each `where` needs `file` (one of %s) and a `phrase`" % (where, ", ".join(DOC_FILES)))
        has_checks = "checks" in c
        if c.get("check") == "none":
            if has_checks:
                errs.append("%s: `check: none` and `checks` together" % where)
            need_str(c, "reason", where, errs)
        elif "check" in c:
            errs.append("%s: `check` can only be `none` (use `checks` for checks)" % where)
        elif not has_checks:
            errs.append("%s: needs `checks`, or `check: none` with a `reason`" % where)
        if has_checks:
            if "reason" in c:
                errs.append("%s: `reason` goes with `check: none`" % where)
            if not isinstance(c["checks"], list) or not c["checks"]:
                errs.append("%s: `checks` must be a non-empty list" % where)
                continue
            for ck in c["checks"]:
                if not isinstance(ck, dict) or not isinstance(ck.get("check"), str) or ":" not in ck["check"]:
                    errs.append("%s: each check needs a `check: kind:spec`" % where)
                    continue
                for k in ck:
                    if k not in ("check", "note", "red"):
                        errs.append("%s: check %s: unknown field `%s`" % (where, ck["check"], k))
                red = ck.get("red")
                if not isinstance(red, list) or not red:
                    errs.append("%s: check %s: `red` must list a red run, or `kind: none` with a reason" % (where, ck["check"]))
                    continue
                for r in red:
                    err = validate_red(r)
                    if err:
                        errs.append("%s: check %s: %s" % (where, ck["check"], err))
    return claims, errs


RED_FIELDS = {
    "proverif-mutant": ("id", "lemma"),
    "tlc-mutant": ("model", "invariant"),
    "mutation": ("name", "commit", "quote"),
    "commit": ("commit", "quote"),
    "log": ("step", "pattern"),
    "none": ("reason",),
}


def validate_red(r):
    if not isinstance(r, dict) or r.get("kind") not in RED_FIELDS:
        return "a red run needs `kind` (one of %s)" % ", ".join(RED_FIELDS)
    need = RED_FIELDS[r["kind"]]
    allowed = set(need) | {"kind", "note"} | ({"scenario"} if r["kind"] == "mutation" else set())
    for k in need:
        if not isinstance(r.get(k), str) or not r[k].strip():
            return "red run %s needs `%s`" % (r["kind"], k)
    for k in r:
        if k not in allowed:
            return "red run %s: unknown field `%s`" % (r["kind"], k)
    return None


# ---------------------------------------------------------------------------
# Tags in the documents
# ---------------------------------------------------------------------------


def find_tags(root, errs):
    """{file: [(id, line number, region text)]}. The region is the bullet,
    table row or paragraph the tag ends: where the claim's phrase must be."""
    out = {}
    for rel in DOC_FILES:
        if not exists(root, rel):
            errs.append("%s: document missing" % rel)
            continue
        lines = read(root, rel).split("\n")
        found = []
        sec_lo, sec_hi = 0, len(lines)
        if rel == "docs/protocol-v2.md":
            sec_lo = next((n for n, l in enumerate(lines) if l.startswith("## 17.")), None)
            sec_hi = next((n for n, l in enumerate(lines) if l.startswith("## 19.")), None)
            if sec_lo is None or sec_hi is None:
                errs.append("%s: sections 17 and 19 not found" % rel)
                sec_lo, sec_hi = 0, 0
        for n, line in enumerate(lines):
            for m in TAG_RE.finditer(line):
                ids = [x.strip() for x in m.group(1).split(",")]
                if not sec_lo <= n < sec_hi:
                    errs.append("%s:%d: a claim tag outside sections 17 and 18" % (rel, n + 1))
                    continue
                k = n
                while k > 0 and lines[k].strip() and not LIST_ITEM_RE.match(lines[k]) and not lines[k].lstrip().startswith("|"):
                    k -= 1
                if not lines[k].strip():
                    k += 1
                region = norm(TAG_RE.sub("", " ".join(lines[k:n + 1])))
                for cid in ids:
                    found.append((cid, n + 1, region))
        out[rel] = found
    return out


def check_tags(root, claims, errs):
    tags = find_tags(root, errs)
    ids = {c["id"] for c in claims if isinstance(c, dict) and "id" in c}
    tagged = {}
    for rel, found in tags.items():
        for cid, line, region in found:
            tagged.setdefault((rel, cid), []).append((line, region))
            if cid not in ids:
                errs.append("%s:%d: tag `claim: %s` has no entry in %s" % (rel, line, cid, CLAIMS_FILE))
    for c in claims:
        if not isinstance(c, dict) or not isinstance(c.get("where"), list):
            continue
        for w in c["where"]:
            if not isinstance(w, dict) or w.get("file") not in DOC_FILES:
                continue
            regions = tagged.get((w["file"], c["id"]))
            if not regions:
                errs.append("%s: no `<!-- claim: %s -->` tag in %s (the entry's tag is gone)" % (c["id"], c["id"], w["file"]))
                continue
            phrase = norm(w.get("phrase", ""))
            if not any(phrase in region for _, region in regions):
                errs.append("%s: the phrase %r is not in the sentence tagged in %s" % (c["id"], phrase, w["file"]))
    return tags


# ---------------------------------------------------------------------------
# Evidence: the gate's logs
# ---------------------------------------------------------------------------


class Evidence:
    """The logs of one gate run. `steps` is the set of steps this run is
    expected to hold (None: every step a check needs)."""

    def __init__(self, logdir):
        self.logdir = logdir
        self.cache = {}

    def status(self, step):
        try:
            with open(os.path.join(self.logdir, step + ".status"), encoding="utf-8") as f:
                return f.read().strip()
        except OSError:
            return None

    def log(self, step):
        if step not in self.cache:
            try:
                with open(os.path.join(self.logdir, step + ".log"), encoding="utf-8", errors="replace") as f:
                    self.cache[step] = f.read()
            except OSError:
                self.cache[step] = None
        return self.cache[step]

    def usable(self, step):
        """None if the step's log can be relied on, else why not."""
        status = self.status(step)
        if status is None and self.log(step) is None:
            return "no log or status"
        if status != STEP_STATUS_OK:
            return "step status is %r, not %r" % (status, STEP_STATUS_OK)
        if self.log(step) is None:
            return "no log"
        return None

    def go_results(self, step):
        """{import path: {test name: PASS|FAIL|SKIP}} from `go test -v` text."""
        key = ("go", step)
        if key in self.cache:
            return self.cache[key]
        results, pending = {}, {}
        res_re = re.compile(r"^\s*--- (PASS|FAIL|SKIP): (\S+) \(")
        # go test's own result lines are tab-separated; a test may print a
        # line that starts with "FAIL " or "ok " itself.
        pkg_re = re.compile(r"^(?:ok  |FAIL)\t(\S+)(?:\t| \[)")
        none_re = re.compile(r"^\?   \t(\S+)\t")
        for line in (self.log(step) or "").split("\n"):
            m = res_re.match(line)
            if m:
                pending[m.group(2)] = m.group(1)
                continue
            m = pkg_re.match(line) or none_re.match(line)
            if m:
                results.setdefault(m.group(1), {}).update(pending)
                pending = {}
        self.cache[key] = results
        return results


def module_path(root):
    for line in read(root, "go.mod").split("\n"):
        if line.startswith("module "):
            return line.split()[1]
    raise Failure("go.mod has no module line")


# ---------------------------------------------------------------------------
# Check kinds
# ---------------------------------------------------------------------------


class Check:
    """One `kind:spec` check. static() returns an error or None; steps() the
    gate steps whose logs can show it ran; evaluate(ev) a (state, detail),
    state being "ok", "not-run", "skipped" or "failed"."""

    def __init__(self, root, kind, spec):
        self.root, self.kind, self.spec = root, kind, spec

    def static(self):
        return None

    def steps(self):
        return ()

    def evaluate(self, ev):
        raise NotImplementedError


def regex_check(pattern, text):
    return re.search(pattern, text, re.M) is not None


class GoCheck(Check):
    def parse(self):
        parts = self.spec.split(":", 1)
        if len(parts) != 2 or not parts[1]:
            return None
        return parts[0], parts[1]

    def static(self):
        p = self.parse()
        if not p:
            return "go check needs <dir>:<Test>"
        d, test = p
        top = test.split("/")[0]
        full = os.path.join(self.root, d)
        if not os.path.isdir(full):
            return "directory %s does not exist" % d
        pat = re.compile(r"^func %s\(" % re.escape(top), re.M)
        for f in sorted(os.listdir(full)):
            if f.endswith("_test.go") and pat.search(read(self.root, os.path.join(d, f))):
                return None
        return "no `func %s(` in %s/*_test.go" % (top, d)

    def steps(self):
        return GO_STEPS

    def evaluate(self, ev):
        d, test = self.parse()
        pkg = module_path(self.root) + ("" if d == "." else "/" + d)
        skipped = []
        for step in GO_STEPS:
            if ev.usable(step):
                continue
            res = ev.go_results(step).get(pkg, {})
            if test.endswith("/*"):
                # Every subtest under the prefix, at least one, all passed.
                prefix = test[:-1]
                subs = {n: s for n, s in res.items() if n.startswith(prefix)}
                bad = sorted(n for n, s in subs.items() if s == "FAIL")
                skips = sorted(n for n, s in subs.items() if s == "SKIP")
                if bad:
                    return "failed", "%s failed in %s" % (bad[0], step)
                if skips:
                    skipped.append("%s: skipped %s (and %d more)" % (step, skips[0], len(skips) - 1))
                elif subs:
                    return "ok", "%d subtests passed in %s" % (len(subs), step)
                continue
            st = res.get(test)
            if st == "PASS":
                subskips = [n for n, s in res.items() if n.startswith(test + "/") and s == "SKIP"]
                if not subskips:
                    return "ok", "passed in %s" % step
                skipped.append("%s: subtests skipped: %s" % (step, ", ".join(sorted(subskips)[:3])))
            elif st == "SKIP":
                skipped.append("%s: skipped" % step)
            elif st == "FAIL":
                return "failed", "failed in %s" % step
        if skipped:
            return "skipped", "; ".join(skipped)
        return "not-run", "no `--- PASS: %s` for %s in the gate's Go logs" % (test, pkg)


class CTestCheck(Check):
    def parse(self):
        parts = self.spec.split(":", 1)
        return (parts[0], parts[1]) if len(parts) == 2 and parts[1] else None

    def static(self):
        p = self.parse()
        if not p:
            return "ctest check needs <file>:<name>"
        f, name = p
        rel = "c/test/" + f
        if not exists(self.root, rel):
            return "%s does not exist" % rel
        if '"%s"' % name not in read(self.root, rel):
            return "the test name %r is not in %s" % (name, rel)
        return None

    def steps(self):
        return ("test-c",)

    def evaluate(self, ev):
        _, name = self.parse()
        for line in ev.log("test-c").split("\n"):
            s = line.strip()
            if s.endswith("OK") and s[:-2].rstrip() == name:
                return "ok", "printed OK"
            if s.startswith(name) and "FAIL" in s[len(name):]:
                return "failed", "printed FAIL"
        return "not-run", "no line `%s ... OK` in test-c.log" % name


class ProverifCheck(Check):
    def parse(self):
        parts = self.spec.split(":")
        if len(parts) != 2:
            return None
        lemma, _, verdict = parts[1].partition("=")
        return parts[0], lemma, verdict or "true"

    def table(self):
        text = read(self.root, "scripts/formal-proverif.sh")
        out = {}
        for m in re.finditer(r"^(\w+) ([\w-]+) (true|false) ", text, re.M):
            out[(m.group(2), m.group(1))] = m.group(3)
        return out

    def static(self):
        p = self.parse()
        if not p:
            return "proverif check needs <model>:<lemma>"
        model, lemma, verdict = p
        if not exists(self.root, "formal/proverif/%s.pv" % model):
            return "formal/proverif/%s.pv does not exist" % model
        if not re.search(r"\(\*\s*@%s\s*\*\)" % re.escape(lemma), read(self.root, "formal/proverif/%s.pv" % model)):
            return "no `(* @%s *)` query in formal/proverif/%s.pv" % (lemma, model)
        expected = self.table().get((model, lemma))
        if expected is None:
            return "lemma %s is not in the lemma table of scripts/formal-proverif.sh" % lemma
        if expected != verdict:
            return "the model expects verdict %s for %s, the claim names %s" % (expected, lemma, verdict)
        return None

    def steps(self):
        return ("proverif",)

    def evaluate(self, ev):
        model, lemma, verdict = self.parse()
        line = re.compile(r"^\s*ok\s+%s \(%s\): %s\s*$" % (re.escape(lemma), re.escape(model), verdict), re.M)
        if line.search(ev.log("proverif")):
            return "ok", "ProVerif: %s (%s) is %s" % (lemma, model, verdict)
        return "not-run", "no `ok %s (%s): %s` line in proverif.log" % (lemma, model, verdict)


class TlcCheck(Check):
    def parse(self):
        parts = self.spec.split(":")
        return (parts[0], parts[1]) if len(parts) == 2 and all(parts) else None

    def static(self):
        p = self.parse()
        if not p:
            return "tlc check needs <Model>:<Invariant>"
        model, inv = p
        cfg = "formal/%s.cfg" % model
        if not exists(self.root, cfg) or not exists(self.root, "formal/%s.tla" % model):
            return "formal/%s.tla or .cfg does not exist" % model
        if not re.search(r"^\s*(?:INVARIANTS?|PROPERT(?:Y|IES))?\s*%s\s*$" % re.escape(inv), read(self.root, cfg), re.M):
            return "%s is not listed as an invariant or property in %s" % (inv, cfg)
        if not re.search(r"^%s\s*==" % re.escape(inv), read(self.root, "formal/%s.tla" % model), re.M):
            return "%s is not defined in formal/%s.tla" % (inv, model)
        return None

    def steps(self):
        return ("tlc",)

    def evaluate(self, ev):
        model, _ = self.parse()
        log = ev.log("tlc")
        if re.search(r"^tlcgate: %s: passed, not vacuous$" % re.escape(model), log, re.M):
            return "ok", "TLC passed %s through the vacuity gate" % model
        return "not-run", "no `tlcgate: %s: passed, not vacuous` line in tlc.log" % model


class SwiftCheck(Check):
    def parse(self):
        m = re.match(r"^(\w+)\.(\w+)$", self.spec)
        return m.groups() if m else None

    def static(self):
        p = self.parse()
        if not p:
            return "swift check needs <Class>.<method>"
        cls, method = p
        tdir = os.path.join(self.root, "Tests")
        for dp, _, fs in os.walk(tdir):
            for f in fs:
                if f.endswith(".swift"):
                    src = open(os.path.join(dp, f), encoding="utf-8").read()
                    if re.search(r"class %s\b" % cls, src) and re.search(r"func %s\(" % method, src):
                        return None
        return "no `class %s` with `func %s(` under Tests/" % (cls, method)

    def steps(self):
        return ("swift-test",)

    def evaluate(self, ev):
        cls, method = self.parse()
        log = ev.log("swift-test")
        pat = r"^Test Case '-\[\w+\.%s %s\]' (passed|failed|skipped)" % (cls, method)
        m = re.search(pat, log, re.M)
        if not m:
            return "not-run", "no `Test Case` line for %s.%s in swift-test.log" % (cls, method)
        return {"passed": ("ok", "passed"), "failed": ("failed", "failed"),
                "skipped": ("skipped", "skipped")}[m.group(1)]


class KotlinCheck(Check):
    def parse(self):
        m = re.match(r"^(\w+)\.(\w+)$", self.spec)
        return m.groups() if m else None

    def static(self):
        p = self.parse()
        if not p:
            return "kotlin check needs <Class>.<method>"
        cls, method = p
        for dp, _, fs in os.walk(os.path.join(self.root, "android/pigeon/src/test")):
            for f in fs:
                if f.endswith(".kt"):
                    src = open(os.path.join(dp, f), encoding="utf-8").read()
                    if re.search(r"class %s\b" % cls, src) and re.search(r"fun `?%s`?\(" % re.escape(method), src):
                        return None
        return "no `class %s` with `fun %s(` under android/pigeon/src/test" % (cls, method)

    def steps(self):
        return ("kotlin",)

    def evaluate(self, ev):
        cls, method = self.parse()
        pat = r"^(?:\S+\.)?%s > %s(?:\(\))? (PASSED|FAILED|SKIPPED)" % (cls, re.escape(method))
        m = re.search(pat, ev.log("kotlin"), re.M)
        if not m:
            return "not-run", "no `%s > %s PASSED` line in kotlin.log" % (cls, method)
        return {"PASSED": ("ok", "passed"), "FAILED": ("failed", "failed"),
                "SKIPPED": ("skipped", "skipped")}[m.group(1)]


class WebCheck(Check):
    def parse(self):
        parts = self.spec.split(":", 1)
        return (parts[0], parts[1]) if len(parts) == 2 and parts[1] else None

    def static(self):
        p = self.parse()
        if not p:
            return "web check needs <file>:<name>"
        f, name = p
        rel = "web/src/" + f
        if not exists(self.root, rel):
            return "%s does not exist" % rel
        src = read(self.root, rel)
        if name in src:
            return None
        # A name built by a template literal: `vector ${i + 1} (...) replays`.
        for lit in re.findall(r"`([^`\n]*\$\{[^`\n]*)`", src):
            parts = re.split(r"(\$\{[^}]*\})", lit)
            rx = "".join(".+?" if p.startswith("${") else re.escape(p) for p in parts)
            if re.fullmatch(rx, name):
                return None
        return "the test name %r is not in %s" % (name, rel)

    def steps(self):
        return ("web",)

    def evaluate(self, ev):
        _, name = self.parse()
        for line in ev.log("web").split("\n"):
            s = line.strip()
            m = re.match(r"^(✔|✖|﹣) (.*?)(?: \([\d.]+m?s\))?(?: # SKIP.*)?$", s)
            if m and m.group(2) == name:
                if m.group(1) == "✔":
                    return "ok", "passed"
                if m.group(1) == "✖":
                    return "failed", "failed"
                return "skipped", "skipped"
        return "not-run", "no test line %r in web.log" % name


class JourneyCheck(Check):
    def static(self):
        try:
            re.compile(self.spec)
        except re.error as e:
            return "bad regular expression: %s" % e
        return None

    def steps(self):
        return ("journey",)

    def evaluate(self, ev):
        if regex_check(self.spec, ev.log("journey")):
            return "ok", "journey.log has the line"
        return "not-run", "no line matching %r in journey.log" % self.spec


class ScriptCheck(Check):
    def parse(self):
        parts = self.spec.split(":", 2)
        return parts if len(parts) == 3 and all(parts) else None

    def static(self):
        p = self.parse()
        if not p:
            return "script check needs <path>:<step>:<regex>"
        if not exists(self.root, p[0]):
            return "%s does not exist" % p[0]
        try:
            re.compile(p[2])
        except re.error as e:
            return "bad regular expression: %s" % e
        return None

    def steps(self):
        return (self.parse()[1],)

    def evaluate(self, ev):
        path, step, rx = self.parse()
        if regex_check(rx, ev.log(step)):
            return "ok", "%s.log has the line" % step
        return "not-run", "no line matching %r in %s.log" % (rx, step)


class FuzzCheck(Check):
    def static(self):
        name = self.spec
        if not re.search(r"^%s\s+\w+" % re.escape(name), read(self.root, "c/fuzz/harnesses.txt"), re.M):
            return "%s is not listed in c/fuzz/harnesses.txt" % name
        if not exists(self.root, "c/fuzz/fuzz_%s.c" % name):
            return "c/fuzz/fuzz_%s.c does not exist" % name
        corpus = os.path.join(self.root, "c/fuzz/corpus", name)
        if not os.path.isdir(corpus) or not os.listdir(corpus):
            return "c/fuzz/corpus/%s is empty or missing" % name
        return None

    def steps(self):
        return ("c-security",)

    def evaluate(self, ev):
        kind = re.search(r"^%s\s+(\w+)" % re.escape(self.spec), read(self.root, "c/fuzz/harnesses.txt"), re.M).group(1)
        cipher = "real" if kind == "real" else "identity"
        pat = r"^fuzz-coverage: %s: lines .* at the baseline" % cipher
        if regex_check(pat, ev.log("c-security")):
            return "ok", "the corpus was replayed (fuzz-coverage, %s cipher) at its baseline" % cipher
        return "not-run", "no `fuzz-coverage: %s: ... at the baseline` line in c-security.log" % cipher


CHECK_KINDS = {
    "go": GoCheck, "ctest": CTestCheck, "proverif": ProverifCheck, "tlc": TlcCheck,
    "swift": SwiftCheck, "kotlin": KotlinCheck, "web": WebCheck, "journey": JourneyCheck,
    "script": ScriptCheck, "fuzz": FuzzCheck,
}


def make_check(root, text):
    kind, _, spec = text.partition(":")
    if kind not in CHECK_KINDS:
        return None, "unknown check kind %r (one of %s)" % (kind, ", ".join(CHECK_KINDS))
    return CHECK_KINDS[kind](root, kind, spec), None


# ---------------------------------------------------------------------------
# Red runs
# ---------------------------------------------------------------------------


def git(root, *args):
    try:
        p = subprocess.run(["git", "-C", root] + list(args), capture_output=True, text=True, check=False)
    except OSError as e:
        return None, str(e)
    if p.returncode != 0:
        return None, p.stderr.strip()
    return p.stdout, None


def verify_red(root, check_text, r, ev, in_scope, use_git=True):
    """Returns (errors, evaluated): `evaluated` is False when the red run's
    evidence is a step this run does not hold."""
    kind = r["kind"]
    if kind == "none":
        return [], True
    if kind == "log":
        # A harness that shows its own red run on every run (a planted
        # failure it must reject): the line is in the step's log.
        try:
            re.compile(r["pattern"])
        except re.error as e:
            return ["bad regular expression: %s" % e], True
        if not in_scope(r["step"]) or ev.usable(r["step"]):
            return [], False
        if not regex_check(r["pattern"], ev.log(r["step"])):
            return ["no line matching %r in %s.log" % (r["pattern"], r["step"])], True
        return [], True
    if kind in ("proverif-mutant", "tlc-mutant"):
        step = "proverif" if kind == "proverif-mutant" else "tlc"
        ck_kind, _, spec = check_text.partition(":")
        if kind == "proverif-mutant":
            if ck_kind != "proverif":
                return ["red run proverif-mutant on a %s check" % ck_kind], True
            model, lemma = spec.split(":")[0], spec.split(":")[1].partition("=")[0]
            if r["lemma"] != lemma:
                return ["red run %s targets lemma %s, the check is %s" % (r["id"], r["lemma"], lemma)], True
            text = read(root, "scripts/formal-proverif.sh")
            row = re.search(r"^%s %s ([\w,]+) " % (re.escape(r["id"]), re.escape(model)), text, re.M)
            if not row or lemma not in row.group(1).split(","):
                return ["scripts/formal-proverif.sh has no mutant %s of model %s that targets %s" % (r["id"], model, lemma)], True
            if not in_scope(step):
                return [], False
            if ev.usable(step):
                return [], False
            pat = r"^\s*ok\s+%s \(.*\): %s \(%s\) false\s*$" % (re.escape(r["id"]), re.escape(lemma), re.escape(model))
            if not re.search(pat, ev.log(step), re.M):
                return ["mutant %s did not falsify %s (%s) in proverif.log" % (r["id"], lemma, model)], True
            return [], True
        # tlc-mutant
        if ck_kind != "tlc":
            return ["red run tlc-mutant on a %s check" % ck_kind], True
        model, inv = spec.split(":")
        if (r["model"], r["invariant"]) != (model, inv):
            return ["red run names %s:%s, the check is %s:%s" % (r["model"], r["invariant"], model, inv)], True
        if not re.search(r"^\s*check_mutant %s %s\b" % (re.escape(model), re.escape(inv)), read(root, "scripts/ci-run-tlc.sh"), re.M):
            return ["scripts/ci-run-tlc.sh has no check_mutant %s %s" % (model, inv)], True
        if not in_scope(step) or ev.usable(step):
            return [], False
        if not re.search(r"^tlc: %s mutant violates %s, as it must$" % (re.escape(model), re.escape(inv)), ev.log(step), re.M):
            return ["no `tlc: %s mutant violates %s` line in tlc.log" % (model, inv)], True
        return [], True
    errs = []
    if kind == "mutation":
        src = read(root, "c/test/csdke2e/mutate/main.go")
        m = re.search(r'\{name: "%s",.*?only: "([^"]*)"' % re.escape(r["name"]), src, re.S)
        if not m:
            errs.append("c/test/csdke2e/mutate/main.go has no mutant %r" % r["name"])
        elif r.get("scenario") and r["scenario"] not in m.group(1).split(","):
            errs.append("mutant %s does not select scenario %r (it selects %s)" % (r["name"], r["scenario"], m.group(1)))
    if kind in ("mutation", "commit") and use_git:
        out, err = git(root, "log", "-1", "--format=%B", r["commit"] + "^{commit}")
        if out is None:
            errs.append("commit %s: %s" % (r["commit"], err or "not found"))
        elif norm(r["quote"]) not in norm(out):
            errs.append("commit %s does not contain %r in its message" % (r["commit"], r["quote"]))
    return errs, True


# ---------------------------------------------------------------------------
# The gate
# ---------------------------------------------------------------------------


def gate(root, logdir, steps, out, use_git=True):
    """Runs every check; returns (failures, stats)."""
    failures = []
    doc = None
    try:
        doc = parse_yaml(read(root, CLAIMS_FILE))
    except (YamlError, OSError) as e:
        return ["%s: %s" % (CLAIMS_FILE, e)], {}
    claims, errs = validate_claims(doc)
    failures += errs
    if errs and not claims:
        return failures, {}
    check_tags(root, claims, failures)
    ev = Evidence(logdir)

    def in_scope(step):
        return steps is None or step in steps

    stats = {"claims": len(claims), "concessions": 0, "checks": 0, "check_none": [],
             "red_none": [], "unevaluated": 0, "ran": 0}
    needed_steps = set()
    pending = []  # (claim id, check text, Check) to evaluate once the steps are known
    for c in claims:
        if c.get("concession") is True:
            stats["concessions"] += 1
        if c.get("check") == "none":
            stats["check_none"].append((c["id"], c.get("reason", "")))
            continue
        for ck in c.get("checks") or []:
            if not isinstance(ck, dict) or not isinstance(ck.get("check"), str):
                continue
            stats["checks"] += 1
            check, err = make_check(root, ck["check"])
            where = "%s: %s" % (c["id"], ck["check"])
            if err:
                failures.append("%s: %s" % (where, err))
                continue
            serr = check.static()
            if serr:
                failures.append("%s: does not exist: %s" % (where, serr))
                continue
            pending.append((c["id"], ck, check))
            for s in check.steps():
                if in_scope(s):
                    needed_steps.add(s)
            real_red = 0
            for r in ck.get("red") or []:
                if not isinstance(r, dict) or "kind" not in r:
                    continue
                rerrs, evaluated = verify_red(root, ck["check"], r, ev, in_scope, use_git)
                for e in rerrs:
                    failures.append("%s: red run %s: %s" % (where, r["kind"], e))
                if r["kind"] != "none" and not rerrs:
                    real_red += 1
            if real_red == 0:
                stats["red_none"].append(ck["check"] + " (" + c["id"] + ")")
    # Steps: each one a check relies on must have a usable log, once.
    unusable = {}
    for s in sorted(needed_steps):
        why = ev.usable(s)
        if why:
            unusable[s] = why
            failures.append("step %s: %s (%s/%s.log): the checks that rely on it cannot be decided" % (s, why, os.path.relpath(logdir, root), s))
    for cid, ck, check in pending:
        candidates = check.steps()
        in_cand = [s for s in candidates if in_scope(s)]
        if not in_cand:
            stats["unevaluated"] += 1
            continue
        if all(s in unusable for s in in_cand):
            continue  # the step-level failure above says why
        state, detail = check.evaluate(ev)
        if state in ("not-run", "skipped") and len(in_cand) < len(candidates):
            # A Go test may be run by a step this run does not hold.
            stats["unevaluated"] += 1
            continue
        stats["ran"] += 1
        if state != "ok":
            failures.append("%s: %s: %s" % (cid, ck["check"], {
                "not-run": "did not run in this gate run: " + detail,
                "skipped": "was skipped: " + detail,
                "failed": "failed: " + detail}[state]))
    return failures, stats


def baseline_text(stats):
    return ("# Ratchet for scripts/check-security-claims.py (🎯T97.9): the number of claims\n"
            "# with `check: none`, and of checks with no recorded red run. The gate fails\n"
            "# when either differs; move a number by running\n"
            "# `python3 -I scripts/check-security-claims.py --update-baseline` and\n"
            "# committing it with the change that moved it.\n"
            "check-none: %d\nred-none: %d\n" % (len(stats["check_none"]), len(stats["red_none"])))


def read_baseline(root):
    out = {}
    try:
        text = read(root, BASELINE_FILE)
    except OSError:
        return None
    for line in text.split("\n"):
        m = re.match(r"^(check-none|red-none): (\d+)$", line)
        if m:
            out[m.group(1)] = int(m.group(2))
    return out


# ---------------------------------------------------------------------------
# docs/threat-model.md
# ---------------------------------------------------------------------------


def describe_red(r):
    k = r["kind"]
    if k == "proverif-mutant":
        return "ProVerif mutant %s" % r["id"]
    if k == "tlc-mutant":
        return "TLC mutant of %s violating %s" % (r["model"], r["invariant"])
    if k == "mutation":
        return "tamper mutation `%s` (%s)" % (r["name"], r["commit"])
    if k == "commit":
        return "commit %s" % r["commit"]
    if k == "log":
        return "the %s step's own planted failure (`%s`)" % (r["step"], r["pattern"])
    return "none: %s" % r["reason"]


def threat_model(claims):
    out = ["# Threat model", "",
           "Generated from [`docs/security-claims.yaml`](security-claims.yaml) by",
           "`python3 -I scripts/check-security-claims.py --write`; do not edit it by hand.",
           "`make bullseye` fails when this file differs from what the claims file produces,",
           "and when a claim's check is missing, was skipped, did not run, or has never been",
           "shown red. Each entry is a claim the documents make, the attacker it is against,",
           "the attack, the defence, the check that decides it, and what it does not cover.",
           "", "## Attackers", ""]
    for key, desc in ATTACKERS.items():
        n = sum(1 for c in claims if c["attacker"] == key)
        if n:
            out.append("- **%s** (%d): %s" % (key, n, desc))
    for key, desc in ATTACKERS.items():
        group = [c for c in claims if c["attacker"] == key]
        if not group:
            continue
        out += ["", "## Attacker: %s" % key, "", desc]
        for c in group:
            marks = []
            if c.get("concession") is True:
                marks.append("accepted concession")
            if c.get("check") == "none":
                marks.append("NO CHECK")
            tag = " (%s)" % ", ".join(marks) if marks else ""
            out += ["", "### `%s`%s" % (c["id"], tag), "", c["claim"], "",
                    "- **Attack:** %s" % c["attack"],
                    "- **Defence:** %s" % c["defence"]]
            if c.get("check") == "none":
                out.append("- **Check:** none. %s" % c["reason"])
            else:
                out.append("- **Check:**")
                for ck in c["checks"]:
                    reds = "; ".join(describe_red(r) for r in ck["red"])
                    out.append("  - `%s` (red: %s)" % (ck["check"], reds))
            out.append("- **Residue:** %s" % c["residue"])
            out.append("- **Made in:** " + ", ".join("`%s`" % w["file"] for w in c["where"]))
    return "\n".join(out) + "\n"


# ---------------------------------------------------------------------------


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--root", default=ROOT, help="repository root (default: this checkout)")
    ap.add_argument("--logs", default=None, help="the gate's logs (default: <root>/.build/bullseye)")
    ap.add_argument("--steps", default="all",
                    help="comma-separated gate steps whose logs this run holds; `all` (default) or `none`")
    ap.add_argument("--no-git", action="store_true",
                    help="do not look up the commits that record red runs (a shallow CI clone cannot); "
                         "the job that checks out the whole history still does")
    ap.add_argument("--list-red", action="store_true", help="name every check with no recorded red run")
    ap.add_argument("--write", action="store_true", help="regenerate docs/threat-model.md")
    ap.add_argument("--update-baseline", action="store_true", help="rewrite the ratchet file")
    args = ap.parse_args(argv)
    root = os.path.abspath(args.root)
    logdir = os.path.abspath(args.logs or os.path.join(root, ".build", "bullseye"))
    steps = None if args.steps == "all" else set() if args.steps == "none" else set(args.steps.split(","))

    failures, stats = gate(root, logdir, steps, sys.stdout, use_git=not args.no_git)
    claims_ok = bool(stats)
    if claims_ok and (args.write or args.update_baseline):
        doc = parse_yaml(read(root, CLAIMS_FILE))
        claims, errs = validate_claims(doc)
        if errs:
            failures = errs
        else:
            if args.write:
                with open(os.path.join(root, THREAT_MODEL_FILE), "w", encoding="utf-8") as f:
                    f.write(threat_model(claims))
                print("wrote %s" % THREAT_MODEL_FILE)
            if args.update_baseline:
                with open(os.path.join(root, BASELINE_FILE), "w", encoding="utf-8") as f:
                    f.write(baseline_text(stats))
                print("wrote %s" % BASELINE_FILE)
            # What was just rewritten is not drift; the rest of the report stands.
            failures = [f for f in failures if not f.startswith(THREAT_MODEL_FILE) and not f.startswith(BASELINE_FILE)]
    elif claims_ok:
        doc = parse_yaml(read(root, CLAIMS_FILE))
        claims, errs = validate_claims(doc)
        if not errs:
            try:
                have = read(root, THREAT_MODEL_FILE)
            except OSError:
                have = None
            if have != threat_model(claims):
                failures.append("%s is stale: run `python3 -I scripts/check-security-claims.py --write` and commit it" % THREAT_MODEL_FILE)
            base = read_baseline(root)
            if base is None or set(base) != {"check-none", "red-none"}:
                failures.append("%s is missing or malformed" % BASELINE_FILE)
            else:
                for key, have_n in (("check-none", len(stats["check_none"])), ("red-none", len(stats["red_none"]))):
                    if have_n != base[key]:
                        failures.append("ratchet %s: %d now, %d in %s: %s" % (
                            key, have_n, base[key], BASELINE_FILE,
                            ("a claim lost its check" if key == "check-none" else "a check lost its red run")
                            + "; fix it or commit the new baseline deliberately" if have_n > base[key]
                            else "an improvement; lock it in with --update-baseline"))

    if claims_ok:
        print("security claims: %d claims (%d concessions), %d checks; %d checks decided from the gate's logs, %d not evaluated in this run"
              % (stats["claims"], stats["concessions"], stats["checks"], stats["ran"], stats["unevaluated"]))
        print("  claims with `check: none`: %d" % len(stats["check_none"]))
        for cid, reason in stats["check_none"]:
            print("    NO CHECK  %s: %s" % (cid, norm(reason)))
        by_claim = {}
        for t in stats["red_none"]:
            by_claim.setdefault(t.rsplit(" (", 1)[1].rstrip(")"), []).append(t)
        print("  checks with no recorded red run: %d, in %d claims (--list-red names them)"
              % (len(stats["red_none"]), len(by_claim)))
        if args.list_red:
            for t in stats["red_none"]:
                print("    NEVER SEEN RED  %s" % t)
    if failures:
        print("security-claims: %d failure(s)" % len(failures), file=sys.stderr)
        for f in failures:
            print("  ✗ " + f, file=sys.stderr)
        return 1
    print("✓ security claims")
    return 0


if __name__ == "__main__":
    sys.exit(main())
