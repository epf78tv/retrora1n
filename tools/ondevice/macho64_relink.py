#!/usr/bin/env python3
import struct, sys
p = sys.argv[1]; dylib = sys.argv[2] if len(sys.argv) > 2 else None
b = bytearray(open(p, "rb").read())
assert struct.unpack_from("<I", b, 0)[0] == 0xfeedfacf, "not thin arm64"
ncmds, sizeofcmds = struct.unpack_from("<II", b, 16)
off, first_sect, have = 32, 1 << 30, False
for _ in range(ncmds):
    cmd, sz = struct.unpack_from("<II", b, off)
    no = struct.unpack_from("<I", b, off + 8)[0]
    if cmd == 0xe:
        b[off + no:off + sz] = b"/usr/lib/dyld64\0".ljust(sz - no, b"\0")
    elif cmd == 0xc and dylib and b[off + no:off + sz].split(b"\0")[0] == dylib.encode():
        have = True
    elif cmd == 0x19:
        for s in range(struct.unpack_from("<I", b, off + 64)[0]):
            so = struct.unpack_from("<I", b, off + 72 + s * 80 + 48)[0]
            if so: first_sect = min(first_sect, so)
    off += sz
if dylib and not have:
    name = dylib.encode() + b"\0"
    cs = (24 + len(name) + 7) & ~7
    end = 32 + sizeofcmds
    assert end + cs <= first_sect, f"no header room ({first_sect - end} < {cs})"
    b[end:end + cs] = (struct.pack("<6I", 0xc, cs, 24, 2, 0x10000, 0x10000) + name).ljust(cs, b"\0")
    struct.pack_into("<II", b, 16, ncmds + 1, sizeofcmds + cs)
open(p, "wb").write(b)
