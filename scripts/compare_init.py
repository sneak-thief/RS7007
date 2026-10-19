#!/usr/bin/env python3
"""Check that the LCD init written by the real OS (recorded by rs7000_boot --trace)
matches the sequence decoded by hand (data/rs7000_init.trace), up to the first MWRITE.

usage: compare_init.py boot.trace data/rs7000_init.trace
"""
import sys

def tokens(path):
    out = []
    for line in open(path):
        line = line.split('#')[0].split()
        if not line or line[0] in ('T', 'S'):
            continue
        kind = line[0]
        if kind == 'F':
            out.append(('F', line[1], line[2]))
            continue
        for b in line[1:]:
            out.append((kind, b.upper()))
    return out

def until_mwrite(toks):
    res = []
    for i, t in enumerate(toks):
        res.append(t)
        if t == ('C', '42'):
            break
    return res

fw = until_mwrite(tokens(sys.argv[1]))
gold = until_mwrite(tokens(sys.argv[2]))
print(f"firmware: {len(fw)} bytes before first MWRITE, hand-decoded: {len(gold)}")
if fw == gold:
    print("MATCH: the OS-driven sequence equals the hand-decoded init")
    sys.exit(0)
for i, (a, b) in enumerate(zip(fw, gold)):
    if a != b:
        print("first difference at index", i, a, b)
        break
sys.exit(1)
