#!/usr/bin/env python3
"""[G1202] sqlite-cosh.py [--check] <libsqlite3 file>: load that file with this host's loader and libm, and print

    values: <cosh(1)> <sinh(1)> <cosh(-2.5)> <sinh(710.5)>

from sqlite's own math functions. Exit 0 with the values; 2 if the loader refuses the file (its reason
printed); 3 with --check if a value is more than 4e-16 (relative) from the one measured on Ubuntu 26.04 and
in Nix; 1 on any other failure. Used on the floor (scripts/linux-floor-check.sh) and in Nix
(nix/glibc-repoint-test.nix), where LD_DEBUG=bindings shows which version of cosh and sinh the file bound.
"""
import ctypes
import math
import sys

WANT = [1.5430806348152437, 1.1752011936438014, 6.132289479663686, math.inf]
check = sys.argv[1] == '--check'
try:
    lib = ctypes.CDLL(sys.argv[-1])
except OSError as e:
    print(f'load refused: {e}')
    sys.exit(2)
db, st = ctypes.c_void_p(), ctypes.c_void_p()
lib.sqlite3_errmsg.restype = ctypes.c_char_p
lib.sqlite3_column_double.restype = ctypes.c_double
if lib.sqlite3_open(b':memory:', ctypes.byref(db)) != 0:
    sys.exit('sqlite3_open failed')
q = b'select cosh(1), sinh(1), cosh(-2.5), sinh(710.5)'
if lib.sqlite3_prepare_v2(db, q, -1, ctypes.byref(st), None) != 0:
    sys.exit(f'prepare refused: {lib.sqlite3_errmsg(db).decode()}')
if lib.sqlite3_step(st) != 100:  # SQLITE_ROW
    sys.exit(f'no row: {lib.sqlite3_errmsg(db).decode()}')
got = [lib.sqlite3_column_double(st, i) for i in range(4)]
print('values:', ' '.join(repr(v) for v in got))
if check and not all(a == b or abs(a - b) <= 4e-16 * abs(b) for a, b in zip(got, WANT)):
    print('expected:', ' '.join(repr(v) for v in WANT))
    sys.exit(3)
