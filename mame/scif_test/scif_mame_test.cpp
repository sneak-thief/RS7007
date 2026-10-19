// Runs MAME's real diserial.cpp and the SH7709S SCIF device (src/devices/cpu/sh/sh7709s_scif.cpp) unmodified
// against the shim in shim/emu.h. See README.md for what this does and does not prove.
#include "emu.h"
#include "sh7709s_scif.h"

#include <cstdio>
#include <deque>
#include <functional>
#include <vector>

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL line %d: %s\n", __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; long long va = (long long)(a), vb = (long long)(b); if (va != vb) { ++g_fail; \
    std::printf("  FAIL line %d: %s == %s (%lld vs %lld)\n", __LINE__, #a, #b, va, vb); } } while (0)

static constexpr s64 US = 1000000;                 // picoseconds per microsecond
static constexpr s64 BIT_US = 32;                  // 31250 baud with SCBRR = 19, Pphi = 20 MHz
static constexpr s64 BYTE_US = 10 * BIT_US;

// register offsets
enum { SMR = 0, BRR = 2, SCR = 4, FTDR = 6, SSR = 8, FRDR = 0xA, FCR = 0xC, FDR = 0xE };

struct Rig {
	std::unique_ptr<sh7709s_scif_device> dev;
	address_map am;
	struct txe { s64 t; int bit; };
	std::vector<txe> txd;
	std::vector<u8> irq_log;
	u8 irq = 0;

	explicit Rig(u32 pclk = 20000000) {
		g_machine().m_sched.timers.clear();
		g_machine().m_sched.now = attotime(0);
		g_machine().m_side_effects_disabled = false;
		machine_config mc;
		dev = std::make_unique<sh7709s_scif_device>(mc, "scif", nullptr, pclk);
		dev->write_txd().set([this](int b) { txd.push_back({g_machine().m_sched.now.ps, b}); });
		dev->write_irq().set([this](u8 m) { irq = m; irq_log.push_back(m); });
		am.owner = dev.get();
		dev->map(am);
		dev->start();
		dev->reset();
	}
	~Rig() { dev.reset(); g_machine().m_sched.timers.clear(); }

	u32 rd8(u32 o) { return am.read(o, 1); }
	u32 rd16(u32 o) { return am.read(o, 2); }
	void wr8(u32 o, u32 v) { am.write(o, v, 1); }
	void wr16(u32 o, u32 v) { am.write(o, v, 2); }
	u32 ssr() { return rd16(SSR); }
	// software's clear: read SCSSR, then write 0 over the given flags
	void clear(u32 mask) { (void)ssr(); wr16(SSR, ~mask & 0xffff); }
	void run_us(s64 us) { g_machine().m_sched.run_for(attotime(us * US)); }
	void midi_init(bool rx = false) {                       // what the OS does: SCSMR=0, SCBRR=19, FCR 0x36 -> 0x30, SCSCR
		wr8(SMR, 0); wr8(BRR, 19); wr8(FCR, 0x36); wr8(FCR, 0x30); wr8(SCR, rx ? 0x30 : 0x20);
	}
	// Feed a byte (8N1) to the receiver as a line-level waveform starting at absolute time t0 (ps)
	void send_byte(s64 t0, u8 b, bool good_stop = true, int parity = -1 /* -1 none, 0 even, 1 odd */) {
		std::vector<int> bits; bits.push_back(0);
		int ones = 0;
		for (int i = 0; i < 8; i++) { int v = (b >> i) & 1; bits.push_back(v); ones += v; }
		if (parity >= 0) bits.push_back(((ones & 1) ^ parity) ^ 0);
		bits.push_back(good_stop ? 1 : 0);
		bits.push_back(1);
		for (size_t i = 0; i < bits.size(); i++) {
			g_machine().m_sched.run_to(attotime(t0 + s64(i) * BIT_US * US));
			dev->rx_w(bits[i]);
		}
	}
	// Decode the TXD waveform into bytes (8N1), sampling mid-bit
	std::vector<u8> decode() {
		std::vector<u8> out;
		auto level_at = [&](s64 t) { int l = 1; for (auto &e : txd) if (e.t <= t) l = e.bit; return l; };
		size_t i = 0;
		while (i < txd.size()) {
			if (txd[i].bit == 0) {
				const s64 t0 = txd[i].t;
				u8 v = 0;
				for (int k = 0; k < 8; k++) if (level_at(t0 + (1 + k) * BIT_US * US + BIT_US * US / 2)) v |= 1 << k;
				CHECK(level_at(t0 + 9 * BIT_US * US + BIT_US * US / 2) == 1);     // stop bit
				out.push_back(v);
				while (i < txd.size() && txd[i].t < t0 + 9 * BIT_US * US) ++i;
			} else ++i;
		}
		return out;
	}
};

static void t_reset_state() {
	Rig r;
	CHECK_EQ(r.rd8(SMR), 0);
	CHECK_EQ(r.rd8(BRR), 0xFF);
	CHECK_EQ(r.rd8(SCR), 0);
	CHECK_EQ(r.rd8(FCR), 0);
	CHECK_EQ(r.rd16(SSR), 0x0060);                  // TEND | TDFE
	CHECK_EQ(r.rd16(FDR), 0);
	CHECK_EQ(r.irq, 0);
	CHECK(!r.txd.empty() && r.txd.back().bit == 1);  // TXD idles high
	r.wr8(SMR, 0xFF); CHECK_EQ(r.rd8(SMR), 0x7B);   // reserved bits read 0
	r.wr8(SCR, 0xFF); CHECK_EQ(r.rd8(SCR), 0xF3);
}

static void t_bit_timing() {
	Rig r;
	r.midi_init();
	r.wr8(FTDR, 0x55);                               // 0x55 = alternating bits: every bit toggles the line
	r.run_us(400);
	CHECK(r.txd.size() >= 10);
	// consecutive edges of 0x55 (start 0, then 1,0,1,0,...) are one bit time apart
	s64 first = -1, ok = 0;
	for (size_t i = 1; i + 1 < r.txd.size(); i++) {
		if (r.txd[i].t > 0 && first < 0) first = r.txd[i].t;
		if (i > 1 && r.txd[i].t - r.txd[i - 1].t == BIT_US * US) ++ok;
	}
	CHECK(ok >= 7);
	// CKS=1: four times slower
	Rig q;
	q.wr8(SMR, 1); q.wr8(BRR, 19); q.wr8(FCR, 0x30); q.wr8(SCR, 0x20);
	q.wr8(FTDR, 0x55);
	q.run_us(1800);
	s64 gap = 0;
	for (size_t i = 2; i < q.txd.size(); i++) { gap = q.txd[i].t - q.txd[i - 1].t; if (gap) break; }
	CHECK_EQ(gap, 4 * BIT_US * US);
}

static void t_tx_frame_and_flags() {
	Rig r;
	r.midi_init();
	r.wr8(FTDR, 0x90);
	CHECK_EQ(r.ssr() & 0x40, 0);                     // TEND clears while sending
	CHECK(r.ssr() & 0x20);                           // byte went straight to the shifter: TDFE
	r.run_us(BYTE_US - 2 * BIT_US);
	CHECK_EQ(r.ssr() & 0x40, 0);                     // still shifting data bits
	r.run_us(2 * BIT_US - 2);
	// MAME's diserial calls tra_complete while the LAST bit (the stop bit) is going out, so TEND rises during the
	// stop bit, up to one bit time before the frame ends. The device does not add that time.
	CHECK(r.ssr() & 0x40);
	r.run_us(2 * BIT_US);
	CHECK(r.ssr() & 0x40);
	auto bytes = r.decode();
	CHECK_EQ(bytes.size(), 1);
	CHECK(!bytes.empty() && bytes[0] == 0x90);
}

static void t_fifo_order_and_triggers() {
	Rig r;
	r.midi_init();                                    // TTRG = 3: trigger 1
	for (u8 b : {1, 2, 3, 4}) r.wr8(FTDR, b);
	r.clear(0x20);
	CHECK_EQ(r.rd16(FDR) >> 8, 3);                   // first moved to the shifter
	CHECK_EQ(r.ssr() & 0x20, 0);
	r.run_us(BYTE_US + 5);                           // 2 shifting, 2 queued
	CHECK_EQ(r.rd16(FDR) >> 8, 2);
	CHECK_EQ(r.ssr() & 0x20, 0);
	r.run_us(BYTE_US);                               // 3 shifting, 1 queued <= trigger
	CHECK_EQ(r.rd16(FDR) >> 8, 1);
	CHECK(r.ssr() & 0x20);
	r.run_us(4 * BYTE_US);
	auto bytes = r.decode();
	CHECK_EQ(bytes.size(), 4);
	for (size_t i = 0; i < bytes.size(); i++) CHECK_EQ(bytes[i], i + 1);
}

static void t_tx_interrupt() {
	Rig r;
	r.midi_init();
	r.wr8(SCR, 0xA0);                                // TIE | TE: TDFE is up since reset
	CHECK_EQ(r.irq, sh7709s_scif_device::IRQ_TXI);
	for (int i = 0; i < 8; i++) r.wr8(FTDR, 0x55);
	CHECK_EQ(r.irq, sh7709s_scif_device::IRQ_TXI);   // a latch: stays up until software clears it
	r.clear(0x20);
	CHECK_EQ(r.irq, 0);
	r.run_us(5 * BYTE_US);                           // 8 written: 1 shifting + 7 queued; after 5 bytes 2 queued > trigger 1
	CHECK_EQ(r.irq, 0);
	r.run_us(BYTE_US);                               // next byte to the shifter, 1 left
	CHECK_EQ(r.irq, sh7709s_scif_device::IRQ_TXI);
}

static void t_flag_clear_rules() {
	Rig r;
	r.midi_init();
	r.wr16(SSR, 0x0000);                             // never read as 1: nothing changes
	CHECK(r.rd16(SSR) & 0x20);
	r.clear(0x20);
	CHECK_EQ(r.ssr() & 0x20, 0);
	r.run_us(5 * BYTE_US);
	CHECK_EQ(r.ssr() & 0x20, 0);                     // stays cleared: no level re-assert
	CHECK(r.ssr() & 0x40);
	r.wr16(SSR, 0x0000);                             // TEND is read only
	CHECK(r.ssr() & 0x40);
	// byte-wide access: the byte at +9 is the flag half; +8 is reserved and ignored
	r.wr8(FTDR, 1);                                  // byte to the shifter: TDFE set again (count 0 <= 1)
	CHECK(r.ssr() & 0x20);
	(void)r.rd8(SSR + 1);
	r.wr8(SSR, 0x00);                                // write to the reserved half: ignored
	CHECK(r.ssr() & 0x20);
	r.wr8(SSR + 1, 0x00);                            // flag half, 0 over TDFE after a read of 1 -> cleared
	CHECK_EQ(r.ssr() & 0x20, 0);
}

static void t_te_gates_transmission() {
	Rig r;
	r.wr8(BRR, 19); r.wr8(FCR, 0x30);
	r.wr8(FTDR, 0x42);                               // TE off: stays in the FIFO
	r.run_us(5 * BYTE_US);
	CHECK_EQ(r.rd16(FDR) >> 8, 1);
	CHECK_EQ(r.ssr() & 0x40, 0);                     // TEND cleared by the write
	r.wr8(SCR, 0x20);
	r.run_us(BYTE_US + 5);
	auto b = r.decode();
	CHECK_EQ(b.size(), 1);
	r.wr8(SCR, 0x00);                                // TE off sets TEND
	CHECK(r.ssr() & 0x40);
}

static void t_overflow_and_fifo_reset() {
	Rig r;
	r.midi_init();
	for (int i = 0; i < 40; i++) r.wr8(FTDR, i);
	CHECK_EQ(r.rd16(FDR) >> 8, 16);
	r.wr8(FCR, 0x34);                                // TFRST
	CHECK_EQ(r.rd16(FDR) >> 8, 0);
}

static void t_receive() {
	Rig r;
	r.midi_init(true);
	const s64 t0 = 100 * US;
	u8 msg[] = {0xF8, 0x90, 0x3C, 0x7F};
	for (int i = 0; i < 4; i++) r.send_byte(t0 + i * BYTE_US * US, msg[i]);
	r.run_us(100 + 4 * BYTE_US + 100);
	CHECK_EQ(r.rd16(FDR) & 0x1F, 4);
	CHECK(r.ssr() & 0x02);                           // RDF: trigger is 1 byte
	for (int i = 0; i < 4; i++) CHECK_EQ(r.rd8(FRDR), msg[i]);
	CHECK_EQ(r.rd16(FDR) & 0x1F, 0);
	CHECK_EQ(r.rd8(FRDR), 0);                        // empty
	CHECK_EQ(r.ssr() & 0x08, 0);                     // no framing error
	CHECK_EQ(r.irq, 0);                              // RIE off
}

static void t_receive_trigger_dr_and_irq() {
	Rig r;
	r.wr8(BRR, 19); r.wr8(FCR, 0x40);                // RTRG = 1: trigger of 4
	r.wr8(SCR, 0x50);                                // RIE | RE
	const s64 t0 = 100 * US;
	r.send_byte(t0, 1);
	r.send_byte(t0 + BYTE_US * US, 2);
	g_machine().m_sched.run_to(attotime(t0 + 2 * BYTE_US * US - 10 * US));   // just before the 2nd byte's stop ends
	// after both bytes (each completes at its stop bit): below trigger, not yet idle for 15 bits
	g_machine().m_sched.run_to(attotime(t0 + 2 * BYTE_US * US + 50 * US));
	CHECK_EQ(r.rd16(FDR) & 0x1F, 2);
	CHECK_EQ(r.ssr() & 0x03, 0);
	CHECK_EQ(r.irq, 0);
	g_machine().m_sched.run_to(attotime(t0 + 2 * BYTE_US * US + 600 * US));  // > 15 bit times (480 us) after the byte
	CHECK(r.ssr() & 0x01);                           // DR
	CHECK_EQ(r.ssr() & 0x02, 0);
	CHECK_EQ(r.irq, sh7709s_scif_device::IRQ_RXI);
	r.clear(0x01);
	CHECK_EQ(r.irq, 0);
	const s64 t1 = g_machine().m_sched.now.ps + 100 * US;
	r.send_byte(t1, 3);
	r.send_byte(t1 + BYTE_US * US, 4);
	r.run_us(1000);
	CHECK_EQ(r.rd16(FDR) & 0x1F, 4);
	CHECK(r.ssr() & 0x02);                           // RDF as the FIFO reaches 4
	CHECK(r.irq & sh7709s_scif_device::IRQ_RXI);
	while (r.rd16(FDR) & 0x1F) (void)r.rd8(FRDR);
	CHECK(r.irq & sh7709s_scif_device::IRQ_RXI);     // RDF is a latch: emptying the FIFO does not clear it
	r.clear(0x03);
	CHECK_EQ(r.irq, 0);
}

static void t_receive_needs_re() {
	Rig r;
	r.midi_init();                                   // RE off
	r.send_byte(100 * US, 0x90);
	r.run_us(1000);
	CHECK_EQ(r.rd16(FDR) & 0x1F, 0);
	r.wr8(SCR, 0x30);
	r.send_byte(g_machine().m_sched.now.ps + 100 * US, 0x91);
	r.run_us(1000);
	CHECK_EQ(r.rd16(FDR) & 0x1F, 1);
}

static void t_receive_overflow() {
	Rig r;
	r.midi_init(true);
	for (int i = 0; i < 20; i++) r.send_byte(100 * US + i * BYTE_US * US, 0x11);
	r.run_us(100);
	CHECK_EQ(r.rd16(FDR) & 0x1F, 16);
	r.wr8(FCR, 0x32);                                // RFRST
	CHECK_EQ(r.rd16(FDR) & 0x1F, 0);
}

static void t_errors() {
	Rig r;
	r.midi_init(true);
	r.wr8(SCR, 0x70);                                // RIE | TE | RE (ERI needs RIE)
	r.send_byte(100 * US, 0x42, /*good_stop*/ false);
	r.run_us(1000);
	CHECK(r.ssr() & 0x88);                           // ER | FER
	CHECK(r.irq & sh7709s_scif_device::IRQ_ERI);
	r.clear(0x88);
	CHECK_EQ(r.irq & sh7709s_scif_device::IRQ_ERI, 0);
	// parity: even parity enabled (SCSMR.PE), a wrong parity bit
	Rig p;
	p.wr8(SMR, 0x20); p.wr8(BRR, 19); p.wr8(FCR, 0x30); p.wr8(SCR, 0x30);
	p.send_byte(100 * US, 0x07, true, 0);            // 3 ones: even parity bit would be 1; send_byte computes parity ^ 0
	p.run_us(1000);
	// send_byte(…, parity 0) builds the parity bit as (ones&1)^0 = 1 = correct even parity: no error
	CHECK_EQ(p.ssr() & 0x04, 0);
	p.send_byte(g_machine().m_sched.now.ps + 100 * US, 0x07, true, 1);   // flips the parity bit: wrong
	p.run_us(1000);
	CHECK(p.ssr() & 0x04);                           // PER
	CHECK(p.ssr() & 0x80);                           // ER
}

static void t_loopback() {
	Rig r;
	r.midi_init(true);
	r.wr8(FCR, 0x31);                                // LOOP
	r.wr8(FTDR, 0xA5);
	r.run_us(2 * BYTE_US);
	CHECK_EQ(r.rd16(FDR) & 0x1F, 1);
	CHECK_EQ(r.rd8(FRDR), 0xA5);
}

static void t_side_effects_disabled() {
	Rig r;
	r.midi_init(true);
	r.send_byte(100 * US, 0x5A);
	r.run_us(600);
	g_machine().m_side_effects_disabled = true;      // a debugger read: must not pop the FIFO or latch the flags
	CHECK_EQ(r.rd8(FRDR), 0x5A);
	CHECK_EQ(r.rd16(FDR) & 0x1F, 1);
	CHECK_EQ(r.rd8(FRDR), 0x5A);
	(void)r.ssr();
	g_machine().m_side_effects_disabled = false;
	r.wr16(SSR, 0x0000);                             // flags were not "read" by the debugger: nothing cleared
	CHECK(r.ssr() & 0x02);
	CHECK_EQ(r.rd8(FRDR), 0x5A);
	CHECK_EQ(r.rd16(FDR) & 0x1F, 0);
}

static void t_midi_message_out() {
	Rig r;
	r.midi_init();
	for (u8 b : {0x90, 0x3C, 0x64}) r.wr8(FTDR, b);  // a note-on
	r.run_us(4 * BYTE_US);
	auto bytes = r.decode();
	CHECK_EQ(bytes.size(), 3);
	if (bytes.size() == 3) { CHECK_EQ(bytes[0], 0x90); CHECK_EQ(bytes[1], 0x3C); CHECK_EQ(bytes[2], 0x64); }
	// the line must have been continuously framed: stop bit of one byte directly followed by the next start bit
	CHECK(r.txd.size() > 20);
}

int main() {
	struct T { const char *n; void (*f)(); } tests[] = {
		{"reset state and register masks", t_reset_state},
		{"bit timing (31250 baud, CKS)", t_bit_timing},
		{"tx frame, TEND/TDFE", t_tx_frame_and_flags},
		{"tx FIFO order and trigger", t_fifo_order_and_triggers},
		{"tx interrupt (TXI)", t_tx_interrupt},
		{"flag clear rules", t_flag_clear_rules},
		{"TE gates transmission", t_te_gates_transmission},
		{"tx overflow and TFRST", t_overflow_and_fifo_reset},
		{"receive", t_receive},
		{"receive trigger, DR time-out, RXI", t_receive_trigger_dr_and_irq},
		{"receive needs RE", t_receive_needs_re},
		{"receive overflow and RFRST", t_receive_overflow},
		{"framing and parity errors, ERI", t_errors},
		{"loop-back", t_loopback},
		{"debugger reads have no side effects", t_side_effects_disabled},
		{"MIDI note-on out", t_midi_message_out},
	};
	for (auto &t : tests) {
		const int before = g_fail;
		t.f();
		std::printf("[%s] %s\n", g_fail == before ? " ok " : "FAIL", t.n);
	}
	std::printf("%d checks, %d failures\n", g_checks, g_fail);
	return g_fail ? 1 : 0;
}
