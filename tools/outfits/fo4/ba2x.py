#!/usr/bin/env python3
"""ba2x.py <file.ba2> <out dir> [list]: Fallout 4 BA2 (BTDX) extractor - GNRL (general files, zlib) and DX10 (textures:
chunks re-assembled with a DDS header). Reads only; writes under <out dir> (paths sanitized)."""
import os, struct, sys, zlib

src, out = sys.argv[1], sys.argv[2]
listing = len(sys.argv) > 3 and sys.argv[3] == 'list'
f = open(src, 'rb')
magic, ver, kind, count, names_off = struct.unpack('<4sI4sIQ', f.read(24))
assert magic == b'BTDX', 'not a BA2'
kind = kind.decode()
entries = []
if kind == 'GNRL':
    for _ in range(count):
        h, ext, d, fl, off, packed, size, pad = struct.unpack('<I4sIIQIII', f.read(36))
        entries.append(('g', off, packed, size))
elif kind == 'DX10':
    for _ in range(count):
        h, ext, d, unk, nchunks, chsize, height, width, mips, fmt, unk2 = struct.unpack('<I4sIBBHHHBBH', f.read(24))
        chunks = []
        for _ in range(nchunks):
            off, packed, size, m0, m1, pad = struct.unpack('<QIIHHI', f.read(24))
            chunks.append((off, packed, size, m0, m1))
        entries.append(('t', width, height, mips, fmt, chunks))
else:
    raise SystemExit('unknown BA2 kind ' + kind)
f.seek(names_off)
names = []
for _ in range(count):
    n = struct.unpack('<H', f.read(2))[0]
    names.append(f.read(n).decode('utf-8', 'replace').replace('\\', '/'))


def safe(p):
    parts = [x for x in p.split('/') if x not in ('', '.', '..')]
    return os.path.join(out, *parts)


def dds_header(w, h, mips, fmt):  # (DX10 extended header: DXGI format as stored)
    hdr = struct.pack('<4sIIIIIII', b'DDS ', 124, 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | 0x80000, h, w, 0, 0, mips)
    hdr += b'\0' * 44
    hdr += struct.pack('<II4sIIIII', 32, 0x4, b'DX10', 0, 0, 0, 0, 0)
    hdr += struct.pack('<IIIII', 0x1000 | 0x400000 | 0x8, 0, 0, 0, 0)
    hdr += struct.pack('<IIIII', fmt, 3, 0, 1, 0)
    return hdr


for name, e in zip(names, entries):
    if listing:
        print(name, e[:5] if e[0] == 't' else e[3]); continue
    p = safe(name)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    if e[0] == 'g':
        _, off, packed, size = e
        f.seek(off); data = f.read(packed if packed else size)
        if packed: data = zlib.decompress(data)
    else:
        _, w, h, mips, fmt, chunks = e
        data = dds_header(w, h, mips, fmt)
        for off, packed, size, m0, m1 in chunks:
            f.seek(off); c = f.read(packed if packed else size)
            data += zlib.decompress(c) if packed else c
    open(p, 'wb').write(data)
print('%d files (%s) -> %s' % (count, kind, out))
