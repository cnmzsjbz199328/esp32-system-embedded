#ifndef PLATFORM_CARDPUTER_GFX_M5_H
#define PLATFORM_CARDPUTER_GFX_M5_H

#if defined(TARGET_CARDPUTER)

#include <M5Cardputer.h>
#include "render/gfx_canvas.h"

namespace platform {

// M5GFX Canvas adapter for the M5Stack Cardputer (StampS3 + 1.14" 240x135 LCD).
// The panel is initialised by M5Cardputer.begin(); this type only adapts the
// already-configured M5GFX device to the board-agnostic GfxCanvas interface.
class CardputerCanvasAdapter : public render::GfxCanvas {
public:
    explicit CardputerCanvasAdapter(M5GFX& gfx) : m_gfx(gfx) {}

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
    M5GFX& m_gfx;
};

} // namespace platform

#endif // TARGET_CARDPUTER

#endif // PLATFORM_CARDPUTER_GFX_M5_H
