# iOS Simulator test app (cloud Simulator via Appetize.io)

`build_sim_test_wsl.sh` cross-builds a universal (arm64 + x86_64) iOS
**Simulator** bundle from Linux/WSL — no Mac needed:

- `libUnitedOne.dylib` built for the simulator SDK (`platform 7`,
  iOS Simulator, minos 14.5) from the same sources as the device dylib.
- `UnitedOneSimTest.app`: a tiny UIKit app that links `@rpath/libUnitedOne.dylib`
  (bundled in the .app), lets the dylib constructor run its 3-second delayed
  bootstrap (which starts the console on `127.0.0.1:38470`), then performs
  `GET /status` and `GET /` from inside the simulator and prints the result
  on screen:

```
UnitedOne iOS Simulator test
...
dylib constructor ran at app launch.
GET /status HTTP 200:
{ "ok": true, ... "server_port": 38470 ... }
GET / -> 23871 bytes, console title found: YES

RESULT: dylib loaded + console reachable in iOS Simulator
```

## Build

```bash
wsl bash tools/ios_sim_test/build_sim_test_wsl.sh
# -> dist/UnitedOneSimTest.app.zip
```

The script reuses the clang-18 + ld64.lld toolchain from
`tools/ios_cross/` and clones the iPhoneSimulator 14.5 SDK
(`wimal-build/iPhoneSimulator.sdk`) into `~/.cache/unitedone-ios/sim`.

## Run on Appetize.io (cloud iOS Simulator)

1. Create a free account at https://appetize.io/signup and copy the API token
   from **Organization → API Token**.
2. Upload the zip (it must be reachable by a public URL; e.g. host it as a
   GitHub release asset):

```bash
curl -X POST https://api.appetize.io/v1/apps \
  -H "X-API-KEY: $APPETIZE_API_TOKEN" \
  -H "Content-Type: application/json" \
  -d '{"url":"https://github.com/jonesbeltner-create/Executor-Test/releases/download/ios-simtest-v1/UnitedOneSimTest.app.zip","platform":"ios","fileType":"zip","note":"UnitedOne iOS Simulator test"}'
# -> {"publicKey":"...","platform":"ios",...}
```

3. Open `https://appetize.io/app/<publicKey>` in a browser — the simulator
   boots, the app launches, and after ~5 seconds the screen shows the console
   response. That proves the real iOS dylib loads and serves the console
   inside an iOS Simulator.

The free Appetize plan includes 30 minutes/month (3-minute sessions), which is
plenty for this check.

Note: the Simulator has no Roblox app; this verifies the dylib itself
(load, constructor, delayed bootstrap, console HTTP server). Roblox injection
is still tested on a real iPhone as described in `docs/IOS_TESTING.md`.
