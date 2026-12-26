#include "bsp_mp3.h"
#include "bsp_audio.h"
#include "bsp_sdcard.h"

#include <mp3dec.h>

// libhelix 一帧最多 1152 样点 × 2 声道。解码器会直接写满这个缓冲，
// 给小了就是越界写，所以这个尺寸不能"看着够用"地缩。
static constexpr size_t PCM_MAX_SAMPLES = 1152 * 2;

// 输入缓冲要能装下最大的一帧（320kbps@32kHz 约 1440 字节）并留出余量，
// 否则 refill 后仍然凑不出整帧，会陷入死循环。
static constexpr size_t IN_BUF_SIZE = 4096;
static constexpr size_t IN_REFILL_THRESHOLD = 2048;

// 网络源暂时没数据时每次等 10ms；连续等这么多次就认为流死了。
// 5 秒足够跨过一次普通的网络抖动，又不至于让用户对着静音的屏幕干等。
static constexpr uint32_t STARVE_WAIT_MS = 10;
static constexpr uint32_t STARVE_MAX     = 500;

static HMP3Decoder s_dec = nullptr;
static TaskHandle_t s_task = nullptr;

static volatile Mp3State s_state = Mp3State::IDLE;
static volatile bool     s_stopRequest = false;
static volatile uint32_t s_frames = 0;
static volatile uint32_t s_rate = 0;
static volatile uint8_t  s_chans = 0;
static volatile uint32_t s_badFrames = 0;
static volatile uint32_t s_starves = 0;

// 单写者交接，和 RadioTask 用的是同一套：主循环写 want，任务读。
static char              s_wantPath[128] = {};
static Mp3Source*        s_wantSource = nullptr;
static volatile uint32_t s_playSeq = 0;
static volatile uint32_t s_doneSeq = 0;

// 任务栈上放不下这些，放静态区。解码器每帧都写满 PCM 缓冲。
static uint8_t s_inBuf[IN_BUF_SIZE];
static int16_t s_pcm[PCM_MAX_SAMPLES];

// ---------------------------------------------------------------------------
// SD 文件源。网络电台用的是另一个实现（见 src/main.cpp），两者只差这一层。

namespace {

class SdFileSource : public Mp3Source {
public:
    bool open(const char* path) {
        if (!bsp_sdcard_ready()) {
            Serial.println("[mp3] SD 未挂载");
            return false;
        }
        m_file = SD_MMC.open(path);
        if (!m_file || m_file.isDirectory()) {
            Serial.printf("[mp3] 打不开 %s\n", path);
            return false;
        }
        Serial.printf("[mp3] 播放 %s (%u 字节)\n", path, (unsigned)m_file.size());
        return true;
    }

    void close() { if (m_file) m_file.close(); }

    size_t read(uint8_t* dst, size_t len) override {
        if (!m_file) return 0;
        const int got = m_file.read(dst, len);
        if (got <= 0) { m_eof = true; return 0; }
        return (size_t)got;
    }

    // 本地文件读不出来就是到尾了，没有"稍后再来"这一说。
    bool more() override { return !m_eof; }

private:
    File m_file;
    bool m_eof{false};
};

SdFileSource s_fileSource;

} // namespace

// ---------------------------------------------------------------------------

static void decodeLoop(Mp3Source* src)
{
    s_frames    = 0;
    s_rate      = 0;
    s_chans     = 0;
    s_badFrames = 0;
    s_starves   = 0;
    s_state     = Mp3State::PLAYING;

    size_t   bytesLeft = 0;   // s_inBuf 里还没被解码器吃掉的字节
    uint8_t* readPtr   = s_inBuf;
    bool     ampOn     = false;
    int      failures  = 0;
    uint32_t starved   = 0;

    while (!s_stopRequest) {
        // 补数据：把剩余字节挪到缓冲头部，再从源头续上。
        if (bytesLeft < IN_REFILL_THRESHOLD) {
            if (bytesLeft > 0 && readPtr != s_inBuf) {
                memmove(s_inBuf, readPtr, bytesLeft);
            }
            readPtr = s_inBuf;

            const size_t got = src->read(s_inBuf + bytesLeft, IN_BUF_SIZE - bytesLeft);
            if (got > 0) {
                bytesLeft += got;
                starved = 0;
            } else if (src->more()) {
                // 网络源还活着，只是这一刻没数据。手上够一帧就继续解，
                // 不够就让出 CPU 等生产者。
                if (bytesLeft < 128) {
                    s_starves++;
                    if (++starved > STARVE_MAX) {
                        Serial.println("[mp3] 数据源饿死，放弃");
                        s_state = Mp3State::ERROR_DECODE;
                        break;
                    }
                    vTaskDelay(pdMS_TO_TICKS(STARVE_WAIT_MS));
                    continue;
                }
            } else if (bytesLeft < 128) {
                break; // 源结束且余量凑不出一帧 —— 正常收尾
            }
        }

        // 跳过 ID3 标签和任何垃圾字节，对齐到帧头。
        const int sync = MP3FindSyncWord(readPtr, (int)bytesLeft);
        if (sync < 0) {
            bytesLeft = 0; // 整个缓冲都没有同步字，丢掉继续找
            if (++failures > 32) {
                Serial.println("[mp3] 持续找不到同步字，放弃");
                s_state = Mp3State::ERROR_DECODE;
                break;
            }
            continue;
        }
        readPtr   += sync;
        bytesLeft -= (size_t)sync;

        int left = (int)bytesLeft;
        const int err = MP3Decode(s_dec, &readPtr, &left, s_pcm, 0);
        bytesLeft = (size_t)left;

        if (err != ERR_MP3_NONE) {
            if (err == ERR_MP3_INDATA_UNDERFLOW || err == ERR_MP3_MAINDATA_UNDERFLOW) {
                continue; // 半帧，等下一轮补够数据
            }
            // 单帧坏了就跳过一个字节继续，整段都坏才放弃。直播流本来就会丢包。
            s_badFrames++;
            if (bytesLeft > 0) { readPtr++; bytesLeft--; }
            if (++failures > 64) {
                Serial.printf("[mp3] 解码持续失败 (err=%d)，放弃\n", err);
                s_state = Mp3State::ERROR_DECODE;
                break;
            }
            continue;
        }
        failures = 0;

        MP3FrameInfo info;
        MP3GetLastFrameInfo(s_dec, &info);
        if (info.outputSamps <= 0 || info.nChans <= 0) continue;

        // 第一帧决定采样率。16kHz 的编解码器直接喂 44.1kHz 会放成慢速低音，
        // 所以要在出第一个样点之前把时钟切过去。
        if (s_rate == 0) {
            s_rate  = (uint32_t)info.samprate;
            s_chans = (uint8_t)info.nChans;
            Serial.printf("[mp3] %d Hz, %d 声道, %d kbps\n",
                          info.samprate, info.nChans, info.bitrate / 1000);

            if (!bsp_audio_set_rate((uint32_t)info.samprate)) {
                s_state = Mp3State::ERROR_DECODE;
                break;
            }
            // 时钟稳定后再开功放，避免切换瞬间的爆音。
            bsp_audio_amp(true);
            ampOn = true;
        }

        if (info.nChans == 2) {
            bsp_audio_write_stereo(s_pcm, (size_t)info.outputSamps / 2);
        } else {
            bsp_audio_write_mono(s_pcm, (size_t)info.outputSamps);
        }
        s_frames += (uint32_t)info.outputSamps / (uint32_t)info.nChans;
    }

    // 收尾静音，把 DMA 里残留的最后一段冲掉，否则会反复播出咔哒声。
    if (ampOn) {
        memset(s_pcm, 0, sizeof(int16_t) * 512);
        bsp_audio_write_mono(s_pcm, 512);
        bsp_audio_amp(false);
    }

    if (s_state == Mp3State::PLAYING) {
        s_state = s_stopRequest ? Mp3State::IDLE : Mp3State::DONE;
    }
    Serial.printf("[mp3] 结束: %u 帧已解码, 坏帧 %u, 饥饿 %u\n",
                  (unsigned)s_frames, (unsigned)s_badFrames, (unsigned)s_starves);
}

static void mp3TaskEntry(void*)
{
    for (;;) {
        if (s_playSeq == s_doneSeq) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        const uint32_t seq = s_playSeq;
        s_stopRequest = false;

        if (s_wantSource != nullptr) {
            decodeLoop(s_wantSource);
        } else if (s_fileSource.open(s_wantPath)) {
            decodeLoop(&s_fileSource);
            s_fileSource.close();
        } else {
            s_state = Mp3State::ERROR_OPEN;
        }

        s_doneSeq = seq;
    }
}

// ---------------------------------------------------------------------------

bool bsp_mp3_start(void)
{
    if (s_task != nullptr) return true;

    s_dec = MP3InitDecoder();
    if (s_dec == nullptr) {
        Serial.println("[mp3] MP3InitDecoder 失败（内存不足）");
        return false;
    }

    // core 0：Arduino 的 loop()（也就是渲染）跑在 core 1。
    // 栈给 8KB：解码本身用静态缓冲，但 SD_MMC 的 FatFs 调用栈不浅。
    // 优先级 2，和 RadioTask 平级：给 3 会让解码抢在生产者前面，
    // 缓冲区反而更容易饿。I2S 的阻塞写本身就是天然节拍器。
    if (xTaskCreatePinnedToCore(mp3TaskEntry, "mp3", 8192, nullptr, 2, &s_task, 0) != pdPASS) {
        Serial.println("[mp3] 播放任务创建失败");
        MP3FreeDecoder(s_dec);
        s_dec = nullptr;
        return false;
    }
    return true;
}

bool bsp_mp3_play(const char* path)
{
    if (s_task == nullptr || path == nullptr || path[0] == '\0') return false;

    s_stopRequest = true;              // 打断正在播的曲目
    strncpy(s_wantPath, path, sizeof(s_wantPath) - 1);
    s_wantPath[sizeof(s_wantPath) - 1] = '\0';
    s_wantSource = nullptr;
    s_playSeq++;
    return true;
}

bool bsp_mp3_play_source(Mp3Source* src)
{
    if (s_task == nullptr || src == nullptr) return false;

    s_stopRequest = true;
    s_wantSource = src;
    s_playSeq++;
    return true;
}

void bsp_mp3_stop(void)
{
    s_stopRequest = true;
}

Mp3State bsp_mp3_state(void)          { return s_state; }
uint32_t bsp_mp3_frames_decoded(void) { return s_frames; }
uint32_t bsp_mp3_sample_rate(void)    { return s_rate; }
uint8_t  bsp_mp3_channels(void)       { return s_chans; }
uint32_t bsp_mp3_bad_frames(void)     { return s_badFrames; }
uint32_t bsp_mp3_starves(void)        { return s_starves; }
