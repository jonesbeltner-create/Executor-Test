# UnitedOne on Android — build, release and status

Android is the second target of the same backend (`src/`, `include/`): the iOS
UI/Foundation layer (`ios/UnitedOneUI.mm`, `ios/UnitedOneBootstrap.mm`,
`ios/UnitedOne.mm`) is mirrored by `android/UnitedOneOverlay.java`,
`android/UnitedOneBootstrap.cpp`, `android/UnitedOneAndroid.cpp` and
`android/UnitedOneBridge.java`, which implement the same `u1_platform_*`
hooks through JNI instead of UIKit/Foundation.

## Layout

| File | Role |
|---|---|
| `android/UnitedOneAndroid.cpp` | `u1_platform_*` hooks (clipboard, HTTP, console, messagebox, custom assets, Drawing, WebSocket) calling `com.unitedone.UnitedOneBridge` via JNI; `u1_android_start`, data-dir/log helpers; JNI entry points used by the overlay |
| `android/UnitedOneBootstrap.cpp` | `__attribute__((constructor))` thread: waits for ART, resolves the bridge, calls `UnitedOneBridge.onNativeLoaded()`, seeds offsets from assets, starts the console server (port 38470, token `unitedone`) and the teleport queue |
| `android/UnitedOneBridge.java` | Java side of the bridge: context/activity discovery, offsets seeding, clipboard, message box, HTTP (`HttpURLConnection`), Drawing forwarding, minimal WebSocket client, native method declarations |
| `android/UnitedOneOverlay.java` | Native Android overlay mirroring the iOS UI: draggable `U1` button, Home/Scripts/Hub/Console/Settings tabs, editor, ScriptBlox + RScripts hub, console tail, Drawing surface |
| `android/jni_bridge.cpp` | Existing C ABI → JNI binding (`com.unitedone.core.UnitedOneNative`) |
| `src/executor/script_engine.cpp` | Shared C++ side; hooks are named `u1_platform_*` and compiled for `__APPLE__` **and** `__ANDROID__` |

## Build pipeline (no Android Studio)

Toolchain used (all under WSL `~/android-tools/`, not in the repo):

- NDK r27c (`android-ndk-r27c/`) — `aarch64-linux-android24-clang++`
- build-tools r35: `zipalign`, `d8.jar`, `apksigner.jar`
- platform android-35 `android.jar`
- Host JDK (`javac`/`java`) for the Java step
- WSL `python3` + `lief` for the ELF patch step

Steps:

```bash
# 1. native library -> dist/libUnitedOne.so (arm64-v8a, static libc++)
wsl bash tools/android_cross/build_android_wsl.sh

# 2. overlay + bridge dex -> dist/unitedone-classes.dex (host JDK, --release 11 + d8)
python tools/android_cross/build_android_java.py

# 3. patch Roblox APK -> dist/UnitedOne-android-unsigned.apk (WSL + LIEF)
wsl python3 tools/patch_apk.py \
  --apk .scratch/android/roblox_latest.apk \
  --lib dist/libUnitedOne.so \
  --dex dist/unitedone-classes.dex \
  [--offsets data/offsets_android_2_751_1608.json] \
  --out dist/UnitedOne-android-unsigned.apk

# 4. zipalign + apksigner -> dist/UnitedOne-android.apk
python tools/sign_apk.py --apk dist/UnitedOne-android-unsigned.apk --out dist/UnitedOne-android.apk
```

`tools/patch_apk.py` keeps only `arm64-v8a`, strips the old signatures, adds a
`DT_NEEDED libUnitedOne.so` entry to `lib/arm64-v8a/libroblox.so`, adds
`lib/arm64-v8a/libUnitedOne.so` (stored uncompressed), `classes4.dex` and
optionally `assets/unitedone_offsets.json`.

`tools/sign_apk.py` aligns with `zipalign -p 4` (uncompressed `.so` pages stay
4 KiB aligned for `extractNativeLibs=false`), signs v1/v2/v3 with the keystore
`dist/unitedone-android.keystore` (alias `unitedone`, store/key password
`unitedone` — **keep this keystore: Android only accepts updates signed with the
same key**), and runs `apksigner verify --verbose --print-certs`.

The APK keeps Roblox's package name (`com.roblox.client`), so installing it
replaces the Play Store Roblox app on the device (uninstall the official app or
expect the "update" prompt); the Roblox account login is the normal one.

## What is verified (2027-01-01, this machine)

- `dist/libUnitedOne.so`: ELF 64-bit LSB shared object, ARM aarch64, 3,557,152
  bytes, links with `-static-libstdc++`; exports `Java_com_unitedone_UnitedOneBridge_*`
  and `Java_com_unitedone_core_UnitedOneNative_*`.
- `dist/unitedone-classes.dex`: 56,180 bytes, 52 classes, `dex\n` magic.
- `dist/UnitedOne-android.apk`: 170,223,106 bytes; apksigner: **Verifies**,
  v2 + v3 schemes; `zipalign -c -p 4`: **Verification succesful**; only
  `arm64-v8a`; `lib/arm64-v8a/libroblox.so` `DT_NEEDED` starts with
  `libUnitedOne.so`; `classes4.dex` and stored `libUnitedOne.so` present.
- Host suite: `1750 checks, 0 failures`; iOS dylib still builds after the
  `u1_platform_*` rename.

## What is NOT verified yet

- **No on-device run.** This machine has no Android phone, emulator or `adb`;
  nothing in `UnitedOneBridge.java` / `UnitedOneOverlay.java` /
  `UnitedOneAndroid.cpp` has executed on Android. Hidden-API reflection
  (`ActivityThread`, `mActivities`) and the `ClassLoader.getSystemClassLoader()`
  bridge lookup are the first things to check with `adb logcat -s UnitedOne`.
- **No Android offset set.** `data/offsets_android_2_751_1608.json` does not
  exist yet, so `assets/unitedone_offsets.json` is not bundled and `attach`
  fails with "load the matching mobile offset set". The overlay and console
  still load; only Roblox internals need the offsets.

## Android offsets — what is needed

`libroblox.so` 2.751.1608 (arm64-v8a) is stripped (1221 dynsyms, JNI exports
only), so the iOS route (symbol-assisted derivation in
`docs/IOS_REVERSING_NOTES.md`) does not transfer. Two paths:

1. **Device-assisted dump** (like iOS): install the APK on an arm64 phone with
   `adb`, read `/proc/<pid>/maps` + `/proc/<pid>/mem` of `com.roblox.client`
   with `android_process.cpp`, and derive/verify each entry live.
2. **Static derivation** from the arm64 `libroblox.so` with pattern matching
   (`tools/check_offsets.mjs` validates the schema; `u1_offsets_*` validates
   ranges against the module size).

Public dumps checked on 2027-01-01: `offsets.upio.dev` publishes an Android
**x86_64** dump for 2.751.1608 (551 entries; struct field offsets such as
`DataModel.PlaceId=400`, `GameLoaded=1064`, `Instance.Parent=96` match the iOS
values, since struct layout is ABI-independent) — but its function/global RVAs
are x86_64 and cannot be used for the arm64 `libroblox.so` in this APK.
No arm64 2.751.1608 dump was found publicly.

Required schema: same `unitedone.offsets/1` document with
`"platform": "android"`, `"module": "libroblox.so"`,
`"hyperion_module": "libroblox.so"`, `channel`/`hash` of the build, and the
entries listed in `README.md` (DataModel/Instance/TaskScheduler/Luau/
ScriptContext/Opcode tables). Validate with
`node tools/check_offsets.mjs data/offsets_android_2_751_1608.json`.
