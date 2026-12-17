import struct, sys

d = open(sys.argv[1], 'rb').read()


def u32(o):
    return struct.unpack_from('<I', d, o)[0]


def cstr(o, n=32):
    return d[o:o + n].split(b'\0')[0].decode('latin1')


notes = {}
e_phoff = u32(28)
e_phentsize, e_phnum = struct.unpack_from('<HH', d, 42)
for i in range(e_phnum):
    p_type, p_offset, _, _, p_filesz = struct.unpack_from('<5I', d, e_phoff + i * e_phentsize)
    if p_type != 4:
        continue
    pos, end = p_offset, min(p_offset + p_filesz, len(d))
    while pos + 12 <= end:
        namesz, descsz, ntype = struct.unpack_from('<3I', d, pos)
        name = d[pos + 12:pos + 12 + namesz].rstrip(b'\0').decode('latin1')
        off = pos + 12 + ((namesz + 3) & ~3)
        notes[name] = (off, descsz)
        pos = off + ((descsz + 3) & ~3)

off, size = notes['THREAD_INFO']
n = u32(off + 4)
p = off + 8
print('threads', n)
for _ in range(n):
    sz = u32(p)
    uid = u32(p + 4)
    name = cstr(p + 8)
    stop = u32(p + 0x74)
    pc = u32(p + 0x9c)
    print(f'  uid {uid:#x} {name!r:34} stop {stop:#x} pc {pc:#x}')
    p += sz

off, size = notes['THREAD_REG_INFO']
n = u32(off + 4)
p = off + 8
for _ in range(n):
    sz = u32(p)
    tid = u32(p + 4)
    regs = struct.unpack_from('<16I', d, p + 8)
    print(f'  regs {tid:#x}: pc {regs[15]:#x} lr {regs[14]:#x} sp {regs[13]:#x}')
    p += sz

off, size = notes['MODULE_INFO']
n = u32(off + 4)
p = off + 8
for _ in range(n):
    sz = u32(p)
    name = cstr(p + 0x24, 28)
    # segments: print first few words after the name for base addresses
    words = struct.unpack_from('<%dI' % min(40, (sz) // 4), d, p)
    segs = [hex(w) for w in words if 0x80000000 <= w < 0xa0000000 or 0x81000000 <= w < 0x82000000]
    print(f'  module {name!r}: {segs[:6]}')
    p += sz
