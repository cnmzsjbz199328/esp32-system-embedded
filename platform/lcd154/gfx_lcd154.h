#ifndef PLATFORM_LCD154_GFX_H
#define PLATFORM_LCD154_GFX_H

#if defined(TARGET_LCD154)

#include "bsp/bsp_display.h"
#include "render/gfx_canvas.h"

namespace platform {

// LovyanGFX-backed render::GfxCanvas adapter for the ST7789 240x240 panel.
// The caller normally points this at a sprite and pushes the finished frame to
// the LCD in one transfer, avoiding visible clear-then-redraw flicker.
class Lcd154CanvasAdapter : public render::GfxCanvas {
public:
    explicit Lcd154CanvasAdapter(lgfx::LovyanGFX& target) : m_gfx(&target) {}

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
    bool compactUi() const override { return true; }

    void drawCyberBackground(float uptime) override {
        (void)uptime;
        fillScreen(core::Color565::DARK_BG);
    }

    void drawCyberCard(float dx, float dy, float dw, float dh, const char* title, uint16_t accentColor) override {
        const render::Viewport& v = vp();
        const int16_t x = v.x(dx);
        const int16_t y = v.y(dy);
        const int16_t w = v.px(dw);
        const int16_t h = v.px(dh);
        const int16_t inset = v.px(8.0f);

        fillRect(x, y, w, h, core::Color565::DARK_BG);
        drawLine(x, y, static_cast<int16_t>(x + w - 1), y, accentColor);
        drawLine(x, static_cast<int16_t>(y + h - 1),
                 static_cast<int16_t>(x + w - 1), static_cast<int16_t>(y + h - 1),
                 core::Color565::CARD_BORDER);

        if (title && title[0] != '\0') {
            textPx(static_cast<int16_t>(x + inset),
                   static_cast<int16_t>(y + v.px(8.0f)), title, accentColor, 1);
        }
    }

private:
    lgfx::LovyanGFX* m_gfx;
};

} // namespace platform

#endif // TARGET_LCD154

#endif // PLATFORM_LCD154_GFX_H
