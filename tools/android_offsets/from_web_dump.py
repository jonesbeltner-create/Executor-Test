#!/usr/bin/env python3
"""Build a unitedone.offsets/1 document for Android from public + derived data.

Sources:
  * offsets.upio.dev Android dump of Roblox 2.751.1608 (x86_64, 551 entries)
    - struct field offsets are ABI independent and are used for both ABIs
    - the global/function RVAs are x86_64 addresses and are only used for
      --abi x86_64
  * tools/android_offsets/derived_arm64_2_751_1608.json
    - arm64 RVAs derived statically (iOS->Android LCS matcher + string anchors)
    - used for --abi arm64

Usage:
  python3 tools/android_offsets/from_web_dump.py <upio.json> <out.json> --abi x86_64
  python3 tools/android_offsets/from_web_dump.py <upio.json> <out.json> --abi arm64

What the public dump does not contain (neither ABI gets it from the web):
Luau function RVAs, OpcodeLookupTable / OpcodeDecodeTable, ScriptContext
GlobalState(Xor), FFlags.Registry, Luau thread-context functions. For arm64
those come from the derived table where available; for x86_64 they are absent,
so the x86_64 document is attach-only.
"""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DERIVED = os.path.join(HERE, "derived_arm64_2_751_1608.json")

# our path -> (dump group, dump key)
FIELD_MAP = [
    ("FakeDataModel.RealDataModel", "FakeDataModel", "RealDataModel"),
    ("DataModel.PlaceId", "DataModel", "PlaceId"),
    ("DataModel.GameLoaded", "DataModel", "GameLoaded"),
    ("DataModel.UniverseId", "DataModel", "GameId"),
    ("DataModel.CreatorId", "DataModel", "CreatorId"),
    ("DataModel.Workspace", "DataModel", "Workspace"),
    ("Instance.Name", "Instance", "NameContainer"),
    ("Instance.Parent", "Instance", "Parent"),
    ("Instance.Children", "Instance", "ChildrenStart"),
    ("Instance.ClassDescriptor", "Instance", "ClassDescriptor"),
    ("Instance.ClassName", "Instance", "ClassName"),
    ("TaskScheduler.JobStart", "TaskScheduler", "JobStart"),
    ("TaskScheduler.JobEnd", "TaskScheduler", "JobEnd"),
    ("TaskScheduler.JobName", "TaskScheduler", "JobName"),
    ("TaskScheduler.FrameDelay", "TaskScheduler", "MaxFps"),
    ("VisualEngine.FakeDataModel", "VisualEngine", "FakeDataModel"),
    ("ScriptContext.RequireBypass", "ScriptContext", "RequireBypass"),
    ("Scripts.LocalBytecode", "LocalScript", "ByteCode"),
    ("Scripts.ModuleBytecode", "ModuleScript", "ByteCode"),
    ("Bytecode.Pointer", "ByteCode", "Pointer"),
    ("Bytecode.Size", "ByteCode", "Size"),
]

# paths the engine expects that the dump has no field for; 0 is the documented
# "resolve it another way" value (ScriptContext is found through the DataModel
# children by name, NameString is the +0 of the libc++ string at Instance.Name)
ZERO_FIELDS = ["DataModel.ScriptContext", "Instance.NameString"]

# DataModel is an Instance, so the children vector is the same field; the iOS
# set also uses one value for both (152).
SAME_AS = [("DataModel.Children", "Instance.Children")]

# x86_64 global RVAs from the dump (only valid for an x86_64 build)
RVA_MAP = [
    ("FakeDataModel.Pointer", "FakeDataModel", "Pointer"),
    ("TaskScheduler.Pointer", "TaskScheduler", "Pointer"),
    ("VisualEngine.Pointer", "VisualEngine", "Pointer"),
]

# Luau internal struct layouts: compile-time constants of the same Luau source
# and the same 64-bit clang ABI, copied from the verified iOS set.
LUAU_LAYOUT_PREFIXES = ("Luau.",)


def load_ios_layout():
    path = os.path.join(HERE, "..", "..", "data", "offsets_ios_2_751_1608.json")
    with open(path, "r", encoding="utf-8") as fh:
        doc = json.load(fh)
    out = {}
    for key, value in doc["entries"].items():
        if not key.startswith(LUAU_LAYOUT_PREFIXES):
            continue
        if isinstance(value, dict) and value.get("kind") == "offset":
            out[key] = value["value"]
    return out


def main() -> int:
    args = []
    abi = None
    argv = sys.argv[1:]
    i = 0
    while i < len(argv):
        if argv[i] == "--abi" and i + 1 < len(argv):
            abi = argv[i + 1]
            i += 2
            continue
        args.append(argv[i])
        i += 1
    if len(args) != 2 or abi not in ("x86_64", "arm64"):
        print(__doc__)
        return 1
    src, dst = args
    dump = json.load(open(src, "r", encoding="utf-8"))
    offsets = dump["Offsets"]

    entries = {}

    def put(path, kind, value):
        entries[path] = {"kind": kind, "value": int(value)}

    missing = []
    for path, group, key in FIELD_MAP:
        value = offsets.get(group, {}).get(key)
        if value is None:
            missing.append(f"{group}.{key}")
            continue
        put(path, "offset", value)
    for path in ZERO_FIELDS:
        put(path, "offset", 0)
    for path, other in SAME_AS:
        if other in entries:
            put(path, "offset", entries[other]["value"])

    if abi == "x86_64":
        for path, group, key in RVA_MAP:
            value = offsets.get(group, {}).get(key)
            if value is None:
                missing.append(f"{group}.{key}")
                continue
            put(path, "object_rva", value)
        hash_value = "android-x86_64-upio-2.751.1608"
        note = (
            "x86_64 Android offsets from the public offsets.upio.dev dump "
            "(Roblox 2.751.1608, dumped by upio/mstudio45, 551 entries). "
            "Struct offsets are ABI independent; the rva/object_rva entries are "
            "x86_64 addresses and are wrong for arm64. The dump has no Luau "
            "function RVAs, opcode tables, GlobalState(Xor) or FFlags.Registry, "
            "so this set is attach-only: it cannot execute scripts. "
            "offsets.upio.dev names the three *Pointer values as the address of "
            "the global object itself, not of a pointer slot holding it; "
            "verified in the Play Store x86_64 libroblox.so (2.751.1608), where "
            "FakeDataModel.Pointer 0x7893a28 is a .bss static that receives a "
            "vtable pointer from .data.rel.ro, so they are marked object_rva."
        )
    else:
        derived_path = DERIVED
        derived = json.load(open(derived_path, "r", encoding="utf-8"))
        for path, info in derived["entries"].items():
            put(path, "rva", info["rva"])
        layout = load_ios_layout()
        for path, value in layout.items():
            if path not in entries:
                put(path, "offset", value)
        hash_value = "android-arm64-derived-2.751.1608"
        note = (
            "arm64 Android offsets for Roblox 2.751.1608. Struct offsets come "
            "from the public offsets.upio.dev x86_64 dump (same Android build, "
            "struct layout is ABI independent); Luau struct layouts are copied "
            "from the verified iOS set (same Luau source, same 64-bit clang "
            "ABI); Luau function RVAs are derived statically from the arm64 "
            "libroblox.so (iOS->Android matcher + string anchors, see "
            "tools/android_offsets/). NOT READY: the arm64 globals "
            "(FakeDataModel.Pointer, TaskScheduler.Pointer, VisualEngine.Pointer, "
            "ScriptContext.GlobalStateXor, OpcodeLookupTable, OpcodeDecodeTable, "
            "FFlags.Registry, Luau thread-context functions) and several Luau "
            "functions are not derived yet, and nothing here has been run on an "
            "Android device."
        )

    document = {
        "schema": "unitedone.offsets/1",
        "platform": "android",
        "module": "libroblox.so",
        "hyperion_module": "libroblox.so",
        "channel": "0.751.0.7511608",
        "hash": hash_value,
        "note": note,
        "source": dump.get("Source", ""),
        "dumped_by": dump.get("Dumped By", ""),
        "dumped_at": dump.get("Dumped At", ""),
        "entries": entries,
    }
    with open(dst, "w", encoding="utf-8", newline="\n") as fh:
        json.dump(document, fh, indent=2)
        fh.write("\n")
    print(f"{abi}: {len(entries)} entries -> {dst}")
    if missing:
        print("not in dump: " + ", ".join(sorted(set(missing))))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
