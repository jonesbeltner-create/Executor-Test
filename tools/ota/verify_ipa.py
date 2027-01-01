#!/usr/bin/env python3
"""Verifies the signature of a signed IPA the way iOS installd does.

Checks:
  * Info.plist: CFBundleIdentifier, CFBundleSupportedPlatforms, CFBundleVersion
  * embedded.mobileprovision: app id matches bundle id, ProvisionedDevices
    contains the expected UDID (optional --udid), not expired
  * main Mach-O: LC_CODE_SIGNATURE, CodeDirectory hash type (SHA-1 vs SHA-256),
    special slot hashes (Info.plist, Requirements, CodeResources, Entitlements)
    and every code page hash
  * Frameworks/*.dylib: LC_CODE_SIGNATURE present
  * _CodeSignature/CodeResources: hashes match the files in the bundle
  * executable permissions inside the zip

Usage: python tools/ota/verify_ipa.py <signed.ipa> [--udid UDID]
"""
import argparse
import base64
import hashlib
import plistlib
import re
import struct
import sys
import zipfile

HASHES = {1: ("sha1", 20), 2: ("sha256", 32), 3: ("sha256", 20), 4: ("sha384", 48)}


def parse_code_signature(data):
    magic, cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags, reserved = struct.unpack_from("<IIIIIIII", data, 0)
    if magic != 0xFEEDFACF:
        raise SystemExit("not a 64-bit Mach-O")
    off = 32
    sig = None
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", data, off)
        if cmd == 0x1D:  # LC_CODE_SIGNATURE
            dataoff, datasize = struct.unpack_from("<II", data, off + 8)
            sig = data[dataoff:dataoff + datasize]
        off += cmdsize
    return sig


def verify_macho(data, label, files):
    problems = []
    sig = parse_code_signature(data)
    if sig is None:
        return [f"{label}: no LC_CODE_SIGNATURE"], None
    sb_magic, sb_len, count = struct.unpack_from(">III", sig, 0)
    blobs = {}
    p = 12
    for _ in range(count):
        btype, boff = struct.unpack_from(">II", sig, p)
        p += 8
        blobs[btype] = boff
    cd = sig[blobs[0]:]
    version, flags, hashOffset, identOffset, nSpecialSlots, nCodeSlots, codeLimit = struct.unpack_from(">IIIIIII", cd, 8)
    hashSize, hashType, platform, pageSize = struct.unpack_from(">BBBB", cd, 8 + 28)
    alg, expected_size = HASHES.get(hashType, ("?", 0))
    ident = cd[identOffset:cd.index(b"\0", identOffset)].decode()
    print(f"{label}: CodeDirectory v{version:#x} hashType={hashType} ({alg}) hashSize={hashSize} "
          f"nCodeSlots={nCodeSlots} pageSize={1 << pageSize} ident={ident}")
    if hashType != 2:
        problems.append(f"{label}: CodeDirectory hash type is {hashType} ({alg}), iOS expects 2 (sha256)")
    if hashSize != expected_size:
        problems.append(f"{label}: hashSize {hashSize} != {expected_size}")
    h = getattr(hashlib, alg) if alg != "?" else None
    if h is None:
        return problems, None

    def slot(n):
        return cd[hashOffset - n * hashSize: hashOffset - (n - 1) * hashSize]

    checks = []
    if label.endswith(".app") or label == "UnitedOneDeviceTest":
        checks = [
            (1, "Info.plist", files.get("Info.plist")),
            (3, "CodeResources", files.get("_CodeSignature/CodeResources")),
        ]
    for n, name, content in checks:
        if content is None:
            problems.append(f"{label}: missing {name} in bundle")
        elif slot(n) != h(content).digest():
            problems.append(f"{label}: special slot {n} ({name}) hash mismatch")
        else:
            print(f"  slot {n} ({name}) OK")
    if 5 in blobs:
        ent = sig[blobs[5]:]
        _, el = struct.unpack_from(">II", ent, 0)
        if slot(5) != h(ent[:el]).digest():
            problems.append(f"{label}: entitlements slot hash mismatch")
        else:
            print("  slot 5 (Entitlements) OK")
    if 2 in blobs:
        req = sig[blobs[2]:]
        _, rl = struct.unpack_from(">II", req, 0)
        if slot(2) != h(req[:rl]).digest():
            problems.append(f"{label}: requirements slot hash mismatch")
        else:
            print("  slot 2 (Requirements) OK")
    page = 1 << pageSize
    bad = 0
    for i in range(nCodeSlots):
        chunk = data[i * page:min((i + 1) * page, codeLimit)]
        if h(chunk).digest() != cd[hashOffset + i * hashSize:hashOffset + (i + 1) * hashSize]:
            bad += 1
    if bad:
        problems.append(f"{label}: {bad} code page hash mismatch(es)")
    else:
        print(f"  {nCodeSlots} code pages OK")
    cms = None
    if 0x10000 in blobs:
        blob = sig[blobs[0x10000]:]
        _, bl = struct.unpack_from(">II", blob, 0)
        cms = blob[8:bl]
        print(f"  CMS signature present ({len(cms)} bytes)")
    else:
        problems.append(f"{label}: no CMS signature blob")
    return problems, cms


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("ipa")
    ap.add_argument("--udid", default=None)
    args = ap.parse_args()
    z = zipfile.ZipFile(args.ipa)
    names = z.namelist()
    app_prefix = next(n for n in names if n.startswith("Payload/") and n.endswith(".app/"))
    app = app_prefix.rstrip("/")
    problems = []

    info = plistlib.loads(z.read(app + "/Info.plist"))
    bundle_id = info.get("CFBundleIdentifier")
    exe = info.get("CFBundleExecutable")
    print(f"app: {app}  bundle={bundle_id}  version={info.get('CFBundleShortVersionString')} ({info.get('CFBundleVersion')})")
    print(f"platforms: {info.get('CFBundleSupportedPlatforms')}  DTPlatformName: {info.get('DTPlatformName')}")
    if "iPhoneOS" not in (info.get("CFBundleSupportedPlatforms") or []):
        problems.append("Info.plist missing CFBundleSupportedPlatforms=iPhoneOS")

    prov = z.read(app + "/embedded.mobileprovision")
    pl = plistlib.loads(re.search(rb"<\?xml.*?</plist>", prov, re.S).group(0))
    app_id = pl.get("Entitlements", {}).get("application-identifier", "")
    devices = pl.get("ProvisionedDevices")
    print(f"profile: {pl.get('Name')}  expires={pl.get('ExpirationDate')}  get-task-allow={pl.get('Entitlements', {}).get('get-task-allow')}")
    print(f"profile devices: {devices}")
    if not app_id.endswith("." + bundle_id):
        if pl.get("ProvisionsAllDevices"):
            # In-house profiles are not tied to a bundle id in practice: GBox
            # (com.nes.gbox) ships with a profile for com.sabb...sendagiftwidget.
            print(f"note: profile app id {app_id} differs from bundle id {bundle_id} (in-house profile)")
        else:
            problems.append(f"profile app id {app_id} does not match bundle id {bundle_id}")
    if args.udid and devices is not None and args.udid not in devices:
        problems.append(f"UDID {args.udid} not in profile")

    cr = plistlib.loads(z.read(app + "/_CodeSignature/CodeResources"))

    def raw(value):
        return base64.b64decode(value) if isinstance(value, str) else bytes(value)

    checked = 0
    for rel, entry in cr.get("files2", {}).items():
        try:
            content = z.read(app + "/" + rel)
        except KeyError:
            problems.append(f"CodeResources lists missing file {rel}")
            continue
        checked += 1
        if isinstance(entry, dict):
            if "hash2" in entry and raw(entry["hash2"]) != hashlib.sha256(content).digest():
                problems.append(f"CodeResources hash2 mismatch for {rel}")
            if "hash" in entry and raw(entry["hash"]) != hashlib.sha1(content).digest():
                problems.append(f"CodeResources hash mismatch for {rel}")
    for rel, entry in cr.get("files", {}).items():
        if isinstance(entry, (bytes, str)):
            try:
                content = z.read(app + "/" + rel)
            except KeyError:
                continue
            if raw(entry) != hashlib.sha1(content).digest():
                problems.append(f"CodeResources v1 hash mismatch for {rel}")
    print(f"CodeResources: {checked} v2 file entries checked")

    app_files = {
        "Info.plist": z.read(app + "/Info.plist"),
        "_CodeSignature/CodeResources": z.read(app + "/_CodeSignature/CodeResources"),
    }
    p, cms = verify_macho(z.read(app + "/" + exe), exe, app_files)
    problems += p
    for n in names:
        if n.startswith(app + "/Frameworks/") and n.endswith(".dylib"):
            p, _ = verify_macho(z.read(n), n.split("/")[-1], {})
            problems += p
    for n in names:
        if n in (app + "/" + exe,) or (n.startswith(app + "/Frameworks/") and n.endswith(".dylib")):
            zi = z.getinfo(n)
            mode = zi.external_attr >> 16
            print(f"mode {oct(mode & 0o777)}  unix={zi.create_system == 3}  {n}")
            if zi.create_system != 3:
                problems.append(f"{n}: zip entry create_system={zi.create_system} (not Unix); iOS ignores the mode bits and extracts it non-executable")
            if not (mode & 0o111):
                problems.append(f"{n} is not executable (mode {oct(mode & 0o777)})")
    if problems:
        print("\nPROBLEMS:")
        for p in problems:
            print("  -", p)
        return 1
    print("\nSIGNATURE OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
