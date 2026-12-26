#include "bsp_led.h"

#include <FastLED.h>
#include <string.h>

static CRGB     s_leds[BSP_RGB_LED_COUNT];   // 已推到线上的内容
static CRGB     s_stage[BSP_RGB_LED_COUNT];  // 暂存缓冲
static bool     s_ready = false;
static uint32_t s_lastCommitMs = 0;
static bool     s_everCommitted = false;

void bsp_led_init(uint8_t brightness)
{
    if (s_ready) return;
    // WS2812B 线序为 GRB，FastLED 的 WS2812B 类型已内置处理
    FastLED.addLeds<WS2812B, BSP_RGB_LED, GRB>(s_leds, BSP_RGB_LED_COUNT);
    FastLED.setBrightness(brightness);
    s_ready = true;
    memset(s_stage, 0, sizeof(s_stage));
    bsp_led_clear();
}

bool bsp_led_ready(void)
{
    return s_ready;
}

void bsp_led_brightness(uint8_t brightness)
{
    if (!s_ready) return;
    FastLED.setBrightness(brightness);
    FastLED.show();
}

// --- 立即模式 ---

void bsp_led_set(uint8_t index, uint8_t r, uint8_t g, uint8_t b)
{
    if (!s_ready || index >= BSP_RGB_LED_COUNT) return;
    s_leds[index]  = CRGB(r, g, b);
    s_stage[index] = s_leds[index];   // 暂存与线上保持一致，否则下一次
                                      // commit 的「内容未变」判断会失准
    FastLED.show();
    s_lastCommitMs  = millis();
    s_everCommitted = true;
}

void bsp_led_all(uint8_t r, uint8_t g, uint8_t b)
{
    if (!s_ready) return;
    for (int i = 0; i < BSP_RGB_LED_COUNT; i++) {
        s_leds[i]  = CRGB(r, g, b);
        s_stage[i] = s_leds[i];
    }
    FastLED.show();
    s_lastCommitMs  = millis();
    s_everCommitted = true;
}

void bsp_led_clear(void)
{
    bsp_led_all(0, 0, 0);
}

// --- 暂存模式 ---

void bsp_led_stage(uint8_t index, uint8_t r, uint8_t g, uint8_t b)
{
    if (!s_ready || index >= BSP_RGB_LED_COUNT) return;
    s_stage[index] = CRGB(r, g, b);
}

void bsp_led_stage_all(uint8_t r, uint8_t g, uint8_t b)
{
    if (!s_ready) return;
    for (int i = 0; i < BSP_RGB_LED_COUNT; i++) s_stage[i] = CRGB(r, g, b);
}

bool bsp_led_commit(bool force)
{
    if (!s_ready) return false;

    const uint32_t now = millis();
    if (!force && s_everCommitted &&
        (uint32_t)(now - s_lastCommitMs) < BSP_LED_MIN_COMMIT_MS) {
        return false;
    }

    // 内容没变就别推线。静止画面下这一句让灯环的每帧开销归零，而不是
    // 每 33ms 白白阻塞 240µs 去重画同一个画面。
    if (s_everCommitted && memcmp(s_stage, s_leds, sizeof(s_leds)) == 0) {
        return false;
    }

    memcpy(s_leds, s_stage, sizeof(s_leds));
    FastLED.show();
    s_lastCommitMs  = now;
    s_everCommitted = true;
    return true;
}

// --- 现成效果 ---

void bsp_led_rainbow_step(void)
{
    if (!s_ready) return;
    static uint8_t hue = 0;
    fill_rainbow(s_stage, BSP_RGB_LED_COUNT, hue++, 255 / BSP_RGB_LED_COUNT);
    bsp_led_commit();
}

void bsp_led_selftest_sweep(void)
{
    if (!s_ready) return;

    // 逐颗点亮：数一下实际亮了几颗，可确认 BSP_RGB_LED_COUNT 是否正确。
    // 同时记下点亮顺序——core::LedCue 的频谱条和进度条都假设 index 0..7
    // 在物理上是连续的一圈，方向反了整个电平表就是镜像的。
    for (int i = 0; i < BSP_RGB_LED_COUNT; i++) {
        bsp_led_stage_all(0, 0, 0);
        bsp_led_stage((uint8_t)i, 255, 255, 255);
        bsp_led_commit(true);
        delay(120);
    }

    // 三原色全亮：确认颜色顺序没接反（应依次看到 红、绿、蓝）
    const uint8_t order[3][3] = { {255,0,0}, {0,255,0}, {0,0,255} };
    for (int c = 0; c < 3; c++) {
        bsp_led_stage_all(order[c][0], order[c][1], order[c][2]);
        bsp_led_commit(true);
        delay(350);
    }
    bsp_led_clear();
}
