#ifndef PLATFORM_LCD154_INPUT_H
#define PLATFORM_LCD154_INPUT_H

#if defined(TARGET_LCD154)

#include <Arduino.h>
#include "core/types.h"
#include "bsp/bsp_board.h"
#include "bsp/bsp_pins.h"

namespace platform {

/**
 * @brief Three-button input source for the Waveshare ESP32-S3-Touch-LCD-1.54.
 *
 *   BOOT (GPIO0)  -> APP_NEXT      cycle to next sub-app
 *   KEY  (GPIO4)  -> SWIPE_DOWN    in-app navigate down / cycle selection
 *   PWR  (GPIO5)  -> BUTTON_CLICK  confirm / act inside current sub-app; held 2s powers down
 *
 * All three are active-low with an internal pull-up, wired up by
 * bsp_board_init().
 *
 * NOTE: the pin assignment comes from bsp_pins.h, which records that Waveshare's
 * own documentation has KEY and PWR the wrong way round (it claims KEY=5,
 * PWR=4). The values there were confirmed by pressing each physical key on the
 * board, so do not "fix" them against the datasheet.
 *
 * Buttons carry no position, so Intent x/y stay 0.
 */
class Lcd154Input {
public:
    void begin() {
        // Pin modes are already set by bsp_board_init(); only the edge state
        // needs seeding here, from the current (unpressed) level.
        const uint32_t now = millis();
        for (uint8_t i = 0; i < KEY_COUNT; ++i) {
            m_key[i] = Key{};
            m_key[i].lastEdgeMs = now;
        }
    }

    // Returns true and fills `out` for one button event per call. Multiple keys
    // pressed in the same frame are reported over successive calls rather than
    // dropped.
    bool poll(core::Intent& out) {
        const uint32_t now = millis();

        for (uint8_t i = 0; i < KEY_COUNT; ++i) {
            Key& k = m_key[i];
            const bool pressed = bsp_button_pressed(PINS[i]);

            // Long-press power-off is checked while the key is still held, so it
            // fires at 2s rather than only once the user lets go.
            if (i == IDX_PWR && pressed && !k.longFired &&
                (now - k.pressedAtMs) >= LONG_PRESS_MS && k.pressed) {
                k.longFired = true;
                bsp_power_off();
                // On USB power the latch has no effect and execution continues;
                // swallowing the event keeps a failed shutdown from also being
                // read as an app switch on release.
                continue;
            }

            if (pressed == k.pressed) continue;
            if (now - k.lastEdgeMs < DEBOUNCE_MS) continue;

            k.lastEdgeMs = now;
            k.pressed = pressed;

            if (pressed) {
                k.pressedAtMs = now;
                k.longFired = false;
                if (i == IDX_PWR) {
                    out = core::Intent{};
                    out.type = core::IntentType::VOICE_WAKE;
                    out.timestamp = now;
                    return true;
                }
                continue; // act on release for other keys
            }

            if (k.longFired) continue; // already handled as a long press

            if (i == IDX_PWR) {
                out = core::Intent{};
                out.type = core::IntentType::VOICE_END;
                out.timestamp = now;
                return true;
            }

            out = core::Intent{};
            out.type = INTENTS[i];
            out.timestamp = now;
            return true;
        }

        return false;
    }

private:
    static constexpr uint8_t  KEY_COUNT     = 3;
    static constexpr uint8_t  IDX_PWR       = 2;
    static constexpr uint32_t DEBOUNCE_MS   = 30;
    static constexpr uint32_t LONG_PRESS_MS = 5000;

    static constexpr uint8_t PINS[KEY_COUNT] = { BSP_BTN_BOOT, BSP_BTN_KEY, BSP_BTN_PWR };
    static constexpr core::IntentType INTENTS[KEY_COUNT] = {
        core::IntentType::APP_NEXT,
        core::IntentType::SWIPE_DOWN,
        core::IntentType::BUTTON_CLICK
    };

    struct Key {
        bool     pressed{false};
        bool     longFired{false};
        uint32_t lastEdgeMs{0};
        uint32_t pressedAtMs{0};
    };

    Key m_key[KEY_COUNT];
};

} // namespace platform

#endif // TARGET_LCD154

#endif // PLATFORM_LCD154_INPUT_H
