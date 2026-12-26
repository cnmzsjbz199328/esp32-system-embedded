/**
 * bsp_audio.h — ES8311 放音（I2S 输出 + NS4150 功放控制）
 *
 * 用法：
 *     bsp_board_init();
 *     bsp_audio_init();                 // 默认 16kHz，音量 75
 *     bsp_audio_tone(1000, 300);        // 1kHz 响 300ms
 *
 * 依赖 lib/es8311（Espressif 原厂驱动，Apache-2.0）。
 * 录音（ES7210）尚未实现——官方示例未给出 I2S_DIN 引脚，见 docs/hardware_config.md。
 */
#pragma once

#include <Arduino.h>
#include "bsp_pins.h"

/**
 * 初始化 I2C（若尚未初始化）、ES8311 编解码器和 I2S 输出。
 * @param sample_rate 采样率，默认 16000（官方示例值）
 * @param volume      音量 0~100
 * @return true 成功；false 表示 ES8311 未应答或 I2S 安装失败
 */
bool bsp_audio_init(uint32_t sample_rate = 16000, int volume = 75);

/** 释放 I2S 与编解码器资源。 */
void bsp_audio_deinit(void);

/** 设置音量 0~100（ES8311 内部音量寄存器）。 */
void bsp_audio_set_volume(int volume);

/**
 * 切换采样率。相同则直接返回 true。
 *
 * 实现是 deinit + init 而不是 i2s_set_clk：ES8311 要求 MCLK = 256×fs，
 * 而 MCLK 是在 i2s_config_t.fixed_mclk 里定死的，单调 i2s_set_clk 改不动它，
 * 结果是编解码器和 I2S 各跑各的时钟，声音变调。整条重建才自洽。
 *
 * ❗ 会短暂拆掉全双工 I2S，正在录音时不要调用。
 */
bool bsp_audio_set_rate(uint32_t sample_rate);

/** 当前采样率；未初始化时返回 0。 */
uint32_t bsp_audio_get_rate(void);

/**
 * 写入交错的立体声 16-bit PCM。
 * @param frames 帧数（一帧 = 左右各一个样点），缓冲区长度应为 frames*2
 * @return 实际写入的帧数
 */
size_t bsp_audio_write_stereo(const int16_t* interleaved, size_t frames);

/** NS4150 功放开关。放音前开、放完关，可减小底噪和爆音。 */
void bsp_audio_amp(bool on);

/**
 * 写入单声道 16-bit PCM，内部自动复制成左右两声道。
 * @return 实际写入的样点数
 */
size_t bsp_audio_write_mono(const int16_t* samples, size_t count);

/**
 * 播放正弦音（阻塞）。
 * @param freq_hz       频率
 * @param duration_ms   时长
 * @param amplitude_pct 幅度百分比 0~100，默认 40（留余量避免削顶失真）
 */
void bsp_audio_tone(uint32_t freq_hz, uint32_t duration_ms, uint8_t amplitude_pct = 40);

/** 开机提示音：三声上行音阶。用来快速确认扬声器通路。 */
void bsp_audio_beep_startup(void);

/** 编解码器当前是否已成功初始化。 */
bool bsp_audio_ready(void);
