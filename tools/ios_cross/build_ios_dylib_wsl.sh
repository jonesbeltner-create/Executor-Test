#!/usr/bin/env bash
# Cross-builds dist/libUnitedOne.dylib (Mach-O arm64, iOS 15+) on Linux/WSL
# without a Mac or Xcode:
#   * clang-18 + ld64.lld from Ubuntu packages (downloaded with apt-get download
#     and extracted into a cache dir, no root/sudo needed)
#   * theos iPhoneOS 16.5 SDK (headers + .tbd stubs) from github.com/theos/sdks
#
# Usage:
#   bash tools/ios_cross/build_ios_dylib_wsl.sh [--clean]
#
# Env:
#   U1_IOS_CACHE   cache directory (default: $HOME/.cache/unitedone-ios)
#
# Output:
#   dist/libUnitedOne.dylib
set -euo pipefail

cd "$(dirname "$0")/../.."
REPO="$PWD"
CACHE="${U1_IOS_CACHE:-$HOME/.cache/unitedone-ios}"
SDK_VERSION="16.5"
SDK_URL="https://github.com/theos/sdks/releases/download/master-146e41f/iPhoneOS${SDK_VERSION}.sdk.tar.xz"
DEBS=(clang-18 lld-18 libclang-cpp18 libllvm18 libclang-common-18-dev libzstd1 libedit2 libxml2 libffi8 libncursesw6 libtinfo6 llvm-18)

if [ "${1:-}" = "--clean" ]; then
  rm -rf "$CACHE/obj" "$REPO/dist/libUnitedOne.dylib"
fi

if ! command -v apt-get >/dev/null 2>&1; then
  echo "This script needs apt-get (Ubuntu/Debian/WSL). On other distros install clang-18 + lld-18 manually." >&2
  exit 1
fi

mkdir -p "$CACHE/debs" "$CACHE/llvmroot" "$CACHE/sdk" "$CACHE/bin" "$CACHE/obj" "$REPO/dist"

echo "== Fetching toolchain packages into $CACHE/debs"
cd "$CACHE/debs"
for pkg in "${DEBS[@]}"; do
  if ls "${pkg}"_*.deb >/dev/null 2>&1; then continue; fi
  if ! apt-get download "$pkg" >/dev/null 2>&1; then
    case "$pkg" in
      clang-18|lld-18|libclang-cpp18|libllvm18|libclang-common-18-dev)
        echo "ERROR: could not download required package $pkg" >&2
        exit 1;;
      *)
        echo "  (optional package $pkg not available, skipping)";;
    esac
  fi
done

if [ ! -x "$CACHE/llvmroot/usr/bin/clang++-18" ] || [ ! -x "$CACHE/llvmroot/usr/bin/ld64.lld-18" ]; then
  echo "== Extracting .deb packages"
  for deb in *.deb; do dpkg-deb -x "$deb" "$CACHE/llvmroot"; done
fi

if [ ! -f "$CACHE/llvmroot/usr/lib/llvm-18/lib/clang/18/include/stdarg.h" ]; then
  echo "ERROR: clang builtin headers missing (need libclang-common-18-dev)" >&2
  exit 1
fi

echo "== Fetching iPhoneOS ${SDK_VERSION} SDK"
if [ ! -d "$CACHE/sdk/iPhoneOS${SDK_VERSION}.sdk" ]; then
  cd "$CACHE/sdk"
  [ -f "iPhoneOS${SDK_VERSION}.sdk.tar.xz" ] || curl -sL -m 300 -o "iPhoneOS${SDK_VERSION}.sdk.tar.xz" "$SDK_URL"
  tar xf "iPhoneOS${SDK_VERSION}.sdk.tar.xz" -C "$CACHE/sdk"
fi
SDK="$CACHE/sdk/iPhoneOS${SDK_VERSION}.sdk"
ROOT="$CACHE/llvmroot"
RES="$ROOT/usr/lib/llvm-18/lib/clang/18"
CC="$ROOT/usr/bin/clang++-18"
export LD_LIBRARY_PATH="$ROOT/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

ln -sf "$ROOT/usr/bin/ld64.lld-18" "$CACHE/bin/ld64.lld"
export PATH="$CACHE/bin:$PATH"

# Build id baked into the dylib (U1_BUILD_ID): the overlay compares it with
# version.json on the install page and offers an in-place update when they
# differ. publish_all.py writes the same id into version.json and the page.
BUILD_ID="$(date -u +%Y%m%d%H%M)-$(git -C "$REPO" rev-parse --short HEAD 2>/dev/null || echo local)"
if [ -n "$(git -C "$REPO" status --porcelain --untracked-files=no 2>/dev/null | head -1)" ]; then
  BUILD_ID="${BUILD_ID}-dirty"
fi

FLAGS=(-target arm64-apple-ios15.0 -isysroot "$SDK" -resource-dir "$RES" -stdlib=libc++ \
  -std=c++20 -O2 -fPIC -DUNITEDONE_BUILD_SHARED -fvisibility=hidden \
  -DU1_BUILD_ID="\"$BUILD_ID\"" \
  -I"$REPO/include" -I"$REPO/ios" -Wall -Wextra -Wno-unused-parameter)

cd "$REPO"
rm -f "$CACHE"/obj/*.o
echo "== Compiling C++ sources"
LUAU_INC=(-I"$REPO/third_party/luau/Common/include" -I"$REPO/third_party/luau/Ast/include" \
  -I"$REPO/third_party/luau/Bytecode/include" -I"$REPO/third_party/luau/Compiler/include")
for f in src/*.cpp src/executor/*.cpp; do
  "$CC" "${FLAGS[@]}" "${LUAU_INC[@]}" -c "$f" -o "$CACHE/obj/$(echo "$f" | tr '/' '_').o"
done
echo "== Compiling vendored Luau compiler"
for f in third_party/luau/Common/src/*.cpp third_party/luau/Ast/src/*.cpp \
  third_party/luau/Bytecode/src/*.cpp third_party/luau/Compiler/src/*.cpp; do
  "$CC" "${FLAGS[@]}" "${LUAU_INC[@]}" -w -c "$f" -o "$CACHE/obj/$(echo "$f" | tr '/' '_').o"
done
echo "== Compiling Objective-C++ bridge"
for f in ios/UnitedOne.mm ios/UnitedOneBootstrap.mm ios/UnitedOneUI.mm; do
  "$CC" "${FLAGS[@]}" -fobjc-arc -c "$f" -o "$CACHE/obj/$(echo "$f" | tr '/' '_').o"
done

echo "== Linking dist/libUnitedOne.dylib"
"$CC" -target arm64-apple-ios15.0 -isysroot "$SDK" -resource-dir "$RES" -stdlib=libc++ \
  -dynamiclib -fuse-ld=lld -o "$REPO/dist/libUnitedOne.dylib" "$CACHE"/obj/*.o \
  -L"$SDK/usr/lib" -lc++ -lSystem -framework Foundation -framework UIKit \
  -framework CoreGraphics -framework QuartzCore \
  -install_name @executable_path/libUnitedOne.dylib

file "$REPO/dist/libUnitedOne.dylib"
ls -la "$REPO/dist/libUnitedOne.dylib"
printf '%s\n' "$BUILD_ID" > "$REPO/dist/libUnitedOne.build.txt"
echo "Build id: $BUILD_ID"
echo "Built: $REPO/dist/libUnitedOne.dylib"
