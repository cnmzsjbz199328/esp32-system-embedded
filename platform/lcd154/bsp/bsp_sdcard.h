/**
 * bsp_sdcard.h — Micro SD over SD_MMC 4-bit (SDIO)
 *
 * 用法：
 *     bsp_board_init();
 *     bsp_sdcard_init();
 *     File f = SD_MMC.open("/test.mp3");
 *
 * ❗ 这张卡走 **SD_MMC 4-bit (SDIO)**，不是 SPI。引脚见 bsp_pins.h
 * （CLK=16 / CMD=15 / D0..D3=17,18,13,14），来源是官方 ESP-IDF 工程的
 * bsp_sdcard.h，esp32_test 里实测挂载成功（SDHC 32GB）。
 *
 * 与其它外设不冲突：LCD 占 21/38/39/40/45/46，I2S 占 7~12，
 * I2C 占 41/42，按键 0/4/5，电源 1/2/3，RGB 灯 48。
 */
#pragma once

#include <Arduino.h>
#include <SD_MMC.h>
#include "bsp_pins.h"

/**
 * 挂载 SD 卡（4-bit SDIO）。重复调用安全，已挂载时直接返回 true。
 * @return true 挂载成功；false 表示没插卡、卡未格式化或引脚不对
 */
bool bsp_sdcard_init(void);

/** 卸载。 */
void bsp_sdcard_deinit(void);

/** 当前是否已挂载。 */
bool bsp_sdcard_ready(void);

/** 卡容量，MB。未挂载时返回 0。 */
uint64_t bsp_sdcard_size_mb(void);

/** sdcard_type_t 的原始值：1=MMC 2=SDSC 3=SDHC 0=none。 */
uint8_t bsp_sdcard_type(void);
