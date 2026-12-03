"""Python side of the .bct golden trace format (docs/trace_format.md).
Mirrors kernel/trace.cc exactly.  Needs the `zstandard` module."""
import struct, zstandard

HDR = struct.Struct('<4sIQIIQQ')   # magic, record_bytes, n_cycles, frame_cycles, n_frames, index_off, reserved

def pack_bits(fields, total_bits):
    """fields = [(value:int, width:int), ...] in record order -> bytes."""
    acc = 0; off = 0
    for v, w in fields:
        acc |= (v & ((1 << w) - 1)) << off; off += w
    assert off == total_bits
    return acc.to_bytes((total_bits + 7) // 8, 'little')

def unpack_bits(rec, widths):
    acc = int.from_bytes(rec, 'little'); out = []; off = 0
    for w in widths: out.append((acc >> off) & ((1 << w) - 1)); off += w
    return out

class Writer:
    def __init__(self, path, record_bytes, frame_cycles=65536, level=9):
        self.f = open(path, 'wb'); self.rb = record_bytes; self.fc = frame_cycles
        self.c = zstandard.ZstdCompressor(level=level)
        self.f.write(b'\0' * HDR.size); self.frame = bytearray(); self.prev = bytes(record_bytes)
        self.n = 0; self.in_frame = 0; self.index = []
    def append(self, rec: bytes):
        assert len(rec) == self.rb
        self.frame += rec if self.in_frame == 0 else bytes(a ^ b for a, b in zip(rec, self.prev))
        self.prev = rec; self.n += 1; self.in_frame += 1
        if self.in_frame == self.fc: self._flush()
    def _flush(self):
        if not self.in_frame: return
        comp = self.c.compress(bytes(self.frame)); off = self.f.tell(); self.f.write(comp)
        self.index.append((off, len(comp))); self.frame = bytearray(); self.in_frame = 0
    def close(self):
        self._flush(); idx = self.f.tell()
        for o, s in self.index: self.f.write(struct.pack('<QQ', o, s))
        self.f.seek(0); self.f.write(HDR.pack(b'BCT1', self.rb, self.n, self.fc, len(self.index), idx, 0)); self.f.close()

class Reader:
    def __init__(self, path):
        self.f = open(path, 'rb'); magic, self.rb, self.n, self.fc, nf, idx, _ = HDR.unpack(self.f.read(HDR.size))
        assert magic == b'BCT1'
        self.f.seek(idx); self.index = [struct.unpack('<QQ', self.f.read(16)) for _ in range(nf)]
        self.d = zstandard.ZstdDecompressor(); self.cur = None; self.cur_f = None
    def record(self, cycle):
        f = cycle // self.fc
        if f != self.cur_f:
            off, sz = self.index[f]; self.f.seek(off)
            cycles = self.n - f * self.fc if f + 1 == len(self.index) else self.fc
            raw = bytearray(self.d.decompress(self.f.read(sz), max_output_size=cycles * self.rb))
            for c in range(1, cycles):
                b = c * self.rb
                for i in range(self.rb): raw[b + i] ^= raw[b - self.rb + i]
            self.cur = bytes(raw); self.cur_f = f
        b = (cycle % self.fc) * self.rb
        return self.cur[b:b + self.rb]
