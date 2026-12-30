#!/usr/bin/env python3
"""Read-only Mach-O check for MusicNotes 2.1.0 debs.
Prints per-slice dyld commands and LC_LOAD_DYLIB names, and a PASS/FAIL
for the arm64e slice (chained fixups + exports trie, no DYLD_INFO_ONLY)
and for load-time substrate/roothide links. Usage: macho-check.py <file...>"""
import struct
import sys

LC_LOAD_DYLIB = 0x0C
LC_ID_DYLIB = 0x0D
LC_RPATH = 0x8000001C
LC_DYLD_INFO_ONLY = 0x22
LC_DYLD_EXPORTS_TRIE = 0x33
LC_DYLD_CHAINED_FIXUPS = 0x34
LC_CODE_SIGNATURE = 0x1D

NAMES = {
    LC_LOAD_DYLIB: "LOAD_DYLIB",
    LC_ID_DYLIB: "ID_DYLIB",
    LC_RPATH: "RPATH",
    LC_DYLD_INFO_ONLY: "DYLD_INFO_ONLY",
    LC_DYLD_EXPORTS_TRIE: "EXPORTS_TRIE",
    LC_DYLD_CHAINED_FIXUPS: "CHAINED_FIXUPS",
    LC_CODE_SIGNATURE: "CODE_SIGNATURE",
}


def cstr(buf, off):
    end = buf.find(b"\x00", off)
    return buf[off:end].decode("utf-8", "replace") if end >= 0 else "?"


def check_slice(buf, off, label):
    magic, cputype, cpusub, ftype, ncmds, sizeofcmds, flags, res = struct.unpack_from(
        "<IIIIIIII", buf, off
    )
    sub = cpusub & 0x00FFFFFF  # mask capability bits (LIB64 etc.)
    is_arm64e = cputype == 0x0100000C and sub == 2
    is_arm64 = cputype == 0x0100000C and sub == 0
    tag = "arm64e" if is_arm64e else ("arm64" if is_arm64 else f"cpu={cputype:#x}/{sub}")
    cmds = []
    load_libs = []
    id_name = None
    p = off + 32
    for _ in range(ncmds):
        cmd, size = struct.unpack_from("<II", buf, p)
        base = cmd & 0x7FFFFFFF
        if base in NAMES:
            cmds.append(NAMES[base])
        if base == LC_LOAD_DYLIB:
            name_off = struct.unpack_from("<I", buf, p + 8)[0]
            load_libs.append(cstr(buf, p + name_off))
        if base == LC_ID_DYLIB:
            name_off = struct.unpack_from("<I", buf, p + 8)[0]
            id_name = cstr(buf, p + name_off)
        p += size
    bad_links = [l for l in load_libs if any(k in l.lower() for k in ("substrate", "roothide", "cydiasubstrate"))]
    print(f"  [{label}] {tag}: cmds={cmds}")
    if id_name:
        print(f"    id: {id_name}")
    for l in load_libs:
        mark = " <-- BAD LOAD LINK" if l in bad_links else ""
        print(f"    load: {l}{mark}")
    ok = True
    if is_arm64e:
        modern = ("CHAINED_FIXUPS" in cmds and "EXPORTS_TRIE" in cmds
                  and "DYLD_INFO_ONLY" not in cmds)
        print(f"    arm64e modern ABI: {'OK' if modern else 'FAIL'}")
        ok = ok and modern
    if bad_links:
        print("    load-time substrate/roothide link: FAIL")
        ok = False
    else:
        print("    load-time substrate/roothide link: none (OK)")
    return ok


def check_file(path):
    print(f"== {path}")
    with open(path, "rb") as f:
        data = f.read()
    ok = True
    magic = struct.unpack_from(">I", data, 0)[0]
    if magic == 0xCAFEBABE:
        nfat = struct.unpack_from(">I", data, 4)[0]
        print(f"  fat: {nfat} slices")
        for i in range(nfat):
            cputype, cpusub, off, size, align = struct.unpack_from(">IIIII", data, 8 + i * 20)
            ok = check_slice(data, off, f"slice{i}") and ok
    elif magic in (0xFEEDFACF, 0xFEEDFACE):
        ok = check_slice(data, 0, "thin") and ok
    else:
        print(f"  unknown magic {magic:#x}")
        return False
    print(f"  RESULT: {'PASS' if ok else 'FAIL'}")
    return ok


all_ok = True
for path in sys.argv[1:]:
    try:
        all_ok = check_file(path) and all_ok
    except Exception as e:
        print(f"== {path}\n  ERROR: {e}")
        all_ok = False
print(f"OVERALL: {'PASS' if all_ok else 'FAIL'}")
sys.exit(0 if all_ok else 1)
