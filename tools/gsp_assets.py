"""Small GSP 1.0 container editor for offline asset tools; preserves unrelated blocks."""
from __future__ import annotations

import struct
import zlib
from pathlib import Path

HEADER = struct.Struct('<4sHHIIQI36x')
DIRECTORY = struct.Struct('<4sHHQQ8x')
TEXTURE = struct.Struct('<IIIBBBBfIII')
BLOBS = {b'TEXD', b'VBUF', b'IBUF'}


class Scene:
    def __init__(self, data: bytes):
        if len(data) < 64:
            raise ValueError('truncated GSP header')
        magic, major, minor, count, self.flags, size, crc = HEADER.unpack_from(data)
        if (magic, major, minor) != (b'GSP0', 1, 0) or size != len(data) or self.flags & ~1:
            raise ValueError('expected a GSP 1.0 file')
        if 64 + count * 32 > size or (self.flags & 1 and zlib.crc32(data[64:]) != crc):
            raise ValueError('invalid GSP directory or CRC')
        if not self.flags & 1 and crc:
            raise ValueError('CRC without its header flag')
        self.blocks: dict[bytes, tuple[int, int, bytes]] = {}
        spans = [(0, 64 + count*32)]
        for i in range(count):
            tag, version, flags, at, n = DIRECTORY.unpack_from(data, 64 + i*32)
            if tag in self.blocks or at % (64 if tag in BLOBS else 16) or at+n > size:
                raise ValueError('invalid GSP block')
            self.blocks[tag] = version, flags, data[at:at+n]
            if n:
                spans.append((at, at+n))
        spans.sort()
        if any(a[1] > b[0] for a, b in zip(spans, spans[1:])):
            raise ValueError('overlapping GSP blocks')

    @classmethod
    def read(cls, path: str | Path) -> 'Scene':
        return cls(Path(path).read_bytes())

    def table(self, tag: bytes, minimum: int) -> tuple[list[bytes], int]:
        if tag not in self.blocks:
            return [], minimum
        version, _, body = self.blocks[tag]
        if version != 1 or len(body) < 8:
            raise ValueError(f'{tag!r}: unsupported table')
        n, stride = struct.unpack_from('<II', body)
        if stride < minimum or 8 + n*stride > len(body):
            raise ValueError(f'{tag!r}: invalid rows')
        return [body[8+i*stride:8+(i+1)*stride] for i in range(n)], stride

    def set(self, tag: bytes, data: bytes) -> None:
        old = self.blocks.get(tag)
        if old and old[0] != 1:
            raise ValueError(f'{tag!r}: cannot replace unknown block version')
        self.blocks[tag] = 1, old[1] if old else 0, data

    def set_table(self, tag: bytes, rows: list[bytes], stride: int) -> None:
        if any(len(r) != stride for r in rows):
            raise ValueError('inconsistent table row size')
        self.set(tag, struct.pack('<II', len(rows), stride) + b''.join(rows))

    def bytes(self) -> bytes:
        out = bytearray(64 + len(self.blocks)*32)
        for i, (tag, (version, flags, body)) in enumerate(self.blocks.items()):
            alignment = 64 if tag in BLOBS else 16
            out.extend(bytes(-len(out) % alignment))
            at = len(out)
            out.extend(body)
            DIRECTORY.pack_into(out, 64+i*32, tag, version, flags, at, len(body))
        HEADER.pack_into(out, 0, b'GSP0', 1, 0, len(self.blocks), self.flags, len(out),
                         zlib.crc32(out[64:]) if self.flags & 1 else 0)
        return bytes(out)

    def write(self, path: str | Path) -> None:
        Path(path).write_bytes(self.bytes())
