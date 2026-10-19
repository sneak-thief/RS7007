// license:BSD-3-Clause
// copyright-holders:RS7000 emulation project
/***************************************************************************

  SH7709S serial communication interface with FIFO (SCIF), one channel

  The SH7709S has two of these, at 0xA4000140 (channel 1, the "IrDA" block)
  and 0xA4000150 (channel 2).  Each has its own pair of pins (RXD/TXD/SCK/RTS),
  16-byte transmit and receive FIFOs and four interrupt sources.

  Registers (offsets from the channel base):
    +0 SCSMR  8   +2 SCBRR 8   +4 SCSCR 8   +6 SCFTDR 8 (write only)
    +8 SCSSR 16   +A SCFRDR 8 (read only)   +C SCFCR 8   +E SCFDR 16 (read only)

  The serial line is exposed as a bit stream through device_serial_interface
  (write_txd() out, rx_w() in), so it can be wired to a midi_port_device,
  a serial_port_device, a bitbanger and so on.  The interrupt outputs are
  presented as a four-bit level mask for the owning CPU to turn into
  exceptions.

***************************************************************************/

#ifndef MAME_CPU_SH_SH7709S_SCIF_H
#define MAME_CPU_SH_SH7709S_SCIF_H

#pragma once

#include "diserial.h"

class sh7709s_scif_device : public device_t, public device_serial_interface
{
public:
	// bits of the mask passed to the interrupt callback
	enum : uint8_t
	{
		IRQ_ERI = 1 << 0, // receive error
		IRQ_RXI = 1 << 1, // receive FIFO data full / data ready
		IRQ_BRI = 1 << 2, // break
		IRQ_TXI = 1 << 3  // transmit FIFO data empty
	};

	// The clock is the peripheral clock (Pphi)
	sh7709s_scif_device(const machine_config &mconfig, const char *tag, device_t *owner, uint32_t clock);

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
		SMR_CKS  = 3 << 0, // clock select: Pphi / 4^n

		SCR_TIE  = 1 << 7,
		SCR_RIE  = 1 << 6, // enables RXI, ERI and BRI
		SCR_TE   = 1 << 5,
		SCR_RE   = 1 << 4,

		FCR_RTRG = 3 << 6,
		FCR_TTRG = 3 << 4,
		FCR_MCE  = 1 << 3,
		FCR_TFRST = 1 << 2,
		FCR_RFRST = 1 << 1,
		FCR_LOOP = 1 << 0
	};

	enum : uint16_t
	{
		SSR_ER   = 1 << 7,
		SSR_TEND = 1 << 6,
		SSR_TDFE = 1 << 5,
		SSR_BRK  = 1 << 4,
		SSR_FER  = 1 << 3,
		SSR_PER  = 1 << 2,
		SSR_RDF  = 1 << 1,
		SSR_DR   = 1 << 0,

		// flags that software clears by reading them as 1 and then writing 0
		SSR_CLEARABLE = SSR_ER | SSR_TDFE | SSR_BRK | SSR_FER | SSR_PER | SSR_RDF | SSR_DR
	};

	static constexpr unsigned FIFO_SIZE = 16;

	uint8_t smr_r();
	void smr_w(uint8_t data);
	uint8_t brr_r();
	void brr_w(uint8_t data);
	uint8_t scr_r();
	void scr_w(uint8_t data);
	void ftdr_w(uint8_t data);
	uint16_t ssr_r();
	void ssr_w(offs_t offset, uint16_t data, uint16_t mem_mask);
	uint8_t frdr_r();
	uint8_t fcr_r();
	void fcr_w(uint8_t data);
	uint16_t fdr_r();

	unsigned tx_trigger() const;
	unsigned rx_trigger() const;
	void update_data_format();
	void update_clock();
	void update_irq();
	void start_tx();
	TIMER_CALLBACK_MEMBER(dr_timeout);

	devcb_write_line m_txd_cb;
	devcb_write8 m_irq_cb;

	emu_timer *m_dr_timer;

	uint8_t m_smr;
	uint8_t m_brr;
	uint8_t m_scr;
	uint8_t m_fcr;
	uint16_t m_ssr;
	uint16_t m_ssr_read; // flags that were 1 the last time SCSSR was read
	uint8_t m_irq_mask;

	uint8_t m_txf[FIFO_SIZE];
	uint8_t m_txf_count;
	uint8_t m_rxf[FIFO_SIZE];
	uint8_t m_rxf_count;
};

DECLARE_DEVICE_TYPE(SH7709S_SCIF, sh7709s_scif_device)

#endif // MAME_CPU_SH_SH7709S_SCIF_H
