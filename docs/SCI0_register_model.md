# SCI0 register model - RS7000 / Motif ES console serial port

Source: RS7000 OS v1.22 image (ROM addresses below), cross-checked against the Motif ES 1.08 OS.
Executable version of this document: `sci0_model.py` (`python3 sci0_model.py` runs the checks,
`--json` prints the register table).

Legend: **[ROM]** read directly from the firmware. **[SH-3]** standard SH-3 SCI behaviour that the
firmware cannot show (checked against the Linux/u-boot SH SCI driver header for offsets and bit
positions, otherwise from my knowledge of the hardware manual - not re-checked against the manual).

## 1. Register map (base 0xFFFFFE80, all 8-bit)

| Offset | Address | Name | Reset [SH-3] | Access | Firmware use [ROM] |
|---|---|---|---|---|---|
| +0 | 0xFFFFFE80 | SCSMR | 0x00 | R/W | written 0x00 at init |
| +2 | 0xFFFFFE82 | SCBRR | 0xFF | R/W | written **15** (RS7000) / **26** (ES) at init |
| +4 | 0xFFFFFE84 | SCSCR | 0x00 | R/W | read-modify-write: RE, TE, CKE cleared, then TE, TIE, RE, RIE set |
| +6 | 0xFFFFFE86 | SCTDR | 0xFF | R/W | TX path writes the byte |
| +8 | 0xFFFFFE88 | SCSSR | 0x84 | R/(W)* | TDRE, RDRF, ORER, FER, PER read and cleared |
| +A | 0xFFFFFE8A | SCRDR | 0x00 | R | RXI handler reads the byte |

(*) A flag is cleared by reading it as 1 and then writing 0 to it; writing 1 has no effect. The
firmware always does `read SSR, and #~bit, write SSR`, which satisfies this.

### SCSMR 0xFFFFFE80
| Bit | Name | Console value | Meaning |
|---|---|---|---|
| 7 | C/A | 0 | asynchronous |
| 6 | CHR | 0 | 8-bit data |
| 5 | PE | 0 | no parity |
| 4 | O/E | 0 | (parity sense, unused) |
| 3 | STOP | 0 | 1 stop bit |
| 2 | MP | 0 | multiprocessor mode off |
| 1:0 | CKS | 00 | clock = Pphi/1 |

So the port is **8N1**. [ROM: whole register written 0. Field meanings: SH-3]

### SCBRR 0xFFFFFE82 and the bit rate
`B = Pphi / (64 * 2^(2n-1) * (N+1))` with n = CKS. With CKS = 0 this is `Pphi / (32 * (N+1))`.

| Unit | N (SCBRR) | Bit rate | Examples |
|---|---|---|---|
| RS7000 | 15 [ROM 0x26252, `mov #15,r0`] | Pphi / 512 | 20 MHz -> 39 062.5, 19.6608 MHz -> 38 400 |
| Motif ES | 26 [ROM 0x2F626, `mov #26,r0`] | Pphi / 864 | 33.1776 MHz -> 38 400, 27 MHz -> 31 250 |

Pphi is not in the firmware, so the real baud rate of either unit is not known from the ROM.
The ES init code is byte-for-byte the RS7000's except this one constant.

### SCSCR 0xFFFFFE84
| Bit | Name | Console | Meaning |
|---|---|---|---|
| 7 | TIE | set only while a byte is being sent; the TXI handler clears it again | TXI enable |
| 6 | RIE | 1 | RXI and ERI enable |
| 5 | TE | 1 | transmitter enable |
| 4 | RE | 1 | receiver enable |
| 3 | MPIE | 0 | |
| 2 | TEIE | 0 | TEI never used |
| 1:0 | CKE | 00 | internal clock, SCK pin is a port |

Steady state after init: **SCSCR = 0xF0**.

### SCSSR 0xFFFFFE88
| Bit | Name | Meaning | Firmware |
|---|---|---|---|
| 7 | TDRE | TDR empty | polled by TX routine (`tst #0x80`), cleared after each byte written |
| 6 | RDRF | RDR full | RXI handler tests `tst #0x40`, clears it after reading SCRDR |
| 5 | ORER | overrun | ERI handler: error byte bit 1; cleared |
| 4 | FER | framing error | ERI handler: error byte bit 2; cleared |
| 3 | PER | parity error | ERI handler: error byte bit 3; cleared |
| 2 | TEND | transmit end, read only | not used |
| 1 | MPB | read only | not used |
| 0 | MPBT | | not used |

## 2. Related registers
| Address | Name | Console code |
|---|---|---|
| 0xFFFFFEE4 | IPRB (16-bit) | `IPRB = (IPRB & 0xFF0F) | 0x00F0` -> bits 7:4 = SCI interrupt priority 15 [ROM; field position SH-3] |
| 0xA4000116 | SCPCR | not touched by the OS |
| 0xA4000136 | SCPDR | not touched by the OS |

Pin function / port setup is therefore done outside the OS (boot code or hardware default). The Linux/u-boot SH7709
driver reads **SCPDR bit 0 as RxD0** of SCI0 (`sci_rxd_in`: `SCPDR & 0x01` when base == 0xFFFFFE80), so
**RxD0 is SCPT[0]**. Which SCPT bit carries TxD0 is not shown by that source (SCPT[1] would be my guess; check
the SH7709 manual). My earlier answer that RxD0 might be SCPT[1] was wrong.

## 3. Interrupts [ROM]
The console registers three handlers with the kernel's `def_int` call (trapa #31, r0 = -65) using the SH-3
exception codes:

| Source | INTEVT | RS7000 handler (ROM) | ES handler (ROM) | Condition [SH-3] |
|---|---|---|---|---|
| ERI | 0x4E0 | 0x26398 (runtime 0x8C016398) | 0x2F76C | (ORER or FER or PER) and RIE |
| RXI | 0x500 | 0x26400 | 0x2F7D4 | RDRF and RIE |
| TXI | 0x520 | 0x26458 | 0x2F82C | TDRE and TIE |
| TEI | 0x540 | not registered | not registered | TEND and TEIE |

Attribute word passed with each: `0x400000F0`. Priority 15 is set in IPRB (above).

## 4. Console software state (RS7000 RAM; ES equivalents are 0x8C2FF87C... / ring 0x8C411684)
| Address | Meaning |
|---|---|
| 0x8C500254 | receive ring buffer, 16 bytes |
| 0x8C1B20E0 | head (write index, mod 16) |
| 0x8C1B20E4 | tail (read index, mod 16) |
| 0x8C1B20E8 | error byte: bit0 ring full, bit1 ORER, bit2 FER, bit3 PER |
| 0x8C1B20EC | "task is waiting for input" flag |
| 0x8C1B20F0 | id of the waiting task/flag, passed to the kernel call -39 from the ISRs |

ES: head 0x8C2FF87C, tail 0x8C2FF880, error 0x8C2FF884, waiting 0x8C2FF888, id 0x8C2FF88C, ring 0x8C411684.

## 5. Behaviour [ROM]
**Init (RS7000 ROM 0x26228-0x2627C, ES 0x2F5FC-0x2F652):**
1. `IPRB = (IPRB & 0xFF0F) | 0x00F0`.
2. `SCSCR &= ~RE`, `SCSCR &= ~TE`, `SCSCR &= 0xFC` (CKE = 00).
3. `SCSMR = 0`, `SCBRR = 15` (RS7000) or `26` (ES).
4. A 4-iteration delay loop (a few instructions only).
5. `SCSCR |= TE`, `|= TIE`, `|= RE`, `|= RIE` (final value 0xF0), then prints `[CNS] cns start!`.

Note step 5 sets TIE, so a TXI fires immediately; the TXI handler clears TIE again and signals event flag 8
(pattern 1) with kernel call -48.

**Transmit (ROM 0x262F4):** for each byte: if TDRE is set, write SCTDR and clear TDRE; set TIE; wait on event
flag 8 (kernel call -46) for the TXI handler. (The image also has tasks named `cns tx` and `printf`; how they hand data to this routine was not traced.)

**Receive:** RXI handler stores SCRDR in the ring at head, clears RDRF, advances head; if head catches tail the
overflow bit is set; wakes the waiting task. `getc` (ROM 0x26292): if the error byte is non-zero it returns -1,
reports the error byte, clears it and drops the buffered data (tail = head); if the ring is empty the caller
sleeps; otherwise it returns the byte at tail.

**Line input** (ES 0x2F4F8): reads characters until LF (10), CR (13) or -1.

## 6. Open points
- Pphi and therefore the actual baud rate (RS7000 divisor 15, ES divisor 26).
- Pin multiplexing (SCPCR) and which package pins/header the board routes TxD0/RxD0 to.
- Exact semantics of the kernel calls -24, -38, -39, -46, -48 (named by use, not decoded from the kernel).
- Reset values and unused-bit behaviour are standard SH-3, not observed.
