#!/usr/bin/env python3
"""[G1202] Byte edits for nix/glibc-repoint-test.nix, which makes the files the step must refuse or the loader
must reject. 64-bit little-endian ELF only.

    glibc-repoint-test.py drop-sections <in> <out>        no section table: the loader does not need one
    glibc-repoint-test.py twice <in> <old version> <out>  libm's record for <old version> renamed GLIBC_2.44
    glibc-repoint-test.py flip-hash <orig> <edited> <out> one bit of the first byte the step changed, flipped:
                                                          the record's hash, so its name no longer matches it
"""
import struct
import sys


def load(path):
    return bytearray(open(path, 'rb').read())


def drop_sections(b):
    struct.pack_into('<Q', b, 0x28, 0)   # e_shoff
    struct.pack_into('<HH', b, 0x3c, 0, 0)  # e_shnum, e_shstrndx
    return b


def twice(b, old):
    shoff, = struct.unpack_from('<Q', b, 0x28)
    size, count = struct.unpack_from('<HH', b, 0x3a)
    sections = [struct.unpack_from('<IIQQQQIIQQ', b, shoff + i * size) for i in range(count)]
    needs = next(s for s in sections if s[1] == 0x6ffffffe)
    strings = sections[needs[6]][4]

    def text(offset):
        return bytes(b[strings + offset:b.index(0, strings + offset)]).decode()

    records, at = {}, needs[4]
    while True:
        _, n, lib, first, following = struct.unpack_from('<HHIII', b, at)
        q = at + first
        for _ in range(n):
            hash_, _, _, name, step = struct.unpack_from('<IHHII', b, q)
            if text(lib) == 'libm.so.6':
                records[text(name)] = (q, hash_, name)
            q += step
        if not following:
            break
        at += following
    new, kept = records['GLIBC_2.44'], records[old]
    struct.pack_into('<I', b, kept[0], new[1])
    struct.pack_into('<I', b, kept[0] + 8, new[2])
    return b


def flip_hash(orig, edited):
    i = next(i for i, (x, y) in enumerate(zip(orig, edited)) if x != y)
    edited[i] ^= 1
    return edited


what = sys.argv[1]
if what == 'drop-sections':
    out, result = sys.argv[3], drop_sections(load(sys.argv[2]))
elif what == 'twice':
    out, result = sys.argv[4], twice(load(sys.argv[2]), sys.argv[3])
elif what == 'flip-hash':
    out, result = sys.argv[4], flip_hash(load(sys.argv[2]), load(sys.argv[3]))
else:
    sys.exit(f'unknown edit {what}')
open(out, 'wb').write(result)
