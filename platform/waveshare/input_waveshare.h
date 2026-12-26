#ifndef PLATFORM_WAVESHARE_INPUT_H
#define PLATFORM_WAVESHARE_INPUT_H

#if defined(TARGET_WAVESHARE)

#include <Arduino.h>
#include "core/types.h"

namespace platform {

/**
 * @brief BOOT-button input source for the Waveshare ESP32-S3 board.
 *
 * Produces core::Intent events for AppRouter. Intent coordinates are in the
 * shared 240x240 design space; a button carries no position, so they stay 0.
 *
 * NOTE: this board also has a capacitive touch panel, but gfx_lovyan.h
 * configures no lgfx::Touch_* instance and the controller's I2C pinout is not
 * recorded anywhere in this repo. Touch is therefore not wired up here rather
 * than guessed at — that is why env:waveshare no longer defines INPUT_TOUCH.
 */
class WaveshareInput {
public:
    void begin() {
        pinMode(BOOT_PIN, INPUT_PULLUP);
        m_pressed = false;
        m_lastEdgeMs = millis();
    }

    // Returns true and fills `out` when a fresh press edge is detected.
    bool poll(core::Intent& out) {
#if defined(INPUT_BUTTONS)
        const uint32_t now = millis();
        if (now - m_lastEdgeMs < DEBOUNCE_MS) return false;

        const bool pressed = (digitalRead(BOOT_PIN) == LOW); // active low
        if (pressed == m_pressed) return false;

        m_lastEdgeMs = now;
        m_pressed = pressed;
        if (!pressed) return false; // act on press, not release

        out = core::Intent{};
        out.type = core::IntentType::BUTTON_CLICK;
        out.timestamp = now;
        return true;
#else
        (void)out;
        return false;
#endif
    }

private:
    static constexpr uint8_t  BOOT_PIN    = 0;
    static constexpr uint32_t DEBOUNCE_MS = 30;

    bool     m_pressed{false};
    uint32_t m_lastEdgeMs{0};
};

} // namespace platform

#endif // TARGET_WAVESHARE

#endif // PLATFORM_WAVESHARE_INPUT_H
