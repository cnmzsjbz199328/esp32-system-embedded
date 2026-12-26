#include "bsp_led.h"

static bool s_ready = false;

void bsp_led_init(uint8_t brightness)
{
    (void)brightness;
    s_ready = true;
}

bool bsp_led_ready(void)
{
    return s_ready;
}

void bsp_led_brightness(uint8_t brightness)
{
    (void)brightness;
}

// --- 立即模式 ---

void bsp_led_set(uint8_t index, uint8_t r, uint8_t g, uint8_t b)
{
    (void)index; (void)r; (void)g; (void)b;
}

void bsp_led_all(uint8_t r, uint8_t g, uint8_t b)
{
    (void)r; (void)g; (void)b;
}

void bsp_led_clear(void)
{
    bsp_led_all(0, 0, 0);
}

// --- 暂存模式 ---

void bsp_led_stage(uint8_t index, uint8_t r, uint8_t g, uint8_t b)
{
    (void)index; (void)r; (void)g; (void)b;
}

void bsp_led_stage_all(uint8_t r, uint8_t g, uint8_t b)
{
    (void)r; (void)g; (void)b;
}

bool bsp_led_commit(bool force)
{
    (void)force;
    return false;
}

// --- 现成效果 ---

void bsp_led_rainbow_step(void)
{
}

void bsp_led_selftest_sweep(void)
{
}
