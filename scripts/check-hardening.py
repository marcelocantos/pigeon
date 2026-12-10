#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Inspect built files for the hardening the build is supposed to give them.

Reads ELF and Mach-O files (and the members of `ar` archives) with no
tool beyond Python, so it runs on every build host and in CI, and fails
when a property the platform has is missing:

  stack protection   the file imports the stack-check failure handler
                     (__stack_chk_fail / __stack_chk_guard)
  fortified calls    the file imports a fortified libc routine
                     (__memcpy_chk, __sprintf_chk, ...). Skipped, and
                     said so, where the C library has none (musl).
  full RELRO         ELF: a PT_GNU_RELRO segment and immediate binding
                     (DT_BIND_NOW, DF_BIND_NOW or DF_1_NOW)
  PIE                an executable is position independent (ELF ET_DYN
                     with an interpreter, Mach-O MH_PIE); shared objects
                     must also carry no text relocations
  non-exec stack     ELF: PT_GNU_STACK present and not executable;
                     Mach-O: MH_ALLOW_STACK_EXECUTION clear

  scripts/check-hardening.py FILE [FILE ...]
  scripts/check-hardening.py --label NAME FILE ...   (label for the report)

An archive (.a) holds relocatable objects, which have no load-time
properties; its members are checked for the compile-time ones (stack
protection and fortified calls) only, and only the members that call
something worth protecting.

Exit status 1 when any property is missing. One line per file and
property on stdout, so a failing run names exactly what is absent.
"""
import os
import struct
import sys

# --- ELF ---

ELF_MAGIC = b"\x7fELF"
PT_LOAD, PT_DYNAMIC, PT_INTERP, PT_GNU_STACK, PT_GNU_RELRO = 1, 2, 3, 0x6474E551, 0x6474E552
PF_X = 1
ET_REL, ET_EXEC, ET_DYN = 1, 2, 3
DT_NEEDED, DT_STRTAB, DT_SYMTAB, DT_STRSZ, DT_TEXTREL, DT_BIND_NOW = 1, 5, 6, 10, 22, 24
DT_FLAGS, DT_FLAGS_1, DT_HASH, DT_GNU_HASH = 30, 0x6FFFFFFB, 4, 0x6FFFFEF5
DF_BIND_NOW, DF_TEXTREL = 0x8, 0x4
DF_1_NOW, DF_1_PIE = 0x1, 0x08000000
SHT_SYMTAB, SHT_DYNSYM = 2, 11
SHN_UNDEF = 0


def cstr(buf, off):
    end = buf.index(b"\0", off)
    return buf[off:end].decode("latin-1")


def parse_elf(data):
    """Returns {type, interp, phdrs, dynamic tags, needed, undefined symbols}."""
    if data[4] != 2:
        raise ValueError("32-bit ELF is not handled")
    endian = "<" if data[5] == 1 else ">"
    (e_type, _m, _v, _entry, e_phoff, e_shoff, _flags, _ehsize, e_phentsize, e_phnum,
     e_shentsize, e_shnum, e_shstrndx) = struct.unpack_from(endian + "HHIQQQIHHHHHH", data, 16)
    phdrs = []
    for i in range(e_phnum):
        p_type, p_flags, p_offset, p_vaddr, _pa, p_filesz, p_memsz, _al = struct.unpack_from(
            endian + "IIQQQQQQ", data, e_phoff + i * e_phentsize)
        phdrs.append({"type": p_type, "flags": p_flags, "offset": p_offset, "vaddr": p_vaddr,
                      "filesz": p_filesz})
    sections = []
    for i in range(e_shnum):
        (sh_name, sh_type, _f, _a, sh_offset, sh_size, sh_link, _i, _al, sh_entsize) = struct.unpack_from(
            endian + "IIQQQQIIQQ", data, e_shoff + i * e_shentsize)
        sections.append({"type": sh_type, "offset": sh_offset, "size": sh_size, "link": sh_link,
                         "entsize": sh_entsize})
    interp = None
    tags = {}
    needed = []
    for p in phdrs:
        if p["type"] == PT_INTERP:
            interp = cstr(data, p["offset"])
    dyn_tags = []
    for p in phdrs:
        if p["type"] == PT_DYNAMIC:
            for off in range(p["offset"], p["offset"] + p["filesz"], 16):
                tag, val = struct.unpack_from(endian + "qQ", data, off)
                if tag == 0:
                    break
                dyn_tags.append((tag, val))
    for tag, val in dyn_tags:
        tags[tag] = val
    # DT_NEEDED names need the dynamic string table, found by section.
    undefined = set()
    defined = set()
    for s in sections:
        if s["type"] in (SHT_DYNSYM, SHT_SYMTAB) and s["entsize"] == 24:
            strtab = sections[s["link"]]
            for off in range(s["offset"], s["offset"] + s["size"], 24):
                st_name, _info, _other, st_shndx, _v, _sz = struct.unpack_from(endian + "IBBHQQ", data, off)
                if st_shndx == SHN_UNDEF and st_name:
                    undefined.add(cstr(data, strtab["offset"] + st_name))
                elif st_name:
                    defined.add(cstr(data, strtab["offset"] + st_name))
            if s["type"] == SHT_DYNSYM:
                for tag, val in dyn_tags:
                    if tag == DT_NEEDED:
                        needed.append(cstr(data, strtab["offset"] + val))
    return {"type": e_type, "interp": interp, "phdrs": phdrs, "tags": tags, "needed": needed,
            "undefined": undefined, "defined": defined}


def check_elf(name, data):
    e = parse_elf(data)
    out = []
    musl = bool(e["interp"] and "musl" in e["interp"]) or any("musl" in n for n in e["needed"])
    undefined = set(e["undefined"])
    if e["type"] != ET_REL and not e["needed"] and not e["interp"]:
        # A statically linked file carries its libc: the linker pulls the
        # stack-check handler and the fortified routines in only when
        # something calls them, so a definition is as good as an import.
        undefined |= e["defined"]
    static = e["type"] != ET_REL and not e["needed"] and not e["interp"]

    def add(prop, ok, why):
        out.append((prop, ok, why))

    stack = {"__stack_chk_fail", "__stack_chk_guard"} & undefined
    add("stack protector", bool(stack),
        "imports " + ",".join(sorted(stack)) if stack else
        "no __stack_chk_fail / __stack_chk_guard import: built without -fstack-protector-strong")
    chk = sorted(s for s in undefined if s.startswith("__") and s.endswith("_chk")
                 and not s.startswith("__stack_chk"))
    if musl:
        add("fortified libc calls", None, "skipped: musl has no fortified routines")
    elif static and not chk:
        add("fortified libc calls", None,
            "skipped: a statically linked file does not say which libc it carries "
            "(musl has no fortified routines)")
    else:
        add("fortified libc calls", bool(chk),
            f"imports {len(chk)} (e.g. {chk[0]})" if chk else
            "no __*_chk import: built without -D_FORTIFY_SOURCE or without optimisation")

    if e["type"] == ET_REL:
        return out
    gnu_stack = [p for p in e["phdrs"] if p["type"] == PT_GNU_STACK]
    add("non-executable stack", bool(gnu_stack) and not (gnu_stack[0]["flags"] & PF_X),
        "PT_GNU_STACK is RW" if gnu_stack and not (gnu_stack[0]["flags"] & PF_X) else
        "PT_GNU_STACK missing or executable (link with -z noexecstack)")
    tags = e["tags"]
    relro = any(p["type"] == PT_GNU_RELRO for p in e["phdrs"])
    now = bool(tags.get(DT_BIND_NOW) is not None or tags.get(DT_FLAGS, 0) & DF_BIND_NOW or
               tags.get(DT_FLAGS_1, 0) & DF_1_NOW)
    add("full RELRO", relro and now,
        "PT_GNU_RELRO and BIND_NOW" if relro and now else
        "missing " + ("PT_GNU_RELRO (-z relro) " if not relro else "") +
        ("immediate binding (-z now)" if not now else ""))
    textrel = DT_TEXTREL in tags or bool(tags.get(DT_FLAGS, 0) & DF_TEXTREL)
    if e["type"] == ET_EXEC:
        add("PIE", False, "ET_EXEC: a fixed-address executable (link with -pie)")
    elif e["interp"]:
        add("PIE", True, "ET_DYN executable")
    elif tags.get(DT_FLAGS_1, 0) & DF_1_PIE:
        add("PIE", True, "static-pie")
    else:
        add("PIE", True, "shared object")
    add("no text relocations", not textrel, "none" if not textrel else "DT_TEXTREL present")
    return out


# --- Mach-O ---

MH_MAGIC_64 = 0xFEEDFACF
FAT_MAGIC = 0xCAFEBABE
MH_EXECUTE, MH_DYLIB, MH_OBJECT = 2, 6, 1
MH_PIE, MH_ALLOW_STACK_EXECUTION = 0x200000, 0x20000
LC_SYMTAB = 2
N_TYPE, N_UNDF, N_EXT = 0x0E, 0x0, 0x01


def parse_macho(data, base=0):
    magic, _cpu, _sub, filetype, ncmds, _sz, flags, _r = struct.unpack_from("<IIIIIIII", data, base)
    if magic != MH_MAGIC_64:
        raise ValueError("not a 64-bit little-endian Mach-O")
    off = base + 32
    undefined = set()
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", data, off)
        if cmd == LC_SYMTAB:
            symoff, nsyms, stroff, _strsz = struct.unpack_from("<IIII", data, off + 8)
            for i in range(nsyms):
                n_strx, n_type, _sect, _desc, _value = struct.unpack_from("<IBBHQ", data, base + symoff + i * 16)
                if (n_type & N_TYPE) == N_UNDF and (n_type & N_EXT) and n_strx:
                    undefined.add(cstr(data, base + stroff + n_strx))
        off += cmdsize
    return {"type": filetype, "flags": flags, "undefined": undefined}


def check_macho(name, data, base=0):
    m = parse_macho(data, base)
    out = []
    undefined = m["undefined"]
    stack = {"___stack_chk_fail", "___stack_chk_guard"} & undefined
    out.append(("stack protector", bool(stack),
                "imports " + ",".join(sorted(stack)) if stack else
                "no ___stack_chk_fail import: built without -fstack-protector-strong"))
    chk = sorted(s for s in undefined if s.startswith("___") and s.endswith("_chk")
                 and not s.startswith("___stack_chk"))
    out.append(("fortified libc calls", bool(chk),
                f"imports {len(chk)} (e.g. {chk[0]})" if chk else
                "no ___*_chk import: built without -D_FORTIFY_SOURCE or without optimisation"))
    if m["type"] == MH_OBJECT:
        return out
    out.append(("non-executable stack", not (m["flags"] & MH_ALLOW_STACK_EXECUTION),
                "MH_ALLOW_STACK_EXECUTION clear" if not (m["flags"] & MH_ALLOW_STACK_EXECUTION)
                else "MH_ALLOW_STACK_EXECUTION set"))
    if m["type"] == MH_EXECUTE:
        out.append(("PIE", bool(m["flags"] & MH_PIE),
                    "MH_PIE set" if m["flags"] & MH_PIE else "MH_PIE clear (link with -pie)"))
    return out


# --- ar archives ---

AR_MAGIC = b"!<arch>\n"


def ar_members(data):
    pos = len(AR_MAGIC)
    while pos + 60 <= len(data):
        name = data[pos:pos + 16].decode("latin-1").strip()
        size = int(data[pos + 48:pos + 58].decode("latin-1").strip())
        body = pos + 60
        if name.startswith("#1/"):  # BSD long name: the name is the first bytes of the body
            n = int(name[3:])
            name = data[body:body + n].rstrip(b"\0").decode("latin-1")
            body += n
            size -= n
        yield name, data[body:body + size]
        pos += 60 + int(data[pos + 48:pos + 58].decode("latin-1").strip())
        pos += pos & 1


def check_archive(name, data):
    """Compile-time properties of an archive: aggregated over its objects."""
    undefined = set()
    seen = 0
    for member, body in ar_members(data):
        if member.startswith("__.SYMDEF") or member in ("/", "//", "/SYM64/") or not body:
            continue
        try:
            if body[:4] == ELF_MAGIC:
                undefined |= parse_elf(body)["undefined"]
                seen += 1
            elif struct.unpack_from("<I", body, 0)[0] == MH_MAGIC_64:
                undefined |= parse_macho(body)["undefined"]
                seen += 1
        except (ValueError, struct.error):
            continue
    if seen == 0:
        raise ValueError("no object files in the archive")
    stack = {s for s in undefined if s.lstrip("_") in ("stack_chk_fail", "stack_chk_guard")}
    chk = sorted(s for s in undefined if s.lstrip("_").endswith("_chk") and not s.lstrip("_").startswith("stack_chk"))
    return [
        ("stack protector", bool(stack), f"{seen} objects import " + ",".join(sorted(stack)) if stack else
         f"none of {seen} objects imports a stack-check handler: built without -fstack-protector-strong"),
        ("fortified libc calls", bool(chk), f"{len(chk)} fortified imports (e.g. {chk[0]})" if chk else
         f"none of {seen} objects imports a __*_chk routine: built without -D_FORTIFY_SOURCE"),
    ]


def inspect(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] == ELF_MAGIC:
        return check_elf(path, data)
    if data[:len(AR_MAGIC)] == AR_MAGIC:
        return check_archive(path, data)
    magic = struct.unpack_from("<I", data, 0)[0] if len(data) >= 4 else 0
    if magic == MH_MAGIC_64:
        return check_macho(path, data)
    if struct.unpack_from(">I", data, 0)[0] == FAT_MAGIC:
        # A universal binary: every slice must pass.
        n = struct.unpack_from(">I", data, 4)[0]
        res = []
        for i in range(n):
            _cpu, _sub, off, _size, _al = struct.unpack_from(">IIIII", data, 8 + i * 20)
            for prop, ok, why in check_macho(path, data, off):
                res.append((f"{prop} [slice {i}]", ok, why))
        return res
    raise ValueError("not an ELF, Mach-O or ar file")


def main(argv):
    label = None
    files = []
    i = 0
    while i < len(argv):
        if argv[i] == "--label":
            label = argv[i + 1]
            i += 2
            continue
        files.append(argv[i])
        i += 1
    if not files:
        sys.exit(__doc__)
    bad = 0
    for path in files:
        shown = f"{label} ({os.path.basename(path)})" if label else path
        try:
            results = inspect(path)
        except (OSError, ValueError, struct.error) as err:
            print(f"check-hardening: {shown}: cannot inspect: {err}", file=sys.stderr)
            bad += 1
            continue
        for prop, ok, why in results:
            status = "ok  " if ok else ("skip" if ok is None else "FAIL")
            print(f"{status} {shown}: {prop}: {why}")
            if ok is False:
                bad += 1
    if bad:
        print(f"check-hardening: {bad} missing propert{'y' if bad == 1 else 'ies'}", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main(sys.argv[1:])
