#!/usr/bin/env python3
"""Over-the-air (OTA) installer for a patched iOS IPA.

Builds an Apple OTA manifest.plist for the IPA and publishes it over HTTPS,
then prints a QR code for:

    itms-services://?action=download-manifest&url=<HTTPS_URL>/manifest.plist

Modes:
  tunnel  (default)  serves the IPA + manifest.plist from a local HTTP server
                     on 127.0.0.1:<port> and exposes it through a free
                     `cloudflared tunnel --url http://localhost:<port>` HTTPS URL
  pages              pushes the IPA + manifest.plist to a `gh-pages` branch of
                     a GitHub repo, enables GitHub Pages (HTTPS) and prints the
                     https://<owner>.github.io/<repo>/ URL (no tunnel needed)
  local              local HTTP only (no HTTPS; iOS will refuse the install,
                     useful to inspect the manifest)

Usage:
  python tools/ota/ota_install.py --ipa dist/patched_signed.ipa
  python tools/ota/ota_install.py --ipa dist/patched_signed.ipa --mode pages
  python tools/ota/ota_install.py --ipa dist/patched_signed.ipa --mode tunnel --port 8000

Requires: Python 3.9+ with `qrcode` (pip install qrcode), git (pages mode),
cloudflared (tunnel mode; auto-downloaded if missing).
"""
import argparse
import http.server
import json
import os
import plistlib
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import urllib.request
import zipfile
import zlib

try:
    import qrcode
except ImportError:
    qrcode = None


# --------------------------------------------------------------------------- utils
def log(msg):
    try:
        print(msg, flush=True)
    except UnicodeEncodeError:
        print(msg.encode("ascii", "replace").decode("ascii"), flush=True)


def read_ipa_metadata(ipa_path):
    with zipfile.ZipFile(ipa_path) as z:
        names = z.namelist()
        app_info = next(n for n in names if n.startswith("Payload/") and n.endswith(".app/Info.plist"))
        with z.open(app_info) as fh:
            info = plistlib.load(fh)
    return {
        "bundle_id": info.get("CFBundleIdentifier", "com.example.app"),
        "version": info.get("CFBundleShortVersionString", "1.0"),
        "build": info.get("CFBundleVersion", info.get("CFBundleShortVersionString", "1")),
        "title": info.get("CFBundleDisplayName") or info.get("CFBundleName") or "App",
    }


def build_manifest(ipa_url, icon_url, meta):
    assets = [{"kind": "software-package", "url": ipa_url}]
    if icon_url:
        base = icon_url.rsplit("/", 1)[0]
        assets.append({"kind": "display-image", "needs-shine": False, "url": f"{base}/icon-57.png"})
        assets.append({"kind": "full-size-image", "needs-shine": False, "url": icon_url})
    manifest = {
        "items": [
            {
                "assets": assets,
                "metadata": {
                    "bundle-identifier": meta["bundle_id"],
                    # Apple's manifest spec: bundle-version is CFBundleVersion.
                    "bundle-version": meta["build"],
                    "kind": "software",
                    "title": meta["title"],
                },
            }
        ]
    }
    return plistlib.dumps(manifest, fmt=plistlib.FMT_XML)


def write_png(path, width, height, pixel_fn):
    raw = bytearray()
    for y in range(height):
        raw.append(0)
        for x in range(width):
            raw.extend(pixel_fn(x, y))

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as fh:
        fh.write(png)


def make_icon(path, size=120):
    def pixel(x, y):
        border = 8
        if x < border or y < border or x >= size - border or y >= size - border:
            return (245, 245, 245)
        if abs(x - size // 2) < size // 8 and abs(y - size // 2) < size // 3:
            return (245, 245, 245)
        return (20, 20, 24)
    write_png(path, size, size, pixel)


def render_qr(data, png_path=None):
    if qrcode is None:
        log("qrcode module not installed (pip install qrcode); skipping QR")
        return
    qr = qrcode.QRCode(error_correction=qrcode.constants.ERROR_CORRECT_M, border=2)
    qr.add_data(data)
    qr.make(fit=True)
    matrix = qr.get_matrix()
    n = len(matrix)
    lines = []
    for y in range(0, n, 2):
        row = []
        for x in range(n):
            top = matrix[y][x]
            bottom = matrix[y + 1][x] if y + 1 < n else False
            row.append("\u2588" if top and bottom else "\u2580" if top else "\u2584" if bottom else " ")
        lines.append("".join(row))
    log("")
    log("=== QR code: scan with the iPhone camera ===")
    for line in lines:
        log(line)
    log("=============================================")
    if png_path:
        scale = 8
        margin = 4
        size = (n + margin * 2) * scale
        def pixel(x, y):
            mx = x // scale - margin
            my = y // scale - margin
            if 0 <= mx < n and 0 <= my < n and matrix[my][mx]:
                return (0, 0, 0)
            return (255, 255, 255)
        write_png(png_path, size, size, pixel)
        log(f"QR PNG: {png_path}")


def git_credentials():
    try:
        out = subprocess.run(["git", "credential", "fill"], input=b"protocol=https\nhost=github.com\n\n",
                             stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=30).stdout.decode()
    except Exception:
        return None, None
    user = password = None
    for line in out.splitlines():
        if line.startswith("username="):
            user = line[len("username="):]
        elif line.startswith("password="):
            password = line[len("password="):]
    return user, password


def http_get(url, method="GET", timeout=20):
    req = urllib.request.Request(url, method=method, headers={"User-Agent": "unitedone-ota/1.0"})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.status, resp.read()


def wait_until_served(manifest_url, ipa_url, timeout=60):
    deadline = time.time() + timeout
    last = None
    while time.time() < deadline:
        try:
            st, body = http_get(manifest_url)
            st2, _ = http_get(ipa_url, method="HEAD")
            if st == 200 and st2 == 200 and b"software-package" in body:
                return True
            last = f"manifest={st} ipa={st2}"
        except Exception as exc:
            last = str(exc)
        time.sleep(2)
    log(f"warning: URLs not confirmed reachable yet ({last})")
    return False


# --------------------------------------------------------------------------- staging
def stage(ipa_path, stage_dir, meta):
    os.makedirs(stage_dir, exist_ok=True)
    dest = os.path.join(stage_dir, "patched.ipa")
    try:
        import repack_ipa
        repack_ipa.repack(ipa_path, dest)
    except Exception:
        shutil.copyfile(ipa_path, dest)
    make_icon(os.path.join(stage_dir, "icon.png"), 512)
    make_icon(os.path.join(stage_dir, "icon-57.png"), 57)
    return dest


MANIFEST_NAME = "manifest.xml"


def write_manifest(stage_dir, base_url, meta):
    base = base_url.rstrip("/")
    manifest = build_manifest(f"{base}/patched.ipa", f"{base}/icon.png", meta)
    # Served as .xml so static hosts (GitHub Pages) send an XML content type;
    # iOS OTA expects application/xml or text/xml for the manifest.
    for name in ("manifest.plist", MANIFEST_NAME):
        with open(os.path.join(stage_dir, name), "wb") as fh:
            fh.write(manifest)
    index = f"""<!doctype html><html><head><meta charset="utf-8"><title>UnitedOne OTA</title></head>
<body style="font-family:sans-serif;max-width:640px;margin:2rem auto">
<h2>UnitedOne OTA install</h2>
<p><b>{meta['title']}</b> ({meta['bundle_id']} {meta['version']})</p>
<p><a href="itms-services://?action=download-manifest&amp;url={urllib.parse.quote(base + '/' + MANIFEST_NAME, safe='')}">Install on iPhone</a></p>
<ul><li><a href="{MANIFEST_NAME}">{MANIFEST_NAME}</a></li><li><a href="manifest.plist">manifest.plist</a></li><li><a href="patched.ipa">patched.ipa</a></li></ul>
</body></html>"""
    with open(os.path.join(stage_dir, "index.html"), "w", encoding="utf-8") as fh:
        fh.write(index)
    return os.path.join(stage_dir, MANIFEST_NAME)


# --------------------------------------------------------------------------- modes
class OtaRequestHandler(http.server.SimpleHTTPRequestHandler):
    extensions_map = {
        **http.server.SimpleHTTPRequestHandler.extensions_map,
        ".xml": "application/xml",
        ".plist": "application/xml",
        ".ipa": "application/octet-stream",
        ".mobileprovision": "application/octet-stream",
    }

    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        super().end_headers()


def run_local_server(stage_dir, port):
    handler = lambda *a, **kw: OtaRequestHandler(*a, directory=stage_dir, **kw)
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    return server


def find_cloudflared():
    exe = "cloudflared.exe" if os.name == "nt" else "cloudflared"
    candidates = [
        os.environ.get("CLOUDFLARED"),
        os.path.join("tools", "bin", exe),
        os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "tools", "bin", exe),
        shutil.which("cloudflared"),
    ]
    for c in candidates:
        if c and os.path.isfile(c):
            return c
    cache = os.path.join(os.path.expanduser("~"), ".cache", "unitedone-ota")
    os.makedirs(cache, exist_ok=True)
    dest = os.path.join(cache, exe)
    if not os.path.isfile(dest):
        url = ("https://github.com/cloudflare/cloudflared/releases/latest/download/cloudflared-windows-amd64.exe"
               if os.name == "nt" else
               "https://github.com/cloudflare/cloudflared/releases/latest/download/cloudflared-linux-amd64")
        log(f"downloading cloudflared from {url}")
        req = urllib.request.Request(url, headers={"User-Agent": "unitedone-ota/1.0"})
        with urllib.request.urlopen(req, timeout=300) as resp, open(dest, "wb") as fh:
            shutil.copyfileobj(resp, fh)
        os.chmod(dest, 0o755)
    return dest


def mode_tunnel(args, stage_dir, meta):
    port = args.port
    server = run_local_server(stage_dir, port)
    log(f"local HTTP server: http://127.0.0.1:{port}/ (serving {stage_dir})")
    cf = find_cloudflared()
    log(f"starting cloudflared tunnel ({cf})")
    proc = subprocess.Popen([cf, "tunnel", "--url", f"http://127.0.0.1:{port}", "--no-autoupdate"],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
    tunnel_log_path = os.path.join(tempfile.gettempdir(), "unitedone_tunnel.log")
    tunnel_log = open(tunnel_log_path, "w", encoding="utf-8")
    log(f"cloudflared log: {tunnel_log_path}")
    tunnel_url = None
    url_re = re.compile(r"https://[a-z0-9-]+\.trycloudflare\.com")
    start = time.time()
    while time.time() - start < 60:
        line = proc.stdout.readline()
        if not line:
            if proc.poll() is not None:
                break
            continue
        tunnel_log.write(line)
        tunnel_log.flush()
        if "trycloudflare.com" in line:
            log("cloudflared: " + line.strip())
        m = url_re.search(line)
        if m:
            tunnel_url = m.group(0)
            break
    if not tunnel_url:
        proc.terminate()
        raise SystemExit("cloudflared did not print a trycloudflare.com URL")
    log(f"tunnel URL: {tunnel_url}")
    write_manifest(stage_dir, tunnel_url, meta)
    manifest_url = f"{tunnel_url}/{MANIFEST_NAME}"
    ipa_url = f"{tunnel_url}/patched.ipa"
    wait_until_served(manifest_url, ipa_url, timeout=60)
    install_url = "itms-services://?action=download-manifest&url=" + urllib.parse.quote(manifest_url, safe="")
    log("")
    log(f"manifest: {manifest_url}")
    log(f"ipa:      {ipa_url}")
    log(f"install:  {install_url}")
    render_qr(install_url, args.qr_png)
    log("")
    log("Keep this window open while installing. Press Ctrl+C to stop the server and tunnel.")
    try:
        while proc.poll() is None:
            time.sleep(1)
    except KeyboardInterrupt:
        log("stopping...")
    finally:
        try:
            proc.terminate()
        except Exception:
            pass
        server.shutdown()


def mode_pages(args, stage_dir, meta):
    repo = args.repo
    owner, name = repo.split("/", 1)
    base_url = f"https://{owner.lower()}.github.io/{name}/"
    write_manifest(stage_dir, base_url, meta)
    user, token = git_credentials()
    if not token:
        raise SystemExit("no GitHub credentials available via git credential fill")
    log(f"publishing {stage_dir} -> {repo} branch {args.pages_branch}")
    work = tempfile.mkdtemp(prefix="u1pages-")
    try:
        for f in os.listdir(stage_dir):
            shutil.copyfile(os.path.join(stage_dir, f), os.path.join(work, f))
        with open(os.path.join(work, ".nojekyll"), "w") as fh:
            fh.write("")
        env = dict(os.environ, GIT_TERMINAL_PROMPT="0")
        def git(*a):
            r = subprocess.run(["git", "-C", work] + list(a), env=env, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True)
            if r.returncode != 0:
                raise SystemExit(f"git {' '.join(a)} failed:\n{r.stdout}")
            return r.stdout
        git("init", "-q")
        git("config", "user.name", "UnitedOne OTA")
        git("config", "user.email", "unitedone-ota@users.noreply.github.com")
        git("add", "-A")
        git("commit", "-q", "-m", f"Publish OTA build {meta['bundle_id']} {meta['version']}")
        remote = f"https://github.com/{repo}.git"
        git("remote", "add", "origin", remote)
        git("push", "-q", "-f", "origin", f"HEAD:refs/heads/{args.pages_branch}")
        log("pushed")
    finally:
        shutil.rmtree(work, ignore_errors=True)

    api = f"https://api.github.com/repos/{repo}/pages"
    headers = {"Authorization": f"Bearer {token}", "Accept": "application/vnd.github+json",
               "User-Agent": "unitedone-ota/1.0"}
    body = json.dumps({"source": {"branch": args.pages_branch, "path": "/"}}).encode()
    for method in ("POST", "PUT"):
        req = urllib.request.Request(api, data=body, headers={**headers, "Content-Type": "application/json"},
                                     method=method)
        try:
            with urllib.request.urlopen(req, timeout=30) as resp:
                log(f"GitHub Pages enabled ({resp.status}): {base_url}")
                break
        except urllib.error.HTTPError as exc:
            detail = exc.read().decode(errors="replace")[:200]
            if exc.code == 409 and method == "POST":
                continue
            log(f"GitHub Pages API {method} -> HTTP {exc.code}: {detail}")
            if exc.code not in (409, 422):
                raise SystemExit("could not enable GitHub Pages")

    manifest_url = base_url + MANIFEST_NAME
    ipa_url = base_url + "patched.ipa"
    log(f"waiting for GitHub Pages to publish {base_url} ...")
    wait_until_served(manifest_url, ipa_url, timeout=args.pages_timeout)
    install_url = "itms-services://?action=download-manifest&url=" + urllib.parse.quote(manifest_url, safe="")
    log("")
    log(f"manifest: {manifest_url}")
    log(f"ipa:      {ipa_url}")
    log(f"install:  {install_url}")
    render_qr(install_url, args.qr_png)


def mode_local(args, stage_dir, meta):
    base = f"http://127.0.0.1:{args.port}"
    write_manifest(stage_dir, base, meta)
    run_local_server(stage_dir, args.port)
    manifest_url = base + "/" + MANIFEST_NAME
    install_url = "itms-services://?action=download-manifest&url=" + urllib.parse.quote(manifest_url, safe="")
    log(f"local server: {base}/manifest.plist and {base}/patched.ipa (plain HTTP; iOS OTA install needs HTTPS)")
    log(f"install: {install_url}")
    render_qr(install_url, args.qr_png)
    try:
        while True:
            time.sleep(1)
    except KeyboardInterrupt:
        pass


def main():
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    ap = argparse.ArgumentParser(description="OTA installer: manifest.plist + HTTPS host + QR code")
    ap.add_argument("--ipa", required=True, help="signed patched IPA")
    ap.add_argument("--mode", choices=["tunnel", "pages", "local"], default="tunnel")
    ap.add_argument("--port", type=int, default=8000, help="local HTTP port (tunnel/local modes)")
    ap.add_argument("--stage-dir", default=None, help="staging directory (default dist/ota)")
    ap.add_argument("--repo", default="jonesbeltner-create/Executor-Test", help="owner/repo for pages mode")
    ap.add_argument("--pages-branch", default="gh-pages")
    ap.add_argument("--pages-timeout", type=int, default=180, help="seconds to wait for Pages to go live")
    ap.add_argument("--qr-png", default=None, help="save the QR code as PNG (default dist/ota-qr.png)")
    ap.add_argument("--title", default=None, help="override CFBundleDisplayName in the manifest")
    args = ap.parse_args()

    if not os.path.isfile(args.ipa):
        raise SystemExit(f"IPA not found: {args.ipa}")
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    stage_dir = os.path.abspath(args.stage_dir or os.path.join(root, "dist", "ota"))
    args.qr_png = os.path.abspath(args.qr_png or os.path.join(root, "dist", "ota-qr.png"))
    meta = read_ipa_metadata(args.ipa)
    if args.title:
        meta["title"] = args.title
    log(f"IPA: {args.ipa} ({os.path.getsize(args.ipa)} bytes)")
    log(f"app: {meta['title']} | bundle id {meta['bundle_id']} | version {meta['version']}")
    stage(args.ipa, stage_dir, meta)
    if args.mode == "tunnel":
        mode_tunnel(args, stage_dir, meta)
    elif args.mode == "pages":
        mode_pages(args, stage_dir, meta)
    else:
        mode_local(args, stage_dir, meta)


if __name__ == "__main__":
    sys.exit(main())
