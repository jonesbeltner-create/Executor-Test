#!/usr/bin/env python3
"""Injects a compiled iOS dylib into an IPA without a Mac (Linux/WSL + LIEF).

Steps performed on a copy of the input IPA:
  1. unzip into a temporary directory and locate Payload/<App>.app
  2. copy the dylib into <App>.app/Frameworks/<dylib file name>
  3. add LC_LOAD_DYLIB "@executable_path/Frameworks/<dylib file name>" to the
     main Mach-O executable (every architecture slice) with LIEF and strip any
     existing code signature from it
  4. remove _CodeSignature/ and embedded.mobileprovision from the bundle
  5. optionally rewrite CFBundleIdentifier / CFBundleShortVersionString /
     CFBundleVersion / CFBundleDisplayName in Info.plist
  6. re-zip as an IPA (file modes preserved)

The output is UNSIGNED. Sign it with zsign (tools/ota/sign_ipa.sh) using a
.p12 + .mobileprovision before installing.

Usage:
  python3 tools/patch_ipa.py --ipa test_app.ipa --dylib dist/libUnitedOne.dylib \\
      --out patched.ipa [--bundle-id com.example.app] [--bundle-version 1.0]
"""
import argparse
import os
import plistlib
import shutil
import stat
import sys
import tempfile
import zipfile

import lief


def find_app(payload_dir):
    apps = [d for d in os.listdir(payload_dir) if d.endswith(".app")]
    if not apps:
        raise SystemExit(f"no .app bundle found in {payload_dir}")
    return os.path.join(payload_dir, sorted(apps)[0])


def extract_ipa(ipa_path, dest):
    with zipfile.ZipFile(ipa_path) as z:
        for info in z.infolist():
            name = info.filename
            if name.startswith("/") or ".." in name.split("/"):
                raise SystemExit(f"refusing unsafe path in ipa: {name}")
            target = os.path.join(dest, name)
            if name.endswith("/"):
                os.makedirs(target, exist_ok=True)
                continue
            os.makedirs(os.path.dirname(target), exist_ok=True)
            with z.open(info) as src, open(target, "wb") as out:
                shutil.copyfileobj(src, out)
            mode = (info.external_attr >> 16) & 0o7777
            if mode:
                os.chmod(target, mode)


def patch_macho(binary_path, load_path):
    fat = lief.MachO.parse(binary_path)
    if fat is None:
        raise SystemExit(f"LIEF could not parse Mach-O: {binary_path}")
    patched = 0
    for index in range(fat.size):
        binary = fat.at(index)
        existing = [l.name for l in binary.libraries]
        if load_path in existing:
            continue
        if binary.has_code_signature:
            binary.remove_signature()
        cmd = binary.add_library(load_path)
        if cmd is None:
            raise SystemExit("LIEF failed to add LC_LOAD_DYLIB (no header padding?)")
        patched += 1
    out_path = binary_path + ".patched"
    fat.write(out_path)
    if not os.path.exists(out_path):
        raise SystemExit("LIEF did not write the patched Mach-O")
    os.replace(out_path, binary_path)
    # verify
    check = lief.MachO.parse(binary_path)
    if check is None or check.size == 0:
        raise SystemExit("patched Mach-O failed to re-parse")
    for index in range(check.size):
        if load_path not in [l.name for l in check.at(index).libraries]:
            raise SystemExit("LC_LOAD_DYLIB verification failed")
    return patched


def rezip(src_dir, out_path):
    out_path = os.path.abspath(out_path)
    tmp = out_path + ".tmp"
    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as z:
        for root, dirs, files in os.walk(src_dir):
            dirs.sort()
            for name in sorted(files):
                full = os.path.join(root, name)
                arc = os.path.relpath(full, src_dir).replace(os.sep, "/")
                info = zipfile.ZipInfo(arc)
                st = os.lstat(full)
                if stat.S_ISLNK(st.st_mode):
                    info.external_attr = (0o120755) << 16
                    z.writestr(info, os.readlink(full))
                else:
                    info.external_attr = (st.st_mode & 0o7777) << 16
                    info.compress_type = zipfile.ZIP_DEFLATED
                    with open(full, "rb") as fh:
                        z.writestr(info, fh.read())
    os.replace(tmp, out_path)


def main():
    ap = argparse.ArgumentParser(description="Inject a dylib into an IPA with LIEF")
    ap.add_argument("--ipa", required=True, help="input IPA (decrypted or unsigned)")
    ap.add_argument("--dylib", required=True, help="arm64 iOS dylib to inject")
    ap.add_argument("--out", required=True, help="output IPA (unsigned)")
    ap.add_argument("--name", default=None, help="dylib file name inside Frameworks/")
    ap.add_argument("--load-path", default=None, help="LC_LOAD_DYLIB path (default @executable_path/Frameworks/<name>)")
    ap.add_argument("--bundle-id", default=None, help="rewrite CFBundleIdentifier")
    ap.add_argument("--bundle-version", default=None, help="rewrite CFBundleShortVersionString")
    ap.add_argument("--bundle-build", default=None, help="rewrite CFBundleVersion")
    ap.add_argument("--display-name", default=None, help="rewrite CFBundleDisplayName")
    ap.add_argument("--keep-provision", action="store_true", help="keep embedded.mobileprovision")
    ap.add_argument("--resource", action="append", default=[], metavar="HOST:REL",
                    help="copy HOST file into the app bundle at REL (repeatable)")
    args = ap.parse_args()

    if not os.path.isfile(args.ipa):
        raise SystemExit(f"input IPA not found: {args.ipa}")
    if not os.path.isfile(args.dylib):
        raise SystemExit(f"dylib not found: {args.dylib}")
    dylib_name = args.name or os.path.basename(args.dylib)
    load_path = args.load_path or f"@executable_path/Frameworks/{dylib_name}"

    work = tempfile.mkdtemp(prefix="u1patch-")
    try:
        print(f"[1/6] extracting {args.ipa} ({os.path.getsize(args.ipa)} bytes)")
        extract_ipa(args.ipa, work)
        payload = os.path.join(work, "Payload")
        if not os.path.isdir(payload):
            raise SystemExit("IPA has no Payload/ directory")
        app = find_app(payload)
        app_name = os.path.basename(app)
        with open(os.path.join(app, "Info.plist"), "rb") as fh:
            info = plistlib.load(fh)
        exe_name = info.get("CFBundleExecutable")
        if not exe_name:
            raise SystemExit("Info.plist has no CFBundleExecutable")
        exe_path = os.path.join(app, exe_name)
        if not os.path.isfile(exe_path):
            raise SystemExit(f"main executable missing: {exe_path}")
        print(f"      app={app_name} executable={exe_name} bundle_id={info.get('CFBundleIdentifier')} "
              f"version={info.get('CFBundleShortVersionString')}")

        print(f"[2/6] copying {args.dylib} -> Frameworks/{dylib_name}")
        frameworks = os.path.join(app, "Frameworks")
        os.makedirs(frameworks, exist_ok=True)
        dest_dylib = os.path.join(frameworks, dylib_name)
        shutil.copyfile(args.dylib, dest_dylib)
        os.chmod(dest_dylib, 0o755)

        print(f"[3/6] adding LC_LOAD_DYLIB {load_path} to {exe_name}")
        exe_mode = os.stat(exe_path).st_mode & 0o7777
        slices = patch_macho(exe_path, load_path)
        os.chmod(exe_path, exe_mode)
        print(f"      patched {slices} Mach-O slice(s)")

        print("[4/6] removing _CodeSignature / embedded.mobileprovision")
        removed = 0
        for root, dirs, files in os.walk(app, topdown=False):
            for d in list(dirs):
                if d == "_CodeSignature":
                    shutil.rmtree(os.path.join(root, d))
                    dirs.remove(d)
                    removed += 1
            for f in files:
                if f == "embedded.mobileprovision" and not args.keep_provision:
                    os.remove(os.path.join(root, f))
                    removed += 1
        print(f"      removed {removed} signing artifact(s)")

        print("[5/6] updating Info.plist")
        changed = False
        if args.bundle_id:
            info["CFBundleIdentifier"] = args.bundle_id
            changed = True
        if args.bundle_version:
            info["CFBundleShortVersionString"] = args.bundle_version
            changed = True
        if args.bundle_build:
            info["CFBundleVersion"] = args.bundle_build
            changed = True
        if args.display_name:
            info["CFBundleDisplayName"] = args.display_name
            changed = True
        # Executor HTTP APIs must be able to reach plain http:// hosts (Roblox
        # ships no ATS exception, so NSURLSession blocks cleartext requests).
        ats = info.get("NSAppTransportSecurity")
        if not isinstance(ats, dict):
            ats = {}
        if ats.get("NSAllowsArbitraryLoads") is not True:
            ats["NSAllowsArbitraryLoads"] = True
            for legacy in ("NSAllowsArbitraryLoadsInWebContent", "NSAllowsArbitraryLoadsForMedia", "NSAllowsLocalNetworking"):
                ats.pop(legacy, None)
            info["NSAppTransportSecurity"] = ats
            changed = True
        if changed:
            with open(os.path.join(app, "Info.plist"), "wb") as fh:
                plistlib.dump(info, fh, fmt=plistlib.FMT_XML)
            print(f"      bundle_id={info.get('CFBundleIdentifier')} version={info.get('CFBundleShortVersionString')}")
        else:
            print("      unchanged")

        if args.resource:
            print(f"[5b/6] adding {len(args.resource)} resource(s) to the app bundle")
            for spec in args.resource:
                if ":" not in spec:
                    raise SystemExit(f"--resource expects HOST:REL, got {spec}")
                host, rel = spec.split(":", 1)
                if not os.path.isfile(host):
                    raise SystemExit(f"resource not found: {host}")
                rel = rel.lstrip("/")
                if ".." in rel.split("/"):
                    raise SystemExit(f"resource path must stay inside the bundle: {rel}")
                dest = os.path.join(app, rel.replace("/", os.sep))
                os.makedirs(os.path.dirname(dest), exist_ok=True)
                shutil.copyfile(host, dest)
                os.chmod(dest, 0o644)
                print(f"      {host} -> {app_name}/{rel} ({os.path.getsize(dest)} bytes)")

        print(f"[6/6] writing {args.out}")
        rezip(work, args.out)
        print(f"done: {args.out} ({os.path.getsize(args.out)} bytes), unsigned")
        print(f"next: bash tools/ota/sign_ipa.sh <cert.p12> <password> <profile.mobileprovision> {args.out} signed.ipa")
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
