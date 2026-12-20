import struct
import time
import unicodedata

BS = 4096
NODE = 4096
EPOCH = 2082844800
MAXNAME = 255

def hfs_time(t):
    return max(0, min(int(t) + EPOCH, 0xFFFFFFFF))

def nfd(s):
    return unicodedata.normalize("NFD", s)

def key_of(parent, name):
    u = name.encode("utf-16-be")
    body = struct.pack(">IH", parent, len(u) // 2) + u
    return struct.pack(">H", len(body)) + body

def sort_key(parent, name):
    return (parent, name.encode("utf-16-be"))

class Node:
    __slots__ = ("kind", "name", "parent", "mode", "uid", "gid", "mtime", "size", "src", "target", "cnid", "children", "start", "blocks")

    def __init__(self, kind, name, parent, mode, uid, gid, mtime):
        self.kind, self.name, self.parent = kind, name, parent
        self.mode, self.uid, self.gid, self.mtime = mode, uid, gid, mtime
        self.size, self.src, self.target = 0, None, None
        self.children = {} if kind == "d" else None
        self.cnid = 0
        self.start = self.blocks = 0

class HfsWriter:
    def __init__(self, f, offset, size_bytes, vol_name="Skeuse"):
        self.f, self.off = f, offset
        self.total = size_bytes // BS
        self.vol_name = vol_name
        self.root = Node("d", "", 1, 0o40755, 0, 0, time.time())
        self.root.cnid = 2
        self.next_cnid = 16
        self.files = []

    def _dir(self, path):
        n = self.root
        for part in [p for p in path.split("/") if p]:
            part = nfd(part)
            c = n.children.get(part)
            if c is None:
                c = Node("d", part, n.cnid, 0o40755, 0, 0, n.mtime)
                self._new(c, n)
            n = c
        return n

    def _new(self, c, parent):
        c.cnid = self.next_cnid
        self.next_cnid += 1
        parent.children[c.name] = c

    def add(self, path, kind, mode, uid, gid, mtime, size=0, src=None, target=None):
        parent, _, name = path.rstrip("/").rpartition("/")
        if not name:
            r = self.root
            r.mode, r.uid, r.gid, r.mtime = mode, uid, gid, mtime
            return
        name = nfd(name)
        if len(name) > MAXNAME:
            raise ValueError("name too long: " + path)
        p = self._dir(parent)
        old = p.children.get(name)
        if kind == "d" and old is not None and old.kind == "d":
            old.mode, old.uid, old.gid, old.mtime = mode, uid, gid, mtime
            return
        n = Node(kind, name, p.cnid, mode, uid, gid, mtime)
        if old is not None:
            n.cnid = old.cnid
            p.children[name] = n
            if old in self.files:
                self.files.remove(old)
        else:
            self._new(n, p)
        n.size, n.src, n.target = size, src, target
        if kind == "l":
            n.size = len(target.encode())
        if kind in ("f", "l"):
            self.files.append(n)

    def finish(self, create_time=None):
        bs = BS
        bitmap_blocks = (self.total + bs * 8 - 1) // (bs * 8)
        ext_start = 1 + bitmap_blocks
        data_start = ext_start + 1
        pos = data_start
        for n in self.files:
            blocks = (n.size + bs - 1) // bs
            n.start, n.blocks = pos, blocks
            pos += blocks

        recs = self._catalog_records()
        cat_nodes, cat_info = self._build_btree(recs)
        cat_blocks = len(cat_nodes) * NODE // bs
        cat_start = pos
        pos += cat_blocks
        if pos + 1 > self.total:
            raise SystemExit("the files do not fit the %d MiB partition" % (self.total * bs >> 20))

        for n in self.files:
            self._write_file(n)
        self._write(cat_start * bs, b"".join(cat_nodes))

        self._write(ext_start * bs, self._empty_tree_header())

        used = pos
        bm = bytearray(bitmap_blocks * bs)
        full, rem = divmod(used, 8)
        bm[:full] = b"\xff" * full
        if rem:
            bm[full] = (0xFF << (8 - rem)) & 0xFF
        last = self.total - 1
        bm[last // 8] |= 0x80 >> (last % 8)
        self._write(bs, bytes(bm))

        files = sum(1 for _ in self._iter(self.root) if _.kind != "d")
        folders = sum(1 for _ in self._iter(self.root) if _.kind == "d")
        vh = self._volume_header(bitmap_blocks, ext_start, cat_start, cat_blocks, pos, files, folders, create_time or time.time())
        self._write(1024, vh)
        self._write(self.total * bs - 1024, vh)
        return {"files": files, "folders": folders, "used_blocks": pos}

    def _iter(self, d):
        for c in d.children.values():
            yield c
            if c.kind == "d":
                yield from self._iter(c)

    def _write(self, pos, data):
        self.f.seek(self.off + pos)
        self.f.write(data)

    def _write_file(self, n):
        if n.kind == "l":
            self._write(n.start * BS, n.target.encode())
            return
        if not n.size:
            return
        with n.src() as fh:
            self.f.seek(self.off + n.start * BS)
            left = n.size
            while left:
                b = fh.read(min(left, 1 << 22))
                if not b:
                    raise IOError("short read: " + n.name)
                self.f.write(b)
                left -= len(b)

    def _catalog_records(self):
        v = self.vol_name
        recs = [(sort_key(2, ""), key_of(2, ""), self._thread(3, 1, v)),
                (sort_key(1, v), key_of(1, v), self._folder(self.root, len(self.root.children)))]
        for n in self._iter(self.root):
            kind = 3 if n.kind == "d" else 4
            rec = self._folder(n, len(n.children)) if n.kind == "d" else self._file(n)
            recs.append((sort_key(n.parent, n.name), key_of(n.parent, n.name), rec))
            recs.append((sort_key(n.cnid, ""), key_of(n.cnid, ""), self._thread(kind, n.parent, n.name)))
        recs.sort(key=lambda r: r[0])
        return recs

    @staticmethod
    def _thread(kind, parent, name):
        u = name.encode("utf-16-be")
        return struct.pack(">hhIH", kind, 0, parent, len(u) // 2) + u

    @staticmethod
    def _bsd(n, special=0):
        return struct.pack(">IIBBHI", n.uid, n.gid, 0, 0, n.mode & 0xFFFF, special)

    def _folder(self, n, valence):
        t = hfs_time(n.mtime)
        subdirs = sum(1 for c in n.children.values() if c.kind == "d")
        return (struct.pack(">hHII", 1, 0x10, valence, n.cnid) + struct.pack(">IIIII", t, t, t, t, 0) + self._bsd(n)
                + bytes(16) + bytes(16) + struct.pack(">II", 0, subdirs))

    def _file(self, n):
        t = hfs_time(n.mtime)
        data = bytes(80)
        if n.blocks:
            data = struct.pack(">QII", n.size, 0, n.blocks) + struct.pack(">II", n.start, n.blocks) + bytes(56)
        return (struct.pack(">hHII", 2, 0x0002, 0, n.cnid) + struct.pack(">IIIII", t, t, t, t, 0) + self._bsd(n)
                + bytes(16) + bytes(16) + struct.pack(">II", 0, 0) + data + bytes(80))

    @staticmethod
    def _empty_tree_header():
        node = bytearray(NODE)
        struct.pack_into(">IIbBHH", node, 0, 0, 0, 1, 0, 3, 0)
        struct.pack_into(">HIIIIHHIIHIBBI", node, 14, 0, 0, 0, 0, 0, NODE, 10, 1, 0, 0, NODE, 0, 0, 0x2)
        node[248] = 0x80
        offs = [14, 120, 248, NODE - 8]
        for i, o in enumerate(offs):
            struct.pack_into(">H", node, NODE - 2 * (i + 1), o)
        return bytes(node)

    def _build_btree(self, recs):
        leaf_nodes = []
        cur, used = [], 14 + 2

        def flush_leaf():
            nonlocal cur, used
            if cur:
                leaf_nodes.append(cur)
            cur, used = [], 14 + 2

        for sk, kb, rb in recs:
            body = kb + (b"\0" if len(kb) & 1 else b"") + rb
            if len(body) & 1:
                body += b"\0"
            need = len(body) + 2
            if used + need > NODE:
                flush_leaf()
            cur.append((kb, body))
            used += need
        flush_leaf()
        levels = [leaf_nodes]

        while len(levels[-1]) > 1:
            cur_level, out, items, used = levels[-1], [], [], 14 + 2
            for g in cur_level:
                kb = g[0][0]
                ptr = kb + (b"\0" if len(kb) & 1 else b"")
                ent = (kb, ptr + b"PTR\0")
                need = len(ent[1]) + 2
                if used + need > NODE:
                    out.append(items)
                    items, used = [], 14 + 2
                items.append(ent)
                used += need
            out.append(items)
            levels.append(out)
        number, starts = 1, []
        for lv in levels:
            starts.append(number)
            number += len(lv)
        total_nodes = number
        nodes = [None] * total_nodes
        depth = len(levels)
        for li, lv in enumerate(levels):
            child_idx = 0
            for ni, items in enumerate(lv):
                idx = starts[li] + ni
                node = bytearray(NODE)
                kind = 0xFF if li == 0 else 0
                offs, p = [], 14
                for kb, body in items:
                    if li > 0:
                        body = body[:-4] + struct.pack(">I", starts[li - 1] + child_idx)
                        child_idx += 1
                    node[p:p + len(body)] = body
                    offs.append(p)
                    p += len(body)
                offs.append(p)
                fl = starts[li] + ni + 1 if ni + 1 < len(lv) else 0
                bl = starts[li] + ni - 1 if ni > 0 else 0
                struct.pack_into(">IIbBHH", node, 0, fl, bl, -1 if li == 0 else 0, li + 1, len(items), 0)
                for i, o in enumerate(offs):
                    struct.pack_into(">H", node, NODE - 2 * (i + 1), o)
                nodes[idx] = bytes(node)

        root = starts[-1]
        first_leaf, last_leaf = starts[0], starts[0] + len(levels[0]) - 1
        hdr = bytearray(NODE)
        struct.pack_into(">IIbBHH", hdr, 0, 0, 0, 1, 0, 3, 0)
        struct.pack_into(">HIIIIHHIIHIBBI", hdr, 14, depth, root, len(recs), first_leaf, last_leaf, NODE, 516,
                         total_nodes, 0, 0, NODE * 8, 0, 0xBC, 0x6)
        if total_nodes > (NODE - 8 - 248) * 8:
            raise SystemExit("catalog too large for a single map node")
        for i in range(total_nodes):
            hdr[248 + i // 8] |= 0x80 >> (i % 8)
        for i, o in enumerate([14, 120, 248, NODE - 8]):
            struct.pack_into(">H", hdr, NODE - 2 * (i + 1), o)
        nodes[0] = bytes(hdr)
        return nodes, {"depth": depth, "nodes": total_nodes}

    def _volume_header(self, bitmap_blocks, ext_start, cat_start, cat_blocks, next_alloc, files, folders, ctime):
        t = hfs_time(ctime)
        vh = bytearray(512)
        vh[0:2] = b"HX"
        struct.pack_into(">HIII", vh, 2, 5, 0x100, 0x31302E30, 0)
        struct.pack_into(">IIII", vh, 16, t, t, 0, t)
        struct.pack_into(">IIIIIII", vh, 32, files, folders, BS, self.total, self.total - next_alloc - 1, next_alloc, 0)
        struct.pack_into(">II", vh, 56, BS * 256, BS * 256)
        struct.pack_into(">II", vh, 64, self.next_cnid, 1)
        struct.pack_into(">Q", vh, 72, 1)

        def fork(off, size, start, blocks):
            struct.pack_into(">QII", vh, off, size, 0, blocks)
            struct.pack_into(">II", vh, off + 16, start, blocks)

        fork(112, bitmap_blocks * BS, 1, bitmap_blocks)
        fork(192, NODE, ext_start, 1)
        fork(272, cat_blocks * BS, cat_start, cat_blocks)
        return bytes(vh)
