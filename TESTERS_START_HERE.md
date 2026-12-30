# UnitedOne iOS test — message to copy-paste to testers

Copy everything in the box below into Discord (or your group chat). It is the
whole thing testers need right now.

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
   Easiest on the phone: ESign or Feather
   - Import your decrypted Roblox IPA (the one that matches your Roblox version)
   - Tap the IPA -> Sign -> turn on "Inject dylib" -> pick libUnitedOne.dylib
   - Sign + Install with your certificate
   - Settings -> General -> VPN & Device Management -> Trust your certificate
   - iOS 16+: Settings -> Privacy & Security -> Developer Mode -> ON -> restart

   On a PC instead: Sideloadly -> drag the Roblox IPA -> Advanced -> Add dylib
   -> choose libUnitedOne.dylib -> Start.

3) TEST IT
   - Open Roblox with an ALT account (never your main), join any game
   - Wait 10 seconds after you are in the game
   - Open Safari and go to: http://127.0.0.1:38470/
   - If you see the dark page "UnitedOne Mobile Test Console" -> IT WORKS!
     Take a screenshot of that page.

WHAT TO SEND BACK (even if it worked):
   - iPhone model + iOS version (Settings -> General -> About)
   - Roblox version you installed
   - Which app you used (ESign / Feather / Sideloadly / TrollStore)
   - Screenshot of the Safari page (or the exact error)

NOTE: The "Attach" button will show an error for now — that is expected.
The offsets for this Roblox version are not ready yet. Today we only need to
know that the console page opens on your phone. Don't use your main account.
```

## Why the Files app shows "Error" on the 3 files

That screenshot is **normal**, not a broken download:

- iOS has no app that can open a `.dylib` or a `.md` file, so tapping them in
  Files shows "Error". Testers should **never** tap those files — they only
  need `libUnitedOne.dylib` to be picked inside ESign/Feather/Sideloadly.
- The cloud icon with "Error" means iCloud Drive could not sync them. Saving
  the zip to **On My iPhone** instead of iCloud Drive avoids that.

## What testers can and cannot do today

| Action | Works today? |
|---|---|
| Console page opens in Safari (`http://127.0.0.1:38470/`) | Yes |
| Load an offset JSON in the console | Yes |
| **Attach** | Not yet — needs an iOS offset set for the exact Roblox build (not dumped yet) |
| **Execute** | Not yet — needs the iOS bytecode pipeline |

So the only goal of this tester round is: **patched Roblox launches, and the
console page opens in Safari.** Everything else comes in the next round.
