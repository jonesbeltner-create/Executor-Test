# UnitedOne on iPhone — install guide (for users)

**Download the IPA (99 MB):**
<https://github.com/jonesbeltner-create/Executor-Test/releases/download/ios-v1.0/UnitedOne.ipa>

**One download. Five steps. About 5 minutes.**

The IPA is Roblox 2.751.1608 with UnitedOne already built in (nothing to inject, no extra files).
The zip version of the download also has this guide inside:
<https://github.com/jonesbeltner-create/Executor-Test/releases/download/ios-v1.0/UnitedOne-iOS.zip>

Works on iOS 15 or newer (iPhone). No jailbreak. No certificate to buy.

---

## The 5 steps (with a computer)

1. **Download `UnitedOne.ipa`** to the computer.

2. **Delete the normal Roblox app from your iPhone**
   (UnitedOne replaces it. Your Roblox account is not affected — you just log in again.)

3. **On the computer (Windows or Mac): install Sideloadly**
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

**Everything below is free and needs no PC, no certificate to buy and no jailbreak.**

> **Sign-in fix (Apple errors `-20970` / `-29004`, 1 January 2027):** Apple now refuses the old
> sign-in ID that SideInstaller 2.7.2–2.7.4 used. Update SideInstaller to **2.7.5 or newer** from
> <https://sideinstaller.net/install.html>, or fix it by hand: SideInstaller → **Settings › Anisette
> Server › Client config** → serial number `C02000010000` → save → sign in again.
> If you use SideStore: SideStore → **Settings › User Customizations › Client Configuration** → same
> serial `C02000010000` → **Save Overrides** → **Reset adi.pb** with "Keep header customizations" on
> → sign in.

You need two free App Store apps: **WireGuard** (the Loopback tunnel) and, for the backup route,
**a-Shell mini**.

**1. Delete the normal Roblox app.**

**2. Install WireGuard and add Loopback.**
   - App Store → get **WireGuard** (free).
   - On the iPhone, Safari → <https://sideinstaller.net/install.html> → tap **Loopback.conf**
     (downloads a file).
   - WireGuard → **+** → *Create from file or archive* → pick `Loopback.conf` → turn **Loopback ON**.
   - If iOS says Settings → Privacy & Security doesn't show **Developer Mode**: get the free
     **LL Pair** app from the App Store, open it once, then Developer Mode appears (turn it ON and
     restart).

**3. Install SideInstaller (free) — pick one route:**

   **Route A — fastest (shared certificate):**
   1. On <https://sideinstaller.net/install.html>: tap **Install DNS profile** → Settings → install
      the profile → Settings › General › VPN & Device Management › **DNS** → pick **SideInstaller**.
   2. Back on the page: tap **Install** on a certificate marked **Valid** (e.g. *The Saudi British
      Bank*) → Settings › General › VPN & Device Management → tap it → **Trust**.
   3. Open **SideInstaller** on the home screen.

   **Route B — if Route A won't install (your own Apple ID, no shared certificate):**
   1. App Store → get **a-Shell mini** (free).
   2. Open **a-Shell mini** (Loopback ON) and paste this, then press Return:
      `curl -fsSL https://raw.githubusercontent.com/FrizzleM/siboot/main/ashell/install.sh | sh`
   3. Allow Local Network → pick **SideInstaller** → **Install** → **Start pairing** → keep the
      small video window open → Settings › Privacy & Security › Developer Mode → scroll down →
      **Pair with siboot** → passcode + the 6-digit code → back to a-Shell → Apple ID email,
      password, 6-digit code → wait → **SideInstaller is installed**.

**4. Sign in to SideInstaller and install UnitedOne.**
   - Open **SideInstaller** → sign in with your Apple ID (if it asks for pairing: **Start pairing**
     → Settings › Privacy & Security › Developer Mode → **Pair with SideInstaller** → passcode +
     code).
   - Tap this one-tap link on the iPhone (Safari):
     <https://sideinstaller.net/open.html?url=https%3A%2F%2Fgithub.com%2Fjonesbeltner-create%2FExecutor-Test%2Freleases%2Fdownload%2Fios-v1.0%2FUnitedOne.ipa>
     → SideInstaller opens and asks to install **UnitedOne.ipa** → **Install**.
   - Or: download `UnitedOne.ipa` → Files → SideInstaller → **Install** tab → **Custom .ipa** →
     pick `UnitedOne.ipa` → **Install**.

**5. Trust it and open Roblox.**
   - Settings → General → **VPN & Device Management** → tap your Apple ID → **Trust**.
   - Settings → Privacy & Security → **Developer Mode** → ON → restart.
   - Open **Roblox** → join any game → tap **U1**.

**Every 7 days (free Apple ID):** open **SideInstaller** (Loopback ON) → **Tools › Sideloaded
apps** → **Refresh** next to Roblox. It takes seconds. (Shortcuts → automation can do it for you:
SideInstaller's *Refresh them every day with Shortcuts*.) If you install **SideStore** from
SideInstaller's Install tab, SideStore refreshes the apps by itself while Loopback is on.

**Notes on the free routes**
- Route A uses a shared company certificate, which Apple can revoke at any time. If SideInstaller
  stops opening, reinstall it from <https://sideinstaller.net/install.html> with another **Valid**
  certificate (or switch to Route B, which uses your own Apple ID).
- Once SideInstaller is installed and working, you can remove the DNS profile: Settings › General ›
  VPN & Device Management › SideInstaller → **Remove Profile**.
- Loopback only works on Wi-Fi and only while SideInstaller (or siboot) is open. iOS runs one VPN at
  a time, so turning on Loopback turns off any other VPN.

**Alternative — with a signing certificate:** use **Feather** (free, open source) or
another on-device signer: import the `.p12` + profile, import `UnitedOne.ipa` →
Sign → Install → Trust. A private certificate costs a few euros a year; free/shared
ones get revoked often.

---

## Notes

- **Free Apple ID:** the app stops opening after **7 days**. Repeat the signing step to renew it
  (takes about a minute). A paid Apple Developer account ($99/year) makes it last a year.
- **Roblox updates from the App Store will replace UnitedOne.** Turn off automatic app updates, or
  reinstall UnitedOne after a Roblox update.
- **What's inside the app:** UnitedOne's own menu (Home / Scripts / Hub / Console / Settings), the
  script executor, a built-in script hub (ScriptBlox + RScripts, with search, Run and Save), and
  the iOS offset set for Roblox 2.751.1608 — all in the one IPA, so the version and the offsets
  always match.
- Scripts are stored in the app: `Documents/UnitedOne/workspace` (visible in the **Scripts** tab).

---

## Copy-paste message (Discord / group chat)

```text
UNITEDONE — iPhone install (5 minutes, 1 download)

1) Download: https://github.com/jonesbeltner-create/Executor-Test/releases/download/ios-v1.0/UnitedOne.ipa

2) Delete the normal Roblox app from your iPhone.

3) WITH A COMPUTER: install Sideloadly -> https://sideloadly.io
   Drag UnitedOne.ipa into the window, type your Apple ID, press Start.
   (Type your Apple ID password when it asks. It goes to Apple, not to us.)
   Then: Settings -> General -> VPN & Device Management -> tap your Apple ID -> Trust.
   (iOS 16+: Settings -> Privacy & Security -> Developer Mode -> ON -> restart.)

4) NO COMPUTER? FREE, iPhone only (SideInstaller):
   - App Store: get WireGuard (free)
   - Safari -> https://sideinstaller.net/install.html -> download Loopback.conf
     -> WireGuard -> + -> Create from file or archive -> pick it -> turn Loopback ON
   - On the same page: Install DNS profile (Settings -> install -> VPN & Device Management -> DNS -> SideInstaller)
     -> tap Install on a certificate marked Valid -> Trust it in Settings
   - Open SideInstaller -> sign in with your Apple ID
     (if it says error -20970 or -29004: update SideInstaller to 2.7.5 from that page,
      or Settings -> Anisette Server -> Client config -> serial C02000010000 -> save -> sign in again)
   - Tap this on the iPhone:
     https://sideinstaller.net/open.html?url=https%3A%2F%2Fgithub.com%2Fjonesbeltner-create%2FExecutor-Test%2Freleases%2Fdownload%2Fios-v1.0%2FUnitedOne.ipa
     -> Install
   - Settings -> General -> VPN & Device Management -> tap your Apple ID -> Trust
   - Developer Mode ON (Settings -> Privacy & Security), restart
   - Every 7 days: SideInstaller -> Tools -> Sideloaded apps -> Refresh

5) Open Roblox -> join any game -> tap the round "U1" button. Done.
```
