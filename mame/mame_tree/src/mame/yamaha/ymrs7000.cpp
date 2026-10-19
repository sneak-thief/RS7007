// license:BSD-3-Clause
// copyright-holders:
/***************************************************************************

    Yamaha RS7000 Music Production Studio

    WORK IN PROGRESS.  Boots no further than the OS's kernel hand-off because
    the kernel (flash 0x000000-0x01ffff) is not in the V1.22 update file, and
    all ROM dumps are NO_DUMP below.  Everything in here describes hardware as
    far as it has been established; evidence tags:

      [S] read from the schematics / service manual
      [F] seen in the V1.22 firmware (0532OS_.PGM), by census, disassembly, or
          by running it on a separate emulator (the RS7007 project)
      [O] stated by the owner of a unit
      [I] inferred, not verified

    Hardware
    --------
    IC4   Hitachi HD6417709 SH7709S, 80 MHz [O]: 10 MHz crystal x8. Pphi comes
          out at 20 MHz: the OS's serial settings give exactly 31250 baud on
          the MIDI ports with it [F][I]. Firmware is big-endian [F].
    IC23  HY57V653220B 64 Mbit SDRAM, 32-bit, on CS3 [S] -> 8 MB.
          The OS never touches the bus-controller registers [F]: the kernel
          configures them.
    IC37  16M flash "program 1" (kernel + OS)           CS0 +0x000000 [S][F]
    IC79  16M flash "program 2" (resources)             CS0 +0x200000 [S][F]
    IC93  16M mask ROM "style" (Yamaha XZ81310)         CS0 +0x400000 [S][F]
    IC59  SWP30B; IC65 WAVE-L + IC68 WAVE-H mask ROMs (8 MB each) [S]
    IC58  OKI M514260C-60J, 256K x 16 DRAM = the SWP30's reverb RAM [S][O]
    IC74/IC77  4 MB of sample DRAM soldered on, plus two 72-pin SIMM sockets
          on the wave bus [O]. With 2 x 32 MB SIMMs the soldered 4 MB is
          ignored [O]: 64 MB of sample RAM at SWP30 word address
          0x1000000-0x1ffffff [F] (see below).
    IC57  "SSI" gate array SLA512TH [O] (customer logic, no public datasheet; the
          registers can only be inferred from firmware use); shares SWP-RES [S][O]
    IC63  "SMI" memory interface (RAS/bank decode for sample DRAM) [S][I]
    IC71  CPLD (SIMM RAS/CAS steering) [S]
    IC54  SED1335F0B + IC50 32 KB VRAM, 240x64 LCD [S]
    IC34  128 KB SRAM, battery backed (IC25 M62021FP + CR2032) [S]

    Address decode ([S] from IC92 / IC39 / IC38; physical addresses)
    ----------------------------------------------------------------
    CS0  0x00000000  A22:A21 -> /ROM1 /ROM2 /ROM3, 4th slot NC; A23+ not
                     decoded, so the 8 MB block mirrors across Area 0 [I]
    CS3  0x0c000000  SDRAM
    CS5  0x14000000  16-bit [I], A20:A18 -> 256 KB slots
         +0x000000 /SWP30    SWP30B registers (8 KB, halfword) [F]
         +0x040000 /SSI      SSI registers (halfword, offsets < 0x800 used) [F]
         +0x080000 /LCDC     SED1335, D0-D7 only (low byte lane) [S]:
                             +0 status r / data w, +2 data r / cmd w [F]
         +0x100000 LED-S     write-only halfword latch [F]
         +0x140000 LED-D     write-only halfword latch [F]
         +0x180000 SW-S      write-only halfword latch [F]
    CS6  0x18000000  8-bit [I] (SRAM A0 is wired straight to CPU A0)
         +0x000000 /SRAM     128 KB, mirrors every 128 KB in its slot [I]
         +0x040000 /SMI      eight write-only byte registers [F]
         +0x080000 SmartMedia data port (SM_RD/SM_WR strobes) [S][F]
         +0x0c0000 SmartMedia control latch, write-only [S][F]
                     bit0 /WP(high=writable) bit1 /CE bit2 ALE bit3 CLE;
                     firmware keeps bits 5:4 and uses low nibble 2/1/5/9 =
                     idle/data/address/command
         +0x100000 SW-IN     switch matrix read-back
         +0x140000 digital-audio control latch (ATEB1 / AIEB1) [I]

    Wiring that matters to the driver
    ---------------------------------
    - SWP-RES: CPU CAS2L/PTE6 -> SWP30B pin 234 (reset input, ICN) and IC57 pin 45
      (ICN) [O]. Treated as active HIGH [I]: the real boot loader sets PE6 at
      once (PEDR = 0xC0), holds it ~32 ms, clears it (0x80) and only then programs
      the chip [F]; the name's N may be inverted by IC57. (Was active low before
      the real dumps were available.)
    - MIDI: RXD1 (pin 172) = MIDI IN, TXD1 (pin 166) = MIDI OUT A, TXD2
      (pin 168) = MIDI OUT B [S][O]; SCK1/SCK2/RTS2/RXD0 are NC. These are the
      SH7709S's two FIFO serial channels (SCIF1 at 0xA4000140, SCIF2 at
      0xA4000150), modelled by sh7709s_scif_device in the SH7709S core. Pphi =
      CPU clock / 4 = 20 MHz gives exactly 31250 baud with the OS's SCBRR [F][I].
      Interrupts: SCIF1 vectors 0x880-0x8e0 / IPRE bits 11-8, SCIF2 vectors
      0x900-0x960 / IPRE bits 7-4 (ERI, RXI, BRI, TXI in that order).
    - SmartMedia status on port C: the firmware reads bit 1 = card present,
      bit 2 = busy (high), bit 3 = write protect [F]. The schematic notes
      SM_INS/SM_BUSY/SM_PRT on PTC0-2 behind IC53 inverters [S]; the two
      disagree, and by the owner's decision the firmware's view is what is
      modelled: the emulation does exactly what the firmware expects.
    - IC29 (74LV245, T/R and OE grounded: B -> A) sits between the board and
      the CPU [O][S]: RES-A -> RESETP, IC57 IRQN ("SSI-IRQ") -> IRQ0, SPC-IRQ
      -> IRQ1, LP (the LCD line pulse) -> IRQ2, PTE7 -> DAC-RES, DIRCDO ->
      PTG3 (an input). PTE4/PTE5 reach nothing on this buffer. None of the
      interrupts are wired here yet (no SSI model; sed1330 has no LP output).
    - DAC-RES is on PE7 (not PTG3 as first assumed). Four rotary encoders RE1-RE4 on
      PTF0-7 / PINT8-15 [S]. Reset comes from IC25 (RES / /RES) [S][I].

    Sample RAM [F]
    --------------
    The OS probes the chip's wave bus at word addresses 0x1000000 and
    0x1800000 and ends with a (start, size) pair that always satisfies
    start + size = 0x2000000: sample RAM sits at the TOP of the window.
    5 outcomes: 4 MB (start 0x1f00000), 12, 20, 36 and 64 MB (start
    0x1000000). With the owner's 2 x 32 MB SIMMs it is 64 MB. Map below is
    that configuration.

    Dumps needed (names are placeholders; see NO_DUMP below)
    --------------------------------------------------------
    ic37.bin ic79.bin  2 MB each, x16 reads. Check byte order with the anchors
                       from the V1.22 file ("1.22" at 0x20000 in the first).
    ic93.bin           2 MB. Run style_rom_check.py (sum must be 0xaa55).
    ic65.bin ic68.bin  8 MB each. Run wave_interleave_check.py to confirm that
                       WAVE-L is the low half (MU-100 loads its first ROM at
                       offset 0 and its second at offset 2, the assumption
                       used here [I]).

    Open items: SSI register meanings; the other SIMM combinations (the
    standalone emulator's SMI-keyed sample-RAM view, which makes the OS's
    12/20/36 MB probe outcomes reachable, is not ported: the sample RAM here
    is a flat 64 MB, for which the probe gives 0x20); panel scan; encoders;
    kernel dump; DAC (AK4393) control.

***************************************************************************/

#include "emu.h"

#include "cpu/sh/sh7709s.h"
#include "cpu/sh/sh3comn.h"   // SH3_PORT_x numbers for the AS_IO port space
#include "bus/midi/midi.h"
#include "machine/nvram.h"
#include "machine/smartmed.h"
#include "sound/swp30.h"
#include "video/sed1330.h"

#include "emupal.h"
#include "screen.h"
#include "speaker.h"


namespace {

class rs7000_state : public driver_device
{
public:
	rs7000_state(const machine_config &mconfig, device_type type, const char *tag) :
		driver_device(mconfig, type, tag),
		m_maincpu(*this, "maincpu"),
		m_swp30(*this, "swp30"),
		m_lcdc(*this, "lcdc"),
		m_smartmedia(*this, "smartmedia")
	{ }

	void rs7000(machine_config &config);

protected:
	virtual void machine_start() override ATTR_COLD;
	virtual void machine_reset() override ATTR_COLD;

private:
	required_device<sh7709s_device> m_maincpu;
	required_device<swp30_device> m_swp30;
	required_device<sed1330_device> m_lcdc;
	required_device<smartmedia_image_device> m_smartmedia;

	u16 m_ssi[0x1000];
	u16 m_led_s, m_led_d, m_sw_s;
	u8 m_smi[8];
	u8 m_sm_ctrl;
	u8 m_dig_ctrl;
	u8 m_port_e;

	void map(address_map &map) ATTR_COLD;
	void port_map(address_map &map) ATTR_COLD;
	void swp30_map(address_map &map) ATTR_COLD;
	void lcdc_map(address_map &map) ATTR_COLD;
	void palette_init(palette_device &palette);

	// On-chip GPIO. The core forwards PxDR accesses to AS_IO at SH3_PORT_x
	// as 64-bit accesses; the pin value is in the low byte (sh3comn.cpp).
	u64 port_c_r();
	u64 port_e_r();
	u64 port_f_r();
	u64 port_g_r();
	void port_c_w(u64 data);
	void port_e_w(u64 data);
	void port_g_w(u64 data);

	// CS5 (halfword)
	u16 ssi_r(offs_t offset);
	void ssi_w(offs_t offset, u16 data, u16 mem_mask);
	void led_s_w(u16 data);
	void led_d_w(u16 data);
	void sw_s_w(u16 data);

	// CS6 (byte)
	void smi_w(offs_t offset, u8 data);
	u8 sm_data_r();
	void sm_data_w(u8 data);
	void sm_ctrl_w(u8 data);
	u8 sw_in_r();
	void dig_ctrl_w(u8 data);
};


void rs7000_state::machine_start()
{
	std::fill(std::begin(m_ssi), std::end(m_ssi), 0);
	std::fill(std::begin(m_smi), std::end(m_smi), 0);
	m_led_s = m_led_d = m_sw_s = 0;
	m_sm_ctrl = 0;
	m_dig_ctrl = 0;
	m_port_e = 0;

	save_item(NAME(m_ssi));
	save_item(NAME(m_led_s));
	save_item(NAME(m_led_d));
	save_item(NAME(m_sw_s));
	save_item(NAME(m_smi));
	save_item(NAME(m_sm_ctrl));
	save_item(NAME(m_dig_ctrl));
	save_item(NAME(m_port_e));
}

void rs7000_state::machine_reset()
{
	// PEDR comes up as 0, so PE6 = SWP-RES is low: the SWP30 runs until the boot
	// loader raises PE6 (reset asserted) and drops it again [F][I].
	m_port_e = 0;
	m_swp30->set_input_line(INPUT_LINE_RESET, CLEAR_LINE);
}


void rs7000_state::palette_init(palette_device &palette)
{
	// Green-backlit STN panel: pen 0 = unlit, pen 1 = lit (same colours as the RS7007 project's virtual panel)
	palette.set_pen_color(0, rgb_t(0xb4, 0xc8, 0x8c));
	palette.set_pen_color(1, rgb_t(0x1e, 0x2a, 0x14));
}


// ---------------------------------------------------------------- CS5 ----

u16 rs7000_state::ssi_r(offs_t offset)
{
	// 84 distinct offsets in 0x000-0x7fe are referenced by the OS [F].
	if(!machine().side_effects_disabled())
		logerror("%s: ssi_r %03x -> %04x\n", machine().describe_context(), offset * 2, m_ssi[offset & 0xfff]);
	return m_ssi[offset & 0xfff];
}

void rs7000_state::ssi_w(offs_t offset, u16 data, u16 mem_mask)
{
	COMBINE_DATA(&m_ssi[offset & 0xfff]);
	logerror("%s: ssi_w %03x <- %04x\n", machine().describe_context(), offset * 2, data);
}

void rs7000_state::led_s_w(u16 data)
{
	m_led_s = data;
	logerror("%s: LED-S <- %04x\n", machine().describe_context(), data);
}

void rs7000_state::led_d_w(u16 data)
{
	m_led_d = data;
	logerror("%s: LED-D <- %04x\n", machine().describe_context(), data);
}

void rs7000_state::sw_s_w(u16 data)
{
	m_sw_s = data;
	logerror("%s: SW-S <- %04x\n", machine().describe_context(), data);
}


// ---------------------------------------------------------------- CS6 ----

void rs7000_state::smi_w(offs_t offset, u8 data)
{
	// 8 registers x 6 data bits, write-only [S]; meanings unknown.
	m_smi[offset & 7] = data;
	logerror("%s: smi_w %d <- %02x\n", machine().describe_context(), offset & 7, data);
}

u8 rs7000_state::sm_data_r()
{
	return m_smartmedia->data_r();
}

void rs7000_state::sm_data_w(u8 data)
{
	// CLE high = command cycle, ALE high = address cycle, else data [S][F].
	if(m_sm_ctrl & 0x08)
		m_smartmedia->command_w(data);
	else if(m_sm_ctrl & 0x04)
		m_smartmedia->address_w(data);
	else
		m_smartmedia->data_w(data);
}

void rs7000_state::sm_ctrl_w(u8 data)
{
	// bit0 /WP (high = writable), bit1 /CE, bit2 ALE, bit3 CLE. The nand_device has no
	// pins for WP/CE, so only ALE/CLE steer the data port.
	m_sm_ctrl = data;
}

u8 rs7000_state::sw_in_r()
{
	// Switch matrix read-back; polarity unknown. 0xff = nothing pressed [I].
	if(!machine().side_effects_disabled())
		logerror("%s: SW-IN read (scan %04x)\n", machine().describe_context(), m_sw_s);
	return 0xff;
}

void rs7000_state::dig_ctrl_w(u8 data)
{
	// Drives DIRCCK DIRCLD DITCNTR DITCLD DITCIN DINSEL [S]; address is inferred [I].
	m_dig_ctrl = data;
	logerror("%s: digital-audio control <- %02x\n", machine().describe_context(), data);
}


// ------------------------------------------------------------------ GPIO --

u64 rs7000_state::port_c_r()
{
	// What the firmware reads from PCDR (0xA4000124) [F]: bit 1 = card present,
	// bit 2 = busy (high), bit 3 = write protect. The schematic's PTC0-2 with
	// inverters disagrees [S]; see the header.
	u8 data = 0;
	if(m_smartmedia->is_present())
		data |= 0x02;
	if(m_smartmedia->is_busy())
		data |= 0x04;
	if(m_smartmedia->is_protected())
		data |= 0x08;
	return data;
}

u64 rs7000_state::port_e_r()
{
	return m_port_e;
}

u64 rs7000_state::port_f_r()
{
	// PTF0-7 = rotary encoders RE1-RE4 (two phases each) [S]. Idle = all high.
	return 0xff;
}

u64 rs7000_state::port_g_r()
{
	// PTG0/1 = JACKIN-L/R [S]. Nothing plugged in; polarity untraced.
	return 0xff;
}

void rs7000_state::port_c_w(u64 data)
{
	logerror("%s: PTC <- %02x\n", machine().describe_context(), u8(data));
}

void rs7000_state::port_e_w(u64 data)
{
	const u8 old = m_port_e;
	m_port_e = u8(data);

	// PE6 = SWP-RES to SWP30B pin 234 and IC57 pin 45; high = reset asserted [O][I]
	// (the boot loader pulses it high for ~32 ms, then programs the chip with it low).
	if((old ^ m_port_e) & 0x40)
		m_swp30->set_input_line(INPUT_LINE_RESET, (m_port_e & 0x40) ? ASSERT_LINE : CLEAR_LINE);

	// PE7 = DAC-RES through IC29 [O][S]. PE4/5/7 are toggled in a bit-bang pattern
	// by a routine at flash 0x194700 [F] (perhaps a serial control bus for the DAC
	// module, with PE7 doubling as its reset); not identified yet.
	if((old ^ m_port_e) & 0xbf)
		logerror("%s: PTE <- %02x\n", machine().describe_context(), m_port_e);
}

void rs7000_state::port_g_w(u64 data)
{
	// PTG3 is an input (DIRCDO via IC29) [O][S]; writes are logged only.
	logerror("%s: PTG <- %02x\n", machine().describe_context(), u8(data));
}

void rs7000_state::port_map(address_map &map)
{
	// 64-bit data, 8-bit address granularity (sh4.cpp: m_io_config).
	map(SH3_PORT_C, SH3_PORT_C + 7).rw(FUNC(rs7000_state::port_c_r), FUNC(rs7000_state::port_c_w));
	map(SH3_PORT_E, SH3_PORT_E + 7).rw(FUNC(rs7000_state::port_e_r), FUNC(rs7000_state::port_e_w));
	map(SH3_PORT_F, SH3_PORT_F + 7).r(FUNC(rs7000_state::port_f_r));
	map(SH3_PORT_G, SH3_PORT_G + 7).rw(FUNC(rs7000_state::port_g_r), FUNC(rs7000_state::port_g_w));
}


// ----------------------------------------------------------- memory maps --

void rs7000_state::map(address_map &map)
{
	// Physical addresses. Accesses at or above 0x80000000 (P1/P2/P3) are masked with
	// SH34_AM (0x1fffffff) before reaching this map (sh4.cpp), so the firmware's
	// 0xA4000124-style addresses land on the on-chip registers and no mirrors are needed.

	// CS0: three 2 MB ROMs; A23-A25 are not decoded [I]
	map(0x00000000, 0x001fffff).rom().region("maincpu", 0x000000).mirror(0x03800000);
	map(0x00200000, 0x003fffff).rom().region("maincpu", 0x200000).mirror(0x03800000);
	map(0x00400000, 0x005fffff).rom().region("maincpu", 0x400000).mirror(0x03800000);

	// CS3: IC23 SDRAM, 8 MB
	map(0x0c000000, 0x0c7fffff).ram();

	// CS5
	map(0x14000000, 0x14001fff).m(m_swp30, FUNC(swp30_device::map));
	map(0x14040000, 0x14041fff).rw(FUNC(rs7000_state::ssi_r), FUNC(rs7000_state::ssi_w));
	// SED1335: D0-D7 only, so the registers are in the low byte lane (odd byte
	// address on this big-endian bus); A0 of the chip is CPU A1 [S].
	map(0x14080001, 0x14080001).rw(m_lcdc, FUNC(sed1330_device::status_r), FUNC(sed1330_device::data_w));
	map(0x14080003, 0x14080003).rw(m_lcdc, FUNC(sed1330_device::data_r), FUNC(sed1330_device::command_w));
	map(0x14100000, 0x14100001).w(FUNC(rs7000_state::led_s_w));
	map(0x14140000, 0x14140001).w(FUNC(rs7000_state::led_d_w));
	map(0x14180000, 0x14180001).w(FUNC(rs7000_state::sw_s_w));

	// CS6
	map(0x18000000, 0x1801ffff).ram().share("sram").mirror(0x20000);
	map(0x18040000, 0x18040007).w(FUNC(rs7000_state::smi_w));
	map(0x18080000, 0x18080000).rw(FUNC(rs7000_state::sm_data_r), FUNC(rs7000_state::sm_data_w));
	map(0x180c0000, 0x180c0000).w(FUNC(rs7000_state::sm_ctrl_w));
	map(0x18100000, 0x18100000).r(FUNC(rs7000_state::sw_in_r));
	map(0x18140000, 0x18140000).w(FUNC(rs7000_state::dig_ctrl_w));
}

void rs7000_state::swp30_map(address_map &map)
{
	// Wave ROM: IC65 (low half) + IC68 (high half) form 4M x 32-bit words [S][I].
	// The SWP30 wave space is 32 bits wide with 25 address bits and the address
	// unit is one 32-bit word, so these are WORD addresses, as in ymmu100.cpp.
	map(0x000000, 0x3fffff).rom().region("swp30", 0);

	// Sample RAM: 2 x 32 MB SIMMs = 64 MB, the soldered 4 MB (IC74/IC77) ignored [O].
	// The OS puts RAM at the top of the 0x1000000-0x1ffffff window [F]; smaller
	// configurations would start higher (4 MB: 0x1f00000, 36 MB: 0x1700000).
	map(0x1000000, 0x1ffffff).ram();

	// The reverb space (18 address bits x 16 bits, 512 KB = IC58) needs nothing here:
	// swp30.cpp gives AS_REVERB (== AS_IO) its own default RAM map.
}


void rs7000_state::lcdc_map(address_map &map)
{
	map.global_mask(0x7fff);
	map(0x0000, 0x7fff).ram();
}


// ----------------------------------------------------------- machine -----

void rs7000_state::rs7000(machine_config &config)
{
	// 10 MHz crystal x 8 = 80 MHz [O]. The constructor's endianness argument
	// defaults to little and the V1.22 firmware is big-endian [F].
	//
	// The core models cache and bus timing (WCR1, MCR/SDRAM bank and precharge)
	// from the BSC registers, so the kernel's bus setup matters for timing as
	// well as for function.
	SH7709S(config, m_maincpu, 10_MHz_XTAL * 8, ENDIANNESS_BIG);
	m_maincpu->set_addrmap(AS_PROGRAM, &rs7000_state::map);
	m_maincpu->set_addrmap(AS_IO, &rs7000_state::port_map);

	// IC34, backed by the CR2032. Tag matches the .share("sram") above.
	NVRAM(config, "sram", nvram_device::DEFAULT_ALL_0);

	SPEAKER(config, "speaker", 2).front();

	SWP30(config, m_swp30);
	m_swp30->set_addrmap(AS_DATA, &rs7000_state::swp30_map);   // wave ROM / sample RAM bus (as ymmu100.cpp)
	m_swp30->add_route(0, "speaker", 1.0, 0);
	m_swp30->add_route(1, "speaker", 1.0, 1);

	// 240x64 monochrome LCD driven by the SED1335 (4-bit panel bus) [S]
	auto &palette = PALETTE(config, "palette", FUNC(rs7000_state::palette_init), 2);

	auto &screen = SCREEN(config, "screen").set_lcd();
	screen.set_refresh_hz(70);   // placeholder; set from SYSTEM SET parameters once captured
	screen.set_screen_update(m_lcdc, FUNC(sed1330_device::screen_update));
	screen.set_size(240, 64);
	screen.set_visarea(0, 240-1, 0, 64-1);
	screen.set_palette(palette);

	// 4 MHz resonator [S]. IC50 is a 32 KB VRAM.
	SED1330(config, m_lcdc, 4_MHz_XTAL);
	m_lcdc->set_screen("screen");
	m_lcdc->set_addrmap(0, &rs7000_state::lcdc_map);

	// Front-slot SmartMedia socket (3.3 V cards, 2-64 MB [I]).
	SMARTMEDIA(config, m_smartmedia);

	// MIDI: IN on SCIF1 RXD1, OUT A on SCIF1 TXD1, OUT B on SCIF2 TXD2 [S][O].
	MIDI_PORT(config, "mdin", midiin_slot, "midiin").rxd_handler().set(m_maincpu, FUNC(sh7709s_device::scif_rxd_w<0>));
	MIDI_PORT(config, "mdout_a", midiout_slot, "midiout");
	MIDI_PORT(config, "mdout_b", midiout_slot, "midiout");
	m_maincpu->scif_txd_cb<0>().set("mdout_a", FUNC(midi_port_device::write_txd));
	m_maincpu->scif_txd_cb<1>().set("mdout_b", FUNC(midi_port_device::write_txd));

	// TODO: SmartMedia polarity on port C, encoder quadrature on port F, panel scan,
	// AK4393 control.
}


INPUT_PORTS_START( rs7000 )
INPUT_PORTS_END


ROM_START( rs7000 )
	// CS0: IC37 | IC79 | IC93. x16 dumps from a little-endian programmer need
	// a word swap for the big-endian CPU; verify against the V1.22 anchors.
	ROM_REGION16_BE( 0x600000, "maincpu", 0 )
	ROM_LOAD16_WORD_SWAP( "ic37.bin", 0x000000, 0x200000, NO_DUMP )
	ROM_LOAD16_WORD_SWAP( "ic79.bin", 0x200000, 0x200000, NO_DUMP )
	ROM_LOAD16_WORD_SWAP( "ic93.bin", 0x400000, 0x200000, NO_DUMP )

	// Wave ROM: IC65 WAVE-L at offset 0, IC68 WAVE-H at offset 2 [I]
	ROM_REGION32_LE( 0x1000000, "swp30", ROMREGION_ERASE00 )
	ROM_LOAD32_WORD( "ic65.bin", 0x000000, 0x800000, NO_DUMP )
	ROM_LOAD32_WORD( "ic68.bin", 0x000002, 0x800000, NO_DUMP )
ROM_END

} // anonymous namespace


// TODO: confirm the release year (the V1.22 update is dated 2004).
SYST( 2001, rs7000, 0, 0, rs7000, rs7000, rs7000_state, empty_init, "Yamaha", "RS7000 Music Production Studio", MACHINE_NOT_WORKING | MACHINE_NO_SOUND )


/***************************************************************************

    Notes for the next steps

    MIDI.  Done in the SH7709S core (sh7709s_scif.{h,cpp}, ported from the
    RS7007 project's tested sh3_scif model): 16-byte FIFOs, SCSSR flags
    cleared by read-then-write-0, baud from SCBRR/SCSMR, ERI/RXI/BRI/TXI into
    the INTC (IPRE). Still to do: the SCI (0xFFFFFE80, the console, TX only
    here) is still the core's logging stub; break detection and DMA requests
    are not modelled on the SCIFs. The OS has not been run against any of it
    (the kernel that initialises it is not in the update file), so the
    interrupt wiring is unexercised.

***************************************************************************/
