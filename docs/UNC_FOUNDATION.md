# UNC / sUNC foundation map

Goal: a mobile executor environment that passes 100% of UNC and sUNC, on top of the UnitedOne mobile core. This document tracks which backend pieces exist today and what the Luau-side environment still needs.

Legend: **Ready** = implemented in the C++ core and host-tested; **Partial** = core primitives exist, Lua binding/signature validation pending; **Pending** = not started.

| UNC family | Examples | Backend status | Foundation in place | Next step |
|---|---|---|---|---|
| Execution | `loadstring`, `dofile`, `loadfile` | Partial | `ScriptEngine` (`lua_newthread` → `luau_load` → `lua_pcall`/`lua_resume` → `luaL_tolstring`), `ScriptEngine::executeBytecode`, `InProcessVmBackend`, chunk naming, yield/error reporting | Register `loadstring` as a C closure in the executor env; validate `Luau.lua_newthread`, `Luau.lua_pcall` + `ScriptContext.GlobalState` on device; build the iOS bytecode compiler + opcode re-encoder + `luau_load` capture hook (`docs/IOS_REVERSING_NOTES.md`) |
| Environment | `getgenv`, `getrenv`, `getsenv`, `getreg` | Partial | `Environment::globalEnvironment` / `bindGlobalEnvironment`, `LuauVm` global state | Lua table creation in the VM; bind per-state executor table |
| Identity / context | `getthreadidentity`, `setthreadidentity`, `getidentity`, `setidentity`, `getcontext` | Partial | `Environment::identity`, `VmBackend::identity`, `RobloxThread.IdentityPtr` / `Capabilities` / `GetCapabilities` offsets | Thread-context read/write glue in the VM |
| Closure introspection | `checkcaller`, `islclosure`, `iscclosure`, `isexecutorclosure`, `clonefunction`, `newcclosure`, `getscriptclosure`, `getcallingscript`, `debug.info`, `debug.getinfo` | Pending | `Luau.luaF_newLclosure`, `luaVM_load`, `luaD_preparefinalize`, `luaF_newproto`, `lua_pushthread`, `currfuncname`, `getfunc` offsets | C-closure wrapper tracking (executor closure set) + stack walking in the VM |
| Function hooks | `hookfunction`, `restorefunction`, `hookmetamethod`, `getnamecallmethod`, `setnamecallmethod` | Partial | `executor::HookRegistry` (record/find/restore), `Luau` closure/proto offsets, `Signal` connection offsets | Bytecode/closure patching + `__namecall` hook in the VM |
| Raw metatables | `getrawmetatable`, `setrawmetatable`, `setreadonly`, `isreadonly`, `makewriteable` | Pending | `Luau.luaH_*`, `luaT_gettm`, `luaV_gettable/settable` offsets | Implement table/metatable flag manipulation |
| Garbage collector | `getgc`, `getgco`, `collectgarbage` | Pending | `Luau.gcstep`, `markroot`, `propagatemark`, `dumpgco`, `freeobj`, `luaC_*` offsets | Walk the Luau GC object list |
| Instances | `getinstances`, `getnilinstances`, `getloadedmodules`, `getinstancedata` | Partial | `Instance` traversal (`name`, `parent`, `children`, `descendants`, `findFirstChild`, `path`), `DataModel` chain | Instance registry walk via `Instance.BucketMask` / `PropertyMap`; Lua bindings |
| Signals | `getconnections`, `firesignal`, `fireclickdetector`, `firetouchinterest`, `fireproximityprompt`, `fireloot` | Partial | `SignalInspector::connections` (enabled / once / disconnected / thread / ref ids), `Signals.*` call offsets, `SignalSlot` layout | Validate connection-list walk on device; wrap `Signals.FireServer`, `InvokeServer`, `FireTouchInterest`, … |
| Filesystem | `readfile`, `writefile`, `appendfile`, `listfiles`, `isfile`, `isfolder`, `delfile`, `delfolder`, `makefolder` | Ready (C++/C ABI) | `SandboxFilesystem` with traversal/absolute-path rejection, tested via C ABI | Register Lua bindings that call the C ABI |
| HTTP | `request`, `http_request`, `http.get/post/...` | Partial | `Environment::http` + `HttpHandler` bridge, C ABI `u1_http_request` | App installs native transport (iOS `NSURLSession`, Android `OkHttp`); Lua binding + `http` table |
| Clipboard | `setclipboard`, `getclipboard`, `toclipboard` | Partial | `Environment::setClipboard` + handler, `clipboard()`, C ABI | App installs platform clipboard handler; Lua binding |
| Script assets | `getcustomasset`, `getscriptbytecode`, `getscripthash` | Pending | `Scripts.LocalBytecode` / `ModuleBytecode`, `Bytecode.Pointer/Size`, `Luau.luaC_dump` offsets | Asset store in workspace + bytecode extraction |
| FFlags | `getfflag`, `setfflag` | Partial | `FFlags` resolved `GetFFlag`/`SetFFlag` pointers + in-process bool access, registry offsets | Validate ABI on device; registry enumeration |
| Task scheduler | `setfpscap` | Partial | `TaskScheduler` jobs, `TargetFps` address, `FrameDelay` | In-process write helper + Lua binding |
| Input / misc | `mouse1click`, `mousemoverel`, `keypress`, `keyrelease`, `isrbxactive`, `isgameactive`, `setfpscap` | Pending | — | Platform input injection + window state |

## Execution pipeline (real backend)

1. `Game::attach(process, offsets)` resolves `module` (iOS `RobloxLib` — the Luau VM lives in `RobloxLib.framework/RobloxLib`, no Hyperion on iOS; Android `libroblox.so`) and `hyperion_module` bases.
2. `LuauVm::fromGame` resolves `Luau.*` RVAs into typed function pointers and reports missing ones (`lua_newthread`, `lua_pcall`/`lua_resume`, `luaL_tolstring` are expected to come from the mobile offset set).
3. `LuauVm::globalState` reads `ScriptContext.GlobalState` (or `DataModel.GlobalState`) from the offset table.
4. `InProcessVmBackend::available` fails with an explicit list of missing entry points or if UnitedOne is not in-process.
5. `ScriptEngine::execute`: `lua_newthread` → `luau_load(thread, chunk, data, len, 0)` → `lua_pcall(thread, argCount, 0, 0)` (falls back to `lua_resume(thread, nullptr, 0)` when `lua_pcall` is absent); errors are stringified with `luaL_tolstring(thread, -1, nullptr)`. On 2.751.1608 the game VM's `lua_State*` is the XOR-obfuscated field `ScriptContext+0x3e8` (key = low 32 bits of the field address). `ScriptEngine::executeBytecode` feeds precompiled bytecode — required on iOS, where Roblox's `luau_load` takes bytecode and permutes opcodes per build. The host compiles scripts with upstream Luau `release/751` `luau-compile --binary`, `POST /opcodes/load` reads `OpcodeLookupTable`/`OpcodeDecodeTable` from the attached process, `parseLuauBytecode` (versions 3..14) locates every proto's code array, and `encodeBytecodeForBuild` rewrites the opcode bytes to the build's wire numbering before `luau_load`. The `luau_load` capture hook / VM-thread dispatch is still pending.

## Device validation checklist (iOS first)

- [x] Load the iOS offset set (`platform: "ios"`, `module: "RobloxLib"`, `hyperion_module: "RobloxLib"`) and confirm `Game::attach` finds the framework via `_dyld`. Run `node tools/check_offsets.mjs <file>` first; `data/offsets_ios_reference.json` holds 100 Luau-side reference entries from Leeksov/roblox-ios-executor's MIT ABI spec. **Verified on device 2026-12-31 with `data/offsets_ios_2_751_1608.json`.**
- [x] Confirm `FakeDataModel.Pointer` → `RealDataModel` chain and `DataModel.PlaceId` against a live place. **Verified: PlaceId 132335197074703 in-game.**
- [x] Confirm `Instance.Name` is a pointer to a libc++ `std::string` (`NameString = 0x8`) and children vector stride is 16. **Verified on 2.751.1608 with the LLVM 18+ libc++ layout (`NameString = 0`): reads `LuaApp` on the home screen, `Ugc` in-game; 390 children.**
- [ ] Add and verify `ClassDescriptor.Name` / `SuperClass` offsets for class-name queries.
- [x] Add `Luau.lua_newthread`, `Luau.lua_pcall` (or `lua_resume`), `Luau.luaL_tolstring` and the global state field; confirm `runSelfTest()` reports `luau.entrypoints` + `luau.globalstate` ok. **Verified on 2.751.1608: `ScriptContext.GlobalStateXor = 0x3e8` (XOR-obfuscated `lua_State*`), entry points in executable memory, bytecode compiled with upstream `luau-compile` (v14) runs on the live game VM and error text comes back through `luaL_tolstring`.**
- [ ] Validate `SignalInspector::connections` against a known `RemoteEvent`/`Part.Touched` signal.
- [ ] Validate `FFlags::getBool` / `setBool` ABI and `TaskScheduler::targetFps` (FFlags offsets not yet in the 2.751.1608 set).
- [ ] Repeat the same checks on Android (`libroblox.so`, external `/proc/<pid>/mem` or injected self process).

## Hardening & test console (added)

- **Mismatch protection**: `Game::attach` rejects platform mismatches and out-of-range RVAs before any memory is touched or function called; `Game::isExecutableAddress` gates every resolved function pointer (`Game::function`, `FFlags`, `LuauVm::invalidEntryPoints`, `InProcessVmBackend::available`).
- **Diagnostics**: `Game::runSelfTest()` returns a read-only `SelfTestReport` (JSON + summary) covering platform, modules, required offsets, RVA ranges, DataModel chain, PlaceId/GameLoaded, ScriptContext, TaskScheduler jobs, FFlags registry, Luau entry points, global state and pointer auth. Exposed as `u1_run_self_test` and `GET /diagnostics`.
- **iOS test console**: `LocalHttpServer` + `u1_server_start(ctx, 38470, "unitedone")` serves a Safari console page (`GET /`) with status, offset loading, attach, diagnostics and Luau execution; `ios/UnitedOneBootstrap.mm` auto-starts it 3 seconds after the dylib loads and logs to `Documents/unitedone.log`.
- **Pointer authentication**: `stripPointer` / `makeFunctionPointer` apply `ptrauth` on arm64e Apple targets; all pointer dereferences in `Game`/`Instance` strip data pointers first.
- **Wait helpers**: `Game::waitForDataModel(ms)` / `waitForGameLoaded(ms)` for attach timing after injection.
