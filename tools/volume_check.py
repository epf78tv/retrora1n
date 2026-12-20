import plistlib
import struct
import zlib

SECTOR = 512
MAX_INDEX = 8 << 20
MAX_RUN = 1 << 20

def _require(ok, reason):
    if not ok:
        raise ValueError("Invalid system image: " + reason)

def _runs(entry):
    table = entry["Data"]
    _require(isinstance(table, bytes) and len(table) >= 244 and table[:4] == b"mish",
             "bad partition table")
    start, sectors, base = struct.unpack_from(">QQQ", table, 8)
    count = struct.unpack_from(">I", table, 200)[0]
    _require(base == 0 and sectors and len(table) == 204 + 40 * count,
             "invalid partition dimensions")
    checksum = struct.unpack_from(">I", table, 72)[0]
    return start, sectors, checksum, struct.iter_unpack(">IIQQQQ", table[204:])

def _read_block(stream, kind, size, length):
    _require(0 < size <= MAX_RUN and 0 < length <= MAX_RUN, "invalid block size")
    raw = stream.read(length)
    _require(len(raw) == length, "short data block")
    if kind == 1:
        _require(length == size, "raw block has the wrong length")
        return raw
    _require(kind == 0x80000005, "unexpected block format")
    codec = zlib.decompressobj()
    block = codec.decompress(raw, size + 1)
    _require(len(block) == size and codec.eof and not codec.unused_data, "bad compressed block")
    return block

def _span(stream, blocks, start, size):
    result = bytearray()
    for offset, length, pos, compressed, kind in blocks:
        if offset >= start + size:
            break
        if offset + length <= start:
            continue
        stream.seek(pos)
        data = _read_block(stream, kind, length, compressed)
        result.extend(data[max(0, start-offset):start+size-offset])
    _require(len(result) == size, "incomplete startup file or catalog range")
    return result

def _startup_files(catalog):
    node_size = struct.unpack_from(">H", catalog, 32)[0]
    leaf = struct.unpack_from(">I", catalog, 24)[0]
    _require(node_size == 4096 and len(catalog) % node_size == 0, "bad catalog node size")
    wanted = {"bin": "launchctl", "sbin": "launchd"}
    directories = {}
    found = set()
    while leaf:
        _require(leaf < len(catalog) // node_size, "catalog leaf out of range")
        node = memoryview(catalog)[leaf*node_size:(leaf+1)*node_size]
        following, _, kind, _, count = struct.unpack_from(">IIbBH", node)
        table = node_size - 2 * (count + 1)
        _require(kind == -1 and (not following or following > leaf) and table >= 14,
                 "bad catalog leaf chain")
        for index in range(count):
            stop, pos = struct.unpack_from(">HH", node, -4-2*index)
            _require(14 <= pos < pos+8 <= stop <= table, "bad catalog record bounds")
            key, parent, chars = struct.unpack_from(">HIH", node, pos)
            data = pos + 2 + key
            _require(key == 6+2*chars and data+2 <= stop, "bad catalog key")
            if parent != 2 and parent not in directories:
                continue
            name = bytes(node[pos+8:data]).decode("utf-16-be")
            tag = struct.unpack_from(">H", node, data)[0]
            if parent == 2 and name in wanted:
                _require(tag == 1 and data+12 <= stop, "invalid /" + name)
                directories[struct.unpack_from(">I", node, data+8)[0]] = name
            elif parent in directories and name == wanted[directories[parent]]:
                path = "/" + directories[parent] + "/" + name
                _require(tag == 2 and data+168 <= stop and path not in found, "invalid " + path)
                found.add(path)
                yield path, struct.unpack_from(">Q8xII", node, data+88)
        leaf = following
    for folder, name in wanted.items():
        path = "/" + folder + "/" + name
        _require(path in found, "missing " + path)

def _check_startup(stream, blocks, header, total):

    length, start, count = struct.unpack_from(">Q8xII", header, 272)
    _require(0 < length == count * 4096 <= 128 << 20 and start+count <= total,
             "invalid catalog extent")
    catalog = _span(stream, blocks, start*4096, length)
    for path, (size, first, allocated) in _startup_files(catalog):
        _require(28 <= size <= allocated*4096 and first+allocated <= start,
                 "invalid extent for " + path)

        data = _span(stream, blocks, first*4096, min(size, MAX_RUN))
        magic, commands, command_bytes = struct.unpack_from("<I12xII", data)
        end = 28 + command_bytes
        _require(magic == 0xfeedface and commands and end <= len(data), "bad header in " + path)
        pos = 28
        segments = 0
        for _ in range(commands):
            _require(pos+8 <= end, "short load command in " + path)
            cmd, n = struct.unpack_from("<II", data, pos)
            _require(n >= 8 and pos+n <= end, "bad load command in " + path)
            if cmd == 1:
                _require(n >= 56, "short segment in " + path)
                offset, length = struct.unpack_from("<II", data, pos+32)
                _require(not length or offset+length <= size,
                         f"truncated {path} ({size} bytes, segment requires {offset+length})")
                segments += 1
            pos += n
        _require(segments and pos == end, "invalid load commands in " + path)

def _check(stream, size):
    _require(size >= SECTOR, "missing UDIF trailer")

    tail = min(size, MAX_INDEX + SECTOR)
    stream.seek(size - tail)
    end = stream.read(tail)
    footer = end[-SECTOR:]
    _require(footer[:4] == b"koly" and struct.unpack_from(">II", footer, 4) == (4, SECTOR),
             "missing or malformed UDIF trailer")
    offset, length = struct.unpack_from(">QQ", footer, 216)
    _require(0 < length <= MAX_INDEX and offset + length == size - SECTOR and
             offset == struct.unpack_from(">Q", footer, 32)[0], "invalid UDIF index range")
    tables = plistlib.loads(end[-SECTOR-length:-SECTOR])["resource-fork"]["blkx"]
    _require(isinstance(tables, list) and 0 < len(tables) <= 128, "invalid partition count")
    stream.seek(0)
    next_sector = 0
    master_crc = 0
    hfs_count = 0
    blocks = []
    for entry in tables:
        start, sectors, checksum, runs = _runs(entry)
        master_crc = zlib.crc32(struct.pack(">I", checksum), master_crc)
        is_hfs = "Apple_HFS" in entry["Name"]
        _require(start == next_sector, "gap or overlap between partitions")
        next_sector += sectors
        cursor = crc = 0
        header = alternate = None
        ended = False
        for kind, _, sector, count, pos, length in runs:
            _require(not ended and sector == cursor and pos == stream.tell() and
                     pos + length <= offset, "invalid block location")
            if kind == 0xffffffff:
                _require(count == length == 0 and cursor == sectors, "early partition end")
                ended = True
                continue
            _require(count and cursor + count <= sectors, "invalid sector range")
            cursor += count
            if kind == 2:
                _require(length == 0, "unexpected data in a sparse block")
                continue
            block = _read_block(stream, kind, count * SECTOR, length)
            crc = zlib.crc32(block, crc)
            if is_hfs:
                blocks.append((sector*SECTOR, len(block), pos, length, kind))
                if sector <= 2 < cursor:
                    at = (2 - sector) * SECTOR
                    header = block[at:at+SECTOR]
                if sector <= sectors - 2 < cursor:
                    at = (sectors - 2 - sector) * SECTOR
                    alternate = block[at:at+SECTOR]
        _require(ended and crc == checksum, "partition checksum or terminator mismatch")
        if is_hfs:
            hfs_count += 1

            _require(header and alternate and header[:4] == alternate[:4] == b"HX\x00\x05"
                     and header[40:48] == alternate[40:48],
                     "missing or inconsistent HFSX volume headers")
            block_size, total, free = struct.unpack_from(">III", header, 40)
            _require(block_size == 4096 and total * block_size == sectors * SECTOR and free < total,
                     "invalid HFSX dimensions")
            hfs_header = header
    _require(master_crc == struct.unpack_from(">I", footer, 360)[0], "UDIF master checksum mismatch")
    _require(hfs_count == 1 and stream.tell() == offset and
             next_sector == struct.unpack_from(">Q", footer, 492)[0], "incomplete system volume")
    _check_startup(stream, blocks, hfs_header, total)

def validate(stream, size):
    try:
        _check(stream, size)
    except (KeyError, AttributeError, IndexError, TypeError, struct.error, zlib.error,
            plistlib.InvalidFileException, OverflowError, RecursionError) as exc:
        raise ValueError("Invalid system image: malformed UDIF metadata or data") from exc
