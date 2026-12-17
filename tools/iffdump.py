"""List the chunks in a Sims 1 IFF file (read-only)."""
import struct, sys

def chunks(data):
    off = 64
    while off + 76 <= len(data):
        typ = data[off:off + 4].decode('latin-1')
        size, cid, flags = struct.unpack_from('>IHH', data, off + 4)
        label = data[off + 12:off + 76].split(b'\0')[0].decode('latin-1')
        yield typ, cid, flags, label, data[off + 76:off + size]
        if size < 76:
            break
        off += size

if __name__ == '__main__':
    data = open(sys.argv[1], 'rb').read()
    want = sys.argv[2] if len(sys.argv) > 2 else None
    for typ, cid, flags, label, body in chunks(data):
        if want and typ != want:
            continue
        print('%s id=%d flags=%04x size=%d label=%r' % (typ, cid, flags, len(body), label))
        if want:
            print('  ' + body[:96].hex(' '))
