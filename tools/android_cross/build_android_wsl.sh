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
# Usage: bash tools/android_cross/build_android_wsl.sh [--clean]
set -euo pipefail

cd "$(dirname "$0")/../.."
REPO="$PWD"
TOOLS="${U1_ANDROID_TOOLS:-$HOME/android-tools}"
NDK="$TOOLS/android-ndk-r27c"
CXX="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang++"
OBJ="$REPO/.scratch/android/obj"

if [ ! -x "$CXX" ]; then
  echo "NDK clang++ not found at $CXX (set U1_ANDROID_TOOLS)" >&2
  exit 1
fi

if [ "${1:-}" = "--clean" ]; then
  rm -rf "$OBJ" "$REPO/dist/libUnitedOne.so"
fi

mkdir -p "$OBJ" "$REPO/dist"

FLAGS=(-target aarch64-linux-android24 -std=c++20 -O2 -fPIC -DUNITEDONE_BUILD_SHARED \
  -fvisibility=hidden -I"$REPO/include" -I"$REPO/android" -Wall -Wextra -Wno-unused-parameter)
LUAU_INC=(-I"$REPO/third_party/luau/Common/include" -I"$REPO/third_party/luau/Ast/include" \
  -I"$REPO/third_party/luau/Bytecode/include" -I"$REPO/third_party/luau/Compiler/include")

echo "== Compiling C++ sources (Android arm64)"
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
"$CXX" -target aarch64-linux-android24 -shared -fuse-ld=lld -static-libstdc++ \
  -o "$REPO/dist/libUnitedOne.so" "$OBJ"/*.o -llog -landroid
file "$REPO/dist/libUnitedOne.so"
ls -la "$REPO/dist/libUnitedOne.so"

echo "== Native library built: $REPO/dist/libUnitedOne.so"
echo "Next (on the host with the JDK): python tools/android_cross/build_android_java.py"
