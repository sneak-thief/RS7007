// The state() functions of the CPU and its peripherals (state_io.hpp): what Machine::save_state() writes and
// load_state() reads back.  Wiring (callbacks, the devices' pointers to each other), configuration, ROM contents and
// statistics are left out; time bases, registers, queues and the parts' private memories are in.
#include "rs7000lcd/flash.hpp"
#include "rs7000lcd/onchip.hpp"
#include "rs7000lcd/panel.hpp"
#include "rs7000lcd/rs7000_lcd.hpp"
#include "rs7000lcd/rs7000_lcd_port.hpp"
#include "rs7000lcd/scsi.hpp"
#include "rs7000lcd/sed1335.hpp"
#include "rs7000lcd/sh3_cpu.hpp"
#include "rs7000lcd/sh3_intc.hpp"
#include "rs7000lcd/sh3_jit.hpp"
#include "rs7000lcd/sh3_periph.hpp"
#include "rs7000lcd/sh3_sci.hpp"
#include "rs7000lcd/sh3_scif.hpp"
#include "rs7000lcd/state_io.hpp"

namespace rs7000lcd {

void Flash::state(StateIO& s) {
    // (the contents are not here: the host gives the machine the flash it saved, and Machine checks it is the same)
    s.tag("flash");
    s.v(state_); s.v(seq_); s.v(erase_seq_); s.v(busy_left_); s.v(toggle_); s.v(erase_busy_); s.v(prog_data_); s.v(generation_);
}

void Sh3Intc::state(StateIO& s) {
    s.tag("intc");
    s.v(gen_); s.v(asserted_); s.v(count_); s.v(irl_); s.v(nmi_pending_); s.v(regs_); s.v(fregs_);
    if (s.reading()) { cache_gen_ = 0; cache_imask_ = ~0u; cache_found_ = false; cache_code_ = 0; }   // (gen_ >= 1: the cache is stale)
}

void Sh3Cpu::state(StateIO& s) {
    s.tag("cpu");
    s.v(s_); s.v(count_); s.v(last_pc_); s.v(branch_pc_); s.v(in_delay_); s.v(cur_pc_); s.v(cur_op_); s.v(sleeping_);
    s.v(tlb_); s.v(rc_);
    s.map(cache_addr_); s.map(cache_data_);
    intc_.state(s);
    if (s.reading()) {
        reason_ = StopReason::None;
        msg_.clear();
        run_end_ = count_;
        fc_tag_ = 0xFFFFFFFFu; fc_ptr_ = nullptr; fc_epoch_ = 0;   // the fetch page and every translation: memory changed
        if (jit_) jit_->flush();
    }
}

void Sed1335::state(StateIO& s) {
    s.tag("sed1335");
    s.v(st_); s.fixed(vram_, "LCD memory"); s.v(cmd_); s.v(pcount_); s.v(sysset_); s.v(csr_read_phase_); s.v(disp_param_);
    s.v(now_ns_); s.v(busy_until_ns_); s.v(frames_); s.v(frame_acc_ns_);
}

void Rs7000Lcd::state(StateIO& s) { ctrl_.state(s); }

void Rs7000LcdPort::state(StateIO& s) { s.tag("lcdport"); s.v(ns_frac_); }

void Sci::state(StateIO& s) {
    s.tag("sci");
    s.v(smr_); s.v(brr_); s.v(scr_); s.v(tdr_); s.v(rdr_); s.v(ssr_); s.v(ssr_read_); s.v(mpbt_); s.v(tdr_full_); s.v(tsr_busy_);
    s.v(tsr_); s.v(tsr_left_ns_); s.deq(rx_); s.v(rx_left_ns_); s.v(carry_ns_); s.v(last_irq_);
}

void Scif::state(StateIO& s) {
    s.tag("scif");
    s.v(smr_); s.v(brr_); s.v(scr_); s.v(fcr_); s.v(ssr_); s.v(ssr_read_); s.v(dr_left_ns_);
    s.deq(txf_); s.deq(rxf_); s.deq(rx_pending_);
    s.v(shifting_); s.v(shift_byte_); s.v(shift_left_ns_); s.v(rx_wait_ns_); s.v(carry_ns_); s.v(now_ns_); s.v(base_ns_);
}

void RegBus::state(StateIO& s) {
    s.tag("regbus");
    uint64_t n = store_.size();                   // the plain registers (made in the same order by every machine)
    s.v(n);
    if (s.reading() && n != store_.size()) { s.fail("the on-chip register set differs"); return; }
    for (uint32_t& r : store_) s.v(r);
    s.map(loose_);
}

void Tmu::state(StateIO& s) { s.tag("tmu"); s.v(c_); s.v(tstr_); s.v(tocr_); s.v(tcpr2_); }
void Wdt::state(StateIO& s) { s.tag("wdt"); s.v(cnt_); s.v(csr_); s.v(base_); s.v(line_); }
void Rtc::state(StateIO& s) {
    s.tag("rtc");
    s.v(yr_); s.v(mon_); s.v(day_); s.v(hr_); s.v(min_); s.v(sec_); s.v(wk_); s.v(frac_); s.v(alarm_); s.v(mon_ar_); s.v(rcr1_); s.v(rcr2_);
    s.v(base_); s.v(units_total_); s.v(line_);
}
void Adc::state(StateIO& s) { s.tag("adc"); s.v(csr_); s.v(cr_); s.v(data_); s.v(end_); s.v(running_); s.v(line_); }
void Ports::state(StateIO& s) { s.tag("ports"); for (Port& p : p_) { s.v(p.cr); s.v(p.dr); } }
void Bsc::state(StateIO& s) { s.tag("bsc"); s.v(rtcsr_); s.v(rtcnt_); s.v(rtcor_); s.v(rfcr_); s.v(base_); s.v(line_); }
void Dmac::state(StateIO& s) { s.tag("dmac"); s.v(ch_); s.v(dmaor_); s.v(line_); }

void Sh3Periph::state(StateIO& s) {
    s.tag("periph");
    bus_.state(s);
    tmu.state(s); wdt.state(s); rtc.state(s); adc.state(s); ports.state(s); bsc.state(s); dmac.state(s);
}

void OnChip::state(StateIO& s) {
    s.tag("onchip");
    periph.state(s);
    scif[0].state(s); scif[1].state(s);
    sci.state(s);
    s.v(sci_ns_); s.v(scif_tx_); s.v(scif_rx_);
}

void Panel::state(StateIO& s) {
    s.tag("panel");
    s.v(matrix_); s.v(col_reads_); s.v(since_); s.v(shown_once_);
    for (auto& q : queue_) s.deq(q);
    s.v(skipping_); s.v(effect_); s.v(card_); s.v(pot_); s.v(sws_); s.v(leds_); s.v(ledd_); s.v(led_);
    s.v(enc_latch_); s.v(enc_b_); s.v(enc_pending_); s.v(pads_); s.v(pcdr_); s.v(pedr_); s.v(bank_);
}

void Spc::state(StateIO& s) {
    s.tag("spc");
    s.v(reg_); s.v(ints_); s.v(err_); s.v(evt_); s.v(irq_on_); s.v(due_); s.v(due_ints_); s.v(due_err_); s.v(due_busfree_);
    s.v(op_); s.v(busy_); s.v(target_); s.v(lun_); s.v(connected_); s.v(ack_); s.v(phase_); s.v(remaining_);
    s.deq(fifo_); s.vec(cdb_); s.vec(res_.data_in); s.v(res_.data_out_len); s.v(res_.status);
    uint64_t in_pos = in_pos_;
    s.v(in_pos); in_pos_ = size_t(in_pos);
    s.vec(out_buf_); s.v(status_); s.v(selecting_); s.v(release_after_ack_);
}

}  // namespace rs7000lcd
