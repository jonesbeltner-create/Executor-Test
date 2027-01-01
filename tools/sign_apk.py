#!/usr/bin/env python3
"""Aligns and signs a patched Roblox/UnitedOne APK.

Runs zipalign through WSL (Linux binary from Android build-tools) and apksigner
through the host Java (build-tools jar). Creates a throwaway signing keystore
on first use so updates keep the same signature.

Usage:
  python tools/sign_apk.py --apk dist/UnitedOne-android-unsigned.apk \
      --out dist/UnitedOne-android.apk [--keystore dist/unitedone-android.keystore]
"""

import argparse
import glob
import os
import shutil
import subprocess
import sys
import tempfile


def fail(message):
    print(f"ERROR: {message}", file=sys.stderr)
    raise SystemExit(1)


def wsl_path(path):
    absolute = os.path.abspath(path).replace("\\", "/")
    if len(absolute) > 1 and absolute[1] == ":":
        return "/mnt/" + absolute[0].lower() + absolute[2:]
    return absolute


def find_tool(name):
    found = shutil.which(name)
    if found:
        return found
    for base in (r"C:\Program Files\Java", r"C:\Program Files\Android\openjdk",
                 r"C:\Program Files\Eclipse Adoptium", r"C:\Program Files\Microsoft",
                 r"C:\Program Files\JetBrains"):
        hits = sorted(glob.glob(os.path.join(base, "*", "bin", name + ".exe")))
        if hits:
            return hits[-1]
    fail(f"{name} not found (install a JDK and put its bin directory on PATH)")
    return None


def run(cmd, **kwargs):
    print("+", " ".join(str(c) for c in cmd))
    result = subprocess.run(cmd, capture_output=True, text=True, **kwargs)
    if result.stdout.strip():
        print(result.stdout.strip()[:2000])
    if result.stderr.strip():
        print(result.stderr.strip()[:2000])
    return result


def main():
    ap = argparse.ArgumentParser(description="zipalign + apksigner for the UnitedOne Android APK")
    ap.add_argument("--apk", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--keystore", default="dist/unitedone-android.keystore")
    ap.add_argument("--alias", default="unitedone")
    ap.add_argument("--store-pass", default="unitedone")
    ap.add_argument("--apksigner-jar", default=".scratch/android/apksigner.jar")
    ap.add_argument("--zipalign", default="~/android-tools/bt/android-15/zipalign")
    args = ap.parse_args()

    if not os.path.isfile(args.apk):
        fail(f"APK not found: {args.apk}")
    if not os.path.isfile(args.apksigner_jar):
        fail(f"apksigner.jar not found: {args.apksigner_jar}")
    if not os.path.isfile(args.keystore):
        os.makedirs(os.path.dirname(os.path.abspath(args.keystore)), exist_ok=True)
        print("creating signing keystore", args.keystore)
        result = run([
            find_tool("keytool"), "-genkeypair", "-keystore", args.keystore, "-alias", args.alias,
            "-keyalg", "RSA", "-keysize", "2048", "-validity", "10000",
            "-storepass", args.store_pass, "-keypass", args.store_pass,
            "-dname", "CN=UnitedOne, OU=UnitedOne, O=UnitedOne, C=US",
        ])
        if result.returncode != 0:
            fail("keytool failed")

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    aligned = os.path.join(tempfile.gettempdir(), "unitedone-aligned.apk")
    result = run(["wsl", "bash", "-c",
                  f"{args.zipalign} -p -f 4 '{wsl_path(args.apk)}' '{wsl_path(aligned)}'"])
    if result.returncode != 0 or not os.path.isfile(aligned):
        fail("zipalign failed")

    signed = os.path.abspath(args.out)
    java = find_tool("java")
    result = run([
        java, "-jar", args.apksigner_jar, "sign",
        "--ks", args.keystore, "--ks-key-alias", args.alias,
        "--ks-pass", f"pass:{args.store_pass}", "--key-pass", f"pass:{args.store_pass}",
        "--v1-signing-enabled", "true", "--v2-signing-enabled", "true", "--v3-signing-enabled", "true",
        "--out", signed, aligned,
    ])
    if result.returncode != 0 or not os.path.isfile(signed):
        fail("apksigner sign failed")

    result = run([java, "-jar", args.apksigner_jar, "verify", "--verbose", "--print-certs", signed])
    if result.returncode != 0:
        fail("apksigner verify failed")
    print(f"signed: {signed} ({os.path.getsize(signed)} bytes)")
    try:
        os.remove(aligned)
    except OSError:
        pass


if __name__ == "__main__":
    sys.exit(main())
