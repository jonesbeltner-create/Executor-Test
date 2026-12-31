#!/usr/bin/env bash
# Signs an injected (unsigned) IPA with zsign using a .p12 certificate and a
# .mobileprovision profile. Run inside WSL/Linux.
#
# Usage:
#   bash tools/ota/sign_ipa.sh <cert.p12> <p12-password> <profile.mobileprovision> <in.ipa> <out.ipa> [zsign extra args...]
#
# Optional env:
#   BUNDLE_ID      change CFBundleIdentifier while signing (e.g. com.name.unitedone)
#   BUNDLE_NAME    change CFBundleDisplayName
#   ZSIGN          path to the zsign binary (default: ~/.cache/unitedone-ios/zsign/zsign)
#
# Example:
#   bash tools/ota/sign_ipa.sh ~/certs/dev.p12 'password' ~/certs/dev.mobileprovision \
#        dist/patched.ipa dist/patched_signed.ipa
set -euo pipefail

if [ "$#" -lt 5 ]; then
  sed -n '2,16p' "$0"
  exit 2
fi

P12="$1"; PASS="$2"; PROFILE="$3"; IN_IPA="$4"; OUT_IPA="$5"; shift 5
ZSIGN="${ZSIGN:-$HOME/.cache/unitedone-ios/zsign/zsign}"

if [ ! -x "$ZSIGN" ]; then
  echo "zsign not found at $ZSIGN (download zsign-linux-x86_64.tar.gz from github.com/zhlynn/zsign/releases into ~/.cache/unitedone-ios/zsign/)" >&2
  exit 1
fi
for f in "$P12" "$PROFILE" "$IN_IPA"; do
  if [ ! -f "$f" ]; then echo "missing file: $f" >&2; exit 1; fi
done

ARGS=(-k "$P12" -p "$PASS" -m "$PROFILE" -o "$OUT_IPA")
[ -n "${BUNDLE_ID:-}" ] && ARGS+=(-b "$BUNDLE_ID")
[ -n "${BUNDLE_NAME:-}" ] && ARGS+=(-n "$BUNDLE_NAME")

echo "== zsign: signing $IN_IPA -> $OUT_IPA"
"$ZSIGN" "${ARGS[@]}" "$@" "$IN_IPA"
if [ ! -f "$OUT_IPA" ]; then echo "zsign did not produce $OUT_IPA" >&2; exit 1; fi

python3 - "$OUT_IPA" <<'PY'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
names = z.namelist()
app = next(n.split('/')[1] for n in names if n.startswith('Payload/') and n.endswith('.app/'))
sig = [n for n in names if n.endswith('_CodeSignature/CodeResources')]
prov = [n for n in names if n.endswith('embedded.mobileprovision')]
print(f"signed ipa: {sys.argv[1]} ({len(names)} entries)")
print(f"  app: {app}")
print(f"  CodeResources: {'yes' if sig else 'NO'}")
print(f"  embedded.mobileprovision: {'yes' if prov else 'NO'}")
PY
echo "== signed: $OUT_IPA"
