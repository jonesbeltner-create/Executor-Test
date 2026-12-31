# OTA install of the patched IPA (QR code, no cable)

> ## Verified on a real iPhone (2026-12-31) — and the one thing that does not work
>
> Test device: iPhone UDID `00008160-00113DCA1021400A`, iOS 27.2.1, free Apple ID
> (Personal Team `33X46SHF55`), Developer Mode ON.
>
> **OTA (`itms-services://`) is blocked by iOS for free-account profiles.**
> The provisioning profile Apple issues for a free Personal Team contains
> `LocalProvision = true`; iOS deliberately prevents over-the-air / web-based
> installation of apps signed with a local profile. Every OTA attempt fails
> with *"Unable to Install — Please try again later"* right after the phone
> downloads the manifest and the full IPA — even when the signature is valid
> (SHA-256 CodeDirectory, canonical DER entitlements, Apple timestamp, cert
> chain), the profile lists the device UDID, Developer Mode is ON, and the IPA
> is packed with Unix zip attributes. Re-signing does not help; a paid Apple
> Developer account is the only way to get a non-local profile that installs
> over the air.
>
> **Working cable route for free accounts:** sign the IPA with `rcodesign`
> (Apple-canonical `codesign` format) and install it over USB through the
> device's lockdown channel with `isidecli` (or Sideloadly / AltStore):
>
> ```bash
> # 1. entitlements from the profile
> python - <<'PY'
> import plistlib, re
> raw = open('dist/profile.mobileprovision','rb').read()
> pl = plistlib.loads(re.search(rb'<\?xml.*?</plist>', raw, re.S).group(0))
> open('entitlements.plist','wb').write(plistlib.dumps(pl['Entitlements'], fmt=plistlib.FMT_XML))
> PY
> # 2. sign the extracted .app bundle with rcodesign (cargo install apple-codesign)
> rcodesign sign --p12-file cert_mac.p12 --p12-password <pass> \
>   --entitlements-xml-file entitlements.plist Payload/UnitedOneDeviceTest.app
> # 3. repack with Unix zip attributes (create_system=3, 0755 binary/dylib)
> python tools/ota/repack_ipa.py in.ipa dist/codesign_unix.ipa
> python tools/ota/verify_ipa.py dist/codesign_unix.ipa --udid <UDID>
> # 4. install over USB (iPhone unlocked, "Trust This Computer" accepted)
> isidecli device list
> isidecli device install dist/codesign_unix.ipa
> ```
>
> Result on the real iPhone: `Installing: 100%` → **`App installed successfully`**;
> opening the app shows **`dylib loaded, u1_api_version() = 1`** and
> **console reachable** (`http://127.0.0.1:38470/status`).
> On first launch iOS may ask to trust the developer: Settings → General →
> VPN & Device Management → trust the Apple ID.
>
> `tools/ota/verify_ipa.py` now checks everything that matters: platform keys,
> profile app id / UDID / expiry, SHA-256 CodeDirectory, special slots, code
> pages, CMS chain, CodeResources hashes, executable permissions **and** that
> the zip entries were created on Unix (`create_system=3`).

This is the cable-free pipeline for putting a patched IPA onto an iPhone over
the air (`itms-services://`), using only free tools on Windows/WSL:

```
tools/ios_cross/build_ios_dylib_wsl.sh        # 1. arm64 iOS dylib   -> dist/libUnitedOne.dylib
tools/ios_device_test/build_device_test_wsl.sh # 2. device test app  -> dist/test_app.ipa
tools/patch_ipa.py                             # 3. inject dylib     -> dist/patched.ipa (unsigned)
tools/ota/sign_ipa.sh                          # 4. zsign with .p12 + .mobileprovision -> dist/patched_signed.ipa
tools/ota/ota_install.py                       # 5. manifest.plist + HTTPS host + QR code
```

Everything runs in WSL/Linux without a Mac. zsign (v1.1.3 linux-x86_64) and
LIEF are installed in `~/.cache/unitedone-ios/zsign/` and the WSL Python
environment respectively.

## 1. Dylib

```bash
wsl bash tools/ios_cross/build_ios_dylib_wsl.sh
```

Output: `dist/libUnitedOne.dylib` (Mach-O arm64, iOS 15.0+, LC_BUILD_VERSION
platform 2, 55 exported `u1_*` symbols, `__mod_init_func` constructor that
starts the console on `127.0.0.1:38470` three seconds after load).

## 2. Device test app

```bash
wsl bash tools/ios_device_test/build_device_test_wsl.sh
```

Output: `dist/test_app.ipa` (9.7 KB). The app (`com.unitedone.devicetest`)
does **not** link the dylib: it is the injection target. On launch it checks
`dlsym(RTLD_DEFAULT, "u1_api_version")`, calls `u1_api_version()` /
`u1_create()` / `u1_offset_count()`, then polls `http://127.0.0.1:38470/status`
and `/` and prints `RESULT: dylib loaded + console reachable on this iPhone`
on screen and in `NSLog` (`U1TEST:` lines in the device console).

## 3. Inject the dylib (`patch_ipa.py`)

```bash
wsl python3 tools/patch_ipa.py --ipa dist/test_app.ipa --dylib dist/libUnitedOne.dylib --out dist/patched.ipa
```

`patch_ipa.py` (LIEF):
- unzips the IPA, finds `Payload/<App>.app`
- copies the dylib to `<App>.app/Frameworks/libUnitedOne.dylib`
- adds `LC_LOAD_DYLIB @executable_path/Frameworks/libUnitedOne.dylib` to the
  main Mach-O (every slice) and strips its old code signature
- removes `_CodeSignature/` and `embedded.mobileprovision`
- optionally rewrites `CFBundleIdentifier` (`--bundle-id`),
  `CFBundleShortVersionString` (`--bundle-version`), `CFBundleVersion`
  (`--bundle-build`), `CFBundleDisplayName` (`--display-name`)
- re-zips to `dist/patched.ipa` (unsigned, executable bits preserved)

It also works on the decrypted Roblox IPA
(`com.roblox.robloxmobile_v2.751.1608_und3fined.ipa`, 101 MB) if you want to
patch Roblox itself instead of the test app; use `--bundle-id` when the
provisioning profile is not a wildcard.

## 4. Sign with zsign (`tools/ota/sign_ipa.sh`)

Needs a `.p12` (certificate + private key) and a `.mobileprovision` profile
that allows the bundle id and the iPhone's UDID:

```bash
wsl bash tools/ota/sign_ipa.sh /path/cert.p12 'p12-password' /path/profile.mobileprovision \
     dist/patched.ipa dist/patched_signed.ipa
```

Optional env: `BUNDLE_ID=com.yourname.unitedone` (change bundle id while
signing), `BUNDLE_NAME="UnitedOne"`. The script verifies the output IPA has
`_CodeSignature/CodeResources` and `embedded.mobileprovision`.

Without a certificate you can only make an ad-hoc signature for a quick check:

```bash
wsl ~/.cache/unitedone-ios/zsign/zsign -a -o dist/patched_adhoc.ipa dist/patched.ipa
```

Ad-hoc signed IPAs install only on jailbroken devices; a normal iPhone needs
a real certificate/profile.

## 5. OTA hosting + QR (`tools/ota/ota_install.py`)

### GitHub Pages (recommended: stable HTTPS, PC can be off)

```bash
python tools/ota/ota_install.py --ipa dist/patched_signed.ipa --mode pages
```

Pushes `patched.ipa`, `manifest.plist`, `icon.png`, `index.html` to the
`gh-pages` branch, enables GitHub Pages on the repo and prints the install
link + QR code for:

```
itms-services://?action=download-manifest&url=https%3A%2F%2Fjonesbeltner-create.github.io%2FExecutor-Test%2Fmanifest.plist
```

Live URL: https://jonesbeltner-create.github.io/Executor-Test/manifest.plist
(GitHub Pages limit: file < 100 MB, so the small test app fits; the 101 MB
Roblox IPA does not - use tunnel mode for that.)

### cloudflared quick tunnel (local server, any IPA size)

```bash
python tools/ota/ota_install.py --ipa dist/patched_signed.ipa --mode tunnel --port 8000
```

Starts a local HTTP server on `127.0.0.1:8000`, runs
`cloudflared tunnel --url http://localhost:8000` (auto-downloads
`cloudflared.exe` into `~/.cache/unitedone-ota/`), parses the
`https://<random>.trycloudflare.com` URL, writes `manifest.plist` with the
tunnel URLs and prints the QR code. Keep the window open while installing.

### manifest.plist

```xml
<dict>
  <key>items</key><array><dict>
    <key>assets</key><array>
      <dict><key>kind</key><string>software-package</string>
            <key>url</key><string>https://.../patched.ipa</string></dict>
      <dict><key>kind</key><string>display-image</string><key>needs-shine</key><false/>
            <key>url</key><string>https://.../icon.png</string></dict>
      <dict><key>kind</key><string>full-size-image</string><key>needs-shine</key><false/>
            <key>url</key><string>https://.../icon.png</string></dict>
    </array>
    <key>metadata</key><dict>
      <key>bundle-identifier</key><string>com.unitedone.devicetest</string>
      <key>bundle-version</key><string>1.0</string>
      <key>kind</key><string>software</string>
      <key>title</key><string>UnitedOne Device Test</string>
    </dict>
  </dict></array>
</dict>
```

The QR code encodes
`itms-services://?action=download-manifest&url=<url-encoded manifest.plist URL>`.
Scan it with the iPhone Camera app, tap Install, then open the app.

## What the user still has to provide

- `cert.p12` + its password, and `profile.mobileprovision` (a development or
  distribution certificate whose provisioning profile includes the iPhone
  UDID and the bundle id). Put them in `C:\Users\rayan\unitedone-signing\`
  and the pipeline can be finished in one command.

## No certificate? Free Apple ID route (iloader)

Apple does not issue signing certificates anonymously. The only free source is
a free Apple ID: Apple gives every Apple ID a "Personal Team" development
certificate (valid **7 days**, max 3 active sideloaded apps, up to 10 App IDs
per week, and the provisioning profile must list the iPhone's UDID).

`C:\Users\rayan\unitedone-signing\` is prepared with:

| File | What it is |
|---|---|
| `iloader.exe` | Official iloader v2.4.8 (Windows x64, open source): signs with a free Apple ID, registers the device UDID, creates the cert + profile, installs the IPA |
| `patched.ipa` | UnitedOne Device Test + `libUnitedOne.dylib` injected |
| `patched_roblox.ipa` | Decrypted Roblox 2.751.1608 + `libUnitedOne.dylib` injected (98.9 MB) |
| `test_app.ipa` | Device test app before injection |
| `AppleMobileDeviceSupport64.msi` | Apple USB driver (usbmuxd) extracted from the official iTunes setup |
| `iTunes64Setup.exe` | Official iTunes 12.13 setup from apple.com |

Steps:

1. Install the Apple USB driver (needs admin / UAC "Yes"):
   `msiexec /i C:\Users\rayan\unitedone-signing\AppleMobileDeviceSupport64.msi`
2. Connect the iPhone by USB and tap **Trust This Computer**.
3. Run `C:\Users\rayan\unitedone-signing\iloader.exe`, sign in with the Apple ID
   (email + password + 2FA), choose **Import IPA** and select `patched.ipa`
   (or `patched_roblox.ipa`). iloader creates the certificate and provisioning
   profile, registers the UDID, signs and installs.
4. The Device Test app shows `RESULT: dylib loaded + console reachable on this iPhone`;
   for patched Roblox, open Safari on the iPhone at `http://127.0.0.1:38470`
   (token `unitedone`).

Optional cable-free setup: in iloader choose **Install SideStore** while the
iPhone is connected; SideStore stores the free certificate and can re-sign and
install apps over Wi-Fi (refresh before the 7-day expiry).

## Cable-free with a free Apple ID (no USB): isidecli + GitHub Pages

If the iPhone cannot be connected by USB, the free Apple ID certificate can be
created entirely through Apple's developer API and the signed IPA installed
over the air:

1. Get the iPhone UDID without a cable: in Safari on the iPhone open
   `https://www.udid.my/` (or `https://get.udid.io/`), install the profile and
   copy the UDID it shows.
2. `isidecli` (Rust CLI from github.com/nab138/isideload) is installed at
   `C:\Users\rayan\.cargo\bin\isidecli.exe`. Run `bash tools/ota/free_sign.sh`:
   it prompts for the Apple ID email, password (hidden), the 2FA code and the
   UDID, then runs `isidecli sign dist/patched.ipa --register-device --udid <UDID>`
   which registers the device, creates the free development certificate and
   provisioning profile and writes `dist/patched_signed.ipa`.
3. Publish + QR: `python tools/ota/ota_install.py --ipa dist/patched_signed.ipa --mode pages`
   then scan the QR with the iPhone camera.
4. Free certificates expire after 7 days: re-run `isidecli sign ...` (the
   session is stored in the Windows Credential Manager) and re-publish.
