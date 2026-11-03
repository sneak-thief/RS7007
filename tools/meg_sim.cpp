// meg_sim: run one region of a dumped MEG program (the SWP30's effects DSP) on a WAV file, sample by sample, with the
// semantics of the core's meg_state::step() (third_party/s-mu2000/src/mame/sound/swp30.cpp): the 27.15 accumulator,
// register writes three steps late, memory reads two steps late, t from p two steps before, the reverb RAM's 16-bit
// float words. Standalone, so an effect can be measured, and a guess about the chip tried, in seconds instead of a
// whole emulator run (docs/MULTI_COMP.md).
//
//   g++ -O2 -std=c++17 -o meg_sim tools/meg_sim.cpp
//   meg_sim DUMP.txt DUMP.txt.ram IN.wav OUT.wav FROM TO GAIN
//
// DUMP.txt / .ram: rs7000_boot --swp-dump-meg. IN.wav: 16-bit stereo 44.1 kHz; each sample * GAIN goes into m28/m29
// (the master effect's send), steps FROM..TO-1 (hex) run, and m28/m29 / GAIN is written to OUT.wav.
// MEG_SIM_CONST="0f0=e4,105=e4" replaces step constants (hex). MEG_SIM_SUM=1 tries a detector that adds left and
// right where the program takes the larger (the "max" steps: saturation 2, m2 << 15 - m). MEG_SIM_TRACE=FILE writes
// m28, r4d-r4f (MULTI COMP's envelopes), r59 and the output every 16th sample.
// m1 source 2 (t if negative, else the constant) reads the sign latched by bit 0x20: MEG_SIM_FLAG=1 (default) three
// steps late, as the core does since RS7000 patch 14; 0 on the next step (the core before); 2 the sign of the
// multiplier's second input instead (the alternative CLIPREL ruled out, docs/MULTI_COMP.md). Branches are not modelled.
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <vector>
#include <string>
#include <algorithm>
typedef int64_t s64; typedef uint64_t u64; typedef int32_t s32; typedef uint32_t u32; typedef int16_t s16; typedef uint16_t u16;
static inline u64 B(u64 v, int s, int n = 1) { return (v >> s) & ((1ull << n) - 1); }
static inline s64 sext(s64 v, int n) { return (v << (64 - n)) >> (64 - n); }
u64 prg[0x180]; s16 cst[0x180]; u16 off[0x80]; u16 mp[8];
std::vector<u16> ram(0x40000);
s32 M[64], R[128]; s16 T[8];
s64 P; int H;
static u16 renc(u32 v) { v &= 0x7ffffff; u32 s = 0; if (v & 0x4000000) { v ^= 0x7ffffff; s = 1; } u32 e = 15; while (e && !(v & (0x400 << e))) e--; u32 m = e ? (v >> (e - 1)) & 0x7ff : v; return (e << 12) | (s << 11) | m; }
static u32 rdec(u16 v) { u32 e = (v >> 12) & 15, s = (v >> 11) & 1, m = v & 0x7ff; u32 vb = e ? (m | 0x800) << (e - 1) : m; if (s) vb ^= e ? (0xffffffffu << (e - 1)) : 0xffffffffu; return vb; }
static s16 expand(s16 v) { if (v < 0) return 0; u32 s = v >> 12; v = 0x1000 | (v & 0xfff); return (s == 5) ? v : (s < 5) ? (v >> (5 - s)) : (v << (s - 5)); }
static u32 pack24(s64 p) { s64 q = p / 32768; if (q == 0x800000) q = 0x7fffff; if (q == -0x800001) q = -0x800000; return u32(sext(s32(q), 24)); }
static u32 lcg = 1; static u32 rnd() { lcg = lcg * 1103515245 + 12345; return lcg >> 8; }
static int region_of(u16 pc) { u16 key = (pc / 12) << 11; for (int i = 0; i != 8; i++) if (i == 7 || mp[i + 1] <= mp[i] || ((mp[i + 1] & 0xf800) > key)) return i; return 7; }
static u32 resolve(u16 pc, s32 o) { int i = region_of(pc); u32 mask = (1 << (10 + B(mp[i], 8, 3))) - 1; return (o & mask) + (B(mp[i], 0, 8) << 10); }
// pipeline
int mw_reg[3], rw_reg[3]; u32 mw_val[3], rw_val[3]; bool ix_act[3], ix2_act[3]; s32 ix_val[3], ix2_val[3];
bool memw_act[2], memr_act[2]; u32 memw_val[2], memr_val[2]; s16 tval[2];
int d3, d2; int FLAGMODE; bool pend_n[0x200]; bool pend_v[0x200]; s32 idx, idx2; u32 ram_w, ram_r; u32 counter; bool fn, fz;
static void step(int pc) {
	if (mw_reg[d3]) M[mw_reg[d3]] = mw_val[d3];
	if (rw_reg[d3]) R[rw_reg[d3]] = rw_val[d3];
	if (ix_act[d3]) idx = ix_val[d3];
	if (ix2_act[d3]) idx2 = ix2_val[d3];
	if (memw_act[d2]) { ram_w = memw_val[d2]; memw_act[d2] = false; }
	if (memr_act[d2]) { ram_r = memr_val[d2]; memr_act[d2] = false; }
	u64 op = prg[pc];
	if (FLAGMODE == 1) { for (int k = pc - 3; k >= pc - 3 && k >= 0; k--) if (pend_v[k]) { fn = pend_n[k]; pend_v[k] = false; } }
	int sm = B(op, 4, 6), sr = B(op, 0x0b, 7), dm = B(op, 0x27, 6), dr = B(op, 0x30, 7), t = B(op, 0x38, 3);
	int mmode = B(op, 0x16, 2), m1t = B(op, 0x14, 2), asel = B(op, 0x18, 2), rop = B(op, 0x1a, 2), sh = B(op, 0x1c, 2), cl = B(op, 0x1e, 2);
	if (mmode || sh || cl || rop) {
		bool nn = fn;
		if (FLAGMODE == 2) nn = (B(op, 0x12) ? s64(M[sm]) : s64(R[sr])) < 0;
		s64 m1 = m1t == 1 ? T[t] : m1t == 2 ? (nn ? T[t] : cst[pc]) : cst[pc];
		if (B(op, 0x13)) m1 = expand(m1);
		s64 m2 = B(op, 0x12) ? M[sm] : R[sr];
		s64 m = 0;
		switch (mmode) { case 0: m = 0; break; case 1: m = m1 << 23; break; case 2: m = m1 * m2; break; case 3: m = m2 << 15; break; }
		s64 a = 0;
		switch (asel) { case 0: a = P; break; case 1: a = sr ? s64(R[sr]) << 15 : P >> 15; break; case 2: a = sm ? s64(M[sm]) << 15 : P >> 15; break; case 3: a = 0; break; }
		s64 r = 0;
		switch (rop) { case 0: r = m + a; break; case 1: r = m - a; break; case 2: r = m + (a < 0 ? -a : a); break; case 3: r = m & a; break; }
		if (sh) r <<= sh == 3 ? 4 : sh;
		if ((H & 8) && cl == 2 && mmode == 3 && asel == 2 && rop == 1) { r = m; cl = 1; }   // MEG_SIM_SUM
		if (cl == 0) r = sext(r, 42);
		switch (cl) { case 1: r = std::clamp<s64>(r, -0x4000000000, 0x3fffffffff); break; case 2: r = std::clamp<s64>(r, 0, 0x3fffffffff); break; case 3: r = std::min<s64>(r < 0 ? -r : r, 0x3fffffffff); break; }
		P = r;
		if (B(op, 0x20)) { if (FLAGMODE == 1) { pend_n[pc] = r < 0; pend_v[pc] = true; } else fn = r < 0; fz = r == 0; }
	}
	mw_reg[d3] = dm;
	if (dm) { u32 v = 0; switch (B(op, 0x2d, 3)) { case 4: v = ram_r; break; case 5: v = 0; break; case 6: { s64 p = P; if (!B(op, 0x0a)) p += rnd() & 0x7e0; v = pack24(p); break; } case 7: v = M[sm]; break; default: v = 0; } mw_val[d3] = v; }
	rw_reg[d3] = dr;
	if (dr) { u32 v; if (B(op, 0x37)) v = R[sr]; else { s64 p = P; if (!B(op, 0x0a)) p += rnd() & 0x7e0; v = pack24(p); } rw_val[d3] = v; }
	bool w = B(op, 0x3d), ix = B(op, 0x3e);
	memw_act[d2] = w && !ix; if (w && !ix) memw_val[d2] = P / 32768;
	ix_act[d3] = ix && !w; if (ix && !w) ix_val[d3] = P >> 23;
	ix2_act[d3] = ix && w; if (ix && w) ix2_val[d3] = P >> 23;
	if (B(op, 0x3b)) T[t] = B(op, 0x3c) ? tval[d2] : cst[pc];
	tval[d2] = ix ? s16((P >> 8) & 0x7fff) : s16(std::clamp<s64>(P >> 23, -0x8000, 0x7fff));
	int mo = B(op, 0x24, 2);
	s32 o = off[pc / 3] + (B(op, 0x21) ? idx : 0) + (B(op, 0x22) ? idx2 : 0);
	if (mo == 1) { u32 a = resolve(pc, o - counter); ram[a & 0x3ffff] = renc(ram_w); }
	else if (mo >= 2) {
		if (B(op, 0x23)) { memr_val[d2] = rdec(ram[u32(o + (mo == 3)) & 0x3ffff]); memr_act[d2] = true; }
		else { u32 a = resolve(pc, o - counter + (mo == 3)); memr_val[d2] = rdec(ram[a & 0x3ffff]); memr_act[d2] = true; }
	}
	d3 = d3 == 2 ? 0 : d3 + 1; d2 ^= 1;
}
static void flush() { for (int i = 0; i != 3; i++) { int k = (d3 + i) % 3; if (mw_reg[k]) M[mw_reg[k]] = mw_val[k]; if (rw_reg[k]) R[rw_reg[k]] = rw_val[k]; mw_reg[k] = rw_reg[k] = 0; } }
int main(int argc, char **argv) {
	if (argc < 8) { fprintf(stderr, "usage: meg_sim DUMP.txt DUMP.txt.ram IN.wav OUT.wav FROM TO GAIN\n"); return 2; }
	FLAGMODE = getenv("MEG_SIM_FLAG") ? atoi(getenv("MEG_SIM_FLAG")) : 1;
	H = getenv("MEG_SIM_SUM") && atoi(getenv("MEG_SIM_SUM")) ? 8 : 0;
	FILE *f = fopen(argv[1], "r"); char ln[256];
	if (!f) { fprintf(stderr, "cannot read %s\n", argv[1]); return 1; }
	while (fgets(ln, sizeof ln, f)) {
		unsigned a, c; unsigned long long v;
		if (sscanf(ln, "prg %x %llx %x", &a, &v, &c) == 3) { prg[a] = v; cst[a] = s16(c); }
		else if (sscanf(ln, "off %x %x", &a, &c) == 2) off[a] = c;
		else if (sscanf(ln, "map %x %x", &a, &c) == 2) mp[a] = c;
	}
	fclose(f);
	f = fopen(argv[2], "rb"); if (!f || fread(ram.data(), 2, ram.size(), f) != ram.size()) { fprintf(stderr, "cannot read %s\n", argv[2]); return 1; } fclose(f);
	f = fopen(argv[3], "rb"); fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 44, SEEK_SET);
	std::vector<s16> in((n - 44) / 2); if (fread(in.data(), 2, in.size(), f) != in.size()) return 1; fclose(f);
	int pc0 = strtol(argv[5], 0, 16), pc1 = strtol(argv[6], 0, 16); double g = atof(argv[7]);
	int il = 0x28, ir = 0x29, ol = 0x28, orr = 0x29;
	if (getenv("MEG_SIM_CONST")) { char *s = strdup(getenv("MEG_SIM_CONST")); for (char *t = strtok(s, ","); t; t = strtok(0, ",")) { unsigned a, c; sscanf(t, "%x=%x", &a, &c); cst[a] = s16(c); } }
	std::vector<s16> out(in.size());
	FILE *tr = getenv("MEG_SIM_TRACE") ? fopen(getenv("MEG_SIM_TRACE"), "w") : nullptr;
	for (size_t i = 0; i + 1 < in.size(); i += 2) {
		M[il] = s32(std::lround(in[i] * g)); M[ir] = s32(std::lround(in[i + 1] * g));
		for (int pc = pc0; pc < pc1; pc++) step(pc);
		flush();
		counter++;
		double sc = 1.0 / g;
		out[i] = s16(std::clamp<long>(std::lround(M[ol] * sc), -32768, 32767));
		out[i + 1] = s16(std::clamp<long>(std::lround(M[orr] * sc), -32768, 32767));
		if (tr && !(i & 31)) fprintf(tr, "%zu %d %d %d %d %d %d\n", i / 2, M[il], R[0x4d], R[0x4e], R[0x4f], R[0x59], M[ol]);
	}
	if (tr) fclose(tr);
	f = fopen(argv[3], "rb"); unsigned char hdr[44]; if (fread(hdr, 1, 44, f) != 44) return 1; fclose(f);
	f = fopen(argv[4], "wb"); fwrite(hdr, 1, 44, f); fwrite(out.data(), 2, out.size(), f); fclose(f);
	return 0;
}
