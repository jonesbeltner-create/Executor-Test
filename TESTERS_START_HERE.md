# UnitedOne iOS test — message to copy-paste to testers

Copy the box below into Discord (or your group chat).

```text
UnitedOne iOS test — 3 steps (about 5 minutes)

1) DOWNLOAD
   Page: https://github.com/jonesbeltner-create/Executor-Test/releases/latest
   Full pack (zip): https://github.com/jonesbeltner-create/Executor-Test/releases/download/ios-dylib-v0.1.0/unitedone-ios-tester-bundle.zip
   Dylib only:      https://github.com/jonesbeltner-create/Executor-Test/releases/download/ios-dylib-v0.1.0/libUnitedOne.dylib

   Open the zip link on your iPhone -> "Download" -> Save to Files -> On My iPhone.
   Tap the zip once to unzip it. You will see 3 files. Do NOT tap them —
   iPhone can't open .dylib or .md, that's normal. You only need
   "libUnitedOne.dylib" for the next step.

2) PUT THE DYLIB INSIDE ROBLOX
   You do NOT tap or install libUnitedOne.dylib. You inject it into Roblox.
   Pick ONE of these.

   WHICH ONE? Check Settings -> General -> About -> Software Version:
   - iOS 14.0 beta 2 to 16.6.1, 16.7 RC (20H18), or 17.0 -> use A (TrollStore + TrollFools: no PC, no certificate)
   - iOS 16.7.x (not RC), 17.0.1 to 26.x -> TrollStore cannot work -> use B (certificate), C (PC), or D (no PC, free)
   - iOS 27 -> TrollStore cannot work -> use D (no PC, free, no certificate), or B, or C

   A) TROLLSTORE (no certificate needed)
      - Do you have TrollStore? Check your iOS version first:
        https://ios.cfw.guide/installing-trollstore/
        (TrollStore only works on iOS 14.0 beta 2 - 16.6.1, 16.7 RC and 17.0.
         It does NOT work on 16.7.x or 17.0.1+.)
      - Official TrollStore: https://github.com/opa334/TrollStore
      - Then get TrollFools (injects the dylib): https://github.com/Lessica/TrollFools/releases
        Open the TrollFools file with TrollStore -> Install
      - Open TrollFools -> tap Roblox -> tap "+" -> choose libUnitedOne.dylib
      - Done. Open Roblox.
      - No TrollStore on your iOS version? Use B or C below.

   B) ESIGN / FEATHER (asks for a certificate — that is normal)
      - You need a signing certificate in the app (a .p12 + profile, or your
        Apple ID if the app offers Apple ID sign-in)
      - Import your decrypted Roblox IPA
      - Tap the IPA -> Sign -> turn on "Inject dylib" -> choose libUnitedOne.dylib
      - Sign + Install -> Settings -> General -> VPN & Device Management -> Trust
      - iOS 16+: Settings -> Privacy & Security -> Developer Mode -> ON -> restart

   C) SIDELOADLY ON A PC (no certificate, uses your free Apple ID)
      - Drag the Roblox IPA into Sideloadly
      - Advanced -> Add dylib -> choose libUnitedOne.dylib
      - Enter your Apple ID -> Start

   D) iOS 27 — NO PC, NO CERTIFICATE (free, uses your own Apple ID)
      - Open https://sideinstaller.net/install.html in Safari and follow the page.
        It uses two free App Store apps (a-Shell mini + WireGuard) and Developer Mode,
        then installs SideStore + LiveContainer with your own Apple ID. Only use that
        website — sideinstaller.com is fake.
      - Open LiveContainer -> Apps tab -> "+" -> import your decrypted Roblox IPA.
      - Tweaks tab -> "+" -> Create folder "UnitedOne" -> open it -> "+" -> Import Tweak
        -> pick libUnitedOne.dylib.
      - Apps tab -> long-press Roblox -> Settings -> Tweak Folder -> UnitedOne.
      - Launch Roblox from inside LiveContainer (ALT account), join a game, wait 10 seconds,
        Safari -> http://127.0.0.1:38470/
      - Free Apple ID apps expire after 7 days: open SideStore on Wi-Fi to refresh them.
      - Do NOT install random apps from YouTube or other sites (like "AA Touch Elite").

   You do not need Filza at all. If you are staring at a file list with
   libUnitedOne.dylib and the Roblox IPA, you are at step 2 — pick A, B, C or D.
   If Filza shows a menu with "Class Dump / Modify Dependency / HEX Editor",
   tap Cancel — that is not how you inject the dylib.

3) TEST IT
   - Open Roblox with an ALT account (never your main), join any game
   - Wait 10 seconds after you are in the game
   - Open Safari and go to: http://127.0.0.1:38470/
   - If you see the dark page "UnitedOne Mobile Test Console" -> IT WORKS!
     Take a screenshot of that page.

WHAT TO SEND BACK (even if it worked):
   - iPhone model + iOS version (Settings -> General -> About)
   - Roblox version you installed
   - Which method you used (TrollFools / ESign / Feather / Sideloadly)
   - Screenshot of the Safari page (or the exact error)

NOTE: The "Attach" button will show an error for now — that is expected.
The offsets for this Roblox version are not ready yet. Today we only need to
know that the console page opens on your phone. Don't use your main account.
```

## Stuck on a page? Quick answers

- **"I'm on iOS 27 — TrollStore won't install"** — correct, TrollStore only goes
  up to iOS 17.0. On iOS 27 use **D) SideInstaller + SideStore + LiveContainer**
  (no PC, free Apple ID, no certificate), or Sideloadly on a PC, or a private
  certificate with ESign/Feather.
- **"All the signers are paid"** — ESign/Feather themselves are free but need a
  certificate. Free shared certificates get revoked. The free routes are:
  SideInstaller/LiveContainer (iOS 27, no PC, Apple ID) or Sideloadly on a PC
  (free Apple ID).
- **"Why isn't there a direct-install website?"** — Apple requires every app to be
  signed. A public "direct install" would need a shared certificate (revoked fast)
  and would mean distributing Roblox's app, so there isn't one. Each tester signs
  with their own Apple ID instead.

- **"Files / Filza shows libUnitedOne.dylib and Roblox.ipa — now what?"**
  You are at step 2. The dylib is not an app; tapping it does nothing.
  Use TrollFools (TrollStore), ESign/Feather (needs a certificate), or
  Sideloadly on a PC.
- **"It asks for a certificate"** — normal for ESign/Feather. Use a
  certificate (`.p12` + profile) or Apple ID there, or use TrollFools
  (TrollStore) / Sideloadly (free Apple ID) which need no certificate file.
- **Files app shows "Error" on the 3 files** — normal. iOS can't open
  `.dylib` / `.md`. Don't tap them.
- **Safari cannot open `127.0.0.1:38470`** — the dylib wasn't injected (you
  opened the unpatched Roblox), or you didn't wait 10 seconds after joining
  a game. Re-do step 2.

## What testers can and cannot do today

| Action | Works today? |
|---|---|
| Console page opens in Safari (`http://127.0.0.1:38470/`) | Yes |
| Load an offset JSON in the console | Yes |
| **Attach** | Not yet — needs an iOS offset set for the exact Roblox build |
| **Execute** | Not yet — needs the iOS bytecode pipeline |

The only goal of this tester round is: **patched Roblox launches, and the
console page opens in Safari.**
