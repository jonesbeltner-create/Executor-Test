#!/usr/bin/env bash
# Full unattended pipeline: inject dist/libUnitedOne.dylib into a decrypted
# Roblox IPA, sign it with a free Apple developer certificate (isidecli for the
# provisioning profile, rcodesign for SHA-256 CodeDirectories), repack, verify
# and install on a USB-connected iPhone.
#
# Required environment:
#   P12_FILE, P12_PASSWORD   signing certificate + password (never commit these)
#   SRC_IPA                  decrypted Roblox IPA (WSL path when using WSL python)
# Optional:
#   IOS_UDID      device UDID (default 00008160-00113DCA1021400A)
#   DYLIB         default dist/libUnitedOne.dylib
#   WORK          extraction dir, default .scratch/rb2 (keep it relative: Windows
#                 Python cannot resolve MSYS /c/... paths)
#   ENTITLEMENTS  default .scratch/roblox_work/entitlements.plist
#   OUT_IPA       default dist/roblox_rcodesign.ipa
#   SKIP_INSTALL  1 = stop after verify
set -euo pipefail

cd "$(dirname "$0")/../.."
export PATH="$HOME/.cargo/bin:/c/Users/rayan/.cargo/bin:$PATH"

: "${P12_FILE:?set P12_FILE to the signing certificate .p12}"
: "${P12_PASSWORD:?set P12_PASSWORD to the .p12 password}"
: "${SRC_IPA:?set SRC_IPA to the decrypted Roblox IPA}"
UDID="${IOS_UDID:-00008160-00113DCA1021400A}"
DYLIB="${DYLIB:-dist/libUnitedOne.dylib}"
WORK="${WORK:-.scratch/rb2}"
ENTITLEMENTS="${ENTITLEMENTS:-.scratch/roblox_work/entitlements.plist}"
OUT_IPA="${OUT_IPA:-dist/roblox_rcodesign.ipa}"
SKIP_INSTALL="${SKIP_INSTALL:-0}"

step() { echo; echo "=== $* ==="; }

step "1/8 patch IPA with $DYLIB"
wsl python3 tools/patch_ipa.py --ipa "$SRC_IPA" --dylib "$DYLIB" --out dist/roblox_patched.ipa

step "2/8 isidecli sign"
isidecli sign dist/roblox_patched.ipa -x reuse-main -u "$UDID" -o dist/roblox_isidecli.ipa

step "3/8 extract signed IPA"
python - "$WORK" <<'PY'
import os, shutil, sys, zipfile
work = sys.argv[1]
shutil.rmtree(work, ignore_errors=True)
os.makedirs(work, exist_ok=True)
with zipfile.ZipFile("dist/roblox_isidecli.ipa") as z:
    z.extractall(work)
print("extracted", len(os.listdir(os.path.join(work, "Payload"))), "payload entries")
PY

step "4/8 bump minimum iOS version to 13.0"
python tools/ios_cross/patch_minos.py "$WORK"

step "5/8 copy entitlements"
cp "$ENTITLEMENTS" "$WORK/entitlements.plist"

step "6/8 rcodesign sign bundle"
(
  cd "$WORK"
  rcodesign sign --p12-file "$P12_FILE" --p12-password "$P12_PASSWORD" \
    --digest main:sha256 \
    --entitlements-xml-file entitlements.plist \
    --entitlements-xml-file "PlugIns/RBWidgetExtension.appex:entitlements.plist" \
    --entitlements-xml-file "PlugIns/RBNotificationServiceExtension.appex:entitlements.plist" \
    Payload/Roblox.app
)

step "7/8 zip + repack IPA"
python - "$WORK" dist/roblox_rcodesign_raw.ipa <<'PY'
import os, sys, zipfile
work, out = sys.argv[1], sys.argv[2]
tmp = out + ".tmp"
with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as z:
    for dirpath, dirnames, filenames in os.walk(work):
        dirnames.sort()
        rel_dir = os.path.relpath(dirpath, work)
        if rel_dir == ".":
            dirnames[:] = [d for d in dirnames if d != "META-INF"]
        for name in sorted(filenames):
            full = os.path.join(dirpath, name)
            rel = os.path.relpath(full, work).replace(os.sep, "/")
            if rel == "entitlements.plist":
                continue
            z.write(full, rel, zipfile.ZIP_STORED if rel.endswith((".dylib", ".car")) else zipfile.ZIP_DEFLATED)
os.replace(tmp, out)
print("wrote", out, os.path.getsize(out))
PY
python tools/ota/repack_ipa.py dist/roblox_rcodesign_raw.ipa "$OUT_IPA"

step "8/8 verify + install"
python tools/ota/verify_ipa.py "$OUT_IPA" --udid "$UDID"
if [ "$SKIP_INSTALL" = "1" ]; then
  echo "SKIP_INSTALL=1: not installing"
else
  isidecli device install "$OUT_IPA"
fi
echo
echo "PIPELINE OK: $OUT_IPA"
