# Android arm64 offset derivation (libroblox.so 2.751.1608)

Tooling used to derive `data/offsets_android_2_751_1608.json` for the Android
port. The Android `libroblox.so` (arm64-v8a) is stripped (1221 dynsyms, JNI
exports only), so the offsets are derived by matching it against the
**known-good iOS offset set** (`data/offsets_ios_2_751_1608.json`, verified live
on iPhone) and the decrypted iOS `RobloxLib` binary — both are arm64 builds of
the same Roblox version, so the Luau VM code is structurally the same.

## Inputs

| Input | Where |
|---|---|
| Android `libroblox.so` (arm64-v8a) | extracted from the Roblox 2.751.1608 APK (`lib/arm64-v8a/libroblox.so`) |
| iOS `RobloxLib` (decrypted) | `.scratch/roblox_work/Payload/Roblox.app/Frameworks/RobloxLib.framework/RobloxLib` |
| iOS offsets (known-good RVAs) | `data/offsets_ios_2_751_1608.json` (`kind: "rva"` entries) |
| Python 3 + `capstone` | WSL/Linux (`python3 -c "import capstone"`) |

Paths can be overridden with `U1_ANDROID_LIB`, `U1_IOS_ROBLOXLIB`,
`U1_IOS_OFFSETS`, `U1_ANDROID_IDS`, `U1_ANDROID_MNEM`.

## Method

1. **Disassemble the whole Android `.text`** (0x1c3eb80..0x6582568, 76.8 MB,
   19,205,754 instructions) once and cache the mnemonic ids
   (`match_ios_to_android.py` builds the cache on first run, ~35 s).
2. **Take each iOS function** (`kind: "rva"` entries: 82 functions, first 400
   instructions from `RobloxLib` at that RVA) as a mnemonic sequence.
3. **Find candidate alignments** with a rolling hash over 10-mnemonic windows
   taken from several offsets inside each iOS function.
4. **Score each candidate** with a banded LCS (band ±16) between the iOS
   sequence and the Android sequence at the candidate address:
   `ratio = LCS / len(iOS sequence)`.
5. **Cross-check anchors** with `scan_strings.py`: find ADRP+ADD references to
   distinctive strings (e.g. `"%s: bytecode version mismatch"` → `luau_load`,
   `"attempt to index %s with '%s'"` → `luaG_indexerror`) and confirm the
   matched function contains the same references.

```bash
# 1+3+4: match every iOS rva entry against the Android library
python3 tools/android_offsets/match_ios_to_android.py android_matches.json

# 5: string anchors (example: luau_load)
python3 tools/android_offsets/scan_strings.py \
  .scratch/android/verify/lib/arm64-v8a/libroblox.so \
  "%s: bytecode version mismatch" "%s: bytecode type version mismatch" "%s: bytecode corrupted"
```

## Current results (2027-01-01, static only)

High-confidence matches (LCS ratio ≥ 0.75, full function compared):

| iOS entry | Android RVA | ratio |
|---|---|---|
| `Luau.luaL_optlstring` | 0x2409e20 | 0.97 |
| `Luau.lua_pushcclosurek` | 0x22b9d4c | 0.94 |
| `Luau.lua_topointer` | 0x23fb238 | 0.94 |
| `Luau.lua_toboolean` | 0x2398f60 | 0.94 |
| `Luau.lua_tocfunction` | 0x320b474 | 0.94 |
| `Luau.lua_getmetatable` | 0x22ba84c | 0.93 |
| `Luau.lua_pushlstring` / `lua_createtable` | 0x22b9580 | 0.92 |
| `Luau.lua_replace` | 0x2390790 | 0.91 |
| `Luau.lua_rawset` | 0x240a028 | 0.91 |
| `Luau.lua_getupvalue` | 0x320bed0 | 0.91 |
| `Luau.lua_setreadonly` | 0x22ba3d0 | 0.90 |
| `Luau.lua_pushvalue` | 0x22b8b10 | 0.89 |
| `Luau.lua_setmetatable` | 0x22ba748 | 0.89 |
| `Luau.lua_setfenv` | 0x320b710 | 0.89 |
| `Luau.lua_rawget` | 0x22b964c | 0.88 |
| `Luau.lua_call` | 0x242f2bc | 0.86 |
| `Luau.lua_rawgeti` | 0x239bffc | 0.86 |
| `Luau.lua_pushnil` | 0x22bb124 | 0.85 |
| `Luau.lua_insert` | 0x242f204 | 0.85 |
| `Luau.luaL_errorL` | 0x26c5280 | 0.84 |
| `Luau.lua_remove` | 0x22b9964 | 0.84 |
| `Luau.lua_getreadonly` | 0x320b1a0 | 0.83 |
| `Luau.luaL_argerrorL` | 0x3221350 | 0.83 |
| `Luau.luaL_newmetatable` | 0x42d6558 | 0.82 |
| `Luau.luaF_findupval` | 0x23981f4 | 0.81 |
| `Luau.lua_tonumberx` | 0x23f5314 | 0.81 |
| `Luau.lua_getfield` | 0x239bff8 | 0.80 |
| `Luau.lua_pushnumber` | 0x22b95c8 | 0.79 |
| `Luau.lua_touserdata` | 0x320b3e0 | 0.78 |
| `Luau.lua_rawseti` | 0x320b60c | 0.78 |
| `Luau.lua_checkstack` | 0x23fa6ac | 0.77 |
| `Luau.lua_next` | 0x320bb18 | 0.77 |
| `Luau.lua_tointegerx` | 0x2397940 | 0.77 |
| `Luau.lua_newthread` | 0x2390060 | 0.75 |
| `TaskScheduler.GetTargetFps` | 0x2170110 | 0.90 |
| `TaskScheduler.SetFrameDelay` | 0x64b8530 | 0.86 |

Anchor-confirmed (string xrefs inside the function):

| Entry | Android RVA | Evidence |
|---|---|---|
| `Luau.luau_load` | 0x320fbb0 | references `"%s: bytecode version mismatch"` (0x32102e4), `"%s: bytecode type version mismatch"` (0x3210394), `"%s: bytecode corrupted"` (0x32103f0) |
| `Luau.luaL_tolstring` | 0x241e6a8 | references `"'__tostring' must return a string"` (0x241e700) |
| `Luau.luaG_indexerror` | ~0x271a2a8 | references `"attempt to index %s with '%s'"` (0x271a2a8) |
| `Luau.luaG_typeerrorL` | ~0x320dedc | references `"attempt to %s a %s value"` (0x320def8) |
| `Luau.luaG_concaterror` | ~0x320df0c | references `"attempt to concatenate %s with %s"` (0x320df6c) |
| `Luau.luaG_aritherror` | ~0x320df3c | references `"attempt to perform arithmetic (%s) on %s and %s"` (0x320dfe0) |

## Not derived yet

- **Globals**: `FakeDataModel.Pointer`, `VisualEngine.Pointer`,
  `TaskScheduler.Pointer`, `FFlags.Registry`, `OpcodeLookupTable`,
  `OpcodeDecodeTable`, `Luau.IdentityCapabilities`, `CurrentThreadContext`,
  `EnterThreadContext`, `LeaveThreadContext`. The x86_64 Android dump
  (`offsets.upio.dev`, 551 entries) lists RVAs for `FakeDataModel.Pointer`
  (0x7893a28), `TaskScheduler.Pointer` (0x7be43f8), `VisualEngine.Pointer`
  (0x7ba2aa8), but those are x86_64 addresses and its `FakeDataModel.Pointer`
  points at a static object (written by a static initializer with vtable
  stores), not a pointer slot — so it does not transfer to arm64 either way.
- **Functions with ratio < 0.6** (`lua_resume` 0.40, `lua_newstate` 0.44,
  `lua_settop` 0.49, `lua_tolstring` 0.54, `lua_clonefunction` 0.54,
  `lua_setupvalue` 0.44, `luaD_rawrunprotected` 0.44, `lua_callyieldable` 0.46,
  `luaC_barrier` 0.45, `luaF_close` 0.33, `lua_error` 0.60, `lua_type` 0.68,
  `lua_setfield` 0.69, `lua_pushboolean` 0.66, `lua_pushinteger` 0.65,
  `luaL_typeerrorL` 0.69, `luaL_getmetafield` 0.66, `luaL_tolstring` 0.60,
  `luaL_typename` 0.58, `luaL_optinteger` 0.58, `lua_pushstring` 0.66,
  `lua_newuserdatatagged` 0.66, `luaS_newudata` 0.52) —
  these are long functions where the 400-instruction window and compiler
  differences between the iOS and Android builds lower the score; they need
  either longer sequences + anchor checks or on-device verification.
  `lua_getfenv` scored 0.78 but landed on the same address as `lua_pushvalue`
  (0x22b8b10), so it is treated as unresolved until checked by hand.
- **Missing on iOS too**: `lua_pcall`, `lua_pushthread`, `lua_gettop`,
  `luaL_checkinteger`, `luaL_checkany`, `luaL_checkstack`, `luaL_where`
  (not in the iOS set, so nothing to match from).
- **Struct offsets**: the ABI-independent ones from the x86_64 dump agree with
  iOS where both exist (`DataModel.PlaceId` 400, `DataModel.GameLoaded` 1064,
  `Instance.Parent` 96, `Instance.ClassDescriptor` 24, `Instance.Name` 104,
  `FakeDataModel.RealDataModel` 504, `TaskScheduler.JobStart` 208,
  `TaskScheduler.JobEnd` 216, `TaskScheduler.JobName` 24); conflicts exist for
  `Instance.Children` (x86_64 `ChildrenStart` 112 vs iOS 152) and
  `Bytecode.Pointer` (x86_64 40 vs iOS 24) and are unresolved.
- **No `data/offsets_android_2_751_1608.json` yet** — nothing in this file has
  been verified on an Android device or emulator (none available on the build
  machine), so the offsets file is deliberately not generated/shipped until
  the remaining entries are derived and checked.

## Next steps

1. Extend the matcher: longer sequences (whole function, not 400 insns),
   operand-aware matching (ignore register numbers), and string-anchor
   verification for every candidate.
2. Derive the globals: locate the arm64 static initializers that write the
   vtable/pointer (cross-reference the x86_64 dump's structure) or find the
   DataModel/ScriptContext accessor code via the RTTI type names in `.rodata`.
3. Verify on an arm64 Android device/emulator (read `/proc/<pid>/maps` + `mem`
   of `com.roblox.client`) before shipping the offsets file.
