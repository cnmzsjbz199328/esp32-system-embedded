#pragma once

#include <Arduino.h>

// Touch-LCD-1.54 has no WS2812B ring; GPIO48 is CST816 TP_INT. These no-op
// declarations keep the copied BSP surface harmless if a diagnostic includes it.
#define BSP_LED_DEFAULT_BRIGHTNESS 24
#define BSP_LED_MIN_COMMIT_MS      33

void bsp_led_init(uint8_t brightness = BSP_LED_DEFAULT_BRIGHTNESS);
bool bsp_led_ready(void);
void bsp_led_brightness(uint8_t brightness);
void bsp_led_set(uint8_t index, uint8_t r, uint8_t g, uint8_t b);
void bsp_led_all(uint8_t r, uint8_t g, uint8_t b);
void bsp_led_clear(void);
void bsp_led_stage(uint8_t index, uint8_t r, uint8_t g, uint8_t b);
void bsp_led_stage_all(uint8_t r, uint8_t g, uint8_t b);
bool bsp_led_commit(bool force = false);
void bsp_led_rainbow_step(void);
void bsp_led_selftest_sweep(void);
