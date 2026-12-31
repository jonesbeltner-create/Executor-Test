#!/usr/bin/env python3
"""Repacks an IPA so every zip entry carries Unix attributes (create_system=3).

IPAs written on Windows (Python zipfile, zip crate, zsign, isidecli) store
create_system=0 (FAT), so iOS ignores the Unix mode bits in external_attr and
extracts the main executable and dylibs without the executable bit.
This rewrites the archive with create_system=3 and explicit modes: 0755 for
Mach-O binaries and directories, 0644 for everything else.

Usage: python tools/ota/repack_ipa.py <in.ipa> <out.ipa>
"""
import os
import struct
import sys
import zipfile

UNIX = 3
MACHO_MAGICS = {b"\xcf\xfa\xed\xfe", b"\xce\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xbe\xba\xfe\xca"}


def is_macho(data):
    return len(data) >= 4 and data[:4] in MACHO_MAGICS


def repack(src, dst):
    zin = zipfile.ZipFile(src)
    names = zin.namelist()
    entries = {}
    for n in names:
        zi = zin.getinfo(n)
        entries[n] = (zi, zin.read(n))
    dirs = set()
    for n in names:
        parts = n.rstrip("/").split("/")
        for i in range(1, len(parts)):
            dirs.add("/".join(parts[:i]) + "/")
    order = set(n for n in names if n.endswith("/")) | dirs
    files = [n for n in names if not n.endswith("/")]
    files.sort()
    tmp = dst + ".tmp"
    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as zout:
        def write_dir(n):
            zi2 = zipfile.ZipInfo(n, date_time=(2026, 1, 1, 0, 0, 0))
            zi2.create_system = UNIX
            zi2.external_attr = 0o040755 << 16
            zi2.compress_type = zipfile.ZIP_STORED
            zout.writestr(zi2, b"")

        top = sorted(n for n in order if n.count("/") == 1)
        if "Payload/" not in order and not any(n.startswith("Payload/") for n in files):
            write_dir("Payload/")
        for d in top:
            write_dir(d)
        # nested directories in depth order, interleaved before their files
        for n in sorted(order - set(top), key=lambda x: (x.count("/"), x)):
            write_dir(n)
        for n in files:
            zi, data = entries[n]
            mode = 0o100755 if (is_macho(data) or n.endswith(".dylib")) else 0o100644
            zi2 = zipfile.ZipInfo(n, date_time=(2026, 1, 1, 0, 0, 0))
            zi2.create_system = UNIX
            zi2.external_attr = mode << 16
            zi2.compress_type = zipfile.ZIP_DEFLATED
            zout.writestr(zi2, data)
    os.replace(tmp, dst)
    return files


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    src, dst = sys.argv[1], sys.argv[2]
    repack(src, dst)
    z = zipfile.ZipFile(dst)
    bad = [n for n in z.namelist() if z.getinfo(n).create_system != UNIX]
    print(f"wrote {dst} ({os.path.getsize(dst)} bytes, {len(z.namelist())} entries), non-unix entries: {len(bad)}")
    for n in z.namelist():
        zi = z.getinfo(n)
        mode = (zi.external_attr >> 16) & 0o7777
        if n.endswith("/") or mode & 0o111 or n.endswith((".plist", ".mobileprovision", "CodeResources")):
            print(f"  {mode:04o} {n}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
