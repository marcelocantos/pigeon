#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Source gate for the C core's secrets (🎯T97.5).

Three rules, over c/src, c/jni and the cgo, Swift and WebAssembly glue:

 1. No variable-time comparison. Every call to memcmp, bcmp, strcmp,
    strncmp or strcasecmp must sit in a function the exclusions file
    names, with the reason its operands are not secret-dependent;
    everything else compares with sodium_memcmp. A new memcmp therefore
    fails until someone writes down why it is safe.

 2. Every struct that holds key material is wiped where it dies. A
    struct holds key material when a fixed-size byte array field is
    named like a key (key, secret, psk, priv, master, ck, chaining,
    seed, shared, capability, token, k, h, hash) or when it embeds such
    a struct by value. Each must have a free/destroy/wipe/close/abort/
    clear function (one that takes it by pointer, or is named after it)
    that zeroes it, or be embedded in an owner whose code zeroes the
    whole owner, or have an entry in the exclusions file saying who
    wipes it and why that is enough.

 3. Every local buffer or struct that holds key material is wiped on
    every exit path of its function. A local qualifies by the same names
    or by having a key-holding struct type. The gate follows the block
    structure: each `return` after the first statement that names the
    variable must be preceded, in a block that still encloses it, by a
    wipe of the variable; a `goto` is covered by a wipe after its label;
    and the end of the declaring block must be preceded by one. A
    variable handed to the caller through an out-parameter is the
    caller's to wipe: name it in the exclusions file.

A wipe is sodium_memzero, pigeon_secure_zero, or any function called
*_wipe or *_zero.

  scripts/check-secrets.py          check, exit 1 on a violation
  scripts/check-secrets.py --list   also print what it classified

Exclusions (c/src/secrets-exclusions.txt), each with a reason:
  memcmp: file:function[#count]: why its operands are public
  struct: StructName: who wipes it, and why that is enough
  local: file:function:variable: who wipes it, and why that is enough
"""
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXCLUSIONS = "c/src/secrets-exclusions.txt"
SOURCES = (
    "c/src/*.c", "c/src/*.h", "c/include/pigeon/*.h", "c/jni/*.c", "cwire/*.c",
    "Sources/CPigeon/*.c", "web/wasm/pigeon_wasm.c",
)

SECRET_NAME = re.compile(
    r"(^|_)(key|keys|secret|psk|priv|private|master|ck|chaining|seed|shared|ikm|prk|"
    r"capability|token|k|h|hash)($|_|\d)"
)
PUBLIC_NAME = re.compile(r"(public|cert_hash|instance_id|route|name|^id$|_id$|_len$|_max$)")
BYTE_TYPES = ("uint8_t", "unsigned char", "char")
# sodium_memzero and friends, and the repo's own wipe helpers
# (pigeon_pairing_record_wipe, pigeon_record_cipher_wipe, ...).
WIPE_CALL = re.compile(r"\b(sodium_memzero|pigeon_secure_zero|explicit_bzero|memset_s|\w*_wipe|\w*_zero)\s*\(")
# Whole-object zeroing: sodium_memzero(x, sizeof(*x)), (&x, sizeof(x)), (x, sizeof(T)).
WHOLE_WIPE = re.compile(r"\b(sodium_memzero|pigeon_secure_zero)\s*\(\s*([^,]+),\s*sizeof\s*\(([^)]*)\)\s*\)")
WIPE_FUNC_NAME = re.compile(r"(free|destroy|wipe|close|abort|clear)", re.I)
CMP_CALL = re.compile(r"\b(memcmp|bcmp|strcmp|strncmp|strcasecmp)\s*\(")


def strip(text):
    """Comments and string/char literals out, line structure kept."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j < 0 else j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            out.append(c + " " * (j - i - 1) + c)
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def first_branch_only(text):
    """Keeps the first branch of each #if/#ifdef: both branches of
    `#ifdef X ... #else ... #endif` may open the same brace, which would
    unbalance the block tracking. Line structure is kept."""
    out = []
    stack = []  # per open conditional: skipping its else-branches?
    for line in text.split("\n"):
        d = line.lstrip()
        if d.startswith(("#if", "#ifdef", "#ifndef")):
            stack.append(False)
            out.append(line)
        elif d.startswith(("#else", "#elif")) and stack:
            stack[-1] = True
            out.append("")
        elif d.startswith("#endif") and stack:
            stack.pop()
            out.append(line)
        else:
            out.append("" if any(stack) else line)
    return "\n".join(out)


def line_of(text, pos):
    return text.count("\n", 0, pos) + 1


def files():
    seen = []
    for pat in SOURCES:
        for f in sorted(glob.glob(os.path.join(ROOT, pat))):
            rel = os.path.relpath(f, ROOT)
            if rel not in seen:
                seen.append(rel)
    return seen


def matching_brace(text, open_pos):
    depth = 0
    for i in range(open_pos, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return i
    return len(text) - 1


def top_level_blocks(text):
    """(header, body, body_start) for each depth-0 brace block."""
    depth = 0
    head_start = 0
    body_start = 0
    for i, c in enumerate(text):
        if c == "{":
            if depth == 0:
                body_start = i
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                yield text[head_start:body_start].strip(), text[body_start + 1:i], body_start + 1
                head_start = i + 1
        elif c == ";" and depth == 0:
            head_start = i + 1


def func_name(header):
    m = re.search(r"([A-Za-z_]\w*)\s*\([^()]*(?:\([^()]*\)[^()]*)*\)\s*$", header)
    return m.group(1) if m else None


def parse_fields(body):
    """[(type, name, is_array)] for the simple fields of a struct body. The
    type keeps its pointer stars, so a pointer to a key struct is not one."""
    out = []
    depth = 0
    cur = []
    for c in body:
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
        if c == ";" and depth == 0:
            decl = "".join(cur).strip()
            cur = []
            if not decl or "(" in decl:
                continue
            first, _, rest = decl.partition(",")
            m = re.match(r"(.*?)([A-Za-z_]\w*)\s*((?:\[[^\]]*\])*)\s*$", first.strip(), re.S)
            if not m or not m.group(1).strip():
                continue
            ftype = m.group(1).strip()
            out.append((ftype, m.group(2), bool(m.group(3))))
            for part in rest.split(",") if rest else []:
                m2 = re.match(r"\s*(\**)\s*([A-Za-z_]\w*)\s*((?:\[[^\]]*\])*)\s*$", part)
                if m2:
                    base = re.sub(r"\*+$", "", ftype).strip()
                    out.append((base + m2.group(1), m2.group(2), bool(m2.group(3))))
        else:
            cur.append(c)
    return out


class Source:
    def __init__(self, rel):
        self.rel = rel
        self.text = first_branch_only(strip(open(os.path.join(ROOT, rel), encoding="utf-8").read()))
        self.funcs = {}    # name -> (header, body, body_start)
        self.structs = {}  # name -> fields
        for header, body, start in top_level_blocks(self.text):
            name = func_name(header)
            if name and not re.match(r"(typedef|struct|enum|union)\b", header):
                self.funcs[name] = (header, body, start)
        for m in re.finditer(r"\btypedef\s+struct\s*\w*\s*\{", self.text):
            end = matching_brace(self.text, m.end() - 1)
            tail = re.match(r"\s*(\w+)\s*;", self.text[end + 1:])
            if tail:
                self.structs[tail.group(1)] = parse_fields(self.text[m.end():end])
        for m in re.finditer(r"(?<!typedef )\bstruct\s+(\w+)\s*\{", self.text):
            end = matching_brace(self.text, m.end() - 1)
            self.structs.setdefault(m.group(1), parse_fields(self.text[m.end():end]))


def exclusions():
    out = {"memcmp": {}, "struct": {}, "local": {}}
    path = os.path.join(ROOT, EXCLUSIONS)
    if not os.path.exists(path):
        return out
    cur = None
    for n, line in enumerate(open(path, encoding="utf-8"), 1):
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        if line[0] in " \t":
            if cur is None:
                sys.exit(f"{EXCLUSIONS}:{n}: continuation with nothing to continue")
            out[cur[0]][cur[1]] += " " + line.strip()
            continue
        kind, sep, rest = line.partition(":")
        m = re.match(r"\s*(\S+?):\s+(.*)$", rest)
        if kind not in out or not sep or not m:
            sys.exit(f"{EXCLUSIONS}:{n}: expected 'memcmp|struct|local: key: reason'")
        out[kind][m.group(1)] = m.group(2)
        cur = (kind, m.group(1))
    for kind in out:
        for key, reason in out[kind].items():
            if len(reason) < 25:
                sys.exit(f"{EXCLUSIONS}: {kind} {key}: needs a real reason, not '{reason}'")
    return out


def holds_keys(structs):
    """{struct name: why} for structs that hold key material."""
    held = {}
    changed = True
    while changed:
        changed = False
        for name, fields in structs.items():
            if name in held:
                continue
            for ftype, fname, is_array in fields:
                base = re.sub(r"\bconst\b|\bstruct\b|\*", "", ftype).strip()
                if is_array and base in BYTE_TYPES and SECRET_NAME.search(fname) \
                        and not PUBLIC_NAME.search(fname):
                    held[name] = f"field {fname}"
                    changed = True
                    break
                if base in held and "*" not in ftype:
                    held[name] = f"embeds {base}"
                    changed = True
                    break
    return held


def secret_fields(fields, held):
    """Names of the fields that hold key material: secret byte arrays, and
    key-holding structs embedded by value."""
    out = []
    for ftype, fname, is_array in fields:
        base = re.sub(r"\bconst\b|\bstruct\b|\*", "", ftype).strip()
        if is_array and base in BYTE_TYPES and SECRET_NAME.search(fname) and not PUBLIC_NAME.search(fname):
            out.append(fname)
        elif base in held and "*" not in ftype and not is_array:
            out.append(fname)
    return out


def wiped_by(body, name):
    """(whole, fields): does body zero the whole object, or which fields."""
    whole = False
    covered = set()
    for m in WHOLE_WIPE.finditer(body):
        if "*" in m.group(3) or name in m.group(3):
            whole = True
    for m in WIPE_CALL.finditer(body):
        end = body.find(";", m.end())
        covered.update(re.findall(r"(?:->|\.)\s*(\w+)", body[m.end():end]))
    return whole, covered


def owner_wiped(oname, allfuncs):
    """Some function handling the owner zeroes an owner whole."""
    for fname, defs in allfuncs.items():
        for _src, header, body in defs:
            if fname.startswith(oname + "_") or re.search(r"\b" + re.escape(oname) + r"\b", header + body):
                if wiped_by(body, oname)[0]:
                    return True
    return False


def check_comparisons(srcs, excl, problems, used):
    """Each exclusion names the function and how many comparisons it
    covers (file:function counts one; file:function#3 counts three), so a
    new comparison in an already excluded function is still a failure."""
    allowed = {}
    for key in excl["memcmp"]:
        name, _, n = key.partition("#")
        allowed[name] = (int(n) if n else 1, key)
    for s in srcs:
        for fname, (header, body, start) in s.funcs.items():
            calls = list(CMP_CALL.finditer(body))
            if not calls:
                continue
            key = f"{s.rel}:{fname}"
            count, ekey = allowed.get(key, (0, None))
            if ekey:
                used.add(("memcmp", ekey))
            if len(calls) == count:
                continue
            first = calls[min(count, len(calls) - 1)]
            problems.append(
                f"{s.rel}:{line_of(s.text, start + first.start())}: {first.group(1)} in {fname} is "
                f"variable-time ({len(calls)} in the function, {count} excluded); use sodium_memcmp, or "
                f"add 'memcmp: {key}{'#' + str(len(calls)) if len(calls) > 1 else ''}: <why the operands "
                f"are public>' to {EXCLUSIONS}")


def check_structs(srcs, excl, problems, used, verbose):
    structs = {}
    for s in srcs:
        for name, fields in s.structs.items():
            structs.setdefault(name, fields)
    held = holds_keys(structs)
    allfuncs = {}
    for s in srcs:
        for fname, (header, body, _start) in s.funcs.items():
            allfuncs.setdefault(fname, []).append((s, header, body))
    for name in sorted(held):
        if verbose:
            print(f"struct {name} holds key material ({held[name]})")
        if name in excl["struct"]:
            used.add(("struct", name))
            continue
        wipers = []
        for fname, defs in allfuncs.items():
            if not WIPE_FUNC_NAME.search(fname):
                continue
            for _s, header, body in defs:
                if re.search(r"\b" + re.escape(name) + r"\s*\*", header + body) or fname.startswith(name + "_"):
                    wipers.append(body)
        ok = False
        missing_fields = None
        if wipers:
            whole = False
            covered = set()
            for b in wipers:
                w, c = wiped_by(b, name)
                whole = whole or w
                covered |= c
            if whole:
                ok = True
            else:
                missing = [f for f in secret_fields(structs[name], held) if f not in covered]
                if not missing:
                    ok = True
                else:
                    missing_fields = missing
        if not ok and missing_fields is None:
            for oname, fields in structs.items():
                if oname != name and oname in held and any(
                        re.sub(r"\bconst\b|\bstruct\b", "", ft).strip() == name for ft, _, _ in fields):
                    if owner_wiped(oname, allfuncs):
                        ok = True
                        break
        if missing_fields:
            problems.append(
                f"struct {name} holds key material and its wipe function does not zero "
                f"{', '.join(missing_fields)}; zero the whole struct or each of those fields, or add "
                f"'struct: {name}: <who wipes it>' to {EXCLUSIONS}")
            continue
        if not ok:
            problems.append(
                f"struct {name} holds key material ({held[name]}) and no function that takes it "
                f"(free, destroy, wipe, close, abort or clear) zeroes it; add the wipe, or "
                f"'struct: {name}: <who wipes it>' to {EXCLUSIONS}")
    return held


def local_decls(body, held):
    """[(name, type, pos)] for key-holding locals declared in a body."""
    out = []
    pat = (r"(?m)^[ \t]*(?:static\s+)?(?:const\s+)?((?:struct\s+)?[A-Za-z_]\w*)\s+(\**)\s*"
           r"([A-Za-z_]\w*)\s*((?:\[[^\]]*\])*)\s*(?:=[^;]*)?;")
    for m in re.finditer(pat, body):
        ftype, ptr, name, arr = m.group(1), m.group(2), m.group(3), m.group(4)
        if ptr or ftype in ("return", "goto"):
            continue
        if ftype in BYTE_TYPES and arr and SECRET_NAME.search(name) and not PUBLIC_NAME.search(name):
            out.append((name, ftype, m.start()))
        elif ftype in held and not arr:
            out.append((name, ftype, m.start()))
    return out


def wipes_of(body, var, after):
    pos = []
    for m in WIPE_CALL.finditer(body):
        if m.start() <= after:
            continue
        end = body.find(";", m.end())
        if re.search(r"\b" + re.escape(var) + r"\b", body[m.end():end]):
            pos.append(m.start())
    return pos


def analyse_exits(body, var, decl_pos):
    """None when every exit after the declaration is covered by a wipe, else a reason."""
    wipes = wipes_of(body, var, decl_pos)
    blocks = []
    stack = []
    for i, c in enumerate(body):
        if c == "{":
            stack.append(i)
        elif c == "}" and stack:
            blocks.append((stack.pop(), i))

    def enclosing(p):
        return [b for b in blocks if b[0] < p < b[1]]

    decl_enc = enclosing(decl_pos)
    decl_end = max(decl_enc, key=lambda b: b[0])[1] if decl_enc else len(body)

    def covered(p):
        encl_p = enclosing(p)
        for w in wipes:
            if w >= p:
                continue
            deeper = [b for b in enclosing(w) if b[0] > decl_pos]
            if all(b in encl_p for b in deeper):
                return True
        return False

    use = re.compile(r"\b" + re.escape(var) + r"\b")
    m = use.search(body, body.find(";", decl_pos) + 1)  # after the declaration itself
    first_use = m.start() if m else len(body)
    labels = {m.group(1): m.start() for m in re.finditer(r"(?m)^[ \t]*(\w+):[ \t]*$", body)
              if m.group(1) not in ("default",)}

    for m in re.finditer(r"\breturn\b[^;]*;", body):
        p = m.start()
        if p <= decl_pos or p > decl_end or p < first_use:
            continue
        if not re.search(r"[;{}]", body[first_use:p]):
            continue  # `if (fill(&var) != 0) return ...`: the filler wipes after itself
        if not covered(p):
            return f"is not wiped before the `return` {line_of(body, p) - line_of(body, decl_pos)} lines below it"
    for m in re.finditer(r"\bgoto\s+(\w+)\s*;", body):
        p = m.start()
        if p <= decl_pos or p > decl_end or p < first_use:
            continue
        target = labels.get(m.group(1))
        if target is not None and any(w > target for w in wipes):
            continue
        if not covered(p):
            return f"is not wiped before the `goto {m.group(1)}` {line_of(body, p) - line_of(body, decl_pos)} lines below it"
    if not wipes:
        return "is never wiped"
    # Falling off the end of the declaring block: a wipe at the declaring
    # block's own level (not only inside a nested branch), or a return that
    # the loops above already checked.
    top = [w for w in wipes if not [b for b in enclosing(w) if b[0] > decl_pos]]
    if not top and decl_end > wipes[-1] and not re.search(r"\breturn\b|\bgoto\b", body[wipes[-1]:decl_end]):
        return "is wiped only inside a nested block, not on the path that falls off the end of its own"
    return None


def check_locals(srcs, held, excl, problems, used, verbose):
    for s in srcs:
        for fname, (header, body, start) in s.funcs.items():
            for name, ftype, pos in local_decls(body, held):
                key = f"{s.rel}:{fname}:{name}"
                if key in excl["local"]:
                    used.add(("local", key))
                    continue
                if verbose:
                    print(f"local {name} ({ftype}) in {s.rel}:{fname}")
                why = analyse_exits(body, name, pos)
                if why:
                    problems.append(
                        f"{s.rel}:{line_of(s.text, start + pos)}: local {name} ({ftype}) in {fname} "
                        f"holds key material and {why}; wipe it on that path, or add "
                        f"'local: {key}: <who wipes it>' to {EXCLUSIONS}")


def main():
    verbose = "--list" in sys.argv[1:]
    srcs = [Source(f) for f in files()]
    excl = exclusions()
    problems = []
    used = set()
    check_comparisons(srcs, excl, problems, used)
    held = check_structs(srcs, excl, problems, used, verbose)
    check_locals(srcs, set(held), excl, problems, used, verbose)
    for kind in excl:
        for key in excl[kind]:
            if (kind, key) not in used:
                problems.append(f"{EXCLUSIONS}: '{kind}: {key}' matches nothing; remove the stale entry")
    if problems:
        for p in problems:
            print("check-secrets: " + p, file=sys.stderr)
        sys.exit(1)
    print(f"check-secrets: {len(held)} key-holding structs wiped, no variable-time comparison, "
          f"every key-holding local wiped on every exit path")


if __name__ == "__main__":
    main()
