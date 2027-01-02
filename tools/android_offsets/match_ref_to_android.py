"""Binary-diff matcher: a reference build with symbols -> stripped libroblox.so.

The reference is the upstream Luau 0.751 VM compiled with the Android NDK clang
for the same ABI as the target (`libluau_ref_<abi>.so`). Its exported symbols
give the expected mnemonic sequence of each Luau function; the target
(libroblox.so, stripped) is scanned for the best matching sequence.

Usage:
  python3 tools/android_offsets/match_ref_to_android.py \
      --ref .scratch/luau_ref_out/libluau_ref_arm64.so \
      --target .scratch/android/verify/lib/arm64-v8a/libroblox.so \
      --arch arm64 --out .scratch/luau_arm64_matches.json
"""
import argparse
import json
import os
import struct
import sys
import time
from array import array

from capstone import Cs, CS_ARCH_ARM64, CS_ARCH_X86, CS_MODE_ARM, CS_MODE_64

WIN = 10
BASE = 1000003
MOD = (1 << 61) - 1
BAND = 16


def banded_lcs(a, b, band=BAND):
    n, m = len(a), len(b)
    if n == 0 or m == 0:
        return 0
    prev = {}
    for i in range(0, n + 1):
        cur = {}
        jlo = max(0, i - band)
        jhi = min(m, i + band)
        for j in range(jlo, jhi + 1):
            if i == 0 or j == 0:
                cur[j] = 0
            else:
                if a[i - 1] == b[j - 1]:
                    v = prev.get(j - 1, 0) + 1
                else:
                    v = max(prev.get(j, 0), cur.get(j - 1, 0))
                cur[j] = v
        prev = cur
    return prev.get(m, 0) if m in prev else max(prev.values()) if prev else 0


class ElfFile:
    def __init__(self, path):
        self.data = open(path, "rb").read()
        d = self.data
        assert d[:4] == b"\x7fELF" and d[4] == 2, "needs ELF64"
        e_shoff = struct.unpack_from("<Q", d, 0x28)[0]
        e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", d, 0x3A)
        self.sections = []
        for i in range(e_shnum):
            off = e_shoff + i * e_shentsize
            name, typ, flags, addr, offset, size, link, info, align, entsize = struct.unpack_from(
                "<IIQQQQIIQQ", d, off)
            self.sections.append(dict(name_off=name, type=typ, flags=flags, addr=addr, offset=offset,
                                      size=size, link=link, entsize=entsize))
        strtab = self.sections[e_shstrndx]
        for s in self.sections:
            end = d.index(b"\0", strtab["offset"] + s["name_off"])
            s["name"] = d[strtab["offset"] + s["name_off"]:end].decode("latin1")

    def section(self, name):
        for s in self.sections:
            if s["name"] == name:
                return s
        return None

    def exec_sections(self):
        return [s for s in self.sections if s["type"] == 1 and (s["flags"] & 4)]

    def bytes_at(self, vaddr, size):
        for s in self.sections:
            if s["type"] != 8 and s["addr"] <= vaddr < s["addr"] + s["size"]:
                off = s["offset"] + (vaddr - s["addr"])
                return self.data[off:off + size]
        return None

    def symbols(self):
        """Defined function symbols with size > 0 from .symtab."""
        symtab = None
        for s in self.sections:
            if s["type"] == 2:  # SHT_SYMTAB
                symtab = s
                break
        if not symtab:
            return []
        strtab = self.sections[symtab["link"]]
        out = []
        entsize = symtab["entsize"] or 24
        count = symtab["size"] // entsize
        for i in range(count):
            off = symtab["offset"] + i * entsize
            st_name, st_info, st_other, st_shndx, st_value, st_size = struct.unpack_from("<IBBHQQ", self.data, off)
            if (st_info & 0xF) != 2:  # STT_FUNC
                continue
            if st_shndx == 0 or st_value == 0 or st_size == 0:
                continue
            end = self.data.index(b"\0", strtab["offset"] + st_name)
            name = self.data[strtab["offset"] + st_name:end].decode("latin1")
            out.append((name, st_value, st_size))
        return out


def short_name(name):
    """Leading identifier of a mangled C++ symbol (_Z10lua_gettop... -> lua_gettop)."""
    if not name.startswith("_Z"):
        return name
    i = 2
    if i < len(name) and name[i] == "N":
        i += 1
        while i < len(name) and name[i] != "E":
            if name[i].isdigit():
                n = 0
                while i < len(name) and name[i].isdigit():
                    n = n * 10 + int(name[i])
                    i += 1
                return name[i:i + n]
            i += 1
        return name
    n = 0
    while i < len(name) and name[i].isdigit():
        n = n * 10 + int(name[i])
        i += 1
    return name[i:i + n] if n else name


def make_disassembler(arch):
    if arch == "arm64":
        md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    else:
        md = Cs(CS_ARCH_X86, CS_MODE_64)
    md.skipdata = True
    return md


def build_target_cache(target_path, arch, cache_ids, cache_map):
    addr_path = cache_ids + ".addr"
    if os.path.isfile(cache_ids) and os.path.isfile(cache_map) and os.path.isfile(addr_path):
        ids = array("H")
        ids.frombytes(open(cache_ids, "rb").read())
        addrs = array("Q")
        addrs.frombytes(open(addr_path, "rb").read())
        return ids, json.load(open(cache_map)), addrs
    elf = ElfFile(target_path)
    md = make_disassembler(arch)
    mnem_id = {}
    ids = array("H")
    addrs = array("Q")
    t0 = time.time()
    for sec in elf.exec_sections():
        region = elf.data[sec["offset"]:sec["offset"] + sec["size"]]
        for ins in md.disasm(region, sec["addr"]):
            m = ins.mnemonic
            i = mnem_id.get(m)
            if i is None:
                i = len(mnem_id) + 1
                mnem_id[m] = i
            ids.append(i)
            addrs.append(ins.address)
    print("target cache: %d instructions, %d mnemonics, %.1fs" % (len(ids), len(mnem_id), time.time() - t0),
          flush=True)
    open(cache_ids, "wb").write(ids.tobytes())
    open(addr_path, "wb").write(addrs.tobytes())
    json.dump(mnem_id, open(cache_map, "w"))
    return ids, mnem_id, addrs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ref", required=True)
    ap.add_argument("--target", required=True)
    ap.add_argument("--arch", choices=["arm64", "x86_64"], required=True)
    ap.add_argument("--out", default="matches.json")
    ap.add_argument("--max-insns", type=int, default=400)
    ap.add_argument("--min-size", type=int, default=24)
    ap.add_argument("--only", default="", help="comma separated substrings to restrict reference symbols")
    args = ap.parse_args()

    cache_dir = "/tmp"
    tag = os.path.basename(args.target) + "_" + args.arch
    cache_ids = os.path.join(cache_dir, "u1_target_ids_" + tag + ".bin")
    cache_map = os.path.join(cache_dir, "u1_target_mnem_" + tag + ".json")
    ids, mnem_id, addrs = build_target_cache(args.target, args.arch, cache_ids, cache_map)
    n = len(ids)

    ref = ElfFile(args.ref)
    md = make_disassembler(args.arch)
    only = [x for x in args.only.split(",") if x]
    funcs = []
    for mangled, rva, size in ref.symbols():
        name = short_name(mangled)
        if size < args.min_size:
            continue
        if only and not any(o in name for o in only):
            continue
        if name.startswith("_") or name in ("_init", "_fini"):
            continue
        code = ref.bytes_at(rva, size)
        if not code:
            continue
        seq = []
        for ins in md.disasm(code, rva):
            if ins.mnemonic == ".byte":
                continue
            seq.append(mnem_id.get(ins.mnemonic, -1))
            if len(seq) >= args.max_insns:
                break
        if len(seq) < WIN:
            continue
        funcs.append({"name": name, "rva": rva, "size": size, "ids": seq})
    print("reference funcs", len(funcs), flush=True)

    pow_base = pow(BASE, WIN - 1, MOD)
    table = {}
    for idx, f in enumerate(funcs):
        seq = f["ids"]
        L = len(seq)
        offs = list(range(0, min(L - WIN + 1, 40))) + [L - WIN]
        for o in sorted(set(o for o in offs if 0 <= o <= L - WIN)):
            w = seq[o:o + WIN]
            h = 0
            for x in w:
                h = (h * BASE + (x + 2)) % MOD
            table.setdefault(h, []).append((idx, o, tuple(w)))

    cands = {}
    h = 0
    for k in range(WIN):
        h = (h * BASE + (ids[k] + 2)) % MOD
    t2 = time.time()
    for i in range(0, n - WIN + 1):
        if i > 0:
            h = ((h - (ids[i - 1] + 2) * pow_base) * BASE + (ids[i + WIN - 1] + 2)) % MOD
        lst = table.get(h)
        if not lst:
            continue
        for idx, o, w in lst:
            ok = True
            for k in range(WIN):
                if ids[i + k] != w[k]:
                    ok = False
                    break
            if not ok:
                continue
            d = i - o
            if 0 <= d < n:
                cands.setdefault(idx, set()).add(d)
    print("scan %.1fs; candidates: %d funcs" % (time.time() - t2, len(cands)), flush=True)

    out = {}
    for idx, ds in cands.items():
        f = funcs[idx]
        seq = f["ids"]
        ds = sorted(ds)
        reps = []
        for d in ds:
            if reps and d - reps[-1] <= BAND:
                continue
            reps.append(d)
        best = None
        for d in reps:
            b = list(ids[d:d + len(seq) + 40])
            if len(b) < 4:
                continue
            score = banded_lcs(seq, b)
            if best is None or score > best[0]:
                best = (score, d, len(b))
        if not best:
            continue
        score, d, blen = best
        out[f["name"]] = {
            "ref_rva": f["rva"], "ref_size": f["size"],
            "target_index": d,
            "target_rva": addrs[d] if d < len(addrs) else 0,
            "lcs": score, "ratio": round(score / len(seq), 3), "len": len(seq),
        }
    json.dump(out, open(args.out, "w"), indent=1)
    rows = sorted(out.items(), key=lambda kv: -kv[1]["ratio"])
    for name, c in rows[:80]:
        print("%-32s %.2f lcs=%3d len=%3d rva=0x%x" % (name, c["ratio"], c["lcs"], c["len"], c["target_rva"]))
    print("total", len(out))


if __name__ == "__main__":
    main()
