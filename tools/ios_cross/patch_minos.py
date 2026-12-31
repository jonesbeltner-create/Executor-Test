#!/usr/bin/env python3
"""Bumps LC_VERSION_MIN_IPHONEOS / LC_BUILD_VERSION minos below 13.0 to 13.0.

rcodesign refuses (or picks the wrong digest) for binaries built for iOS < 13,
so every Mach-O slice under the given directory is rewritten in place.
"""
import os
import struct
import sys

FAT_MAGIC = 0xCAFEBABE
MH_MAGIC_64 = 0xFEEDFACF
MH_MAGIC = 0xFEEDFACE
LC_VERSION_MIN_IPHONEOS = 0x25  # 0x24 is LC_VERSION_MIN_MACOSX
LC_BUILD_VERSION = 0x32
PLATFORM_IOS = 2
TARGET = 0x000D0000  # 13.0


def fmt(v):
    return f"{v >> 16}.{(v >> 8) & 0xFF}.{v & 0xFF}"


def patch_slice(data, base, label, changes):
    magic = struct.unpack_from("<I", data, base)[0]
    if magic not in (MH_MAGIC_64, MH_MAGIC):
        return
    ncmds = struct.unpack_from("<I", data, base + 16)[0]
    off = base + (32 if magic == MH_MAGIC_64 else 28)
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", data, off)
        if cmd == LC_VERSION_MIN_IPHONEOS:
            version, sdk = struct.unpack_from("<II", data, off + 8)
            if version < TARGET:
                changes.append(f"{label}: LC_VERSION_MIN_IPHONEOS {fmt(version)} -> 13.0")
                struct.pack_into("<I", data, off + 8, TARGET)
                if sdk < TARGET:
                    struct.pack_into("<I", data, off + 12, TARGET)
        elif cmd == LC_BUILD_VERSION:
            platform, minos, sdk = struct.unpack_from("<III", data, off + 8)
            if platform == PLATFORM_IOS and minos < TARGET:
                changes.append(f"{label}: LC_BUILD_VERSION minos {fmt(minos)} -> 13.0")
                struct.pack_into("<I", data, off + 12, TARGET)
                if sdk < TARGET:
                    struct.pack_into("<I", data, off + 16, TARGET)
        off += cmdsize


def patch_file(path, changes):
    with open(path, "rb") as f:
        data = bytearray(f.read())
    if len(data) < 8:
        return
    magic_be = struct.unpack_from(">I", data, 0)[0]
    local = []
    if magic_be == FAT_MAGIC:
        nfat = struct.unpack_from(">I", data, 4)[0]
        for i in range(nfat):
            cputype, cpusubtype, offset, size, align = struct.unpack_from(">IIIII", data, 8 + i * 20)
            patch_slice(data, offset, f"{path}[{i}]", local)
    else:
        patch_slice(data, 0, path, local)
    if local:
        with open(path, "wb") as f:
            f.write(data)
        changes.extend(local)


def main():
    if len(sys.argv) < 2:
        print("usage: patch_minos.py <extracted Payload dir>", file=sys.stderr)
        return 2
    root = sys.argv[1]
    changes = []
    for dirpath, _dirnames, filenames in os.walk(root):
        for name in filenames:
            path = os.path.join(dirpath, name)
            try:
                patch_file(path, changes)
            except (OSError, struct.error):
                pass
    for line in changes:
        print("patched", line)
    print(f"{len(changes)} version-min patches applied")
    return 0


if __name__ == "__main__":
    sys.exit(main())
