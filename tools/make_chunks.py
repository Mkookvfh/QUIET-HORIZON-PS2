import struct
from pathlib import Path

# 4x4 grid; each record: int count, four (float x, float z, int type).
# Little-endian, matching the PS2 EE. Types: 1 tree, 2 stone.
records = [[[] for z in range(4)] for x in range(4)]
def add(x, z, kind):
    cx, cz = int((x + 12) // 6), int((z + 12) // 6)
    records[cx][cz].append((x, z, kind))
for i in range(-4, 5):
    add(-5, i * 2.5, 1)
    add(5, i * 2.5, 1)
add(0, -8, 2)
out = bytearray()
for cz in range(4):
    for cx in range(4):
        items = records[cx][cz]
        assert len(items) <= 4
        out += struct.pack('<i', len(items))
        for x, z, kind in items + [(0, 0, 0)] * (4 - len(items)):
            out += struct.pack('<ffi', x, z, kind)
Path('CHUNKS.BIN').write_bytes(out)
