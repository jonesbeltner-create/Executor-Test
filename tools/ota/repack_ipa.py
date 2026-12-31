#!/usr/bin/env python3
"""Repacks an IPA so every zip entry carries Unix attributes (create_system=3).

IPAs written on Windows (Python zipfile, zip crate, zsign, isidecli) store
create_system=0 (FAT), so iOS ignores the Unix mode bits in external_attr and
extracts the main executable and dylibs without the executable bit, which makes
the OTA install fail with "Unable to Install ... Please try again later".
This rewrites the archive with create_system=3 and explicit 0755/0644 modes.

Usage: python tools/ota/repack_ipa.py <in.ipa> <out.ipa>
"""
import os
import sys
import zipfile

UNIX = 3


def repack(src, dst):
    zin = zipfile.ZipFile(src)
    names = zin.namelist()
    entries = {}
    for n in names:
        zi = zin.getinfo(n)
        entries[n] = (zi, zin.read(n))
    order = []
    if "Payload/" not in entries:
        order.append("Payload/")
    for n in names:
        if n not in order:
            order.append(n)
    dirs = set()
    for n in order:
        parts = n.rstrip("/").split("/")
        for i in range(1, len(parts)):
            d = "/".join(parts[:i]) + "/"
            if d not in entries and d not in dirs:
                dirs.add(d)
                if d not in order:
                    order.append(d)
    order.sort(key=lambda x: (x != "Payload/", x))
    tmp = dst + ".tmp"
    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as zout:
        for n in order:
            if n.endswith("/"):
                if n in entries:
                    zi, data = entries[n]
                else:
                    data = b""
                zi2 = zipfile.ZipInfo(n, date_time=(2026, 1, 1, 0, 0, 0))
                zi2.create_system = UNIX
                zi2.external_attr = 0o040755 << 16
                zi2.compress_type = zipfile.ZIP_STORED
                zout.writestr(zi2, data)
            else:
                zi, data = entries[n]
                mode = 0o100755 if (n.endswith("/UnitedOneDeviceTest") or n.endswith(".dylib")) else 0o100644
                zi2 = zipfile.ZipInfo(n, date_time=(2026, 1, 1, 0, 0, 0))
                zi2.create_system = UNIX
                zi2.external_attr = mode << 16
                zi2.compress_type = zipfile.ZIP_DEFLATED
                zout.writestr(zi2, data)
    os.replace(tmp, dst)
    return order


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    src, dst = sys.argv[1], sys.argv[2]
    order = repack(src, dst)
    z = zipfile.ZipFile(dst)
    bad = [n for n in z.namelist() if z.getinfo(n).create_system != UNIX]
    print(f"wrote {dst} ({os.path.getsize(dst)} bytes, {len(order)} entries), non-unix entries: {len(bad)}")
    for n in z.namelist():
        zi = z.getinfo(n)
        mode = (zi.external_attr >> 16) & 0o7777
        print(f"  {mode:04o} unix={zi.create_system == UNIX} {n}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
