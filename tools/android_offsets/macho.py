import struct


class MachO:
    def __init__(self, path):
        self.data = open(path, "rb").read()
        d = self.data
        magic = struct.unpack_from("<I", d, 0)[0]
        assert magic == 0xFEEDFACF, hex(magic)
        ncmds = struct.unpack_from("<I", d, 16)[0]
        off = 32
        self.segments = []
        for _ in range(ncmds):
            cmd, cmdsize = struct.unpack_from("<II", d, off)
            if cmd == 0x19:  # LC_SEGMENT_64
                segname = d[off + 8:off + 24].split(b"\0")[0].decode()
                vmaddr, vmsize, fileoff, filesize, maxprot, initprot, nsects, flags = struct.unpack_from("<QQQQIIII", d, off + 24)
                self.segments.append(dict(name=segname, vmaddr=vmaddr, vmsize=vmsize, fileoff=fileoff, filesize=filesize))
            off += cmdsize
        text = [s for s in self.segments if s["name"] == "__TEXT"][0]
        self.base = text["vmaddr"]

    def rva_to_off(self, rva):
        vaddr = self.base + rva
        for s in self.segments:
            if s["vmaddr"] <= vaddr < s["vmaddr"] + s["filesize"]:
                return s["fileoff"] + (vaddr - s["vmaddr"])
        return None

    def bytes_at_rva(self, rva, size):
        off = self.rva_to_off(rva)
        if off is None:
            return None
        return self.data[off:off + size]
