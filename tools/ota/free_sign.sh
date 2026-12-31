#!/usr/bin/env bash
# Cable-free signing with a FREE Apple ID using isidecli (no USB, no cable).
#
#   isidecli auth login          -> logs in to your Apple ID (email + password + 2FA)
#   isidecli sign <ipa> --register-device --udid <UDID>
#                                -> registers the iPhone UDID with Apple, creates a free
#                                   development certificate + provisioning profile and
#                                   signs the IPA locally
#
# Nothing is echoed: the password is read with `read -s`. The session is stored
# in the Windows Credential Manager by isidecli.
#
# Usage: bash tools/ota/free_sign.sh [ipa] [output-ipa]
set -u
IPA="${1:-dist/patched.ipa}"
OUT="${2:-dist/patched_signed.ipa}"
export PATH="$HOME/.cargo/bin:$PATH"

echo "=== UnitedOne cable-free signing (free Apple ID via isidecli) ==="
echo "IPA to sign: $IPA"
read -rp "Apple ID email: " APPLE_ID
read -rsp "Apple ID password (hidden): " APPLE_PASSWORD
echo
export APPLE_ID APPLE_PASSWORD

echo "Logging in to Apple (a 2FA prompt will appear - enter the code shown on your iPhone)..."
if ! isidecli auth login; then
  echo "LOGIN FAILED - run the script again to retry."
  exit 1
fi
echo
echo "Login OK."
read -rp "iPhone UDID: " UDID
UDID="$(printf '%s' "$UDID" | tr -d '[:space:]')"
if [ -z "$UDID" ]; then
  echo "No UDID entered."
  exit 1
fi
echo "Signing $IPA for UDID $UDID (registers the device + creates cert/profile)..."
isidecli sign "$IPA" --register-device --udid "$UDID" --device-name "iPhone" --output "$OUT"
rc=$?
echo "isidecli sign rc=$rc"
ls -la "$OUT" 2>/dev/null || true
exit $rc
