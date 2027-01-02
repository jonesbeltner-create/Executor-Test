#!/usr/bin/env python3
"""Publishes a signed IPA for direct (over-the-air) install on iPhone.

Writes into the GitHub Pages worktree:
  UnitedOne.ipa     the signed IPA (served directly, no redirect)
  manifest.plist    Apple OTA manifest (bundle id, version, ipa URL, icons)
  index.html        a page with the itms-services:// install link

Then commit + push the gh-pages branch; GitHub Pages serves it at --base-url.

Usage:
  git worktree add .scratch/ghpages gh-pages
  python tools/ios_sign/publish_ota.py --ipa dist/UnitedOne-signed.ipa
  cd .scratch/ghpages && git add -A && git commit -m "Publish OTA build" && git push origin gh-pages

Only works with a certificate iOS accepts: an in-house (enterprise) profile
with ProvisionsAllDevices, or an ad-hoc profile that lists the device UDIDs.
A revoked certificate or a free-account profile (LocalProvision) installs
nothing over the air.
"""
import argparse
import hashlib
import os
import plistlib
import shutil
import time
import urllib.parse
import zipfile


def read_ipa(ipa):
    with zipfile.ZipFile(ipa) as z:
        app = next(n for n in z.namelist() if n.startswith("Payload/") and n.endswith(".app/"))
        info = plistlib.loads(z.read(app + "Info.plist"))
        prov = z.read(app + "embedded.mobileprovision")
    return info, prov


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--ipa", default="dist/UnitedOne-signed.ipa")
    parser.add_argument("--pages-dir", default=".scratch/ghpages")
    parser.add_argument("--base-url", default="https://jonesbeltner-create.github.io/Executor-Test")
    parser.add_argument("--name", default="UnitedOne.ipa")
    parser.add_argument("--title", default="Roblox")
    parser.add_argument("--bundle-id", default=None)
    parser.add_argument("--bundle-version", default=None)
    parser.add_argument("--template", default=None,
                        help="HTML page template (default: install_page.html next to this script)")
    parser.add_argument("--build", default=None, help="build label shown on the page")
    parser.add_argument("--date", default=None, help="publish date shown on the page")
    args = parser.parse_args()

    info, _ = read_ipa(args.ipa)
    bundle_id = args.bundle_id or info["CFBundleIdentifier"]
    version = args.bundle_version or info.get("CFBundleShortVersionString", "1.0")
    base = args.base_url.rstrip("/")
    if not args.build or not args.date:
        digest = hashlib.sha256(open(args.ipa, "rb").read()).hexdigest()[:10]
        args.build = args.build or f"sha256 {digest}"
        args.date = args.date or time.strftime("%Y-%m-%d")

    shutil.copyfile(args.ipa, os.path.join(args.pages_dir, args.name))
    manifest = {
        "items": [{
            "assets": [
                {"kind": "software-package", "url": f"{base}/{args.name}"},
                {"kind": "display-image", "needs-shine": False, "url": f"{base}/icon-57.png"},
                {"kind": "full-size-image", "needs-shine": False, "url": f"{base}/icon.png"},
            ],
            "metadata": {
                "bundle-identifier": bundle_id,
                "bundle-version": version,
                "kind": "software",
                "title": args.title,
            },
        }]
    }
    with open(os.path.join(args.pages_dir, "manifest.plist"), "wb") as fh:
        fh.write(plistlib.dumps(manifest, fmt=plistlib.FMT_XML))

    install = "itms-services://?action=download-manifest&url=" + urllib.parse.quote(base + "/manifest.plist", safe="")
    template_path = args.template or os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                                  "install_page.html")
    if os.path.exists(template_path):
        with open(template_path, encoding="utf-8") as fh:
            html = fh.read()
        html = (html.replace("{version}", version)
                    .replace("{build}", args.build)
                    .replace("{date}", args.date)
                    .replace("{install}", install)
                    .replace("{title}", args.title))
    else:
        html = f"""<!doctype html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>UnitedOne - install</title>
<style>body{{font-family:-apple-system,system-ui,sans-serif;max-width:34rem;margin:2rem auto;padding:0 1.25rem;line-height:1.5}}
a.install{{display:block;text-align:center;background:#111;color:#fff;text-decoration:none;font-size:1.35rem;font-weight:600;padding:1rem;border-radius:14px;margin:1.5rem 0}}</style>
</head><body>
<h1>UnitedOne for iPhone</h1>
<p>Roblox {version} with UnitedOne built in. Open this page in <b>Safari</b> on the iPhone.</p>
<a class="install" href="{install}">Install UnitedOne</a>
<ol>
<li>Tap <b>Install UnitedOne</b>, then <b>Install</b>.</li>
<li>Settings &rarr; General &rarr; <b>VPN &amp; Device Management</b> &rarr; trust the developer.</li>
<li>Open Roblox, join a game, tap the round <b>U1</b> button.</li>
</ol>
</body></html>
"""
    with open(os.path.join(args.pages_dir, "index.html"), "w", encoding="utf-8", newline="\n") as fh:
        fh.write(html)
    print("wrote", args.pages_dir, "->", f"{base}/{args.name}")
    print("install link:", install)


if __name__ == "__main__":
    raise SystemExit(main())
