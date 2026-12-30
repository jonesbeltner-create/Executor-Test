#!/usr/bin/env bash
# Builds a universal (arm64 + x86_64) iOS Simulator test app that loads
# libUnitedOne.dylib, waits for the delayed bootstrap, then calls the local
# console (GET /status and GET /) and prints the result on screen.
#
# The .app zip can be uploaded to https://appetize.io (cloud iOS Simulator).
#
# Usage:
#   bash tools/ios_sim_test/build_sim_test_wsl.sh
#
# Output:
#   dist/UnitedOneSimTest.app.zip
#
# Reuses the clang-18 / ld64.lld toolchain cached by
# tools/ios_cross/build_ios_dylib_wsl.sh ($U1_IOS_CACHE, default
# $HOME/.cache/unitedone-ios) and clones the iPhoneSimulator 14.5 SDK
# (wimal-build/iPhoneSimulator.sdk, ~123 MB) into the cache.
set -euo pipefail

cd "$(dirname "$0")/../.."
REPO="$PWD"
CACHE="${U1_IOS_CACHE:-$HOME/.cache/unitedone-ios}"
SIM_SDK="$CACHE/sim/iPhoneSimulator.sdk"
ROOT="$CACHE/llvmroot"
RES="$ROOT/usr/lib/llvm-18/lib/clang/18"
CC="$ROOT/usr/bin/clang++-18"
LIPO="$ROOT/usr/lib/llvm-18/bin/llvm-lipo"
OUT="$CACHE/simbuild"

if [ ! -x "$CC" ] || [ ! -x "$LIPO" ]; then
  echo "== Toolchain not cached yet; running tools/ios_cross/build_ios_dylib_wsl.sh first"
  bash tools/ios_cross/build_ios_dylib_wsl.sh >/dev/null
fi

if [ ! -d "$SIM_SDK" ]; then
  echo "== Cloning iPhoneSimulator 14.5 SDK into $SIM_SDK"
  mkdir -p "$CACHE/sim"
  git clone --depth 1 https://github.com/wimal-build/iPhoneSimulator.sdk.git "$SIM_SDK" 2>&1 | tail -1
fi

export LD_LIBRARY_PATH="$ROOT/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
mkdir -p "$OUT" "$REPO/dist"
rm -rf "$OUT/obj-arm64" "$OUT/obj-x86_64" "$OUT/UnitedOneSimTest.app"

for ARCH in arm64 x86_64; do
  TARGET="$ARCH-apple-ios14.5-simulator"
  FLAGS=(-target "$TARGET" -isysroot "$SIM_SDK" -resource-dir "$RES" -stdlib=libc++ \
    -std=c++20 -O2 -fPIC -DUNITEDONE_BUILD_SHARED -fvisibility=hidden \
    -I"$REPO/include" -I"$REPO/ios" -Wno-unused-parameter)
  mkdir -p "$OUT/obj-$ARCH"
  echo "== Compiling simulator dylib ($ARCH)"
  for f in src/*.cpp src/executor/*.cpp; do
    "$CC" "${FLAGS[@]}" -c "$f" -o "$OUT/obj-$ARCH/$(echo "$f" | tr '/' '_').o"
  done
  for f in ios/*.mm; do
    "$CC" "${FLAGS[@]}" -fobjc-arc -c "$f" -o "$OUT/obj-$ARCH/$(echo "$f" | tr '/' '_').o"
  done
  "$CC" -target "$TARGET" -isysroot "$SIM_SDK" -resource-dir "$RES" -stdlib=libc++ \
    -dynamiclib -fuse-ld=lld -o "$OUT/libUnitedOne-$ARCH.dylib" "$OUT/obj-$ARCH"/*.o \
    -L"$SIM_SDK/usr/lib" -lc++ -lSystem -framework Foundation \
    -install_name @rpath/libUnitedOne.dylib
  mkdir -p "$OUT/link-$ARCH"
  cp "$OUT/libUnitedOne-$ARCH.dylib" "$OUT/link-$ARCH/libUnitedOne.dylib"

  echo "== Compiling simulator test app ($ARCH)"
  "$CC" -target "$TARGET" -isysroot "$SIM_SDK" -resource-dir "$RES" -stdlib=libc++ \
    -std=c++20 -fobjc-arc -O2 -c tools/ios_sim_test/UnitedOneSimTest/main.mm \
    -o "$OUT/main-$ARCH.o"
  "$CC" -target "$TARGET" -isysroot "$SIM_SDK" -resource-dir "$RES" -stdlib=libc++ \
    -fuse-ld=lld -o "$OUT/UnitedOneSimTest-$ARCH" "$OUT/main-$ARCH.o" \
    -L"$OUT/link-$ARCH" -lUnitedOne -Wl,-rpath,@executable_path -framework UIKit -framework Foundation \
    -L"$SIM_SDK/usr/lib" -lSystem -lc++
done

APP="$OUT/UnitedOneSimTest.app"
mkdir -p "$APP"
"$LIPO" -create "$OUT/libUnitedOne-arm64.dylib" "$OUT/libUnitedOne-x86_64.dylib" \
  -output "$APP/libUnitedOne.dylib"
"$LIPO" -create "$OUT/UnitedOneSimTest-arm64" "$OUT/UnitedOneSimTest-x86_64" \
  -output "$APP/UnitedOneSimTest"
cp tools/ios_sim_test/UnitedOneSimTest/Info.plist "$APP/Info.plist"

python3 - "$OUT" "$REPO/dist/UnitedOneSimTest.app.zip" <<'PY'
import os, sys, zipfile
out, dest = sys.argv[1], sys.argv[2]
src = os.path.join(out, "UnitedOneSimTest.app")
with zipfile.ZipFile(dest, "w", zipfile.ZIP_DEFLATED) as z:
    for root, _dirs, files in os.walk(src):
        for f in files:
            p = os.path.join(root, f)
            z.write(p, arcname=os.path.relpath(p, out))
print("wrote", dest, os.path.getsize(dest), "bytes")
PY
file "$APP/UnitedOneSimTest" "$APP/libUnitedOne.dylib"
