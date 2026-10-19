// Runs MAME's real diserial.cpp and the SH7709S SCI device (src/devices/cpu/sh/sh7709s_sci.cpp) unmodified
// against the shim in shim/emu.h. Same checks as tests/sci_tests.cpp in the standalone model. See README.md.
#include "emu.h"
#include "sh7709s_sci.h"

#include <cstdio>
#include <functional>
#include <vector>

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL line %d: %s\n", __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; long long va = (long long)(a), vb = (long long)(b); if (va != vb) { ++g_fail; \
    std::printf("  FAIL line %d: %s == %s (%lld vs %lld)\n", __LINE__, #a, #b, va, vb); } } while (0)

static constexpr s64 BIT_PS = 25600000;            // SCBRR = 15, Pphi = 20 MHz: 512 clocks = 25.6 us
static constexpr s64 FRAME_PS = 10 * BIT_PS;       // 256 us

enum { SMR = 0, BRR = 2, SCR = 4, TDR = 6, SSR = 8, RDR = 0xA };
enum : u32 { TIE = 0x80, RIE = 0x40, TE = 0x20, RE = 0x10, TEIE = 0x04, TDRE = 0x80, RDRF = 0x40, ORER = 0x20, FER = 0x10, PER = 0x08, TEND = 0x04 };

struct Rig {
	std::unique_ptr<sh7709s_sci_device> dev;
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
		dev = std::make_unique<sh7709s_sci_device>(mc, "sci", nullptr, pclk);
		dev->write_txd().set([this](int b) { txd.push_back({g_machine().m_sched.now.ps, b}); });
		dev->write_irq().set([this](u8 m) { irq = m; irq_log.push_back(m); });
		am.owner = dev.get();
		dev->map(am);
		dev->start();
		dev->reset();
	}
	~Rig() { dev.reset(); g_machine().m_sched.timers.clear(); }

	u32 rd(u32 o) { return am.read(o, 1); }
	void wr(u32 o, u32 v) { am.write(o, v, 1); }
	u32 ssr() { return rd(SSR); }
	void clear(u32 bit) { wr(SSR, rd(SSR) & ~bit & 0xff); }              // read, and, write
	void run_ps(s64 ps) { g_machine().m_sched.run_for(attotime(ps)); }
	void init() {                                                         // the OS's console init
		wr(SCR, rd(SCR) & ~RE); wr(SCR, rd(SCR) & ~TE); wr(SCR, rd(SCR) & 0xfc);
		wr(SMR, 0); wr(BRR, 15);
		for (u32 b : {TE, TIE, RE, RIE}) wr(SCR, rd(SCR) | b);
	}
	void start_byte(u8 b) { wr(TDR, b); wr(SSR, rd(SSR) & 0x7f); }
	void send_byte(s64 t0, u8 b, bool good_stop = true) {
		std::vector<int> bits{0};
		for (int i = 0; i < 8; i++) bits.push_back((b >> i) & 1);
		bits.push_back(good_stop ? 1 : 0);
		bits.push_back(1);
		for (size_t i = 0; i < bits.size(); i++) {
			g_machine().m_sched.run_to(attotime(t0 + s64(i) * BIT_PS));
			dev->rx_w(bits[i]);
		}
	}
	std::vector<u8> decode() {
		std::vector<u8> out;
		auto level_at = [&](s64 t) { int l = 1; for (auto &e : txd) if (e.t <= t) l = e.bit; return l; };
		size_t i = 0;
		while (i < txd.size()) {
			if (txd[i].bit == 0) {
				const s64 t0 = txd[i].t;
				u8 v = 0;
				for (int k = 0; k < 8; k++) if (level_at(t0 + (1 + k) * BIT_PS + BIT_PS / 2)) v |= 1 << k;
				CHECK(level_at(t0 + 9 * BIT_PS + BIT_PS / 2) == 1);
				out.push_back(v);
				while (i < txd.size() && txd[i].t < t0 + 9 * BIT_PS) ++i;
			} else ++i;
		}
		return out;
	}
};

static void t_reset_and_masks() {
	Rig r;
	CHECK_EQ(r.rd(SSR), 0x84);
	CHECK_EQ(r.rd(BRR), 0xFF);
	CHECK_EQ(r.rd(SCR), 0);
	CHECK_EQ(r.rd(TDR), 0xFF);
	CHECK_EQ(r.irq, 0);
	CHECK(!r.txd.empty() && r.txd.back().bit == 1);
	r.wr(SMR, 0x7B); CHECK_EQ(r.rd(SMR), 0x7B);
	r.wr(SCR, 0xFF); CHECK_EQ(r.rd(SCR), 0xFF);
}

static void t_init_and_txi() {
	Rig r;
	r.init();
	CHECK_EQ(r.rd(SMR), 0); CHECK_EQ(r.rd(BRR), 15); CHECK_EQ(r.rd(SCR), 0xF0);
	CHECK_EQ(r.irq, 4);                                   // TIE and TDRE: TXI at once
	r.wr(SCR, r.rd(SCR) & 0x7f);                          // the TXI handler clears TIE
	CHECK_EQ(r.irq, 0);
	r.wr(SSR, 0xFF); r.wr(SSR, 0);                        // 0 without a read of the 1: TDRE stays
	CHECK(r.ssr() & TDRE);
}

static void t_transmit() {
	Rig r;
	r.init();
	r.start_byte('O');
	CHECK(r.ssr() & TDRE);                                // free again at once
	CHECK_EQ(r.ssr() & TEND, 0);
	r.run_ps(FRAME_PS - 3 * BIT_PS);
	CHECK_EQ(r.ssr() & TEND, 0);
	// MAME's diserial calls tra_complete while the stop bit is going out: TEND may rise up to one bit early
	r.run_ps(3 * BIT_PS);
	CHECK(r.ssr() & TEND);
	// two bytes back to back
	r.start_byte('K');
	CHECK(r.ssr() & TDRE);
	r.start_byte('\r');
	CHECK_EQ(r.ssr() & TDRE, 0);                          // waits for the shifter
	r.run_ps(FRAME_PS + BIT_PS);
	CHECK(r.ssr() & TDRE);
	CHECK_EQ(r.ssr() & TEND, 0);
	r.run_ps(2 * FRAME_PS);
	CHECK(r.ssr() & TEND);
	const auto bytes = r.decode();
	CHECK_EQ(bytes.size(), 3);
	if (bytes.size() == 3) CHECK(bytes[0] == 'O' && bytes[1] == 'K' && bytes[2] == '\r');
	// bit timing: 'U' = 0x55 toggles every bit, so the edges are one bit time apart
	Rig q; q.init();
	q.start_byte(0x55); q.run_ps(FRAME_PS + BIT_PS);
	int ok = 0;
	for (size_t i = 2; i < q.txd.size(); i++) if (q.txd[i].t - q.txd[i - 1].t == BIT_PS) ++ok;
	CHECK(ok >= 7);
	// a byte in SCTDR without clearing TDRE is never sent; with TE = 0 TDRE cannot be cleared
	Rig z; z.init(); z.wr(TDR, 'Z'); z.run_ps(3 * FRAME_PS);
	CHECK_EQ(z.decode().size(), 0);
	z.wr(SCR, z.rd(SCR) & ~TE);
	CHECK_EQ(z.ssr() & 0x84, 0x84);
	z.wr(SSR, z.rd(SSR) & 0x7f); CHECK(z.ssr() & TDRE);
}

static void t_te_abort() {
	Rig r; r.init();
	r.start_byte(0xA5);
	r.run_ps(3 * BIT_PS);
	r.wr(SCR, r.rd(SCR) & ~TE);
	CHECK_EQ(r.ssr() & 0x84, 0x84);
	const size_t n = r.txd.size();
	r.run_ps(2 * FRAME_PS);
	CHECK_EQ(r.txd.size(), n);                            // nothing more on the wire
}

static void t_receive() {
	Rig r; r.init();
	r.wr(SCR, r.rd(SCR) & 0x7f);
	s64 t = 0;
	for (u8 c : {u8('d'), u8('b'), u8('\r')}) {
		r.send_byte(t, c);
		t += FRAME_PS;
		g_machine().m_sched.run_to(attotime(t));
		CHECK(r.ssr() & RDRF);
		CHECK_EQ(r.irq, 2);                               // RXI
		CHECK_EQ(r.rd(RDR), c);
		r.clear(RDRF);
		CHECK_EQ(r.irq, 0);
	}
	// overrun: second byte arrives before RDRF was cleared
	r.send_byte(t, 0x41); t += FRAME_PS;
	r.send_byte(t, 0x42); t += FRAME_PS;
	g_machine().m_sched.run_to(attotime(t));
	CHECK(r.ssr() & ORER);
	CHECK_EQ(r.irq, 3);                                   // ERI and RXI
	CHECK_EQ(r.rd(RDR), 0x41);
	r.clear(ORER); r.clear(RDRF);
	CHECK_EQ(r.irq, 0);
	// framing error: byte dropped, FER and ERI only
	r.send_byte(t, 0x00, false); t += 2 * FRAME_PS;
	g_machine().m_sched.run_to(attotime(t));
	CHECK(r.ssr() & FER); CHECK_EQ(r.ssr() & RDRF, 0); CHECK_EQ(r.irq, 1);
	r.clear(FER);
	CHECK_EQ(r.irq, 0);
	// RE = 0: nothing received
	r.wr(SCR, r.rd(SCR) & ~RE);
	r.send_byte(t, 0x77); t += FRAME_PS;
	g_machine().m_sched.run_to(attotime(t));
	CHECK_EQ(r.ssr() & RDRF, 0);
}

static void t_irq_masks() {
	Rig r;
	r.wr(SCR, TE | TIE);  CHECK_EQ(r.irq, 4);
	r.wr(SCR, TE | TEIE); CHECK_EQ(r.irq, 8);
	r.wr(SCR, TE | TEIE | TIE); CHECK_EQ(r.irq, 12);
	const size_t n = r.irq_log.size();
	r.wr(SCR, TE | TEIE | TIE); CHECK_EQ(r.irq_log.size(), n);   // no change, no callback
	r.wr(SSR, 0xFF); CHECK_EQ(r.rd(SSR) & 1, 1);                 // MPBT
	r.wr(SSR, 0xFE); CHECK_EQ(r.rd(SSR) & 1, 0);
}

static void t_side_effects() {
	Rig r; r.init();
	r.start_byte('x');
	g_machine().m_side_effects_disabled = true;
	(void)r.rd(SSR);                                     // a debugger read must not arm a flag clear
	g_machine().m_side_effects_disabled = false;
	r.wr(SSR, 0x00);
	CHECK(r.ssr() & TDRE);
}

int main() {
	struct T { const char *n; void (*f)(); } tests[] = {
		{"reset state", t_reset_and_masks},
		{"console init and TXI", t_init_and_txi},
		{"transmit, TDRE/TEND, timing", t_transmit},
		{"TE = 0 aborts a frame", t_te_abort},
		{"receive, ORER, FER, RE", t_receive},
		{"interrupt masks, MPBT", t_irq_masks},
		{"debugger reads have no side effects", t_side_effects},
	};
	for (auto &t : tests) {
		const int before = g_fail;
		t.f();
		std::printf("[%s] %s\n", g_fail == before ? " ok " : "FAIL", t.n);
	}
	std::printf("%d checks, %d failures\n", g_checks, g_fail);
	return g_fail ? 1 : 0;
}
