// license:BSD-3-Clause
// copyright-holders:RS7000 emulation project
/***************************************************************************

  SH7709S serial communication interface with FIFO (SCIF), one channel

  Behaviour modelled
    - asynchronous mode: 7 or 8 data bits, optional parity, one or two stop
      bits; the bit rate is Pphi / (32 * 4^n * (N + 1)) with n = SCSMR.CKS and
      N = SCBRR
    - 16-byte transmit and receive FIFOs with the trigger levels of SCFCR,
      TFRST / RFRST FIFO resets, loop-back (LOOP)
    - status flags as the manual describes them: TDFE is set when a byte moves
      from the FIFO to the shift register and the FIFO then holds no more than
      the trigger number, RDF when a received byte brings the FIFO to the
      trigger number, DR when the line has been idle for 15 bit times with data
      below the trigger number; ER/FER/PER on framing and parity errors.  The
      flags are cleared by software, by reading them as 1 and writing 0
    - ERI/RXI/BRI/TXI as level outputs (SCSCR.TIE / RIE applied)

  Not modelled: break detection (BRK), the external clock and the modem
  control pins (RTS/CTS), DMA requests.

***************************************************************************/

#include "emu.h"
#include "sh7709s_scif.h"

#define LOG_REGISTERS (1U << 1)
#define LOG_TXRX      (1U << 2)
#define LOG_IRQ       (1U << 3)

//#define VERBOSE (LOG_GENERAL | LOG_REGISTERS | LOG_TXRX | LOG_IRQ)

#include "logmacro.h"

DEFINE_DEVICE_TYPE(SH7709S_SCIF, sh7709s_scif_device, "sh7709s_scif", "SH7709S SCIF")

sh7709s_scif_device::sh7709s_scif_device(const machine_config &mconfig, const char *tag, device_t *owner, uint32_t clock)
	: device_t(mconfig, SH7709S_SCIF, tag, owner, clock)
	, device_serial_interface(mconfig, *this)
	, m_txd_cb(*this)
	, m_irq_cb(*this)
	, m_dr_timer(nullptr)
	, m_smr(0)
	, m_brr(0xff)
	, m_scr(0)
	, m_fcr(0)
	, m_ssr(SSR_TEND | SSR_TDFE)
	, m_ssr_read(0)
	, m_irq_mask(0)
	, m_txf_count(0)
	, m_rxf_count(0)
{
}

void sh7709s_scif_device::device_start()
{
	m_dr_timer = timer_alloc(FUNC(sh7709s_scif_device::dr_timeout), this);

	save_item(NAME(m_smr));
	save_item(NAME(m_brr));
	save_item(NAME(m_scr));
	save_item(NAME(m_fcr));
	save_item(NAME(m_ssr));
	save_item(NAME(m_ssr_read));
	save_item(NAME(m_irq_mask));
	save_item(NAME(m_txf));
	save_item(NAME(m_txf_count));
	save_item(NAME(m_rxf));
	save_item(NAME(m_rxf_count));
}

void sh7709s_scif_device::device_reset()
{
	m_smr = 0;
	m_brr = 0xff;
	m_scr = 0;
	m_fcr = 0;
	m_ssr = SSR_TEND | SSR_TDFE;
	m_ssr_read = 0;
	m_txf_count = 0;
	m_rxf_count = 0;
	m_dr_timer->adjust(attotime::never);

	update_data_format();
	update_clock();

	m_irq_mask = 0;
	m_irq_cb(0);
	m_txd_cb(1);
}

void sh7709s_scif_device::map(address_map &map)
{
	map(0x0, 0x0).rw(FUNC(sh7709s_scif_device::smr_r), FUNC(sh7709s_scif_device::smr_w));
	map(0x2, 0x2).rw(FUNC(sh7709s_scif_device::brr_r), FUNC(sh7709s_scif_device::brr_w));
	map(0x4, 0x4).rw(FUNC(sh7709s_scif_device::scr_r), FUNC(sh7709s_scif_device::scr_w));
	map(0x6, 0x6).w(FUNC(sh7709s_scif_device::ftdr_w));
	map(0x8, 0x9).rw(FUNC(sh7709s_scif_device::ssr_r), FUNC(sh7709s_scif_device::ssr_w));
	map(0xa, 0xa).r(FUNC(sh7709s_scif_device::frdr_r));
	map(0xc, 0xc).rw(FUNC(sh7709s_scif_device::fcr_r), FUNC(sh7709s_scif_device::fcr_w));
	map(0xe, 0xf).r(FUNC(sh7709s_scif_device::fdr_r));
}


//**************************************************************************
//  helpers
//**************************************************************************

unsigned sh7709s_scif_device::tx_trigger() const
{
	static constexpr unsigned trigger[4] = { 8, 4, 2, 1 };
	return trigger[(m_fcr & FCR_TTRG) >> 4];
}

unsigned sh7709s_scif_device::rx_trigger() const
{
	static constexpr unsigned trigger[4] = { 1, 4, 8, 14 };
	return trigger[(m_fcr & FCR_RTRG) >> 6];
}

void sh7709s_scif_device::update_data_format()
{
	set_data_frame(
		1,
		(m_smr & SMR_CHR) ? 7 : 8,
		!(m_smr & SMR_PE) ? PARITY_NONE : ((m_smr & SMR_OE) ? PARITY_ODD : PARITY_EVEN),
		(m_smr & SMR_STOP) ? STOP_BITS_2 : STOP_BITS_1);
}

void sh7709s_scif_device::update_clock()
{
	// one bit lasts 32 * 4^n * (N + 1) peripheral clocks
	const uint32_t divider = 32 * (1U << (2 * (m_smr & SMR_CKS))) * (m_brr + 1U);
	const attotime bit_time = attotime::from_ticks(divider, clock());
	LOGMASKED(LOG_REGISTERS, "bit rate %f baud (SCSMR %02x, SCBRR %02x)\n", bit_time.is_never() ? 0.0 : 1.0 / bit_time.as_double(), m_smr, m_brr);
	set_rate(bit_time);
}

void sh7709s_scif_device::update_irq()
{
	uint8_t mask = 0;
	if (m_scr & SCR_RIE)
	{
		if (m_ssr & SSR_ER)
			mask |= IRQ_ERI;
		if (m_ssr & (SSR_RDF | SSR_DR))
			mask |= IRQ_RXI;
		if (m_ssr & SSR_BRK)
			mask |= IRQ_BRI;
	}
	if ((m_scr & SCR_TIE) && (m_ssr & SSR_TDFE))
		mask |= IRQ_TXI;

	if (mask != m_irq_mask)
	{
		LOGMASKED(LOG_IRQ, "interrupt mask %x -> %x\n", m_irq_mask, mask);
		m_irq_mask = mask;
		m_irq_cb(mask);
	}
}


//**************************************************************************
//  registers
//**************************************************************************

uint8_t sh7709s_scif_device::smr_r()
{
	return m_smr;
}

void sh7709s_scif_device::smr_w(uint8_t data)
{
	LOGMASKED(LOG_REGISTERS, "SCSMR = %02x\n", data);
	data &= 0x7b; // bit 7 and bit 2 are reserved
	const uint8_t changed = data ^ m_smr;
	m_smr = data;
	if (changed & ~SMR_CKS)
		update_data_format();
	if (changed & SMR_CKS)
		update_clock();
}

uint8_t sh7709s_scif_device::brr_r()
{
	return m_brr;
}

void sh7709s_scif_device::brr_w(uint8_t data)
{
	LOGMASKED(LOG_REGISTERS, "SCBRR = %02x\n", data);
	m_brr = data;
	update_clock();
}

uint8_t sh7709s_scif_device::scr_r()
{
	return m_scr;
}

void sh7709s_scif_device::scr_w(uint8_t data)
{
	LOGMASKED(LOG_REGISTERS, "SCSCR = %02x%s%s%s%s\n", data,
			(data & SCR_TIE) ? " txi" : "", (data & SCR_RIE) ? " rxi" : "",
			(data & SCR_TE) ? " tx" : "", (data & SCR_RE) ? " rx" : "");

	data &= 0xf3; // bits 3 and 2 are reserved
	const uint8_t old = m_scr;
	m_scr = data;

	if (!(data & SCR_TE) && (old & SCR_TE))
		m_ssr |= SSR_TEND; // TEND is also set while the transmitter is disabled
	if ((data & SCR_TE) && !(old & SCR_TE))
		start_tx();

	update_irq();
}

void sh7709s_scif_device::ftdr_w(uint8_t data)
{
	if (m_txf_count >= FIFO_SIZE)
	{
		LOGMASKED(LOG_TXRX, "SCFTDR = %02x dropped, FIFO full\n", data);
		return;
	}

	LOGMASKED(LOG_TXRX, "SCFTDR = %02x\n", data);
	m_txf[m_txf_count++] = data;
	m_ssr &= ~SSR_TEND;
	start_tx();
	update_irq();
}

uint16_t sh7709s_scif_device::ssr_r()
{
	if (!machine().side_effects_disabled())
		m_ssr_read = m_ssr & SSR_CLEARABLE;
	return m_ssr;
}

void sh7709s_scif_device::ssr_w(offs_t offset, uint16_t data, uint16_t mem_mask)
{
	// bits outside the access are left alone
	data |= ~mem_mask;

	// A flag falls only when it was read as 1 and the value written to it is 0
	const uint16_t clear = m_ssr_read & ~data & SSR_CLEARABLE;
	LOGMASKED(LOG_REGISTERS, "SCSSR = %04x (read %02x) clears %02x\n", data & 0xffff, m_ssr_read, clear);
	m_ssr &= ~clear;
	m_ssr_read &= ~clear;
	update_irq();
}

uint8_t sh7709s_scif_device::frdr_r()
{
	if (!m_rxf_count)
		return 0;

	const uint8_t data = m_rxf[0];
	if (!machine().side_effects_disabled())
	{
		for (unsigned i = 1; i < m_rxf_count; i++)
			m_rxf[i - 1] = m_rxf[i];
		m_rxf_count--;
		LOGMASKED(LOG_TXRX, "SCFRDR -> %02x\n", data);
	}
	return data;
}

uint8_t sh7709s_scif_device::fcr_r()
{
	return m_fcr;
}

void sh7709s_scif_device::fcr_w(uint8_t data)
{
	LOGMASKED(LOG_REGISTERS, "SCFCR = %02x\n", data);
	m_fcr = data;
	if (data & FCR_TFRST)
		m_txf_count = 0;
	if (data & FCR_RFRST)
		m_rxf_count = 0;
	start_tx();
	update_irq();
}

uint16_t sh7709s_scif_device::fdr_r()
{
	return (uint16_t(m_txf_count) << 8) | m_rxf_count;
}


//**************************************************************************
//  transmitter
//**************************************************************************

void sh7709s_scif_device::start_tx()
{
	if (!(m_scr & SCR_TE) || !is_transmit_register_empty() || !m_txf_count)
		return;

	const uint8_t data = m_txf[0];
	for (unsigned i = 1; i < m_txf_count; i++)
		m_txf[i - 1] = m_txf[i];
	m_txf_count--;

	LOGMASKED(LOG_TXRX, "transmitting %02x\n", data);
	transmit_register_setup(data);

	if (m_txf_count <= tx_trigger())
		m_ssr |= SSR_TDFE;
}

void sh7709s_scif_device::tra_callback()
{
	if (is_transmit_register_empty())
		return;

	const int bit = transmit_register_get_data_bit();
	m_txd_cb(bit);
	if (m_fcr & FCR_LOOP)
		rx_w(bit);
}

void sh7709s_scif_device::tra_complete()
{
	if ((m_scr & SCR_TE) && m_txf_count)
	{
		start_tx();
	}
	else if (!m_txf_count)
	{
		LOGMASKED(LOG_TXRX, "transmit ended\n");
		m_ssr |= SSR_TEND;
	}
	// The count has fallen to the trigger number as a result of the transmission: TDFE is set (the
	// RS7000 firmware relies on this to restart its transmit interrupt after clearing TDFE).
	if (m_txf_count <= tx_trigger())
		m_ssr |= SSR_TDFE;
	update_irq();
}


//**************************************************************************
//  receiver
//**************************************************************************

void sh7709s_scif_device::rcv_complete()
{
	receive_register_extract();

	if (!(m_scr & SCR_RE))
		return;

	if (is_receive_framing_error())
		m_ssr |= SSR_FER | SSR_ER;
	if (is_receive_parity_error())
		m_ssr |= SSR_PER | SSR_ER;

	const uint8_t data = get_received_char();
	if (m_rxf_count < FIFO_SIZE)
	{
		LOGMASKED(LOG_TXRX, "received %02x\n", data);
		m_rxf[m_rxf_count++] = data;
	}
	else
	{
		LOGMASKED(LOG_TXRX, "received %02x dropped, FIFO full\n", data);
	}

	if (m_rxf_count >= rx_trigger())
		m_ssr |= SSR_RDF;

	// DR: no further data for 15 bit times
	m_dr_timer->adjust(attotime::from_ticks(15 * 32 * (1U << (2 * (m_smr & SMR_CKS))) * (m_brr + 1U), clock()));

	update_irq();
}

TIMER_CALLBACK_MEMBER(sh7709s_scif_device::dr_timeout)
{
	if (m_rxf_count && m_rxf_count < rx_trigger())
		m_ssr |= SSR_DR;
	update_irq();
}
