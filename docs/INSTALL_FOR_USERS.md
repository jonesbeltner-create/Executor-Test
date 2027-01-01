# UnitedOne on iPhone — install guide (for users)

**Download the IPA (99 MB):**
<https://github.com/jonesbeltner-create/Executor-Test/releases/download/ios-v1.0/UnitedOne.ipa>

**One download. Five steps. About 5 minutes.**

The IPA is Roblox 2.751.1608 with UnitedOne already built in (nothing to inject, no extra files).
The zip version of the download also has this guide inside:
<https://github.com/jonesbeltner-create/Executor-Test/releases/download/ios-v1.0/UnitedOne-iOS.zip>

Works on iOS 15 or newer (iPhone). No jailbreak. No certificate to buy.

---

## Easiest — no computer, free (about 3 minutes, no Apple ID)

Uses **GBox**, a free on-device installer that signs apps with a shared certificate.

1. **Download `UnitedOne.ipa` on the iPhone** (Safari → the link at the top → it saves to Files).

2. **Delete the normal Roblox app from your iPhone**
   (UnitedOne replaces it. Your Roblox account is not affected — you just log in again.)

3. **Install GBox:** Safari → <https://gbox.run> → tap **Enterprise (Free)** → **Install**.
   - Settings → General → **VPN & Device Management** → tap **The Saudi British Bank**
     (iPhone Distribution) → **Trust** → **Allow & Restart** (iOS 18 and newer).
   - If Settings → Privacy & Security shows **Developer Mode**: turn it ON and restart.

4. **Open GBox → Certificate Management** → pick the shared certificate GBox comes with.
   Then **Import IPA** → pick `UnitedOne.ipa` → **Install**.
   (If iOS asks to trust the profile again, do it in Settings → General → VPN & Device Management.)

5. **Open Roblox** → join any game → tap the round **U1** button.

Done. Join any game and UnitedOne attaches by itself — no menu, no code.

**If Roblox stops opening after a few days:** the shared certificate was revoked. Open **GBox** and
install `UnitedOne.ipa` again (if GBox itself won't open, reinstall it from <https://gbox.run> first).
Nothing is lost — scripts stay in the app.

---

## With a computer — free, 5 minutes (most reliable)

1. **Download `UnitedOne.ipa`** to the computer.

2. **Delete the normal Roblox app from your iPhone.**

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

---

## No computer, your own Apple ID — free (SideInstaller, lasts 7 days per sign)

Use this instead of GBox if the shared certificate keeps getting revoked, or if you already have
SideInstaller. It signs the app with **your own Apple ID** (no certificate to buy).

> **Sign-in fix (Apple errors `-20970` / `-29004`, 1 January 2027):** Apple now refuses the old
> sign-in ID that SideInstaller 2.7.2–2.7.4 used. Update SideInstaller to **2.7.5 or newer** from
> <https://sideinstaller.net/install.html>, or fix it by hand: SideInstaller → **Settings › Anisette
> Server › Client config** → serial number `C02000010000` → save → sign in again.
> If you use SideStore: SideStore → **Settings › User Customizations › Client Configuration** → same
> serial `C02000010000` → **Save Overrides** → **Reset adi.pb** with "Keep header customizations" on
> → sign in.

1. **Delete the normal Roblox app.**
2. **WireGuard + Loopback:** App Store → get **WireGuard** (free). Safari →
   <https://sideinstaller.net/install.html> → tap **Loopback.conf** → WireGuard → **+** →
   *Create from file or archive* → pick it → turn **Loopback ON**.
   (No **Developer Mode** in Settings? Get the free **LL Pair** app from the App Store, open it once,
   then Developer Mode appears — turn it ON and restart.)
3. **Install SideInstaller:** on <https://sideinstaller.net/install.html> tap **Install DNS profile**
   → Settings → install it → Settings › General › VPN & Device Management › **DNS** →
   **SideInstaller**. Back on the page, tap **Install** on a certificate marked **Valid** → trust it
   in Settings › General › VPN & Device Management → open **SideInstaller**.
   *(If that won't install: App Store → **a-Shell mini** → paste
   `curl -fsSL https://raw.githubusercontent.com/FrizzleM/siboot/main/ashell/install.sh | sh` →
   Return → Allow Local Network → SideInstaller → Install → Start pairing → Settings › Privacy &
   Security › Developer Mode → **Pair with siboot** → passcode + 6-digit code → back to a-Shell →
   Apple ID email, password, 6-digit code → wait.)*
4. **SideInstaller → sign in with your Apple ID** (if it asks to pair: **Start pairing** →
   Settings › Privacy & Security › Developer Mode → **Pair with SideInstaller** → passcode + code).
5. **Install UnitedOne:** tap this one-tap link on the iPhone (Safari):
   <https://sideinstaller.net/open.html?url=https%3A%2F%2Fgithub.com%2Fjonesbeltner-create%2FExecutor-Test%2Freleases%2Fdownload%2Fios-v1.0%2FUnitedOne.ipa>
   → SideInstaller opens → **Install**. Or: SideInstaller → **Install** tab → **Custom .ipa** →
   pick `UnitedOne.ipa` → **Install**.
6. **Trust it:** Settings → General → **VPN & Device Management** → your Apple ID → **Trust**;
   Developer Mode ON; open **Roblox** → join a game → tap **U1**.

**Every 7 days:** SideInstaller (Loopback ON) → **Tools › Sideloaded apps** → **Refresh** next to
Roblox (seconds). Once SideInstaller is installed you can remove the DNS profile
(Settings › General › VPN & Device Management › SideInstaller → **Remove Profile**).
**Alternative — with a signing certificate:** use **Feather** (free, open source) or another
on-device signer: import the `.p12` + profile, import `UnitedOne.ipa` → Sign → Install → Trust.

---

## Notes

- **Free Apple ID (Sideloadly / SideInstaller):** the app stops opening after **7 days**. Repeat the
  signing step to renew it (about a minute). A paid Apple Developer account ($99/year) makes it last
  a year.
- **GBox / shared certificates:** free and no Apple ID, but the shared certificate can be revoked at
  any time; just install `UnitedOne.ipa` again from GBox.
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
UNITEDONE — iPhone install (3 minutes, 1 download, FREE, no PC)

1) Download on the iPhone: https://github.com/jonesbeltner-create/Executor-Test/releases/download/ios-v1.0/UnitedOne.ipa

2) Delete the normal Roblox app.

3) Safari -> https://gbox.run -> tap "Enterprise (Free)" -> Install
   Settings -> General -> VPN & Device Management -> "The Saudi British Bank" -> Trust -> Allow & Restart
   (Developer Mode ON if it shows in Settings -> Privacy & Security)

4) Open GBox -> Certificate Management -> pick the shared certificate
   Import IPA -> pick UnitedOne.ipa -> Install

5) Open Roblox -> join any game -> tap the round "U1" button. Done.

If Roblox stops opening later: open GBox and install UnitedOne.ipa again
(reinstall GBox from https://gbox.run if GBox won't open).

WITH A COMPUTER (most reliable, free): Sideloadly -> https://sideloadly.io
drag UnitedOne.ipa, type your Apple ID, Start -> trust your Apple ID in Settings -> VPN & Device Management.

NO PC, OWN APPLE ID: SideInstaller 2.7.5 -> https://sideinstaller.net/install.html
(if sign-in says -20970 or -29004: update to 2.7.5, or Settings -> Anisette Server -> Client config
-> serial C02000010000 -> save -> sign in again)
```
