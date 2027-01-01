# UnitedOne on iPhone — install guide (for users)

**Download the IPA (99 MB):**
<https://github.com/jonesbeltner-create/Executor-Test/releases/download/ios-v1.0/UnitedOne.ipa>

The IPA is Roblox 2.751.1608 with UnitedOne already built in (nothing to inject, no extra files).
The zip version of the download also has this guide inside:
<https://github.com/jonesbeltner-create/Executor-Test/releases/download/ios-v1.0/UnitedOne-iOS.zip>

Works on iOS 15 or newer (iPhone). No jailbreak. No certificate to buy.

**Delete the normal Roblox app from your iPhone before installing** (UnitedOne replaces it; your
Roblox account is not affected — you just log in again).

---

## Pick one install method

| Method | Computer? | Apple ID? | How long it lasts |
|---|---|---|---|
| **0. Direct link** (in-house certificate) | No | No | until Apple blocks the certificate (valid to 1 March 2027) |
| **1. GBox** (shared certificate) | No | No | until Apple blocks the shared certificate |
| **2. AppleJr E-Sign** (your own Apple ID) | No | Yes | 7 days, refresh on the phone in seconds |
| **3. SideInstaller** (your own Apple ID) | No | Yes | 7 days, refresh on the phone in seconds |
| **4. Sideloadly** (your own Apple ID) | Yes | Yes | 7 days, re-sign on the computer |

Start with the **direct link** — it's one tap. If it fails, use **GBox** (same certificate, done on the
phone); if that fails with *"integrity could not be verified"*, see the fix under GBox; if it still
fails, use **E-Sign** (free, no computer, your own Apple ID).

---

## 0. Direct install — one link, about 1 minute

1. **Delete the App Store Roblox first** (long-press Roblox → **Remove App** → **Delete App**).
   If the old Roblox is still installed the new one sits at *"Waiting…"* forever.
2. **On the iPhone in Safari** (not Chrome, not the browser inside Discord) on **Wi-Fi**, open:
   <https://jonesbeltner-create.github.io/Executor-Test/>
3. Tap **Install Roblox** → **Install** (iOS asks *"Would you like to install Roblox?"* → **Install**)
   and keep the phone on that screen until the ~100 MB download finishes.
4. When it finishes: Settings → General → **VPN & Device Management** → tap **The Saudi British
   Bank** → **Trust** → **Allow & Restart** (iOS 18 and newer).
5. Open **Roblox** → join any game → tap the round **U1** button.

No Apple ID, no computer, nothing to refresh every 7 days.

**If it stays on *"Waiting…"*:** delete the stuck icon and the App Store Roblox, switch to Wi-Fi and
tap the button again; don't lock the phone or leave Safari while it downloads.

**If iOS says *"Internet connection required"* or *"integrity could not be verified"*:** iOS checks
the certificate online at `ppq.apple.com` and a DNS profile or VPN is blocking it. Settings → General
→ **VPN & Device Management** → tap any DNS profile (SideInstaller, anti-revoke, …) → **Remove
Profile**; Settings → Wi-Fi → **Configure DNS** → **Automatic**; turn any VPN off. Then install again
on Wi-Fi. If the certificate itself was blocked by Apple, the direct link stops working — use
**GBox** below (same certificate) or **E-Sign** (your own Apple ID).

---

## 1. GBox — no computer, free, about 3 minutes

1. **Download `UnitedOne.ipa` on the iPhone** (Safari → the link at the top → it saves to Files).
2. **Install GBox:** Safari → <https://gbox.run> → tap **Enterprise (Free)** → **Install**.
   - Settings → General → **VPN & Device Management** → tap **The Saudi British Bank**
     (iPhone Distribution) → **Trust** → **Allow & Restart** (iOS 18 and newer).
   - If Settings → Privacy & Security shows **Developer Mode**: turn it ON and restart.
3. **Open GBox → Certificate Management** → pick the shared certificate GBox comes with.
   Then **Import IPA** → pick `UnitedOne.ipa` → **Install**.
   (If iOS asks to trust the profile again, do it in Settings → General → VPN & Device Management.)
4. **Open Roblox** → join any game → tap the round **U1** button.

**If Roblox stops opening after a few days:** the shared certificate was revoked. Open **GBox** and
install `UnitedOne.ipa` again (if GBox itself won't open, reinstall it from <https://gbox.run> first).

### "This app was not installed because its integrity could not be verified"

That message comes from iOS refusing the signature at install time, not from the IPA. Try this:

1. **Remove any DNS profile.** If you installed the SideInstaller DNS profile or an "anti-revoke"
   DNS profile before: Settings → General → **VPN & Device Management** → tap the profile →
   **Remove Profile**, then Settings → Wi-Fi → **Configure DNS** → **Automatic**.
   (Those profiles block `ppq.apple.com`, which iOS needs to verify the install.)
2. Make sure you tapped **Trust → Allow & Restart** for *The Saudi British Bank* in Settings →
   General → VPN & Device Management, then try installing again on Wi-Fi.
3. **Still failing?** Apple has blocked the shared certificate GBox uses. Retrying won't help —
   use **E-Sign** (below), which signs with your own Apple ID and cannot be revoked by others.

---

## 2. AppleJr E-Sign — no computer, free, your own Apple ID (iOS 27)

Signs and installs the IPA with **your own Apple ID** (free account). You need two free App Store
apps: **a-Shell mini** and **Clash Mi**.

1. **App Store:** get **a-Shell mini** and **Clash Mi** (both free).
2. **Turn on Developer Mode:** Settings → Privacy & Security → **Developer Mode** → ON → restart.
   *(Don't see Developer Mode? Get the free **LL Pair** app from the App Store, open it once, then
   Developer Mode appears. Or run the command in step 4 and tap **Start pairing**.)*
3. **Loopback:** Safari → <https://applejr.net/sideload/> → tap **AppleJr Loopback** → Clash Mi
   opens → **Add**. In Clash Mi pick **AppleJr Loopback** → connect → **Allow** (VPN).
4. **Run the command:** open **a-Shell mini** → paste this → Return:
   `curl -fsSL https://applejr.net/sideload/ashell/install.sh | sh`
   → **Allow** Local Network → wait for 100% → the setup page opens.
5. **Pair and install E-Sign:** tap **Start pairing** (6-digit code shows) → **Open Settings** →
   Developer Mode → **Pair with E-Sign** → enter the code → back to a-Shell → **Continue** →
   sign in with your Apple ID → **Install E-Sign** → wait for *"E-Sign is installed"*.
6. **Install UnitedOne:** open **E-Sign** → sign in if it asks → import `UnitedOne.ipa`
   (Files) → **Sign** → **Install**.
7. **Trust and open:** Settings → General → VPN & Device Management → your Apple ID → **Trust** →
   open **Roblox** → join a game → tap **U1**.

**Every 7 days:** keep Clash Mi's **AppleJr Loopback** connected → open **E-Sign** → **Apps** →
**Refresh** next to Roblox.

---

## 3. SideInstaller — no computer, free, your own Apple ID

> **Sign-in fix (Apple errors `-20970` / `-29004`, 1 January 2027):** Apple refuses the old sign-in
> ID that SideInstaller 2.7.2–2.7.4 used. Update to **2.7.5 or newer** from
> <https://sideinstaller.net/install.html>, or fix it by hand: SideInstaller → **Settings › Anisette
> Server › Client config** → serial number `C02000010000` → save → sign in again.
> (SideStore: Settings › User Customizations › Client Configuration → same serial → **Save
> Overrides** → **Reset adi.pb** with "Keep header customizations" on → sign in.)

1. **WireGuard + Loopback:** App Store → **WireGuard** (free). Safari →
   <https://sideinstaller.net/install.html> → tap **Loopback.conf** → WireGuard → **+** →
   *Create from file or archive* → pick it → turn **Loopback ON**.
2. **Install SideInstaller:** on <https://sideinstaller.net/install.html> tap **Install DNS profile**
   → Settings → install it → Settings › General › VPN & Device Management › **DNS** →
   **SideInstaller**. Back on the page, tap **Install** on a certificate marked **Valid** → trust it
   → open **SideInstaller**.
   *(If that won't install: App Store → **a-Shell mini** → paste
   `curl -fsSL https://raw.githubusercontent.com/FrizzleM/siboot/main/ashell/install.sh | sh` →
   Return → Allow Local Network → SideInstaller → Install → Start pairing → Settings › Privacy &
   Security › Developer Mode → **Pair with siboot** → passcode + 6-digit code → back to a-Shell →
   Apple ID email, password, 6-digit code → wait.)*
3. **SideInstaller → sign in with your Apple ID** (if it asks to pair: **Start pairing** →
   Settings › Privacy & Security › Developer Mode → **Pair with SideInstaller** → passcode + code).
4. **Install UnitedOne:** tap this one-tap link on the iPhone (Safari):
   <https://sideinstaller.net/open.html?url=https%3A%2F%2Fgithub.com%2Fjonesbeltner-create%2FExecutor-Test%2Freleases%2Fdownload%2Fios-v1.0%2FUnitedOne.ipa>
   → SideInstaller opens → **Install**. Or: SideInstaller → **Install** tab → **Custom .ipa** →
   pick `UnitedOne.ipa` → **Install**.
5. **Trust it:** Settings → General → **VPN & Device Management** → your Apple ID → **Trust**;
   Developer Mode ON; open **Roblox** → join a game → tap **U1**.

**Every 7 days:** SideInstaller (Loopback ON) → **Tools › Sideloaded apps** → **Refresh** next to
Roblox. Once SideInstaller is installed you can remove the DNS profile
(Settings › General › VPN & Device Management › SideInstaller → **Remove Profile**).

---

## 4. Sideloadly — with a computer, free, 5 minutes (most reliable)

1. **Download `UnitedOne.ipa`** to the computer.
2. **On the computer (Windows or Mac): install Sideloadly** — <https://sideloadly.io> → open it.
3. **Sideload `UnitedOne.ipa` with your Apple ID**
   - Drag `UnitedOne.ipa` into the Sideloadly window
   - Type your Apple ID (your Apple account email)
   - Click **Start**
   - Type your Apple ID password when it asks (and the 6-digit code if it asks)
4. **Trust it on your iPhone, then open Roblox**
   - Settings → General → **VPN & Device Management** → tap your Apple ID → **Trust**
   - iOS 16 and newer: Settings → Privacy & Security → **Developer Mode** → ON → restart
   - Open **Roblox** → join any game → tap the round **U1** button

---

## Notes

- **Free Apple ID (E-Sign, SideInstaller, Sideloadly):** the app stops opening after **7 days**.
  Refresh it on the phone (E-Sign / SideInstaller) or re-sign on the computer (Sideloadly). A paid
  Apple Developer account ($99/year) makes it last a year.
- **GBox / shared certificates:** free and no Apple ID, but Apple blocks shared certificates without
  warning ("integrity could not be verified" or the app stops opening). Reinstall from GBox, or use
  E-Sign.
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
UNITEDONE — iPhone install (FREE, no PC)

1) Download on the iPhone: https://github.com/jonesbeltner-create/Executor-Test/releases/download/ios-v1.0/UnitedOne.ipa
2) Delete the normal Roblox app.

METHOD A0 — direct link (1 minute, no Apple ID):
  Safari on the iPhone -> https://jonesbeltner-create.github.io/Executor-Test/ -> Install UnitedOne -> Install
  Settings -> General -> VPN & Device Management -> "The Saudi British Bank" -> Trust

METHOD A — GBox (3 minutes, no Apple ID):
  Safari -> https://gbox.run -> "Enterprise (Free)" -> Install
  Settings -> General -> VPN & Device Management -> "The Saudi British Bank" -> Trust -> Allow & Restart
  Open GBox -> Certificate Management -> shared certificate -> Import IPA -> UnitedOne.ipa -> Install
  If it says "integrity could not be verified": remove any DNS profile you installed
  (Settings -> General -> VPN & Device Management -> Remove Profile, Wi-Fi -> DNS -> Automatic),
  then use Method B.

METHOD B — AppleJr E-Sign (free, your own Apple ID, iOS 27, no PC):
  App Store: a-Shell mini + Clash Mi
  Settings -> Privacy & Security -> Developer Mode -> ON -> restart (no Developer Mode? get "LL Pair" from the App Store)
  Safari -> https://applejr.net/sideload/ -> AppleJr Loopback -> Clash Mi -> Add -> connect
  a-Shell mini: curl -fsSL https://applejr.net/sideload/ashell/install.sh | sh
  Start pairing -> Settings -> Developer Mode -> Pair with E-Sign -> code -> sign in with Apple ID -> Install E-Sign
  Open E-Sign -> import UnitedOne.ipa -> Sign -> Install -> trust your Apple ID in Settings
  Every 7 days: Clash Mi Loopback ON -> E-Sign -> Apps -> Refresh

METHOD C — with a computer (most reliable, free): Sideloadly -> https://sideloadly.io
  drag UnitedOne.ipa, type your Apple ID, Start -> trust your Apple ID in Settings -> VPN & Device Management

5) Open Roblox -> join any game -> tap the round "U1" button. Done.
```
