#include "PanelLink.h"

#include <algorithm>
#include <cstring>

#include "rs7000lcd/panel.hpp"

namespace rs7007 {

using rs7000lcd::Panel;

void PanelLink::push(const PanelEvent& e) {
    std::lock_guard<std::mutex> g(m_);
    if (events_.size() < 4096) events_.push_back(e);
}

void PanelLink::pull(View& v, uint32_t have_lcd) {
    std::lock_guard<std::mutex> g(m_);
    std::memcpy(v.leds, leds_, sizeof leds_);
    v.card = card_;
    if (lcd_seq_ != have_lcd) v.lcd = lcd_;
    v.lcd_seq = lcd_seq_;
    v.pot_moves.clear();
    v.pot_moves.swap(moves_);
}

void PanelLink::pots(uint8_t out[kSlots]) const {
    std::lock_guard<std::mutex> g(m_);
    std::memcpy(out, pots_, sizeof pots_);
}

void PanelLink::take_proll(std::vector<std::string>& out) {
    std::lock_guard<std::mutex> g(m_);
    out.clear();
    out.swap(proll_);
}

void PanelLink::proll_message(const std::string& m) {
    if (m.empty()) return;
    std::lock_guard<std::mutex> g(m_);
    if (proll_.size() < 256) proll_.push_back(m);
}

void PanelLink::send_pot(unsigned slot, uint8_t raw) {
    std::lock_guard<std::mutex> g(m_);
    if (moves_.size() < 1024) moves_.push_back({slot, raw});
}

void PanelLink::set_pots(const uint8_t v[kSlots]) {
    std::lock_guard<std::mutex> g(m_);
    std::memcpy(pots_, v, sizeof pots_);
    std::memcpy(seen_, v, sizeof seen_);
    // a view already open (a DAW opens the editor while the project is still restoring) read the knobs before this:
    // it is told every one, so the MASTER EFFECT knobs too (the knob sync only follows the knobs the OS shows)
    for (unsigned s = 0; s < kSlots; ++s)
        if (s != Panel::kPadVelocitySlot && moves_.size() < 1024) moves_.push_back({s, v[s]});
}

void PanelLink::reset_view_state() {
    std::lock_guard<std::mutex> g(m_);
    std::memset(leds_, 0, sizeof leds_);
    std::fill(lcd_.begin(), lcd_.end(), uint8_t(0));
    ++lcd_seq_;
    fx_applied_ = -1;
    events_.clear();
}

void PanelLink::service(Panel& panel, uint64_t now_ms, const LcdSource& lcd, const std::function<void(bool)>& on_pickup,
                        const std::function<void(unsigned)>& on_turn, const std::function<void(const PanelEvent&)>& other) {
    std::vector<PanelEvent> ev;
    int fx_old;
    {
        std::lock_guard<std::mutex> g(m_);
        ev.swap(events_);
        fx_old = fx_applied_;
    }
    // the effect type selector: one contact closed, always (also with the editor closed)
    const int fx = std::clamp(fx_pos.load(), 0, 7);
    if (fx != fx_old) {
        if (fx_old >= 0) panel.set_switch(unsigned(kFxCode0 + fx_old), false);
        panel.set_switch(unsigned(kFxCode0 + fx), true);
        std::lock_guard<std::mutex> g(m_);
        fx_applied_ = fx;
    }
    for (const PanelEvent& e : ev) {
        switch (e.kind) {
        case PanelEvent::Sw:
            if (e.a >= kFxCode0 && e.a < kFxCode0 + 8) break;          // (the selector is fx_pos)
            if (e.a != 0x59) panel.set_switch(unsigned(e.a), e.b != 0);
            if (other) other(e);
            break;
        case PanelEvent::Pot:
            if (unsigned(e.a) < kSlots) {
                panel.set_pot(unsigned(e.a), uint8_t(e.b));
                std::lock_guard<std::mutex> g(m_);
                seen_[e.a] = uint8_t(e.b);
                if (on_turn) on_turn(unsigned(e.a));
            }
            break;
        case PanelEvent::Enc:
            for (int i = 0; i < std::abs(e.b); ++i) panel.encoder_step(unsigned(e.a), e.b > 0 ? 1 : -1);
            break;
        case PanelEvent::Pad:
            if (e.b) panel.set_pot(Panel::kPadVelocitySlot, Panel::pad_reading(unsigned(std::clamp(e.c, 1, 127))));
            panel.pad(unsigned(e.a), e.b != 0);
            break;
        case PanelEvent::Card: panel.set_card(e.a != 0); break;
        case PanelEvent::Pickup: if (on_pickup) on_pickup(e.a != 0); break;
        case PanelEvent::Fx: break;
        case PanelEvent::Proll: case PanelEvent::ProllEdit: case PanelEvent::ProllClose: case PanelEvent::Midi:
            if (other) other(e);
            break;
        }
    }
    std::vector<uint8_t> bits;
    if (lcd && now_ms - last_lcd_ms_ >= 20) {
        last_lcd_ms_ = now_ms;
        if (!lcd(bits)) bits.clear();
    }
    std::lock_guard<std::mutex> g(m_);
    for (unsigned s = 0; s < kSlots; ++s) {                // knobs turned by someone else (MIDI CCs): the view follows
        const uint8_t v = panel.pot(s);
        pots_[s] = v;
        if (s == Panel::kPadVelocitySlot || v == seen_[s]) continue;
        seen_[s] = v;
        if (moves_.size() < 1024) moves_.push_back({s, v});
    }
    for (unsigned i = 0; i < kLedGroups; ++i) leds_[i] = panel.led_word(i);
    card_ = panel.card();
    if (bits.size() == lcd_.size() && bits != lcd_) { lcd_.swap(bits); ++lcd_seq_; }
}

}  // namespace rs7007
