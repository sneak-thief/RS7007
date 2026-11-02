# SH-3 block JIT

`src/sh3_jit.cpp` / `include/rs7000lcd/sh3_jit.hpp`: the SH-3 core translates code blocks to x86-64 machine code. It is
a port of the design of S-MU2000's SH-2 JIT (`src/mame/cpu/sh2_jit.cpp`, BSD-3-Clause, tarboh) and uses its assembler
and executable-memory helpers unchanged (`third_party/s-mu2000/src/compat/x64asm.h`, `exec_mem.h`).

**Result: the cold boot runs at 6.3x real time instead of 1.34x (interpreter) on the project's 2-vCPU VM, and every
output is byte-identical**: the same WAV, the same LCD PNG and the same console/statistics log as the interpreter and
as the previous release (only the `speed:`/`jit:` lines differ).

| 460 M instructions (11.5 s of unit time), cold boot + 3 key presses | wall time | x real time | CPU time |
|---|---|---|---|
| previous release (interpreter) | 10.37 s | 1.11x | 9.96 s |
| this release, `--no-jit` (interpreter; TRAPA no longer thrown, see below) | 8.59 s | 1.34x | 8.19 s |
| this release, JIT (default) | 1.84 s | **6.26x** | 1.54 s |

## Switches

* On by default on x86-64 hosts (Linux, WSL2, macOS Intel, Windows x64) and arm64 hosts (Linux arm64, Apple Silicon).
  Not on iOS / iPadOS, which does not allow running generated code: there the build leaves the JIT out and the SH-3 is
  interpreted (README_IOS.md); `-DRS7000_NO_JIT` does the same on any host.
  Other hosts use the interpreter.
* `rs7000_boot --no-jit`, or `RS7000_JIT=0` in the environment, runs the interpreter only (for A/B checks).
* `Sh3Cpu::set_jit(bool)`, `jit_on()`, `jit_stats()`. The harness prints a `jit:` line after `speed:`.
* The JIT is not used while hooks or breakpoints are set (`--pc-log`, `--break`), while a bus logger is set, or while
  the MMU is on (MMUCR.AT); the interpreter runs then. The RS7000 OS never turns the MMU on.

## What is taken from S-MU2000, and what had to change

| S-MU2000 SH-2 JIT | SH-3 JIT here | Why |
|---|---|---|
| Blocks up to a branch, max 48 instructions | Up to a branch, a 4 KB page end or 64 instructions | Pages are the unit of invalidation |
| Common instructions emitted directly, the rest call the interpreter's `execute_one` | Same: ~75 instruction forms native (moves, ALU, compares, shifts, T-bit ops, MAC-register moves, every MOV addressing mode, PC-relative loads, stack push/pop of PR/MACH/MACL/GBR, BT/BF, BRA/BSR/JMP/JSR/RTS/BRAF/BSRF with their delay slot); everything else calls `Sh3Jit::exec_one` = `Sh3Cpu::exec` for that one instruction | |
| Delay slots always interpreted | Delay slots native when the slot instruction is (target and PR taken/written before the slot, as `Sh3Cpu::exec` does) | Branches are ~20 % of what the OS runs |
| Only program ROM is translated; never invalidated | SDRAM is translated (the loader copies the OS there); every translated page is **write-watched** on the bus: a store into it goes through `Sh3Bus::access`, which calls the JIT's hook, which drops that page's blocks (also in the middle of the running block, which then returns at once) | The OS runs from RAM |
| ROM and work RAM read directly | Memory goes through the bus's own fast-path page tables (`Sh3Bus::rd_table/wr_table`): plain RAM/ROM pages directly, anything else (devices, unresolved or watched pages, P4, unaligned, privilege violations) re-runs the whole instruction in the interpreter | One memory model for both |
| SH-2 exceptions | C++ exceptions (`Sh3Fault`) never unwind through generated code: the slow path re-runs the instruction before any register has been changed, helpers catch everything (non-SH exceptions are carried out and rethrown by `run_block`) | No unwind tables for JIT code |
| Cycle count | The instruction count is the emulator's clock (devices read it during accesses, `stall()` adds to it). It is exact at every helper call and at every exit; a block only starts if all its instructions start before the `run()` budget ends | Time slices end on exactly the same instruction as in the interpreter |
| `next_block` chaining stub | Each exit has a cache cell (target pc, block, generation): a hit jumps straight into the next block's body; a miss asks `Sh3Jit::chain_lookup` (already-translated blocks only) and fills the cell. Cells are invalidated together by a generation counter when anything is dropped | ~90 % of block transitions stay in generated code |
| Interrupts at block boundaries | Interrupt acceptance is checked by `run()` before a block is entered and, after every helper, the block returns if the interrupt controller's generation, SR.MD/RB/BL/IMASK, the MMU, sleep or a stop changed. Native instructions cannot change any of these, so this is exactly the interpreter's check before every instruction | |

## Correctness argument (why the outputs are identical)

* State lives in `Sh3Cpu` at all times (no register caching across instructions), so a helper sees exactly what the
  interpreter would.
* A native memory instruction changes nothing until its fast-path checks have passed; otherwise the interpreter runs it,
  including address errors, P4 core registers, the on-chip INTC window (0xA4000000 must not be plain memory; checked) and
  every device access.
* `count_` is caught up (`pending` native instructions) before any helper and at every exit; the slow path's
  bookkeeping restores the same pending count at its join.
* `last_pc_`, `cur_pc_`, `cur_op_`, `branch_pc_` are stored at native exits as the interpreter leaves them.
* Changes behind the bus's back (`Sh3Bus::memory()`, new mappings, fast path switched) bump bus epochs; the JIT flushes.
  `Sh3Bus::memory_view()` is the new read-only accessor (the harness's periodic SRAM save uses it, so saves do not flush).

## Tests

`tests/jit_tests.cpp` (`ctest`, 13th suite):
* **Differential fuzzing**: random SH-3 programs (biased to the native set, with every branch kind and delay slot, every
  memory form, device/unaligned/P1/P2/P4 pointers, SR and bank changes, TRAPA, illegal opcodes, SLEEP, stores into the
  code) run on a JIT CPU and an interpreter CPU in random time slices (1 to 2000 instructions). After every slice the
  whole CPU state, TLB, RAM, bus statistics and the device access log (with the instruction count at every access) must
  match. A device register raises/lowers IRL from inside a block, another one stalls the CPU. 60 programs by default
  (~10 M instructions); `JIT_FUZZ_PROGRAMS=N` for a soak (1500 programs ran clean).
* Targeted: self-modifying code in the running block, budgets that end inside a block, an address error inside a block,
  an interrupt raised by a store inside a block, `memory()` vs `memory_view()`, chaining into a page whose code changed,
  P4 accesses with RAM mapped behind them, stats and switching off.
* The suite was checked against planted bugs (a wrong condition code, a wrong count fix-up, a wrong PR, a missed SR
  check, a missed interrupt check, no chain invalidation, no P4 check, a register written before its store): every
  planted bug fails it.
* Plus the existing suites (which now run with the JIT on), `scripts/cold_boot_check.sh`, and the byte-identical cold
  boot comparison above.

## Also in this change

* `TRAPA` is taken directly instead of being thrown as a C++ exception (the kernel calls TRAPA ~50 000 times per second
  of unit time; the throw/unwind cost microseconds each and was 24 % of the JIT build's time). Same effect, both modes.
* `Sh3Cpu`'s constructor and destructor are out of line (the JIT is an incomplete type in the header); `Sh3Cpu` is not
  copyable (it never was meant to be).

## Interrupt entry/exit, division and BT/S (2026-10-28)

The profile of a running song (AUTOLD, steady state) showed the interpreter at 18 % and the dispatcher at 9 % of the
host time, almost all of it from three kinds of code: the kernel's interrupt entry/exit (~42 000 interrupts per second
of unit time), the C library's software division (`DIV0S`/`DIV1`/`ROTCL` loops) and `BT/S`/`BF/S` loops. Now native:

| | Instructions | How |
|---|---|---|
| Division | `DIV0S`, `DIV1`, `ROTCL`, `ROTCR` | `DIV1` inline (Q/M/T as the interpreter computes them); `DIV1 Rn,Rn` calls the interpreter. `ROTCL/ROTCR` = x86 `rcl/rcr` through CF |
| Delayed conditional branches | `BT/S`, `BF/S` with a native slot | Target and condition taken before the slot, as `Sh3Cpu::exec` does; not taken = the slot runs as the next instruction |
| Control registers (privileged mode only) | `STC SR/VBR/SSR/SPC/GBR/Rm_BANK,Rn`, `LDC Rm,VBR/SSR/SPC/Rn_BANK`, `STC.L ...,@-Rn`, `LDC.L @Rm+,...`, `CLRMAC`, `CLRS`, `SETS` | Plain moves; in user mode they stay interpreted (privilege exception) |
| SR writes | `LDC Rm,SR`, `LDC.L @Rm+,SR`, `RTE` | `Sh3Jit::set_sr_go_on` writes SR (bank swap included) and the block goes on unless SR.MD changed or an interrupt is pending; then it exits exactly as before. `RTE` is native when its slot is: PC = SPC and SR = SSR taken before the slot, SR set after it |
| Other ALU forms | `ADDC/ADDV/SUBC/SUBV/NEGC`, `DMULS/DMULU`, `SHAD/SHLD`, `CMP/STR` | `exec_alu`: one direct interpreter call without the exit checks (they cannot change SR.MD/BL/IMASK, raise an exception or touch memory) |

Results, AUTOLD (62.5 s of unit time, 2.5 G instructions, unpaced, 2-vCPU VM), WAV and MIDI OUT byte-identical to the
previous build:

| | previous | now |
|---|---|---|
| wall time / x real time | 13.3 s / 4.69x | 9.7 s / **6.42x** |
| CPU (SH-3 side) | 9.71 s | 6.24 s |
| instructions via the interpreter (static, per block) | 17 604 | 301 |
| block runs from the dispatcher | 64.2 M | 3.6 M |
| helper calls | 175.4 M | 41.7 M |

Steady-state host time per second of unit time (Linux `perf`, 8 s sampled 12 s into the song):

| | previous | now |
|---|---|---|
| SH-3 compiled code | 73.7 ms | 67.3 ms |
| SH-3 interpreter | 38.6 ms | 4.6 ms |
| SH-3 dispatch / block lookup | 18.3 ms | 6.8 ms |
| memory and bus routing | 7.1 ms | 3.6 ms |
| SWP30 voices, mixer, output | 36.7 ms | 37.4 ms |
| SWP30 effects (MEG JIT) | 28.9 ms | 27.6 ms |
| other (peripherals, LCD, built-ins, host) | 9.8 ms | 8.5 ms |
| **total** | **213 ms** | **156 ms** |

The SWP30 (voices + MEG, ~65 ms) is now about 42 % of the time; the SH-3 about 51 %.

Tools for this:
* `RS7000_PERF_MAP=1` (Linux) writes `/tmp/perf-PID.map`, so `perf report` names each block `sh3_<pc>_n<insns>`.
* `RS7000_JIT_OFF=N` switches groups of the new native forms off again (bit mask: 1 division/rotate, 2 `exec_alu`
  forms, 4 `BT/S`/`BF/S`, 8 control-register moves, 16 banked moves, 32 `LDC SR`/`RTE`), for bisecting a difference
  against the interpreter. Default 0.
* `jit_tests`: new case "native ALU / division instructions against the interpreter" (each form 8x in a row on random
  operands and flags, `Rn,Rn` forms included); the fuzzer's system section now also generates the control-register
  moves. 2000 fuzz programs (364 M instructions) ran clean.

## arm64 back end

`src/sh3_jit_a64.inc`, included by `sh3_jit.cpp` in place of the x86-64 emitter and `compile()` on `__aarch64__`. It
uses S-MU2000's `a64asm.h` and has the same structure as the x86-64 one: the same blocks, stubs, chaining cells,
`exec_one` helper and bookkeeping. Pinned registers: x19 = `Sh3Cpu*`, x20 / x21 = the bus read / write page tables,
w22 = a dynamic branch target across its delay slot, w4-w15 / w23-w26 = the guest register cache (below).

Beyond the x86-64 set, it translates the instructions that dominate the RS7000 kernel's helper calls: banked
`STC`/`LDC`/`STC.L`/`LDC.L` (`Rn_BANK`), `STC` of SR/VBR/SSR/SPC, `STC.L`/`LDC.L`/`LDC` of SR/VBR/SSR/SPC (except the
writes to SR itself), `ROTCL`, `ROTCR`, `DIV1`, and `BT/S`/`BF/S` with a native delay slot. That cuts helper calls in
the 30 s test below from 60 M to 23 M. Block exits do not inline the chaining check: they BL to one shared routine at
the start of the code buffer, which jumps into the next block or returns to the exit.

**`a64::emitter::encode_bitmask` accepts values that are not a replicated pattern.** It only compares the first two
elements, so `0x22` is encoded as the bitmask immediate `0x22222222`. The differential fuzzing found it through
`AND/OR/XOR #imm,R0`. This back end therefore loads variable logical immediates into a register, and uses the
bitmask forms only for fixed masks that are genuine bitmask immediates. (Worth fixing upstream in S-MU2000.)

Checked the same way as the x86-64 back end: `jit_tests` 199/199 on arm64 (Linux, in a container on Apple Silicon).
A 30 s run (cold boot plus 16 channels of chords over MIDI, 1921 key-ons) renders a byte-identical WAV and LCD PNG
with `RS7000_JIT=0` and `=1`.

| 30 s of unit time, 1.2 G instructions | CPU time |
|---|---|
| Apple M-series, Linux arm64 container, interpreter | 10.3 s |
| Same, arm64 JIT | 2.5 s |
| Ableton Move (Cortex-A72, 1.5 GHz), interpreter | 84 s |
| Same, arm64 JIT | 35.6 s |
| Same, arm64 JIT with the register cache | 31.8 s |

On the A72 the generated code runs at about 33 cycles per SH-3 instruction. `perf` shows about 19 L1 instruction-cache
misses per 1000 instructions, and 16.5 M block entries from `run()`: every SR write ends the block.

### Register cache (arm64)

Guest R0-R15 live in w4-w15 and w23-w26 within a block. A register is loaded on first use and written back only when
something outside the block's code can look at `Sh3Cpu::s_`:

* before a helper call, after which the cache is dropped (the helper may change any register);
* at a block exit or chain, before the split of a conditional branch so that both sides agree;
* on a memory slow path: the stub writes back what was dirty when the instruction started, runs the instruction in the
  interpreter, then reloads what the fast path has cached at the join. Fast paths write no guest register before
  their last check, so the stub always starts from the instruction's own starting state.

The same `jit_tests` and byte-identical 30 s check pass. On the A72 it is a modest gain (35.6 s -> 31.8 s CPU time). The
instruction count barely changes: the time goes to block dispatch and instruction-cache misses on the kernel path, not
to the register traffic.

## Not done / limits

* x86-64: no register allocation; every native instruction loads and stores guest registers in memory. The arm64 back
  end caches R0-R15 in host registers within a block (below). The x86-64 one has too few spare registers to do the same
  simply.
* A change of SR.MD, or an SR change while an interrupt is pending, still ends the block (see "Interrupt entry/exit"
  below). TRAPA and device (MMIO) accesses still go through the interpreter.
* The same rule covers SR writes made in a helper (`exec_one`): the arm64 back end's `LDC Rm,SR`, `LDC.L @Rm+,SR` and
  `RTE`, and on both back ends `TRAPA` and the exception entry. With no interrupt pending and SR.MD unchanged the
  SR / INTC watch is re-armed and the block goes on or chains, as `Sh3Jit::set_sr_go_on` does for the x86-64 natives.
  On arm64 that took the dense MIDI workload from 18.2 M returns to the dispatcher to 0.5 M.
* Code executed from flash (devices on the bus) and from pages written to more than 64 times is interpreted.
