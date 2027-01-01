#!/usr/bin/env python3
"""Find ADRP+ADD xrefs to strings inside an arm64 libroblox.so (anchor finder).

Usage:
  python3 tools/android_offsets/scan_strings.py <libroblox.so> "needle" ["needle" ...]

Prints `<code vaddr> -> <string vaddr> <needle>` for every ADRP+ADD pair that
resolves to a matching string address. Use it to locate Luau functions by the
error strings they reference (e.g. "%s: bytecode version mismatch" pins down
luau_load, "attempt to index %s with '%s'" pins down luaG_indexerror).
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from elfutil import Elf, scan_adrp_add


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    path = sys.argv[1]
    e = Elf(path)
    targets = {}
    for needle in sys.argv[2:]:
        raw = needle.encode()
        hits = e.find_string(raw)
        print("%r -> %s" % (needle, [hex(h) for h in hits]))
        for h in hits:
            targets[h] = needle
    text = e.section(".text")
    blob = e.data[text["offset"]:text["offset"] + text["size"]]
    hits = scan_adrp_add(blob, text["addr"], targets)
    rows = []
    for label, lst in hits.items():
        for _, addr, target in lst:
            rows.append((addr, label, target))
    rows.sort()
    for addr, label, target in rows:
        print("%#x -> %#x %s" % (addr, target, label))
    return 0


if __name__ == "__main__":
    sys.exit(main())
