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
- **No usable Android offset set yet.** Two files exist (see the next
  section), but the arm64 one has no globals, so it is not bundled into the
  APK and `attach` fails with "load the matching mobile offset set". The
  overlay and console still load; only Roblox internals need the offsets.

## Android offsets — what is there today

`libroblox.so` 2.751.1608 (arm64-v8a) is stripped (1221 dynsyms, JNI exports
only), so the iOS route (symbol-assisted derivation in
`docs/IOS_REVERSING_NOTES.md`) does not transfer. Public dumps were searched on
2027-01-01: the only Android dump of this exact version is **x86_64**
(`offsets.upio.dev`, 551 entries, dumped by upio/mstudio45); no arm64
2.751.1608 dump exists publicly (checked offsets.upio.dev, offsets-orpin,
Aurion123456/qyvex-android, qaustria/roblox-android-offsets,
PaperNikky/Roblox-Android-Offset-Guides and GitHub code search).

Two offset documents are checked in, both `platform: "android"`,
`module: "libroblox.so"`, `channel: 0.751.0.7511608`:

| File | ABI | Entries | State |
|---|---|---|---|
| `data/offsets_android_x86_64_2_751_1608.json` | x86_64 | 27 | attach-ready: every attach entry from the public dump (struct fields + x86_64 RVAs for `FakeDataModel.Pointer`, `TaskScheduler.Pointer`, `VisualEngine.Pointer`); **no Luau functions, opcode tables, GlobalState(Xor) or FFlags.Registry** — the dump has none |
| `data/offsets_android_2_751_1608.json` | arm64 | 124 | **not ready**: struct offsets from the same dump (ABI independent), Luau struct layouts copied from the iOS set, 32 arm64 Luau/TaskScheduler RVAs derived statically — **missing all arm64 globals** (`FakeDataModel.Pointer`, `TaskScheduler.Pointer`, `VisualEngine.Pointer`, `ScriptContext.GlobalStateXor`, `OpcodeLookupTable`, `OpcodeDecodeTable`, `FFlags.Registry`, thread-context functions) and several Luau functions (`lua_newthread`, `lua_resume`, `lua_pcall`, ...) |

Regenerate both from the public dump + the derived table:

```bash
python tools/android_offsets/make_derived_table.py <matcher output>.json \
  tools/android_offsets/derived_arm64_2_751_1608.json
python tools/android_offsets/from_web_dump.py .scratch/android/upio_android_x64_2_751_1608.json \
  data/offsets_android_x86_64_2_751_1608.json --abi x86_64
python tools/android_offsets/from_web_dump.py .scratch/android/upio_android_x64_2_751_1608.json \
  data/offsets_android_2_751_1608.json --abi arm64
node tools/check_offsets.mjs data/offsets_android_2_751_1608.json --allow-incomplete
```

`tools/check_offsets.mjs` accepts `platform: "android"` / `module:
"libroblox.so"`; both Android files currently report **NOT READY** (the arm64
one misses `FakeDataModel.Pointer`, `TaskScheduler.Pointer`,
`Luau.lua_newthread`, a call entry point and a global-state field).

Notes on the public dump:

- `FakeDataModel.Pointer` (x86_64 0x7893a28), `VisualEngine.Pointer`
  (0x7ba2aa8) and `TaskScheduler.Pointer` (0x7be43f8) are the addresses of the
  global objects themselves, not of pointer slots holding them (verified in the
  Play Store x86_64 `libroblox.so`: the static initializer stores a
  `.data.rel.ro` vtable pointer at 0x7893a28). They are therefore stored with
  the new `"kind": "object_rva"` in the x86_64 offset set: `Game::resolvePointer`
  returns `mainBase + rva` directly for that kind and still dereferences a
  pointer slot once for `"kind": "rva"` (iOS, Windows).
- `Instance.ChildrenStart` = 112 on Android (iOS uses 152) and `Bytecode.Pointer`
  = 40 (iOS 24); `DataModel.Children` is not in the dump and is set to the same
  112 as `Instance.Children` (DataModel is an Instance; the iOS set also uses
  one value for both).
- Struct fields that exist in both dumps agree: `FakeDataModel.RealDataModel`
  504, `DataModel.PlaceId` 400, `DataModel.GameLoaded` 1064,
  `Instance.Parent` 96, `Instance.Name` 104, `Instance.ClassDescriptor` 24,
  `TaskScheduler.JobStart/JobEnd/JobName` 208/216/24,
  `VisualEngine.FakeDataModel` 2784, `Scripts.LocalBytecode` 360,
  `Scripts.ModuleBytecode` 272.

## What is still needed for the phone (arm64) APK

1. **Derive the arm64 globals** (`FakeDataModel.Pointer`, `TaskScheduler.Pointer`,
   `VisualEngine.Pointer`, `ScriptContext.GlobalStateXor`, `OpcodeLookupTable`,
   `OpcodeDecodeTable`, `FFlags.Registry`, `Luau.IdentityCapabilities` /
   `CurrentThreadContext` / `EnterThreadContext` / `LeaveThreadContext`). The
   arm64 `libroblox.so` keeps RTTI type names (`N3RBX23DataModelServicesBinderE`
   is in `.rodata`), so the vtables -> static objects route is open.
2. **Finish the Luau function set** (`lua_newthread`, `lua_resume`/`lua_pcall`,
   `lua_tolstring`, `lua_settop`, `lua_type`, `lua_setfield`, `lua_pushboolean`,
   `lua_pushinteger`, `lua_pushstring`, `lua_error`, `lua_getfenv`,
   `lua_setupvalue`, `lua_clonefunction`, `luaD_rawrunprotected`,
   `lua_callyieldable`, `luaC_barrier`, `luaF_close`, `lua_newuserdatatagged`,
   `luaS_newudata`, `luaL_typeerrorL`, `luaL_getmetafield`, `luaL_typename`,
   `luaL_optinteger`, `luaL_checknumber`, `lua_gettop`, `lua_pushthread`,
   `luaL_checkinteger`, `luaL_checkany`, `luaL_checkstack`, `luaL_where`).
3. **Run it on an arm64 device/emulator** (`adb logcat -s UnitedOne`) before
   bundling `--offsets` into the APK.


## Publishing the APK

`tools/android_cross/publish_android.py` uploads the signed APK to the
`android-v1.0` GitHub release (creating the release when missing, replacing an
existing asset of the same name so the download link always serves the newest
build, and checking the `sha256:` digest GitHub reports):

```bash
python tools/android_cross/publish_android.py --apk dist/UnitedOne-android.apk   --release-tag android-v1.0
# -> download: https://github.com/jonesbeltner-create/Executor-Test/releases/download/android-v1.0/UnitedOne-android.apk
```

Nothing has been published there yet: the APK still has to pass the emulator
launch + attach test below.

## Native library loading on the emulator (2027-01-01)

`libUnitedOne.so` is loaded as a `DT_NEEDED` dependency of the patched
`libroblox.so`. Two problems showed up on the BlueStacks "polar" instance
(Android 16, x86_64, ADB port 6610):

1. `dlopen failed: cannot locate symbol "JNI_GetCreatedJavaVMs" referenced by
   libUnitedOne.so` — the symbol lives in the ART runtime
   (`libnativehelper.so`, listed in `/system/etc/public.libraries.txt`), which
   is not part of the NDK link set. `android/UnitedOneJniVm.h` now resolves it
   lazily with `dlopen("libnativehelper.so")` + `dlsym` (fallbacks
   `libart.so`, `libnativebridge.so`, `RTLD_DEFAULT`); both
   `android/UnitedOneBootstrap.cpp` and `android/UnitedOneAndroid.cpp` use that
   helper, and `llvm-nm -D -u dist/libUnitedOne*.so` shows no non-libc
   undefined symbols any more.
2. `resources.arsc` must be stored uncompressed and 4-byte aligned for
   Android 11+ (`Failure [-124: Failed parse during installPackageLI ...]`);
   `tools/patch_apk.py` now stores it like `lib/**/*.so`.

`tools/android_cross/build_android_wsl.sh --abi arm64|x86_64` builds
`dist/libUnitedOne.so` (arm64-v8a, phones) or `dist/libUnitedOne-x86_64.so`
(emulator), both with the JNI resolver.

The x86_64 APK installs on the emulator (`adb install -r` → Success); the
emulator currently carries the Play Store Roblox (signature `c74253e9`, version
2.751.1608), which has a different signer than our test keystore, so testing
our APK there needs the Play Store app uninstalled first.
