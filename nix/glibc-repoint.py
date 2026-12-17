#!/usr/bin/env python3
"""[G1202] The Linux floor, Ubuntu 26.04 (glibc 2.43): one version record, changed in the finished file.

    glibc-repoint.py <library> [<output>]     (no output: only say what would change)

Basecamp is built on nixpkgs 26.11, whose glibc (2.44) gives the version GLIBC_2.44 to cosh and sinh and to
nothing else. libm keeps the older ones beside them: GLIBC_2.2.5 on x86-64, GLIBC_2.17 on aarch64. Ubuntu
26.04's libm has only those. A library lists the versions it asks of libm.so.6; if it asks for GLIBC_2.44,
and only for cosh and sinh, this makes that one record name the older version: its ELF hash and its name
offset, which point at the string of the record the file already has for that version. Nothing else in the
file changes, so what ships is what Nix's tests ran. It refuses the file in every other case.

Whether a file asks for versions is read where the loader reads it, from the dynamic section (PT_DYNAMIC),
and the tables edited must be the ones the dynamic section names. Run by nix/glibc-repoint.nix over every ELF
file of a bundle; tested by nix/glibc-repoint-test.nix.
"""
import struct
import sys

NEW, ALLOWED = 'GLIBC_2.44', {'cosh', 'sinh'}
OLD = {0x3e: 'GLIBC_2.2.5', 0xb7: 'GLIBC_2.17'}  # x86-64, aarch64
DYNSYM, VERNEED, VERSYM = 11, 0x6ffffffe, 0x6fffffff


def refuse(why):
    sys.exit(f'{sys.argv[1]}: refused: {why}')


def elf_hash(name):
    h = 0
    for c in name.encode():
        h = (h << 4) + c
        g = h & 0xf0000000
        h = (h ^ (g >> 24)) & ~g & 0xffffffff
    return h


b = bytearray(open(sys.argv[1], 'rb').read())
if b[:6] != b'\x7fELF\x02\x01':
    refuse('not a 64-bit little-endian ELF file')
old = OLD.get(struct.unpack_from('<H', b, 18)[0]) or refuse('not x86-64 or aarch64')
shoff, = struct.unpack_from('<Q', b, 0x28)
size, count = struct.unpack_from('<HH', b, 0x3a)
sections = [struct.unpack_from('<IIQQQQIIQQ', b, shoff + i * size) for i in range(count)]
by_type = {s[1]: s for s in sections}
dynamic = {}  # the loader's own view: the tags of PT_DYNAMIC, not the section table
phoff, = struct.unpack_from('<Q', b, 0x20)
phsize, phcount = struct.unpack_from('<HH', b, 0x36)
for i in range(phcount):
    kind, _, offset, _, _, length = struct.unpack_from('<IIQQQQ', b, phoff + i * phsize)
    if kind == 2:
        for at in range(offset, offset + length, 16):
            tag, value = struct.unpack_from('<QQ', b, at)
            if tag == 0:
                break
            dynamic[tag] = value
if VERNEED not in dynamic:  # the tag has the section type's number
    print(f'{sys.argv[1]}: asks for no symbol versions')
    sys.exit(0)
if not {DYNSYM, VERNEED, VERSYM} <= by_type.keys():
    refuse('the loader reads version needs here that the section table does not show')
symbols, needs, versions = by_type[DYNSYM], by_type[VERNEED], by_type[VERSYM]
strings = sections[symbols[6]][4]
if sections[needs[6]][4] != strings:
    refuse('two string tables')
# The tables edited must be the ones the loader reads: DT_VERNEED, DT_VERSYM, DT_SYMTAB, DT_STRTAB.
here = [needs[3], versions[3], symbols[3], sections[symbols[6]][3]]
if here != [dynamic.get(tag) for tag in (VERNEED, 0x6ffffff0, 6, 5)]:
    refuse('the section table and the dynamic section name different tables')


def text(offset):
    return bytes(b[strings + offset:b.index(0, strings + offset)]).decode()


records, at = [], needs[4]  # libm's: (file offset, index, name offset, name)
while True:
    _, n, lib, first, following = struct.unpack_from('<HHIII', b, at)
    q = at + first
    for _ in range(n):
        _, _, index, name, step = struct.unpack_from('<IHHII', b, q)
        if text(lib) == 'libm.so.6':
            records.append((q, index, name, text(name)))
        q += step
    if not following:
        break
    at += following

new, kept = ([r for r in records if r[3] == v] for v in (NEW, old))
if not new:
    print(f'{sys.argv[1]}: asks nothing of libm at {NEW}')
    sys.exit(0)
if len(new) != 1 or len(kept) != 1:
    refuse(f'{len(new)} records for {NEW}, {len(kept)} for {old}')
users = {text(struct.unpack_from('<I', b, symbols[4] + 24 * i)[0]) for i in range(symbols[5] // 24)
         if struct.unpack_from('<H', b, versions[4] + 2 * i)[0] & 0x7fff == new[0][1]}
if not users or not users <= ALLOWED:
    refuse(f'{NEW} is asked for {sorted(users)}')
struct.pack_into('<I', b, new[0][0], elf_hash(old))
struct.pack_into('<I', b, new[0][0] + 8, kept[0][2])
if len(sys.argv) > 2:
    open(sys.argv[2], 'wb').write(b)
print(f'{sys.argv[1]}: {", ".join(sorted(users))}: {NEW} -> {old}')
