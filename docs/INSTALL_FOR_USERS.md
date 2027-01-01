# UnitedOne on iPhone — install guide (for users)

**Download (one zip, 99 MB):**
<https://github.com/jonesbeltner-create/Executor-Test/releases/download/ios-v1.0/UnitedOne-iOS.zip>

**One download. Five steps. About 5 minutes.**

The download is a single zip with two files inside:

- `UnitedOne.ipa` — Roblox 2.751.1608 with UnitedOne already built in (nothing to inject, no extra files)
- `READ-ME-FIRST.txt` — this guide

Works on iOS 15 or newer (iPhone). No jailbreak. No certificate to buy.

---

## The 5 steps

1. **Download and unzip** `UnitedOne-iOS.zip`
   (On Windows/Mac: right-click → Extract All. You need the `UnitedOne.ipa` file inside.)

2. **Delete the normal Roblox app from your iPhone**
   (UnitedOne replaces it. Your Roblox account is not affected — you just log in again.)

3. **On a computer (Windows or Mac): install Sideloadly**
   Download it from <https://sideloadly.io> and open it.

4. **Sideload `UnitedOne.ipa` with your Apple ID**
   - Drag `UnitedOne.ipa` into the Sideloadly window
   - Type your Apple ID (your Apple account email)
   - Click **Start**
   - Type your Apple ID password when it asks (and the 6-digit code if it asks)

5. **Trust it on your iPhone, then open Roblox**
   - Settings → General → **VPN & Device Management** → tap your Apple ID → **Trust**
   - iOS 16 and newer: Settings → Privacy & Security → **Developer Mode** → ON → restart
   - Open **Roblox** → join any game → tap the round **U1** button

Done. Join any game and UnitedOne attaches by itself — no menu, no code.

---

## No computer? Install it on the iPhone only (free)

This uses **SideStore**, which signs apps on the phone with your own Apple ID
(no certificate to buy, no PC).

1. **Download the zip on the iPhone** and unzip it in Files (tap the zip) → you get `UnitedOne.ipa`.
2. **Delete the normal Roblox app.**
3. **Install SideStore without a PC:**
   - Safari → <https://sideinstaller.net/install.html>
   - Install **WireGuard** and **a-Shell mini** from the App Store (links are on that page).
   - On that page, download `Loopback.conf` → open WireGuard → **+** → *Create from file or archive* → pick it → turn **Loopback ON**.
   - Open **a-Shell mini** → paste the command shown on the page → wait → SideStore installs.
4. **Trust it:** Settings → General → **VPN & Device Management** → tap your Apple ID → **Trust**.
   iOS 16+: Settings → Privacy & Security → **Developer Mode** → ON → restart.
5. **Install UnitedOne:** open **SideStore** → sign in with your Apple ID → **My Apps** → **+** → pick `UnitedOne.ipa` → install → trust it again (step 4) → open Roblox → join a game → tap **U1**.

Keep **Loopback ON** in WireGuard: SideStore then renews UnitedOne by itself before the 7-day free-Apple-ID limit (3 apps max at a time, including SideStore).

**Alternative — with a signing certificate:** use **Feather** (free, open source) or
another on-device signer: import the `.p12` + profile, import `UnitedOne.ipa` →
Sign → Install → Trust. A private certificate costs a few euros a year; free/shared
ones get revoked often.

---

## Notes

- **Free Apple ID:** the app stops opening after **7 days**. Just repeat step 4 to renew it (takes about a minute). A paid Apple Developer account ($99/year) makes it last a year.
- **No computer?** You can still do it on the iPhone alone, free — see the next section.
- **Roblox updates from the App Store will replace UnitedOne.** Turn off automatic app updates, or reinstall UnitedOne after a Roblox update.
- **What's inside the app:** UnitedOne's own menu (Home / Scripts / Hub / Console / Settings), the script executor, a built-in script hub (ScriptBlox + RScripts, with search, Run and Save), and the iOS offset set for Roblox 2.751.1608 — all in the one IPA, so the version and the offsets always match.
- Scripts are stored in the app: `Documents/UnitedOne/workspace` (visible in the **Scripts** tab).

---

## Copy-paste message (Discord / group chat)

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
