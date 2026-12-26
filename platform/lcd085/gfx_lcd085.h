#ifndef PLATFORM_LCD085_GFX_H
#define PLATFORM_LCD085_GFX_H

#if defined(TARGET_LCD085)

// The panel driver itself lives in bsp/bsp_display.h, ported verbatim from the
// esp32_test bring-up project: every GC9107 geometry constant there
// (memory 132x160, offset_y=32, invert=false) is a calibrated measurement, not
// a datasheet value. Re-deriving them here would silently fork the truth, so
// this file only adapts that driver to render::GfxCanvas.
#include "bsp/bsp_display.h"
#include "render/gfx_canvas.h"

namespace platform {

// Draws through a LovyanGFX target that is normally an offscreen sprite rather
// than the panel itself.
//
// Drawing straight to the panel flickers badly here: every frame starts with a
// fillScreen and then paints the card back on over ~6ms of SPI traffic, and the
// GC9107 is showing that whole sequence. A 128x128x16bpp sprite is 32KB of SRAM
// — cheap on an S3 — and turns each frame into one uninterrupted push.
class Lcd085CanvasAdapter : public render::GfxCanvas {
public:
    // `target` is the sprite when one could be allocated, the panel otherwise;
    // both derive from lgfx::LovyanGFX, so the drawing code is identical.
    explicit Lcd085CanvasAdapter(lgfx::LovyanGFX& target) : m_gfx(&target) {}

    // Whether the sprite allocation succeeded is only known after init(), so the
    // target is re-pointed then rather than fixed at construction. A sprite whose
    // createSprite() failed silently swallows every draw, which would be a blank
    // screen — worse than the flicker this is here to remove.
    void setTarget(lgfx::LovyanGFX& target) { m_gfx = &target; }

    void fillScreen(uint16_t color) override { m_gfx->fillScreen(color); }
    void drawPixel(int16_t x, int16_t y, uint16_t color) override { m_gfx->drawPixel(x, y, color); }
    void drawLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t color) override { m_gfx->drawLine(x0, y0, x1, y1, color); }
    void drawRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) override { m_gfx->drawRect(x, y, w, h, color); }
    void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) override { m_gfx->fillRect(x, y, w, h, color); }
    void drawRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) override { m_gfx->drawRoundRect(x, y, w, h, r, color); }
    void fillRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) override { m_gfx->fillRoundRect(x, y, w, h, r, color); }
    void drawCircle(int16_t x, int16_t y, int16_t r, uint16_t color) override { m_gfx->drawCircle(x, y, r, color); }
    void fillCircle(int16_t x, int16_t y, int16_t r, uint16_t color) override { m_gfx->fillCircle(x, y, r, color); }
    void drawText(int16_t x, int16_t y, const char* text, uint16_t color, uint8_t size = 1) override {
        m_gfx->setTextColor(color);
        m_gfx->setTextSize(size);
        m_gfx->setCursor(x, y);
        m_gfx->print(text);
    }

private:
    lgfx::LovyanGFX* m_gfx;
};

} // namespace platform

#endif // TARGET_LCD085

#endif // PLATFORM_LCD085_GFX_H
