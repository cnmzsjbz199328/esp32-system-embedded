#ifndef PLATFORM_CARDPUTER_INPUT_H
#define PLATFORM_CARDPUTER_INPUT_H

#if defined(TARGET_CARDPUTER)

#include <M5Cardputer.h>
#include "core/types.h"

namespace platform {

/**
 * @brief Keyboard + G0 button input source for the M5Stack Cardputer.
 *
 * Produces core::Intent events for AppRouter. Intent coordinates are in the
 * shared 240x240 design space; these sources carry no position, so they stay 0.
 *
 * The Cardputer has no touch panel, so the arrow cluster stands in for swipes:
 *   ,  left    /  right    ;  up    .  down    ENTER  tap    G0  button click
 *
 * isKeyPressed() is used rather than keysState().word because the latter
 * rebuilds a std::vector on every call.
 */
class CardputerInput {
public:
    void begin() { m_prevAny = false; }

    // Returns true and fills `out` when a fresh key or button press is seen.
    bool poll(core::Intent& out) {
        M5Cardputer.update();
        out = core::Intent{};
        out.timestamp = millis();

#if defined(INPUT_BUTTONS)
        if (M5Cardputer.BtnA.wasPressed()) {
            out.type = core::IntentType::BUTTON_CLICK;
            return true;
        }
#endif

#if defined(INPUT_KEYBOARD)
        // M5Cardputer.update() above already ran updateKeyList/updateKeysState;
        // Keyboard_Class has no update() of its own.

        // Edge-detect: only fire on the transition into "a key is down".
        const bool anyDown = (M5Cardputer.Keyboard.isPressed() != 0);
        const bool isEdge  = anyDown && !m_prevAny;
        m_prevAny = anyDown;
        if (!isEdge) return false;

        if (M5Cardputer.Keyboard.isKeyPressed(',')) {
            out.type = core::IntentType::SWIPE_LEFT;
        } else if (M5Cardputer.Keyboard.isKeyPressed('/')) {
            out.type = core::IntentType::SWIPE_RIGHT;
        } else if (M5Cardputer.Keyboard.isKeyPressed(';')) {
            out.type = core::IntentType::SWIPE_UP;
        } else if (M5Cardputer.Keyboard.isKeyPressed('.')) {
            out.type = core::IntentType::SWIPE_DOWN;
        } else {
            out.type = core::IntentType::TAP; // ENTER and everything else
        }
        return true;
#else
        return false;
#endif
    }

private:
    bool m_prevAny{false};
};

} // namespace platform

#endif // TARGET_CARDPUTER

#endif // PLATFORM_CARDPUTER_INPUT_H
