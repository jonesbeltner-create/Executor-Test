# Cross-building `libUnitedOne.dylib` on Linux/WSL (no Mac, no Xcode)

`build_ios_dylib_wsl.sh` produces the real arm64 iOS `libUnitedOne.dylib`
(Mach-O 64-bit dynamically linked shared library, `LC_BUILD_VERSION`
platform iOS, minos 15.0) on a Linux or WSL host:

- **Compiler/linker:** `clang-18` and `ld64.lld-18` from Ubuntu packages,
  downloaded with `apt-get download` and extracted into a cache directory
  (`~/.cache/unitedone-ios`). No `sudo` is required.
- **SDK:** [theos/sdks](https://github.com/theos/sdks) `iPhoneOS16.5.sdk`
  (headers + `.tbd` stubs, BSD-licensed packaging of the open SDK stubs).
- **Build:** all `src/*.cpp`, `src/executor/*.cpp`, `ios/UnitedOne.mm`,
  `ios/UnitedOneBootstrap.mm` with `-fobjc-arc`, linked against
  `libSystem.B`, `libc++.1`, `Foundation` (and `libobjc` via Foundation).

## Usage

```bash
wsl bash tools/ios_cross/build_ios_dylib_wsl.sh
# -> dist/libUnitedOne.dylib
```

Add `--clean` to force recompiling every object. Set `U1_IOS_CACHE` to move
the toolchain/SDK cache.

## Verify the output

```bash
file dist/libUnitedOne.dylib
# dist/libUnitedOne.dylib: Mach-O 64-bit arm64 dynamically linked shared library
```

With LLVM tools extracted by the script:

```bash
LLVM="$HOME/.cache/unitedone-ios/llvmroot/usr/lib/llvm-18/bin"
LD_LIBRARY_PATH="$HOME/.cache/unitedone-ios/llvmroot/usr/lib/x86_64-linux-gnu" \
  "$LLVM/llvm-otool" -l dist/libUnitedOne.dylib | grep -A4 LC_BUILD_VERSION
# platform 2 (iOS), minos 15.0
LD_LIBRARY_PATH="$HOME/.cache/unitedone-ios/llvmroot/usr/lib/x86_64-linux-gnu" \
  "$LLVM/llvm-nm" --defined-only --extern-only dist/libUnitedOne.dylib | grep " T _u1_" | head
# u1_create, u1_attach_self, u1_execute, ... (47 exported C ABI functions)
```

## Notes

- The dylib is **unsigned**; ESign, Feather, Sideloadly and TrollStore sign it
  during install.
- This build uses the same sources and CMake targets as the macOS Xcode build
  in `.github/workflows/build-ios-dylib.yml`, so the two produce equivalent
  binaries. The Xcode build additionally lets the linker auto-link any
  frameworks CMake lists; the cross build links `Foundation` explicitly.
- The dylib has only been **statically verified** here (Mach-O headers,
  platform, exports, load commands). It has not been run on an iOS device in
  this environment — device testing follows `docs/IOS_TESTING.md`.

## Full pipeline: inject, sign, install

`repack_sign_install.sh` runs the whole chain unattended on a Windows host with
WSL + Git Bash:

1. `tools/patch_ipa.py` injects `dist/libUnitedOne.dylib` into the decrypted
   Roblox IPA (adds the `LC_LOAD_DYLIB` command and re-signs nothing).
2. `isidecli sign` embeds the free-profile provisioning profile.
3. The bundle is extracted, `tools/ios_cross/patch_minos.py` raises every
   Mach-O slice's minimum iOS version to 13.0 (needed so `rcodesign` emits
   SHA-256 CodeDirectories for all nested code).
4. `rcodesign sign --digest main:sha256` signs the app and its extensions.
5. The IPA is repacked, checked with `tools/ota/verify_ipa.py`, and installed
   with `isidecli device install`.

```bash
P12_FILE="C:/path/cert.p12" P12_PASSWORD="..." \
SRC_IPA="/mnt/c/Users/you/Downloads/roblox.ipa" \
bash tools/ios_cross/repack_sign_install.sh
```

Certificates and passwords are only read from the environment; nothing secret
is stored in the repository. Set `SKIP_INSTALL=1` to stop after verification.
