#!/usr/bin/env python3
"""Inject UnitedOne into a Roblox Android APK (arm64-v8a).

Run inside WSL/Linux (needs LIEF):

  python3 tools/patch_apk.py \
      --apk .scratch/android/roblox_latest.apk \
      --lib dist/libUnitedOne.so \
      --dex dist/unitedone-classes.dex \
      [--offsets data/offsets_android_2_751_1608.json] \
      --out dist/UnitedOne-android-unsigned.apk

What it does:
  1. extracts the APK
  2. keeps only the arm64-v8a ABI (unless --keep-other-abis) and drops the old
     META-INF signatures
  3. adds a DT_NEEDED entry for libUnitedOne.so to lib/arm64-v8a/libroblox.so
     (LIEF), so the library loads with Roblox itself
  4. adds lib/arm64-v8a/libUnitedOne.so, classes4.dex (the overlay UI + JNI
     bridge) and assets/unitedone_offsets.json when an Android offset set is
     supplied
  5. writes the unsigned APK (zipalign + apksigner follow in tools/sign_apk.py)
"""

import argparse
import json
import os
import shutil
import sys
import tempfile
import zipfile

ABI = "arm64-v8a"
DEX_NAME = "classes4.dex"
OFFSETS_ASSET = "assets/unitedone_offsets.json"


def fail(message):
    print(f"ERROR: {message}", file=sys.stderr)
    raise SystemExit(1)


def patch_libroblox(src, dst, needed):
    try:
        import lief
    except Exception as exc:  # pragma: no cover - environment issue
        fail(f"LIEF is required to patch libroblox.so ({exc})")
    print(f"[3/5] adding DT_NEEDED {needed} to libroblox.so")
    binary = lief.ELF.parse(src)
    if binary is None:
        fail("LIEF could not parse libroblox.so")
    if needed not in list(binary.libraries):
        binary.add_library(needed)
    binary.write(dst)
    check = lief.ELF.parse(dst)
    if check is None or needed not in list(check.libraries):
        fail("DT_NEEDED verification failed")
    return os.path.getsize(dst)


def main():
    ap = argparse.ArgumentParser(description="Patch a Roblox APK with UnitedOne")
    ap.add_argument("--apk", required=True)
    ap.add_argument("--lib", default="dist/libUnitedOne.so")
    ap.add_argument("--dex", default="dist/unitedone-classes.dex")
    ap.add_argument("--offsets", default=None)
    ap.add_argument("--out", required=True)
    ap.add_argument("--abi", default=ABI)
    ap.add_argument("--keep-other-abis", action="store_true")
    args = ap.parse_args()

    for path in (args.apk, args.lib, args.dex):
        if not os.path.isfile(path):
            fail(f"missing input: {path}")
    if args.offsets:
        if not os.path.isfile(args.offsets):
            fail(f"missing offsets: {args.offsets}")
        with open(args.offsets, encoding="utf-8") as fh:
            doc = json.load(fh)
        if doc.get("platform") != "android":
            fail(f"offsets file platform is {doc.get('platform')!r}, expected 'android'")
        if doc.get("module") != "libroblox.so":
            fail(f"offsets file module is {doc.get('module')!r}, expected 'libroblox.so'")
        if not (doc.get("entries") or {}):
            fail("offsets file has no entries")

    work = tempfile.mkdtemp(prefix="u1apk-")
    try:
        print(f"[1/5] extracting {args.apk} ({os.path.getsize(args.apk)} bytes)")
        with zipfile.ZipFile(args.apk) as z:
            names = z.namelist()
            if f"lib/{args.abi}/libroblox.so" not in names:
                fail(f"APK has no lib/{args.abi}/libroblox.so")
            if any(n.startswith(f"lib/{args.abi}/libUnitedOne") for n in names):
                fail("APK already contains libUnitedOne")
            z.extractall(work)

        app_lib = os.path.join(work, "lib", args.abi)
        roblox_so = os.path.join(app_lib, "libroblox.so")

        print("[2/5] pruning ABIs / old signatures")
        lib_root = os.path.join(work, "lib")
        for abi in sorted(os.listdir(lib_root)):
            if abi == args.abi:
                continue
            if args.keep_other_abis:
                # Other ABIs keep the original Roblox library; they just will
                # not have the executor.
                continue
            shutil.rmtree(os.path.join(lib_root, abi))
            print(f"      removed ABI {abi}")
        meta_inf = os.path.join(work, "META-INF")
        if os.path.isdir(meta_inf):
            for name in os.listdir(meta_inf):
                if name.upper().endswith((".RSA", ".DSA", ".EC", ".SF", ".MF")):
                    os.remove(os.path.join(meta_inf, name))
                    print(f"      removed META-INF/{name}")

        patched = os.path.join(work, "libroblox.patched.so")
        size = patch_libroblox(roblox_so, patched, "libUnitedOne.so")
        os.replace(patched, roblox_so)
        os.chmod(roblox_so, 0o755)
        print(f"      patched libroblox.so ({size} bytes)")

        print(f"[4/5] adding libUnitedOne.so, {DEX_NAME} and assets")
        shutil.copyfile(args.lib, os.path.join(app_lib, "libUnitedOne.so"))
        os.chmod(os.path.join(app_lib, "libUnitedOne.so"), 0o755)
        shutil.copyfile(args.dex, os.path.join(work, DEX_NAME))
        if args.offsets:
            assets = os.path.join(work, "assets")
            os.makedirs(assets, exist_ok=True)
            shutil.copyfile(args.offsets, os.path.join(work, "assets", "unitedone_offsets.json"))
            print(f"      bundled offsets {args.offsets}")

        print(f"[5/5] writing {args.out}")
        out_path = os.path.abspath(args.out)
        os.makedirs(os.path.dirname(out_path), exist_ok=True)
        tmp = out_path + ".tmp"
        with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as z:
            for root, dirs, files in os.walk(work):
                dirs.sort()
                for name in sorted(files):
                    full = os.path.join(root, name)
                    rel = os.path.relpath(full, work).replace(os.sep, "/")
                    if (rel.startswith("lib/") and rel.endswith(".so")) or rel == "resources.arsc":
                        # Native libraries must stay uncompressed and page-aligned;
                        # resources.arsc must be stored uncompressed and 4-byte
                        # aligned or Android 11+ refuses to install the APK
                        # (targetSdk 30+ "Failed parse during installPackageLI").
                        info = zipfile.ZipInfo(rel)
                        info.external_attr = (0o755 if rel.endswith(".so") else 0o644) << 16
                        info.compress_type = zipfile.ZIP_STORED
                        with open(full, "rb") as fh:
                            z.writestr(info, fh.read())
                    else:
                        z.write(full, rel, zipfile.ZIP_DEFLATED)
        os.replace(tmp, out_path)
        print(f"done: {out_path} ({os.path.getsize(out_path)} bytes), unsigned")
        print("next: python tools/sign_apk.py --apk <out> --out dist/UnitedOne-android.apk")
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
