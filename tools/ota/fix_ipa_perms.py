#!/usr/bin/env python3
"""Re-packs a signed IPA with the file modes iOS expects.

Some signers (isideload/isidecli) write every zip entry as 0644, which leaves
the main executable and injected dylibs without the executable bit. Xcode and
the App Store write 0755 for the main binary and for frameworks/dylibs.
Zip metadata is not covered by the code signature, so fixing the modes keeps
the signature valid.

Usage: python tools/ota/fix_ipa_perms.py <in.ipa> [out.ipa]
"""
import os
import plistlib
import stat
import sys
import tempfile
import zipfile


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    src = sys.argv[1]
    dst = sys.argv[2] if len(sys.argv) > 2 else src
    work = tempfile.mkdtemp(prefix="u1perms-")
    try:
        with zipfile.ZipFile(src) as z:
            z.extractall(work)
        payload = os.path.join(work, "Payload")
        app = next(os.path.join(payload, d) for d in os.listdir(payload) if d.endswith(".app"))
        with open(os.path.join(app, "Info.plist"), "rb") as fh:
            info = plistlib.load(fh)
        exe = info.get("CFBundleExecutable")
        exec_files = {os.path.join(app, exe)} if exe else set()
        frameworks = os.path.join(app, "Frameworks")
        if os.path.isdir(frameworks):
            for root, _dirs, files in os.walk(frameworks):
                for f in files:
                    if f.endswith(".dylib"):
                        exec_files.add(os.path.join(root, f))
        tmp = dst + ".tmp"
        with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as z:
            for root, dirs, files in os.walk(work):
                dirs.sort()
                rel_root = os.path.relpath(root, work)
                if rel_root != ".":
                    zi = zipfile.ZipInfo(rel_root.replace(os.sep, "/") + "/")
                    zi.external_attr = (stat.S_IFDIR | 0o755) << 16
                    z.writestr(zi, b"")
                for f in sorted(files):
                    full = os.path.join(root, f)
                    arc = os.path.relpath(full, work).replace(os.sep, "/")
                    mode = 0o755 if full in exec_files else 0o644
                    zi = zipfile.ZipInfo(arc)
                    zi.external_attr = (stat.S_IFREG | mode) << 16
                    zi.compress_type = zipfile.ZIP_DEFLATED
                    with open(full, "rb") as fh:
                        z.writestr(zi, fh.read())
        os.replace(tmp, dst)
        print(f"repacked {dst}: {len(exec_files)} executable file(s) set to 0755")
        return 0
    finally:
        import shutil
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
