#!/usr/bin/env python3
"""Builds the single-download user bundle: UnitedOne-iOS.zip.

Inside the zip:
  UnitedOne.ipa        patched Roblox 2.751.1608 + libUnitedOne.dylib + unitedone_offsets.json
  READ-ME-FIRST.txt    plain-text install guide (docs/INSTALL_FOR_USERS.md)

The IPA must be the unsigned patched IPA (dist/roblox_patched.ipa): users sign it
with their own Apple ID through Sideloadly / ESign / Feather. This script refuses
to package an IPA that is missing the dylib, missing the offset set, or still
carries a code signature.

Usage:
  python tools/make_ios_install_bundle.py \
    [--ipa dist/roblox_patched.ipa] \
    [--guide docs/INSTALL_FOR_USERS.md] \
    [--out dist/UnitedOne-iOS.zip] \
    [--expected-version 2.751.1608]
"""

import argparse
import hashlib
import json
import os
import plistlib
import sys
import zipfile


def fail(message):
    print(f"ERROR: {message}", file=sys.stderr)
    raise SystemExit(1)


def inspect_ipa(path, expected_version):
    with zipfile.ZipFile(path) as z:
        names = set(z.namelist())
        required = [
            "Payload/Roblox.app/Info.plist",
            "Payload/Roblox.app/Frameworks/libUnitedOne.dylib",
            "Payload/Roblox.app/unitedone_offsets.json",
        ]
        for entry in required:
            if entry not in names:
                fail(f"{path} is missing {entry}")
        if any("_CodeSignature" in n for n in names):
            fail(f"{path} still contains a _CodeSignature (it must be the unsigned patched IPA)")
        if any(n.endswith("embedded.mobileprovision") for n in names):
            fail(f"{path} still contains embedded.mobileprovision (it must be the unsigned patched IPA)")
        info = plistlib.loads(z.read("Payload/Roblox.app/Info.plist"))
        bundle_id = info.get("CFBundleIdentifier")
        version = info.get("CFBundleShortVersionString")
        if bundle_id != "com.roblox.robloxmobile":
            fail(f"unexpected bundle id {bundle_id!r} (expected com.roblox.robloxmobile)")
        if expected_version and version != expected_version:
            fail(f"unexpected Roblox version {version!r} (expected {expected_version})")
        offsets = json.loads(z.read("Payload/Roblox.app/unitedone_offsets.json").decode("utf-8"))
        entries = offsets.get("offsets") or offsets.get("entries") or {}
        platform = offsets.get("platform")
        if platform != "ios":
            fail(f"offset set platform is {platform!r}, expected 'ios'")
        if not entries:
            fail("bundled offset set has no entries")
        dylib_size = z.getinfo("Payload/Roblox.app/Frameworks/libUnitedOne.dylib").file_size
        dylib = z.read("Payload/Roblox.app/Frameworks/libUnitedOne.dylib")
        if dylib[:4] != b"\xcf\xfa\xed\xfe":
            fail("libUnitedOne.dylib is not a 64-bit Mach-O")
        return {
            "bundle_id": bundle_id,
            "version": version,
            "minimum_os": info.get("MinimumOSVersion"),
            "offset_entries": len(entries),
            "dylib_size": dylib_size,
        }


def plain_guide(markdown):
    lines = []
    for line in markdown.splitlines():
        stripped = line.strip()
        if stripped.startswith("```"):
            continue
        if stripped.startswith("#"):
            title = stripped.lstrip("#").strip()
            lines.append("")
            lines.append(title.upper())
            lines.append("=" * len(title))
            continue
        line = line.replace("**", "").replace("`", "")
        lines.append(line)
    text = "\n".join(lines)
    while "\n\n\n" in text:
        text = text.replace("\n\n\n", "\n\n")
    return text.strip() + "\n"


def main():
    ap = argparse.ArgumentParser(description="Build the single-download UnitedOne iOS user bundle")
    ap.add_argument("--ipa", default="dist/roblox_patched.ipa")
    ap.add_argument("--guide", default="docs/INSTALL_FOR_USERS.md")
    ap.add_argument("--out", default="dist/UnitedOne-iOS.zip")
    ap.add_argument("--expected-version", default="2.751.1608")
    args = ap.parse_args()

    if not os.path.isfile(args.ipa):
        fail(f"IPA not found: {args.ipa} (run tools/patch_ipa.py first)")
    if not os.path.isfile(args.guide):
        fail(f"guide not found: {args.guide}")

    facts = inspect_ipa(args.ipa, args.expected_version)
    print(f"IPA ok: {args.ipa} ({os.path.getsize(args.ipa)} bytes)")
    print(f"  bundle_id={facts['bundle_id']} version={facts['version']} min_os={facts['minimum_os']}")
    print(f"  offsets={facts['offset_entries']} entries, dylib={facts['dylib_size']} bytes")

    guide = plain_guide(open(args.guide, encoding="utf-8").read())
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    tmp = args.out + ".tmp"
    with zipfile.ZipFile(tmp, "w") as z:
        ipa_info = zipfile.ZipInfo("UnitedOne.ipa")
        ipa_info.external_attr = 0o644 << 16
        ipa_info.compress_type = zipfile.ZIP_STORED
        with open(args.ipa, "rb") as fh:
            z.writestr(ipa_info, fh.read())
        guide_info = zipfile.ZipInfo("READ-ME-FIRST.txt")
        guide_info.external_attr = 0o644 << 16
        guide_info.compress_type = zipfile.ZIP_DEFLATED
        z.writestr(guide_info, guide.encode("utf-8"))
    os.replace(tmp, args.out)

    with zipfile.ZipFile(args.out) as z:
        entries = [(i.filename, i.file_size) for i in z.infolist()]
        bad = z.testzip()
        if bad:
            fail(f"zip self-test failed at {bad}")
    digest = hashlib.sha256(open(args.out, "rb").read()).hexdigest()
    print(f"wrote {args.out} ({os.path.getsize(args.out)} bytes)")
    for name, size in entries:
        print(f"  {name}  {size} bytes")
    print(f"sha256 {digest}")


if __name__ == "__main__":
    sys.exit(main())
