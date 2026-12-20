#!/usr/bin/env python3
"""
Skeuse A10 (T8010 / iPhone 7 d10 / d101) iOS 10.2.1 (14D27) Kernelcache Patcher.
Ports the complete verified Skeuse v1.2.0 + p30 iOS 6.1.4 compatibility patch set
from A9 (S8003 n69) to A10 (T8010 d10/d101), preserving the 28-byte FAT Mach-O header.

Every stock word and every code cave is verified before patching so any mismatch
fails loudly rather than silently corrupting the kernelcache.

Usage:
  python3 tools/kernel_patch.py <d10_stock.raw> <d10_skeuse.raw>

Uses the Xcode command-line assembler (xcrun clang) and reads the __text
section from the resulting Mach-O object directly; no Homebrew or MacPorts
LLVM installation is required.
"""
import argparse
import os
import re
import struct
import subprocess
import tempfile

def _macho_text(data):
    if len(data) < 32:
        raise ValueError("Assembler produced a truncated Mach-O object")
    magic, _, _, _, ncmds, _, _, _ = struct.unpack_from("<IiiIIIII", data, 0)
    if magic != 0xFEEDFACF:
        raise ValueError("Assembler did not produce a 64-bit Mach-O object")
    offset = 32
    for _ in range(ncmds):
        if offset + 8 > len(data):
            raise ValueError("Truncated Mach-O load command")
        command, size = struct.unpack_from("<II", data, offset)
        if size < 8 or offset + size > len(data):
            raise ValueError("Malformed Mach-O load command")
        if command == 0x19:
            if size < 72:
                raise ValueError("Malformed Mach-O segment command")
            nsects = struct.unpack_from("<I", data, offset + 64)[0]
            if 72 + nsects * 80 > size:
                raise ValueError("Malformed Mach-O section table")
            section = offset + 72
            for _ in range(nsects):
                sectname = data[section:section + 16].split(b"\0", 1)[0]
                addr, length, fileoff = struct.unpack_from("<QQI", data, section + 32)
                if sectname == b"__text":
                    if length % 4 or fileoff + length > len(data):
                        raise ValueError("Malformed Mach-O __text section")
                    return data[fileoff:fileoff + length]
                section += 80
        offset += size
    raise ValueError("Assembler output has no __text section")

def _assemble(source):
    with tempfile.TemporaryDirectory(prefix="d10-kernel-asm-") as folder:
        source_path = os.path.join(folder, "patch.s")
        object_path = os.path.join(folder, "patch.o")
        with open(source_path, "w") as handle:
            handle.write(source)
        result = subprocess.run(
            ["xcrun", "clang", "-target", "arm64-apple-macos",
             "-Wno-unused-command-line-argument", "-c", source_path, "-o", object_path],
            capture_output=True, text=True,
        )
        if result.returncode != 0:
            detail = (result.stderr or result.stdout).strip()
            raise ValueError(f"Kernel assembler failed: {detail}")
        with open(object_path, "rb") as handle:
            return _macho_text(handle.read())

def parse_segs(buf):
    ncmds = struct.unpack_from("<I", buf, 16)[0]
    off, out = 32, []
    for _ in range(ncmds):
        cmd, sz = struct.unpack_from("<II", buf, off)
        if cmd == 0x19:
            name = buf[off + 8:off + 24].rstrip(b"\0").decode()
            vm, vs, fo, fs = struct.unpack_from("<QQQQ", buf, off + 24)
            out.append((name, vm, vs, fo, fs))
        off += sz
    return out

class K:
    def __init__(self, raw: bytes):
        self.fat_prefix = b""
        if raw[:4] == b"\xca\xfe\xba\xbe":
            _, _, fat_off, fat_sz, _ = struct.unpack_from(">IIIII", raw, 8)
            self.fat_prefix = raw[:fat_off]
            self.b = bytearray(raw[fat_off:fat_off + fat_sz])
            self.fat_suffix = raw[fat_off + fat_sz:]
        else:
            self.b = bytearray(raw)
            self.fat_suffix = b""
        assert struct.unpack_from("<I", self.b, 0)[0] == 0xfeedfacf, "Not a 64-bit Mach-O kernelcache"
        self.segs = parse_segs(self.b)
        self.patch_count = 0
        self.cave_bytes = 0

    def full_bytes(self) -> bytes:
        return self.fat_prefix + bytes(self.b) + self.fat_suffix

    def fo(self, va: int) -> int:
        for name, vm, vs, fo, fs in self.segs:
            if name != "__TEXT" and vm <= va < vm + vs:
                return fo + (va - vm)
        for name, vm, vs, fo, fs in self.segs:
            if vm <= va < vm + vs:
                return fo + (va - vm)
        raise ValueError(f"VA {va:#x} not mapped")

    def u32(self, va: int) -> int:
        return struct.unpack_from("<I", self.b, self.fo(va))[0]

    def u64(self, va: int) -> int:
        return struct.unpack_from("<Q", self.b, self.fo(va))[0]

    def patch(self, va: int, old: int, new: int, label: str):
        cur = self.u32(va)
        if cur == new:
            return
        if cur != old:
            raise RuntimeError(f"[{label}] @ {va:#x}: expected {old:#010x}, found {cur:#010x}")
        struct.pack_into("<I", self.b, self.fo(va), new)
        self.patch_count += 1

    def patch64(self, va: int, old: int, new: int, label: str):
        cur = self.u64(va)
        if cur == new:
            return
        if cur != old:
            raise RuntimeError(f"[{label}] @ {va:#x}: expected {old:#018x}, found {cur:#018x}")
        struct.pack_into("<Q", self.b, self.fo(va), new)
        self.patch_count += 1

    def cave(self, va: int, words, label: str):
        o = self.fo(va)
        want = b"".join(struct.pack("<I", w) for w in words)
        cur = bytes(self.b[o:o + len(want)])
        if cur == want:
            return
        if any(cur):
            raise RuntimeError(f"[{label}] cave @ {va:#x} ({len(want)}B) not empty!")
        self.b[o:o + len(want)] = want
        self.cave_bytes += len(want)

def b(src: int, dst: int) -> int:
    d = (dst - src) >> 2
    assert -(1 << 25) <= d < (1 << 25), f"b out of range: {src:#x} -> {dst:#x}"
    return 0x14000000 | (d & 0x3ffffff)

def bl(src: int, dst: int) -> int:
    return 0x94000000 | (b(src, dst) & 0x3ffffff)

def adrp_add(pc: int, reg: int, target: int):
    page = (target & ~0xfff) - (pc & ~0xfff)
    imm = page >> 12
    assert -(1 << 20) <= imm < (1 << 20)
    adrp = 0x90000000 | ((imm & 3) << 29) | (((imm >> 2) & 0x7ffff) << 5) | reg
    add = 0x91000000 | ((target & 0xfff) << 10) | (reg << 5) | reg
    return [adrp, add]

def asm(base: int, src: str, ext=None):
    ext = ext or {}
    lines, fix = [], {}
    src = re.sub(r"(?m)^(\s*\d+:)[ \t]+", r"\1\n", src)
    for line in src.strip().splitlines():
        s = line.split("//")[0].strip()
        if not s:
            continue
        if s.startswith(".inst ") and s.split()[1] in ext:
            n_insns = len([l for l in lines if not l.endswith(":") and not l.startswith(".") or l.startswith(".inst ")])
            fix[n_insns] = ext[s.split()[1]]
            lines.append(".inst 0xd503201f")
        else:
            lines.append(s)
    raw = _assemble(".text\n" + "\n".join(lines) + "\n")
    words = list(struct.unpack(f"<{len(raw)//4}I", raw))
    expected = len([l for l in lines if not l.endswith(":") and not l.startswith(".") or l.startswith(".inst ")])
    if len(words) < expected:
        raise ValueError(f"Kernel assembler emitted {len(words)} words for {expected} instructions")
    for i, fn in fix.items():
        if i >= expected:
            raise ValueError("Kernel assembler misordered a .inst placeholder")
        words[i] = fn(base + 4 * i)
    return words

class CaveAlloc:
    def __init__(self, k: K, start: int, end: int, name: str):
        self.k, self.cur, self.end, self.name = k, start, end, name

    def put_words(self, words, label: str) -> int:
        va = (self.cur + 15) & ~15
        if va + 4 * len(words) > self.end:
            raise RuntimeError(f"Cave {self.name} overflowed at {label}")
        self.k.cave(va, words, label)
        self.cur = va + 4 * len(words)
        return va

    def put_asm(self, src: str, ext=None, label: str = "cave") -> int:
        va = (self.cur + 15) & ~15
        words = asm(va, src, ext)
        return self.put_words(words, label)

def apply_d10(k: K):

    tx_cave = CaveAlloc(k, 0xfffffff00753f100, 0xfffffff007540000, "__TEXT_EXEC")
    px_cave = CaveAlloc(k, 0xfffffff006e28800, 0xfffffff006e2c000, "__PLK_TEXT_EXEC")

    k.patch(0xfffffff00711053c, 0x1297ffe1, 0x129fffe1, "commpage_map1")
    k.patch(0xfffffff007110550, 0x1297ffe1, 0x129fffe1, "commpage_map2")
    c_cp = tx_cave.put_asm("""
        add x8, x8, x9
        add x8, x8, #0x1000
        .inst BACK
    """, {"BACK": lambda pc: b(pc, 0xfffffff007110568)}, "commpage_cave")
    k.patch(0xfffffff007110564, 0x8b090108, b(0xfffffff007110564, c_cp), "commpage_hook")

    c_cp64_base = (tx_cave.cur + 15) & ~15
    cp64_words = [
        0xf9456689,
        0xd140052a,
        0xd280800b,
        0xf840852c,
        0xf800854c,
        0xf100216b,
        0x54ffffa1,
        0xd110014a,
        0x3902415f,
        0x3903215f,
    ]
    cp64_words += adrp_add(c_cp64_base + 4 * len(cp64_words), 0, 0xfffffff0070211b1)
    cp64_words.append(b(c_cp64_base + 4 * len(cp64_words), 0xfffffff007110898))
    c_cp64 = tx_cave.put_words(cp64_words, "arm64ul_commpage_mirror")
    assert c_cp64 == c_cp64_base
    k.patch(0xfffffff007110894, 0x308848e0, b(0xfffffff007110894, c_cp64), "arm64ul_commpage_hook")

    k.patch(0xfffffff007454f18, 0x54000140, 0x1400000a, "arm64ul_sr_any_vol")
    k.patch(0xfffffff007454f90, 0x34000228, 0x14000011, "sr_uid")
    k.patch(0xfffffff007455040, 0xd2800014, 0x14000030, "sr_cs")

    k.patch(0xfffffff0073cbc78, 0x52a3401b, 0x52a6001b, "sr_base")
    k.patch(0xfffffff0073cbc7c, 0x52a4c01a, 0x52a2001a, "sr_size")

    k.patch(0xfffffff0071609f0, 0x37480108, 0xd503201f, "cs_kill_sig")
    k.patch(0xfffffff007160a9c, 0x340007b6, 0x1400003d, "cs_kill_allow")

    c_mp = tx_cave.put_asm("""
        ldr  x21, [x1, #0x8]
        ldr  w9, [x1, #0x10]
        tst  w9, #0x6
        b.ne 1f
        orr  x10, x19, x21
        tst  x10, #0x3fff
        b.eq 1f
        mov  w0, #0
        .inst EPI
    1:
        cbz  x8, 2f
        .inst EINVAL
    2:
        .inst NORM
    """, {
        "EPI":    lambda pc: b(pc, 0xfffffff0073da278),
        "EINVAL": lambda pc: b(pc, 0xfffffff0073da1ec),
        "NORM":   lambda pc: b(pc, 0xfffffff0073da1f8),
    }, "mprotect_cave")
    k.patch(0xfffffff0073da1e8, 0xb4000068, b(0xfffffff0073da1e8, c_mp), "mprotect_hook")

    k.patch(0xfffffff0073cebc4, 0x321c07e2, 0x321d07e2, "ps_adp_sz")
    k.patch(0xfffffff0073cec04, 0xf900a7e8, 0xf900a7ff, "ps_zero_mac_sz")
    k.patch(0xfffffff0073cec0c, 0xf900abe8, 0xf900abff, "ps_zero_mac")
    k.patch(0xfffffff0073cec14, 0xf900afe8, 0xf900afff, "ps_zero_coal_sz")
    k.patch(0xfffffff0073cec1c, 0xf900b3e8, 0xf900b3ff, "ps_zero_coal")
    k.patch(0xfffffff0073cec24, 0xf900b7e8, 0xf900b7ff, "ps_zero_pers_sz")
    k.patch(0xfffffff0073cec2c, 0xf900bbe8, 0xf900bbff, "ps_zero_pers")
    k.patch(0xfffffff0073cec48, 0x321b07e2, 0x52800782, "ps_attr_sz")
    k.patch(0xfffffff0073cecd4, 0x91018260, 0x9100f260, "ps_bzero_off")
    k.patch(0xfffffff0073cecd8, 0x321b03e1, 0x52800881, "ps_bzero_sz")

    c_ustk = tx_cave.put_asm("""
        ldr x22, [sp, #0xf0]
        and x22, x22, #~0x3fff
        str x22, [sp, #0xf0]
        .inst BACK
    """, {"BACK": lambda pc: b(pc, 0xfffffff0073ccf54)}, "ustk_cave")
    k.patch(0xfffffff0073ccf50, 0xf9407bf6, b(0xfffffff0073ccf50, c_ustk), "ustk_hook")

    k.patch(0xfffffff007440314, 0x34000108, 0x14000008, "load_machfile_resid")
    k.patch(0xfffffff007440a38, 0x340000a0, 0xd503201f, "hdr_cs_valid_nop")
    k.patch(0xfffffff007440a40, 0x37000068, 0xd503201f, "hdr_cs_tainted_nop")
    k.patch(0xfffffff007441474, 0x540007e1, 0x14000040, "arm64ul_any_dylinker")

    k.patch(0xfffffff0073cdee8, 0xb9409102, 0x52800182, "exec_fat_affinity_arm32")
    k.patch(0xfffffff0073cdeec, 0x32081fe3, 0x52800003, "exec_fat_req_mask_0")

    k.patch(0xfffffff0071a3d9c, 0xa9be4ff4, b(0xfffffff0071a3d9c, 0xfffffff0071aabdc), "mig2811_route")
    k.patch(0xfffffff00750b168, 0x320003e8, 0x1400000a, "mig2878_xml")

    k.patch(0xfffffff0073ded7c, 0x35003876, 0xd503201f, "csops_mac_bypass")
    k.patch(0xfffffff0073df110, 0x34000848, 0xd503201f, "csops_csvalid_bypass")

    ep_off = k.b.find(b"executable_path=\x00")
    assert ep_off > 0, "executable_path= not found"
    k.b[ep_off] = 0
    k.patch_count += 1

    k.patch(0xfffffff00720353c, 0x3941c508, 0xaa1f03e8, "rootfs_rw_remount")

    VM_MAP_ENTER = 0xfffffff007171e34
    VM_MAP_REMOVE = 0xfffffff00716c25c
    c_mmap_a = tx_cave.put_asm("""
        str x28, [sp, #160]
        ldr x8, [x23, #8]
        str x8, [sp, #144]
        .inst BACK
    """, {"BACK": lambda pc: b(pc, 0xfffffff0073d96b8)}, "mmap_len_cave")
    k.patch(0xfffffff0073d96b4, 0xf90053fc, b(0xfffffff0073d96b4, c_mmap_a), "mmap_len_hook")

    c_mmap_phase = tx_cave.put_asm("""
        and  x11, x10, x28
        cbz  x11, 1f
        tbnz w25, #12, 2f
        tst  x28, #0xfff
        b.ne 2f
    1:
        .inst OK
    2:
        .inst FAIL
    """, {
        "OK":   lambda pc: b(pc, 0xfffffff0073d9790),
        "FAIL": lambda pc: b(pc, 0xfffffff0073d9788),
    }, "mmap_phase_cave")
    k.patch(0xfffffff0073d9780, 0x8a1c014b, b(0xfffffff0073d9780, c_mmap_phase), "mmap_phase_check")
    k.patch(0xfffffff0073d9a84, 0x8a1c016c, 0x9274cf8c, "mmap_fixed_addr_4k")

    c_mmap_b = tx_cave.put_asm("""
        tbz  w3, #14, orig_tail
        ldr  x9, [sp, #128]
        ldr  x10, [sp, #144]
        add  x10, x10, #0xfff
        and  x10, x10, #0xfffffffffffff000
        cbz  x10, orig_tail
        add  x11, x9, x10
        orr  x12, x9, x11
        ldr  x13, [x1]
        orr  x12, x12, x13
        tst  x12, #0x3fff
        b.eq orig_tail
        tst  x9, #0xfff
        b.ne orig_tail
        sub  sp, sp, #0xc0
        stp  x19, x20, [sp, #0x80]
        stp  x21, x22, [sp, #0x90]
        stp  x23, x24, [sp, #0xa0]
        stp  x29, x30, [sp, #0xb0]
        add  x29, sp, #0xb0
        stp  x0, x1, [sp, #0x10]
        stp  x2, x3, [sp, #0x20]
        stp  x4, x5, [sp, #0x30]
        stp  x6, x7, [sp, #0x40]
        ldr  x12, [x1]
        str  x12, [sp, #0x60]
        add  x19, x12, x9
        add  x20, x19, x10
        stp  x19, x20, [sp, #0x50]
        add  x13, x5, x9
        str  x13, [sp, #0x68]
        mov  x23, #0x3fff
        tst  x19, #0x3fff
        b.eq middle
        add  x21, x19, x23
        and  x21, x21, #0xffffffffffffc000
        cmp  x21, x20
        csel x21, x21, x20, ls
        mov  x0, x19
        sub  x1, x21, x19
        ldr  x2, [sp, #0x68]
        bl   fk
        cbnz w0, done
    middle:
        ldp  x19, x20, [sp, #0x50]
        add  x21, x19, x23
        and  x21, x21, #0xffffffffffffc000
        and  x22, x20, #0xffffffffffffc000
        cmp  x22, x21
        b.ls tail
        ldr  x13, [sp, #0x68]
        sub  x13, x19, x13
        tst  x13, #0x3fff
        b.ne mid_fourk_loop
        str  x21, [sp, #0x70]
        ldr  w12, [sp, #0xc0]
        ldr  w13, [sp, #0xc4]
        stp  w12, w13, [sp]
        ldr  x0, [sp, #0x10]
        add  x1, sp, #0x70
        sub  x2, x22, x21
        ldr  x3, [sp, #0x28]
        ldr  x4, [sp, #0x30]
        ldr  x5, [sp, #0x68]
        add  x5, x5, x21
        sub  x5, x5, x19
        ldp  x6, x7, [sp, #0x40]
        .inst CALL_ENTER1
        cbnz w0, done
        b    tail
    mid_fourk_loop:
        mov  x0, x21
        mov  x1, #0x4000
        ldr  x2, [sp, #0x68]
        add  x2, x2, x21
        sub  x2, x2, x19
        bl   fk
        cbnz w0, done
        add  x21, x21, #4, lsl #12
        cmp  x21, x22
        b.lo mid_fourk_loop
    tail:
        ldp  x19, x20, [sp, #0x50]
        tst  x20, #0x3fff
        b.eq ok
        and  x22, x20, #0xffffffffffffc000
        add  x21, x19, x23
        and  x21, x21, #0xffffffffffffc000
        cmp  x22, x21
        b.lo ok
        mov  x0, x22
        sub  x1, x20, x22
        ldr  x2, [sp, #0x68]
        add  x2, x2, x22
        sub  x2, x2, x19
        bl   fk
        cbnz w0, done
    ok:
        mov  w0, #0
    done:
        ldr  x1, [sp, #0x18]
        ldr  x12, [sp, #0x60]
        str  x12, [x1]
        ldp  x19, x20, [sp, #0x80]
        ldp  x21, x22, [sp, #0x90]
        ldp  x23, x24, [sp, #0xa0]
        ldp  x29, x30, [sp, #0xb0]
        add  sp, sp, #0xc0
        ret
    orig_tail:
        .inst JMP_ENTER
    fk:
        sub  sp, sp, #0x40
        stp  x19, x20, [sp, #0x10]
        stp  x21, x24, [sp, #0x20]
        stp  x29, x30, [sp, #0x30]
        mov  x19, x0
        mov  x20, x1
        mov  x21, x2
        mov  w24, #0
    fk_try:
        sub  x9, x29, #0xb0
        str  x19, [x9, #0x70]
        ldr  w12, [x9, #0xc0]
        ldr  w13, [x9, #0xc4]
        stp  w12, w13, [sp]
        ldr  x0, [x9, #0x10]
        add  x1, x9, #0x70
        mov  x2, x20
        ldr  x3, [x9, #0x28]
        and  x3, x3, #0xffffffffffffbfff
        orr  x3, x3, #4
        ldr  x4, [x9, #0x30]
        mov  x5, x21
        ldp  x6, x7, [x9, #0x40]
        .inst CALL_ENTER2
        cbz  w0, fk_out
        cmp  w0, #3
        b.ne fk_out
        cbnz w24, fk_out
        mov  w24, #1
        sub  x9, x29, #0xb0
        ldr  x0, [x9, #0x10]
        and  x1, x19, #0xffffffffffffc000
        add  x2, x1, #4, lsl #12
        mov  w3, #0
        .inst CALL_REMOVE
        b    fk_try
    fk_out:
        ldp  x19, x20, [sp, #0x10]
        ldp  x21, x24, [sp, #0x20]
        ldp  x29, x30, [sp, #0x30]
        add  sp, sp, #0x40
        ret
    """, {
        "CALL_ENTER1": lambda pc: bl(pc, VM_MAP_ENTER),
        "JMP_ENTER":   lambda pc: b(pc, VM_MAP_ENTER),
        "CALL_ENTER2": lambda pc: bl(pc, VM_MAP_ENTER),
        "CALL_REMOVE": lambda pc: bl(pc, VM_MAP_REMOVE),
    }, "mmap_fourk_misphase_cave")
    k.patch(0xfffffff0073d9d14, bl(0xfffffff0073d9d14, VM_MAP_ENTER), bl(0xfffffff0073d9d14, c_mmap_b), "mmap_fourk_hook")

    k.patch(0xfffffff0073f8bdc, 0xf9400a61, 0xd2800001, "gettimeofday_copyout")
    k.patch(0xfffffff0073f89c4, 0xf9400a68, 0xd2800008, "gettimeofday_earlyout")
    k.patch(0xfffffff00744aa50, 0xb9403127, 0x52800007, "bsdthread_register_tsd")

    c_memstat = tx_cave.put_asm("""
        cmp  x20, #16
        b.ne 1f
        .inst NATIVE16
    1:
        cmp  x20, #12
        b.eq 2f
        .inst EXIT
    2:
        add  x1, sp, #32
        mov  w2, #12
        .inst COPYIN
        mov  x21, x0
        cbz  w21, 3f
        .inst EXIT
    3:
        ldr  w8, [sp, #32]
        ldr  w9, [sp, #36]
        ldr  w10, [sp, #40]
        str  wzr, [sp, #36]
        str  w9, [sp, #40]
        str  w10, [sp, #44]
        mov  w9, #0
        cmp  w8, #100
        mov  w10, #2
        csel w9, w10, w9, le
        cmp  w8, #50
        mov  w10, #3
        csel w9, w10, w9, le
        cmp  w8, #10
        mov  w10, #4
        csel w9, w10, w9, le
        cmp  w8, #1
        mov  w10, #9
        csel w9, w10, w9, le
        cmp  w8, #0
        mov  w10, #10
        csel w9, w10, w9, le
        cmn  w8, #25
        mov  w10, #12
        csel w9, w10, w9, le
        cmn  w8, #100
        mov  w10, #16
        csel w9, w10, w9, le
        cmn  w8, #200
        mov  w10, #19
        csel w9, w10, w9, le
        str  w9, [sp, #32]
        .inst CONT
    """, {
        "NATIVE16": lambda pc: b(pc, 0xfffffff0073f4aa8),
        "EXIT":     lambda pc: b(pc, 0xfffffff0073f54cc),
        "COPYIN":   lambda pc: bl(pc, 0xfffffff0071c857c),
        "CONT":     lambda pc: b(pc, 0xfffffff0073f4abc),
    }, "memstat_cave")
    k.patch(0xfffffff0073f4aa0, 0xf100429f, b(0xfffffff0073f4aa0, c_memstat), "memstat_cmd2_hook")
    k.patch(0xfffffff0073f4a70, 0x321d07e9, 0x52800289, "memstat_cmd1_stride")
    k.patch(0xfffffff0073f507c, 0xb900154e, 0xb900114e, "memstat_cmd1_state_off")
    k.patch(0xfffffff0073f5080, 0x9100614a, 0x9100514a, "memstat_cmd1_ptr_step")
    k.patch(0xfffffff0073f5084, 0x91006318, 0x91005318, "memstat_cmd1_byte_step")

    k.patch64(0xfffffff0070ac430, 0xfffffff00740020c, 0xfffffff0074001ec, "sysent365_enosys")

    k.patch(0xfffffff00752a904, 0x14000009, 0x14000004, "p34_debug_enabled_b")
    k.patch(0xfffffff00752a914, 0x321e03e9, 0x52800022, "p34_debug_enabled_mov1")
    k.patch(0xfffffff00752a918, 0x1a888122, 0xd503201f, "p34_debug_enabled_nop")
    k.patch(0xfffffff00752a924, 0x97ee5d97, 0xb9000022, "p34_debug_enabled_str")

    IOPE = 0xfffffff0074f6994
    iope_old = [k.u32(IOPE + 4 * i) for i in range(17)]
    assert iope_old[10] == 0x90000808 and iope_old[11] == 0xf9465502 and iope_old[14] == 0xd61f0040
    iope_new = asm(IOPE, """
        cmp  w1, #5
        b.eq 1f
        and  w0, w1, #0xfffffffd
        cmp  w0, #1
        csel w0, wzr, w1, eq
        cmp  w0, #2
        b.eq 3f
        .inst 0x90000808
        ldr  x2, [x8, #3240]
        cbz  x2, 2f
        br   x2
    3:  b    3b
    1:  mov  w0, #0
        ret
    2:  mov  w0, #-1
        ret
        ret
    """)
    for i, (o, n) in enumerate(zip(iope_old, iope_new)):
        k.patch(IOPE + 4 * i, o, n, f"halt_IOPE[{i}]")

    IODT = 0xfffffff0074f7f78
    iodt_old = [k.u32(IODT + 4 * i) for i in range(21)]
    assert iodt_old[10] == 0xf00007e8 and iodt_old[11] == 0xf9465501 and iodt_old[16] == 0xd61f0020
    iodt_new = asm(IODT, """
        cmp  w19, #5
        b.eq 1f
        and  w8, w19, #0xfffffffd
        cmp  w8, #1
        csel w19, wzr, w19, eq
        cmp  w19, #2
        b.eq 3f
        .inst 0xf00007e8
        ldr  x1, [x8, #3240]
        cbz  x1, 2f
        mov  x0, x19
        ldp  x29, x30, [sp, #16]
        ldp  x20, x19, [sp], #32
        br   x1
    3:  b    3b
    1:  mov  w0, #0
        b    4f
    2:  mov  w0, #-1
    4:  ldp  x29, x30, [sp, #16]
        ldp  x20, x19, [sp], #32
        ret
    """)
    for i, (o, n) in enumerate(zip(iodt_old, iodt_new)):
        k.patch(IODT + 4 * i, o, n, f"halt_IODT[{i}]")

    k.patch(0xfffffff00637e258, 0x320003e0, 0x52800000, "arm64ul_amfi_mmap_lv")
    k.patch(0xfffffff00637eb7c, 0x34000c20, 0xd503201f, "p34_amfi_debugger")
    k.patch(0xfffffff00637ec4c, 0x36380128, 0xd503201f, "p34_amfi_goomw")
    k.patch(0xfffffff00637ec84, 0x34000160, 0xd503201f, "p34_amfi_cs_present")
    k.patch(0xfffffff00637ec8c, 0x34000128, 0xd503201f, "p34_amfi_cs_val")
    k.patch(0xfffffff00637fc9c, 0x320003f5, 0x52800015, "p30_amfi_inherit_ipc")

    k.patch(0xfffffff006bd46c0, 0x9400171a, 0xd2800000, "sandbox_execve_seatbelt")
    k.patch(0xfffffff0062186a4, 0x00ed00ee, 0x00ed00f9, "p30_plat_sb_op13")
    k.patch(0xfffffff006218744, 0x00b600f9, 0x00f900f9, "p30_plat_sb_op94")
    k.patch(0xfffffff006218748, 0x00f900b4, 0x00f900f9, "p30_plat_sb_op95")

    k.patch(0xfffffff006686934, 0x71000b7f, 0x14000010, "p34_lwvm_rw")
    apfs_u = b"7C3457EF-0000-11AA-AA11-00306543ECAC"
    pos = 0
    uuid_hits = 0
    while True:
        idx = k.b.find(apfs_u, pos)
        if idx < 0:
            break
        k.b[idx + 7] = ord("E")
        k.patch_count += 1
        uuid_hits += 1
        pos = idx + 1
    assert uuid_hits == 2, f"Expected 2 APFS UUID occurrences, got {uuid_hits}"

    k.patch(0xfffffff006ab81dc, 0x11400c08, 0x11000008, "pthread_t_offset_alloc")
    k.patch(0xfffffff006ab8340, 0x91400f1a, 0x9100031a, "pthread_t_offset_place")

    IOSURF_SM = 0xfffffff006e52838
    for sel in (0, 2, 4, 6, 7):
        k.patch(IOSURF_SM + sel * 24 + 20, 0x3c8, 0xffffffff, f"iosurf_sel{sel}")
    k.patch(IOSURF_SM + 13 * 24 + 20, 20, 0xffffffff, "iosurf_sel13_limits")
    k.patch(0xfffffff006e53328, 0x3c8, 0xffffffff, "iosurf_sendright_sel0")
    k.patch(0xfffffff0063d4f7c, 0x54000801, 0x54000803, "iosurf_lock_surface_blo")

    k.patch(0xfffffff0063d3cfc, 0x52a77341, 0x52a003c1, "iosurf_fence_2ms_hi")
    k.patch(0xfffffff0063d3d00, 0x72994001, 0x72909001, "iosurf_fence_2ms_lo")
    k.patch(0xfffffff0063d3d50, 0x94000ec9, 0xd503201f, "iosurf_fence_log_nop")
    k.patch(0xfffffff0063cf650, 0x94000023, 0xd503201f, "iosurf_dumpfences_nop")

    c_planes = px_cave.put_asm("""
        ldr  x9, [x9, #200]
        ldr  x12, [x1, #8]
        add  x10, x1, #0x48
    1:
        str  x12, [x10, #0x00]
        ldp  x11, x13, [x9, #0]
        stp  x11, x13, [x10, #8]
        ldp  w11, w13, [x9, #16]
        stp  w11, w13, [x10, #24]
        ldr  w11, [x9, #24]
        str  w11, [x10, #32]
        str  wzr, [x10, #36]
        add  x9, x9, #0x50
        add  x10, x10, #0x28
        subs w8, w8, #1
        b.ne 1b
        ret
    """, label="iosurf_planes_cave")
    k.patch(0xfffffff0063d064c, 0xf9406529, b(0xfffffff0063d064c, c_planes), "iosurf_planes_hook")

    IOMFB_SWAP = 0xfffffff006432b74
    c_swap = px_cave.put_asm("""
        cmp  w8, #0x220
        b.ne 1f
        .inst CONT_NATIVE
    1:
        cmp  w8, #0xd8
        b.eq 2f
        .inst CONT_ERR
    2:
        stp  x29, x30, [sp, #-16]!
        mov  x29, sp
        sub  sp, sp, #0x220
        mov  x9, sp
        mov  w10, #0x44
    3:
        str  xzr, [x9], #8
        subs w10, w10, #1
        b.ne 3b
        ldr  x1, [x2, #0x30]
        ldp  x9, x10, [x1, #0x00]
        stp  x9, x10, [sp, #0x18]
        ldp  x9, x10, [x1, #0x10]
        stp  x9, x10, [sp, #0x28]
        ldp  x9, x10, [x1, #0x20]
        stp  x9, x10, [sp, #0x38]
        ldp  x9, x10, [x1, #0x30]
        stp  x9, x10, [sp, #0x48]
        ldp  x9, x10, [x1, #0x70]
        stp  x9, x10, [sp, #0x58]
        ldp  x9, x10, [x1, #0x80]
        stp  x9, x10, [sp, #0x68]
        ldp  x9, x10, [x1, #0x90]
        stp  x9, x10, [sp, #0x78]
        ldp  x9, x10, [x1, #0xa0]
        stp  x9, x10, [sp, #0x88]
        ldp  x9, x10, [x1, #0xb0]
        stp  x9, x10, [sp, #0x98]
        ldp  x9, x10, [x1, #0xc0]
        stp  x9, x10, [sp, #0xa8]
        ldr  w9, [x1, #0xd0]
        str  w9, [sp, #0xb8]
        mov  x1, sp
        ldr  x0, [x0, #0xd8]
        ldr  x8, [x0]
        ldr  x2, [x8, #0x580]
        blr  x2
        add  sp, sp, #0x220
        ldp  x29, x30, [sp], #16
        ret
    """, {
        "CONT_NATIVE": lambda pc: b(pc, IOMFB_SWAP + 4),
        "CONT_ERR":    lambda pc: b(pc, IOMFB_SWAP + 0x18),
    }, "iomfb_swap_cave")
    k.patch(IOMFB_SWAP, 0x7108811f, b(IOMFB_SWAP, c_swap), "iomfb_swap_hook")

    IOMFB_SEL3 = 0xfffffff006432b00
    k.patch(0xfffffff006e6e018, 2, 0xffffffff, "iomfb_sel3_ins")
    c_sel3 = px_cave.put_asm("""
        ldr  w9, [x19, #0x28]
        cmp  w9, #2
        b.lo 1f
        ldr  x8, [x19, #0x20]
        ldr  w1, [x8]
        ldr  w2, [x8, #8]
        .inst CONT
    1:
        mov  w1, #0
        mov  w2, #0
        .inst CONT
    """, {"CONT": lambda pc: b(pc, IOMFB_SEL3 + 12)}, "iomfb_sel3_cave")
    k.patch(IOMFB_SEL3, 0xf9401268, b(IOMFB_SEL3, c_sel3), "iomfb_sel3_hook")

    c_vsync = px_cave.put_asm("""
        ldr  x8, [x2, #0x20]
        ldp  x1, x2, [x8]
        mov  w3, #5
        mov  w4, #0
        .inst SEL72
    """, {"SEL72": lambda pc: b(pc, 0xfffffff006433b80)}, "iomfb_sel9_vsync_cave")
    k.patch64(0xfffffff006e6e0a0, 0xfffffff006432acc, c_vsync, "iomfb_sel9_fn")

    IOMFB_GAMMA_SET = 0xfffffff006432d9c
    IOMFB_GAMMA_GET = 0xfffffff006432edc
    c_gset = px_cave.put_asm("""
        ldr  w8, [x2, #0x38]
        cmp  w8, #0xc0c
        b.ne 1f
        .inst NATIVE
    1:
        cmp  w8, #0xc00
        b.eq 2f
        .inst BADARG
    2:
        stp  x29, x30, [sp, #-16]!
        mov  x29, sp
        sub  sp, sp, #0xc10
        ldr  x9, [x2, #0x30]
        mov  x1, sp
        mov  x10, #0
    3:
        ldr  w11, [x9, x10]
        str  w11, [x1, x10]
        add  x12, x9, #0x400
        ldr  w11, [x12, x10]
        add  x13, x1, #0x404
        str  w11, [x13, x10]
        add  x12, x9, #0x800
        ldr  w11, [x12, x10]
        add  x13, x1, #0x808
        str  w11, [x13, x10]
        add  x10, x10, #4
        cmp  x10, #0x400
        b.ne 3b
        ldr  w11, [x9, #0x3fc]
        str  w11, [x1, #0x400]
        ldr  w11, [x9, #0x7fc]
        str  w11, [x1, #0x804]
        ldr  w11, [x9, #0xbfc]
        str  w11, [x1, #0xc08]
        ldr  x0, [x0, #0xd8]
        ldr  x8, [x0]
        ldr  x8, [x8, #0x620]
        blr  x8
        mov  sp, x29
        ldp  x29, x30, [sp], #16
        ret
    """, {
        "NATIVE": lambda pc: b(pc, IOMFB_GAMMA_SET + 0xc),
        "BADARG": lambda pc: b(pc, IOMFB_GAMMA_SET + 0x20),
    }, "iomfb_gamma_set_cave")
    c_gget = px_cave.put_asm("""
        ldr  w8, [x2, #0x60]
        cmp  w8, #0xc0c
        b.ne 1f
        ldr  x1, [x2, #0x58]
        .inst NATIVE
    1:
        cmp  w8, #0xc00
        b.eq 2f
        mov  w0, #0xe0000000
        movk w0, #0x2c2
        ret
    2:
        stp  x19, x20, [sp, #-32]!
        stp  x29, x30, [sp, #16]
        add  x29, sp, #16
        sub  sp, sp, #0xc10
        mov  x19, x2
        ldr  x0, [x0, #0xd8]
        ldr  x8, [x0]
        ldr  x8, [x8, #0x618]
        mov  x1, sp
        blr  x8
        cbnz w0, 4f
        mov  x9, sp
        ldr  x1, [x19, #0x58]
        mov  x10, #0
    3:
        ldr  w11, [x9, x10]
        str  w11, [x1, x10]
        add  x12, x9, #0x404
        ldr  w11, [x12, x10]
        add  x13, x1, #0x400
        str  w11, [x13, x10]
        add  x12, x9, #0x808
        ldr  w11, [x12, x10]
        add  x13, x1, #0x800
        str  w11, [x13, x10]
        add  x10, x10, #4
        cmp  x10, #0x400
        b.ne 3b
        mov  w0, #0
    4:
        sub  sp, x29, #16
        ldp  x29, x30, [sp, #16]
        ldp  x19, x20, [sp], #32
        ret
    """, {"NATIVE": lambda pc: b(pc, IOMFB_GAMMA_GET + 4)}, "iomfb_gamma_get_cave")
    k.patch(0xfffffff006e6e16c, 0xc0c, 0xffffffff, "iomfb_sel17_in_var")
    k.patch(IOMFB_GAMMA_SET, 0xb9403848, b(IOMFB_GAMMA_SET, c_gset), "iomfb_sel17_hook")
    k.patch(0xfffffff006e6e264, 0xc0c, 0xffffffff, "iomfb_sel27_out_var")
    k.patch(IOMFB_GAMMA_GET, 0xf9402c41, b(IOMFB_GAMMA_GET, c_gget), "iomfb_sel27_hook")

    M2_XFER = 0xfffffff0063e3998
    M2_XFORM = 0xfffffff0063e39a4
    M2_XFORM_HOOK = 0xfffffff0063e39e4
    M2_FILTER = 0xfffffff0063e3a5c
    k.patch(0xfffffff006e566a8, 0xc8, 0xffffffff, "m2_sm1_count0_var")
    k.patch(0xfffffff006e56738, 0x20, 0xffffffff, "m2_sm4_count0_var")
    c_accel = px_cave.put_asm("""
        cmp  x19, #0xc8
        b.ne 1f
        .inst NATIVE
    1:
        cmp  x19, #0x68
        b.eq 2f
        .inst BAD
    2:
        sub  sp, sp, #0xd0
        mov  x8, sp
        mov  w9, #26
    3:
        str  xzr, [x8], #8
        subs w9, w9, #1
        b.ne 3b
        ldr  x8, [x20, #0x18]
        str  x8, [sp, #0x00]
        ldp  x8, x9, [x20, #0x00]
        stp  x8, x9, [sp, #0x08]
        ldr  x8, [x20, #0x10]
        str  x8, [sp, #0x18]
        ldr  w8, [x20, #0x2c]
        ubfx x8, x8, #1, #8
        ldr  w9, [x20, #0x50]
        cbz  w9, 4f
        orr  x8, x8, #0x800
    4:
        str  x8, [sp, #0x20]
        ldp  w8, w9, [x20, #0x30]
        lsl  x8, x8, #16
        lsl  x9, x9, #16
        stp  x8, x9, [sp, #0x28]
        ldp  w8, w9, [x20, #0x38]
        lsl  x8, x8, #16
        lsl  x9, x9, #16
        stp  x8, x9, [sp, #0x38]
        ldp  x8, x9, [x20, #0x40]
        stp  x8, x9, [sp, #0x58]
        mov  x0, x21
        mov  x1, sp
        .inst CALL
        .inst RET
    """, {
        "NATIVE": lambda pc: b(pc, M2_XFORM_HOOK + 8),
        "BAD":    lambda pc: b(pc, M2_XFORM_HOOK + 0x24),
        "CALL":   lambda pc: bl(pc, 0xfffffff0063e4188),
        "RET":    lambda pc: b(pc, M2_XFORM_HOOK + 0x4c),
    }, "iosurf_accel_cave")
    k.patch(M2_XFORM_HOOK, 0xf103227f, b(M2_XFORM_HOOK, c_accel), "iosurf_accel_hook")

    c_sel4 = px_cave.put_asm("""
        cmp  x2, #0x68
        b.ne 1f
        .inst XFORM
    1:
        cmp  x2, #0x20
        b.eq 2f
        mov  w0, #0xe0000000
        movk w0, #0x2c2
        ret
    2:
        stp  x22, x21, [sp, #-0x30]!
        .inst FILTER
    """, {
        "XFORM":  lambda pc: b(pc, M2_XFORM),
        "FILTER": lambda pc: b(pc, M2_FILTER + 4),
    }, "p29_accel_sel4_cave")
    k.patch(M2_FILTER, 0xa9bd57f6, b(M2_FILTER, c_sel4), "p29_accel_sel4_hook")

    c_sel0 = px_cave.put_asm("""
        cmp  x2, #0x38
        b.eq 1f
        mov  w0, #0xe0000000
        movk w0, #0x2c7
        ret
    1:
        stp  x29, x30, [sp, #-0x80]!
        mov  x29, sp
        add  x8, sp, #0x10
        mov  w9, #14
    2:
        str  xzr, [x8], #8
        subs w9, w9, #1
        b.ne 2b
        ldp  x8, x9, [x1, #0x00]
        stp  x8, x9, [sp, #0x10]
        ldp  x8, x9, [x1, #0x10]
        stp  x8, x9, [sp, #0x20]
        ldp  x8, x9, [x1, #0x20]
        stp  x8, x9, [sp, #0x30]
        ldr  w8, [x1, #0x30]
        str  w8, [sp, #0x60]
        add  x1, sp, #0x10
        mov  w2, #0x68
        .inst XFORM_BL
        ldp  x29, x30, [sp], #0x80
        ret
    """, {"XFORM_BL": lambda pc: bl(pc, M2_XFORM)}, "p29_accel_sel0_cave")
    k.patch(M2_XFER, 0x52bc0000, b(M2_XFER, c_sel0), "p29_accel_sel0_hook")

    JPEG_HOOK = 0xfffffff0065a9ef0
    c_jpeg = px_cave.put_asm("""
        ldp  w10, w11, [x19, #0x4c]
        orr  w11, w10, w11
        cbnz w11, 1f
        ldp  w10, w11, [x19, #0x14]
        stp  w10, w11, [x19, #0x4c]
    1:
        .inst BACK
    """, {"BACK": lambda pc: b(pc, JPEG_HOOK + 4)}, "hw_jpeg_cave")
    k.patch(JPEG_HOOK, 0xb9404e6a, b(JPEG_HOOK, c_jpeg), "hw_jpeg_hook")

    k.patch(0xfffffff006495918, 0xf0ffd2a1, b(0xfffffff006495918, 0xfffffff0064959d4), "hid_entitlement")
    k.patch(0xfffffff006495b08, 0x1a808294, 0xd503201f, "hid_queuesize_16k")
    k.patch(0xfffffff006493830, 0x91007114, 0x91008114, "hid_getlen_top")
    k.patch(0xfffffff006493874, 0xd1007114, 0xd1004114, "hid_getlen_child")
    c_hid = px_cave.put_asm("""
    start:
        stp x29, x30, [sp, #-0x40]!
        mov x29, sp
        stp x19, x20, [sp, #0x10]
        stp x21, x22, [sp, #0x20]
        stp x23, x24, [sp, #0x30]
        mov x19, x0
        mov x20, x1
        mov x21, x2
        ldr x22, [x19, #0x10]
        ldr w23, [x22]
        add x24, x23, #0x10
        cmp x24, x21
        b.hi fail
        str w24, [x20]
        ldr w8, [x22, #4]
        str w8, [x20, #4]
        ldr x8, [x19, #0x30]
        str x8, [x20, #8]
        ldr x8, [x22, #8]
        str x8, [x20, #0x10]
        ldr x8, [x19, #0x38]
        str x8, [x20, #0x18]
        mov x9, #0x10
    copy:
        cmp x9, x23
        b.hs copied
        ldrb w10, [x22, x9]
        add x11, x9, #0x10
        strb w10, [x20, x11]
        add x9, x9, #1
        b copy
    copied:
        ldr x0, [x19, #0x18]
        cbz x0, done
        ldr x8, [x0]
        ldr x8, [x8, #0x88]
        blr x8
        mov w22, w0
        mov w23, #0
    child:
        cmp w23, w22
        b.hs done
        ldr x0, [x19, #0x18]
        ldr x8, [x0]
        ldr x8, [x8, #0x110]
        mov w1, w23
        blr x8
        cbz x0, next
        add x1, x20, x24
        sub x2, x21, x24
        bl start
        add x24, x24, x0
    next:
        add w23, w23, #1
        b child
    done:
        mov x0, x24
        b out
    fail:
        mov x0, #0
    out:
        ldp x23, x24, [sp, #0x30]
        ldp x21, x22, [sp, #0x20]
        ldp x19, x20, [sp, #0x10]
        ldp x29, x30, [sp], #0x40
        ret
    """, label="hid_ser6_cave")
    rb = 0xfffffff006493a6c
    rb_old = [0xf9401808, 0xf9000028, 0xf9402408, 0xb9001028, 0xd360fd08, 0xb9001828,
              0xf9401c08, 0xf9000428, 0xb900143f, 0xd1007042, 0x91007021, b(rb + 0x2c, 0xfffffff0064938ac)]
    rb_new = [0xf9401808, 0xf9000028, 0xf9402408, 0xf9000428, 0xd1004042, 0x91004021,
              b(rb + 0x18, c_hid)] + [0xd503201f] * 5
    for i, (o, n) in enumerate(zip(rb_old, rb_new)):
        k.patch(rb + 4 * i, o, n, f"hid_readBytes[{i}]")

    k.patch(0xfffffff006be5a58, 0x910067f4, b(0xfffffff006be5a58, 0xfffffff006be5a98), "gasgauge_entitlement")

    AES_SEL1 = 0xfffffff006675a70
    AES_CONT = 0xfffffff006675a7c
    AES_KEYCHK = 0xfffffff006675abc
    AES_FAIL = 0xfffffff006675b54
    c_aes = px_cave.put_asm("""
        ldr w8, [x19, #0x38]
        cmp w8, #0x4c
        b.eq conv
        cmp w8, #0x6c
        b.ne chk64
        ldr x10, [x19, #0x30]
        ldr w11, [x10, #0x48]
        cmp w11, #0x20
        b.eq conv
    chk64:
        cmp w8, #0x58
        b.lo tofail
        .inst CONT
    tofail:
        .inst FAIL
    conv:
        ldr w9, [x19, #0x60]
        cmp w9, w8
        b.lo tofail
        ldr x10, [x19, #0x30]
        sub sp, sp, #0x90
        add x24, sp, #0x10
        ldr w11, [x10]
        str x11, [x24]
        ldr w11, [x10, #4]
        str x11, [x24, #8]
        ldr w11, [x10, #8]
        str w11, [x24, #0x10]
        ldur q0, [x10, #0xc]
        stur q0, [x24, #0x14]
        ldur q0, [x10, #0x1c]
        stur q0, [x24, #0x24]
        ldur q0, [x10, #0x2c]
        stur q0, [x24, #0x34]
        ldur q0, [x10, #0x3c]
        stur q0, [x24, #0x44]
        cmp w8, #0x6c
        b.ne 2f
        ldur q0, [x10, #0x4c]
        stur q0, [x24, #0x54]
        ldur q0, [x10, #0x5c]
        stur q0, [x24, #0x64]
        str wzr, [x24, #0x74]
        b 3f
    2:
        str wzr, [x24, #0x50]
        str wzr, [x24, #0x54]
    3:
        ldr x23, [x19, #0x58]
        sub x23, x23, #8
        .inst KEYCHK
    """, {
        "FAIL":   lambda pc: b(pc, AES_FAIL),
        "CONT":   lambda pc: b(pc, AES_CONT),
        "KEYCHK": lambda pc: b(pc, AES_KEYCHK),
    }, "aes_sel1_cave")
    k.patch(AES_SEL1, 0xb9403a68, b(AES_SEL1, c_aes), "aes_sel1_hook")
    k.patch(0xfffffff006675b4c, 0x52800b08, 0xb9403a68, "aes_outsize_insize")

    BB8_HOOK = 0xfffffff0066749d4
    c_bb8 = px_cave.put_asm("""
        cmp w8, #0xbb8
        b.eq 1f
        sub w8, w8, #0xbb8
        .inst BACK
    1:
        .inst GETUID
        cmp w0, #501
        b.ne 9f
        .inst CURPROC
        cbz x0, 9f
        ldr x9, [x0, #0x248]
        cbz x9, 9f
        sub sp, sp, #0x60
        stp x19, x20, [sp]
        mov x19, x9
        mov x0, x19
        .inst GETREF
        cbnz w0, 8f
        mov w8, #0x40
        str w8, [sp, #0x10]
        strb wzr, [sp, #0x57]
        mov x0, x19
        add x1, sp, #0x18
        add x2, sp, #0x10
        .inst GETPATH
        mov w20, w0
        mov x0, x19
        .inst VPUT
        cbnz w20, 8f
        add x0, sp, #0x18
        adr x1, 7f
        .inst STRCMP
        cbz w0, 2f
        add x0, sp, #0x18
        adr x1, 6f
        .inst STRCMP
    2:
        ldp x19, x20, [sp]
        add sp, sp, #0x60
        cbnz w0, 9f
        .inst ALLOW
    8:
        ldp x19, x20, [sp]
        add sp, sp, #0x60
    9:
        .inst DENY
    7:
        .asciz "/usr/sbin/fairplayd.N41"
        .p2align 2
    6:
        .asciz "/usr/sbin/absinthed"
        .p2align 2
    """, {
        "BACK":    lambda pc: b(pc, BB8_HOOK + 4),
        "GETUID":  lambda pc: bl(pc, 0xfffffff0073b5794),
        "CURPROC": lambda pc: bl(pc, 0xfffffff007473ab8),
        "GETREF":  lambda pc: bl(pc, 0xfffffff0071fc684),
        "GETPATH": lambda pc: bl(pc, 0xfffffff0071fd4bc),
        "VPUT":    lambda pc: bl(pc, 0xfffffff0071faa2c),
        "STRCMP":  lambda pc: bl(pc, 0xfffffff0071abcbc),
        "ALLOW":   lambda pc: b(pc, BB8_HOOK + 0xc),
        "DENY":    lambda pc: b(pc, BB8_HOOK + 0x150),
    }, "aes_bb8_cave")
    k.patch(BB8_HOOK, 0x512ee108, b(BB8_HOOK, c_bb8), "aes_bb8_hook")

    AKS_ENTRY = 0xfffffff006a14fac
    c_aks_bridge = px_cave.put_asm("""
        cmp w1, #17
        b.ne stock
        cbz x2, stock
        ldr w9, [x2, #0x28]
        cbnz w9, stock
        ldr w9, [x2, #0x38]
        cbnz w9, stock
        ldr x9, [x2, #0x40]
        cbnz x9, stock
        ldr x9, [x2, #0x48]
        cbz x9, stock
        ldr w9, [x2, #0x50]
        cmp w9, #1
        b.ne stock
        ldr w9, [x2, #0x60]
        cbnz w9, stock
        ldr x9, [x2, #0x68]
        cbnz x9, stock
        mov w1, #14
    stock:
        stp x28, x27, [sp, #-96]!
        .inst RESUME
    """, {"RESUME": lambda pc: b(pc, AKS_ENTRY + 4)}, "aks_bridge_cave")

    c_aks_wrap = px_cave.put_asm("""
        cmp  w1, #10
        b.eq do_wrap
        cmp  w1, #11
        b.eq do_unwrap
        .inst BRIDGE
    do_wrap:
        ldr  w8, [x2, #0x38]
        ldr  x9, [x2, #0x30]
        ldr  w10, [x2, #0x60]
        ldr  x11, [x2, #0x58]
        cbz  x9, bad
        cbz  x11, bad
        add  w12, w8, #8
        cmp  w10, w12
        b.lo bad
        mov  w13, #0
    1:
        cmp  w13, w8
        b.hs 2f
        ldrb w14, [x9, x13]
        mvn  w14, w14
        strb w14, [x11, x13]
        add  w13, w13, #1
        b    1b
    2:
        movz x14, #0x6b53
        movk x14, #0x7565, lsl #16
        movk x14, #0x5257, lsl #32
        movk x14, #0x5041, lsl #48
        str  x14, [x11, x13]
        str  w12, [x2, #0x60]
        mov  w0, #0
        ret
    do_unwrap:
        ldr  w8, [x2, #0x38]
        ldr  x9, [x2, #0x30]
        ldr  w10, [x2, #0x60]
        ldr  x11, [x2, #0x58]
        cbz  x9, bad
        cbz  x11, bad
        cmp  w8, #8
        b.lo bad
        sub  w12, w8, #8
        cmp  w10, w12
        b.lo bad
        mov  w13, #0
    3:
        cmp  w13, w12
        b.hs 4f
        ldrb w14, [x9, x13]
        mvn  w14, w14
        strb w14, [x11, x13]
        add  w13, w13, #1
        b    3b
    4:
        str  w12, [x2, #0x60]
        mov  w0, #0
        ret
    bad:
        mov  w0, #0x2c2
        movk w0, #0xe000, lsl #16
        ret
    """, {"BRIDGE": lambda pc: b(pc, c_aks_bridge)}, "aks_wrap_cave")
    k.patch(AKS_ENTRY, 0xa9ba6ffc, b(AKS_ENTRY, c_aks_wrap), "aks_entry_hook")

    k.patch(0xfffffff0069ddd9c, 0x321f03e8, 0x52800028, "spu_loadmode_userland")
    k.patch(0xfffffff0069d0338, 0xb5000248, 0x14000012, "rtbuddy_skip_fud")
    rtb = 0xfffffff0069c900c
    for i, (o, n) in enumerate([
        (0x910043fd, 0xaa0003f3),
        (0xd10083ff, 0xf9400008),
        (0xa900ffe0, 0xf9401108),
        (0xb9001be1, 0xd63f0100),
        (0x90000000, 0xaa1303e0),
        (0x9101a000, 0xa9417bfd),
        (0x910023e1, 0xa8c24ff4),
        (0x94004e19, 0xd65f03c0),
    ]):
        k.patch(rtb + 4 * i, o, n, f"rtbuddy_img4_decode[{i}]")

    WLAN_IOCTL = 0xfffffff006705008
    c_wlan = px_cave.put_asm("""
        mov  w9, #0x69c8
        movk w9, #0x8020, lsl #16
        cmp  x2, x9
        b.eq 1f
        mov  w9, #0x69c9
        movk w9, #0xc020, lsl #16
        cmp  x2, x9
        b.ne 2f
    1:
        str  wzr, [x4, #32]
        add  x2, x2, #0x40, lsl #12
    2:
        stp  x24, x23, [sp, #-64]!
        .inst BACK
    """, {"BACK": lambda pc: b(pc, WLAN_IOCTL + 4)}, "wlan_ioctl_cave")
    k.patch(WLAN_IOCTL, 0xa9bc5ff8, b(WLAN_IOCTL, c_wlan), "wlan_ioctl_hook")
    k.patch(0xfffffff00670c528, 0xa9be4ff4, 0x52800020, "wlan_ent_mov1")
    k.patch(0xfffffff00670c52c, 0xa9017bfd, 0xd65f03c0, "wlan_ent_ret")

    H = 0xfffffff0066ee6a8
    c = px_cave.put_asm("""
        mov  w27, #0
        cmp  w8, #0x8c
        b.ne 1f
        mov  w27, #1
        .inst OK
    1:  cmp  w8, #0x90
        b.eq 2f
        .inst FAIL
    2:  .inst OK
    """, {"OK": lambda pc: b(pc, H + 0x6c), "FAIL": lambda pc: b(pc, H + 0x384)}, "wlan_scanres_len")
    k.patch(H + 0x64, 0x7102411f, b(H + 0x64, c), "wlan_scanres_len_hook")
    c = px_cave.put_asm("""
        mov  w2, #0x90
        cbz  w27, 1f
        mov  w2, #0x8c
    1:  .inst BACK
    """, {"BACK": lambda pc: b(pc, H + 0x234)}, "wlan_scanres_copyin")
    k.patch(H + 0x230, 0x52801202, b(H + 0x230, c), "wlan_scanres_copyin_hook")
    c = px_cave.put_asm("""
        cbz  w27, 1f
        ldrh w9, [sp, #0x126]
        ldr  w10, [sp, #0x128]
        strh w9, [sp, #0x12a]
        str  w10, [sp, #0x12c]
    1:  ldr  w8, [sp, #8]
        .inst BACK
    """, {"BACK": lambda pc: b(pc, H + 0x258)}, "wlan_scanres_postcopyin")
    k.patch(H + 0x254, 0xb9400be8, b(H + 0x254, c), "wlan_scanres_postcopyin_hook")
    c = px_cave.put_asm("""
        mov  w2, #0x90
        cbz  w27, 2f
        add  x9, sp, #0xb0
        mov  x10, #31
    1:  ldr  w11, [x9, #4]
        str  w11, [x9], #4
        subs x10, x10, #1
        b.ne 1b
        mov  w2, #0x8c
    2:  .inst BACK
    """, {"BACK": lambda pc: b(pc, H + 0x364)}, "wlan_scanres_copyout")
    k.patch(H + 0x360, 0x52801202, b(H + 0x360, c), "wlan_scanres_copyout_hook")
    c = px_cave.put_asm("""
        cbz  w21, 1f
        mov  w8, #0x446
        movk w8, #0xe082, lsl #16
        cmp  w21, w8
        b.ne 2f
        mov  w21, #5
    2:  .inst FAIL
    1:  .inst BACK
    """, {"BACK": lambda pc: b(pc, H + 0x8c), "FAIL": lambda pc: b(pc, H + 0x3a4)}, "wlan_scanres_eio")
    k.patch(H + 0x88, 0x350018f5, b(H + 0x88, c), "wlan_scanres_eio_hook")

    H = 0xfffffff0066f7cb4
    c = px_cave.put_asm("""
        cmp  w8, #0x1a0
        cset w27, eq
        cmp  w8, #0x1d0
        .inst BACK
    """, {"BACK": lambda pc: b(pc, H + 0x98)}, "wlan_assoc_len")
    k.patch(H + 0x94, 0x7107411f, b(H + 0x94, c), "wlan_assoc_len_hook")
    c = px_cave.put_asm("""
        cbz  w22, 1f
        .inst FAIL
    1:  cbz  w27, 3f
        add  x9, sp, #0x1b4
        mov  x10, #65
    2:  ldr  w11, [x9]
        str  w11, [x9, #0x30]
        sub  x9, x9, #4
        subs x10, x10, #1
        b.ne 2b
        add  x9, sp, #0xb4
        stp  wzr, wzr, [x9]
        stp  wzr, wzr, [x9, #8]
        stp  wzr, wzr, [x9, #16]
        stp  wzr, wzr, [x9, #24]
        stp  wzr, wzr, [x9, #32]
        stp  wzr, wzr, [x9, #40]
    3:  .inst BACK
    """, {"FAIL": lambda pc: b(pc, H + 0x2ec), "BACK": lambda pc: b(pc, H + 0xd8)}, "wlan_assoc_repack")
    k.patch(H + 0xd4, 0x350010d6, b(H + 0xd4, c), "wlan_assoc_repack_hook")

    H = 0xfffffff0066f72cc
    c = px_cave.put_asm("""
        mov  w24, w8
        cmp  w8, #0x94
        b.eq 1f
        cmp  w8, #0x64
        b.eq 1f
        .inst FAIL
    1:  .inst OK
    """, {"OK": lambda pc: b(pc, H + 0x5c), "FAIL": lambda pc: b(pc, H + 0xcc)}, "wlan_cipherkey_len")
    k.patch(H + 0x54, 0x7102511f, b(H + 0x54, c), "wlan_cipherkey_len_hook")
    k.patch(H + 0x78, 0x52801282, 0x2a1803e2, "wlan_cipherkey_copyin")

    H = 0xfffffff0066f7a2c
    c = px_cave.put_asm("""
        cbnz w21, fail
        mov  w8, #0x994
        cmp  w23, w8
        b.ne back
        ldr  w8, [x19, #0x650]
        cbz  w8, back
        cmp  w8, #16
        mov  w9, #16
        csel w8, w9, w8, hi
        sub  w8, w8, #1
    1:
        cbz  w8, 3f
        mov  w9, #0x34
        madd x10, x8, x9, x19
        add  x10, x10, #0x654
        mov  w9, #0x38
        madd x11, x8, x9, x19
        add  x11, x11, #0x654
        str  wzr, [x11, #0x34]
        mov  w12, #0x30
    2:
        ldr  w13, [x10, x12]
        str  w13, [x11, x12]
        subs w12, w12, #4
        b.pl 2b
        sub  w8, w8, #1
        b    1b
    3:
        str  wzr, [x19, #0x688]
    back:
        .inst BACK
    fail:
        .inst FAIL
    """, {"BACK": lambda pc: b(pc, H + 4), "FAIL": lambda pc: b(pc, H + 0x58)}, "wlan_scanreq_cave")
    k.patch(H, 0x350002d5, b(H, c), "wlan_scanreq_hook")

    H = 0xfffffff0066f22a4
    c = px_cave.put_asm("""
        mov  w27, #0
        cmp  w8, #0x8c
        b.ne 1f
        mov  w27, #1
        .inst OK
    1:  cmp  w8, #0x98
        b.eq 2f
        .inst FAIL
    2:  .inst OK
    """, {"OK": lambda pc: b(pc, H + 0x64), "FAIL": lambda pc: b(pc, H + 0x1bc)}, "wlan_curnet_len")
    k.patch(H + 0x5c, 0x7102611f, b(H + 0x5c, c), "wlan_curnet_len_hook")
    c = px_cave.put_asm("""
        mov  w2, #0x98
        cbz  w27, 1f
        mov  w2, #0x8c
    1:  .inst BACK
    """, {"BACK": lambda pc: b(pc, H + 0xd0)}, "wlan_curnet_copyin")
    k.patch(H + 0xcc, 0x52801302, b(H + 0xcc, c), "wlan_curnet_copyin_hook")
    c = px_cave.put_asm("""
        cbz  w27, 1f
        ldrh w9, [sp, #0x126]
        ldr  w10, [sp, #0x128]
        strh w9, [sp, #0x12a]
        str  x10, [sp, #0x130]
    1:  ldrh w8, [sp, #0x12a]
        .inst BACK
    """, {"BACK": lambda pc: b(pc, H + 0xf4)}, "wlan_curnet_postcopyin")
    k.patch(H + 0xf0, 0x794257e8, b(H + 0xf0, c), "wlan_curnet_postcopyin_hook")
    c = px_cave.put_asm("""
        cbz  w27, 2f
        add  x9, sp, #0xb0
        mov  x10, #30
    1:  ldr  w11, [x9, #4]
        str  w11, [x9], #4
        subs x10, x10, #1
        b.ne 1b
        ldr  w11, [sp, #0x130]
        str  w11, [sp, #0x128]
    2:  mov  x2, x20
        .inst BACK
    """, {"BACK": lambda pc: b(pc, H + 0x178)}, "wlan_curnet_copyout")
    k.patch(H + 0x174, 0xaa1403e2, b(H + 0x174, c), "wlan_curnet_copyout_hook")

    print(f"SUCCESS: Applied {k.patch_count} verified patches + {k.cave_bytes} cave bytes!")
    print(f"  __TEXT_EXEC cave used:     {tx_cave.cur - 0xfffffff00753f100:#x} / {0xfffffff007540000 - 0xfffffff00753f100:#x}")
    print(f"  __PLK_TEXT_EXEC cave used: {px_cave.cur - 0xfffffff006e28800:#x} / {0xfffffff006e2c000 - 0xfffffff006e28800:#x}")

def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    ap.add_argument("input", help="Stock decrypted d10_stock.raw (with or without FAT header)")
    ap.add_argument("output", help="Output patched d10_skeuse.raw")
    a = ap.parse_args()
    k = K(open(a.input, "rb").read())
    apply_d10(k)
    os.makedirs(os.path.dirname(os.path.abspath(a.output)), exist_ok=True)
    open(a.output, "wb").write(k.full_bytes())
    print(f"Wrote {a.output} ({len(k.full_bytes()):,} bytes)")

if __name__ == "__main__":
    main()
