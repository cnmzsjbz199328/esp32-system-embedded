#include "apps/app_router.h"

#if defined(ARDUINO)

#include <Arduino.h>

#include "audio/stream_buffer.h"

#if defined(TARGET_LCD085) || defined(TARGET_LCD154)
#define TARGET_LCD_AUDIO_BOARD 1
#endif

// The radio's ring buffer. 64KB is ~9 seconds at the 56kbps the BBC stream
// actually runs at — ample runway for a Wi-Fi hiccup, and it costs nothing worth
// counting out of 8MB of PSRAM, which CLAUDE.md reserves for precisely this.
//
// Sized against startup latency, not capacity: StreamPump waits for 35% before
// it lets the decoder start, so this is also a ~3s delay before the first sound.
// Doubling the buffer would double that wait.
//
// Declared up here because the board shims below report its health.
static constexpr size_t RADIO_BUFFER_BYTES = 64 * 1024;
static audio::StreamBuffer radioBuffer;

// --- Board selection -------------------------------------------------------
// Each target supplies the same four symbols to the shared setup()/loop():
//   boardPreInit() → anything that must run before Serial, i.e. before any
//                    other line of setup() (see the LCD-0.85 power latch)
//   boardInit()    → bring up the panel and input hardware
//   boardFlush()   → publish the composed frame; a no-op on boards that draw
//                    straight to the panel, a sprite push on those that do not
//   canvas         → a render::GfxCanvas the AppRouter can draw through
//   input          → an input source with poll(core::Intent&)
#if defined(TARGET_WAVESHARE)

#include "platform/waveshare/gfx_lovyan.h"
#include "platform/waveshare/input_waveshare.h"

static platform::LGFX_Waveshare154     gfx;
static platform::WaveshareCanvasAdapter canvas(gfx);
static platform::WaveshareInput         input;

static void boardPreInit() {}
static void boardFlush()   {}

static void boardInit() {
    gfx.init();
    gfx.setBrightness(128);
    gfx.fillScreen(core::Color565::BLACK);
    // Panel dimensions are only valid after init(); this seeds the Viewport
    // that maps the shared 240x240 design space onto the real display.
    canvas.setScreenSize(gfx.width(), gfx.height());
    input.begin();
}

#elif defined(TARGET_CARDPUTER)

#include "platform/cardputer/gfx_m5.h"
#include "platform/cardputer/input_cardputer.h"

static platform::CardputerCanvasAdapter canvas(M5Cardputer.Display);
static platform::CardputerInput         input;

static void boardPreInit() {}
static void boardFlush()   {}

static void boardInit() {
    auto cfg = M5.config();
    M5Cardputer.begin(cfg);
    M5Cardputer.Display.setBrightness(128);
    M5Cardputer.Display.fillScreen(core::Color565::BLACK);
    // 240x135 on this board — the Viewport letterboxes the 240x240 design.
    canvas.setScreenSize(M5Cardputer.Display.width(), M5Cardputer.Display.height());
    input.begin();
}

#elif defined(TARGET_LCD_AUDIO_BOARD)

#if defined(TARGET_LCD085)
  #include "platform/lcd085/gfx_lcd085.h"
  #include "platform/lcd085/input_lcd085.h"
  #include "platform/lcd085/bsp/bsp_board.h"
  #include "platform/lcd085/bsp/bsp_audio.h"
  #include "platform/lcd085/bsp/bsp_sdcard.h"
  #include "platform/lcd085/bsp/bsp_mp3.h"
  #include "platform/lcd085/bsp/bsp_led.h"
  using BoardCanvasAdapter = platform::Lcd085CanvasAdapter;
  using BoardInput = platform::Lcd085Input;
#elif defined(TARGET_LCD154)
  #include "platform/lcd154/gfx_lcd154.h"
  #include "platform/lcd154/input_lcd154.h"
  #include "platform/lcd154/bsp/bsp_board.h"
  #include "platform/lcd154/bsp/bsp_audio.h"
  #include "platform/lcd154/bsp/bsp_sdcard.h"
  #include "platform/lcd154/bsp/bsp_mp3.h"
  using BoardCanvasAdapter = platform::Lcd154CanvasAdapter;
  using BoardInput = platform::Lcd154Input;
#endif

// `lcd` is the BspLGFX instance defined in bsp_display.cpp — the same object the
// esp32_test bring-up firmware validated the board panel geometry against.
//
// Frames are composed into `frame` and pushed whole. Drawing straight to the
// panel visibly flickers: the render loop clears the screen and repaints it from
// scratch 60 times a second, and the panel displays every intermediate state.
static lgfx::LGFX_Sprite frame(&lcd);

// Points at the sprite once it exists; falls back to the panel if the 32KB
// allocation fails, which flickers but still shows the UI.
static BoardCanvasAdapter canvas(frame);
static BoardInput         input;
static bool               frameBuffered = false;

// Must be the very first statement executed in setup(): GPIO2 is a software
// power latch, and on battery the board drops dead the moment the user releases
// PWR unless it is already high. Everything else, Serial included, comes after.
static void boardPreInit() {
    bsp_board_init();
}

static void boardInit() {
    bsp_display_init();
    bsp_backlight_brightness(128);
    lcd.fillScreen(core::Color565::BLACK);

    // 128x128 consumes 32KB; 240x240 consumes 115KB. The larger panel uses
    // PSRAM so the UI does not crowd internal heap needed by Wi-Fi and audio.
    frame.setPsram(
#if defined(TARGET_LCD154)
        true
#else
        false
#endif
    );
    frame.setColorDepth(16);
    frameBuffered = (frame.createSprite(lcd.width(), lcd.height()) != nullptr);
    if (frameBuffered) {
        canvas.setTarget(frame);
    } else {
        // Out of SRAM: draw straight to the panel. It flickers, but a flickering
        // UI beats a blank one, and this way the failure is visible and logged
        // rather than silent.
        Serial.println("[gfx] framebuffer allocation failed; drawing direct (will flicker)");
        canvas.setTarget(lcd);
    }

    // The Viewport maps the shared 240x240 design space onto the real panel.
    canvas.setScreenSize(lcd.width(), lcd.height());
    input.begin();

    // ES8311 + I2S + the NS4150 amp. Until this ran, the board had a working
    // speaker that nothing had ever powered up — every "no audio" symptom was
    // this line's absence, not a missing decoder.
    //
    // 16kHz because that is the rate esp32_test validated and what the mic side
    // needs; ES7210 shares MCLK/BCLK/LRCK with ES8311, so this one call installs
    // the full-duplex I2S both of them use. Streaming audio will want 44.1k and
    // therefore a re-init — that belongs with the decoder, not here.
    if (!bsp_audio_init(16000, 75)) {
        Serial.println("[audio] codec init failed; the board will stay silent");
    }

    // Optional: the firmware runs fine without a card, it just cannot play local
    // files. Mounted here rather than lazily so the failure shows up in the boot
    // log next to everything else that came up.
    bsp_sdcard_init();

    // Decoding and the blocking i2s_write both live on this task's core, never
    // on the render loop's.
    bsp_mp3_start();

    // The 8-LED ring. Until this ran it had never been powered up at all — not
    // "underused", dark. It is the device's second display: see core/led_cue.h
    // for what the panel hands off to it and why.
#if defined(TARGET_LCD085)
    bsp_led_init();
#endif
}

// Publish the frame the router just composed. One DMA-able push per frame is
// what removes the flicker; nothing is visible on the panel until it runs.
static void boardFlush() {
    if (frameBuffered) frame.pushSprite(0, 0);
}

#endif

// Audio shims, so the shared code below does not have to be written twice. The
// LCD-0.85 and Touch-LCD-1.54 both expose ES8311 + ES7210 + SD_MMC here; other
// targets answer honestly that they have none rather than pretending the calls
// succeeded.
#if defined(TARGET_LCD_AUDIO_BOARD)
static constexpr uint32_t BOARD_AUDIO_RATE = 16000;
static bool boardAudioReady() { return bsp_audio_ready(); }
static void boardAudioStartupChime() { bsp_audio_beep_startup(); }
static void boardAudioTone(uint32_t freqHz, uint32_t ms) { bsp_audio_tone(freqHz, ms); }

// Prints the card's root as JSON lines. Enumerating a directory is milliseconds
// of SDIO, not the seconds a network probe costs, so it answers inline.
static void boardSdList(const char* path) {
    if (!bsp_sdcard_ready()) {
        Serial.println("{\"status\":\"err\",\"msg\":\"sd_not_mounted\"}");
        return;
    }
    if (path == nullptr || path[0] == '\0') path = "/";
    File root = SD_MMC.open(path);
    if (!root || !root.isDirectory()) {
        Serial.printf("{\"status\":\"err\",\"msg\":\"not_a_directory\",\"path\":\"%s\"}\n", path);
        return;
    }
    Serial.printf("{\"status\":\"ok\",\"type\":%u,\"size_mb\":%llu}\n",
                  (unsigned)bsp_sdcard_type(), bsp_sdcard_size_mb());
    for (File e = root.openNextFile(); e; e = root.openNextFile()) {
        Serial.printf("{\"entry\":\"%s\",\"dir\":%s,\"size\":%u}\n",
                      e.name(), e.isDirectory() ? "true" : "false", (unsigned)e.size());
        e.close();
    }
    root.close();
    Serial.println("{\"status\":\"ok\",\"msg\":\"sd_list_end\"}");
}

static void boardMp3Play(const char* path) {
    if (path == nullptr || path[0] == '\0') {
        Serial.println("{\"status\":\"err\",\"msg\":\"missing_path\"}");
        return;
    }
    if (!bsp_mp3_play(path)) {
        Serial.println("{\"status\":\"err\",\"msg\":\"mp3_task_not_running\"}");
        return;
    }
    // Returns as soon as the request is queued. Poll mp3_status for the result:
    // decoding a six-second file takes far longer than a CLI round trip.
    Serial.printf("{\"status\":\"ok\",\"msg\":\"queued\",\"path\":\"%s\"}\n", path);
}

static void boardMp3Status() {
    // bad/starve/underrun are what separate "the audio itself is wrong" from
    // "the audio is fine but arriving too slowly" when something sounds off.
    Serial.printf("{\"status\":\"ok\",\"state\":%d,\"frames\":%lu,\"rate\":%lu,\"chans\":%u,"
                  "\"bad\":%lu,\"starve\":%lu,\"fill\":%.2f,\"under\":%lu,\"over\":%lu}\n",
                  (int)bsp_mp3_state(),
                  (unsigned long)bsp_mp3_frames_decoded(),
                  (unsigned long)bsp_mp3_sample_rate(),
                  (unsigned)bsp_mp3_channels(),
                  (unsigned long)bsp_mp3_bad_frames(),
                  (unsigned long)bsp_mp3_starves(),
                  radioBuffer.fillRatio(),
                  (unsigned long)radioBuffer.underruns(),
                  (unsigned long)radioBuffer.overruns());
}

static void boardMp3Stop() {
    bsp_mp3_stop();
    Serial.println("{\"status\":\"ok\",\"msg\":\"stopping\"}");
}
#else
static constexpr uint32_t BOARD_AUDIO_RATE = 0;
static bool boardAudioReady() { return false; }
static void boardAudioStartupChime() {}
static void boardAudioTone(uint32_t, uint32_t) {}
static void boardSdList(const char*) { Serial.println("{\"status\":\"err\",\"msg\":\"no_sd_on_this_board\"}"); }
static void boardMp3Play(const char*) { Serial.println("{\"status\":\"err\",\"msg\":\"no_sd_on_this_board\"}"); }
static void boardMp3Status() { Serial.println("{\"status\":\"err\",\"msg\":\"no_sd_on_this_board\"}"); }
static void boardMp3Stop() { Serial.println("{\"status\":\"err\",\"msg\":\"no_sd_on_this_board\"}"); }
#endif
// ---------------------------------------------------------------------------

#include "core/network_state.h"
#include "core/serial_cli.h"
#include "audio/stream_buffer.h"
#include "net/net_esp32.h"
#include "net/radio_task.h"
#include "net/diag_task.h"
#include "core/audio_arbiter.h"
#include "core/system_status.h"
#include "net/weather_task.h"
#include "net/voice_task.h"
#include "net/music_task.h"
#include "core/vad.h"

#if defined(TARGET_LCD085)
  #include "platform/lcd085/bsp/bsp_time.h"
  #include "platform/lcd085/bsp/bsp_store.h"
  #include "platform/lcd085/bsp/bsp_mic.h"
#elif defined(TARGET_LCD154)
  #include "platform/lcd154/bsp/bsp_time.h"
  #include "platform/lcd154/bsp/bsp_store.h"
  #include "platform/lcd154/bsp/bsp_mic.h"
#endif

static apps::AppRouter appRouter;
static unsigned long lastMillis = 0;

static core::NetworkManager network;
static net::WiFiLink        wifi;
static net::RadioTask       radioNet;
static net::DiagTask        diagNet;
static net::WeatherTask     weatherNet;
static net::VoiceTask       voiceNet;
static net::MusicTask       musicNet;

static core::AudioArbiter   audioArbiter;
static core::Vad            vadDetector(1500);

#if defined(TARGET_LCD_AUDIO_BOARD)
// PSRAM 480KB buffer for 16kHz 16-bit PCM voice recording (15 seconds max)
static constexpr size_t VOICE_PCM_MAX_SAMPLES = 16000 * 15;
static int16_t* s_voicePcmBuf = nullptr;
#endif

static void serviceTimeSync() {
#if defined(TARGET_LCD_AUDIO_BOARD)
    static bool s_timeSynced = false;
    if (network.isConnected() && !s_timeSynced) {
        bsp_time_begin();
        s_timeSynced = true;
    }
    if (s_timeSynced) {
        tm timeinfo;
        if (bsp_time_now(timeinfo)) {
            appRouter.getDashboardApp().getTimeManagerMutable().syncFrom(
                timeinfo.tm_year + 1900,
                timeinfo.tm_mon + 1,
                timeinfo.tm_mday,
                timeinfo.tm_hour,
                timeinfo.tm_min,
                timeinfo.tm_sec
            );
        }
    }
#endif
}

static void serviceWeather() {
    static unsigned long s_lastWeatherFetch = 0;
    if (network.isConnected()) {
        if (s_lastWeatherFetch == 0 || millis() - s_lastWeatherFetch > 10 * 60 * 1000) {
            s_lastWeatherFetch = millis();
            weatherNet.request("Adelaide");
        }
    }
    core::WeatherData data;
    if (weatherNet.consume(data)) {
        appRouter.getDashboardApp().setWeather(data);
    }
}

static void serviceTelemetry(float dt) {
#if defined(TARGET_LCD_AUDIO_BOARD)
    static float s_telemetryTimer = 0.0f;
    s_telemetryTimer += dt;
    if (s_telemetryTimer >= 1.0f) {
        s_telemetryTimer = 0.0f;
        float batVolt = bsp_battery_mv() / 1000.0f;
        uint8_t batPct = bsp_battery_level();
        bool charging = bsp_is_charging();

        uint32_t freeRam = ESP.getFreeHeap() / 1024;
        uint32_t uptime = millis() / 1000;
        uint8_t cpuUsage = (uint8_t)(dt > 0 ? (dt * 1000.0f * 100.0f / 16.0f) : 10);
        if (cpuUsage > 100) cpuUsage = 100;

        appRouter.getDashboardApp().setTelemetry(cpuUsage, freeRam, uptime, batVolt, batPct, charging);
    }
#endif
}

static void serviceReminderStore(float dt) {
#if defined(TARGET_LCD_AUDIO_BOARD)
    static bool s_loaded = false;
    static float s_dirtyTimer = 0.0f;
    auto& mgr = appRouter.getReminderApp().getReminderManagerMutable();
    if (!s_loaded) {
        s_loaded = true;
        uint8_t buf[256]{};
        size_t len = bsp_store_get("rem", buf, sizeof(buf));
        if (len > 0) {
            mgr.deserialize(buf, len);
        }
    }
    // Coalesce writes: NVS has a finite erase budget, and a burst of voice edits
    // would otherwise be one write each. Timed off the real frame delta — a
    // hardcoded 16ms drifts whenever a frame runs long, which is exactly when
    // the network work that triggers these edits is happening.
    if (mgr.isDirty()) {
        s_dirtyTimer += dt;
        if (s_dirtyTimer >= 2.0f) {
            s_dirtyTimer = 0.0f;
            uint8_t buf[256]{};
            size_t written = mgr.serialize(buf, sizeof(buf));
            if (written > 0) {
                bsp_store_put("rem", buf, written);
            }
            mgr.clearDirty();
        }
    } else {
        s_dirtyTimer = 0.0f;
    }
#endif
}

#if defined(TARGET_LCD_AUDIO_BOARD)
// A TTS clip is a couple of sentences. Anything past this is a stalled stream,
// not speech, and must not go on holding the highest-priority audio owner.
static constexpr uint32_t TTS_MAX_PLAY_MS = 30000;

// Defined further down with the other Mp3Source bridges, which have to come
// after the tasks they read from.
static void boardTtsStartDecode();
static void boardTtsStopDecode();

// The single exit from SPEAKING. Restores the mic's sample rate, releases the
// arbiter, and restarts whichever owner was suspended — release() hands that
// back, and dropping it on the floor is what leaves the radio silent after the
// assistant speaks over it.
static void endTtsPlayback(core::VoiceAssistantEngine& engine) {
    boardTtsStopDecode();

    // Playback may have switched the codec to the clip's rate (Edge-TTS returns
    // 24kHz); the mic needs 16kHz back before the next capture.
    bsp_audio_set_rate(16000);

    const core::AudioOwner resume = audioArbiter.release(core::AudioOwner::VOICE_TTS);
    engine.setState(core::VoiceState::IDLE);

    // Put the suspended owner back into the state its own service function
    // reacts to, rather than re-acquiring and re-opening the stream here. That
    // keeps acquisition logic in exactly one place per owner; doing it twice is
    // how the radio ended up being torn down and restarted on the same frame.
    if (resume == core::AudioOwner::RADIO) {
        // The socket died with the preemption, so this is a genuine reconnect —
        // serviceRadioNetwork() resolves and re-streams off CONNECTING.
        appRouter.getRadioApp().getRadioManagerMutable().beginConnect();
    }
    // MUSIC needs nothing here: serviceMusicNetwork() re-acquires by itself on
    // the next frame while the app is still PLAYING. Forcing a resume would be
    // wrong anyway — MusicApp::onExit() parks the app in PAUSED, so a blind
    // restore would restart music the user had already walked away from.
}
#endif

static void serviceVoice() {
#if defined(TARGET_LCD_AUDIO_BOARD)
    auto& engine = appRouter.getVoiceAssistantApp().getEngineMutable();
    static bool s_recording = false;
    static bool s_ttsAcquired = false;
    static bool s_ttsDecoding = false;

    // VAD runs over the capture buffer with a cursor, one 20ms frame per step.
    // Sampling "the last 320 samples" every render frame instead would feed the
    // detector the same audio repeatedly at 60Hz, which makes its frame counters
    // — and therefore the 15s hard cap — measure render frames, not seconds.
    static size_t s_vadCursor = 0;
    if (s_recording && s_voicePcmBuf) {
        // Feed the LED ring's level meter. This is the only "is it hearing me"
        // feedback the user gets: the panel is showing the dialog, and 21
        // columns have no room for a level bar as well.
        //
        // Scaled against a quarter of full scale rather than 32767 — normal
        // speech at arm's length peaks nowhere near clipping, and dividing by
        // full scale produces a meter that never leaves the first LED.
        const uint16_t peak = bsp_mic_peak_level();
        float level = static_cast<float>(peak) / 8192.0f;
        if (level > 1.0f) level = 1.0f;
        appRouter.getVoiceAssistantApp().setMicLevel(level);

        const size_t samples = bsp_mic_capture_samples();
        core::VadState vadSt = vadDetector.state();
        while (s_vadCursor + core::Vad::FRAME_SIZE <= samples &&
               vadSt != core::VadState::DONE) {
            vadSt = vadDetector.processFrame(s_voicePcmBuf + s_vadCursor,
                                             core::Vad::FRAME_SIZE);
            s_vadCursor += core::Vad::FRAME_SIZE;
        }
        if (vadSt == core::VadState::DONE) {
            bsp_mic_stop_capture();
            s_recording = false;
            // Nothing was ever spoken — the 15s cap expired over silence. Sending
            // it would spend an ASR round trip to be told so.
            if (s_vadCursor == 0 || samples < core::Vad::FRAME_SIZE * 3) {
                engine.setState(core::VoiceState::IDLE);
            } else {
                engine.setState(core::VoiceState::THINKING);
                voiceNet.request(s_voicePcmBuf, samples);
            }
        }
    }

    net::VoiceResult res;
    if (voiceNet.consume(res)) {
        if (res.success) {
            engine.addDialog("USER", res.text);
            engine.addDialog("AI", res.speech);
            Serial.printf("[voice] Recognized: USER='%s' AI='%s'\n", res.text, res.speech);

            // Execute Actions
            if (std::strcmp(res.action, "LAUNCH_SOLAR_SYSTEM") == 0) {
                appRouter.switchApp(apps::AppID::SCIENCE_LAB);
                appRouter.getScienceLabApp().setMode(apps::ScienceMode::SOLAR_SYSTEM);
            } else if (std::strcmp(res.action, "LAUNCH_FOURIER") == 0) {
                appRouter.switchApp(apps::AppID::SCIENCE_LAB);
                appRouter.getScienceLabApp().setMode(apps::ScienceMode::FOURIER_EPICYCLE);
            } else if (std::strcmp(res.action, "LAUNCH_CHAOS_PENDULUM") == 0) {
                appRouter.switchApp(apps::AppID::SCIENCE_LAB);
                appRouter.getScienceLabApp().setMode(apps::ScienceMode::DOUBLE_PENDULUM);
            } else if (std::strcmp(res.action, "LAUNCH_SCIENCE_LAB") == 0) {
                appRouter.switchApp(apps::AppID::SCIENCE_LAB);
            } else if (std::strcmp(res.action, "LAUNCH_REMINDER") == 0) {
                appRouter.switchApp(apps::AppID::REMINDER);
            } else if (std::strcmp(res.action, "LAUNCH_RADIO") == 0) {
                appRouter.switchApp(apps::AppID::RADIO);
            } else if (std::strcmp(res.action, "LAUNCH_MUSIC") == 0) {
                appRouter.switchApp(apps::AppID::MUSIC);
            } else if (std::strcmp(res.action, "LAUNCH_DASHBOARD") == 0) {
                appRouter.switchApp(apps::AppID::DASHBOARD);
            } else if (std::strcmp(res.action, "ADD_REMINDER_SUCCESS") == 0) {
                appRouter.getReminderApp().getReminderManagerMutable().add(res.reminderHour, res.reminderMin, res.reminderTitle);
            }

            // A "beep" result carries no audioUrl: the screen changing is the
            // acknowledgement, and speaking it back is redundant latency.
            if (res.audioUrl[0] != '\0' &&
                audioArbiter.acquire(core::AudioOwner::VOICE_TTS)) {
                s_ttsAcquired = true;
                engine.setState(core::VoiceState::SPEAKING);
                // Recording must stop before anything can change the sample rate:
                // bsp_audio_set_rate() tears down the full-duplex I2S that the mic
                // shares with the codec (see bsp_audio.h).
                bsp_mic_stop_capture();
                s_recording = false;
                voiceNet.requestTts(res.audioUrl);
                s_ttsDecoding = false;
            } else {
                engine.setState(core::VoiceState::IDLE);
            }
        } else {
            // ASR failed: say so on screen in ASCII. Per D-1 the speaker is the
            // main output channel, so a silent failure would leave no feedback.
            engine.addDialog("AI", res.error[0] ? res.error : "ASR FAILED");
            engine.setState(core::VoiceState::IDLE);
        }
    }

    // --- TTS playback ------------------------------------------------------
    // Every exit from SPEAKING has to release the arbiter. VOICE_TTS outranks
    // both RADIO and MUSIC, so a state that holds it and never lets go blocks
    // all audio on the board permanently.
    if (s_ttsAcquired) {
        static uint32_t s_ttsWaitStart = 0;

        if (!s_ttsDecoding) {
            if (voiceNet.ttsPrebuffered()) {
                boardTtsStartDecode();
                s_ttsDecoding = true;
                s_ttsWaitStart = millis();
            } else if (voiceNet.ttsFailed()) {
                engine.addDialog("AI", "TTS FAILED");
                endTtsPlayback(engine);
                s_ttsAcquired = false;
            }
        } else {
            const Mp3State st = bsp_mp3_state();
            // ERROR_* as well as DONE: a decode that fails must not strand the
            // arbiter. The timeout is the backstop for a stream that stalls
            // without ever reporting either.
            const bool finished = (st == Mp3State::DONE ||
                                   st == Mp3State::ERROR_OPEN ||
                                   st == Mp3State::ERROR_DECODE);
            const bool timedOut = (millis() - s_ttsWaitStart) > TTS_MAX_PLAY_MS;
            if (finished || timedOut) {
                if (timedOut) Serial.println("[tts] playback timed out; releasing audio");
                endTtsPlayback(engine);
                s_ttsAcquired = false;
                s_ttsDecoding = false;
            }
        }
    }
#endif
}

#if defined(TARGET_LCD_AUDIO_BOARD)
class RadioStreamSource : public Mp3Source {
public:
    size_t read(uint8_t* dst, size_t len) override {
        if (!radioNet.prebuffered()) return 0;
        return radioBuffer.read(dst, len);
    }
    bool more() override {
        return radioNet.streaming() || radioBuffer.used() > 0;
    }
};
static RadioStreamSource radioSource;

class MusicStreamSource : public Mp3Source {
public:
    size_t read(uint8_t* dst, size_t len) override {
        if (!musicNet.prebuffered()) return 0;
        return radioBuffer.read(dst, len);
    }
    bool more() override {
        return musicNet.streaming() || radioBuffer.used() > 0;
    }
};
static MusicStreamSource musicSource;

// TTS shares the same ring buffer as radio and music. That is safe precisely
// because AudioArbiter guarantees only one of the three owns the decoder at a
// time — and it saves a second PSRAM allocation.
class TtsStreamSource : public Mp3Source {
public:
    size_t read(uint8_t* dst, size_t len) override {
        if (!voiceNet.ttsPrebuffered()) return 0;
        return radioBuffer.read(dst, len);
    }
    bool more() override {
        return voiceNet.ttsStreaming() || radioBuffer.used() > 0;
    }
};
static TtsStreamSource ttsSource;

static void     boardRadioStartDecode() { bsp_mp3_play_source(&radioSource); }
static void     boardMusicStartDecode() { bsp_mp3_play_source(&musicSource); }
static void     boardTtsStartDecode()   { bsp_mp3_play_source(&ttsSource); }
static void     boardRadioStopDecode()  { radioNet.stopStream(); bsp_mp3_stop(); }
static void     boardMusicStopDecode()  { musicNet.stopStream(); bsp_mp3_stop(); }
static void     boardTtsStopDecode()    { voiceNet.stopTts();    bsp_mp3_stop(); }
static uint32_t boardRadioFramesDecoded() { return bsp_mp3_frames_decoded(); }
#else
static void     boardRadioStartDecode() {}
static void     boardMusicStartDecode() {}
static void     boardRadioStopDecode()  { radioNet.stopStream(); }
static void     boardMusicStopDecode()  { musicNet.stopStream(); }
static uint32_t boardRadioFramesDecoded() { return 0; }
#endif

static constexpr unsigned long FRAME_MS = 16; // ~60 FPS

void setup() {
    boardPreInit();

    Serial.begin(115200);
    Serial.println("Cyber Desk Companion - Master Firmware Initializing...");

    boardInit();

    boardAudioStartupChime();

    uint8_t* radioStorage = (uint8_t*)ps_malloc(RADIO_BUFFER_BYTES);
    if (radioStorage != nullptr) {
        radioBuffer.init(radioStorage, RADIO_BUFFER_BYTES);
        radioNet.attachBuffer(&radioBuffer);
        musicNet.attachBuffer(&radioBuffer);
        // TTS shares it too; AudioArbiter is what keeps the three from
        // overlapping, so one buffer is enough for all of them.
        voiceNet.attachBuffer(&radioBuffer);
        Serial.printf("[radio] %u KB stream buffer in PSRAM\n",
                      (unsigned)(RADIO_BUFFER_BYTES / 1024));
    } else {
        Serial.println("[radio] PSRAM allocation failed; streaming disabled");
    }

#if defined(TARGET_LCD_AUDIO_BOARD)
    s_voicePcmBuf = (int16_t*)ps_malloc(VOICE_PCM_MAX_SAMPLES * sizeof(int16_t));
    if (s_voicePcmBuf) {
        bsp_mic_init(30);
        Serial.printf("[mic] Allocated %u KB PSRAM voice capture buffer\n", (unsigned)(VOICE_PCM_MAX_SAMPLES * sizeof(int16_t) / 1024));
    }
#endif

    wifi.begin(network);
    radioNet.start();
    diagNet.start();
    weatherNet.start();
    voiceNet.start();
    musicNet.start();

    lastMillis = millis();
}

static void serviceMusicNetwork() {
#if defined(TARGET_LCD_AUDIO_BOARD)
    auto& music = appRouter.getMusicApp();

    static bool s_searchInFlight = false;
    // Ownership is read back from the arbiter rather than tracked in a second
    // local flag. The two drift apart the moment VOICE_TTS preempts us: the
    // arbiter moves, a private bool does not, and music then believes it still
    // holds a decoder that is playing someone else's audio.
    const bool musicHoldsAudio = audioArbiter.holds(core::AudioOwner::MUSIC);

    if (music.getState() == core::MusicState::SEARCHING && !s_searchInFlight && network.isConnected()) {
        s_searchInFlight = true;
        const char* q = music.getQuery();
        musicNet.requestSearch(q[0] != '\0' ? q : "Coldplay");
    }

    core::MusicTrackItem items[core::MUSIC_MAX_RESULTS];
    size_t count = 0;
    core::MusicError err = core::MusicError::NONE;
    if (musicNet.consumeSearchResults(items, count, err)) {
        s_searchInFlight = false;
        if (err == core::MusicError::NONE && count > 0) {
            music.setSearchResults(items, count);
        } else {
            music.setSearchFailed(err);
        }
    }

    if (music.getState() == core::MusicState::PLAYING && !musicHoldsAudio &&
        music.getSelectedIndex() < music.getResultCount()) {
        // acquire() returning false is the honest answer that the assistant is
        // talking. Leave the app in PLAYING and try again next frame rather than
        // showing a player that claims to be playing over someone else's audio.
        if (audioArbiter.acquire(core::AudioOwner::MUSIC)) {
            musicNet.requestStream(music.getResult(music.getSelectedIndex()).streamUrl);
        }
    }

    if (musicNet.consumeStreamResult(err)) {
        if (err == core::MusicError::NONE) {
            boardMusicStartDecode();
        } else {
            music.onPlaybackError(err);
            boardMusicStopDecode();
            audioArbiter.release(core::AudioOwner::MUSIC);
        }
    }

    if (music.getState() != core::MusicState::PLAYING && musicHoldsAudio) {
        boardMusicStopDecode();
        audioArbiter.release(core::AudioOwner::MUSIC);
    }
#endif
}

static void serviceRadioNetwork() {
    auto& radio = appRouter.getRadioApp().getRadioManagerMutable();

    static uint8_t  lastRequestedIndex = 0xFF;
    static bool     requestInFlight = false;
    static bool     radioAcquired = false;

    const core::RadioPlaybackState state = radio.getPlaybackState();
    const bool wantsStream = (state == core::RadioPlaybackState::CONNECTING);
    const bool wantsAudio  = wantsStream || (state == core::RadioPlaybackState::PLAYING);

    const bool busy = requestInFlight || radioNet.streaming();
    if (wantsStream && network.isConnected() &&
        (!busy || radio.getActiveIndex() != lastRequestedIndex)) {
        if (audioArbiter.acquire(core::AudioOwner::RADIO)) {
            radioAcquired = true;
            lastRequestedIndex = radio.getActiveIndex();
            requestInFlight = true;
            radioNet.request(radio.getActivePreset().id);
        }
    }

    core::RadioError err = core::RadioError::NONE;
    const char* url = nullptr;
    if (radioNet.consume(err, url)) {
        requestInFlight = false;
        if (err == core::RadioError::NONE) {
            boardRadioStartDecode();
        } else {
            radio.onStreamError(err);
            audioArbiter.release(core::AudioOwner::RADIO);
            radioAcquired = false;
        }
    }

    if (wantsStream && boardRadioFramesDecoded() > 0) {
        radio.onStreamReady();
    }

    const core::RadioError streamErr = radioNet.streamError();
    if (streamErr != core::RadioError::NONE && state == core::RadioPlaybackState::PLAYING) {
        radio.onStreamError(streamErr);
        audioArbiter.release(core::AudioOwner::RADIO);
        radioAcquired = false;
    }

    if (!wantsAudio && radioAcquired) {
        requestInFlight = false;
        boardRadioStopDecode();
        audioArbiter.release(core::AudioOwner::RADIO);
        radioAcquired = false;
    }
}

// Hands the net_diag app's sweep requests to the DiagTask and pushes the answers
// back. The probes themselves — DNS, a TLS handshake, a GET — take seconds, which
// is why none of them happen on this side of the call.
static void serviceNetDiag() {
    auto& diag = appRouter.getNetDiagApp();

    if (diag.consumeRunRequest()) {
        for (uint8_t i = 0; i < apps::NetDiagApp::NET_ITEM_COUNT; ++i) {
            diag.setItemTesting(i);
        }
        // Not a network probe: the codec either came up in boardInit() or it did
        // not, and that answer is available right here.
        diag.setItemResult(apps::NetDiagApp::ITEM_AUDIO,
                           boardAudioReady() ? apps::DiagStatus::OK : apps::DiagStatus::FAILED,
                           boardAudioReady() ? "ES8311 ready @16kHz" : "Codec not initialised");
        diag.setRunning(true);
        diagNet.request();
    }

    net::DiagReport report;
    if (diagNet.consume(report)) {
        for (uint8_t i = 0; i < apps::NetDiagApp::NET_ITEM_COUNT && i < net::DiagReport::ITEMS; ++i) {
            diag.setItemResult(i,
                               report.ok[i] ? apps::DiagStatus::OK : apps::DiagStatus::FAILED,
                               report.detail[i]);
        }
        diag.setRunning(false);
    }
}

// Copy the active app's LED ring to the hardware.
//
// This is the whole of the platform layer's involvement with the ring: no
// switch over playback states, no per-app special cases. Each app decides what
// its ring says (see IApp::ledRing) and this copies pixels, exactly like
// boardFlush() does for the panel.
//
// Called after boardFlush() on purpose. bsp_led_commit() blocks for ~240us
// pushing 8 WS2812B, and doing that before the sprite push would delay the one
// thing the user is actually looking at. The commit also rate-limits itself to
// BSP_LED_MIN_COMMIT_MS and skips unchanged frames, so calling this every frame
// costs nothing on a static screen.
static void serviceLedRing() {
#if defined(TARGET_LCD085)
    // core/ sizes the ring independently of the BSP so it stays host-testable.
    // If the two ever disagree the copy below would silently light only part of
    // the ring, so say so at compile time instead.
    static_assert(core::LED_RING_COUNT == BSP_RGB_LED_COUNT,
                  "core::LED_RING_COUNT must match the board's LED count");

    if (!bsp_led_ready()) return;

    const core::LedRing* ring = appRouter.ledRing();
    if (!ring) {
        // The app has nothing to express. Dark, not "whatever the last app
        // left lit" — a stale animation is worse than no animation, because it
        // reports the state of a screen the user has already left.
        bsp_led_stage_all(0, 0, 0);
        bsp_led_commit();
        return;
    }

    for (uint8_t i = 0; i < core::LED_RING_COUNT && i < BSP_RGB_LED_COUNT; ++i) {
        const core::LedColor& c = ring->led(i);
        bsp_led_stage(i, c.r, c.g, c.b);
    }
    bsp_led_commit();
#endif
}

static core::SerialCliParser cliParser;

static void serviceSerialCli() {
    while (Serial.available() > 0) {
        char ch = static_cast<char>(Serial.read());
        core::CliCommand cmd;
        if (cliParser.feedChar(ch, cmd)) {
            auto& radio = appRouter.getRadioApp().getRadioManagerMutable();
            switch (cmd.type) {
                case core::CliCmdType::PING:
                    Serial.printf("{\"status\":\"ok\",\"uptime\":%lu,\"free_ram\":%u}\n",
                                  millis() / 1000, ESP.getFreeHeap());
                    break;
                case core::CliCmdType::GET_NET_STATUS:
                    Serial.printf("{\"status\":\"ok\",\"connected\":%s,\"ip\":\"%s\",\"rssi\":%d}\n",
                                  network.isConnected() ? "true" : "false",
                                  WiFi.localIP().toString().c_str(),
                                  WiFi.RSSI());
                    break;
                case core::CliCmdType::GET_RADIO_DIAG:
                    Serial.printf("{\"status\":\"ok\",\"state\":%d,\"state_time\":%.2f,\"error\":%d,\"active_idx\":%d}\n",
                                  (int)radio.getPlaybackState(),
                                  radio.getStateTime(),
                                  (int)radio.getLastError(),
                                  radio.getActiveIndex());
                    break;
                case core::CliCmdType::GET_AUDIO_STATUS:
                    Serial.printf("{\"status\":\"ok\",\"codec_ready\":%s,\"rate\":%lu}\n",
                                  boardAudioReady() ? "true" : "false",
                                  (unsigned long)BOARD_AUDIO_RATE);
                    break;
                case core::CliCmdType::SD_LIST:
                    boardSdList(cmd.argStr);
                    break;
                case core::CliCmdType::MP3_PLAY:
                    boardMp3Play(cmd.argStr);
                    break;
                case core::CliCmdType::MP3_STOP:
                    boardMp3Stop();
                    break;
                case core::CliCmdType::MP3_STATUS:
                    boardMp3Status();
                    break;
                case core::CliCmdType::AUDIO_BEEP:
                    // Blocks for the full tone (bsp_audio_write_mono waits on the
                    // I2S DMA with portMAX_DELAY), so this drops ~18 frames. Fine
                    // for a diagnostic nobody triggers during normal use; real
                    // playback must run on its own task, never from here.
                    if (!boardAudioReady()) {
                        Serial.println("{\"status\":\"err\",\"msg\":\"codec_not_ready\"}");
                    } else {
                        boardAudioTone((uint32_t)cmd.argInt, 300);
                        Serial.printf("{\"status\":\"ok\",\"freq\":%d,\"ms\":300}\n", cmd.argInt);
                    }
                    break;
                case core::CliCmdType::SWITCH_APP:
                    // switchApp() rejects out-of-range ids, so answer for it here
                    // rather than reporting ok on a switch that never happened.
                    if (cmd.argInt < 0 || cmd.argInt >= apps::AppRouter::APP_COUNT) {
                        Serial.printf("{\"status\":\"err\",\"msg\":\"app_id_out_of_range\",\"id\":%d}\n",
                                      cmd.argInt);
                    } else {
                        appRouter.switchApp(static_cast<apps::AppID>(cmd.argInt));
                        Serial.printf("{\"status\":\"ok\",\"app\":%d}\n", (int)appRouter.getActiveAppID());
                    }
                    break;
                case core::CliCmdType::MIC_LEVEL:
#if defined(TARGET_LCD_AUDIO_BOARD)
                    Serial.printf("{\"status\":\"ok\",\"peak_level\":%u}\n", (unsigned)bsp_mic_peak_level());
#else
                    Serial.println("{\"status\":\"err\",\"msg\":\"no_mic\"}");
#endif
                    break;
                case core::CliCmdType::MIC_RECORD:
#if defined(TARGET_LCD_AUDIO_BOARD)
                    if (s_voicePcmBuf) {
                        size_t maxS = (cmd.argInt > 0 ? cmd.argInt : 3000) * 16;
                        if (maxS > VOICE_PCM_MAX_SAMPLES) maxS = VOICE_PCM_MAX_SAMPLES;
                        bsp_mic_start_capture(s_voicePcmBuf, maxS);
                        while (bsp_mic_capturing()) {
                            bsp_mic_capture_samples();
                            vTaskDelay(pdMS_TO_TICKS(10));
                        }
                        Serial.printf("{\"status\":\"ok\",\"captured_samples\":%u}\n", (unsigned)bsp_mic_capture_samples());
                    } else {
                        Serial.println("{\"status\":\"err\",\"msg\":\"no_buffer\"}");
                    }
#else
                    Serial.println("{\"status\":\"err\",\"msg\":\"no_mic\"}");
#endif
                    break;
                case core::CliCmdType::SIM_VOICE:
                    if (cmd.argStr[0] != '\0') {
                        appRouter.getVoiceAssistantApp().getEngineMutable().addDialog("USER", cmd.argStr);
                        Serial.printf("{\"status\":\"ok\",\"injected\":\"%s\"}\n", cmd.argStr);
                    } else {
                        Serial.println("{\"status\":\"err\",\"msg\":\"empty_text\"}");
                    }
                    break;
                case core::CliCmdType::DIALOG_DUMP: {
                    auto& engine = appRouter.getVoiceAssistantApp().getEngine();
                    Serial.println("{\"status\":\"ok\",\"msg\":\"dialog_dump_start\"}");
                    for (uint8_t i = 0; i < engine.getDialogCount(); ++i) {
                        const auto& msg = engine.getDialog(i);
                        Serial.printf("{\"idx\":%u,\"sender\":\"%s\",\"text\":\"%s\"}\n",
                                      (unsigned)i, msg.sender, msg.text);
                    }
                    Serial.println("{\"status\":\"ok\",\"msg\":\"dialog_dump_end\"}");
                    break;
                }
                case core::CliCmdType::TRIGGER_INTENT: {
                    if (cmd.argInt < 0 || cmd.argInt > (int32_t)core::IntentType::APP_NEXT) {
                        Serial.printf("{\"status\":\"err\",\"msg\":\"intent_out_of_range\",\"type\":%d}\n",
                                      cmd.argInt);
                        break;
                    }
                    core::Intent intent;
                    intent.type = static_cast<core::IntentType>(cmd.argInt);
                    appRouter.onIntent(intent);
                    Serial.printf("{\"status\":\"ok\",\"intent\":%d}\n", cmd.argInt);
                    break;
                }
                case core::CliCmdType::NONE:
                default:
                    // Reachable: the parser hands back a NONE command for any
                    // complete line it did not recognise, so a typo gets an
                    // answer instead of leaving the test runner to time out.
                    Serial.println("{\"status\":\"err\",\"msg\":\"unknown_command\"}");
                    break;
            }
        }
    }
}

void loop() {
    unsigned long now = millis();
    float dt = (now - lastMillis) / 1000.0f;
    lastMillis = now;

    if (dt > 0.1f) dt = 0.1f; // Cap delta time

    serviceSerialCli();

    // Dispatch hardware input. Without this the sub-apps' onIntent handlers are
    // unreachable on device and the firmware is entirely non-interactive.
    core::Intent intent;
    if (input.poll(intent)) {
        appRouter.onIntent(intent);
    }

    wifi.update(network, dt);
    appRouter.setLinkState(network.getState(), network.signalBars());

    serviceTimeSync();
    serviceWeather();
    serviceTelemetry(dt);
    serviceReminderStore(dt);
    serviceVoice();

    serviceRadioNetwork();
    serviceMusicNetwork();
    serviceNetDiag();

    appRouter.onUpdate(dt);
    appRouter.onRender(canvas);
    boardFlush();
    serviceLedRing();

    // Pace to ~60 FPS from the frame start rather than sleeping a flat 16ms on
    // top of however long the frame took.
    const unsigned long elapsed = millis() - now;
    if (elapsed < FRAME_MS) {
        delay(FRAME_MS - elapsed);
    }
}

#elif !defined(UNIT_TEST)

#include <iostream>

// Desktop Simulator CLI entrypoint.
// Excluded from unit-test builds (PlatformIO defines UNIT_TEST) so that
// test_build_src can compile apps/ into the test binary without this main()
// colliding with the Unity test runner's main().
static apps::AppRouter appRouter;

int main(int argc, char** argv) {
    std::cout << "==========================================================" << std::endl;
    std::cout << " Cyber Desk Companion - Master Simulator Core Initialized" << std::endl;
    std::cout << " Sub-Apps: Dashboard, Science Lab, Reminder, Voice AI" << std::endl;
    std::cout << " Interactive Web Simulator: simulator/index.html" << std::endl;
    std::cout << "==========================================================" << std::endl;

    appRouter.onUpdate(0.016f);

    std::cout << "Current Active Sub-App: " << static_cast<int>(appRouter.getActiveAppID()) << std::endl;

    return 0;
}

#endif
