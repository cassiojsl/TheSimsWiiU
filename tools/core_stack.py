import struct, sys, subprocess

core, elf, addr2line = sys.argv[1], sys.argv[2], sys.argv[3]
d = open(core, 'rb').read()


def u32(o):
    return struct.unpack_from('<I', d, o)[0]


notes = {}
e_phoff = u32(28)
e_phentsize, e_phnum = struct.unpack_from('<HH', d, 42)
segs = []
for i in range(e_phnum):
    p_type, p_offset, p_vaddr, _, p_filesz = struct.unpack_from('<5I', d, e_phoff + i * e_phentsize)
    if p_type == 1:
        segs.append((p_vaddr, p_offset, p_filesz))
    if p_type != 4:
        continue
    pos, end = p_offset, min(p_offset + p_filesz, len(d))
    while pos + 12 <= end:
        namesz, descsz, ntype = struct.unpack_from('<3I', d, pos)
        name = d[pos + 12:pos + 12 + namesz].rstrip(b'\0').decode('latin1')
        off = pos + 12 + ((namesz + 3) & ~3)
        notes[name] = (off, descsz)
        pos = off + ((descsz + 3) & ~3)

moff, msize = notes['MODULE_INFO']
blk = d[moff:moff + msize]
i = blk.find(b'viewer\0')
base, size = struct.unpack_from('<II', blk, i + 0x34)
print(f'viewer text at {base:#x}, {size:#x} bytes')
link = 0x81000000

off, _ = notes['THREAD_REG_INFO']
n = u32(off + 4)
p = off + 8
sz = u32(p)
if len(sys.argv) > 4:   # a thread's uid (hex) instead of the first (faulting) one
    want = int(sys.argv[4], 16)
    for _ in range(n):
        if u32(p + 4) == want:
            break
        p += u32(p)
    sz = u32(p)
regs = struct.unpack_from('<16I', d, p + 8)
pc, lr, sp = regs[15], regs[14], regs[13]
addrs = [pc, lr]
for va, fo, fs in segs:
    if va <= sp < va + fs:
        o = fo + (sp - va)
        for k in range(0, 8192, 4):
            if o + k + 4 > fo + fs:
                break
            w = u32(o + k)
            if base <= w < base + size and w & 1:
                addrs.append(w)
seen = []
for a in addrs:
    la = (a & ~1) - base + link
    if la in seen:
        continue
    seen.append(la)
out = subprocess.run([addr2line, '-f', '-C', '-e', elf] + [hex(a) for a in seen], capture_output=True, text=True).stdout.split('\n')
for k, a in enumerate(seen[:60]):
    fn = out[2 * k] if 2 * k < len(out) else '?'
    print(f'{a:#x} {fn[:120]}')
