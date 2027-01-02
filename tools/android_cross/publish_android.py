#!/usr/bin/env python3
"""Publishes the Android APK to a GitHub release (and optionally the install page).

Uploads dist/UnitedOne-android.apk to the release tag (created when missing),
replacing any asset with the same name so the existing download link always
serves the newest build, and prints the URL and sha256.

Usage:
  export GH_TOKEN=...   # or rely on `git credential fill`
  python tools/android_cross/publish_android.py \
      --apk dist/UnitedOne-android.apk --release-tag android-v1.0
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
import urllib.parse


def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def curl(args, token, data_path=None, data_json=None):
    cmd = ["curl.exe" if os.name == "nt" else "curl", "-sS", "-L", "--fail-with-body"]
    cmd += ["-H", f"Authorization: Bearer {token}", "-H", "Accept: application/vnd.github+json",
            "-H", "X-GitHub-Api-Version: 2022-11-28"]
    cmd += args
    if data_json is not None:
        cmd += ["-H", "Content-Type: application/json", "--data-binary", data_json]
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


def find_release(repo, tag, token):
    result = subprocess.run(
        ["curl.exe" if os.name == "nt" else "curl", "-sS", "-o", "-", "-w", "\n%{http_code}",
         "-H", f"Authorization: Bearer {token}", "-H", "Accept: application/vnd.github+json",
         f"https://api.github.com/repos/{repo}/releases/tags/{tag}"],
        capture_output=True, text=True, encoding="utf-8", errors="replace")
    body, _, status = result.stdout.rpartition("\n")
    if status.strip() == "200":
        return json.loads(body)
    if status.strip() == "404":
        return None
    raise RuntimeError(f"release lookup failed ({status}): {body[:300]}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--apk", default="dist/UnitedOne-android.apk")
    parser.add_argument("--asset-name", default="UnitedOne-android.apk")
    parser.add_argument("--repo", default="jonesbeltner-create/Executor-Test")
    parser.add_argument("--release-tag", default="android-v1.0")
    parser.add_argument("--release-name", default="UnitedOne for Android v1.0")
    parser.add_argument("--notes", default=None)
    parser.add_argument("--prerelease", action="store_true")
    args = parser.parse_args()

    if not os.path.exists(args.apk):
        raise SystemExit(f"APK not found: {args.apk}")
    token = github_token()
    digest = sha256_file(args.apk)
    size = os.path.getsize(args.apk)

    release = find_release(args.repo, args.release_tag, token)
    if release is None:
        payload = json.dumps({
            "tag_name": args.release_tag,
            "name": args.release_name,
            "body": args.notes or f"UnitedOne for Android — {args.asset_name}",
            "draft": False,
            "prerelease": args.prerelease,
        })
        release = json.loads(curl(["-X", "POST", f"https://api.github.com/repos/{args.repo}/releases"],
                                  token, data_json=payload))
        print(f"created release {args.release_tag} ({release['id']})")
    release_id = release["id"]
    for asset in release.get("assets", []):
        if asset["name"] == args.asset_name:
            curl(["-X", "DELETE", f"https://api.github.com/repos/{args.repo}/releases/assets/{asset['id']}"],
                 token)
            print(f"removed old asset {asset['name']} ({asset['size']} bytes)")
    query = urllib.parse.urlencode({"name": args.asset_name})
    asset = json.loads(curl(["-X", "POST",
                             f"https://uploads.github.com/repos/{args.repo}/releases/{release_id}/assets?{query}"],
                            token, data_path=args.apk))
    reported = asset.get("digest", "")
    if reported and reported != f"sha256:{digest}":
        raise SystemExit(f"asset digest mismatch: {reported} != sha256:{digest}")
    print(f"uploaded {args.asset_name}: {size} bytes sha256 {digest}")
    print(f"download: {asset['browser_download_url']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
