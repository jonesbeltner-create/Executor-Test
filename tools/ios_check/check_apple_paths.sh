#!/usr/bin/env bash
# Compile-checks the Apple/iOS code branches of the core with g++ using the
# minimal header shims in tools/ios_check/shim_include. This is NOT an iOS
# simulator and NOT a substitute for building against the real Xcode SDK; it
# catches syntax/type errors in the __APPLE__ code paths on a non-Mac host.
set -euo pipefail
cd "$(dirname "$0")/../.."
CXX="${CXX:-g++}"
FLAGS=(-std=c++20 -Wall -Wextra -Wno-unused-parameter -fsyntax-only -D__APPLE__ -Itools/ios_check/shim_include -Iinclude)
SOURCES=(src/platform.cpp src/self_process.cpp src/process.cpp src/local_server.cpp src/json.cpp src/offsets.cpp src/game.cpp src/instance.cpp src/taskscheduler.cpp src/fflags.cpp src/signal.cpp src/luau.cpp src/bytecode.cpp src/executor/filesystem.cpp src/executor/environment.cpp src/executor/script_engine.cpp src/c_api.cpp)
echo "== Apple code paths (arm64) =="
"$CXX" "${FLAGS[@]}" "${SOURCES[@]}"
echo "ok"
echo "== Apple code paths (arm64e / pointer authentication) =="
"$CXX" "${FLAGS[@]}" -D__arm64e__ "${SOURCES[@]}"
echo "ok"
