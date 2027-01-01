#!/usr/bin/env python3
"""Signs the patched Roblox IPA with a distribution certificate + profile.

Pipeline:
  1. read the .mobileprovision (app id, devices / all-devices, expiry) and the
     certificate inside the .p12 (subject, expiry, SHA-1)
  2. check the .p12 certificate is one of the profile's DeveloperCertificates
  3. ask Apple's OCSP responder whether the certificate is revoked
     (a revoked certificate signs fine but iOS refuses to install/launch it)
  4. sign with zsign (embeds the profile, sets the profile's entitlements and
     signs every nested framework / dylib / appex)
  5. repack with tools/ota/repack_ipa.py so the zip carries Unix modes
  6. verify with tools/ota/verify_ipa.py

The certificate and the password never go into the repository: keep them in
C:\\Users\\<you>\\.capy\\work\\ios_sign\\ (or pass --p12/--profile/--password).

Usage:
  python tools/ios_sign/sign_ipa.py \
    --p12 C:/Users/rayan/.capy/work/ios_sign/unitedone.p12 \
    --profile C:/Users/rayan/.capy/work/ios_sign/unitedone.mobileprovision \
    --password <p12 password> \
    --ipa dist/roblox_patched.ipa --out dist/UnitedOne-signed.ipa
"""
import argparse
import os
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
WWDR_G3 = os.path.join(ROOT, "tools", "ota", "wwdrg3.pem")
OCSP_URL = "http://ocsp.apple.com/ocsp03-wwdrg3"


def run(cmd, **kw):
    print("+", " ".join(str(c) for c in cmd), flush=True)
    return subprocess.run(cmd, text=True, capture_output=True, **kw)


def openssl(args, stdin=None):
    result = subprocess.run(["openssl"] + args, input=stdin, text=True, capture_output=True)
    if result.returncode != 0:
        raise SystemExit("openssl failed: " + result.stderr.strip())
    return result.stdout


def to_wsl_path(path):
    path = os.path.abspath(path)
    drive, rest = os.path.splitdrive(path)
    if not drive:
        return path.replace("\\", "/")
    return "/mnt/" + drive[0].lower() + rest.replace("\\", "/")


def read_profile(path):
    raw = open(path, "rb").read()
    match = re.search(rb"<\?xml.*?</plist>", raw, re.S)
    if not match:
        raise SystemExit(f"{path}: no plist inside the mobileprovision")
    return plistlib.loads(match.group(0))


def p12_certificates(path, password):
    """Returns [(pem, info dict)] for the certificate(s) with a private key."""
    pem = openssl(["pkcs12", "-in", path, "-nokeys", "-clcerts", "-passin", "pass:" + password, "-legacy"])
    certs = []
    for block in re.findall(r"-----BEGIN CERTIFICATE-----.*?-----END CERTIFICATE-----", pem, re.S):
        text = openssl(["x509", "-noout", "-subject", "-dates", "-fingerprint", "-sha1"], stdin=block)
        info = {}
        for line in text.splitlines():
            if "=" in line:
                key, value = line.split("=", 1)
                info[key.strip()] = value.strip()
        certs.append((block, info))
    return certs


def check_revocation(cert_pem):
    if not os.path.exists(WWDR_G3):
        print("WARNING: tools/ota/wwdrg3.pem missing, skipping the revocation check")
        return True
    with tempfile.NamedTemporaryFile("w", suffix=".pem", delete=False) as fh:
        fh.write(cert_pem)
        cert_path = fh.name
    try:
        result = subprocess.run(
            ["openssl", "ocsp", "-issuer", WWDR_G3, "-cert", cert_path, "-url", OCSP_URL,
             "-resp_text", "-noverify"],
            text=True, capture_output=True,
        )
        text = result.stdout + result.stderr
    finally:
        os.unlink(cert_path)
    if "Cert Status: good" in text:
        print("OCSP: certificate is good (not revoked)")
        return True
    reason = re.search(r"Revocation Reason: (.+)", text)
    when = re.search(r"Revocation Time: (.+)", text)
    print("OCSP: certificate is REVOKED"
          + (f" since {when.group(1).strip()}" if when else "")
          + (f" ({reason.group(1).strip()})" if reason else ""))
    if "Cert Status: revoked" in text:
        return False
    print("OCSP: could not read the responder's answer; continuing")
    return True


def strip_plugins(ipa, out):
    """Removes Payload/*.app/PlugIns (app extensions).

    An extension needs its own embedded.mobileprovision matching its bundle
    id; an in-house profile is issued for one App ID, so the widget and the
    notification extension of Roblox cannot be signed validly with it and
    installd rejects the whole app. Roblox runs fine without them (no widget,
    no push notifications).
    """
    import zipfile
    with zipfile.ZipFile(ipa) as zin, zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as zout:
        dropped = 0
        for item in zin.infolist():
            if "/PlugIns/" in item.filename:
                dropped += 1
                continue
            zout.writestr(item, zin.read(item.filename))
    print(f"stripped PlugIns ({dropped} entries)")


def sign_with_zsign(p12, profile, password, ipa, out, zsign):
    expected = out
    if zsign:
        cmd = [zsign]
    elif shutil.which("zsign"):
        cmd = ["zsign"]
    elif os.name == "nt" and shutil.which("wsl"):
        home = subprocess.run(["wsl", "bash", "-c", "echo $HOME"], text=True,
                              capture_output=True).stdout.strip()
        cmd = ["wsl", home + "/zsign/zsign"]
        p12, profile, ipa, out = (to_wsl_path(p) for p in (p12, profile, ipa, out))
    else:
        raise SystemExit("zsign not found: put it in PATH or pass --zsign")
    result = run(cmd + ["-q", "-z", "9", "-k", p12, "-p", password, "-m", profile, "-o", out, ipa])
    sys.stdout.write(result.stdout[-2000:])
    sys.stderr.write(result.stderr[-2000:])
    if result.returncode != 0 or not os.path.exists(expected):
        raise SystemExit("zsign failed")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--ipa", default="dist/roblox_patched.ipa")
    parser.add_argument("--p12", default=os.path.expanduser("~/.capy/work/ios_sign/unitedone.p12"))
    parser.add_argument("--profile", default=os.path.expanduser("~/.capy/work/ios_sign/unitedone.mobileprovision"))
    parser.add_argument("--password", default=os.environ.get("U1_SIGN_PASSWORD", ""))
    parser.add_argument("--out", default="dist/UnitedOne-signed.ipa")
    parser.add_argument("--zsign", default=None)
    parser.add_argument("--skip-ocsp", action="store_true")
    parser.add_argument("--strip-plugins", action="store_true",
                        help="drop Payload/*.app/PlugIns (app extensions) before signing")
    args = parser.parse_args()

    if not args.password:
        raise SystemExit("pass --password or set U1_SIGN_PASSWORD")
    for path in (args.ipa, args.p12, args.profile):
        if not os.path.exists(path):
            raise SystemExit(f"missing {path}")

    profile = read_profile(args.profile)
    ent = profile.get("Entitlements", {})
    app_id = ent.get("application-identifier", "")
    print(f"profile: {profile.get('Name')}")
    print(f"  app id: {app_id}")
    print(f"  all devices: {bool(profile.get('ProvisionsAllDevices'))}  "
          f"devices: {len(profile.get('ProvisionedDevices') or [])}")
    print(f"  expires: {profile.get('ExpirationDate')}")

    certs = p12_certificates(args.p12, args.password)
    if not certs:
        raise SystemExit("no certificate found in the p12")
    cert_pem, info = certs[0]
    print("certificate:", info.get("subject"))
    print("  expires:", info.get("notAfter"))
    profile_fps = set()
    for der in profile.get("DeveloperCertificates", []):
        with tempfile.NamedTemporaryFile("wb", suffix=".der", delete=False) as fh:
            fh.write(der)
            der_path = fh.name
        try:
            fp = openssl(["x509", "-inform", "DER", "-in", der_path, "-noout", "-fingerprint", "-sha1"]).strip()
        finally:
            os.unlink(der_path)
        profile_fps.add(fp.split("=", 1)[1].strip() if "=" in fp else fp)
    cert_fp = info.get("sha1 Fingerprint", "")
    if profile_fps and cert_fp not in profile_fps:
        raise SystemExit("the p12 certificate is not one of the profile's DeveloperCertificates")
    print("certificate matches the profile: yes")

    if not args.skip_ocsp and not check_revocation(cert_pem):
        raise SystemExit("refusing to sign: Apple revoked this certificate, iOS will reject the app")

    with tempfile.TemporaryDirectory() as tmp:
        raw = os.path.join(tmp, "signed.ipa")
        source = args.ipa
        if args.strip_plugins:
            source = os.path.join(tmp, "stripped.ipa")
            strip_plugins(args.ipa, source)
        sign_with_zsign(args.p12, args.profile, args.password, source, raw, args.zsign)
        fixed = os.path.abspath(args.out)
        result = run([sys.executable, os.path.join(ROOT, "tools", "ota", "repack_ipa.py"), raw, fixed])
        sys.stdout.write(result.stdout[-400:])
        if result.returncode != 0:
            sys.stderr.write(result.stderr[-2000:])
            raise SystemExit("repack failed")
    verify = run([sys.executable, os.path.join(ROOT, "tools", "ota", "verify_ipa.py"), args.out])
    tail = [line for line in verify.stdout.splitlines() if line.strip()]
    print("\n".join(tail[-8:]))
    problems = [line.strip() for line in verify.stdout.splitlines() if line.strip().startswith("- ")]
    if problems:
        print("verification problems:")
        for line in problems:
            print(" ", line)
    print(f"signed IPA: {args.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
