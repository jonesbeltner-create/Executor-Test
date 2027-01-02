# Direct install (over-the-air) for the iOS build

"Direct install" = the user opens one link in Safari on the iPhone, taps
Install, and Roblox with UnitedOne appears — no computer, no Apple ID, no
re-signing. It needs two things:

1. **A signing identity iOS accepts.** The IPA must be signed with a
   certificate + `.mobileprovision` that iOS will install over the air:
   - an **in-house (enterprise) distribution** profile (`ProvisionsAllDevices`
     = true, no device list) — works on every iPhone, or
   - an **ad-hoc** profile (`ProvisionedDevices` lists the UDIDs) — works only
     on the registered phones.
   Free Apple ID profiles never install over the air (they carry
   `LocalProvision = true`, see `docs/OTA_INSTALL.md`), and a **revoked**
   certificate signs fine but iOS refuses the install ("integrity could not be
   verified").
2. **HTTPS hosting** for `manifest.plist` and the IPA. This repo uses the
   `gh-pages` branch (GitHub Pages, HTTPS enforced):
   <https://jonesbeltner-create.github.io/Executor-Test/>.

## Where the certificate goes

Never inside the repository. Keep the files in
`C:\Users\<you>\.capy\work\ios_sign\` (outside the worktree):

| File | What |
|---|---|
| `unitedone.p12` | signing certificate + private key |
| `unitedone.mobileprovision` | matching provisioning profile |
| `password.txt` | the p12 password (only if you want it on disk) |

`tools/ios_sign/sign_ipa.py` defaults to those two paths and reads the
password from `--password` or `U1_SIGN_PASSWORD`; nothing secret is written to
the repo or to `dist/`.

## Pipeline

```bash
# 1. sign: checks the p12 against the profile, asks Apple OCSP whether the
#    certificate is revoked, signs with zsign, repacks with Unix modes, verifies
python tools/ios_sign/sign_ipa.py --password <p12 password>
# -> dist/UnitedOne-signed.ipa

# 2. publish to GitHub Pages (worktree of the gh-pages branch)
git worktree add .scratch/ghpages gh-pages
python tools/ios_sign/publish_ota.py --ipa dist/UnitedOne-signed.ipa
cd .scratch/ghpages && git add -A && git commit -m "Publish OTA build" && git push origin gh-pages
```

`publish_ota.py` writes `UnitedOne.ipa`, `manifest.plist` (bundle id
`com.roblox.robloxmobile`, version, IPA URL, icons) and `index.html` with the
install link:

```
itms-services://?action=download-manifest&url=https%3A%2F%2Fjonesbeltner-create.github.io%2FExecutor-Test%2Fmanifest.plist
```

The user opens <https://jonesbeltner-create.github.io/Executor-Test/> in
**Safari**, taps Install, then trusts the developer in Settings → General →
VPN & Device Management.

`tools/ios_sign/sign_ipa.py` uses `zsign` (WSL: `~/zsign/zsign`, v1.1.3) and
`tools/ota/repack_ipa.py` (zsign writes zip entries with `create_system=0`,
iOS then extracts the main binary without the executable bit). `zsign` embeds
the profile, applies the profile's entitlements and signs every nested
framework, dylib and appex.

## Bundle id vs profile app id

In-house profiles are issued for one App ID (e.g. `TEAM.com.company.app`), and
the app being signed usually has another bundle id. iOS installs it anyway:
GBox itself ships `com.nes.gbox` signed with the profile for
`278ZVZASU9.com.sabb.enterprise.mobilebanking.sendagiftwidget` (checked
2027-01-01 on `https://share.gbox.run/apps/GBoxES_v6.3.8.ipa`).
`tools/ota/verify_ipa.py` therefore only notes the difference for
`ProvisionsAllDevices` profiles and keeps it an error for device-bound ones.

## Live build (1 January 2027)

Published with the **The Saudi British Bank** in-house certificate (team
`278ZVZASU9`, profile `SAB sendagiftwidget In House`, app id
`278ZVZASU9.com.sabb.enterprise.mobilebanking.sendagiftwidget`,
`ProvisionsAllDevices`, profile + certificate valid until 2027-03-01, p12
matches the profile, OCSP: `Cert Status: good`) — the same certificate GBox
ships with.

```bash
python tools/ios_sign/sign_ipa.py \
  --p12 C:/Users/rayan/.capy/work/ios_sign/sabb.p12 \
  --profile C:/Users/rayan/.capy/work/ios_sign/sabb.mobileprovision \
  --password <pass> --strip-plugins --out dist/UnitedOne-signed.ipa
# -> OCSP: certificate is good (not revoked) ... stripped PlugIns (22 entries) ... SIGNATURE OK
#    dist/UnitedOne-signed.ipa 101,257,448 bytes
#    sha256 8112c54296d7307376f6d23e6c3e5cc640f493bbef72c55163d06e12b63963e2

python tools/ios_sign/publish_ota.py --ipa dist/UnitedOne-signed.ipa --pages-dir .scratch/ghpages
# -> gh-pages commit 27ea54e, Pages built, served copy sha256 identical
```

`--strip-plugins` removes `Payload/Roblox.app/PlugIns` before signing: an app
extension needs its own `embedded.mobileprovision` whose App ID matches the
extension's bundle id, and an in-house profile is issued for one App ID
(`278ZVZASU9.com.sabb.enterprise.mobilebanking.sendagiftwidget`), so
`RBWidgetExtension` / `RBNotificationServiceExtension` cannot be signed validly
with it — zsign signed them without a profile and installd rejects the whole
app (it sits at "Waiting…" / fails to install). Roblox runs without them; only
the widget and push notifications are gone. The first published build
(`0988b3c3…`, 101,910,270 bytes) still contained them.

Install page: <https://jonesbeltner-create.github.io/Executor-Test/> (Safari on
the iPhone → Install → trust *The Saudi British Bank* in Settings → General →
VPN & Device Management). Certificate files stay in
`C:\Users\rayan\.capy\work\ios_sign\` (`sabb.p12`, `sabb.mobileprovision`).

The certificate expires (and shared certificates get revoked without warning),
so when installs start failing re-check OCSP, and if it is revoked the direct
link goes away until another identity is available — GBox
(`docs/INSTALL_FOR_USERS.md`, method 1) is the fallback.

## Revoked certificate check (HANSSEM, 1 January 2027)

The certificate downloaded earlier from `NexSideloading/certificates`
(`HANSSEM (Hanssem Haru)`, team `J5K8N2ZRDL`, app id
`J5K8N2ZRDL.com.hanssem.iHaru`, all-devices, profile valid until 2027-06-26,
certificate until 2027-06-19, p12 matches the profile) is **revoked**:

```
$ openssl ocsp -issuer tools/ota/wwdrg3.pem -cert cert.pem \
    -url http://ocsp.apple.com/ocsp03-wwdrg3 -resp_text -noverify
Cert Status: revoked
Revocation Time: Dec 15 08:53:00 2026 GMT
Revocation Reason: certificateHold (0x6)
```

`sign_ipa.py` refused to sign with it (`refusing to sign: Apple revoked this
certificate, iOS will reject the app`), and the repo's own
`certificates_state.json` marks all 24 p12 certificates as revoked except
"The Saudi British Bank".

Check any candidate before signing:

```bash
openssl pkcs12 -in cert.p12 -nokeys -clcerts -passin pass:<pass> -legacy \
  | openssl x509 -outform PEM > cert.pem
openssl ocsp -issuer tools/ota/wwdrg3.pem -cert cert.pem \
  -url http://ocsp.apple.com/ocsp03-wwdrg3 -resp_text -noverify | grep -i "cert status\|revocation"
```

## Publishing to every download at once (2027-01-02)

`tools/ios_sign/publish_all.py` pushes one build to every place users download
it, so people who already installed an older build update from the same links:

1. GitHub Pages OTA (`gh-pages`): `UnitedOne.ipa` (SAB in-house signed),
   `manifest.plist`, `index.html` (rendered from `tools/ios_sign/install_page.html`,
   which keeps the troubleshooting FAQ and the "Already have UnitedOne? Updating"
   section — running `publish_ota.py` directly overwrote the page with the plain
   template, which is why the template now lives in the repo).
2. GitHub release `ios-v1.0` assets: `UnitedOne.ipa` (unsigned patched IPA for
   Sideloadly / ESign / Feather) and `UnitedOne-iOS.zip` (IPA +
   READ-ME-FIRST.txt, rebuilt by `tools/make_ios_install_bundle.py`).
   Existing assets are deleted and re-uploaded; the script checks the
   `sha256:` digest GitHub reports for each new asset.

```bash
python tools/ios_sign/publish_all.py \
  --unsigned dist/roblox_patched.ipa --signed dist/UnitedOne-signed.ipa \
  --pages-dir .scratch/ghpages --release-tag ios-v1.0 \
  --commit-message "Publish <what changed>"
```

Current live build (2027-01-02, build id `202701020009-aeaba8e-dirty`, dylib
sha256 `e5cfa089f36481aad52bdc4dbfe436607f9ea375deb8a13a6730e93291988337`):
gh-pages signed `UnitedOne.ipa` sha256 `82dfb3afbb8490a3…`, release
`UnitedOne.ipa` 99,536,795 bytes sha256 `bbbf854e026ed94a…`,
`UnitedOne-iOS.zip` 99,541,486 bytes sha256 `e196b6e459327fd5…`, and
`version.json` on gh-pages carries the same build id.

### In-app updater

`tools/ios_cross/build_ios_dylib_wsl.sh` stamps `U1_BUILD_ID` (UTC time + git
short hash) into the dylib and writes `dist/libUnitedOne.build.txt`;
`publish_all.py` copies that id into `version.json` and the install page.
`U1Overlay` polls `version.json` every 10 minutes and when the panel opens; if
the published `build` differs from `U1_BUILD_ID`, the Home tab shows
**Update <build> — tap to install** and the floating U1 button gets a green dot.
Tapping opens the `itms-services://` manifest, so iOS installs the new IPA over
the running app and keeps `Documents/UnitedOne` (scripts, config, console log).
Builds published before this change (no build id) do not poll; those users need
one more manual install from the page, after which updates are offered in-app.

## Script execution model (2027-01-01)

`InProcessVmBackend::resume` hands the loaded chunk to the game's scheduler
through the environment's `task.spawn` (runner stored in the executor
environment as `__unitedone_runner`: `pcall(fn)` + `rconsoleerr(tostring(err))`)
instead of resuming the thread itself. The script therefore runs on a
scheduler-owned Roblox thread: `task.wait` yields back to the game (the frame
keeps rendering and the scheduler resumes the script afterwards) instead of the
chunk blocking the VM thread for its whole run — the earlier behaviour showed
"finished: script yielded" after the first yield and froze the game on heavy
scripts. When the task library or the runner is unavailable the backend falls
back to the old `lua_pcall`/`lua_resume` path (the host suite exercises that
path). The runner closure gets the same treatment as every loaded chunk
(`registerClosure` + `grantProtoCapabilities`), so its own frame is not left
with the zero-capability default `Proto.userdata`.
