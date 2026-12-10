#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Fail when a C entry point that parses peer bytes has no fuzz harness.

The list of entry points is derived from the source, never kept by hand:

  1. Functions declared in c/include/pigeon/*.h and c/src/*_internal.h
     that take an input byte buffer and its length
     (`const uint8_t *x, size_t n`), or whose name says they decode,
     read, receive, accept or handle a peer message.
  2. Functions registered in the `ngtcp2_callbacks` initialiser of
     c/src/ngtcp2_transport.c (the receive path ngtcp2 drives with
     packet contents). Callbacks named `ngtcp2_crypto_*` are the
     vendored ngtcp2 crypto helpers and are not ours to fuzz.
  3. Functions in c/src/*.c named parse_*, read_*, answer_*, *_decode*,
     store_add_* or host_is_ip, static or not: the parsers, the relay
     greeting and challenge readers and the TLS trust inputs that live
     next to their callers.
  4. Every function in c/src/tls_trust_*.c, the platform trust code.

The local side of the protocol (seal, encode, send, write, encrypt,
constructors, key derivation) takes bytes from the application, not
from a peer; those names are not entry points (LOCAL_SIDE below).

An entry point is covered when a harness (c/fuzz/fuzz_*.c, or
fuzz_common.h which they share) names it in code (comments do not
count). Anything else must appear in c/fuzz/surface-exclusions.txt with a
reason; a reason of the form `via <symbol>[, <symbol>] | why` says the
entry is reached through those symbols, and each must itself be named
by a harness. The check also fails on a stale exclusion (the symbol is
no longer an entry point, or a harness now covers it), so the list
cannot rot. `scripts/fuzz-coverage.sh` then proves by measurement that
every entry point, named or not, executes under the corpus replay.

  scripts/check-fuzz-surface.py            check, exit 1 on a gap
  scripts/check-fuzz-surface.py --list     print every entry point and
                                           what covers it
"""
import fnmatch
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXCLUSIONS = "c/fuzz/surface-exclusions.txt"
NGTCP2_TRANSPORT = "c/src/ngtcp2_transport.c"

# Names that say "reads a peer message" even when the bytes arrive
# through a transport vtable rather than a buffer argument.
NAME_RULE = re.compile(
    r"(_decode|_decode_text|_read_\w+|_recv|_recv_any|_accept\w*|"
    r"_handle_message|_open|_on_\w+)$"
)
# `const uint8_t *buf, size_t len`: a caller-supplied input buffer.
BYTES_IN = re.compile(r"const\s+(?:uint8_t|char|void)\s*\*\s*\w+\s*,\s*size_t\b")
# Peer-facing helpers that are not in a header.
STATIC_PARSER = re.compile(
    r"^(parse_\w+|read_\w+|answer_\w+|\w*_decode\w*|store_add_\w+|host_is_ip)$"
)
# Operations of the local side: the bytes come from the application, and
# the output goes to the peer. They are fuzzed through their round trips
# where that finds bugs, but a missing harness for them is not a gap in
# the attack surface.
LOCAL_SIDE = re.compile(
    r"(_send|_seal|_encode\w*|_write_\w+|_encrypt|_new\w*|_kdf|_frame_message|"
    r"_open_library_stream|_set_route|_relay_auth_proof)$"
)
TLS_TRUST_GLOB = "c/src/tls_trust_*.c"


def read(path):
    with open(os.path.join(ROOT, path), encoding="utf-8") as f:
        return f.read()


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def declarations():
    """name -> (file, params) for every prototype in the headers."""
    out = {}
    files = glob.glob(os.path.join(ROOT, "c/include/pigeon/*.h"))
    files += glob.glob(os.path.join(ROOT, "c/src/*_internal.h"))
    proto = re.compile(r"(?m)^[A-Za-z_][\w \*]*?\b(pigeon_\w+)\s*\(([^;{]*?)\)\s*;")
    for f in sorted(files):
        text = strip_comments(open(f, encoding="utf-8").read())
        for m in proto.finditer(text):
            out[m.group(1)] = (os.path.relpath(f, ROOT), m.group(2))
    return out


def definitions():
    """name -> file for every function defined in c/src/*.c."""
    out = {}
    defn = re.compile(
        r"(?m)^(?:static\s+)?(?:inline\s+)?[A-Za-z_][\w \t\*]*?\b([A-Za-z_]\w*)"
        r"\s*\([^;{}]*\)\s*\{"
    )
    for f in sorted(glob.glob(os.path.join(ROOT, "c/src/*.c"))):
        text = strip_comments(open(f, encoding="utf-8").read())
        for m in defn.finditer(text):
            out.setdefault(m.group(1), os.path.relpath(f, ROOT))
    return out


def tls_trust_definitions():
    out = {}
    defn = re.compile(
        r"(?m)^(?:static\s+)?[A-Za-z_][\w \t\*]*?\b([A-Za-z_]\w*)\s*\([^;{}]*\)\s*\{"
    )
    for f in sorted(glob.glob(os.path.join(ROOT, TLS_TRUST_GLOB))):
        text = strip_comments(open(f, encoding="utf-8").read())
        for m in defn.finditer(text):
            out.setdefault(m.group(1), os.path.relpath(f, ROOT))
    return out


def ngtcp2_callbacks():
    text = strip_comments(read(NGTCP2_TRANSPORT))
    m = re.search(r"ngtcp2_callbacks\s+\w+\s*=\s*\{(.*?)\n\s*\};", text, re.S)
    if not m:
        sys.exit("check-fuzz-surface: no ngtcp2_callbacks initialiser in " + NGTCP2_TRANSPORT)
    names = re.findall(r"\.\w+\s*=\s*(\w+)", m.group(1))
    return [n for n in names if not n.startswith("ngtcp2_crypto_")]


def entry_points():
    """name -> where it was found and why it counts."""
    eps = {}
    for name, (f, params) in declarations().items():
        if LOCAL_SIDE.search(name):
            continue
        if BYTES_IN.search(params):
            eps[name] = (f, "takes an input buffer")
        elif NAME_RULE.search(name):
            eps[name] = (f, "name reads or opens a peer message")
    for name in ngtcp2_callbacks():
        eps[name] = (NGTCP2_TRANSPORT, "registered ngtcp2 callback")
    for name, f in definitions().items():
        if name not in eps and STATIC_PARSER.match(name):
            eps[name] = (f, "parser or reader")
    for name, f in tls_trust_definitions().items():
        eps.setdefault(name, (f, "platform trust code"))
    return eps


def harness_words():
    """name -> harness files that mention it in code."""
    mentions = {}
    files = sorted(glob.glob(os.path.join(ROOT, "c/fuzz/fuzz_*.c")))
    files.append(os.path.join(ROOT, "c/fuzz/fuzz_common.h"))
    for f in files:
        rel = os.path.relpath(f, ROOT)
        text = strip_comments(open(f, encoding="utf-8").read())
        for w in set(re.findall(r"[A-Za-z_]\w*", text)):
            mentions.setdefault(w, []).append(rel)
    return mentions


def exclusions():
    """Ordered (pattern, reason) pairs; a reason may continue on indented lines."""
    out = []
    path = os.path.join(ROOT, EXCLUSIONS)
    if not os.path.exists(path):
        return out
    for n, line in enumerate(open(path, encoding="utf-8"), 1):
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        if line[0] in " \t":
            if not out:
                sys.exit(f"{EXCLUSIONS}:{n}: continuation with nothing to continue")
            out[-1] = (out[-1][0], out[-1][1] + " " + line.strip())
            continue
        pattern, sep, reason = line.partition(":")
        if not sep:
            sys.exit(f"{EXCLUSIONS}:{n}: expected 'symbol: reason'")
        out.append((pattern.strip(), reason.strip()))
    for pattern, reason in out:
        if len(reason) < 20:
            sys.exit(f"{EXCLUSIONS}: '{pattern}' needs a real reason, not '{reason}'")
    return out


def main():
    eps = entry_points()
    mentions = harness_words()
    excl = exclusions()
    used = set()
    problems = []
    rows = []
    for name in sorted(eps):
        where, why = eps[name]
        covered = mentions.get(name, [])
        matching = [p for p, _ in excl if fnmatch.fnmatchcase(name, p)]
        used.update(matching)
        for p, reason in excl:
            if p == name and reason.startswith("via "):
                head = reason[4:].split("|")[0]
                for v in re.split(r"[,\s]+", head.strip()):
                    if v and v not in mentions:
                        problems.append(
                            f"{name}: excluded as reached via {v}, which no harness names"
                        )
        if covered:
            status = "fuzzed by " + ", ".join(os.path.basename(c) for c in covered)
            if matching:
                problems.append(
                    f"{name}: excluded ({matching[0]}) but fuzz harness "
                    f"{os.path.basename(covered[0])} covers it; drop the exclusion"
                )
        elif matching:
            status = "excluded"
        else:
            status = "NO HARNESS"
            problems.append(
                f"{name} ({where}: {why}) has no fuzz harness and no entry in "
                f"{EXCLUSIONS}; add a harness under c/fuzz/ or an excluded entry with a reason"
            )
        rows.append((name, where, status))
    for pattern, _ in excl:
        if pattern not in used:
            problems.append(
                f"{EXCLUSIONS}: '{pattern}' matches no entry point; remove the stale exclusion"
            )
    if "--list" in sys.argv[1:]:
        for name, where, status in rows:
            print(f"{name:48} {where:36} {status}")
    if problems:
        for p in problems:
            print("check-fuzz-surface: " + p, file=sys.stderr)
        sys.exit(1)
    fuzzed = sum(1 for r in rows if r[2].startswith("fuzzed"))
    print(
        f"check-fuzz-surface: {len(rows)} entry points, {fuzzed} fuzzed, "
        f"{len(rows) - fuzzed} excluded with a reason"
    )


if __name__ == "__main__":
    main()
