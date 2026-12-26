/**
 * bsp_led.h — WS2812B RGB 灯环（GPIO48 × 8）
 *
 * 引脚与数量来自官方 ESP-IDF `bsp_led.h` 与 Arduino `03_ws2812b_example`
 * 两个独立来源，互相印证。
 *
 * ── 两套 API，别混用 ────────────────────────────────────────────────
 *
 * 1) 立即模式：bsp_led_set / bsp_led_all / bsp_led_clear
 *    每次调用都会 FastLED.show()。适合自检、开机提示、关机前最后一笔——
 *    也就是「一帧只画一次」的场合。
 *
 * 2) 暂存模式：bsp_led_stage(...) × N + bsp_led_commit()
 *    **主循环里每帧驱动灯环时必须走这一套。** 原因是 show() 会阻塞：
 *    8 颗 WS2812B @800kHz = 8 × 24bit × 1.25µs ≈ 240µs，再加 RMT 之后
 *    50µs 的复位间隔。逐颗调 bsp_led_set() 就是 8 次 show，约 2.3ms，
 *    直接吃掉 16ms 帧预算的 14%。stage 只写内存，commit 才推一次线。
 *
 *    commit 还自带限流（BSP_LED_MIN_COMMIT_MS）：灯环不需要 60fps，
 *    30Hz 人眼已经看不出台阶，省下来的一半时间留给渲染。
 *
 * 用法：
 *     bsp_led_init();
 *     bsp_led_all(0, 32, 0);              // 立即：全部暗绿
 *     for (i) bsp_led_stage(i, r, g, b);  // 暂存
 *     bsp_led_commit();                   // 推一次线
 */
#pragma once

#include <Arduino.h>
#include "bsp_pins.h"

/**
 * 亮度上限。整环当电平表用时 8 颗全亮非常刺眼——这是个放在桌面上、
 * 眼睛离屏幕 30cm 的设备，不是舞台灯。默认 32/255 是官方示例的值，
 * 对「一颗指示灯」合适，对「八颗一起亮」偏高，所以 UI 层用 24。
 */
#define BSP_LED_DEFAULT_BRIGHTNESS 24

/** commit 的最小间隔，见文件头的限流说明。 */
#define BSP_LED_MIN_COMMIT_MS      33

/** 初始化灯带并全部熄灭。 */
void bsp_led_init(uint8_t brightness = BSP_LED_DEFAULT_BRIGHTNESS);

/** 灯环是否已初始化。未初始化时所有写入函数都是 no-op。 */
bool bsp_led_ready(void);

/** 全局亮度 0~255。 */
void bsp_led_brightness(uint8_t brightness);

// --- 立即模式（每次调用都 show，勿在每帧路径上用）---

/** 设置单颗颜色并立即推送，index 0~BSP_RGB_LED_COUNT-1。 */
void bsp_led_set(uint8_t index, uint8_t r, uint8_t g, uint8_t b);

/** 所有灯设为同一颜色并立即推送。 */
void bsp_led_all(uint8_t r, uint8_t g, uint8_t b);

/** 全部熄灭并立即推送。 */
void bsp_led_clear(void);

// --- 暂存模式（每帧路径用这一套）---

/** 写入单颗颜色到暂存缓冲，不推线。 */
void bsp_led_stage(uint8_t index, uint8_t r, uint8_t g, uint8_t b);

/** 暂存缓冲全部写为同一颜色，不推线。 */
void bsp_led_stage_all(uint8_t r, uint8_t g, uint8_t b);

/**
 * 把暂存缓冲推到灯上。
 *
 * 距上次 commit 不足 BSP_LED_MIN_COMMIT_MS 则跳过并返回 false——调用方
 * 每帧无脑调即可，不用自己记时间。内容与上次完全相同时同样跳过：静止
 * 画面（暂停、待机）下这能让灯环彻底不占用 CPU。
 *
 * force=true 忽略限流，用于必须立刻可见的一笔（关机前熄灯、报警首闪）。
 */
bool bsp_led_commit(bool force = false);

// --- 现成效果 ---

/** 彩虹跑马灯，每调用一次前进一步。走暂存+commit，可放在 loop() 里。 */
void bsp_led_rainbow_step(void);

/** 自检用：逐颗白、再红→绿→蓝各闪一遍。阻塞约 1.9 秒，只在自检时调。 */
void bsp_led_selftest_sweep(void);
