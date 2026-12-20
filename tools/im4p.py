import ctypes
import sys

LZFSE_IBOOT = 0x891
MAX_UNCOMPRESSED = 128 * 1024 * 1024
_IM4P_TAG = 0x16
_OCTET_TAG = 0x04
_SEQUENCE_TAG = 0x30
_INTEGER_TAG = 0x02
_LIB = None

def _libcompression():
    global _LIB
    if _LIB is None:
        if sys.platform != "darwin":
            raise ValueError("Image4 LZFSE requires macOS libcompression")
        try:
            lib = ctypes.CDLL("/usr/lib/libcompression.dylib")
        except OSError as error:
            raise ValueError(f"Cannot load macOS libcompression: {error}") from error
        lib.compression_encode_buffer.restype = ctypes.c_size_t
        lib.compression_encode_buffer.argtypes = [
            ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
            ctypes.c_size_t, ctypes.c_void_p, ctypes.c_uint32,
        ]
        lib.compression_decode_buffer.restype = ctypes.c_size_t
        lib.compression_decode_buffer.argtypes = [
            ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
            ctypes.c_size_t, ctypes.c_void_p, ctypes.c_uint32,
        ]
        _LIB = lib
    return _LIB

def _der_length(length):
    if length < 0x80:
        return bytes([length])
    width = (length.bit_length() + 7) // 8
    return bytes([0x80 | width]) + length.to_bytes(width, "big")

def _tlv(tag, value):
    return bytes([tag]) + _der_length(len(value)) + value

def _integer(value):
    if value < 0:
        raise ValueError("Negative DER integer")
    if value == 0:
        body = b"\x00"
    else:
        body = value.to_bytes((value.bit_length() + 7) // 8, "big")
        if body[0] & 0x80:
            body = b"\x00" + body
    return _tlv(_INTEGER_TAG, body)

def _read_tlv(data, offset):
    if offset + 2 > len(data):
        raise ValueError("Truncated Image4 DER field")
    tag, first = data[offset], data[offset + 1]
    offset += 2
    if first == 0x80:
        raise ValueError("Unsupported indefinite DER length")
    if first < 0x80:
        length = first
    else:
        width = first & 0x7F
        if width == 0 or width > 4 or offset + width > len(data):
            raise ValueError("Invalid Image4 DER length")
        if data[offset] == 0:
            raise ValueError("Non-minimal Image4 DER length")
        length = int.from_bytes(data[offset:offset + width], "big")
        if length < 0x80:
            raise ValueError("Non-minimal Image4 DER length")
        offset += width
    end = offset + length
    if end > len(data):
        raise ValueError("Truncated Image4 DER value")
    return tag, data[offset:end], end

def _ascii(value, what):
    if not isinstance(value, (bytes, bytearray)):
        raise ValueError(f"{what} must be bytes")
    try:
        return bytes(value).decode("ascii")
    except UnicodeDecodeError as error:
        raise ValueError(f"{what} is not ASCII") from error

class IM4P:

    def __init__(self, fourcc, description, payload, uncompressed_size):
        if len(fourcc) != 4:
            raise ValueError("Image4 fourcc must be four bytes")
        if not 0 < uncompressed_size <= MAX_UNCOMPRESSED:
            raise ValueError("Image4 uncompressed size is missing or out of range")
        if not payload:
            raise ValueError("Image4 payload is empty")
        self.fourcc = bytes(fourcc)
        self.description = bytes(description)
        self.payload = bytes(payload)
        self.uncompressed_size = int(uncompressed_size)

    def decompress(self):
        if self.payload[:4] != b"bvx2":
            raise ValueError("Image4 payload is not LZFSE-compressed")
        lib = _libcompression()
        buffer = ctypes.create_string_buffer(self.uncompressed_size)
        written = lib.compression_decode_buffer(
            buffer, self.uncompressed_size, self.payload, len(self.payload),
            None, LZFSE_IBOOT,
        )
        if written != self.uncompressed_size:
            raise ValueError("Image4 LZFSE payload could not be decompressed")
        return buffer.raw[:written]

    def build(self, payload=None):
        payload = self.payload if payload is None else bytes(payload)
        if not payload:
            raise ValueError("Image4 payload is empty")
        content = (
            _tlv(_IM4P_TAG, b"IM4P")
            + _tlv(_IM4P_TAG, self.fourcc)
            + _tlv(_IM4P_TAG, self.description)
            + _tlv(_OCTET_TAG, payload)
            + _tlv(_SEQUENCE_TAG, _integer(1) + _integer(self.uncompressed_size))
        )
        return _tlv(_SEQUENCE_TAG, content)

def compress(raw):
    raw = bytes(raw)
    if not 0 < len(raw) <= MAX_UNCOMPRESSED:
        raise ValueError("Refusing to compress an empty or oversized payload")
    lib = _libcompression()
    capacity = len(raw) + len(raw) // 4 + 65536
    for _ in range(4):
        buffer = ctypes.create_string_buffer(capacity)
        written = lib.compression_encode_buffer(
            buffer, capacity, raw, len(raw), None, LZFSE_IBOOT,
        )
        if written:
            result = buffer.raw[:written]
            if len(result) < 8 or result[:4] != b"bvx2":
                raise ValueError("libcompression did not return an LZFSE stream")
            return result
        capacity *= 2
    raise ValueError("Image4 LZFSE compression failed")

def parse(data):
    tag, content, end = _read_tlv(data, 0)
    if tag != _SEQUENCE_TAG or end != len(data):
        raise ValueError("Expected one Image4 DER sequence")
    offset = 0

    tag, value, offset = _read_tlv(content, offset)
    if tag != _IM4P_TAG or value != b"IM4P":
        raise ValueError("Missing IM4P magic")
    tag, value, offset = _read_tlv(content, offset)
    if tag != _IM4P_TAG:
        raise ValueError("Missing Image4 fourcc")
    fourcc = value
    _ascii(fourcc, "Image4 fourcc")
    tag, value, offset = _read_tlv(content, offset)
    if tag != _IM4P_TAG:
        raise ValueError("Missing Image4 description")
    description = value
    _ascii(description, "Image4 description")
    tag, payload, offset = _read_tlv(content, offset)
    if tag != _OCTET_TAG:
        raise ValueError("Missing Image4 payload")
    if offset >= len(content):
        raise ValueError("Image4 payload has no uncompressed size")
    tag, sequence, offset = _read_tlv(content, offset)
    if tag != _SEQUENCE_TAG or offset != len(content):
        raise ValueError("Unexpected trailing Image4 data")
    inner = 0
    tag, value, inner = _read_tlv(sequence, inner)
    if tag != _INTEGER_TAG or not value or int.from_bytes(value, "big") != 1:
        raise ValueError("Unexpected Image4 payload property")
    tag, value, inner = _read_tlv(sequence, inner)
    if tag != _INTEGER_TAG or not value or inner != len(sequence):
        raise ValueError("Missing Image4 uncompressed size")
    size = int.from_bytes(value, "big")
    return IM4P(fourcc, description, payload, size)
