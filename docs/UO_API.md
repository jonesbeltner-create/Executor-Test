# `uo.*` — UnitedOne's own API

`uo` is UnitedOne's custom function library, available as a global in every
executor script (`getgenv().uo` is the same table). It complements the
standard executor API with script-side helpers and process-level tools that
normally need server-side or native privileges: raw memory access, pattern
scanning, protected closures and full instance-tree serialization.

Every function is implemented natively in the dylib (no Lua shims, no mocks)
and is safe to call from any executor thread.

## Core

| Member | Type | Description |
| --- | --- | --- |
| `uo.name` | `string` | Always `"UnitedOne"`. |
| `uo.version` | `string` | Executor API version (`"1.0"`). |
| `uo.build` | `string` | Build id of the loaded dylib (`YYYYMMDDHHMM-<commit>`). |
| `uo.platform` | `string` | `"ios"`, `"android"`, `"windows"`, `"macos"` or `"linux"`. |
| `uo.info()` | `function` | Returns `{ name, version, build, platform, executor }`. |

```lua
local info = uo.info()
print(info.name, info.version, info.build, info.platform)
```

## `uo.time`

| Function | Description |
| --- | --- |
| `uo.time.now()` | Unix time in seconds (double, millisecond precision). |
| `uo.time.highres()` | Monotonic seconds since the dylib started (for profiling). |
| `uo.time.bench(fn, iterations?)` | Calls `fn()` `iterations` times (default 1000) and returns the average seconds per call. |

```lua
local perCall = uo.time.bench(function() local t = {} for i = 1, 100 do t[i] = i end end, 500)
print(string.format("%.3f ms per call", perCall * 1000))
```

`fn` must not yield; an error inside `fn` propagates to the caller.

## `uo.bytes`

| Function | Description |
| --- | --- |
| `uo.bytes.hex(data)` | Lower-case hex encoding of a byte string. |
| `uo.bytes.unhex(hex)` | Decodes a hex string (throws on odd length or invalid digits). |

```lua
assert(uo.bytes.hex("\1\171\255") == "01abff")
assert(uo.bytes.unhex("01abff") == "\1\171\255")
```

## `uo.json`

| Function | Description |
| --- | --- |
| `uo.json.encode(value)` | Encodes a Lua value to compact JSON. Arrays are tables with keys `1..n`, objects are tables with string keys, empty tables encode as `[]`. Throws on unsupported types (functions, userdata, mixed keys) and on nesting deeper than 64 levels. |
| `uo.json.decode(text)` | Parses JSON into Lua values (`null` becomes `nil`). Throws with the parser error on malformed input. |

```lua
local text = uo.json.encode({ name = "UnitedOne", flags = { true, false }, version = 1 })
local data = uo.json.decode(text)
assert(data.name == "UnitedOne" and data.flags[2] == false and data.version == 1)
```

Both directions work without `HttpService`, so they can be used in `task.spawn`
loops and before the game finishes loading.

## `uo.mem` — raw process memory

All addresses are plain numbers (double). Reads are validated against the
process memory map: an unmapped address returns `nil` (reads) or `false`
(writes) instead of faulting the game.

| Function | Description |
| --- | --- |
| `uo.mem.base(name?)` | Load address of the main executable (`"Roblox"` on iOS, `"libroblox.so"` on Android, `"RobloxPlayerBeta.exe"` on Windows) or of the named module. |
| `uo.mem.modules()` | Array of `{ name, base, size }` for every loaded module. |
| `uo.mem.read(address, size)` | Reads `size` bytes (max 16 MiB) into a string, or `nil`. |
| `uo.mem.write(address, data)` | Writes a byte string into writable memory, returns `true`/`false`. |
| `uo.mem.readstring(address, maxLength?)` | Reads a NUL-terminated C string (default max 256 bytes). |
| `uo.mem.find(start, size, pattern, mask?)` | Scans `size` bytes from `start` for `pattern` (`mask` bytes select compared bits, default all `0xFF`). Returns the first address or `nil`. |
| `uo.mem.readu8/u16/u32/u64(address)` | Little-endian unsigned reads (`nil` when unreadable). |
| `uo.mem.readf32/f64(address)` | Little-endian float reads (`nil` when unreadable). |
| `uo.mem.writeu8/u16/u32/u64(address, value)` | Little-endian writes, returns `true`/`false`. |
| `uo.mem.writef32/f64(address, value)` | Little-endian float writes, returns `true`/`false`. |

```lua
local base = uo.mem.base()
print(string.format("Roblox loaded at 0x%x", base))
local head = uo.mem.read(base, 4)
print("Mach-O magic:", uo.bytes.hex(head))

-- Find an ASCII string inside the main module's first MiB and patch a byte.
local hit = uo.mem.find(base, 0x100000, "Roblox")
if hit then
  print("found Roblox at", string.format("0x%x", hit))
end

-- Read/write a 32-bit field.
local modules = uo.mem.modules()
print(#modules, "modules loaded")
```

`uo.mem.write*` only touches pages the process already maps as writable; code
pages cannot be modified through this API.

## `uo.fn` — protected closures

`hookfunction` and `hookmetamethod` can replace any closure other scripts can
reach. `uo.fn.protect` clones a function and anchors the clone in a private
registry, so hooks placed on the original never affect the protected copy —
useful for libraries that want to keep a trusted implementation of a global
(for example `game.HttpGet`, `Instance.new`, or an anti-cheat callback).

| Function | Description |
| --- | --- |
| `uo.fn.protect(fn)` | Returns a protected clone of `fn` (Lua and C closures supported). |
| `uo.fn.isprotected(fn)` | `true` when `fn` is a closure returned by `uo.fn.protect`. |
| `uo.fn.bench(fn, iterations?)` | Same as `uo.time.bench`. |

```lua
local trustedHttpGet = uo.fn.protect(game.HttpGet)
hookfunction(game.HttpGet, function() return "tampered" end)
assert(game.HttpGet(game, "http://example.com") == "tampered")
assert(trustedHttpGet(game, "http://example.com") ~= "tampered")
assert(uo.fn.isprotected(trustedHttpGet))
```

## `uo.instance` — instance inspection without offset tables

These helpers resolve properties through the engine's own instance `__index`
closure, so they keep working across Roblox updates and never read raw
instance memory.

| Function | Description |
| --- | --- |
| `uo.instance.name(inst)` | `inst.Name`. |
| `uo.instance.class(inst)` | `inst.ClassName`. |
| `uo.instance.parent(inst)` | `inst.Parent` (instance or `nil`). |
| `uo.instance.get(inst, property)` | Any readable property by name. |
| `uo.instance.path(inst)` | Full dotted path, e.g. `"game.Workspace.Model.Part"`. |
| `uo.instance.children(inst)` | `inst:GetChildren()` as a table. |
| `uo.instance.descendants(inst)` | `inst:GetDescendants()` as a table. |
| `uo.instance.find(inst, name)` | `inst:FindFirstChild(name)`. |
| `uo.instance.serialize(inst, depth?)` | Recursive snapshot: `{ Name, ClassName, Children = { ... } }` (default depth 1, max 8, up to 5000 nodes). |

```lua
local player = game:GetService("Players").LocalPlayer
print(uo.instance.path(player.Character))          -- game.Workspace.<name>
local tree = uo.instance.serialize(workspace, 2)
print(tree.Name, tree.ClassName, #tree.Children)
```

## Notes

- `uo.mem.*` addresses are doubles: exact up to 2^53, which covers every
  address in the 48-bit user address space.
- `uo.json.decode` maps JSON `null` to `nil`; in arrays this leaves holes
  (`#table` may stop before the hole).
- `uo.instance.*` throws `instance access is unavailable` if the instance
  metatable was not found at attach time (for example when the executor is
  attached before the DataModel exists).
