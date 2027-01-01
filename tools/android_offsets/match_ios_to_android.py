"""iOS->Android matcher v3: window-hash candidate discovery + banded LCS scoring."""
import json
import sys
import time
from array import array

sys.path.insert(0, ".")
from macho import MachO
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM

import os

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
IOS_LIB = os.environ.get(
    "U1_IOS_ROBLOXLIB",
    os.path.join(ROOT, ".scratch/roblox_work/Payload/Roblox.app/Frameworks/RobloxLib.framework/RobloxLib"),
)
IOS_OFFSETS = os.environ.get("U1_IOS_OFFSETS", os.path.join(ROOT, "data/offsets_ios_2_751_1608.json"))
ANDROID_LIB = os.environ.get(
    "U1_ANDROID_LIB",
    os.path.join(ROOT, ".scratch/android/verify/lib/arm64-v8a/libroblox.so"),
)
CACHE_IDS = os.environ.get("U1_ANDROID_IDS", "/tmp/u1_android_ids.bin")
CACHE_MAP = os.environ.get("U1_ANDROID_MNEM", "/tmp/u1_android_mnem.json")
WIN = 10
BASE = 1000003
MOD = (1 << 61) - 1
START = 0x1c3eb80
BAND = 16


def banded_lcs(a, b, band=BAND):
    """LCS length between sequences a and b, allowing |i-j| <= band."""
    n, m = len(a), len(b)
    if n == 0 or m == 0:
        return 0
    # dp over diagonals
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


def build_cache():
    """Disassemble the whole Android .text once and cache mnemonic ids."""
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    md.skipdata = True
    data = open(ANDROID_LIB, "rb").read()
    start, stop = 0x1c3eb80, 0x6582568
    region = data[start:stop]
    mnem_id = {}
    ids = array("H")
    for ins in md.disasm(region, start):
        m = ins.mnemonic
        i = mnem_id.get(m)
        if i is None:
            i = len(mnem_id) + 1
            mnem_id[m] = i
        ids.append(i)
    open(CACHE_IDS, "wb").write(ids.tobytes())
    json.dump(mnem_id, open(CACHE_MAP, "w"))


def main():
    out_path = sys.argv[1] if len(sys.argv) > 1 else "android_matches.json"
    if not os.path.isfile(CACHE_IDS) or not os.path.isfile(CACHE_MAP):
        build_cache()
    ids = array("H")
    ids.frombytes(open(CACHE_IDS, "rb").read())
    mnem_id = json.load(open(CACHE_MAP))
    n = len(ids)
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    md.skipdata = True
    macho = MachO(IOS_LIB)
    doc = json.load(open(IOS_OFFSETS))
    rvas = {}
    for k, v in doc["entries"].items():
        if isinstance(v, dict) and v.get("kind") == "rva":
            rvas[k] = v["value"]
    sorted_rvas = sorted(set(rvas.values()))

    funcs = []
    for name, rva in sorted(rvas.items(), key=lambda kv: kv[1]):
        nxt = None
        for r in sorted_rvas:
            if r > rva:
                nxt = r
                break
        max_len = min((nxt - rva) if nxt else 4000, 4000)
        code = macho.bytes_at_rva(rva, max_len)
        if not code:
            continue
        seq = []
        for ins in md.disasm(code, rva):
            if ins.mnemonic == ".byte":
                continue
            seq.append(mnem_id.get(ins.mnemonic, -1))
            if len(seq) >= 400:
                break
        if len(seq) < WIN:
            continue
        funcs.append({"name": name, "rva": rva, "ids": seq})
    print("ios funcs", len(funcs), flush=True)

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
                s = cands.setdefault(idx, set())
                s.add(d)
    print("scan %.1fs; candidates: %d funcs" % (time.time() - t2, len(cands)), flush=True)

    out = {}
    for idx, ds in cands.items():
        f = funcs[idx]
        seq = f["ids"]
        # cluster nearby d values to reduce LCS calls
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
            "ios_rva": f["rva"], "android_rva": START + d * 4, "addr": hex(START + d * 4),
            "lcs": score, "ratio": round(score / len(seq), 3), "len": len(seq),
        }
    json.dump(out, open(out_path, "w"), indent=1)
    rows = sorted(out.items(), key=lambda kv: -kv[1]["ratio"])
    for name, c in rows:
        print("%-28s %.2f lcs=%3d len=%3d %s" % (name, c["ratio"], c["lcs"], c["len"], c["addr"]))
    print("total", len(out))


if __name__ == "__main__":
    main()
