/**
 * bsp_mp3.h — SD 卡 MP3 播放（libhelix 软解码 → ES8311）
 *
 * 用法：
 *     bsp_audio_init();  bsp_sdcard_init();
 *     bsp_mp3_start();                    // 启动播放任务
 *     bsp_mp3_play("/MP3/test.mp3");      // 立即返回，后台播
 *     bsp_mp3_stop();
 *
 * ❗ 只用 libhelix 的裸解码 API（MP3Decode / MP3FindSyncWord），
 * 不用 ESP8266Audio 的 AudioOutputI2S —— 后者会自己再装一遍 I2S 驱动，
 * 和 bsp_audio_init() 已经装好的全双工 I2S_NUM_0 打架
 * （ES8311 与 ES7210 共用 MCLK/BCLK/LRCK，必须同端口全双工）。
 *
 * ❗ 解码和 i2s_write 都跑在自己的 FreeRTOS 任务上（core 0）。
 * bsp_audio_write_* 用 portMAX_DELAY 阻塞等 DMA，放进 loop() 会直接毁掉 60FPS。
 *
 * 采样率由文件头决定：44.1kHz 的文件会把编解码器从 16kHz 切过去
 * （bsp_audio_set_rate），播完不自动切回，需要录音时自行切。
 */
#pragma once

#include <Arduino.h>

enum class Mp3State : uint8_t {
    IDLE = 0,
    PLAYING,
    DONE,        // 正常播完
    ERROR_OPEN,  // 文件打不开 / SD 没挂载
    ERROR_DECODE // 找不到同步字或解码持续失败
};

/**
 * 字节来源。SD 文件和网络电台的区别只在这里，解码和 I2S 输出完全共用。
 *
 * 实现必须能被另一个任务安全读取（播放任务跑在 core 0）。
 */
struct Mp3Source {
    virtual ~Mp3Source() = default;

    /**
     * 取走最多 len 字节。返回 0 有两种含义，靠 more() 区分：
     * more()==true  → 暂时没数据（网络还没送到），稍后重试
     * more()==false → 真的结束了
     */
    virtual size_t read(uint8_t* dst, size_t len) = 0;

    /** false 表示不会再有数据了。文件读到尾、或流被关掉。 */
    virtual bool more() = 0;
};

/** 启动播放任务。重复调用安全。 */
bool bsp_mp3_start(void);

/**
 * 请求播放一个文件。立即返回；用 bsp_mp3_state() 轮询进度。
 * 正在播时调用会打断当前曲目。
 */
bool bsp_mp3_play(const char* path);

/**
 * 从任意字节源播放（网络电台走这条）。
 * `src` 必须活到播放结束或 bsp_mp3_stop() 之后 —— 播放任务会一直持有它。
 */
bool bsp_mp3_play_source(Mp3Source* src);

/** 请求停止。任务会在下一帧边界收尾并关掉功放。 */
void bsp_mp3_stop(void);

Mp3State bsp_mp3_state(void);

/** 已解码出的 PCM 帧数，用来判断"到底出没出声"。 */
uint32_t bsp_mp3_frames_decoded(void);

/** 文件头解出的采样率与声道数；未开始解码时为 0。 */
uint32_t bsp_mp3_sample_rate(void);
uint8_t  bsp_mp3_channels(void);

/**
 * 本次播放里被跳过的坏帧数，以及"源没数据只能等"的次数。
 * 杂音时先看这两个：坏帧多 → 数据本身有问题；饥饿多 → 缓冲跟不上。
 * 两个都是 0 而仍然刺耳，那就是时钟或电平的问题。
 */
uint32_t bsp_mp3_bad_frames(void);
uint32_t bsp_mp3_starves(void);
