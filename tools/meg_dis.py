#!/usr/bin/env python3
"""Disassemble the SWP30's effects DSP (MEG) program from an rs7000_boot --swp-dump-meg file.

  python3 tools/meg_dis.py DUMP.txt [FROM TO]      steps FROM..TO-1 in hex (default the whole 0x000-0x17f)

One line per step: the 64-bit instruction word, its constant, and what it does in the notation of the core's
notes (third_party/s-mu2000/src/mame/sound/swp30.cpp, "Instructions"): p is the 27.15 accumulator, #c the step's
constant as a fraction, r/m the 24-bit register files, t the multiplier registers ("p@-2": p two steps before).
Register writes land three steps later and memory reads two steps later, as the core's step() has it.
sat / clip0 / absmax are saturation modes 1-3. "[low n]" shows bits 3-0 and "[bit 38]" bit 38, the bits whose
meaning is still unknown. The field positions are decode_program()'s; docs/MULTI_COMP.md uses this on MULTI COMP.
The dump holds the OS's program words (Yamaha's): keep dumps and listings out of the repository.
"""
import sys

def B(v, s, n=1): return (v >> s) & ((1 << n) - 1)

def load(path):
    prg, const, off, lfo, mp = {}, {}, {}, {}, {}
    for ln in open(path):
        f = ln.split()
        if not f: continue
        if f[0] == 'prg': prg[int(f[1], 16)] = int(f[2], 16); const[int(f[1], 16)] = int(f[3], 16)
        elif f[0] == 'off': off[int(f[1], 16)] = int(f[2], 16)
        elif f[0] == 'lfo': lfo[int(f[1], 16)] = int(f[2], 16)
        elif f[0] == 'map': mp[int(f[1], 16)] = int(f[2], 16)
    return prg, const, off, lfo, mp

def s16(c): return c - 0x10000 if c & 0x8000 else c

def dis(pc, op, c, off):
    if op == 0: return 'nop'
    if B(op, 0x3f):
        cond = B(op, 0x18, 8); tgt = (pc & ~0xff) | B(op, 0x10, 8)
        cs = 'always' if not B(cond, 3) else ('n' if B(cond, 2) else '!n') + ('|z' if B(cond, 1) else '')
        s = f'skip to {tgt:03x} if {cs}'
        if B(op, 0x3b): s += f'; t{B(op,0x38,3)} = ' + ('p@-2' if B(op, 0x3c) else f'#{c:04x}')
        return s
    sm, sr = B(op, 4, 6), B(op, 0x0b, 7)
    dm, dr = B(op, 0x27, 6), B(op, 0x30, 7)
    t = B(op, 0x38, 3)
    mmode, m1t, asel, rop, sh, cl = B(op, 0x16, 2), B(op, 0x14, 2), B(op, 0x18, 2), B(op, 0x1a, 2), B(op, 0x1c, 2), B(op, 0x1e, 2)
    m1 = ['#%04x(%+.4f)' % (c, s16(c) / 32768), f't{t}', f'(n?t{t}:#{c:04x})', 'm1t3?'][m1t]
    if B(op, 0x13): m1 = 'exp(' + m1 + ')'
    m2 = f'm{sm:02x}' if B(op, 0x12) else f'r{sr:02x}'
    parts = []
    if mmode or sh or cl or rop:
        M = ['0', f'{m1}<<23', f'{m1}*{m2}', f'{m2}<<15'][mmode]
        A = ['p', f'r{sr:02x}' if sr else 'p>>15', f'm{sm:02x}' if sm else 'p>>15', '0'][asel]
        if A == '0' and rop in (0, 1, 2): expr = M
        elif M == '0' and rop == 0: expr = A
        elif M == '0' and rop == 1: expr = f'-{A}'
        elif M == '0' and rop == 2: expr = f'|{A}|'
        else: expr = {0: f'{M} + {A}', 1: f'{M} - {A}', 2: f'{M} + |{A}|', 3: f'{M} & {A}'}[rop]
        if sh: expr = f'({expr})<<{4 if sh == 3 else sh}'
        if cl: expr = ['', 'sat(', 'clip0(', 'absmax('][cl] + expr + ')'
        parts.append('p = ' + expr)
        if B(op, 0x20): parts[-1] += ' [flags]'
    if dm:
        src = ['lfo', 'lfo', 'lfo', 'lfo', 'mem', 'rand', 'p', f'm{sm:02x}'][B(op, 0x2d, 3)]
        if B(op, 0x2d, 3) < 4: src += f'{B(op,0x2d,3)}[{pc>>4:x}]'
        parts.append(f'm{dm:02x} = {src}')
    if dr:
        parts.append(f'r{dr:02x} = ' + (f'r{sr:02x}' if B(op, 0x37) else 'p'))
    w, ix = B(op, 0x3d), B(op, 0x3e)
    if w and not ix: parts.append('memw = p')
    if ix and not w: parts.append('idx = p>>23')
    if ix and w: parts.append('idx2 = p>>23')
    if B(op, 0x3b): parts.append(f't{t} = ' + ('p@-2' if B(op, 0x3c) else f'#{c:04x}'))
    mo = B(op, 0x24, 2)
    if mo:
        o = off.get(pc // 3, 0)
        a = f'{o:04x}' + ('+idx' if B(op, 0x21) else '') + ('+idx2' if B(op, 0x22) else '') + ('+1' if mo == 3 else '')
        if B(op, 0x23): a = 'abs ' + a
        parts.append(('mem[%s] = memw' if mo == 1 else 'read mem[%s]') % a)
    if op & 0xf: parts.append(f'[low {op & 0xf:x}]')
    if B(op, 0x26): parts.append('[bit 38]')
    if not B(op, 0x0a) and (dr or (dm and B(op, 0x2d, 3) == 6)): parts.append('(dither)')
    return '; '.join(parts) if parts else '(nothing)'

if __name__ == '__main__':
    if len(sys.argv) < 2:
        print(__doc__); sys.exit(2)
    prg, const, off, lfo, mp = load(sys.argv[1])
    lo = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0
    hi = int(sys.argv[3], 16) if len(sys.argv) > 3 else 0x180
    for pc in range(lo, hi):
        print(f'{pc:03x} {prg[pc]:016x} {const[pc]:04x}  {dis(pc, prg[pc], const[pc], off)}')
