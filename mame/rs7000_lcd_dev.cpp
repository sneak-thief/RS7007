// license:BSD-3-Clause
// See rs7000_lcd_dev.h: NOT COMPILED against MAME.

#include "emu.h"
#include "rs7000_lcd_dev.h"
#include "screen.h"

DEFINE_DEVICE_TYPE(RS7000_LCD, rs7000_lcd_device, "rs7000_lcd", "Yamaha RS7000 LCD (SED1335, 240x64)")

rs7000_lcd_device::rs7000_lcd_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock)
	: device_t(mconfig, RS7000_LCD, tag, owner, clock)
	, m_last_ns(0)
{
}

void rs7000_lcd_device::device_start()
{
	m_lcd = std::make_unique<rs7000lcd::Rs7000Lcd>();
	m_last_ns = 0;
}

void rs7000_lcd_device::device_reset()
{
	m_lcd = std::make_unique<rs7000lcd::Rs7000Lcd>();
	m_last_ns = u64(machine().time().as_double() * 1e9);
}

void rs7000_lcd_device::sync_time()
{
	const u64 now = u64(machine().time().as_double() * 1e9);
	if (now > m_last_ns)
	{
		m_lcd->tick(now - m_last_ns);
		m_last_ns = now;
	}
}

u16 rs7000_lcd_device::read(offs_t offset)
{
	sync_time();
	return m_lcd->read16(offset * 2);   // only D0..D7 are wired; the upper byte reads 0
}

void rs7000_lcd_device::write(offs_t offset, u16 data)
{
	sync_time();
	m_lcd->write16(offset * 2, data);
}

u32 rs7000_lcd_device::screen_update(screen_device &screen, bitmap_ind16 &bitmap, const rectangle &cliprect)
{
	sync_time();
	const rs7000lcd::VirtualLcd &panel = m_lcd->refresh();

	for (int y = cliprect.min_y; y <= cliprect.max_y; y++)
		for (int x = cliprect.min_x; x <= cliprect.max_x; x++)
			bitmap.pix(y, x) = (x < panel.width() && y < panel.height()) ? panel.on(x, y) : 0;

	return 0;
}
