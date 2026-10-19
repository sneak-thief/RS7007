// license:BSD-3-Clause
/***************************************************************************

    Yamaha RS7000 LCD block for MAME: wraps the standalone rs7000lcd model
    (SED1335 + 240x64 panel) as a device that can replace sed1330_device in
    the driver.

    STATUS: written against the MAME API as used by sed1330.h/.cpp and the
    existing rs7000.cpp driver, but NOT COMPILED - there is no MAME tree in
    the environment this was written in.  Anything that fails to build is
    most likely a small API drift, not a design problem.

    Driver changes (rs7000.cpp):

        #include "rs7000_lcd_dev.h"                       // instead of video/sed1330.h
        required_device<rs7000_lcd_device> m_lcdc;        // was sed1330_device

        // address map, replaces lcdc_r / lcdc_w:
        map(0x14080000, 0x14080003).rw(m_lcdc, FUNC(rs7000_lcd_device::read), FUNC(rs7000_lcd_device::write));

        // machine config:
        screen.set_screen_update(m_lcdc, FUNC(rs7000_lcd_device::screen_update));
        RS7000_LCD(config, m_lcdc, 0);                    // was SED1330(config, m_lcdc, 4_MHz_XTAL)

    The model takes its time from machine().time(), so the frame/flash timing
    follows emulated time whatever the CPU clock is set to.

    Build: add rs7000_lcd_dev.cpp plus the library sources (src/*.cpp except
    the tools) to the driver's source list and put include/ on the include path.

    Limits: no save-state support (the model's state is not registered with
    save_item); reset recreates the controller.

***************************************************************************/

#ifndef MAME_YAMAHA_RS7000_LCD_DEV_H
#define MAME_YAMAHA_RS7000_LCD_DEV_H

#pragma once

#include <memory>

#include "rs7000lcd/rs7000_lcd.hpp"

class rs7000_lcd_device : public device_t
{
public:
	rs7000_lcd_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock = 0);

	// CPU side: halfword offset 0 = status r / data w, 1 = data r / command w
	u16 read(offs_t offset);
	void write(offs_t offset, u16 data);

	u32 screen_update(screen_device &screen, bitmap_ind16 &bitmap, const rectangle &cliprect);

protected:
	virtual void device_start() override ATTR_COLD;
	virtual void device_reset() override ATTR_COLD;

private:
	void sync_time();

	std::unique_ptr<rs7000lcd::Rs7000Lcd> m_lcd;
	u64 m_last_ns;
};

DECLARE_DEVICE_TYPE(RS7000_LCD, rs7000_lcd_device)

#endif // MAME_YAMAHA_RS7000_LCD_DEV_H
