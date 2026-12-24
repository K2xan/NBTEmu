#!/usr/bin/env python3
"""Annotate addresses on stdin with firmware symbols: sym.py syms.txt < log"""
import sys, re, bisect
S = sorted((int(l.split()[0], 16), l.split()[2]) for l in open(sys.argv[1])); A = [s[0] for s in S]
def f(m):
    a = int(m.group(), 16); i = bisect.bisect_right(A, a) - 1
    return m.group() + ('<%s+%x>' % (S[i][1], a - A[i]) if i >= 0 and a - A[i] < 0x4000 else '')
for l in sys.stdin: sys.stdout.write(re.sub(r'\b8[01][0-9a-f]{6}\b', f, l))
