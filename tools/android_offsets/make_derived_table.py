#!/usr/bin/env python3
"""Turn the iOS->Android matcher output into the checked-in arm64 derived table.

Usage:
  python3 tools/android_offsets/make_derived_table.py <ios_to_android.json> <out.json>

Input is the JSON written by `match_ios_to_android.py` (entry -> {ios_rva,
android_rva, addr, lcs, ratio, len}). Rules:

  * ratio >= 0.80 (LCS of the first 400 instructions against the iOS function)
  * at most one entry per address: the highest ratio wins, the others are
    dropped (a lower-scoring name that lands on the same address is a
    mis-alignment into the middle of the function)
  * addresses within 8 bytes of a kept entry are dropped as well (two distinct
    arm64 functions cannot start inside each other's first two instructions)
  * manual anchors from scan_strings.py are added/overridden on top

The output is a provenance file; `from_web_dump.py --abi arm64` merges it into
the offsets document.
"""
import json
import sys

# String-anchor confirmed (scan_strings.py): the function references the exact
# Luau diagnostic strings that only live in that function.
ANCHORS = {
    "Luau.luau_load": {
        "rva": 0x320FBB0,
        "ratio": None,
        "evidence": "refs \"%s: bytecode version mismatch\" (0x32102e4), "
                    "\"%s: bytecode type version mismatch\" (0x3210394), "
                    "\"%s: bytecode corrupted\" (0x32103f0)",
    },
    "Luau.luaL_tolstring": {
        "rva": 0x241E6A8,
        "ratio": None,
        "evidence": "refs \"'__tostring' must return a string\" (0x241e700)",
    },
}

MIN_RATIO = 0.80
MIN_SEPARATION = 8


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 1
    src, dst = sys.argv[1], sys.argv[2]
    matches = json.load(open(src, "r", encoding="utf-8"))
    ranked = sorted(matches.items(), key=lambda kv: (-kv[1]["ratio"], kv[1]["android_rva"]))
    kept = {}
    for name, info in ranked:
        rva = info["android_rva"]
        if info["ratio"] < MIN_RATIO:
            continue
        if any(abs(rva - other["rva"]) < MIN_SEPARATION for other in kept.values()):
            continue
        kept[name] = {
            "rva": rva,
            "ratio": round(info["ratio"], 3),
            "lcs": f'{info["lcs"]}/{info["len"]}',
            "evidence": f'LCS match against the iOS function (iOS RVA 0x{info["ios_rva"]:x})',
        }
    for name, anchor in ANCHORS.items():
        for other in [n for n, v in kept.items() if abs(v["rva"] - anchor["rva"]) < MIN_SEPARATION]:
            del kept[other]
        kept[name] = dict(anchor)

    below = {}
    for name, info in ranked:
        if info["ratio"] < MIN_RATIO - 0.10 or info["ratio"] >= MIN_RATIO:
            continue
        if name in kept:
            continue
        if any(abs(info["android_rva"] - other["rva"]) < MIN_SEPARATION for other in kept.values()):
            continue
        below[name] = {
            "rva": info["android_rva"],
            "ratio": round(info["ratio"], 3),
            "lcs": f'{info["lcs"]}/{info["len"]}',
        }

    document = {
        "binary": "libroblox.so arm64-v8a 2.751.1608 (113,004,976 bytes, stripped)",
        "method": "tools/android_offsets/match_ios_to_android.py (window hash + banded LCS "
                  "against the verified iOS 2.751.1608 set) and scan_strings.py anchors",
        "status": "static derivation only - not executed on an Android device",
        "min_ratio": MIN_RATIO,
        "entries": dict(sorted(kept.items())),
        "below_threshold": dict(sorted(below.items())),
    }
    with open(dst, "w", encoding="utf-8", newline="\n") as fh:
        json.dump(document, fh, indent=2)
        fh.write("\n")
    print(f"{len(kept)} derived arm64 entries -> {dst}")
    for name, info in document["entries"].items():
        print(f'  {name:34s} 0x{info["rva"]:x}  ratio={info.get("ratio")}')
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
