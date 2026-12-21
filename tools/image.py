#!/usr/bin/env python3

import os, struct, zlib
EFI_SECTORS, HFS_SECTORS, TOTAL_SECTORS = 409600, 6889312, 7561136
EFI_START = 40
HFS_START = EFI_START + EFI_SECTORS
FSTAB = b"/dev/disk0s1s1 / hfs rw 0 1\n/dev/disk0s1s2 /private/var hfs rw,nosuid,nodev 0 2\n"
GUID_EFI = "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"
GUID_HFS = "48465300-0000-11AA-AA11-00306543ECAC"

def guid_bytes(s):
    p = s.split("-")
    return struct.pack("<IHH", int(p[0], 16), int(p[1], 16), int(p[2], 16)) + bytes.fromhex(p[3] + p[4])

def write_gpt(f):
    def entry(typ, start, n, name):
        e = guid_bytes(typ) + os.urandom(16) + struct.pack("<QQQ", start, start + n - 1, 0)
        return e + name.encode("utf-16-le").ljust(72, b"\0")
    ents = entry(GUID_EFI, EFI_START, EFI_SECTORS, "EFI System Partition") + entry(GUID_HFS, HFS_START, HFS_SECTORS, "disk image")
    ents = ents.ljust(128 * 128, b"\0")
    ecrc = zlib.crc32(ents) & 0xFFFFFFFF
    disk = os.urandom(16)

    def hdr(cur, bak, first, last, tbl):
        h = bytearray(92)
        h[0:8] = b"EFI PART"
        struct.pack_into("<IIIIQQQQ", h, 8, 0x10000, 92, 0, 0, cur, bak, first, last)
        h[56:72] = disk
        struct.pack_into("<QIII", h, 72, tbl, 128, 128, ecrc)
        struct.pack_into("<I", h, 16, zlib.crc32(bytes(h)) & 0xFFFFFFFF)
        return bytes(h).ljust(512, b"\0")
    mbr = bytearray(512)
    mbr[446:462] = bytes([0, 0, 2, 0, 0xEE, 0xFF, 0xFF, 0xFF]) + struct.pack("<II", 1, min(TOTAL_SECTORS - 1, 0xFFFFFFFF))
    mbr[510:512] = b"\x55\xaa"
    f.seek(0); f.write(mbr)
    f.seek(512); f.write(hdr(1, TOTAL_SECTORS - 1, 34, TOTAL_SECTORS - 34, 2))
    f.seek(1024); f.write(ents)
    f.seek((TOTAL_SECTORS - 33) * 512); f.write(ents)
    f.seek((TOTAL_SECTORS - 1) * 512); f.write(hdr(TOTAL_SECTORS - 1, 1, 34, TOTAL_SECTORS - 34, TOTAL_SECTORS - 33))

PARTS = [("Protective Master Boot Record (MBR : 0)", 0, 1, "gpt"), ("GPT Header (Primary GPT Header : 1)", 1, 1, "gpt"),
         ("GPT Partition Data (Primary GPT Table : 2)", 2, 32, "gpt"), (" (Apple_Free : 3)", 34, 6, "free"),
         ("EFI System Partition (C12A7328-F81F-11D2-BA4B-00A0C93EC93B : 4)", EFI_START, EFI_SECTORS, "data"),
         ("disk image (Apple_HFSX : 5)", HFS_START, HFS_SECTORS, "hfs"),
         (" (Apple_Free : 6)", HFS_START + HFS_SECTORS, TOTAL_SECTORS - 33 - HFS_START - HFS_SECTORS, "free"),
         ("GPT Partition Data (Backup GPT Table : 7)", TOTAL_SECTORS - 33, 32, "gpt"), ("GPT Header (Backup GPT Header : 8)", TOTAL_SECTORS - 1, 1, "gpt")]

def build_os_dmg(workdir, out_dmg, flash):
    import dmgio, hfswriter, linux_image
    raw = os.path.join(workdir, "os.raw.dmg")
    try:
        with open(raw, "wb") as f:
            f.truncate(TOTAL_SECTORS * 512)
            write_gpt(f)
        with open(raw, "r+b") as f:
            w = hfswriter.HfsWriter(f, HFS_START * 512, HFS_SECTORS * 512, "SkeuSE_Root")
            held = linux_image.fill(w, [(f"{flash}/root.tar", ""), (f"{flash}/data.tar", "private/var")], overrides={"private/etc/fstab": FSTAB})
            try:
                print("volume:", w.finish())
            finally:
                for t in held:
                    t.close()
        dmgio.write_udzo(raw, out_dmg, PARTS)
    finally:
        if os.path.exists(raw):
            os.remove(raw)
