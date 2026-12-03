"""Unpack Wii U zlib-compressed SARC archives (.arc/.oma) into folders.
Usage: python unsarc.py <file> [<file> ...]   -> writes <file>_x/<names>
"""
import os, struct, sys, zlib


def decompress(data):
    if data[:2] in (b'\x78\x9c', b'\x78\xda', b'\x78\x01'):
        return zlib.decompress(data)
    if data[4:6] in (b'\x78\x9c', b'\x78\xda'):  # 4-byte size prefix
        return zlib.decompress(data[4:])
    return data


def unsarc(data):
    if data[:4] != b'SARC':
        raise ValueError('not SARC: %r' % data[:4])
    bom = data[6:8]
    e = '>' if bom == b'\xfe\xff' else '<'
    hdr_len, _, size, data_off = struct.unpack(e + 'HHII', data[4:16])
    sfat = 0x14
    assert data[sfat:sfat + 4] == b'SFAT'
    _, count, _ = struct.unpack(e + 'HHI', data[sfat + 4:sfat + 12])
    nodes = []
    p = sfat + 12
    for _ in range(count):
        h, attr, s, en = struct.unpack(e + 'IIII', data[p:p + 16])
        nodes.append((attr, s, en))
        p += 16
    assert data[p:p + 4] == b'SFNT'
    names_off = p + 8
    out = []
    for i, (attr, s, en) in enumerate(nodes):
        if attr & 0x01000000:
            no = names_off + (attr & 0xFFFF) * 4
            name = data[no:data.index(b'\0', no)].decode('utf-8', 'replace')
        else:
            name = 'file_%d.bin' % i
        out.append((name, data[data_off + s:data_off + en]))
    return out


for path in sys.argv[1:]:
    raw = decompress(open(path, 'rb').read())
    try:
        files = unsarc(raw)
    except Exception as ex:
        print(path, 'raw', len(raw), raw[:8], ex)
        continue
    od = path + '_x'
    for name, blob in files:
        dst = os.path.join(od, *name.split('/'))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        open(dst, 'wb').write(blob)
        print('%s: %s (%d)' % (os.path.basename(path), name, len(blob)))
