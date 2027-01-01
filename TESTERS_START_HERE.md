# UnitedOne on iPhone — message to copy-paste to users

Copy the box below into Discord (or your group chat). That's the whole message.

```text
UNITEDONE — iPhone install (5 minutes, 1 download)

1) Download: https://github.com/jonesbeltner-create/Executor-Test/releases/download/ios-v1.0/UnitedOne-iOS.zip
   Unzip it -> you get UnitedOne.ipa

2) Delete the normal Roblox app from your iPhone.

3) On a computer (Windows/Mac): install Sideloadly -> https://sideloadly.io
   Open it, drag UnitedOne.ipa into the window, type your Apple ID, press Start.
   (Type your Apple ID password when it asks. It goes to Apple, not to us.)

4) On your iPhone: Settings -> General -> VPN & Device Management -> tap your Apple ID -> Trust.
   (iOS 16+: Settings -> Privacy & Security -> Developer Mode -> ON -> restart.)

5) Open Roblox -> join any game -> tap the round "U1" button. Done.

Free Apple ID: repeat step 3 every 7 days to renew (1 minute).

NO COMPUTER? iPhone only, free (SideStore):
- Safari -> https://sideinstaller.net/install.html
- Install WireGuard + a-Shell mini (App Store), add Loopback.conf in WireGuard and turn Loopback ON
- Paste the command from that page into a-Shell mini -> SideStore installs
- Trust your Apple ID (step 4), then SideStore -> sign in -> My Apps -> + -> UnitedOne.ipa -> install
- Keep Loopback ON and SideStore renews it every 7 days by itself
```

Full guide (same steps, more detail): [`docs/INSTALL_FOR_USERS.md`](docs/INSTALL_FOR_USERS.md)

## What is in the download

`UnitedOne-iOS.zip` contains:

- `UnitedOne.ipa` — Roblox 2.751.1608 with UnitedOne already inside: the menu
  (Home / Scripts / Hub / Console / Settings), the script executor, the built-in
  script hub (ScriptBlox + RScripts) and the iOS offset set for 2.751.1608.
  Nothing to inject, no extra files to copy.
- `READ-ME-FIRST.txt` — the same 5 steps.

The IPA is unsigned on purpose: every user signs it with their own Apple ID
(free, 7-day renew) or their own signing certificate (ESign / Feather / SideStore).

## If someone gets stuck

| Symptom | Fix |
| --- | --- |
| "Unable to install" / "already installed" | Delete the normal Roblox app first, then run step 3 again. |
| App icon is grey / won't open | Step 4 was skipped: trust the Apple ID in VPN & Device Management. |
| "Developer Mode required" | Settings → Privacy & Security → Developer Mode → ON → restart. |
| Roblox updated from the App Store and UnitedOne is gone | Turn off automatic app updates, or run step 3 again with the same zip. |
| Stopped opening after a week | Free Apple ID expired: repeat step 3 (takes about a minute). |
| No computer | Use the SideStore route (free, iPhone only) — see `docs/INSTALL_FOR_USERS.md` → "No computer?". Needs WireGuard + a-Shell mini + <https://sideinstaller.net/install.html>. |
| Has a certificate | Feather (free, open source) or another signer: import `.p12` + profile → import `UnitedOne.ipa` → Sign → Install → Trust. |
