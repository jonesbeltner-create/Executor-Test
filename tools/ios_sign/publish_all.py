#!/usr/bin/env python3
"""Pushes one iOS build to every download at once.

Targets updated together:
  1. GitHub Pages OTA (gh-pages branch): UnitedOne.ipa (in-house signed),
     manifest.plist and index.html -> https://<owner>.github.io/<repo>/
  2. GitHub release assets (default ios-v1.0):
       UnitedOne.ipa      the unsigned patched IPA (Sideloadly / ESign / Feather)
       UnitedOne-iOS.zip  the same IPA plus READ-ME-FIRST.txt

Every existing link (the OTA page and the release download URLs) serves the
new build after this runs, so users who already installed an older build can
update from the same place.

Usage:
  export GH_TOKEN=...   # or rely on `git credential fill`
  python tools/ios_sign/publish_all.py \
      --unsigned dist/roblox_patched.ipa \
      --signed dist/UnitedOne-signed.ipa \
      --pages-dir .scratch/ghpages \
      --release-tag ios-v1.0
"""
import argparse
import hashlib
import json
import os
import plistlib
import shutil
import subprocess
import sys
import time
import urllib.parse
import zipfile


def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def read_ipa(ipa):
    with zipfile.ZipFile(ipa) as z:
        apps = [n for n in z.namelist() if n.startswith("Payload/") and n.endswith(".app/")]
        if not apps:
            # Zip files without directory entries still contain the app files.
            names = z.namelist()
            first = next(n for n in names if n.startswith("Payload/") and n.endswith("/Info.plist"))
            app = first[: first.rindex("/Info.plist") + 1]
            info = plistlib.loads(z.read(app + "Info.plist"))
            dylib = z.read(app + "Frameworks/libUnitedOne.dylib")
            return info, dylib
        app = apps[0]
        info = plistlib.loads(z.read(app + "Info.plist"))
        dylib = z.read(app + "Frameworks/libUnitedOne.dylib")
    return info, dylib


def curl(args, token, data_path=None):
    cmd = ["curl.exe" if os.name == "nt" else "curl", "-sS", "-L", "--fail-with-body"]
    cmd += ["-H", f"Authorization: Bearer {token}", "-H", "Accept: application/vnd.github+json",
            "-H", "X-GitHub-Api-Version: 2022-11-28"]
    cmd += args
    if data_path:
        cmd += ["--data-binary", f"@{data_path}", "-H", "Content-Type: application/octet-stream"]
    result = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if result.returncode != 0:
        raise RuntimeError(f"curl failed ({result.returncode}): {result.stderr.strip() or result.stdout.strip()}")
    return result.stdout


def github_token():
    token = os.environ.get("GH_TOKEN") or os.environ.get("GITHUB_TOKEN")
    if token:
        return token
    result = subprocess.run(["git", "credential", "fill"], input="protocol=https\nhost=github.com\n\n",
                            capture_output=True, text=True)
    for line in result.stdout.splitlines():
        if line.startswith("password="):
            return line.split("=", 1)[1]
    raise SystemExit("no GitHub token: set GH_TOKEN or sign in with git credential")


def publish_release(repo, tag, token, assets):
    release = json.loads(curl([f"https://api.github.com/repos/{repo}/releases/tags/{tag}"], token))
    release_id = release["id"]
    existing = {asset["name"]: asset for asset in release.get("assets", [])}
    uploaded = []
    for name, path in assets.items():
        old = existing.get(name)
        if old:
            curl(["-X", "DELETE", f"https://api.github.com/repos/{repo}/releases/assets/{old['id']}"], token)
            print(f"  removed old asset {name} ({old['size']} bytes)")
        query = urllib.parse.urlencode({"name": name})
        body = curl(["-X", "POST",
                     f"https://uploads.github.com/repos/{repo}/releases/{release_id}/assets?{query}"],
                    token, data_path=path)
        asset = json.loads(body)
        expected = sha256_file(path)
        digest = asset.get("digest", "")
        ok = digest == f"sha256:{expected}" if digest else True
        uploaded.append((name, asset["id"], asset["size"], expected, ok))
        print(f"  uploaded {name}: {asset['size']} bytes sha256 {expected[:16]}... {'OK' if ok else 'DIGEST MISMATCH'}")
        if not ok:
            raise SystemExit(f"asset digest mismatch for {name}: {digest}")
    return uploaded


def publish_pages(pages_dir, signed, unsigned, base_url, build_id, build_label, date_label, title,
                  commit, push):
    info, dylib = read_ipa(signed)
    bundle_id = info["CFBundleIdentifier"]
    version = info.get("CFBundleShortVersionString", "1.0")
    base = base_url.rstrip("/")
    os.makedirs(pages_dir, exist_ok=True)
    shutil.copyfile(signed, os.path.join(pages_dir, "UnitedOne.ipa"))
    # version.json is polled by the in-app updater: the overlay compares "build"
    # with the U1_BUILD_ID compiled into its dylib and offers an in-place
    # update (itms-services manifest) when they differ.
    version_doc = {
        "build": build_id,
        "version": version,
        "date": date_label,
        "dylib_sha256": hashlib.sha256(dylib).hexdigest(),
        "ipa": f"{base}/UnitedOne.ipa",
        "manifest": f"{base}/manifest.plist",
        "install": "itms-services://?action=download-manifest&url=" + urllib.parse.quote(
            base + "/manifest.plist", safe=""),
    }
    with open(os.path.join(pages_dir, "version.json"), "w", encoding="utf-8", newline="\n") as fh:
        json.dump(version_doc, fh, indent=2)
        fh.write("\n")
    manifest = {
        "items": [{
            "assets": [
                {"kind": "software-package", "url": f"{base}/UnitedOne.ipa"},
                {"kind": "display-image", "needs-shine": False, "url": f"{base}/icon-57.png"},
                {"kind": "full-size-image", "needs-shine": False, "url": f"{base}/icon.png"},
            ],
            "metadata": {
                "bundle-identifier": bundle_id,
                "bundle-version": version,
                "kind": "software",
                "title": title,
            },
        }]
    }
    with open(os.path.join(pages_dir, "manifest.plist"), "wb") as fh:
        fh.write(plistlib.dumps(manifest, fmt=plistlib.FMT_XML))
    install = "itms-services://?action=download-manifest&url=" + urllib.parse.quote(
        base + "/manifest.plist", safe="")
    template = os.path.join(os.path.dirname(os.path.abspath(__file__)), "install_page.html")
    with open(template, encoding="utf-8") as fh:
        html = fh.read()
    html = (html.replace("{version}", version)
                .replace("{build}", build_label)
                .replace("{date}", date_label)
                .replace("{install}", install)
                .replace("{title}", title))
    with open(os.path.join(pages_dir, "index.html"), "w", encoding="utf-8", newline="\n") as fh:
        fh.write(html)
    print(f"  pages dir updated: {pages_dir}/UnitedOne.ipa sha256 {sha256_file(signed)[:16]}... "
          f"dylib sha256 {hashlib.sha256(dylib).hexdigest()[:16]}...")
    if commit:
        def git(*args):
            result = subprocess.run(["git", "-C", pages_dir, *args], capture_output=True, text=True)
            if result.returncode != 0:
                raise RuntimeError(f"git {' '.join(args)} failed: {result.stderr.strip() or result.stdout.strip()}")
            return result.stdout
        git("add", "-A")
        status = git("status", "--porcelain")
        if status.strip():
            git("commit", "-m", commit)
            if push:
                git("push", "origin", "HEAD:gh-pages")
                print("  pushed gh-pages")
        else:
            print("  gh-pages already up to date")
    return version


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--unsigned", default="dist/roblox_patched.ipa")
    parser.add_argument("--signed", default="dist/UnitedOne-signed.ipa")
    parser.add_argument("--zip", default="dist/UnitedOne-iOS.zip")
    parser.add_argument("--pages-dir", default=".scratch/ghpages")
    parser.add_argument("--base-url", default="https://jonesbeltner-create.github.io/Executor-Test")
    parser.add_argument("--repo", default="jonesbeltner-create/Executor-Test")
    parser.add_argument("--release-tag", default="ios-v1.0")
    parser.add_argument("--title", default="Roblox")
    parser.add_argument("--build", default=None, help="build label on the install page")
    parser.add_argument("--date", default=None, help="date label on the install page")
    parser.add_argument("--commit-message", default=None)
    parser.add_argument("--skip-pages", action="store_true")
    parser.add_argument("--skip-release", action="store_true")
    parser.add_argument("--skip-zip", action="store_true")
    parser.add_argument("--no-push", action="store_true", help="commit gh-pages but do not push")
    args = parser.parse_args()

    info, dylib = read_ipa(args.signed)
    dylib_hash = hashlib.sha256(dylib).hexdigest()
    build_file = os.path.join("dist", "libUnitedOne.build.txt")
    build_id = None
    if os.path.exists(build_file):
        with open(build_file, encoding="utf-8") as fh:
            build_id = fh.read().strip() or None
    build_id = args.build or build_id or f"dylib-{dylib_hash[:10]}"
    build = f"{build_id} &middot; dylib {dylib_hash[:10]}"
    date = args.date or time.strftime("%Y-%m-%d")

    if not args.skip_zip:
        print("== building UnitedOne-iOS.zip")
        subprocess.run([sys.executable, "tools/make_ios_install_bundle.py",
                        "--ipa", args.unsigned, "--out", args.zip], check=True)

    if not args.skip_pages:
        print("== publishing gh-pages OTA")
        publish_pages(args.pages_dir, args.signed, args.unsigned, args.base_url, build_id, build,
                      date, args.title, args.commit_message, not args.no_push)

    if not args.skip_release:
        print(f"== publishing release {args.release_tag} assets")
        token = github_token()
        assets = {"UnitedOne.ipa": args.unsigned}
        if not args.skip_zip:
            assets["UnitedOne-iOS.zip"] = args.zip
        publish_release(args.repo, args.release_tag, token, assets)

    print("done: every iOS download now serves the same build",
          f"(build id {build_id}, dylib sha256 {dylib_hash})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
