#!/usr/bin/env python3
"""Register model of the SH-3 (SH7709-family) on-chip SCI channel 0 as used by the
RS7000 / Motif ES debug console ("CNS").

Part 1  REGISTERS   : data table (address, reset value, bit fields).  `python3 sci0_model.py --json`
Part 2  SCI0        : behavioural model (flag set/clear rules, TX/RX, interrupt requests, baud rate).
Part 3  firmware    : the RS7000 OS's own init sequence and ISRs, re-implemented operation by operation
                      from the ROM (addresses in the comments are RS7000 ROM addresses, v1.22 OS), so the
                      model can be exercised the way the firmware exercises the real chip.
Part 4  self-test   : `python3 sci0_model.py` runs the checks.

What is verified from the firmware and what is not
  * Register offsets, bit positions used (TIE/RIE/TE/RE, TDRE/RDRF/ORER/FER/PER), the init sequence, SCBRR
    values, ISR logic and the console's RAM variables: read directly from the OS image.
  * Reset values, bits the firmware never touches (C/A, CHR, PE, O/E, STOP, MP, CKS, MPIE, TEIE, TEND, MPB,
    MPBT), "write 0 after reading 1" flag clearing and the TEI/ERI/RXI/TXI semantics: standard SH-3 SCI
    behaviour from the hardware manual / Linux sh-sci driver, NOT observable in the firmware.
"""
import json, sys

BASE = 0xFFFFFE80

# --------------------------------------------------------------------------- 1. register table
# bit fields are (name, msb, lsb, description); access: R/W, R, "R/(W)*" = write 0 after reading 1 to clear
REGISTERS = [
    dict(name="SCSMR", addr=0xFFFFFE80, size=8, reset=0x00, access="R/W", fields=[
        ("C/A", 7, 7, "0 = asynchronous, 1 = clock synchronous (console: 0)"),
        ("CHR", 6, 6, "0 = 8-bit data, 1 = 7-bit (console: 0)"),
        ("PE", 5, 5, "parity enable (console: 0)"),
        ("O/E", 4, 4, "0 = even, 1 = odd parity"),
        ("STOP", 3, 3, "0 = 1 stop bit, 1 = 2 stop bits (console: 0)"),
        ("MP", 2, 2, "multiprocessor mode (console: 0)"),
        ("CKS", 1, 0, "clock select: Pphi / 1, /4, /16, /64 (console: 0 = Pphi)")]),
    dict(name="SCBRR", addr=0xFFFFFE82, size=8, reset=0xFF, access="R/W", fields=[
        ("N", 7, 0, "bit-rate divisor; console writes 15 (RS7000) / 26 (Motif ES)")]),
    dict(name="SCSCR", addr=0xFFFFFE84, size=8, reset=0x00, access="R/W", fields=[
        ("TIE", 7, 7, "transmit-data-empty interrupt enable (TXI)"),
        ("RIE", 6, 6, "receive-data-full and receive-error interrupt enable (RXI, ERI)"),
        ("TE", 5, 5, "transmitter enable"),
        ("RE", 4, 4, "receiver enable"),
        ("MPIE", 3, 3, "multiprocessor interrupt enable"),
        ("TEIE", 2, 2, "transmit-end interrupt enable (TEI)"),
        ("CKE", 1, 0, "clock enable: 00 = internal clock, SCK pin is a port (console: 00)")]),
    dict(name="SCTDR", addr=0xFFFFFE86, size=8, reset=0xFF, access="R/W", fields=[
        ("TDR", 7, 0, "transmit data")]),
    dict(name="SCSSR", addr=0xFFFFFE88, size=8, reset=0x84, access="R/(W)*", fields=[
        ("TDRE", 7, 7, "transmit data register empty; 0 after software clears it, set again by hardware on TDR->TSR"),
        ("RDRF", 6, 6, "receive data register full"),
        ("ORER", 5, 5, "overrun error"),
        ("FER", 4, 4, "framing error"),
        ("PER", 3, 3, "parity error"),
        ("TEND", 2, 2, "transmit end (read only)"),
        ("MPB", 1, 1, "multiprocessor bit (read only)"),
        ("MPBT", 0, 0, "multiprocessor bit transfer")]),
    dict(name="SCRDR", addr=0xFFFFFE8A, size=8, reset=0x00, access="R", fields=[
        ("RDR", 7, 0, "receive data")]),
]
# registers outside the SCI that the console init touches / depends on
RELATED = [
    dict(name="IPRB", addr=0xFFFFFEE4, size=16, note="bits 7:4 = SCI interrupt priority; init ANDs with 0xFF0F "
         "and ORs 0x00F0 -> priority 15 (read-modify-write; WDT/REF fields untouched)"),
    dict(name="SCPCR", addr=0xA4000116, size=16, note="SCI/SCIF port control; NOT written by the console code"),
    dict(name="SCPDR", addr=0xA4000136, size=8, note="SCI/SCIF port data; NOT accessed by the console code "
         "(Linux reads SCPDR bit 0 as RxD0 of SCI0)"),
]
# interrupt exception codes (INTEVT); the console registers ERI/RXI/TXI with def_int (kernel call -65)
VECTORS = {"ERI": 0x4E0, "RXI": 0x500, "TXI": 0x520, "TEI": 0x540}

TIE, RIE, TE, RE, MPIE, TEIE = 0x80, 0x40, 0x20, 0x10, 0x08, 0x04
TDRE, RDRF, ORER, FER, PER, TEND, MPB, MPBT = 0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01
CLEARABLE = TDRE | RDRF | ORER | FER | PER


def baud(pphi_hz, scbrr, cks=0):
    """Asynchronous bit rate:  B = Pphi / (64 * 2^(2n-1) * (N+1)) = Pphi / (32 * 4^n * (N+1))."""
    return pphi_hz / (32 * 4 ** cks * (scbrr + 1))


def divisor_for(pphi_hz, want, cks=0):
    n = round(pphi_hz / (32 * 4 ** cks * want)) - 1
    return n, baud(pphi_hz, n, cks)


# --------------------------------------------------------------------------- 2. behavioural model
class SCI0:
    """Byte-accurate SCI0 register file.  Time is not modelled except through `tx_tick()` /
    `rx_byte()`, which stand for 'one character time has passed'."""

    OFFS = {0x0: "SCSMR", 0x2: "SCBRR", 0x4: "SCSCR", 0x6: "SCTDR", 0x8: "SCSSR", 0xA: "SCRDR"}

    def __init__(self):
        self.reset()
        self.tx_log = bytearray()          # bytes that left the TSR (what an adapter on TxD0 would see)

    def reset(self):
        self.SCSMR, self.SCBRR, self.SCSCR = 0x00, 0xFF, 0x00
        self.SCTDR, self.SCRDR = 0xFF, 0x00
        self.ssr = TDRE | TEND             # 0x84
        self.mpbt = 0
        self._seen = 0                     # SSR flags read as 1 since the last write ("read, then write 0")
        self.tsr_busy = False

    # -- bus
    def read8(self, addr):
        name = self.OFFS.get(addr - BASE)
        if name is None:
            raise ValueError("not an SCI0 register: 0x%08X" % addr)
        if name == "SCSSR":
            v = (self.ssr & ~MPBT) | self.mpbt
            self._seen = v & CLEARABLE
            return v
        return getattr(self, name)

    def write8(self, addr, v):
        v &= 0xFF
        name = self.OFFS.get(addr - BASE)
        if name is None:
            raise ValueError("not an SCI0 register: 0x%08X" % addr)
        if name == "SCSSR":
            # a flag is cleared only by writing 0 to a bit that was read as 1; writing 1 changes nothing
            for bit in (TDRE, RDRF, ORER, FER, PER):
                if not (v & bit) and (self._seen & bit):
                    self.ssr &= ~bit
            self.mpbt = v & MPBT
            self._seen = 0
            if not (self.ssr & TDRE):
                self.tsr_busy = self.tsr_busy
        elif name == "SCRDR":
            pass                            # read only
        elif name == "SCTDR":
            self.SCTDR = v
        else:
            setattr(self, name, v)
            if name == "SCSCR" and not (v & TE):
                self.tsr_busy = False
                self.ssr |= TDRE | TEND      # transmitter disabled: TDRE stays 1, TEND 1 (SH-3 manual)

    # -- time
    def tx_tick(self):
        """One character time: if TE and TDRE==0, TDR -> TSR -> TxD0, then hardware sets TDRE (and TEND
        when nothing more is queued)."""
        if not (self.SCSCR & TE):
            return None
        if not (self.ssr & TDRE):
            ch = self.SCTDR
            self.tx_log.append(ch)
            self.ssr |= TDRE | TEND
            return ch
        return None

    def rx_byte(self, ch, framing_error=False, parity_error=False):
        """A character arrives on RxD0 (ignored if RE == 0)."""
        if not (self.SCSCR & RE):
            return
        if framing_error:
            self.ssr |= FER
            return                           # SH-3: data not transferred to RDR on FER/PER
        if parity_error:
            self.ssr |= PER
            return
        if self.ssr & RDRF:
            self.ssr |= ORER                # RDR not read in time: overrun, new byte lost
            return
        self.SCRDR = ch & 0xFF
        self.ssr |= RDRF

    # -- interrupts
    def requests(self):
        """Interrupt sources currently asserted (before the INTC priority mask)."""
        r = []
        if (self.SCSCR & RIE) and (self.ssr & (ORER | FER | PER)):
            r.append("ERI")
        if (self.SCSCR & RIE) and (self.ssr & RDRF):
            r.append("RXI")
        if (self.SCSCR & TIE) and (self.ssr & TDRE):
            r.append("TXI")
        if (self.SCSCR & TEIE) and (self.ssr & TEND):
            r.append("TEI")
        return r

    def bitrate(self, pphi_hz):
        return baud(pphi_hz, self.SCBRR, self.SCSMR & 3)

    def dump(self):
        return {n: "0x%02X" % getattr(self, n) for n in ("SCSMR", "SCBRR", "SCSCR", "SCTDR", "SCRDR")} | \
               {"SCSSR": "0x%02X" % self.read8(BASE + 8)}


# --------------------------------------------------------------------------- 3. firmware behaviour
class ConsoleDriver:
    """The console driver of the OS, operation by operation.  `scbrr` is 15 on the RS7000
    (ROM 0x26252) and 26 on the Motif ES (ROM 0x2F626); everything else is identical.
    RAM variables (RS7000 addresses):  0x8C1B20E0 head, 0x8C1B20E4 tail, 0x8C1B20E8 error byte,
    0x8C1B20EC 'task waiting' flag, 0x8C1B20F0 id of the waiting task; ring buffer 16 bytes at 0x8C500254."""
    RING = 16
    ERR_OVERFLOW, ERR_ORER, ERR_FER, ERR_PER = 0x01, 0x02, 0x04, 0x08

    def __init__(self, sci, scbrr=15):
        self.sci, self.scbrr = sci, scbrr
        self.ring = bytearray(self.RING)
        self.head = self.tail = 0
        self.err = 0
        self.waiting = 0
        self.iprb = 0x0000
        self.events = []                    # kernel calls the ISRs would make

    def init(self):                         # ROM 0x26228-0x2627C
        self.iprb = (self.iprb & 0xFF0F) | 0x00F0                  # IPRB: SCI priority 15
        s = self.sci
        s.write8(BASE + 4, s.read8(BASE + 4) & ~RE)                # SCSCR &= ~RE   (0xEF)
        s.write8(BASE + 4, s.read8(BASE + 4) & ~TE)                # SCSCR &= ~TE   (0xDF)
        s.write8(BASE + 4, s.read8(BASE + 4) & 0xFC)               # CKE = 00
        s.write8(BASE + 0, 0)                                      # SCSMR = 0  (8N1, async, Pphi)
        s.write8(BASE + 2, self.scbrr)                             # SCBRR
        # (a delay loop of 4 iterations follows: a few instructions, not one bit time at these baud rates)
        for bit in (TE, TIE, RE, RIE):                             # |= 0x20, 0x80, 0x10, 0x40  in this order
            s.write8(BASE + 4, s.read8(BASE + 4) | bit)

    # ---- ISRs.  The kernel dispatches ERI/RXI/TXI by INTEVT 0x4E0 / 0x500 / 0x520 (def_int ids)
    def eri(self):                                                 # ROM 0x26398
        s = self.sci
        fail = 0
        for bit, flag in ((ORER, self.ERR_ORER), (FER, self.ERR_FER), (PER, self.ERR_PER)):
            if s.read8(BASE + 8) & bit:
                self.err |= flag; fail = 1
        for bit in (PER, FER, ORER):                               # clears PER, FER, ORER (RMW, in this order)
            s.write8(BASE + 8, s.read8(BASE + 8) & ~bit)
        if fail and self.waiting:
            self.events.append(("wake_task", "RAM 0x8C1B20F0"))   # kernel call -39
            self.waiting = 0

    def rxi(self):                                                 # ROM 0x26400
        s = self.sci
        if not (s.read8(BASE + 8) & RDRF):
            return
        self.ring[self.head] = s.read8(BASE + 0xA)
        s.write8(BASE + 8, s.read8(BASE + 8) & ~RDRF)
        self.head = (self.head + 1) & (self.RING - 1)
        if self.head == self.tail and not (self.err & self.ERR_OVERFLOW):
            self.err |= self.ERR_OVERFLOW                          # ring full: flag, data kept as is
        if self.waiting:
            self.events.append(("wake_task", "RAM 0x8C1B20F0")); self.waiting = 0

    def txi(self):                                                 # ROM 0x26458
        s = self.sci
        s.write8(BASE + 4, s.read8(BASE + 4) & ~TIE)               # SCSCR &= 0x7F
        self.events.append(("set_flag", 8, 1))                     # kernel call -48: flag 8, pattern 1

    def pump(self):
        """Run pending interrupts the way a priority-15 INTC would (ERI > RXI > TXI)."""
        n = 0
        while True:
            r = self.sci.requests()
            if "ERI" in r: self.eri()
            elif "RXI" in r: self.rxi()
            elif "TXI" in r: self.txi()
            else: return n
            n += 1
            if n > 1000: raise RuntimeError("interrupt storm")

    # ---- task-level
    def putc_block(self, data):                                    # ROM 0x262F4 ('cns tx' path)
        s = self.sci
        for ch in data:
            if s.read8(BASE + 8) & TDRE:                           # wait for TDRE
                s.write8(BASE + 6, ch)                             # SCTDR = ch
                s.write8(BASE + 8, s.read8(BASE + 8) & ~TDRE)      # clear TDRE: start transfer
            s.write8(BASE + 4, s.read8(BASE + 4) | TIE)            # enable TXI
            s.tx_tick(); self.pump()                               # (the real code sleeps on flag 8 here)

    def getc(self):                                                # ROM 0x26292
        """Returns (value, err).  value -1 means 'error byte returned in err' or no data."""
        if self.err:
            e = self.err; self.err = 0; self.tail = self.head       # error: flush ring, report bits
            return -1, e
        if self.tail == self.head:
            return None, 0                                         # caller would sleep (flag wait, call -24)
        ch = self.ring[self.tail]
        self.tail = (self.tail + 1) & (self.RING - 1)
        return ch, 0


# --------------------------------------------------------------------------- 4. self-test
def selftest():
    # baud arithmetic: RS7000 divisor 15 -> Pphi/512, ES divisor 26 -> Pphi/864
    assert abs(baud(19_660_800, 15) - 38400) < 1e-6
    assert abs(baud(20_000_000, 15) - 39062.5) < 1e-6
    assert abs(baud(33_177_600, 26) - 38400) < 1e-6
    assert divisor_for(33_177_600, 38400)[0] == 26

    s = SCI0()
    assert s.read8(BASE + 8) == 0x84 and s.read8(BASE + 2) == 0xFF and s.requests() == []

    # the SSR clear rule: writing 0 without having read a 1 does nothing; writing 1 never does anything
    s.rx_byte(0x41)                                                # RE = 0 -> ignored
    assert s.read8(BASE + 8) == 0x84
    d = ConsoleDriver(s, scbrr=15); d.init()
    assert (s.SCSMR, s.SCBRR, s.SCSCR) == (0x00, 15, 0xF0), s.dump()
    assert d.iprb & 0x00F0 == 0x00F0
    s.write8(BASE + 8, 0xFF)                                       # writing 1s: no effect, forgets earlier reads
    s.write8(BASE + 8, 0)                                          # write 0 without a read of the 1: TDRE stays
    assert s.ssr & TDRE
    assert s.read8(BASE + 8) & TDRE
    assert s.requests() == ["TXI"]                                 # TIE=1, TDRE=1 -> TXI asserts at once

    # transmit "OK\r" through the driver: bytes appear on TxD0, TXI disables itself again
    d.pump(); assert not (s.SCSCR & TIE)
    d.putc_block(b"OK\r")
    assert bytes(s.tx_log) == b"OK\r", s.tx_log
    assert ("set_flag", 8, 1) in d.events

    # receive: 'd' 'b' CR -> ring buffer via RXI, read back by getc
    for ch in b"db\r":
        s.rx_byte(ch); assert s.requests() == ["RXI"]; d.pump()
    assert [d.getc()[0] for _ in range(3)] == [0x64, 0x62, 0x0D] and d.getc() == (None, 0)

    # overrun: second byte before the ISR ran -> ORER, ERI, error byte bit 1, getc reports it
    s.rx_byte(0x41); s.rx_byte(0x42)
    assert s.ssr & ORER and set(s.requests()) == {"ERI", "RXI"}
    d.pump()
    assert d.getc() == (-1, ConsoleDriver.ERR_ORER) and d.getc() == (None, 0)

    # framing error -> byte discarded, FER cleared by the ISR, error bit 2
    s.rx_byte(0x00, framing_error=True); d.pump()
    assert d.getc() == (-1, ConsoleDriver.ERR_FER)

    # ring full: 16 bytes without reading -> head == tail -> overflow bit
    for i in range(16):
        s.rx_byte(i); d.pump()
    assert d.err & ConsoleDriver.ERR_OVERFLOW
    print("ALL SCI0 MODEL CHECKS PASSED")


if __name__ == "__main__":
    if "--json" in sys.argv:
        print(json.dumps(dict(base=BASE, registers=REGISTERS, related=RELATED, vectors=VECTORS), indent=1))
    else:
        selftest()
