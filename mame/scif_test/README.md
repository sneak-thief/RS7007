# SCIF and SCI device tests (MAME's own code, toy scheduler)

`./run.sh` compiles **MAME's real `src/emu/diserial.cpp`** and the SH7709S SCIF device
(`src/devices/cpu/sh/sh7709s_scif.{h,cpp}`), both **unmodified** (copied into a scratch directory), against a
small stand-in for `emu.h` (`shim/emu.h`), and runs 104 checks under AddressSanitizer and UBSan.

```
MAME_SRC=/path/to/mame/src ./run.sh        # default: /home/claude/mame-src/mame/src
```

## What the stand-in provides
`device_t`/`device_interface` lifecycle, an event scheduler with `emu_timer` (picosecond time), `devcb` write
callbacks, and an `address_map` that records the device's `map()` handlers so the test can read and write the
registers like a big-endian bus (halfword SCSSR/SCFDR, byte access to either half).

## What it shows
* the register map as declared in `map()` (offsets, widths, reserved bits), reset values;
* the serial line: **real `device_serial_interface` timing** at 31250 baud (SCBRR = 19, Pphi = 20 MHz) and with
  CKS = 1; TXD frames decoded back to bytes (single bytes, a FIFO of four, a MIDI note-on); RXD frames driven in
  as bit waveforms, including a bad stop bit (FER/ER/ERI), a wrong parity bit (PER), loop-back;
* FIFO depth (16), trigger levels, TFRST/RFRST, overflow, TE/RE gating;
* the flag semantics: TDFE/RDF/DR as latches, cleared only by read-1-then-write-0, DR after 15 bit times,
  TEND read-only, TXI/RXI/ERI mask changes;
* `side_effects_disabled()` reads (debugger) do not pop the FIFO or arm a flag clear.
Four deliberate bugs injected into a copy of the device (trigger table, RDF set, clear rule, CKS divider) are each
caught.

## What it does not show
* It is **not a MAME run**: the scheduler, device start/reset order, `devcb` and `address_map` are re-implemented
  here, and the CPU, INTC, the exception/vector wiring in `sh7709s.cpp` / `sh4comn.cpp` / `sh3comn.cpp`, and
  `midi_port_device` are not exercised. Those parts are only compile-checked against MAME master.
* A MAME-specific timing quirk is visible: `diserial` calls `tra_complete` while the stop bit is going out, so
  TEND (and the next FIFO transfer) comes up to a bit time before a real SCIF would set it.

## SCI (console) device
`run.sh` also builds `sci_mame_test.cpp` against the unmodified `sh7709s_sci.{h,cpp}` (62 checks): reset values, the console
init sequence and the immediate TXI, transmit with TDRE/TEND and 25.6 us bit timing (SCBRR = 15, Pphi = 20 MHz), a second byte
queued behind the first, TE = 0 aborting a frame, receive with RDRF, overrun (ORER), framing error and RE gating, interrupt
masks (ERI 1, RXI 2, TXI 4, TEI 8), MPBT, debugger reads. Five injected bugs (overrun flag, clear rule, TDRE return, TXI mask,
baud divisor) were each caught. The same limits apply as above.
