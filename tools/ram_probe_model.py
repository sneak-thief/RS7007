#!/usr/bin/env python3
"""RS7000 sample-RAM size probe: ROM-faithful replica + aliasing models.

The probe is the function at RS7000 OS v1.22 ROM 0x193C48 (runtime 0x8C183C48), called from the
init sequence (literal at ROM 0x14F170).  It talks to the SWP30 through the wave-memory routines
  read  ROM 0x1955CC (runtime 0x8C1855CC)  r4 = dword address, r5 = half-word count, r6 = buffer
  write ROM 0x195650 (runtime 0x8C185650)  r4 = buffer, r5 = half-word count, r6 = dword address
(both split the address into SWP30 registers 0xB400011C/011E, i.e. a 32-bit DWORD address) and
reconfigures the RAM controller before each try with
  cfg(code)  ROM 0x193BBC : registers 0xB8040000-0xB8040007
  swp(code)  ROM 0x193ADA : SWP30 register 0xB400069C
where code is one of 0, 4, 8, 16, 32.

Everything in PROBE below is read from the ROM; what is NOT in the ROM is how the real SIMM aliases
(that is hardware).  Models in part 3 are hypotheses, labelled as such.

Result worth knowing: flags 0x04 (12 MB) and 0x10 (36 MB) are only reached if T1 FAILS under cfg(32) although a
SIMM is present, i.e. the SIMM must be "invisible" (open bus / garbage) in the 64 MB geometry but readable in the
32 MB one.  Ignoring unconnected address lines never does that, so a model that only aliases cannot reach them.

Usage:  python3 ram_probe_model.py            run the checks and print the tables
"""
import itertools

# ----------------------------------------------------------------------------- 1. ROM constants
# cfg(code): ROM 0x193BBC.  (b8040000, b8040001, b8040004); b8040002=0, b8040003=3, b8040005..7=0 always
CFG = {0: (0x00, 0x10, 0x00), 4: (0x00, 0x11, 0x05), 8: (0x02, 0x12, 0x0F),
       16: (0x09, 0x14, 0x05), 32: (0x17, 0x18, 0x0F)}
# swp(code): ROM 0x193ADA -> SWP30 register 0xB400069C
SWP69C = {0: 0xD1F0, 4: 0xD1D0, 8: 0xD1B0, 16: 0xD170, 32: 0xD0F0}
# result written by the probe: flag byte at RAM 0x8C5B9348, start/length (dwords) at 0x8C5B934C / 0x8C5B9350
RESULT = {
    0x00: dict(start=0x01F00000, length=0x100000,  final_cfg=0,  total_mb=4,  simm_mb=0),
    0x04: dict(start=0x01D00000, length=0x300000,  final_cfg=4,  total_mb=12, simm_mb=8),
    0x08: dict(start=0x01B00000, length=0x500000,  final_cfg=8,  total_mb=20, simm_mb=16),
    0x10: dict(start=0x01700000, length=0x900000,  final_cfg=16, total_mb=36, simm_mb=32),
    0x20: dict(start=0x01000000, length=0x1000000, final_cfg=32, total_mb=64, simm_mb=64),
}
for f, r in RESULT.items():                      # sanity: length in dwords * 4 bytes == total, region ends at 2^25
    assert r["length"] * 4 == r["total_mb"] << 20 or f == 0x20
    assert r["start"] + r["length"] == 0x02000000

B = (0xAA55, 0x55AA)       # pattern word pair (stack+12, +14)       -> one dword
A = (0x0000, 0x0000)       # zero word pair (stack+4, +6)            -> one dword


# ----------------------------------------------------------------------------- 2. the probe
def probe(ram):
    """Exact control flow of ROM 0x193C48.  `ram` offers cfg(code), write(addr, (hi,lo)), read(addr)->(hi,lo).
    Returns (flag, trace)."""
    t = []
    def t1(cfg, p0, p1):
        ram.cfg(cfg)
        ram.write(p1, B)           # pattern at P1
        ram.write(p0, A)           # zeros at P0 (1M dwords = 4 MB below P1)
        ok = ram.read(p1) == B     # T1: pattern survived and is readable
        t.append(("cfg%d T1 write B@%08X, A@%08X, read@%08X" % (cfg, p1, p0, p1), ok))
        return ok
    def t2(p1):
        al = ram.read(p1 + 0x400) == B   # T2: +0x400 dwords (address bit 10) returns the pattern too = ALIAS
        t.append(("   T2 read@%08X == B (alias)" % (p1 + 0x400), al))
        return al
    if t1(32, 0x00F00000, 0x01000000):
        flag = 0x08 if t2(0x01000000) else 0x20
    elif t1(16, 0x01700000, 0x01800000):
        flag = 0x04 if t2(0x01800000) else 0x10
    else:
        flag = 0x00
    ram.cfg(RESULT[flag]["final_cfg"])           # the ROM re-programs cfg()/swp() with the final code
    return flag, t


# ----------------------------------------------------------------------------- 3. memory models
class AbstractRam:
    """Behavioural spec: the 5 outcomes need only these properties.  `t1` / `alias` say, per active config,
    whether the P1 pattern survives the P0 zero write and whether P1+0x400 aliases P1."""
    def __init__(self, t1, alias):
        self.t1, self.alias, self.code, self.m = t1, alias, 0, {}
    def cfg(self, code): self.code, self.m = code, {}
    def write(self, a, v): self.m[a] = v
    def read(self, a):
        if self.code in self.t1 and a in (0x01000000, 0x01800000):
            return B
        if self.code in self.alias and a in (0x01000400, 0x01800400):
            return B
        return (0xFFFF, 0xFFFF)                  # open bus / garbage


class GeometryRam:
    """HYPOTHESIS (not from the ROM): the SWP30 drives row/column address lines of a DRAM geometry chosen by
    cfg(); the real SIMM has fewer row/column lines and simply does not see the extra ones, so those address
    bits are ignored (aliasing).  Addresses outside the RAM window 0x01000000-0x01FFFFFF select nothing.
    ctrl[code] = (rows, cols) assumed for each cfg; simm = (rows, cols) or None."""
    def __init__(self, simm, ctrl):
        self.simm, self.ctrl, self.code, self.m = simm, ctrl, 0, {}
    def cfg(self, code): self.code = code          # contents persist (refresh keeps running)
    def _cell(self, a):
        if not (0x01000000 <= a < 0x02000000) or self.simm is None:
            return None
        rc, cc = self.ctrl[self.code]
        rs, cs = self.simm
        col, row = a & ((1 << cc) - 1), (a >> cc) & ((1 << rc) - 1)
        extra = (a & 0x00FFFFFF) >> (rc + cc)          # address bits above the geometry: a bank/CS decode
        return (row & ((1 << rs) - 1), col & ((1 << cs) - 1), extra)
    def write(self, a, v):
        c = self._cell(a)
        if c is not None: self.m[c] = v
    def read(self, a):
        c = self._cell(a)
        return self.m.get(c, (0xFFFF, 0xFFFF)) if c is not None else (0xFFFF, 0xFFFF)


def selftest():
    # --- the behavioural conditions for every outcome
    need = {                      # flag: (T1 passes under cfg32?, alias32?, T1 under cfg16?, alias16?)
        0x20: dict(t1={32}, alias=set()),
        0x08: dict(t1={32}, alias={32}),
        0x10: dict(t1={16}, alias=set()),
        0x04: dict(t1={16}, alias={16}),
        0x00: dict(t1=set(), alias=set()),
    }
    for want, kw in need.items():
        got, _ = probe(AbstractRam(**kw))
        assert got == want, (hex(want), hex(got))
    print("all five probe outcomes reproduced by the behavioural conditions in the table")

    # --- the hypothesis model: standard 72-pin SIMM geometries against assumed controller geometries
    simms = {0: None, 8: (11, 10), 16: (12, 10), 32: (12, 11), 64: (12, 12)}
    ctrl = {32: (12, 12), 16: (12, 11), 8: (12, 10), 4: (11, 10), 0: (10, 10)}
    print("\nhypothesis: SIMM rows x cols vs controller rows x cols {32:12x12, 16:12x11, 8:12x10, 4:11x10, 0:10x10}")
    for mb, g in simms.items():
        flag, tr = probe(GeometryRam(g, ctrl))
        print("  SIMM %2d MB %-7s -> flag 0x%02X = %2d MB total" % (mb, g or "none", flag, RESULT[flag]["total_mb"]))

    # --- what pure "unconnected address lines are ignored" aliasing can reach (sweep of 100k+ combinations)
    import itertools
    seen = set()
    base = {32: (12, 12), 16: (12, 11), 8: (12, 10), 4: (11, 10), 0: (10, 10)}
    for c32 in itertools.product(range(8, 15), range(6, 15)):
        for c16 in itertools.product(range(8, 15), range(6, 15)):
            ctrl = dict(base); ctrl[32], ctrl[16] = c32, c16
            seen.add(probe(GeometryRam(None, ctrl))[0])
            for tot in range(20, 26):
                for c in range(6, 14):
                    if 6 <= tot - c <= 14:
                        seen.add(probe(GeometryRam((tot - c, c), ctrl))[0])
    print("\nflags reachable by pure ignored-address-line aliasing: %s" % sorted("0x%02X" % f for f in seen))
    assert seen == {0x00, 0x08, 0x20}, seen          # 0x04 (12 MB) and 0x10 (36 MB) are NOT reachable this way
    return True


if __name__ == "__main__":
    selftest()
