#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
cmake -S . -B build-wsl -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build build-wsl
./build-wsl/unitedone_tests
