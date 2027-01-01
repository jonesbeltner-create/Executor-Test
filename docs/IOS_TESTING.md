# UnitedOne on iOS — The Complete Guide for Everyone

This document assumes you have **never** done this before. It explains every
word, every file, and every tap. Follow it top to bottom.

- **Testers** (the people with iPhones): read the download section right
  below, then Parts 0, 2, 3, 4, 5, 6, 7.
- **The builder** (one person who prepares the files): also read Part 1.
- **Short version to copy-paste to testers:** [`TESTERS_START_HERE.md`](../TESTERS_START_HERE.md).

---

## Real-device verification status (2026-12-31)

The UnitedOne iOS dylib and its in-process HTTP console have been verified on a
physical iPhone:

- Device: iPhone UDID `00008160-00113DCA1021400A`, **iOS 27.2.1**
- Build: `dist/libUnitedOne.dylib` (arm64, iOS 15.0+), injected into the
  `UnitedOneDeviceTest` app, signed with a free Apple ID profile via
  `rcodesign`, installed over USB with `isidecli device install`
- Result: `App installed successfully`; app reports **`dylib loaded,
  u1_api_version() = 1`** and **console reachable** at
  `http://127.0.0.1:38470` (token `unitedone`)

### Patched Roblox 2.751.1608 — Attach + Execute verified (2026-12-31)

On the same iPhone, the decrypted Roblox 2.751.1608 IPA patched with
`dist/libUnitedOne.dylib` (bundle `com.roblox.robloxmobile.33X46SHF55`) was
attached and executed against the live game:

- Offsets: `data/offsets_ios_2_751_1608.json` (26 entries, `module RobloxLib`,
  channel `0.751.0.7511608`). `node tools/check_offsets.mjs` → READY.
- `POST /load-offsets` → ok; `POST /attach` → ok (`data_model 0x14f9c82c0`);
  in a live experience `place_id = 132335197074703`, `game_loaded = true`.
- `GET /diagnostics`: all checks pass except `fflags.registry` (FFlags offsets
  not in the set yet). TaskScheduler: 73 jobs including `Heartbeat` and
  `WaitingHybridScriptsJob`; `luau.globalstate` at `0x1135040d0`
  (`ScriptContext.GlobalStateXor = 0x3e8`).
- `POST /opcodes/load` → ok, non-identity map read from the device's
  `OpcodeLookupTable` / `OpcodeDecodeTable`.
- `POST /execute-bytecode` / `POST /execute` with `luau-compile --binary -O2 -g0`
  output (bytecode v14): `return 1 + 1` → ok; loop + table → ok; `print(...)`
  → ok; `error("unitedone_probe")` → `ok:false, error:"unitedone_probe"`.
- Latest install (2026-12-31, after the AUX-word and marker-trailer bytecode
  fixes + `LuauEnvironment`): offsets set now has 70 entries; `GET /status` →
  `offset_count 70`, `attach` ok, `/opcodes/load` ok. Environment closures run
  on the live VM: `unitedone_version() == "1.0"`, `unitedone_echo("hello") ==
  "hello"` with `#s == 5`, `unitedone_add(2, 3) == 5` (plus `~=`, `<`, `>`,
  `- 5 == 0`), `unitedone_enabled() == true`, `unitedone_typeof(5) ==
  "number"`, `getgenv().unitedone_version == unitedone_version`,
  `getrenv().print == print` → all `ok:true`; `unitedone_add("oops", 1)` →
  `invalid argument #1 to 'unitedone_add' (number expected, got string)`.
  Large chunks (919 / 1020 / 1089 bytes) run loops, table constructors and
  string building; the 326-byte comparison probe that previously returned
  `bytecode corrupted` now executes. Details:
  [`docs/IOS_REVERSING_NOTES.md`](IOS_REVERSING_NOTES.md) §7.
- Latest install (2026-12-31, environment expansion): offsets set has 77
  entries (adds `Luau.lua_tocfunction`, `lua_topointer`, `lua_touserdata`,
  `lua_tothread`, `lua_getreadonly`, `lua_setreadonly`). `LuauEnvironment` now
  installs 26 closures: a dedicated `getgenv` table layered over the game
  globals, `checkcaller`, `iscclosure`/`islclosure`/`isexecutorclosure`,
  `getrawmetatable`/`setrawmetatable`/`isreadonly`/`setreadonly`/`makewriteable`
  and the sandboxed filesystem family (`readfile`, `writefile`, `appendfile`,
  `listfiles`, `isfile`, `isfolder`, `delfile`, `delfolder`, `makefolder`,
  rooted at `Documents/UnitedOne/workspace`). Verified live in-game
  (place `123974602339071`): 24/24 checks + 30/30 stress requests in 1.11 s,
  file written from Lua confirmed in the app container over AFC.
- Latest install (2026-12-31, environment expansion 2): offsets set has 82
  entries (adds `Luau.lua_call`, `lua_insert`, `lua_callyieldable`,
  `lua_clonefunction`, `lua_next`). `LuauEnvironment` now installs 35 closures:
  `loadfile`/`dofile` (workspace scripts compiled on-device and run in the
  executor env), `newcclosure`/`clonefunction` (yieldable C wrappers;
  `lua_clonefunction` for Lua closures), `setclipboard`/`getclipboard`/
  `toclipboard` (UIKit `UIPasteboard`), `isrbxactive`/`isgameactive`
  (`UIApplication.applicationState`), plus wrapped `coroutine.create`/`wrap`
  and `task.spawn`/`defer`/`delay` so `checkcaller()` is true inside them
  (the earlier coroutine gap is fixed). Verified live in-game (place
  `123974602339071`): 25/25 previous checks + 35/35 new checks + 30/30 stress
  requests in 1.20 s (39.9 ms/req), no new crash reports.
- Latest install (2026-12-31, environment expansion 3): offsets set has 84
  entries (adds `Luau.lua_getupvalue`, `lua_setupvalue`). `LuauEnvironment` now
  installs 40 closures: `identifyexecutor`/`getexecutorname`,
  `getupvalue`/`setupvalue`/`getupvalues`, and a wrapped `debug` table with
  `debug.getinfo` (alias of `debug.info`), `debug.getupvalue`,
  `debug.setupvalue`, `debug.getupvalues`. Scripts, `loadstring` and `loadfile`
  compile with full debug info (line numbers, function and upvalue names).
  Verified live in-game (place `123974602339071`): 25/25 + 35/35 + 15/15 live
  checks + 30/30 stress requests in 1.19 s (39.6 ms/req), no new crash reports.
- Latest install (2026-12-31, HTTP): `request`/`http_request` (same closure,
  42 globals installed) perform real HTTP requests through `NSURLSession`
  (`u1_ios_http_request`), returning `{Success, StatusCode, Body, Headers}`;
  `toclipboard` now shares the `setclipboard` closure. Verified live: GET
  `https://example.com` → 200 with `Example Domain`, POST echo with body and
  custom header, `/status/404` → `Success=false, StatusCode=404`, transport
  error raises `request: ...`.
- Latest install (2026-12-31, debug proto + stack helpers): offsets set has 109
  entries (adds `Luau.luaF_newLclosure`, `luaF_findupval`, `luaF_close`,
  `luaC_barrier` and the `Luau.Closure*`/`Proto*`/`TValue*`/`TString*`/
  `State*`/`CallInfo*` layout offsets). The wrapped `debug` table now also has
  `debug.getconstants`, `debug.getconstant`, `debug.setconstant`,
  `debug.getprotos`, `debug.getproto` (with `activated=true` → `{ [1] = func }`)
  and `debug.getstack`/`debug.setstack`. Verified live in-game (place
  `123974602339071`): 20/20 new checks + 25/25 + 35/35 + 15/15 + 8/8 previous
  suites + 30/30 stress requests in 1.24 s, workspace clean, no new crash
  reports.
- Latest install (2026-12-31, thread identity): offsets set has 118
  entries (adds `Luau.IdentityCapabilities`, `Luau.CurrentThreadContext`,
  `Luau.EnterThreadContext`, `Luau.LeaveThreadContext` and the
  `Luau.StateThreadData`/`ThreadDataIdentity`/`ThreadDataCapabilities`/
  `ThreadContextState`/`ProtoUserdata` layout offsets). `LuauEnvironment` now
  installs 58 closures: `getthreadidentity` + aliases `getidentity`,
  `getthreadcontext`, `get_thread_identity`, and `setthreadidentity` + aliases
  `setidentity`, `setthreadcontext`, `set_thread_identity`. Executor threads
  default to identity 8 (WebService capabilities); `setthreadidentity` writes
  the identity and capability mask into the Roblox thread data object and
  re-applies the OS-thread security context, every loaded prototype tree is
  granted an unrestricted `Proto.userdata` capability mask, and
  `resume()`/`coroutine.resume`/`coroutine.wrap` push and restore the thread
  context. Verified live in-game (place `123974602339071`): 19/19 new checks
  (identities 2/3/5/8/999999 capability flips on `CoreGui`, `game.DataCost`,
  `Instance.new("Player")`, `CorePackages`; coroutine/task inheritance and
  isolation; alias closures; `printidentity`) + 25/25 + 35/35 + 15/15 + 8/8 +
  20/20 previous suites + 30/30 stress requests in 1.11 s, no new crash
  reports.

Latest build (2027-01-01, Batch H: native UnitedOne UI overlay and script hub):
`ios/UnitedOneUI.mm` (new, Objective-C++/ARC, UIKit) is the in-app menu that
`u1_ios_bootstrap_start` starts right after the console server. It adds a
draggable round "U1" button (position saved in NSUserDefaults `u1_fab_x` /
`u1_fab_y`) and a dark rounded panel with five tabs:
- **Home**: Roblox 2.751.1608, Executor ("Attached" only when the DataModel's
  PlaceId > 0, "Waiting for game" on the Roblox home screen), Place, Identity,
  Offsets count, plus "Attach now", "Run from clipboard", "Copy console link".
- **Scripts**: lists `Documents/UnitedOne/workspace` `.lua`/`.txt` files with
  Run buttons; tapping a row opens the full-panel editor (name field,
  monospaced code view, Save / Save & Run, keyboard-aware layout with a Done
  accessory); "＋ New script" starts a new file.
- **Hub**: ScriptBlox (`/api/script/trending`, `/api/script/search`) and
  RScripts (`/api/v2/scripts`, ordered by views, `search=`) over NSURLSession;
  rows show provider, game, views and KEY / PATCHED / VERIFIED tags with Run
  and Save (saves the `loadstring(game:HttpGet("…"))()` loader into the
  workspace); "Load more" pages through results.
- **Console**: tail (6000 chars) of `Documents/UnitedOne/console.log`, Clear.
- **Settings**: thread identity 2..8, "Attach automatically"
  (`u1_auto_attach_off`), "Show floating button", About.

The overlay is a passthrough container (`U1PassthroughView` returns nil from
`hitTest` for itself) added to Roblox's key window, so touches outside our
controls reach the game; a 1 s timer re-fronts it, refreshes the status and
auto-attaches on a background queue (`u1_attach_self` + `u1_opcode_map_load`,
logged as `[ui] auto-attached`). `u1ExecuteAsync` runs scripts on a serial
queue after checking PlaceId > 0 ("Join a game first — scripts run inside a
game, not on the Roblox home screen." otherwise); before the first run it hooks
`print` with `hookfunction(print, …)` so print output reaches the Console tab
through `rconsoleprint` while `print` stays Roblox's own C closure
(`iscclosure(print) == true`, `islclosure(print) == false`,
`isexecutorclosure(print) == false`). `ios/UnitedOneBootstrap.mm` seeds
`Documents/unitedone_offsets.json` from the app-bundle
`unitedone_offsets.json` on first launch; `tools/patch_ipa.py` gained
`--resource HOST:REL` and the pipeline bundles
`data/unitedone_offsets_ios.json` into the IPA as
`Payload/Roblox.app/unitedone_offsets.json`; `ios/UnitedOne.mm` exports
`u1_ios_log_line`.

**Verified on device 2027-01-01 (iPhone, iOS 27.2.1, Roblox 2.751.1608, place
155615604, portrait and landscape):** the floating U1 button sits over the
Roblox home screen and over the game, the panel opens/closes, all five tabs
render in portrait and landscape (content scrolls in landscape), Home shows
Attached + 155615604 + identity 8 + 176 entries, auto-attach fires on launch
without touching anything, Scripts Run executed `newscript.lua` in-game, the
editor opens/saves, the Hub listed 20 ScriptBlox trending and 16 RScripts
results, Save wrote `Blox_Fruit_HoHo_Hub.lua`, Run executed ScriptBlox
"Keyless Multi-Feature Script" (its Life Hub GUI appeared in-game, "finished:
script yielded") and "AK ADMIN UNIVERSAL" / "Infinite Yield Admin", and
`print("HOOK_TEST", 1)` showed up in the Console tab as one line; no new crash
reports (last `/Roblox-2027-01-01-064608.ips`), host suite 1750 checks, UNC 81
PASS / 2 FAIL (getscriptclosure, debug.getstack) / MISSING 0, sUNC 81/84.

Previous build (2027-01-01, Batch G: `game:HttpGet` shim and instance-list GC nudge):
`LuauEnvironment` installs 124 globals (unchanged); the iOS offset set is
unchanged (176 entries, both JSONs byte-identical). The 0.751 DataModel has no
`HttpGet` member, so `installInstanceIndexTracking` wraps the instance
metatable's `__index` and `__namecall` with forwarding shims (`u1InstanceIndex`
/ `u1InstanceNamecall`) that answer `game:HttpGet` / `game:HttpGet(url)` with a
real HTTP GET through `Platform::httpRequest` (raises `HttpGet: HTTP <status>`
on non-2xx, `HttpGet: <error>` on transport failure) and forward everything
else to the engine's original closures captured from
`global_State.udatadirect[52]`. The same shim closures replace the cached
`__index`/`__namecall` metamethod TValues, so `hookmetamethod`'s `old` keeps
resolving `HttpGet` and forwarding the rest; the engine's original closures
are anchored in the metatable (`__unitedone_orig_index` /
`__unitedone_orig_namecall`) so the GC cannot collect them while the shims
forward through the captured TValue copies. `getinstances`/`getnilinstances`
run `nudgeGarbageCollector` (allocates and drops 8 x 1 MiB strings) first so
the incremental GC has swept dead userdata before the heap walk (fresh-join
counts: 369 instances, 58 nil-parent instances). Verified live in place
155615604: `game:HttpGet(url)` and `game.HttpGet(url)` both return the 177126
byte test script, `/status/404` raises `HttpGet: HTTP 404`, `WaitForChild`,
`FindFirstChild`, `GetService`, property reads and chained calls unchanged,
`hookmetamethod(game, "__namecall", ...)` hook + `old` forwarding (including
`old` for `HttpGet`) and `hookmetamethod(game, "__index", ...)` `old`
forwarding work; UNC 81 PASS / 2 FAIL (known `getscriptclosure` content +
`debug.getstack` -O1) / MISSING 0, sUNC 81/84 (3 failures: debug.getstack,
getscriptclosure, loadstring[complicated] - `https://setup.roblox.com` TLS
handshake fails from this network, curl gets 000 while `http://` returns 200
and ATS blocks plain http), no new crash reports (last
`/Roblox-2027-01-01-064608.ips`, from an earlier session before the GC-rooting fix)), host suite 1750
checks. Two crashes seen while iterating on this build were fixed before
shipping: the cached metamethod TValues must be GC-rooted (an unrooted marker
closure crashed the app during a GC after ~30 UNC tests), and the namecall
shim's forwarding must use `lua_pushvalue` + `lua_insert(1)` +
`lua_callyieldable` (the copy-the-arguments variant returned `self`).

Previous build (2027-01-01, Batch F: Drawing renderer and WebSocket):
`LuauEnvironment` installs 124 globals (`Drawing` with `new`/`Fonts`,
`isrenderobj`, `getrenderproperty`, `setrenderproperty`, `cleardrawcache`,
`WebSocket.connect`); the iOS offset set is unchanged (176 entries) and the
dylib now links CoreGraphics/QuartzCore. Drawing objects are tables whose
`__index`/`__newindex` metatable validates per-type properties and forwards
them as text to `Platform::drawCreate`/`drawUpdate`/`drawDestroy`; the iOS
side (`ios/UnitedOne.mm`) attaches a transparent touch-through `U1DrawView`
overlay to the Roblox key window with a 60 fps `CADisplayLink` and renders
squares, circles, lines, triangles, quads, text and images with
CoreGraphics/UIKit. `WebSocket.connect` creates a real
`NSURLSessionWebSocketTask`, sends text frames, receives messages in a loop
and queues message/close events that `LuauEnvironment::pumpEvents` delivers
to `OnMessage`/`OnClose` (under `luaD_rawrunprotected`) before each script
run. Verified live in place 155615604: Drawing/WebSocket probes pass, a device
screenshot shows the red square, yellow text and green circle over the game,
`wss://echo.websocket.org` echoes a message into `OnMessage`, UNC 81 PASS /
2 FAIL (known `getscriptclosure` content + `debug.getstack` -O1) / MISSING 0,
sUNC 4 failures left (debug.getstack, getscriptclosure, getnilinstances,
loadstring URL), no new crash reports after the ws:// URL fix (the earlier
`http://` normalization made `NSURLSession` throw); host suite 1750 checks.

Previous build (2027-01-01, Batch E: Lua-side signals, callbacks and teleport
queue): `LuauEnvironment` installs 118 globals (`getconnections`, `firesignal`,
`fireclickdetector`, `fireproximityprompt`, `getcallbackvalue`,
`queue_on_teleport` + alias `queueonteleport`); the iOS offset set is
unchanged (176 entries). The RBXScriptSignal metatable `__index` is wrapped so
`Connect`/`Once`/`ConnectParallel` return a tracking wrapper that records the
connection in the hidden env table `__unitedone_connections`
(`connections[EventDescriptor*][Instance*]`); instance tag 52's
`udatadirect.__newindex` handler and the instance metatable `__newindex`
wrapper record `instance[prop] = fn` writes into `__unitedone_callbacks`.
`getconnections(sig)` returns records with `Function`, `Connection`, `Once`,
`Enabled`, `ForeignState`, `LuaConnection`, `Thread` (`coroutine.running()`,
since `lua_pushthread` is not exported), `Fire`/`Defer`/`Disconnect`/`Enable`/
`Disable`; `firesignal`/`fireclickdetector`/`fireproximityprompt` invoke the
enabled Lua callbacks (and disconnect `Once` records). `queue_on_teleport`
appends to `queue_on_teleport.lua` in the workspace and the bootstrap timer
runs and deletes it when `u1_place_id` changes. `getscripts` now excludes
server-side `Script` instances (no client bytecode). Verified live in place
155615604: all Batch E probe checks, UNC 74 PASS / 2 FAIL (known
`getscriptclosure` content + `debug.getstack` -O1) / MISSING 7 (Drawing x6,
WebSocket.connect), sUNC failures down by four, no new crash reports; host
suite 1740 checks.

Previous build (2027-01-01, Batch D: reflection / hidden properties): the iOS
offset set carries 176 entries (adds `Luau.ClassDescriptorProperties` 0x40,
`Luau.PropertyEntrySize` 16, `Luau.PropertyDescriptorName` 8,
`Luau.PropertyDescriptorFlags` 0xb2, `Luau.PropertyScriptableBit` 0x10,
`Luau.NameLength` 0x17). `LuauEnvironment` installs 111 globals (the temporary
`__u1_sigdbg` diagnostic is gone; `isscriptable`, `setscriptable`,
`gethiddenproperty`, `sethiddenproperty` are new). `isscriptable(instance, name)`
walks `Instance+0x18` ClassDescriptor -> `+0x40` property vector -> 16-byte
entries -> `PropertyDescriptor+8` Name and reports the Scriptable bit 0x10 of
the flags byte at `+0xb2` (false for unknown properties). `setscriptable`
stores a per-`Instance*` override and returns the previous effective value, so
a fresh `Instance.new("Fire")` still reports `size_xml` as non-scriptable.
`gethiddenproperty(instance, name)` returns `value, isHidden` and
`sethiddenproperty(instance, name, value)` returns `true` (or `false, message`):
both raise the descriptor's Scriptable bit around one protected
`lua_getfield` / `lua_setfield` on the instance userdata and restore the byte
afterwards, so the engine's own property access computes the real value
(`size_xml` reads 5, writes 10 and `fire.Size` follows). Verified live in-game
(place `155615604`): the whole reflection probe (isscriptable/setscriptable on
`size_xml` and `Size`, per-instance isolation on a new `Fire`, hidden get/set
round-trip 5 -> 10, scriptable property `Size` reads `5, false`, unknown
property raises) - no new crash reports; UNC 71 PASS / 2 FAIL (known
`getscriptclosure` content and `debug.getstack` -O1), MISSING 10 (was 14);
sUNC no longer fails the reflection functions; host suite 1727 checks, 0
failures.

Previous build (2027-01-01, Batch C: `hookfunction` trampoline rewrite, C
`debug.getinfo`, `getupvalue` value-first, protected install): the iOS offset
set carries 170 entries (adds `Luau.ProtoNumParams` 7, `Luau.ProtoIsVararg` 3,
`Luau.ProtoDebugName` 0x40). `hookfunction` no longer converts a Lua closure
into a C closure in place (a 0-upvalue Lua closure is only 0x20 bytes, so that
was a 16-byte OOB write that crashed the GC): C closures are patched in place
(`cont = u1ForwardCont`, `f = u1HookTrampoline`); Lua closures keep their GC
object size and get their proto swapped for a compiled trampoline proto cached
per upvalue count in `getgenv().__unitedone_hook_trampolines` (the trampoline
only READS the upvalues, so both `CAPTURE VAL` by-value captures such as a
self-recursive `local function` and by-reference upvalues work, and
`closure+3` stacksize is set from the trampoline proto). The dispatcher C
closure has `u1ForwardCont` as its continuation, which `lua_callyieldable`
requires (it tail-calls `cl->c.cont`; with `cont == NULL` the call jumped to 0
- the earlier `pc = 0` crash), so hooks can yield (`task.wait` inside a hook
resumes correctly). `hookfunction` returns a clone of the original (Lua
closures via `lua_clonefunction` + restored env, C closures wrapping the
original `f`/`cont`), re-hooking replaces the hook, `restorefunction`
restores the proto/stacksize/env (captured before `lua_setfenv`). Also:
`debug.getinfo(f | level, [what])` is now a C implementation returning
`source`, `short_src`, `func`, `what`, `currentline`, `name`, `nups`,
`numparams`, `is_vararg`; `getupvalue` returns the value first and the name
second; `setrawmetatable` returns the object; `checkclosure`/`isourclosure`
alias `isexecutorclosure` (which also matches Lua closures whose proto is in
an executor chunk's proto tree); the executor env has `_G`; `cache.invalidate`
also removes the instance userdata from Roblox's weak cache; the extra
`debug.*` helpers are mirrored onto the engine's real `debug` table (readonly
lifted around the writes); and the environment install runs under
`luaD_rawrunprotected` so a write error cannot longjmp out of the postresume
hook. Verified live in-game (place `155615604`): hookfunction on 0-upvalue /
upvalue / vararg closures, self-recursive `fib(10)` through the returned
original (55, 177 hook calls), C closure hook + original clone, yielding hook
(coroutine resumed twice), re-hook, `restorefunction`, `debug.getupvalue` /
`debug.setupvalue` on hooked closures including by-value captures, 100x
stress loops (fib recursion, allocations, yielding hooks), the original crash
repro 3x - no new crash reports; UNC 67 PASS / 2 FAIL (known
`getscriptclosure` content and `debug.getstack` -O1), sUNC 65/83; host suite
1719 checks, 0 failures.

Previous build (2027-01-01, dylib rebuilt with `getscriptbytecode`/`dumpstring`,
`getscripthash`, `getcustomasset` and the console/clipboard aliases): the iOS
offset set carries 167 entries (`Scripts.LocalBytecode` 0x168,
`Scripts.ModuleBytecode` 0x110, `Bytecode.Pointer` 0x18, `Bytecode.Size` 0x20).
`LuauEnvironment` installs 105 globals: `getscriptbytecode(script)` copies the
script's encrypted bytecode blob (`LocalScript+0x168` / `ModuleScript+0x110` →
data pointer `+0x18`, size `+0x20`, 16 MiB guard, `""` when the script has no
bytecode; raises `getscriptbytecode: expected a script instance` otherwise),
`dumpstring` is an alias of it; `getscripthash(script)` returns the SHA-256
hex of the script's `Source` string (Roblox returns `""` for existing scripts'
`Source`; changing a clone's `Source` changes the hash); `getcustomasset(path)`
reads a workspace file and publishes it through `Platform::customAsset` — on
iOS `u1_ios_custom_asset` writes it to `Documents/UnitedOne/content/<name>`
and returns `rbxasset://unitedone/<name>` (the app bundle is read-only and
Roblox's content loader does not resolve `rbxasset://unitedone/...` from
Documents yet, so the file is written and the URL returned but images do not
render until the content resolver is hooked); `rconsolecreate`/`consolecreate`,
`rconsoledestroy`/`consoledestroy`, `rconsolesettitle`/`consolesettitle`,
`consoleinput`, `consoleprint` and `setrbxclipboard` share closures with their
originals. Verified live in-game (place `123974602339071`): 9/9 v10 checks
(`getscriptbytecode(Animate)` → 10437-byte string, `pcall(loadstring, bc)` does
not return a function, stable and equal to `dumpstring`, a loaded ModuleScript
returns a non-empty string, non-script and non-userdata arguments raise,
`getscripthash` clone round-trip, `getcustomasset` →
`rbxasset://unitedone/u1v10.txt`, missing file raises), all previous suites
25/25 + 35/35 + 15/15 + 8/8 + 20/20 + 19/19 + 36/36 + 14/14 + 9/9, 30/30
stress requests in 1.00 s (33.4 ms/req), no new crash reports; host suite 1708
checks, 0 failures.

Previous build (2027-01-01, dylib rebuilt with `rconsole*`/`consoleclear`/
`messagebox` and activated `debug.getproto`): `LuauEnvironment` installs 92
globals. The new `rconsoleprint`/`rconsoleinfo`/`rconsolewarn`/`rconsoleerr`/
`rconsoleclear`/`rconsolename`/`rconsoleinput`/`consoleclear`/`messagebox`
bindings go through `LuauEnvironment::Platform` console hooks wired on iOS to
`u1_ios_console_write` (append to `Documents/UnitedOne/console.log` + `NSLog`
mirror), `u1_ios_console_clear`, `u1_ios_console_name` (writes
`Documents/UnitedOne/console_title.txt`) and `u1_ios_messagebox` (a
non-blocking `UIAlertController` on the main queue); `rconsoleinput` returns
`""`. `debug.getproto(f, i, true)` now walks the main state's GC pages and
returns every live closure of the proto (including the `luau_load` template
closure that Roblox creates per nested Proto with the real globals as env)
instead of a single fresh closure, falling back to a fresh closure only when
the heap has none; the walk is guarded by the `lua_State` tag byte 9. Verified
live in-game (place `123974602339071`): 9/9 v9 checks (`getproto(make, 1,
true)` → `table,1,3,true,true,true` after instantiating two closures, an
uninstantiated proto → `table,1,x`, `getproto`/`getprotos` without activation
unchanged, `rconsoleinput` → `string,0`, `messagebox` returns immediately and
the alert with title `UnitedOne Live` and message `U1 messagebox live test`
appeared in a device screenshot, OK dismissed it), all four rconsole kinds
visible in the device syslog (`[UnitedOne]`, `[info]`, `[warn]`, `[error]`)
plus FSEvents for `console.log` and `console_title.txt`, 25/25 + 35/35 + 15/15
+ 8/8 + 20/20 + 19/19 + 36/36 + 14/14 previous suites + 30/30 stress requests
in 1.83 s (60.9 ms/req), no new crash reports; host suite 1623 checks.

Previous build (2027-01-01, dylib rebuilt with `getfflag`/`setfflag`/`setfpscap`
and the `isexecutorclosure` identity check): the iOS offset set carries 163
entries (`FFlags.Normalize` 0x2cc961c, `FFlags.Lookup` 0x2cc9e54,
`FFlags.SetOverride` 0x2cc9db4, `FFlags.GetFFlag` 0x2db5988, `FFlags.Registry`
0x68c7318, `TaskScheduler.SetFrameDelay` 0x2c6c6c0,
`TaskScheduler.GetFrameDelay` 0x2c6c7bc, `TaskScheduler.GetTargetFps` 0x2c6c5d0
and the `TaskScheduler.FrameDelay`/`FrameDelayOverride`/`FrameDelaySaved`
offsets 0xb8/0xc0/0xc8). `LuauEnvironment` installs 83 globals: the new
`getfflag(name)` reads the engine FFlag registry (booleans for
`"true"`/`"false"`, numbers for numeric values, strings otherwise, nil for
unknown flags; bare or `DFInt`/`DFFlag`/`FFlag`-prefixed names),
`setfflag(name, value)` writes through the engine override setter (bool/int
flags update the static storage the engine reads — e.g.
`TaskSchedulerTargetFps` at 0x6609b90 — string flags assign the value object's
string; unknown flags return false without creating entries), and
`setfpscap(n)` writes the TaskScheduler frame delay (`1/n` seconds, `0` for
uncapped). `isexecutorclosure` now stores each executor closure's identity
(proto for Lua closures, C function pointer for C closures) and re-reads it on
check, fixing a rare false positive when a freed executor closure address was
reused. Verified live in-game (place `123974602339071`): 14/14 v8 checks
(`getfflag` → 0 / 4000 / false / nil, `setfflag` → static slot 75 / 90 / 0
read back from memory, bool flag round-trip, unknown flag, invalid value
raises, `setfpscap(30/120/0/60)` → 0.0333333 / 0.0083333 / 0.0 / 0.0166667 in
`TaskScheduler+0xb8`, negative fps raises) + 25/25 + 35/35 (four runs in a
row) + 15/15 + 8/8 + 20/20 + 19/19 + 36/36 previous suites + 30/30 stress
requests in 1.20 s (39.9 ms/req); no new crash reports. (The first join after
install hit Roblox HTTP 529; tapping Play again from the game page joined.)

Previous build (2026-12-31, dylib rebuilt with the GC walk, hook layer,
crypto/LZ4 and direct userdata access hooks): the iOS offset set carries 152
entries (`Luau.StateNamecall` = 0x68, the `global_State.udatadirect` table at
+0x930 stride 0x48 and the GC page layout). `LuauEnvironment` installs 80
globals: `getgc`/`getgco`/`getinstances`/`getnilinstances`/`getscripts`/
`getloadedmodules`/`getrunningscripts`/`getsenv`/`getscriptclosure`/
`getscriptfunction`/`getcallingscript`/`getreg`, `hookfunction`/
`replaceclosure`/`restorefunction`, `hookmetamethod` (for `__index`,
`__newindex` and `__namecall` on instances, patching the VM's direct-access
handlers), `getnamecallmethod`/`setnamecallmethod`, `cloneref`/
`compareinstances`, `cache`, `http` (`get`/`post`/`request`), `crypt`
(base64, hashes, AES encrypt/decrypt, key/byte generation), `base64` +
`base64_encode`/`base64_decode`, `lz4compress`/`lz4decompress`, `gethui`/
`protectgui`. Verified live in-game (place `123974602339071`): 36/36 new
checks + 25/25 + 35/35 + 15/15 + 8/8 + 20/20 + 19/19 previous suites + 30/30
stress requests in 0.95 s (31.7 ms/req) + a 60k-allocation GC stress with
hooks installed + a yield inside a `__namecall` hook; `/memory/read` on
unmapped addresses still answers HTTP 422; no new crash reports. The
`/Roblox-2026-12-31-201636.ips` report in the crash list came from a test
console `/memory/read` probe on a bad address before the `vm_read_overwrite`
hardening, not from a script or the executor — it is part of the baseline.

Note for free-account testers: iOS blocks **OTA** (`itms-services://`) installs
of apps signed with a free-account profile (`LocalProvision = true`) — the
install ends in "Unable to Install — Please try again later" even with a valid
signature. Install over USB instead (`isidecli device install`, Sideloadly,
AltStore). Details: [`docs/OTA_INSTALL.md`](OTA_INSTALL.md).

---

## Testers — get `libUnitedOne.dylib` (no Mac needed)

**Fastest — direct download from Releases** (no GitHub account, no build,
works in Safari on the iPhone):

1. Open **https://github.com/jonesbeltner-create/Executor-Test/releases/latest**
2. Under **Assets** tap:
   - **`unitedone-ios-tester-bundle.zip`** — the full tester pack:
     `libUnitedOne.dylib` + `IOS_TESTING.md` + `VERSION.txt`
   - **`libUnitedOne.dylib`** — only the dylib
3. Unzip (iPhone: Files app → tap the zip). Inside is **`libUnitedOne.dylib`** —
   the file you inject in Part 2.

If the download does not work for you, there are three more ways:

- **Way 1** — download the build artifact from GitHub Actions (needs a free
  GitHub login).
- **Way 2** — make the dylib yourself on GitHub (fork → Actions →
  **build-ios-dylib** → Run workflow → wait ~7 minutes → download artifact).
- **Way 3** — make the dylib yourself on your Windows/Linux PC with WSL
  (about **1 minute**, no Mac, no GitHub account):
  `wsl bash tools/ios_cross/build_ios_dylib_wsl.sh` → `dist/libUnitedOne.dylib`
  (see `tools/ios_cross/README.md`).

### Way 1 — Download the build artifact from GitHub Actions (1 minute)

1. Open **https://github.com/jonesbeltner-create/Executor-Test/actions**
   in any browser (iPhone Safari works). Sign in with a free GitHub account
   if it asks — GitHub requires a login to download artifacts.
2. In the left sidebar tap **build-ios-dylib**.
3. Tap the newest run that has a **green check**.
4. Scroll down to **Artifacts** and tap:
   - **`unitedone-ios-tester-bundle`** — the full tester pack:
     `libUnitedOne.dylib` + `IOS_TESTING.md` + `VERSION.txt`
     (+ `unitedone_offsets_ios.json` when the builder has added the iOS
     offset set to `data/`).
   - **`libUnitedOne.dylib`** — only the dylib, if you already have the
     other files.
5. The download is a `.zip` file. Unzip it (on iPhone: open the Files app,
   tap the zip). The file inside called **`libUnitedOne.dylib`** is what
   you inject in Part 2.

If the newest run is still queued or spinning, wait — a build takes about
7 minutes. If there is no green run at all, use Way 2. Artifacts expire after
90 days.

### Way 2 — Make the dylib yourself (~7 minutes, free, no Mac)

Anyone with a free GitHub account can build the dylib from the source:

1. Open **https://github.com/jonesbeltner-create/Executor-Test** and tap
   **Fork** (top right) → **Create fork**. That makes your own copy of the
   project where you can start the build.
2. In your fork, tap the **Actions** tab. If GitHub shows a button to enable
   workflows for the fork, tap it.
3. In the left sidebar tap **build-ios-dylib**, then tap **Run workflow**
   (top right), keep the branch as it is, and tap the green **Run workflow**
   button.
4. **Wait about 7 minutes.** The macOS build machine can take a few minutes
   to pick up the job, then it builds the dylib. The run gets a green check
   when it is done.
5. Tap the finished run, scroll down to **Artifacts**, and download
   **`unitedone-ios-tester-bundle`** (or **`libUnitedOne.dylib`**).
6. Unzip the download. Inside is **`libUnitedOne.dylib`** — the file you
   inject in Part 2.
7. If you also need the iOS offsets in the bundle, put them in your fork at
   `data/unitedone_offsets_ios.json` (see Part 1.2) and run the workflow
   again — the bundle will include them automatically.

### Way 3 — Make the dylib on your own PC with WSL (~1 minute, no Mac)

If you have Windows with WSL (Ubuntu/Debian) or a Linux PC:

```bash
wsl bash tools/ios_cross/build_ios_dylib_wsl.sh
# -> dist/libUnitedOne.dylib
```

The script downloads `clang-18`, `ld64.lld` and the theos iPhoneOS 16.5 SDK
into `~/.cache/unitedone-ios` automatically (no `sudo` needed), compiles all
sources including the Objective-C++ bootstrap, and links
`dist/libUnitedOne.dylib` (Mach-O 64-bit arm64, iOS 15.0+). It takes about
30–60 seconds after the first download. Details: `tools/ios_cross/README.md`.

---

## Builder — one-time repo setup, then build the dylib in 5 clicks (no Mac)

You do **not** need a Mac. GitHub builds the iOS dylib for you (free for
public repos; private repos spend a few of your free monthly Actions minutes
per build) using `.github/workflows/build-ios-dylib.yml` (already in this
project).

### The repository is already set up

The repo `jonesbeltner-create/Executor-Test` now contains the full project
source on `main` (`CMakeLists.txt`, `include/`, `src/`, `ios/`, `tools/`,
`data/`, `docs/`) and `.github/workflows/build-ios-dylib.yml`. The old
generic `ios.yml` starter workflow and the misplaced files in
`.github/workflows/` are gone. If you ever recreate the repo, upload the
whole project folder and keep only `.github/workflows/build-ios-dylib.yml`.

### Build and publish the dylib (5 clicks)

> A ready dylib is already published at
> **https://github.com/jonesbeltner-create/Executor-Test/releases/latest**
> (`unitedone-ios-tester-bundle.zip` + `libUnitedOne.dylib`). Use this
> section only to rebuild after changing the code, or use
> `tools/ios_cross/build_ios_dylib_wsl.sh` locally.

1. Open the repository → **Actions** tab.
2. In the left sidebar click **build-ios-dylib**.
3. Click **Run workflow** (top right), keep the branch as it is, click the
   green **Run workflow** button.
4. Wait about 7 minutes (the macOS runner can queue for a few minutes,
   then builds) until the run has a green check.
5. Open the run, scroll to **Artifacts**, and download:
   - **`unitedone-ios-tester-bundle`** — `libUnitedOne.dylib` +
     `IOS_TESTING.md` + `VERSION.txt` (this is the folder to share with
     testers; it is a `.zip`)
   - **`libUnitedOne.dylib`** — the dylib on its own

That's it — testers download the same artifact from the Actions page using
the steps above.

- The dylib is **unsigned**. ESign, Feather, Sideloadly and TrollStore sign
  it during install, so you need no Apple Developer account for the build.
- The workflow also runs automatically on every push that touches `include/`,
  `src/`, `ios/`, `CMakeLists.txt` or the workflow file, so pushing an update
  gives you a fresh dylib without clicking anything.
- To include the iOS offsets in the tester bundle automatically, commit the
  offset JSON as `data/unitedone_offsets_ios.json` and re-run the workflow
  (see Part 1.2). Without it, the bundle contains the dylib and guide only.
- Artifacts expire after 90 days; re-run the workflow to refresh them.

---

## Part 0 — The 30-second explanation

UnitedOne on iOS is a small file called **`libUnitedOne.dylib`**. It gets
attached to Roblox, and when Roblox starts, it opens a tiny private web page
on the phone itself:

```
http://127.0.0.1:38470/
```

You open that address in **Safari on the same iPhone** and you get a test
console with buttons:

1. **Load offsets** (paste the iOS offset file for your Roblox version)
2. **Attach in-process** (connect UnitedOne to Roblox)
3. **Run diagnostics** (check everything is safe and correct)
4. **Execute** (run a test Luau script)

Everything happens **on the phone**. No computer, no USB cable, no server on
the internet is needed while testing. The page only exists inside your phone
(`127.0.0.1` means "this device").

> ⚠️ **Use an alternate Roblox account for testing.** Modifying Roblox is
> against Roblox's rules and your account can be banned. Never test on an
> account you care about.

---

## Words you will see (plain-English glossary)

| Word | What it means |
|---|---|
| **IPA** | The install file for an iPhone app. Same idea as an `.apk` on Android. Roblox's IPA is what we patch. |
| **Decrypted IPA** | An IPA whose main program is readable/unlocked. IPAs downloaded from the App Store are encrypted ("FairPlay") and **cannot** be modified or injected — you need a decrypted copy of the exact same Roblox version. |
| **Sideload** | Installing an IPA that did not come from the App Store (using ESign, Feather, Sideloadly, TrollStore, etc.). |
| **Dylib** (`libUnitedOne.dylib`) | A small native library we build from this repo. It is the UnitedOne backend for iOS. "Injecting the dylib" means making Roblox load it at launch. |
| **Inject / Injection** | Adding the dylib to the Roblox app so it runs inside Roblox when Roblox opens. |
| **Offsets / offset set** | A JSON file full of numbers (memory positions) that tell UnitedOne where things are inside **one exact Roblox version**. Offsets for PC do **not** work on iOS; offsets for Roblox 1.0 do **not** work on Roblox 1.1. |
| **Channel / hash** | Roblox's version identifier (e.g. channel `0.751.0.7511608`, hash `version-dad5a61e875c45b3`). Offsets must match the Roblox build you installed. |
| **Token** | A password for the test console page (default: `unitedone`). It stops other apps on your phone from sending commands. |
| **Diagnostics / self-test** | A read-only safety check that verifies the offset set matches Roblox before anything is executed. **All checks must be green before pressing Execute.** |
| **TrollStore** | An install method that keeps sideloaded apps signed permanently (no 7-day expiry). Only works on supported iOS versions. Best option if you have it. |
| **ESign / Feather / Sideloadly** | Apps/tools that sign and install IPAs. Sideloadly runs on a computer; ESign/Feather run on the iPhone itself. |

---

## Before you start — checklist

- [ ] An iPhone or iPad on **iOS 15 or newer**.
- [ ] An **alternate Roblox account** (not your main).
- [ ] A **decrypted Roblox IPA** matching the offset set version (ask the builder which version).
- [ ] The **`libUnitedOne.dylib`** file — download it from the repo's Actions page (see **Testers — download `libUnitedOne.dylib`** at the top) or get it from the builder.
- [ ] The **iOS offset set JSON** from the builder.
- [ ] A signing/installing tool: **TrollStore** (if available), or **ESign / Feather** (on-device), or **Sideloadly** (computer).
- [ ] About 20 minutes the first time.

If you do not have the `.dylib` or the iOS offset JSON, ask the builder —
they are made in Part 1. Testers without a Mac do not need to build anything.

---

## Part 1 — For the builder (one person, needs a Mac or GitHub Actions)

You produce two files for testers:

1. `libUnitedOne.dylib` (arm64 iOS build of this repository)
2. `unitedone_offsets_ios.json` (offsets for the exact Roblox build testers will install)

### 1.1 Build `libUnitedOne.dylib`

**Option A — Mac with Xcode**

Requirements: macOS with Xcode installed (App Store → Xcode), CMake 3.20+
(`brew install cmake`).

```bash
# inside the UnitedOne repository folder
cmake -B build-ios -G Xcode \
  -DCMAKE_SYSTEM_NAME=iOS \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 \
  -DUNITEDONE_BUILD_TESTS=OFF
cmake --build build-ios --config Release
```

Output: `build-ios/Release-iphoneos/libUnitedOne.dylib`

After that, assemble the folder to share with testers:

```bash
node tools/check_offsets.mjs data/unitedone_offsets_ios.json
node tools/make_tester_bundle.mjs \
  --dylib build-ios/Release-iphoneos/libUnitedOne.dylib \
  --offsets data/unitedone_offsets_ios.json
# -> dist/unitedone-ios-tester/  (libUnitedOne.dylib + unitedone_offsets_ios.json + IOS_TESTING.md + VERSION.txt)
```

Verify it is a real arm64 iOS library:

```bash
file build-ios/Release-iphoneos/libUnitedOne.dylib
# expected: Mach-O 64-bit dynamically linked shared library arm64
```

**Option B — No Mac? Use GitHub Actions (free macOS runner in the cloud)**

The repository already contains `.github/workflows/build-ios-dylib.yml`
(macos-14 runner → `libUnitedOne.dylib` + `unitedone-ios-tester-bundle`
artifacts). Follow **“Builder — one-time repo setup, then build the dylib in
5 clicks”** at the top of this guide: upload the project source to
`jonesbeltner-create/Executor-Test` → **Actions** → **build-ios-dylib** →
**Run workflow** → download the **`unitedone-ios-tester-bundle`** artifact
(dylib + this guide + `VERSION.txt`) or the standalone **`libUnitedOne.dylib`**
artifact.

### 1.2 Get the iOS offset set

The offsets included in the repo (`data/reference/offsets_pc_0.751.0.txt`,
converted to `data/offsets_pc_0.751.0.json`) are for **Windows**
(`RobloxPlayerBeta.dll`, x64). They cannot be used on iOS.

**What is actually different on iOS (from recent public research):**

- **The Luau VM is in `RobloxLib.framework/RobloxLib`** — a ~65–74 MB arm64
  framework inside `Roblox.app/Frameworks/`. The `Roblox` app executable is
  only a thin launcher. That is why the iOS offset set's `module` and
  `hyperion_module` are both **`RobloxLib`**, not `RobloxPlayer`.
- **There is no Hyperion/Byfron on iOS.** Recent research found only
  anti-tamper and server-side validation, so there are no `HREBASE` entries
  to dump on iOS.
- **iOS `luau_load` takes bytecode, not Luau source.** Roblox also permutes
  Luau opcodes per build (`OpcodeLookupTable` maps wire → internal,
  `OpcodeDecodeTable` maps internal → standard) and reshuffles Luau struct
  layouts (`lua_State`, `TValue`, `Proto`, `Closure`, …) on updates.
- Running a script on iOS therefore needs more than raw offsets: compile
  source to Luau bytecode, re-encode it through Roblox's opcode table, hook
  `luau_load` to capture a live `lua_State*`, and run it on the VM thread
  (e.g. `task.defer` or the gcstep hook). The core already prefers
  `lua_pcall` and falls back to `lua_resume`, and exposes
  `ScriptEngine::executeBytecode`, but the full bytecode/hook pipeline is
  **not wired up yet** — see `docs/IOS_REVERSING_NOTES.md`. On the current
  build the device test target is **Attach + all-green diagnostics**; Execute
  on iOS will not run a script end-to-end until that pipeline lands.

**What is already in the repo for iOS:**

- `data/offsets_ios_reference.json` — 100 Luau-side reference entries
  (function RVAs + emulation-verified struct field offsets) adapted from
  [Leeksov/roblox-ios-executor](https://github.com/Leeksov/roblox-ios-executor)
  (`docs/ABI_SPEC.md`, MIT; itself based on work by @ra1nbolt). Regenerate
  with `node tools/ios_reference_offsets.mjs`. This is a **cross-check**, not
  a ready offset set: it has no DataModel/Instance/TaskScheduler entries and
  its `channel`/`hash` are placeholders.
- `data/offsets_ios.example.json` — template with every iOS path and zeros
  to fill in.
- `node tools/check_offsets.mjs <file>` — validator. Run it before sharing
  any offset JSON; it prints `RESULT: READY` only when everything Attach and
  Execute need is present and not a placeholder.
- Research sources (read these before making a dump):
  - https://github.com/Leeksov/roblox-ios-executor — ABI spec, reversing
    notes, vendored patched Luau, `luau_load` capture hook, `task.defer`
    execution.
  - https://github.com/Leeksov/roblox-ios-research — anti-cheat findings.
  - https://github.com/shiedless/roblox-ios-luau-vm-notes — older-build Luau
    addresses (`luau_load`, `lua_pcall`, `lua_newthread`, `lua_tolstring`).

**Make the offset set from an iOS dump of the exact Roblox build testers
will sideload.** The dump must use the same names as the PC dump
(`DataModel.Children`, `Instance.Name`, `TaskScheduler.Pointer`,
`Luau.luau_load`, `FFlags.Registry`, …). If your dumper outputs the same C++
header format as the PC dump, convert it to an iOS JSON offset set:

```bash
node tools/gen_offsets.mjs ios_dump.txt include/unitedone/offsets_ios.hpp \
  data/unitedone_offsets_ios.json ios RobloxLib RobloxLib ios_current
node tools/check_offsets.mjs data/unitedone_offsets_ios.json
```

Arguments after the output JSON are: `platform`, `module`, `hyperion_module`,
`namespace`. The header is optional; the JSON is what testers load.

If your dumper outputs another format, make the JSON by hand. Minimum shape:

```json
{
  "schema": "unitedone.offsets/1",
  "platform": "ios",
  "module": "RobloxLib",
  "hyperion_module": "RobloxLib",
  "channel": "<Roblox channel of this build>",
  "hash": "<dump hash>",
  "entries": {
    "DataModel.Children": 0,
    "FakeDataModel.Pointer": { "kind": "rva", "value": 0 },
    "Luau.luau_load": { "kind": "rva", "value": 0 },
    "Luau.lua_newthread": { "kind": "rva", "value": 0 },
    "Luau.lua_pcall": { "kind": "rva", "value": 0 },
    "ScriptContext.GlobalState": { "kind": "offset", "value": 0 }
  }
}
```

Rules:

- `platform` **must** be `"ios"` and `module` / `hyperion_module` **must** be
  `"RobloxLib"`. If you leave `"windows"` or `"RobloxPlayer"` in, UnitedOne
  refuses to attach with a clear message (this is on purpose — it prevents
  crashes).
- Every path from the PC schema that exists in your iOS dump should be listed
  with its iOS value. Bare numbers reuse the kind of that path from the
  reference schema. Paths that are **not** in the PC dump (like
  `Luau.lua_newthread`, `Luau.lua_pcall`, `ScriptContext.GlobalState`) must
  use the object form `{ "kind": "rva" | "hyperion_rva" | "offset", "value": <number> }`.
- Required for **Attach**: `FakeDataModel.Pointer`, `FakeDataModel.RealDataModel`,
  `DataModel.Children`, `DataModel.PlaceId`, `DataModel.GameLoaded`,
  `DataModel.ScriptContext`, `Instance.Name`, `Instance.NameString`,
  `Instance.Parent`, `TaskScheduler.Pointer`, `TaskScheduler.JobStart`,
  `TaskScheduler.JobEnd`, `TaskScheduler.JobName`.
- Required for **Execute**: everything above plus `Luau.luau_load`,
  `Luau.luaL_tolstring`, `Luau.lua_newthread`, **at least one of**
  `Luau.lua_pcall` (preferred) or `Luau.lua_resume`, and
  `ScriptContext.GlobalState` (or `DataModel.GlobalState`).
- Optional Luau/ABI extras used by the iOS reference and the planned bytecode
  pipeline: `Luau.luaE_newthread`, `Luau.luaD_resume`, `Luau.luaF_newproto`,
  `Luau.luaF_newLclosure`, `Luau.luaF_newCclosure`, `Luau.luaS_newlstr`,
  `Luau.luaH_new`, `Luau.luaH_clone`, `Luau.luaD_reallocstack`,
  `Luau.luaD_reallocCI`, `Luau.luaD_reserve`, `Luau.luaM_newgco`,
  `Luau.luaM_new`, `Luau.getOpLength`, `Luau.userthread_callback`,
  `Luau.lua_getthreaddata`, `Luau.lua_setthreaddata`, `OpcodeLookupTable`,
  `OpcodeDecodeTable`, and the `Luau.Abi.*` struct fields.
- Optional for class-name lookups: `ClassDescriptor.Name`,
  `ClassDescriptor.NameCString`, `ClassDescriptor.SuperClass`,
  `Instance.ClassName`.
- The zeros in the example are **placeholders** — replace them with the real
  numbers from the iOS dump. Never invent offsets: wrong values are caught by
  diagnostics, but the goal is a real dump for the real build.
- The RVAs in `data/offsets_ios_reference.json` belong to the RobloxLib build
  Leeksov reversed (late 2026). They are **not guaranteed** to match your
  build — Roblox moves them on every update. Compare, do not blindly copy;
  diagnostics will catch a mismatch.

### 1.3 What the builder hands to testers

1. `libUnitedOne.dylib`
2. `unitedone_offsets_ios.json`
3. This guide (`docs/IOS_TESTING.md`)
4. The **exact Roblox version** those two files were made for

---

## Part 2 — Make the patched Roblox IPA and install it

You have a decrypted Roblox IPA, `libUnitedOne.dylib`, and the offset JSON.
Now put the dylib **inside** the Roblox app. Pick **one** method.

### Method A — Sideloadly (easiest, works on Windows or Mac, no terminal)

1. Download **Sideloadly** from `sideloadly.io` and install it on your computer.
2. Connect your iPhone with a USB cable and trust the computer.
3. Drag your **decrypted Roblox `.ipa`** into Sideloadly's IPA box.
4. Enter your Apple ID in the Apple account box.
5. Open **Advanced options** and enable dylib/tweak injection, then add
   **`libUnitedOne.dylib`** (the exact button name depends on the Sideloadly
   version — look for "Add dylib", "Tweak injection" or "Inject dylib").
6. Click **Start**. Enter your Apple ID password (or an app-specific password
   if you use two-factor authentication).
7. Wait until it says **Done**. Sideloadly re-signs the app with your Apple ID
   and installs it on the phone.
8. On the iPhone: **Settings → General → VPN & Device Management** → tap your
   Apple ID → **Trust**.
9. On iOS 16 or newer: **Settings → Privacy & Security → Developer Mode** →
   turn on → restart the phone. (The toggle only appears after installing a
   sideloaded app.)

If Roblox was already installed from the App Store, Sideloadly may ask to
replace it — remove the App Store version first if it refuses.

### Method B — ESign or Feather (on-device, no computer)

Use this if you already have a patched IPA (from the builder), or you can
sign and install directly on the phone.

1. Install **ESign** or **Feather** on the iPhone (their official websites
   explain how to install; you need a certificate — free Apple ID or a paid
   one).
2. **If you were given a patched IPA:** open ESign/Feather → **Import** →
   choose `Roblox-UnitedOne.ipa` → tap it → **Sign** with your certificate →
   **Install**.
3. **If you only have the decrypted IPA and `libUnitedOne.dylib`:**
   - Import the decrypted Roblox IPA into ESign/Feather.
   - Use the app's **dylib injection** feature (in ESign: tap the IPA → **Sign**
     → enable **Inject dylib** / add the dylib file → choose
     `libUnitedOne.dylib`; in Feather look for **Inject dylib** before
     signing).
   - Sign and install.
4. Trust the certificate: **Settings → General → VPN & Device Management** →
   **Trust**. On iOS 16+: enable **Developer Mode** in
   **Settings → Privacy & Security** and restart.

### Method C — Manual patch on Mac/Linux (for the builder)

You need `insert_dylib` and `ldid` (or `codesign` on macOS).

```bash
# 1. Unpack the decrypted IPA
unzip Roblox.ipa -d work

# 2. Check the executable name inside the app
ls work/Payload/Roblox.app/
#    Check Info.plist -> CFBundleExecutable: the launcher is named RobloxPlayer
#    (or Roblox on some builds). The offset set's module is always RobloxLib.

# 3. Copy the dylib into the app bundle
cp libUnitedOne.dylib work/Payload/Roblox.app/libUnitedOne.dylib

# 4. Add a load command so Roblox loads the dylib at launch
insert_dylib --strip-codesig --inplace \
  @executable_path/libUnitedOne.dylib \
  work/Payload/Roblox.app/RobloxPlayer

# 5. Ad-hoc sign (ESign/Sideloadly will re-sign with your certificate anyway)
ldid -S work/Payload/Roblox.app/libUnitedOne.dylib
ldid -S work/Payload/Roblox.app/RobloxPlayer

# 6. Repack the IPA (Payload folder must be at the zip root)
cd work
zip -qry ../Roblox-UnitedOne.ipa Payload
cd ..
```

Install `Roblox-UnitedOne.ipa` with ESign, Feather, Sideloadly, or TrollStore.

### Method D — TrollStore (best if your iOS version supports it)

1. Install **TrollStore** following its official instructions (it uses a
   system bug to give apps permanent signatures — no 7-day expiry).
2. Send `Roblox-UnitedOne.ipa` to the phone and open it with TrollStore →
   **Install**.

### Method E — iOS 27+, no PC, no certificate (SideInstaller + SideStore + LiveContainer)

On iOS 27 TrollStore cannot work. The free on-device route uses your own Apple
ID (7-day signatures, refreshed by SideStore over Wi-Fi):

1. Open **https://sideinstaller.net/install.html** in Safari on the iPhone and
   follow its steps (free App Store apps **a-Shell mini** + **WireGuard**,
   Developer Mode, sign in with your Apple ID). It installs **SideStore** and
   **LiveContainer**. Only use sideinstaller.net — `sideinstaller.com` is fake.
2. Open **LiveContainer** → **Apps** → **+** → import the decrypted Roblox IPA.
3. **Tweaks** tab → **+** → **Create folder** `UnitedOne` → open it → **+** →
   **Import Tweak** → choose `libUnitedOne.dylib`.
4. **Apps** tab → long-press Roblox → **Settings** → **Tweak Folder** →
   `UnitedOne`.
5. Launch Roblox from inside LiveContainer (alternate account), wait 10 seconds
   after joining a game, then Safari → `http://127.0.0.1:38470/`.

LiveContainer runs Roblox inside its own container, so compatibility is not
guaranteed; if Roblox fails to launch there, fall back to Sideloadly on a PC
with a free Apple ID (Method A/C) or a private certificate (Method B).

### Signing facts (so nobody is surprised)

- A **free Apple ID** signature lasts **7 days**. After that Roblox stops
  opening: re-sign/reinstall the same patched IPA (your Roblox login stays in
  the app's data if the same bundle ID is used). Free accounts can have at
  most 3 sideloaded apps at once.
- A **paid Apple Developer certificate** lasts **1 year**.
- **TrollStore** is permanent.
- **Do not update Roblox from the App Store** after patching — the update
  replaces the patched app and changes the offsets. Turn off automatic App
  Store updates for Roblox.

---

## Part 3 — Test on the iPhone (every tester does this)

### 3.1 Launch and open the console

1. Make sure the patched Roblox is installed and you trust its certificate.
2. Open **Roblox**, log in with your **alternate account**, and **join any
   game**. Wait until you are actually in the game (your character loaded).
3. Wait **5–10 seconds** after launch. (UnitedOne starts its console 3
   seconds after the app loads, on purpose, so Roblox finishes launching.)
4. Open **Safari** on the same iPhone and go to:

   ```
   http://127.0.0.1:38470/
   ```

5. You should see a dark page titled **UnitedOne Mobile Test Console**.
   - If Safari says it cannot open the page: wait 5–10 more seconds, tap the
     address bar and reload. Make sure you typed `http://` and the port
     `38470`.
   - If it still fails after 30 seconds, the dylib probably did not load —
     tell the builder (see Part 4 for what to send).

### 3.2 Step-by-step inside the console page

The page has sections numbered 0 to 4. Go in order.

#### Section 0 — Token & status

- The **token** box is filled with `unitedone`. Leave it as is unless the
  builder told you another token.
- Tap **Refresh status**. You will see something like:

```json
{
  "ok": true,
  "attached": false,
  "platform": "ios",
  "offset_platform": "windows",
  "module": "RobloxPlayerBeta.dll",
  "offset_count": 582,
  "data_model": 0,
  "server_port": 38470
}
```

- **`offset_platform: "windows"` is normal at this point.** The built-in
  defaults are from the PC dump until you load the iOS offsets in the next
  step. `"attached": false` is also expected.

#### Section 1 — Offset set

1. Get the **iOS offset JSON** file the builder gave you (for example
   `unitedone_offsets_ios.json`).
2. On the iPhone, open that file (Files app, Notes, or any text viewer),
   **select all** the text and **copy** it.
3. In Safari, tap the big text box under **1. Offset set** and **paste**.
4. Tap **Load offsets**.
5. The result box should show:

```json
{
  "ok": true,
  "platform": "ios",
  "module": "RobloxLib",
  "offset_count": 582
}
```

6. Tap **Refresh status**: `offset_platform` should now say `"ios"` and
   `module` should say `"RobloxLib"`.
7. If you see an error instead:
   - `"JSON"` error → the pasted text is incomplete or not valid JSON. Copy
     the whole file again.
   - `"offset set targets platform ..."` or other message → copy the error
     text and send it to the builder (Part 4).

#### Section 2 — Attach & diagnostics

1. Tap **Attach in-process**.
2. Success looks like:

```json
{
  "ok": true,
  "data_model": 512345678901,
  "place_id": 1818
}
```

   `data_model` is a big memory address (the exact number differs every
   launch). `place_id` is the Roblox game ID of the game you joined.

3. If it fails, you will see a box with `"ok": false` and an `"error"` text.
   **Do not continue.** Copy the error and send it to the builder.
4. Tap **Run diagnostics**. You get a list like:

```json
{
  "ok": true,
  "checks": [
    { "name": "platform.offset_set", "ok": true, "detail": "offset set 'ios', target 'ios'" },
    { "name": "process.in_process", "ok": true, "detail": "in-process (injected) backend" },
    { "name": "module.main", "ok": true, "detail": "base 0x..., size 0x..." },
    { "name": "offsets.required", "ok": true, "detail": "all required paths present" },
    { "name": "offsets.ranges", "ok": true, "detail": "all RVAs inside module bounds" },
    { "name": "datamodel.pointer", "ok": true, "detail": "DataModel at 0x..." },
    { "name": "datamodel.name", "ok": true, "detail": "name 'Game'" },
    { "name": "datamodel.placeid", "ok": true, "detail": "PlaceId 1818" },
    { "name": "taskscheduler.jobs", "ok": true, "detail": "Heartbeat: yes, WaitingHybridScriptsJob: yes" },
    { "name": "luau.entrypoints", "ok": true, "detail": "..." },
    { "name": "luau.globalstate", "ok": true, "detail": "global lua_State at 0x..." }
  ]
}
```

5. **Every check must have `"ok": true`** and the top-level `"ok"` must be
   `true` before you execute anything.
6. Tap **Copy diagnostics** (the text is now on your clipboard) and paste it
   into your notes/message to the builder — even when everything passes.

#### Section 3 — Execute Luau

1. The script box already contains `print("hello from UnitedOne")`.
2. Tap **Execute**. (The game globals receive the environment closures
   `getgenv`, `getrenv`, `loadstring`, `checkcaller`, `iscclosure`,
   `islclosure`, `isexecutorclosure`, `getrawmetatable`, `setrawmetatable`,
   `isreadonly`, `setreadonly`, `makewriteable`, `readfile`, `writefile`,
   `appendfile`, `listfiles`, `isfile`, `isfolder`, `delfile`, `delfolder`,
   `makefolder`, `unitedone_version`, …; try
   `print(loadstring("return 6 * 7")())` or
   `writefile("hello.txt", "hi"); print(readfile("hello.txt"))` too. Scripts
   run with their own `getgenv()` table layered over the game globals, and the
   filesystem functions are sandboxed to `Documents/UnitedOne/workspace` inside
   Roblox's app container.)
3. Success shows:

```json
{ "ok": true, "message": "" }
```

4. An error shows `{ "ok": false, "error": "..." }`. Copy it and send it with
   your diagnostics.

> **Note for the current iOS build (2.751.1608):** Roblox's `luau_load` on iOS
> only accepts **bytecode**, so UnitedOne compiles Luau source on-device with
> the vendored upstream `release/751` compiler, re-encodes the opcodes for this
> build and runs the chunk on the game's own script thread (see
> `docs/IOS_REVERSING_NOTES.md` §7). Plain source in the script box — including
> `loadstring(...)` — executes directly **while you are in a game**: the
> script runs on the game's Luau thread, and on the Roblox home screen the
> game's scripts are idle, so Execute returns `timed out waiting for the game's
> script thread ...`. Join any experience, then tap Execute. If Execute returns
> any other error, copy the exact text and send it with your diagnostics.

#### Section 4 — Log

- Tap **Open log** (in section 0) to see `unitedone.log` — startup messages
  like `test console listening on http://127.0.0.1:38470`.
- Select the text and copy it if the builder asks for the log.

### 3.3 Optional: change the port or token

If port `38470` is already used on your phone or you want a different token,
the builder can create a file `unitedone_config.json` in Roblox's Documents
folder (needs Filza on a jailbroken device, or the builder can bake it in):

```json
{ "port": 38470, "token": "unitedone" }
```

If the port is changed, open `http://127.0.0.1:<new port>/` in Safari.

---

## Part 4 — What to send back (bug report template)

Copy this template into a message to the builder and fill it in. **Always
send at least items 1–7**, even if everything worked (so the builder knows
what passed).

```
UnitedOne iOS test report

1. Tester name / device model (e.g. iPhone 13):
2. iOS version (Settings > General > About):
3. Roblox version (Settings > General > iPhone Storage > Roblox, or App Store page before installing):
4. IPA source (where the decrypted IPA came from):
5. Install method (TrollStore / ESign / Feather / Sideloadly):
6. Offset set file name / hash shown in /status:
7. What happened (worked / failed at step: launch, console, Load offsets, Attach, Diagnostics, Execute):
8. Status JSON (Section 0 > Copy status):
9. Diagnostics JSON (Section 2 > Copy diagnostics):
10. Execute output (Section 3 > Copy output):
11. Log (Section 0 > Open log > select all > copy):
12. Crash log (only if Roblox crashed — see below):
13. Screen recording or screenshots (optional but very helpful):
```

### How to find a Roblox crash log on iPhone

1. Open **Settings** → **Privacy & Security** → **Analytics & Improvements**
   → **Analytics Data**.
2. Search for **Roblox**.
3. Open the newest entry (files ending in `.ips`), tap the **Share** button,
   and send it to the builder.
4. Also say **when** it crashed: at launch, when opening the console, when
   tapping **Attach**, or when tapping **Execute**.

---

## Part 5 — Troubleshooting (what to do when something goes wrong)

| What you see | What it usually means | What to do |
|---|---|---|
| Roblox closes right after tapping its icon | Wrong dylib architecture (simulator build instead of arm64 device build), signing problem, or the IPA was not decrypted | Reinstall with ESign/Feather/Sideloadly (they re-sign); make sure the builder gave you the `libUnitedOne.dylib` from the iOS build. UnitedOne itself does nothing during Roblox's startup, so an immediate launch crash is almost always the install, not the code. Send the crash log. |
| Roblox opens, but Safari cannot open `127.0.0.1:38470` | Console not started yet, dylib not inside the app, or port conflict | Wait 10 seconds and reload. If it still fails, reinstall the patched IPA. Ask the builder whether the dylib was actually injected. |
| Console loads, status shows `offset_platform: "windows"` | You haven't loaded the iOS offsets yet | Paste the iOS offset JSON in Section 1 and tap **Load offsets**. |
| **Load offsets** says JSON error | Incomplete copy/paste | Copy the entire `.json` file again; it must start with `{` and end with `}`. |
| **Load offsets** succeeds, but status still says `windows` | You pasted the PC offsets (the file from `data/reference` is Windows!) | Use the iOS offset file from the builder. |
| **Attach** says `offset set targets platform 'windows' but the target process is 'ios'` | The PC defaults are still loaded | Load the iOS offset JSON first (Section 1). |
| **Attach** says `module 'RobloxLib' not found` | The offset set's module name doesn't match, or `RobloxLib.framework` isn't loaded in this app | Send the error text — it lists the modules actually loaded. The builder must set `module` and `hyperion_module` to `RobloxLib` in the offset JSON (and check the IPA really contains `Roblox.app/Frameworks/RobloxLib.framework`). |
| **Attach** says `offset set does not match module 'RobloxLib' (size ...)` | The offsets are for a different Roblox build (RVAs are outside RobloxLib) | You need offsets dumped from the exact Roblox version installed. Send your Roblox version to the builder. |
| **Attach** says `module 'RobloxPlayer' not found` | You loaded an old offset JSON that still uses the app name instead of the VM framework | Use the offset JSON with `"module": "RobloxLib"` (the Luau VM lives in `RobloxLib.framework/RobloxLib`). |
| **Attach** works, diagnostics fails `luau.entrypoints` | `Luau.lua_newthread`, `Luau.luau_load`, `Luau.luaL_tolstring`, or both `Luau.lua_pcall` / `Luau.lua_resume` are missing, or point to non-executable memory | Send diagnostics JSON. The builder adds the missing Luau entries with the right RVAs from the iOS dump (see `data/offsets_ios_reference.json` for the expected paths). |
| Diagnostics fails `luau.globalstate` | `ScriptContext.GlobalState` (field offset) is missing from the offset set | Send diagnostics JSON. The builder adds it. |
| Diagnostics fails `datamodel.name` / `datamodel.placeid` / `taskscheduler.jobs` | The offsets don't match this Roblox version | Send diagnostics JSON + Roblox version. |
| **Execute** says error on iOS (e.g. bytecode/`luau_load` error) | Expected in the current build: Roblox's iOS `luau_load` takes bytecode, not source, and the bytecode pipeline isn't wired yet | Not a tester mistake. Send the error text with your diagnostics — Attach + all-green diagnostics is the success criterion for this round. |
| **Execute** says error or nothing happens on Android/PC | Diagnostics weren't all green, or the script has an error | Run diagnostics first; make sure every check is `"ok": true`. Send the error text. |
| Roblox stops opening after about 7 days | Free Apple ID signature expired | Reinstall/re-sign the same patched IPA with ESign/Feather/Sideloadly. |
| Roblox updated itself and everything broke | The App Store update replaced the patched app and changed the offsets | Turn off automatic App Store updates. Reinstall the patched IPA and use offsets matching that version. |

**Golden rule:** if diagnostics are not all green, **do not press Execute**.
The backend is designed to fail safely instead of crashing Roblox, but only
when the offset set matches the running Roblox build.

---

## Part 6 — FAQ

**Do I need a jailbreak?**
No. A sideloaded IPA with the dylib injected (Sideloadly, ESign, Feather,
TrollStore) works without a jailbreak. Jailbreak/Filza is only convenient for
dropping files into Roblox's Documents folder.

**Will my Roblox account get banned?**
Modifying Roblox breaks Roblox's rules and can get an account banned. Use an
alternate account you don't care about.

**Why does the console say `windows` at first?**
The built-in default offsets in the library come from the supplied PC dump.
They are only placeholders until you load the iOS offset JSON.

**Why can't I just attach without an iOS offset set?**
PC offsets are memory positions for a different program (`RobloxPlayerBeta.dll`
on Windows x64). On iOS the Luau VM lives in `RobloxLib.framework/RobloxLib`
(arm64) with different positions, and there is no Hyperion/Byfron. Using PC
numbers on iOS would point at random memory and crash the game, so UnitedOne
refuses to attach until the platform and ranges match.

**Where do iOS offsets come from?**
Someone with the dumper tool runs it on the exact iOS Roblox version and
produces the same schema of offsets. The repo generator can turn a same-format
dump into the JSON (`node tools/gen_offsets.mjs ... ios RobloxLib RobloxLib ...`).
`data/offsets_ios_reference.json` holds Luau-side reference values from
Leeksov/roblox-ios-executor's ABI spec for cross-checking. Offsets change with
every Roblox update.

**Why does this guide say `RobloxLib` instead of `RobloxPlayer`?**
Because the code UnitedOne talks to — the Luau VM — is not in the app
executable on iOS. It is inside the bundled framework
`Roblox.app/Frameworks/RobloxLib.framework/RobloxLib`. The app executable is
only a launcher. Recent iOS executor research confirmed this layout.

**Does Execute work on iOS yet?**
Not end-to-end yet. Roblox's `luau_load` on iOS expects **bytecode**, not
source, and Roblox permutes Luau opcodes and reshuffles Luau struct layouts
per build. UnitedOne's core has the pieces started (`lua_pcall` preferred over
`lua_resume`, `ScriptEngine::executeBytecode`, the iOS reference offsets), but
the bytecode compiler + opcode re-encoder + `luau_load` capture hook +
VM-thread execution pipeline still has to be built. That is why this round's
test target is Attach + diagnostics.

**What is `data/offsets_ios_reference.json`?**
A 100-entry Luau-side reference (function RVAs + struct field offsets) adapted
from Leeksov/roblox-ios-executor's `docs/ABI_SPEC.md` (MIT). It is a
cross-check for your own iOS dump, not a ready offset set — it has no
DataModel/TaskScheduler entries and its channel/hash are placeholders. Run
`node tools/check_offsets.mjs data/offsets_ios_reference.json` to see exactly
what is still missing.

**Can I use an iPad?**
Yes — the steps are identical. Use the arm64 dylib.

**Is the console visible to other people or to the internet?**
No. It listens only on `127.0.0.1` (the phone itself) and is protected by the
token for all actions that change anything.

**Does it work offline?**
The console works offline (it is local), but Roblox itself needs internet to
join a game, so you need to be online.

**Why 3 seconds delay before the console starts?**
So Roblox finishes launching first. The dylib's startup code does nothing
during load except schedule that delayed start — that avoids crashing Roblox
while it boots.

**What if the builder changes the token?**
Type the new token into the token box at the top of the console page before
tapping buttons.

---

## Part 7 — One-page checklist (print this)

```
UNITEDONE iOS TEST — QUICK CHECKLIST

BEFORE
[ ] Alternate Roblox account ready
[ ] Patched Roblox IPA installed (TrollStore / ESign / Feather / Sideloadly)
[ ] Certificate trusted (Settings > General > VPN & Device Management)
[ ] Developer Mode ON if iOS 16+ (Settings > Privacy & Security > Developer Mode)
[ ] iOS offset JSON from builder ready on the phone

TEST
[ ] Launch Roblox, log in with alt account, join any game, wait for character
[ ] Wait 5-10 seconds
[ ] Safari -> http://127.0.0.1:38470/
[ ] Section 0: token = unitedone, Refresh status -> attached:false (normal)
[ ] Section 1: paste iOS offset JSON -> Load offsets -> ok:true, platform:ios, module:RobloxLib
[ ] Section 0: Refresh status -> offset_platform:ios, module:RobloxLib
[ ] Section 2: Attach in-process -> ok:true, data_model non-zero, place_id shown
[ ] Section 2: Run diagnostics -> top-level "ok": true, EVERY check ok:true
[ ] Section 2: Copy diagnostics -> paste into your notes
[ ] Section 3: Execute -> ok:true (on iOS this is expected to error until the bytecode pipeline lands; send the error text anyway)
[ ] Section 0: Copy status, Open log -> copy log if needed

REPORT (always send)
[ ] Status JSON + Diagnostics JSON + Execute output + Log
[ ] Device model, iOS version, Roblox version, install method
[ ] Crash .ips file if Roblox crashed (Settings > Privacy & Security >
    Analytics & Improvements > Analytics Data > search Roblox)
```

---

## Appendix A — Console HTTP endpoints

| Method | Path | Token required | What it does |
|---|---|---|---|
| GET | `/` | no | The Safari test console page |
| GET | `/status` | no | JSON: attached, platform, module, offsets, bases, data_model, place_id, game_loaded, identity, server_port |
| GET | `/diagnostics` | no | Self-test JSON (HTTP 409 if not attached) |
| GET | `/offsets` | no | Current offset set JSON |
| GET | `/log` | no | Contents of `unitedone.log` (404 until the log exists) |
| GET | `/opcodes` | no | Opcode map state: `loaded`, `identity`, and `standard_to_wire` (256 values) once loaded |
| POST | `/load-offsets` | yes | Body = offset set JSON; applies it (only before attach) |
| POST | `/attach` | yes | Attaches in-process (iOS injected dylib) |
| POST | `/opcodes/load` | yes | Reads `OpcodeLookupTable` + `OpcodeDecodeTable` from the attached module and builds the standard↔wire opcode map |
| POST | `/bytecode/encode` | yes | Body = raw Luau bytecode chunk; returns `{"ok":true,"version":N,"types_version":N,"protos":N,"size":N,"hex":"..."}` with every instruction opcode rewritten to the build's wire numbering |
| POST | `/execute-bytecode` | yes | Body = raw Luau bytecode chunk (standard opcodes); encodes it with the loaded opcode map and runs it through `luau_load` on the attached process |
| POST | `/execute` | yes | Body = Luau source or compiled bytecode chunk (`luau-compile --binary`, version 14); compiled chunks are re-encoded with the loaded opcode map and run via `luau_load` + `lua_resume`. On iOS `luau_load` only accepts bytecode — source text fails at load time |

Token is sent as header `X-UnitedOne-Token: <token>` or query `?token=<token>`.
The server binds `127.0.0.1` only.

## Appendix B — iOS offset JSON (full shape)

The complete template lives in `data/offsets_ios.example.json`. Minimal shape:

```json
{
  "schema": "unitedone.offsets/1",
  "platform": "ios",
  "module": "RobloxLib",
  "hyperion_module": "RobloxLib",
  "channel": "<Roblox channel>",
  "hash": "<dump hash>",
  "entries": {
    "DataModel.Children": 0,
    "DataModel.FakeDataModelToDataModel": 0,
    "DataModel.GameLoaded": 0,
    "DataModel.PlaceId": 0,
    "DataModel.ScriptContext": 0,
    "FakeDataModel.RealDataModel": 0,
    "FakeDataModel.Pointer": { "kind": "rva", "value": 0 },
    "Instance.Name": 0,
    "Instance.NameString": 0,
    "Instance.Parent": 0,
    "Instance.ClassDescriptor": 0,
    "TaskScheduler.Pointer": { "kind": "rva", "value": 0 },
    "TaskScheduler.JobStart": 0,
    "TaskScheduler.JobEnd": 0,
    "TaskScheduler.JobName": 0,
    "TaskScheduler.JobTypeName": 0,
    "TaskScheduler.TargetFps": { "kind": "rva", "value": 0 },
    "FFlags.GetFFlag": { "kind": "rva", "value": 0 },
    "FFlags.SetFFlag": { "kind": "rva", "value": 0 },
    "FFlags.Registry": { "kind": "rva", "value": 0 },
    "Luau.luau_load": { "kind": "rva", "value": 0 },
    "Luau.lua_pcall": { "kind": "rva", "value": 0 },
    "Luau.lua_resume": { "kind": "rva", "value": 0 },
    "Luau.luaL_tolstring": { "kind": "rva", "value": 0 },
    "Luau.lua_newthread": { "kind": "rva", "value": 0 },
    "Luau.luaE_newthread": { "kind": "rva", "value": 0 },
    "Luau.luaD_resume": { "kind": "rva", "value": 0 },
    "Luau.luaF_newproto": { "kind": "rva", "value": 0 },
    "Luau.luaF_newLclosure": { "kind": "rva", "value": 0 },
    "Luau.luaF_newCclosure": { "kind": "rva", "value": 0 },
    "Luau.luaS_newlstr": { "kind": "rva", "value": 0 },
    "Luau.luaH_new": { "kind": "rva", "value": 0 },
    "Luau.luaH_clone": { "kind": "rva", "value": 0 },
    "Luau.luaD_reallocstack": { "kind": "rva", "value": 0 },
    "Luau.luaD_reallocCI": { "kind": "rva", "value": 0 },
    "Luau.luaD_reserve": { "kind": "rva", "value": 0 },
    "Luau.luaM_newgco": { "kind": "rva", "value": 0 },
    "Luau.luaM_new": { "kind": "rva", "value": 0 },
    "Luau.getOpLength": { "kind": "rva", "value": 0 },
    "Luau.userthread_callback": { "kind": "rva", "value": 0 },
    "Luau.lua_getthreaddata": { "kind": "rva", "value": 0 },
    "Luau.lua_setthreaddata": { "kind": "rva", "value": 0 },
    "OpcodeLookupTable": { "kind": "rva", "value": 0 },
    "OpcodeDecodeTable": { "kind": "rva", "value": 0 },
    "ScriptContext.GlobalState": { "kind": "offset", "value": 0 },
    "ClassDescriptor.Name": { "kind": "offset", "value": 0 },
    "ClassDescriptor.SuperClass": { "kind": "offset", "value": 0 }
  }
}
```

Every zero above is a placeholder for a real value from an iOS dump of the
exact Roblox build. `data/offsets_ios.example.json` also lists the optional
`Luau.Abi.*` struct fields. The full path list of the schema is visible in
`data/offsets_pc_0.751.0.json` (582 paths).

## Appendix C — Builder command reference

```bash
# Regenerate PC offsets from the reference dump (unchanged default)
node tools/gen_offsets.mjs

# Regenerate the iOS Luau reference (from Leeksov ABI_SPEC values)
node tools/ios_reference_offsets.mjs

# Convert an iOS dump in the same format into an iOS offset set JSON
node tools/gen_offsets.mjs ios_dump.txt include/unitedone/offsets_ios.hpp \
  data/unitedone_offsets_ios.json ios RobloxLib RobloxLib ios_current

# Validate any offset set before sharing it (RESULT: READY required)
node tools/check_offsets.mjs data/unitedone_offsets_ios.json
node tools/check_offsets.mjs data/offsets_ios_reference.json
node tools/check_offsets.mjs data/offsets_ios.example.json

# Assemble the tester bundle folder (dylib + offsets + guide + VERSION.txt)
node tools/make_tester_bundle.mjs \
  --dylib build-ios/Release-iphoneos/libUnitedOne.dylib \
  --offsets data/unitedone_offsets_ios.json

# Build the iOS dylib (macOS + Xcode)
cmake -B build-ios -G Xcode -DCMAKE_SYSTEM_NAME=iOS \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 \
  -DUNITEDONE_BUILD_TESTS=OFF
cmake --build build-ios --config Release
# -> build-ios/Release-iphoneos/libUnitedOne.dylib

# Host checks (Windows)
scripts\build.bat

# Host checks (WSL/Linux)
wsl bash tools/wsl_test.sh

# Apple code-path compile check (arm64 + arm64e)
wsl bash tools/ios_check/check_apple_paths.sh
```

## Appendix D — Sources and credits

UnitedOne's iOS understanding was adapted from these public projects; credit
belongs to their authors:

- **Leeksov/roblox-ios-executor** — https://github.com/Leeksov/roblox-ios-executor
  (MIT; `docs/ABI_SPEC.md`, `docs/REVERSING.md`, `CREDITS.md`; based on work
  by @ra1nbolt). Source of the iOS Luau reference RVAs and struct ABI offsets
  in `data/offsets_ios_reference.json` and `tools/ios_reference_offsets.mjs`.
- **Leeksov/roblox-ios-research** — https://github.com/Leeksov/roblox-ios-research
  (anti-cheat findings on iOS: anti-tamper + server-side validation, no
  Hyperion in RobloxLib).
- **shiedless/roblox-ios-luau-vm-notes** —
  https://github.com/shiedless/roblox-ios-luau-vm-notes (older-build Luau
  function addresses and `lua_State` layout notes).

These reference values are tied to the RobloxLib builds those authors
reversed. Always re-verify against the exact Roblox build you are testing.
