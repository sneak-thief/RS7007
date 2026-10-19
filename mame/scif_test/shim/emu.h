// A minimal stand-in for MAME's emu.h: just enough of device_t, device_interface, timers, devcb and
// address maps to compile MAME's own src/emu/diserial.cpp and the SH7709S SCIF device UNMODIFIED and run
// them under a toy scheduler. It is NOT MAME: the scheduler, device lifecycle and devcb are re-implemented
// here (see README.md for what that does and does not prove).
#pragma once
#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using u8 = uint8_t; using u16 = uint16_t; using u32 = uint32_t; using u64 = uint64_t;
using s8 = int8_t; using s16 = int16_t; using s32 = int32_t; using s64 = int64_t;
using offs_t = u32;

#define ATTR_COLD
#define FUNC(x) &x, #x
#define NAME(x) x, #x
template <typename T> constexpr auto BIT(T x, unsigned n) { return (x >> n) & 1; }
template <typename T> constexpr auto BIT(T x, unsigned n, unsigned w) { return (x >> n) & ((T(1) << w) - 1); }

// ---- time: picoseconds
struct attotime {
	s64 ps = 0;
	static constexpr s64 NEVER = INT64_MAX;
	constexpr attotime() = default;
	constexpr explicit attotime(s64 p) : ps(p) {}
	static const attotime never;
	static attotime zero() { return attotime(0); }
	static attotime from_hz(double hz) { return attotime(s64(1e12 / hz + 0.5)); }
	static attotime from_hz(int hz) { return from_hz(double(hz)); }
	static attotime from_hz(u32 hz) { return from_hz(double(hz)); }
	static attotime from_ticks(u64 ticks, u32 clock) { return attotime(s64((double(ticks) * 1e12) / clock + 0.5)); }
	bool is_never() const { return ps == NEVER; }
	double as_double() const { return double(ps) * 1e-12; }
	attotime operator/(int d) const { return is_never() ? *this : attotime(ps / d); }
	attotime operator*(int m) const { return is_never() ? *this : attotime(ps * m); }
	attotime operator+(const attotime &o) const { return attotime(ps + o.ps); }
	bool operator==(const attotime &o) const { return ps == o.ps; }
	bool operator!=(const attotime &o) const { return ps != o.ps; }
	const char *to_string() const { static char b[32]; std::snprintf(b, sizeof b, "%.9f", as_double()); return b; }
};
inline const attotime attotime::never = attotime(attotime::NEVER);

#define TIMER_CALLBACK_MEMBER(name) void name(s32 param)

class emu_timer;
struct timer_expired_delegate {
	std::function<void(s32)> fn;
	template <class C> timer_expired_delegate(void (C::*f)(s32), const char *, C *obj) : fn([f, obj](s32 p) { (obj->*f)(p); }) { }
};

class emu_timer {
public:
	explicit emu_timer(std::function<void(s32)> fn) : m_fn(std::move(fn)) { }
	void adjust(attotime first, s32 param = 0, attotime period = attotime::never);
	bool enabled() const { return m_enabled; }
private:
	friend class device_scheduler;
	std::function<void(s32)> m_fn;
	bool m_enabled = false;
	attotime m_expire, m_period;
	s32 m_param = 0;
	u64 m_gen = 0;
};

class device_scheduler {
public:
	attotime now;
	std::vector<std::unique_ptr<emu_timer>> timers;
	emu_timer *timer_alloc(timer_expired_delegate d) { timers.push_back(std::make_unique<emu_timer>(d.fn)); return timers.back().get(); }
	void run_to(attotime t) {
		for (;;) {
			emu_timer *best = nullptr;
			for (auto &tm : timers)
				if (tm->m_enabled && tm->m_expire.ps <= t.ps && (!best || tm->m_expire.ps < best->m_expire.ps)) best = tm.get();
			if (!best) break;
			now = best->m_expire;
			const u64 gen = best->m_gen;
			const attotime period = best->m_period;
			best->m_enabled = false;
			best->m_fn(best->m_param);
			if (best->m_gen == gen && !period.is_never()) { best->m_enabled = true; best->m_expire = now + period; }
		}
		now = t;
	}
	void run_for(attotime d) { run_to(now + d); }
};

class running_machine {
public:
	device_scheduler &scheduler() { return m_sched; }
	attotime time() const { return m_sched.now; }
	bool side_effects_disabled() const { return m_side_effects_disabled; }
	device_scheduler m_sched;
	bool m_side_effects_disabled = false;
};
inline running_machine &g_machine() { static running_machine m; return m; }

inline void emu_timer::adjust(attotime first, s32 param, attotime period) {
	++m_gen;
	m_param = param;
	if (first.is_never()) { m_enabled = false; return; }
	m_enabled = true;
	m_period = period;
	m_expire = g_machine().scheduler().now + first;
}

struct machine_config { };
using device_type = const char *;
#define DECLARE_DEVICE_TYPE(T, C) extern device_type T;
#define DEFINE_DEVICE_TYPE(T, C, S, F) device_type T = S;

class device_t;
class device_interface {
public:
	device_interface(device_t &d, const char *);
	virtual ~device_interface() = default;
	virtual void interface_pre_start() { }
	virtual void interface_post_start() { }
	device_t &device() { return m_device; }
private:
	device_t &m_device;
};

class device_t {
public:
	device_t(const machine_config &, device_type, const char *tag, device_t *, u32 clock) : m_tag(tag), m_clock(clock) { }
	virtual ~device_t() = default;
	running_machine &machine() { return g_machine(); }
	u32 clock() const { return m_clock; }
	const char *tag() const { return m_tag; }
	template <class T> void save_item(T &&, const char *, int = 0) { }
	template <typename... A> void logerror(const char *, A &&...) { }
	template <class C> emu_timer *timer_alloc(void (C::*f)(s32), const char *n, C *obj) {
		return machine().scheduler().timer_alloc(timer_expired_delegate(f, n, obj));
	}
	void start() {
		for (auto *i : m_ifaces) i->interface_pre_start();
		device_start();
		for (auto *i : m_ifaces) i->interface_post_start();
	}
	void reset() { device_reset(); }
	std::vector<device_interface *> m_ifaces;
protected:
	virtual void device_start() { }
	virtual void device_reset() { }
private:
	const char *m_tag;
	u32 m_clock;
};
inline device_interface::device_interface(device_t &d, const char *) : m_device(d) { d.m_ifaces.push_back(this); }

// ---- devcb
template <typename T> class devcb_write_base {
public:
	explicit devcb_write_base(device_t &) { }
	struct binder {
		devcb_write_base *p;
		template <class F> void set(F &&f) { p->fn = std::forward<F>(f); }
	};
	binder bind() { return binder{this}; }
	void operator()(T v) { if (fn) fn(v); }
	std::function<void(T)> fn;
};
using devcb_write_line = devcb_write_base<int>;
using devcb_write8 = devcb_write_base<u8>;

// ---- address maps: record the handlers so the test can drive them like a bus
class address_map {
public:
	struct entry {
		offs_t start, end;
		int width;
		std::function<u32(offs_t, u32)> rd;
		std::function<void(offs_t, u32, u32)> wr;
	};
	void *owner = nullptr;
	std::vector<entry> entries;

	class ref {
	public:
		ref(address_map &m, offs_t s, offs_t e) : m_m(m), m_s(s), m_e(e) { m.entries.push_back({s, e, 0, nullptr, nullptr}); m_i = m.entries.size() - 1; }
		template <class C, class R> ref &r(R (C::*f)(), const char *) {
			auto &en = m_m.entries[m_i]; en.width = sizeof(R) * 8; void *o = m_m.owner;
			en.rd = [f, o](offs_t, u32) -> u32 { return (static_cast<C *>(o)->*f)(); };
			return *this;
		}
		template <class C, class W> ref &w(void (C::*f)(W), const char *) {
			auto &en = m_m.entries[m_i]; en.width = sizeof(W) * 8; void *o = m_m.owner;
			en.wr = [f, o](offs_t, u32 d, u32) { (static_cast<C *>(o)->*f)(W(d)); };
			return *this;
		}
		template <class C, class W> ref &w(void (C::*f)(offs_t, W, W), const char *) {
			auto &en = m_m.entries[m_i]; en.width = sizeof(W) * 8; void *o = m_m.owner;
			en.wr = [f, o](offs_t off, u32 d, u32 mask) { (static_cast<C *>(o)->*f)(off, W(d), W(mask)); };
			return *this;
		}
		template <class C, class R, class W> ref &rw(R (C::*fr)(), const char *nr, W fw, const char *nw) { r(fr, nr); w(fw, nw); return *this; }
	private:
		address_map &m_m; offs_t m_s, m_e; size_t m_i;
	};
	ref operator()(offs_t s, offs_t e) { return ref(*this, s, e); }

	// bus access, big-endian halfword registers (byte at an even address is the high byte)
	u32 read(offs_t a, int size) {
		for (auto &e : entries) if (a >= e.start && a <= e.end && e.rd) {
			if (e.width == 8) return e.rd(a - e.start, 0xff);
			const u32 v = e.rd((a - e.start) >> 1, 0xffff);
			if (size == 2) return v;
			return (a & 1) ? (v & 0xff) : (v >> 8);
		}
		return 0xdead;
	}
	void write(offs_t a, u32 v, int size) {
		for (auto &e : entries) if (a >= e.start && a <= e.end && e.wr) {
			if (e.width == 8) { e.wr(a - e.start, v & 0xff, 0xff); return; }
			if (size == 2) e.wr((a - e.start) >> 1, v & 0xffff, 0xffff);
			else if (a & 1) e.wr((a - e.start) >> 1, v & 0xff, 0x00ff);
			else e.wr((a - e.start) >> 1, (v & 0xff) << 8, 0xff00);
			return;
		}
	}
};
