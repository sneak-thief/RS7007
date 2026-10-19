// license:BSD-3-Clause
// copyright-holders:RS7000 emulation project
/***************************************************************************

  SH7709S serial communication interface (SCI), channel 0 at 0xFFFFFE80

  The RS7000 / Motif ES debug console ("CNS") runs on this port.  Registers
  (all 8-bit, offsets from the base):
    +0 SCSMR  +2 SCBRR  +4 SCSCR  +6 SCTDR  +8 SCSSR  +A SCRDR

  The serial line is exposed as a bit stream through device_serial_interface
  (write_txd() out, rx_w() in).  The four interrupt sources are presented as
  a level mask for the owning CPU to turn into exceptions.

  This is a port of the standalone model in the RS7007 project (include/rs7000lcd/
  sh3_sci.hpp), which follows the owner's SCI0 register model.

***************************************************************************/

#ifndef MAME_CPU_SH_SH7709S_SCI_H
#define MAME_CPU_SH_SH7709S_SCI_H

#pragma once

#include "diserial.h"

class sh7709s_sci_device : public device_t, public device_serial_interface
{
public:
	// bits of the mask passed to the interrupt callback
	enum : uint8_t
	{
		IRQ_ERI = 1 << 0, // receive error (ORER, FER or PER) and RIE
		IRQ_RXI = 1 << 1, // RDRF and RIE
		IRQ_TXI = 1 << 2, // TDRE and TIE
		IRQ_TEI = 1 << 3  // TEND and TEIE
	};

	// The clock is the peripheral clock (Pphi)
	sh7709s_sci_device(const machine_config &mconfig, const char *tag, device_t *owner, uint32_t clock);

	auto write_txd() { return m_txd_cb.bind(); }
	auto write_irq() { return m_irq_cb.bind(); }

	void map(address_map &map) ATTR_COLD;

protected:
	virtual void device_start() override ATTR_COLD;
	virtual void device_reset() override ATTR_COLD;

	virtual void tra_callback() override;
	virtual void tra_complete() override;
	virtual void rcv_complete() override;

private:
	enum : uint8_t
	{
		SMR_CHR  = 1 << 6, // 7-bit characters
		SMR_PE   = 1 << 5, // parity enable
		SMR_OE   = 1 << 4, // odd parity
		SMR_STOP = 1 << 3, // two stop bits
		SMR_MP   = 1 << 2, // multiprocessor bit instead of parity (frame length only)
		SMR_CKS  = 3 << 0,

		SCR_TIE  = 1 << 7,
		SCR_RIE  = 1 << 6,
		SCR_TE   = 1 << 5,
		SCR_RE   = 1 << 4,
		SCR_TEIE = 1 << 2,

		SSR_TDRE = 1 << 7,
		SSR_RDRF = 1 << 6,
		SSR_ORER = 1 << 5,
		SSR_FER  = 1 << 4,
		SSR_PER  = 1 << 3,
		SSR_TEND = 1 << 2,
		SSR_MPB  = 1 << 1,
		SSR_MPBT = 1 << 0,

		// flags that software clears by reading them as 1 and then writing 0
		SSR_CLEARABLE = SSR_TDRE | SSR_RDRF | SSR_ORER | SSR_FER | SSR_PER
	};

	uint8_t smr_r();
	void smr_w(uint8_t data);
	uint8_t brr_r();
	void brr_w(uint8_t data);
	uint8_t scr_r();
	void scr_w(uint8_t data);
	uint8_t tdr_r();
	void tdr_w(uint8_t data);
	uint8_t ssr_r();
	void ssr_w(uint8_t data);
	uint8_t rdr_r();

	void update_data_format();
	void update_clock();
	void update_irq();
	void try_load_tsr();

	devcb_write_line m_txd_cb;
	devcb_write8 m_irq_cb;

	uint8_t m_smr;
	uint8_t m_brr;
	uint8_t m_scr;
	uint8_t m_tdr;
	uint8_t m_rdr;
	uint8_t m_ssr;       // flags; MPBT is kept in m_mpbt
	uint8_t m_ssr_read;  // flags that were 1 the last time SCSSR was read
	uint8_t m_mpbt;
	bool m_tdr_full;     // software cleared TDRE: SCTDR holds a byte that has not been sent
	uint8_t m_irq_mask;
};

DECLARE_DEVICE_TYPE(SH7709S_SCI, sh7709s_sci_device)

#endif // MAME_CPU_SH_SH7709S_SCI_H
