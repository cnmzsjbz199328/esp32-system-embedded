#ifndef PLATFORM_WAVESHARE_GFX_LOVYAN_H
#define PLATFORM_WAVESHARE_GFX_LOVYAN_H

#if defined(TARGET_WAVESHARE)

#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include "render/gfx_canvas.h"

namespace platform {

// LovyanGFX Config Driver for Waveshare ESP32-S3-Touch-LCD-1.54 (ST7789V 240x240 LCD)
class LGFX_Waveshare154 : public lgfx::LGFX_Device {
    lgfx::Panel_ST7789  _panel_instance;
    lgfx::Bus_SPI       _bus_instance;

public:
    LGFX_Waveshare154() {
        {
            auto cfg = _bus_instance.config();
            cfg.spi_host = SPI2_HOST;
            cfg.spi_mode = 0;
            cfg.freq_write = 40000000;
            cfg.pin_sclk = 6;
            cfg.pin_mosi = 7;
            cfg.pin_miso = -1;
            cfg.pin_dc   = 14;
            _bus_instance.config(cfg);
            _panel_instance.setBus(&_bus_instance);
        }

        {
            auto cfg = _panel_instance.config();
            cfg.pin_cs           = 15;
            cfg.pin_rst          = 21;
            cfg.pin_busy         = -1;
            cfg.panel_width      = 240;
            cfg.panel_height     = 240;
            cfg.offset_x         = 0;
            cfg.offset_y         = 0;
            cfg.invert           = true;
            cfg.rgb_order        = false;
            _panel_instance.config(cfg);
        }

        setPanel(&_panel_instance);
    }
};

class WaveshareCanvasAdapter : public render::GfxCanvas {
public:
    explicit WaveshareCanvasAdapter(LGFX_Waveshare154& gfx) : m_gfx(gfx) {}

    void fillScreen(uint16_t color) override { m_gfx.fillScreen(color); }
    void drawPixel(int16_t x, int16_t y, uint16_t color) override { m_gfx.drawPixel(x, y, color); }
    void drawLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t color) override { m_gfx.drawLine(x0, y0, x1, y1, color); }
    void drawRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) override { m_gfx.drawRect(x, y, w, h, color); }
    void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) override { m_gfx.fillRect(x, y, w, h, color); }
    void drawRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) override { m_gfx.drawRoundRect(x, y, w, h, r, color); }
    void fillRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) override { m_gfx.fillRoundRect(x, y, w, h, r, color); }
    void drawCircle(int16_t x, int16_t y, int16_t r, uint16_t color) override { m_gfx.drawCircle(x, y, r, color); }
    void fillCircle(int16_t x, int16_t y, int16_t r, uint16_t color) override { m_gfx.fillCircle(x, y, r, color); }
    void drawText(int16_t x, int16_t y, const char* text, uint16_t color, uint8_t size = 1) override {
        m_gfx.setTextColor(color);
        m_gfx.setTextSize(size);
        m_gfx.setCursor(x, y);
        m_gfx.print(text);
    }

private:
    LGFX_Waveshare154& m_gfx;
};

} // namespace platform

#endif // TARGET_WAVESHARE

#endif // PLATFORM_WAVESHARE_GFX_LOVYAN_H
