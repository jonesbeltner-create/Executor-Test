#!/usr/bin/env bash
# Cross-builds the Android artifacts on Linux/WSL without Android Studio:
#   dist/libUnitedOne.so        arm64-v8a native library (NDK r27 clang++, static libc++)
# The Java overlay dex is built separately on the host JDK:
#   python tools/android_cross/build_android_java.py  -> dist/unitedone-classes.dex
#
# Toolchain cache layout (override with U1_ANDROID_TOOLS):
#   $U1_ANDROID_TOOLS/android-ndk-r27c/   (NDK r27c, aarch64-linux-android24-clang++)
# The Java dex step needs the host JDK plus .scratch/android/{android.jar,d8.jar}
# (build-tools r35 d8.jar and platform android-35 android.jar), see build_android_java.py.
#
# Usage: bash tools/android_cross/build_android_wsl.sh [--abi arm64|x86_64] [--clean]
#   arm64  -> dist/libUnitedOne.so        (arm64-v8a, phones)
#   x86_64 -> dist/libUnitedOne-x86_64.so (x86_64 emulators)
set -euo pipefail

cd "$(dirname "$0")/../.."
REPO="$PWD"
TOOLS="${U1_ANDROID_TOOLS:-$HOME/android-tools}"
NDK="$TOOLS/android-ndk-r27c"
ABI="arm64"
CLEAN=0
while [ $# -gt 0 ]; do
  case "$1" in
    --abi) ABI="${2:-arm64}"; shift 2 ;;
    --clean) CLEAN=1; shift ;;
    *) echo "unknown option: $1" >&2; exit 1 ;;
  esac
done
case "$ABI" in
  arm64|arm64-v8a) TRIPLE="aarch64-linux-android24"; SUFFIX="" ;;
  x86_64) TRIPLE="x86_64-linux-android24"; SUFFIX="-x86_64" ;;
  *) echo "unsupported ABI: $ABI (use arm64 or x86_64)" >&2; exit 1 ;;
esac
CXX="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/${TRIPLE}-clang++"
OBJ="$REPO/.scratch/android/obj$SUFFIX"
OUT="$REPO/dist/libUnitedOne$SUFFIX.so"

if [ ! -x "$CXX" ]; then
  echo "NDK clang++ not found at $CXX (set U1_ANDROID_TOOLS)" >&2
  exit 1
fi

if [ "$CLEAN" = "1" ]; then
  rm -rf "$OBJ" "$OUT"
fi

mkdir -p "$OBJ" "$REPO/dist"

FLAGS=(-target "$TRIPLE" -std=c++20 -O2 -fPIC -DUNITEDONE_BUILD_SHARED \
  -fvisibility=hidden -I"$REPO/include" -I"$REPO/android" -Wall -Wextra -Wno-unused-parameter)
LUAU_INC=(-I"$REPO/third_party/luau/Common/include" -I"$REPO/third_party/luau/Ast/include" \
  -I"$REPO/third_party/luau/Bytecode/include" -I"$REPO/third_party/luau/Compiler/include")

echo "== Compiling C++ sources (Android $ABI)"
for f in src/*.cpp src/executor/*.cpp; do
  "$CXX" "${FLAGS[@]}" "${LUAU_INC[@]}" -c "$f" -o "$OBJ/$(echo "$f" | tr '/' '_').o"
done

echo "== Compiling vendored Luau compiler"
for f in third_party/luau/Common/src/*.cpp third_party/luau/Ast/src/*.cpp \
  third_party/luau/Bytecode/src/*.cpp third_party/luau/Compiler/src/*.cpp; do
  "$CXX" "${FLAGS[@]}" "${LUAU_INC[@]}" -w -c "$f" -o "$OBJ/$(echo "$f" | tr '/' '_').o"
done

echo "== Compiling Android platform layer and bootstrap"
for f in android/UnitedOneAndroid.cpp android/UnitedOneBootstrap.cpp android/jni_bridge.cpp; do
  "$CXX" "${FLAGS[@]}" -c "$f" -o "$OBJ/$(echo "$f" | tr '/' '_').o"
done

echo "== Linking dist/libUnitedOne.so"
"$CXX" -target "$TRIPLE" -shared -fuse-ld=lld -static-libstdc++ \
  -o "$OUT" "$OBJ"/*.o -llog -landroid
file "$OUT"
ls -la "$OUT"

echo "== Native library built: $OUT"
echo "Next (on the host with the JDK): python tools/android_cross/build_android_java.py"
