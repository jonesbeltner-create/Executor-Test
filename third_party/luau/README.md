# Vendored Luau (release/751)

Upstream: https://github.com/luau-lang/luau
Commit: `658989e5a686c2983fc47bbf28c20a4733aef232` ("Sync to upstream/release/751 (#3207)")
License: MIT (see `LICENSE.txt`; `VERSION.txt` records the commit)

## Why it is vendored

Roblox 2.751.1608 ships no Luau source compiler (`luau_load` only accepts
bytecode), so the executor compiles Luau source on-device with the upstream
compiler. The device build is `release/751`, so the vendored tree is pinned to
the same tag to keep the emitted bytecode (version 14, type version 3) in the
exact format the in-process loader accepts.

`src/luau_compiler.cpp` calls `Luau::compile` from here; `tests/test_main.cpp`
asserts that its output is byte-identical to upstream
`luau-compile --binary -O2 -g0`.

## What is included

Only the compiler pipeline needed for `Luau::compile`:

- `Common/{include,src}` — `Common.h`, `Bytecode.h`, `StringUtils`, ...
- `Ast/{include,src}` — lexer, parser, AST
- `Bytecode/{include,src}` — bytecode builder and target
- `Compiler/{include,src}` — `Compiler.h`, `luacode.h` (`luau_compile`)

Not included: `VM/`, `Analysis/`, `CodeGen/`, `CLI/`, `Tests/`, `REPL/` —
the runtime side comes from the host app's own `RobloxLib` (see
`docs/IOS_REVERSING_NOTES.md` §7).

## Building

`CMakeLists.txt` compiles the sources listed in `UNITEDONE_LUAU_SOURCES` into
the static library `unitedone_luau` (C++17, warnings off on MSVC);
`tools/ios_cross/build_ios_dylib_wsl.sh` compiles the same files for arm64 iOS
with `-w` and links them into `libUnitedOne.dylib`.

## Updating

Run `.scratch/vendor_luau.sh` against a checkout of the upstream repo at the
desired tag, then update `VERSION.txt` and this file. Keep the version in sync
with the target Roblox build — a mismatch in bytecode format is rejected by
the loader.
