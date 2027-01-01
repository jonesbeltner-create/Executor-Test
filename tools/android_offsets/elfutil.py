import struct

class Elf:
    def __init__(self, path):
        self.data = open(path, 'rb').read()
        d = self.data
        assert d[:4] == b'\x7fELF' and d[4] == 2
        e_shoff = struct.unpack_from('<Q', d, 0x28)[0]
        e_shentsize, e_shnum, e_shstrndx = struct.unpack_from('<HHH', d, 0x3A)
        shs = []
        for i in range(e_shnum):
            off = e_shoff + i * e_shentsize
            name, typ, flags, addr, offset, size, link, info, align, entsize = struct.unpack_from('<IIQQQQIIQQ', d, off)
            shs.append(dict(name=name, type=typ, flags=flags, addr=addr, offset=offset, size=size))
        strtab = shs[e_shstrndx]
        for s in shs:
            end = d.index(b'\0', strtab['offset'] + s['name'])
            s['name'] = d[strtab['offset'] + s['name']:end].decode('latin1')
        self.sections = {s['name']: s for s in shs}
        self.slist = shs

    def section(self, name):
        return self.sections[name]

    def bytes_at_vaddr(self, vaddr, size):
        for s in self.slist:
            if s['addr'] <= vaddr < s['addr'] + s['size'] and s['type'] != 8:
                off = s['offset'] + (vaddr - s['addr'])
                return self.data[off:off + size]
        return None

    def vaddr_to_off(self, vaddr):
        for s in self.slist:
            if s['addr'] <= vaddr < s['addr'] + s['size'] and s['type'] != 8:
                return s['offset'] + (vaddr - s['addr'])
        return None

    def find_string(self, needle: bytes):
        """Find exact needle in any non-exec section; return list of vaddrs."""
        out = []
        for s in self.slist:
            if s['type'] == 8 or s['flags'] & 4:  # NOBITS or EXECINSTR
                continue
            blob = self.data[s['offset']:s['offset'] + s['size']]
            start = 0
            while True:
                i = blob.find(needle, start)
                if i < 0:
                    break
                out.append(s['addr'] + i)
                start = i + 1
        return out

def sign_extend(value, bits):
    if value & (1 << (bits - 1)):
        return value - (1 << bits)
    return value

def decode_adrp(insn, pc):
    if (insn & 0x9F000000) != 0x90000000:
        return None
    rd = insn & 0x1F
    imm = ((insn >> 5) & 0x7FFFF) << 2 | ((insn >> 29) & 0x3)
    imm = sign_extend(imm, 21)
    return rd, ((pc & ~0xFFF) + (imm << 12)) & 0xFFFFFFFFFFFFFFFF

def decode_add_imm(insn):
    # ADD (immediate), 64-bit, no flags
    if (insn & 0xFF800000) != 0x91000000:
        return None
    rd = insn & 0x1F
    rn = (insn >> 5) & 0x1F
    imm12 = (insn >> 10) & 0xFFF
    shift = (insn >> 22) & 0x3
    return rd, rn, imm12 << (12 if shift else 0)

def scan_adrp_add(text_bytes, text_vaddr, targets, window=4):
    """Find ADRP+ADD pairs resolving to one of targets (dict vaddr -> label).
    Returns dict label -> list of (insn_index, code_vaddr)."""
    hits = {}
    n = len(text_bytes) // 4
    insns = struct.unpack_from('<%dI' % n, text_bytes, 0)
    for i in range(n):
        a = decode_adrp(insns[i], text_vaddr + i * 4)
        if a is None:
            continue
        rd, page = a
        for j in range(i + 1, min(i + 1 + window, n)):
            add = decode_add_imm(insns[j])
            if add is None:
                continue
            ard, arn, imm = add
            if arn == rd:
                target = (page + imm) & 0xFFFFFFFFFFFFFFFF
                label = targets.get(target)
                if label is not None:
                    hits.setdefault(label, []).append((i, text_vaddr + i * 4, target))
    return hits
