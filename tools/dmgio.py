import bisect
import bz2
import hashlib
import plistlib
import struct
import uuid
import zlib

SECTOR = 512
CHUNK = 2048

class Dmg:
    def __init__(self, path):
        self._owns_f = not hasattr(path, "read")
        self.f = open(path, "rb") if self._owns_f else path
        try:
            self.f.seek(-512, 2)
            k = self.f.read(512)
            if k[:4] != b"koly":
                raise ValueError("not a UDIF image")
            xo, xl = struct.unpack(">QQ", k[216:232])
            self.f.seek(xo)
            self.plist = plistlib.loads(self.f.read(xl))
            self.parts, self.chunks = [], []
            for e in self.plist["resource-fork"]["blkx"]:
                b = e["Data"]
                first, count, data_off = struct.unpack(">QQQ", b[8:32])
                self.parts.append((e["Name"], first, count))
                for i in range(struct.unpack(">I", b[200:204])[0]):
                    t, _c, sec, cnt, off, ln = struct.unpack(">IIQQQQ", b[204 + 40 * i:244 + 40 * i])
                    if t == 0xFFFFFFFF:
                        break
                    if t != 0x7FFFFFFE:
                        self.chunks.append((first + sec, cnt, t, data_off + off, ln))
            self.chunks.sort()
            self._starts = [c[0] for c in self.chunks]
            self._last = (None, b"")
        except BaseException:
            self.close()
            raise

    def _chunk(self, c):
        _sec, cnt, t, off, ln = c
        if t in (0, 2):
            return bytes(cnt * SECTOR)
        self.f.seek(off)
        raw = self.f.read(ln)
        if t == 1:
            return raw
        if t == 0x80000005:
            return zlib.decompress(raw)
        if t == 0x80000006:
            return bz2.decompress(raw)
        raise ValueError(f"unsupported UDIF chunk {t:#x}")

    def read(self, pos, n):
        out = bytearray()
        while n > 0:
            sec = pos // SECTOR
            i = bisect.bisect_right(self._starts, sec) - 1
            if i < 0 or sec >= self.chunks[i][0] + self.chunks[i][1]:
                take = min(n, SECTOR - pos % SECTOR)
                out += bytes(take)
            else:
                c = self.chunks[i]
                if self._last[0] != c[0]:
                    self._last = (c[0], self._chunk(c))
                a = pos - c[0] * SECTOR
                data = self._last[1][a:a + n]
                take = len(data)
                if not take:
                    raise ValueError("incomplete UDIF chunk")
                out += data
            pos += take
            n -= take
        return bytes(out)

    def hfs_offset(self):
        for name, first, _count in self.parts:
            if "Apple_HFS" in name:
                return first * SECTOR
        raise ValueError("no HFS+ partition in image")

    def close(self):
        if self._owns_f and self.f:
            self.f.close()
            self.f = None

def _pl(n, first, count, chunks, crc, buffers):
    b = bytearray(struct.pack(">4sIQQQIIQQQ", b"mish", 1, first, count, 0, buffers, n, 0, 0, 0))
    b += struct.pack(">II", 2, 32) + struct.pack(">I", crc) + bytes(124)
    b += struct.pack(">I", len(chunks))
    for t, s, c, off, ln in chunks:
        b += struct.pack(">IIQQQQ", t, 0, s, c, off, ln)
    return bytes(b)

def _hfs_layout(f, hfs_off, hfs_sectors):
    f.seek(hfs_off + 1024)
    vh = f.read(512)
    bs, total, free = struct.unpack(">III", vh[40:52])
    asz, _, _ = struct.unpack(">QII", vh[112:128])
    start = struct.unpack(">I", vh[128:132])[0]
    f.seek(hfs_off + start * bs)
    bm = f.read(asz)
    spb = bs // SECTOR
    runs, s = [], None
    for i in range(total):
        used = bm[i >> 3] & (0x80 >> (i & 7))
        if used and s is None:
            s = i
        if not used and s is not None:
            runs.append((s, i - 1))
            s = None
    if s is not None:
        runs.append((s, total - 1))
    last = total - 1
    keep = []
    for a, b in runs:
        if b == last:
            if a < last:
                keep.append((a * spb, (last - a) * spb))
            keep.append((hfs_sectors - 2, 1))
        else:
            keep.append((a * spb, (b + 1 - a) * spb))
    merged = []
    for a, c in keep:
        if merged and merged[-1][0] + merged[-1][1] == a:
            merged[-1] = (merged[-1][0], merged[-1][1] + c)
        else:
            merged.append((a, c))
    date = struct.unpack(">I", vh[20:24])[0]
    return merged, (total - free) * bs, date, bs

def write_udzo(raw_path, out_path, parts):
    with open(raw_path, "rb") as src, open(out_path, "wb") as out:
        blkx, master, comp_crc, pos, hfs_info, sums = [], b"", 0, 0, None, {}

        def emit(data):
            nonlocal pos, comp_crc
            out.write(data)
            comp_crc = zlib.crc32(data, comp_crc)
            pos += len(data)

        for idx, (name, first, count, kind) in enumerate(parts):
            keep = [(0, count)]
            if kind == "free":
                chunks, crc, digest = [(2, 0, count, pos, 0)], 0, None
            else:
                if kind == "hfs":
                    keep, nbytes, date, bs = _hfs_layout(src, first * SECTOR, count)
                    hfs_info = (nbytes, date, keep, bs)
                chunks, crc, sha, cur = [], 0, hashlib.sha256(), 0
                for a, c in keep:
                    if a > cur:
                        chunks.append((2, cur, a - cur, pos, 0))
                    done = 0
                    while done < c:
                        n = min(CHUNK, c - done)
                        src.seek((first + a + done) * SECTOR)
                        d = src.read(n * SECTOR)
                        crc = zlib.crc32(d, crc)
                        sha.update(d)
                        z = zlib.compress(d, 1)
                        if len(z) < len(d):
                            chunks.append((0x80000005, a + done, n, pos, len(z)))
                            emit(z)
                        else:
                            chunks.append((1, a + done, n, pos, len(d)))
                            emit(d)
                        done += n
                    cur = a + c
                if cur < count:
                    chunks.append((2, cur, count - cur, pos, 0))
                digest = sha.digest()
            chunks.append((0xFFFFFFFF, count, 0, pos, 0))
            blkx.append({"Attributes": "0x0050", "CFName": name,
                         "Data": _pl(idx, first, count, chunks, crc, 0 if kind == "free" else 0x808),
                         "ID": str(idx - 1), "Name": name})
            master += struct.pack(">I", crc)
            sums[idx] = digest

        n_scan, n_nsiz, n_size, num = [], [], [], 0
        for idx, (_name, _first, _count, kind) in enumerate(parts):
            if kind not in ("data", "hfs"):
                continue
            d = {"SHA-256-digest": sums[idx], "block-checksum-2": 0, "part-num": num, "version": 6}
            if kind == "hfs":
                nbytes, date, keep, bs = hfs_info
                d.update({"bytes": nbytes, "date": date - (1 << 32) if date >= 1 << 31 else date, "volume-signature": 0x4858})
                sz = bytearray(286)
                sz[0:4] = b"\x05\x00\x01\x00"
                interior = sum(keep[i + 1][0] - keep[i][0] - keep[i][1] for i in range(len(keep) - 2)) * SECTOR
                struct.pack_into("<Q", sz, 6, nbytes + max(0, interior - bs) if interior else nbytes)
                struct.pack_into("<I", sz, 274, date)
                struct.pack_into("<HH", sz, 282, 0x4858, 1)
                n_size.append({"Attributes": "0x0000", "Data": bytes(sz), "ID": str(num), "Name": ""})
            n_nsiz.append({"Attributes": "0x0000", "Data": plistlib.dumps(d), "ID": str(num), "Name": ""})
            n_scan.append({"Attributes": "0x0000", "Data": b"\x01\x00\x02\x00\x00\x00" + struct.pack("<I", 0), "ID": str(num), "Name": ""})
            num += 1

        plst = bytearray(1032)
        plst[517] = plst[519] = 1
        res = {"blkx": blkx, "cSum": n_scan, "nsiz": n_nsiz,
               "plst": [{"Attributes": "0x0050", "Data": bytes(plst), "ID": "0", "Name": ""}],
               "size": n_size}
        xml = plistlib.dumps({"resource-fork": res})
        xml_off = pos
        out.write(xml)
        k = bytearray(512)
        k[0:4] = b"koly"
        struct.pack_into(">III", k, 4, 4, 512, 1)
        struct.pack_into(">Q", k, 32, xml_off)
        struct.pack_into(">II", k, 56, 1, 1)
        k[64:80] = uuid.uuid4().bytes
        struct.pack_into(">II", k, 80, 2, 32)
        struct.pack_into(">I", k, 88, comp_crc)
        struct.pack_into(">QQ", k, 216, xml_off, len(xml))
        struct.pack_into(">II", k, 352, 2, 32)
        struct.pack_into(">I", k, 360, zlib.crc32(master))
        struct.pack_into(">IQ", k, 488, 1, parts[-1][1] + parts[-1][2])
        out.write(bytes(k))
