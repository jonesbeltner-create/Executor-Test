# Apple / iOS code-path compile check

This folder holds minimal header shims for the Apple frameworks used by the
core (`mach-o/dyld.h`, `mach-o/loader.h`, `mach/mach.h`, `mach/mach_vm.h`,
`TargetConditionals.h`, `ptrauth.h`).

`check_apple_paths.sh` (run inside WSL/Linux with `g++`) compiles every core
source file with `-D__APPLE__` (and then `-D__arm64e__` for the pointer
authentication path) against these shims. It catches syntax/type errors in
the `__APPLE__` branches on a non-Mac machine.

It is **not** an iOS Simulator, does not use the real Xcode SDK, and does not
compile the Objective-C++ bridges (`ios/UnitedOne.mm`,
`ios/UnitedOneBootstrap.mm`) which need Foundation. A real device build still
requires Xcode + the iOS SDK as described in `docs/IOS_TESTING.md`.

Run:

```bash
wsl bash tools/ios_check/check_apple_paths.sh
```
