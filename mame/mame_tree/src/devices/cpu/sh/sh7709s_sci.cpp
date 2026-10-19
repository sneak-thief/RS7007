// license:BSD-3-Clause
// copyright-holders:RS7000 emulation project
/***************************************************************************

  SH7709S serial communication interface (SCI), channel 0

  Behaviour modelled
    - asynchronous mode: 7 or 8 data bits, optional parity (or the MP bit's
      place in the frame), one or two stop bits; the bit rate is
      Pphi / (32 * 4^n * (N + 1)) with n = SCSMR.CKS and N = SCBRR
    - TDRE, RDRF, ORER, FER, PER as latches that software clears by reading
      them as 1 and writing 0 (any write to SCSSR forgets what was read);
      TEND is read only
    - clearing TDRE starts the transmission: the byte moves to the shifter at
      once if it is free (TDRE comes back immediately, TEND stays low until
      the frame is out), otherwise TDRE stays low until the shifter frees up
    - TE = 0 holds TDRE and TEND at 1 and aborts a frame in progress
    - a byte received while RDRF is still set sets ORER and is lost; a
      framing or parity error sets its flag and the byte is dropped (as in the
      owner's model; the real chip may still copy it into SCRDR)
    - ERI/RXI/TXI/TEI as level outputs

  Not modelled: clock-synchronous mode, the SCK pin, multiprocessor
  addressing (MPIE, MPB, MPBT are stored and do nothing).

  Known quirk: device_serial_interface calls tra_complete() while the stop
  bit is still going out, so TEND rises up to one bit time early.

***************************************************************************/

#include "emu.h"
#include "sh7709s_sci.h"

#define LOG_REGISTERS (1U << 1)
#define LOG_TXRX      (1U << 2)
#define LOG_IRQ       (1U << 3)

//#define VERBOSE (LOG_GENERAL | LOG_REGISTERS | LOG_TXRX | LOG_IRQ)

#include "logmacro.h"

DEFINE_DEVICE_TYPE(SH7709S_SCI, sh7709s_sci_device, "sh7709s_sci", "SH7709S SCI")

sh7709s_sci_device::sh7709s_sci_device(const machine_config &mconfig, const char *tag, device_t *owner, uint32_t clock)
	: device_t(mconfig, SH7709S_SCI, tag, owner, clock)
	, device_serial_interface(mconfig, *this)
	, m_txd_cb(*this)
	, m_irq_cb(*this)
	, m_smr(0)
	, m_brr(0xff)
	, m_scr(0)
	, m_tdr(0xff)
	, m_rdr(0)
	, m_ssr(SSR_TDRE | SSR_TEND)
	, m_ssr_read(0)
	, m_mpbt(0)
	, m_tdr_full(false)
	, m_irq_mask(0)
{
}

void sh7709s_sci_device::device_start()
{
	save_item(NAME(m_smr));
	save_item(NAME(m_brr));
	save_item(NAME(m_scr));
	save_item(NAME(m_tdr));
	save_item(NAME(m_rdr));
	save_item(NAME(m_ssr));
	save_item(NAME(m_ssr_read));
	save_item(NAME(m_mpbt));
	save_item(NAME(m_tdr_full));
	save_item(NAME(m_irq_mask));
}

void sh7709s_sci_device::device_reset()
{
	m_smr = 0;
	m_brr = 0xff;
	m_scr = 0;
	m_tdr = 0xff;
	m_rdr = 0;
	m_ssr = SSR_TDRE | SSR_TEND;
	m_ssr_read = 0;
	m_mpbt = 0;
	m_tdr_full = false;

	update_data_format();
	update_clock();

	m_irq_mask = 0;
	m_irq_cb(0);
	m_txd_cb(1);
}

void sh7709s_sci_device::map(address_map &map)
{
	map(0x0, 0x0).rw(FUNC(sh7709s_sci_device::smr_r), FUNC(sh7709s_sci_device::smr_w));
	map(0x2, 0x2).rw(FUNC(sh7709s_sci_device::brr_r), FUNC(sh7709s_sci_device::brr_w));
	map(0x4, 0x4).rw(FUNC(sh7709s_sci_device::scr_r), FUNC(sh7709s_sci_device::scr_w));
	map(0x6, 0x6).rw(FUNC(sh7709s_sci_device::tdr_r), FUNC(sh7709s_sci_device::tdr_w));
	map(0x8, 0x8).rw(FUNC(sh7709s_sci_device::ssr_r), FUNC(sh7709s_sci_device::ssr_w));
	map(0xa, 0xa).r(FUNC(sh7709s_sci_device::rdr_r));
}


//**************************************************************************
//  helpers
//**************************************************************************

void sh7709s_sci_device::update_data_format()
{
	// A multiprocessor bit takes the place of the parity bit in the frame; the line itself is modelled without it
	set_data_frame(
		1,
		(m_smr & SMR_CHR) ? 7 : 8,
		!(m_smr & SMR_PE) ? PARITY_NONE : ((m_smr & SMR_OE) ? PARITY_ODD : PARITY_EVEN),
		(m_smr & SMR_STOP) ? STOP_BITS_2 : STOP_BITS_1);
}

void sh7709s_sci_device::update_clock()
{
	const uint32_t divider = 32 * (1U << (2 * (m_smr & SMR_CKS))) * (m_brr + 1U);
	const attotime bit_time = attotime::from_ticks(divider, clock());
	LOGMASKED(LOG_REGISTERS, "bit rate %f baud (SCSMR %02x, SCBRR %02x)\n", bit_time.is_never() ? 0.0 : 1.0 / bit_time.as_double(), m_smr, m_brr);
	set_rate(bit_time);
}

void sh7709s_sci_device::update_irq()
{
	uint8_t mask = 0;
	if ((m_scr & SCR_RIE) && (m_ssr & (SSR_ORER | SSR_FER | SSR_PER)))
		mask |= IRQ_ERI;
	if ((m_scr & SCR_RIE) && (m_ssr & SSR_RDRF))
		mask |= IRQ_RXI;
	if ((m_scr & SCR_TIE) && (m_ssr & SSR_TDRE))
		mask |= IRQ_TXI;
	if ((m_scr & SCR_TEIE) && (m_ssr & SSR_TEND))
		mask |= IRQ_TEI;

	if (mask != m_irq_mask)
	{
		LOGMASKED(LOG_IRQ, "interrupt mask %x -> %x\n", m_irq_mask, mask);
		m_irq_mask = mask;
		m_irq_cb(mask);
	}
}

void sh7709s_sci_device::try_load_tsr()
{
	if (!m_tdr_full || !(m_scr & SCR_TE) || !is_transmit_register_empty())
		return;

	LOGMASKED(LOG_TXRX, "transmitting %02x\n", m_tdr);
	transmit_register_setup(m_tdr);
	m_tdr_full = false;
	m_ssr |= SSR_TDRE; // SCTDR can take the next byte
}


//**************************************************************************
//  registers
//**************************************************************************

uint8_t sh7709s_sci_device::smr_r()
{
	return m_smr;
}

void sh7709s_sci_device::smr_w(uint8_t data)
{
	LOGMASKED(LOG_REGISTERS, "SCSMR = %02x\n", data);
	const uint8_t changed = data ^ m_smr;
	m_smr = data;
	if (changed & (SMR_CHR | SMR_PE | SMR_OE | SMR_STOP))
		update_data_format();
	if (changed & SMR_CKS)
		update_clock();
}

uint8_t sh7709s_sci_device::brr_r()
{
	return m_brr;
}

void sh7709s_sci_device::brr_w(uint8_t data)
{
	LOGMASKED(LOG_REGISTERS, "SCBRR = %02x\n", data);
	m_brr = data;
	update_clock();
}

uint8_t sh7709s_sci_device::scr_r()
{
	return m_scr;
}

void sh7709s_sci_device::scr_w(uint8_t data)
{
	LOGMASKED(LOG_REGISTERS, "SCSCR = %02x%s%s%s%s\n", data,
			(data & SCR_TIE) ? " txi" : "", (data & SCR_RIE) ? " rxi" : "",
			(data & SCR_TE) ? " tx" : "", (data & SCR_RE) ? " rx" : "");

	const uint8_t old = m_scr;
	m_scr = data;

	if (!(data & SCR_TE))
	{
		// transmitter off: TDRE and TEND read 1 and a frame in progress is abandoned
		m_tdr_full = false;
		m_ssr |= SSR_TDRE | SSR_TEND;
		if (!is_transmit_register_empty())
		{
			LOGMASKED(LOG_TXRX, "transmission aborted\n");
			transmit_register_reset();
		}
	}
	else if (!(old & SCR_TE))
	{
		try_load_tsr();
	}

	update_irq();
}

uint8_t sh7709s_sci_device::tdr_r()
{
	return m_tdr;
}

void sh7709s_sci_device::tdr_w(uint8_t data)
{
	LOGMASKED(LOG_TXRX, "SCTDR = %02x\n", data);
	m_tdr = data;
}

uint8_t sh7709s_sci_device::ssr_r()
{
	const uint8_t value = (m_ssr & ~SSR_MPBT) | m_mpbt;
	if (!machine().side_effects_disabled())
		m_ssr_read = value & SSR_CLEARABLE;
	return value;
}

void sh7709s_sci_device::ssr_w(uint8_t data)
{
	// A flag falls only when it was read as 1 and 0 is written to it; writing 1 changes nothing.
	// Any write forgets what was read (the firmware always does read, and, write).
	uint8_t clear = m_ssr_read & ~data & SSR_CLEARABLE;
	if (!(m_scr & SCR_TE))
		clear &= ~SSR_TDRE; // TDRE is held at 1 while TE = 0
	LOGMASKED(LOG_REGISTERS, "SCSSR = %02x (read %02x) clears %02x\n", data, m_ssr_read, clear);
	m_ssr &= ~clear;
	m_mpbt = data & SSR_MPBT;
	m_ssr_read = 0;

	if (clear & SSR_TDRE)
	{
		// software started a transmission
		m_tdr_full = true;
		m_ssr &= ~SSR_TEND;
		try_load_tsr();
	}

	update_irq();
}

uint8_t sh7709s_sci_device::rdr_r()
{
	return m_rdr;
}


//**************************************************************************
//  transmitter
//**************************************************************************

void sh7709s_sci_device::tra_callback()
{
	if (is_transmit_register_empty())
		return;

	m_txd_cb(transmit_register_get_data_bit());
}

void sh7709s_sci_device::tra_complete()
{
	if (m_tdr_full)
	{
		try_load_tsr(); // a byte was queued behind this one
	}
	else if (m_ssr & SSR_TDRE)
	{
		LOGMASKED(LOG_TXRX, "transmit ended\n");
		m_ssr |= SSR_TEND;
	}
	update_irq();
}


//**************************************************************************
//  receiver
//**************************************************************************

void sh7709s_sci_device::rcv_complete()
{
	receive_register_extract();

	if (!(m_scr & SCR_RE))
		return;

	if (is_receive_framing_error())
	{
		m_ssr |= SSR_FER;
	}
	else if (is_receive_parity_error())
	{
		m_ssr |= SSR_PER;
	}
	else
	{
		const uint8_t data = get_received_char();
		if (m_ssr & SSR_RDRF)
		{
			LOGMASKED(LOG_TXRX, "received %02x lost, SCRDR not read\n", data);
			m_ssr |= SSR_ORER;
		}
		else
		{
			LOGMASKED(LOG_TXRX, "received %02x\n", data);
			m_rdr = data;
			m_ssr |= SSR_RDRF;
		}
	}

	update_irq();
}
