#!/usr/bin/env bash
# Builds dist/test_app.ipa: a standalone arm64 iPhoneOS test app that does NOT
# link libUnitedOne.dylib. tools/patch_ipa.py injects the dylib into
# Frameworks/ and adds LC_LOAD_DYLIB, so installing the patched IPA proves the
# dylib loads inside a real iOS app.
#
# Usage: bash tools/ios_device_test/build_device_test_wsl.sh
# Output: dist/test_app.ipa
set -euo pipefail

cd "$(dirname "$0")/../.."
REPO="$PWD"
CACHE="${U1_IOS_CACHE:-$HOME/.cache/unitedone-ios}"
SDK="$CACHE/sdk/iPhoneOS16.5.sdk"
ROOT="$CACHE/llvmroot"
RES="$ROOT/usr/lib/llvm-18/lib/clang/18"
CC="$ROOT/usr/bin/clang++-18"
OUT="$CACHE/devicebuild"
APP="$OUT/UnitedOneDeviceTest.app"

if [ ! -x "$CC" ] || [ ! -d "$SDK" ]; then
  echo "== Toolchain/SDK not cached yet; running tools/ios_cross/build_ios_dylib_wsl.sh first"
  bash tools/ios_cross/build_ios_dylib_wsl.sh >/dev/null
fi

export LD_LIBRARY_PATH="$ROOT/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
mkdir -p "$CACHE/bin" "$OUT" "$REPO/dist"
ln -sf "$ROOT/usr/bin/ld64.lld-18" "$CACHE/bin/ld64.lld"
export PATH="$CACHE/bin:$PATH"

FLAGS=(-target arm64-apple-ios15.0 -isysroot "$SDK" -resource-dir "$RES" -stdlib=libc++ \
  -fobjc-arc -O2 -Wno-unused-parameter)

rm -rf "$APP"
mkdir -p "$APP"
echo "== Compiling device test app (arm64, iPhoneOS 15.0+)"
"$CC" "${FLAGS[@]}" -fuse-ld=lld -o "$APP/UnitedOneDeviceTest" \
  tools/ios_device_test/UnitedOneDeviceTest/main.mm \
  -framework UIKit -framework Foundation -L"$SDK/usr/lib" -lSystem -lc++
cp tools/ios_device_test/UnitedOneDeviceTest/Info.plist "$APP/Info.plist"

echo "== Packaging dist/test_app.ipa"
python3 - "$OUT" "$REPO/dist/test_app.ipa" <<'PY'
import os, sys, zipfile
out, dest = sys.argv[1], sys.argv[2]
app = os.path.join(out, "UnitedOneDeviceTest.app")
with zipfile.ZipFile(dest, "w", zipfile.ZIP_DEFLATED) as z:
    for root, _dirs, files in os.walk(app):
        for f in files:
            p = os.path.join(root, f)
            arc = os.path.join("Payload", "UnitedOneDeviceTest.app", os.path.relpath(p, app))
            info = zipfile.ZipInfo(arc)
            info.external_attr = (0o755 if os.access(p, os.X_OK) else 0o644) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            with open(p, "rb") as fh:
                z.writestr(info, fh.read())
print("wrote", dest, os.path.getsize(dest), "bytes")
PY
ls -l "$REPO/dist/test_app.ipa"
