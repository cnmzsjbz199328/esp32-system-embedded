#ifndef NET_VOICE_TASK_H
#define NET_VOICE_TASK_H

#include <cstdint>
#include <cstddef>
#include <cstring>
#include "net/http_stream.h"
#include "core/music_track.h"
#include "audio/stream_buffer.h"

#if defined(ARDUINO)
#include <Arduino.h>
#include <HTTPClient.h>
#include "audio/stream_pump.h"
#include "net/net_esp32.h"
#endif

namespace net {

struct VoiceResult {
    bool success{false};
    char text[128]{};
    char speech[256]{};
    char audioUrl[256]{};
    char action[48]{};
    char targetApp[24]{};
    char error[64]{};
    int mode{-1};
    int cardIndex{-1};
    uint8_t reminderHour{0};
    uint8_t reminderMin{0};
    char reminderTitle[24]{};
};

class VoiceTask {
public:
    VoiceTask() = default;

    void request(const int16_t* pcmData, size_t sampleCount) {
        if (m_busy || !pcmData || sampleCount == 0) return;
        m_pcmPtr = pcmData;
        m_pcmBytes = sampleCount * sizeof(int16_t);
        m_reqType = REQ_VOICE;
        m_requestedSeq++;
    }

    bool consume(VoiceResult& out) {
        if (m_doneSeq != m_consumedSeq) {
            out = m_result;
            m_consumedSeq = m_doneSeq;
            return true;
        }
        return false;
    }

    bool isBusy() const { return m_busy; }

    // --- TTS playback -------------------------------------------------------
    // The Worker hands back `audioUrl` as a path ("/api/tts?text=..."), which is
    // pumped into the shared ring buffer exactly like a radio stream. Splitting
    // this out of request() keeps one task doing one thing at a time: the ASR
    // round trip has to finish before there is a URL to play.

    void attachBuffer(audio::StreamBuffer* buffer) { m_buffer = buffer; }

    void requestTts(const char* url) {
        if (!url || url[0] == '\0') return;
        core::copyFixed(m_ttsUrl, sizeof(m_ttsUrl), url);
        m_reqType = REQ_TTS;
        m_requestedSeq++;
    }

    // True while TTS bytes are still arriving.
    bool ttsStreaming() const { return m_ttsStreaming; }

    // True once enough runway has accumulated to start decoding.
    bool ttsPrebuffered() const {
#if defined(ARDUINO)
        return m_pump.prebuffered();
#else
        return false;
#endif
    }

    // Latched: set when the pump could not open the URL at all, so the caller
    // can drop out of SPEAKING instead of waiting for audio that never comes.
    bool ttsFailed() const { return m_ttsFailed; }

    void stopTts() { m_stopTts = true; }

#if defined(ARDUINO)
    void start() {
        if (m_task != nullptr) return;
        xTaskCreatePinnedToCore(&VoiceTask::trampoline, "voice_net", 8192, this, 1, &m_task, 0);
    }

private:
    static void trampoline(void* self) { static_cast<VoiceTask*>(self)->runTaskLoop(); }

public:
    void runTaskLoop() {
        while (true) {
            if (m_requestedSeq != m_doneSeq) {
                const uint32_t seq = m_requestedSeq;
                m_busy = true;
                if (m_reqType == REQ_TTS) {
                    // Claim the stream before publishing, for the same reason
                    // RadioTask does (see net/radio_task.h): the caller starts the
                    // decoder the moment m_doneSeq moves, and opening the socket
                    // takes another second. Publishing first leaves a window where
                    // the decoder sees "not streaming, buffer empty" and stops.
                    m_ttsFailed = false;
                    if (m_buffer != nullptr) m_ttsStreaming = true;
                    m_doneSeq = seq;
                    if (m_buffer != nullptr) streamTts(seq);
                    else m_ttsFailed = true;
                } else {
                    sendVoiceRequest();
                    m_doneSeq = seq;
                }
                m_busy = false;
            }
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }

private:
    void streamTts(uint32_t seq) {
        m_stopTts = false;
        m_buffer->reset();
        m_pump.begin(&m_http, m_buffer);

        // Relative path from the Worker gets joined onto the backend base; an
        // absolute URL is passed through. Same rule as parseResolveResponse().
        char fullUrl[MAX_URL_LEN];
        if (m_ttsUrl[0] == '/') {
            snprintf(fullUrl, sizeof(fullUrl), "%s%s", RADIO_BACKEND_BASE, m_ttsUrl);
        } else {
            snprintf(fullUrl, sizeof(fullUrl), "%s", m_ttsUrl);
        }

        if (m_pump.open(fullUrl) != core::RadioError::NONE) {
            Serial.printf("[tts] stream open failed: %s\n", fullUrl);
            m_ttsFailed = true;
            m_ttsStreaming = false;
            m_pump.reset();
            return;
        }

        static uint8_t scratch[1024];
        while (!m_stopTts && m_requestedSeq == seq) {
            // A TTS clip is finite, so ENDED here is success, not an error.
            if (m_pump.pump(scratch, sizeof(scratch), 0.020f) != core::RadioError::NONE) break;
            vTaskDelay(pdMS_TO_TICKS(20));
        }

        m_ttsStreaming = false;
        m_pump.reset();
    }

public:
#endif

private:
    void sendVoiceRequest() {
#if defined(ARDUINO)
        HTTPClient http;
        char url[128];
        snprintf(url, sizeof(url), "%s/api/voice", RADIO_BACKEND_BASE);

        http.begin(url);
        http.setTimeout(20000); // 20s timeout for ASR + LLM + TTS
        http.addHeader("Content-Type", "application/octet-stream");

        int httpCode = http.POST((uint8_t*)m_pcmPtr, m_pcmBytes);
        m_result = VoiceResult{};

        if (httpCode == HTTP_CODE_OK) {
            String payload = http.getString();
            const char* json = payload.c_str();

            bool ok = false;
            detail::extractJsonBool(json, "success", ok);
            m_result.success = ok;

            if (ok) {
                detail::extractJsonString(json, "text", m_result.text, sizeof(m_result.text));
                detail::extractJsonString(json, "speech", m_result.speech, sizeof(m_result.speech));
                detail::extractJsonString(json, "audioUrl", m_result.audioUrl, sizeof(m_result.audioUrl));
                detail::extractJsonString(json, "action", m_result.action, sizeof(m_result.action));
                detail::extractJsonString(json, "targetApp", m_result.targetApp, sizeof(m_result.targetApp));
                
                int32_t val = -1;
                if (detail::extractJsonInt(json, "mode", val)) m_result.mode = val;
                if (detail::extractJsonInt(json, "cardIndex", val)) m_result.cardIndex = val;

                // Parse reminder fields from Voice Result
                char timeBuf[16]{};
                if (detail::extractJsonString(json, "reminderTime", timeBuf, sizeof(timeBuf)) ||
                    detail::extractJsonString(json, "time", timeBuf, sizeof(timeBuf))) {
                    if (strlen(timeBuf) >= 5) {
                        m_result.reminderHour = (uint8_t)((timeBuf[0] - '0') * 10 + (timeBuf[1] - '0'));
                        m_result.reminderMin  = (uint8_t)((timeBuf[3] - '0') * 10 + (timeBuf[4] - '0'));
                    }
                }
                detail::extractJsonString(json, "reminderTitle", m_result.reminderTitle, sizeof(m_result.reminderTitle));
                if (m_result.reminderTitle[0] == '\0') {
                    detail::extractJsonString(json, "title", m_result.reminderTitle, sizeof(m_result.reminderTitle));
                }
            } else {
                detail::extractJsonString(json, "error", m_result.error, sizeof(m_result.error));
            }
        } else {
            m_result.success = false;
            snprintf(m_result.error, sizeof(m_result.error), "HTTP %d", httpCode);
        }
        http.end();
#endif
    }

    static constexpr uint8_t REQ_VOICE = 0;
    static constexpr uint8_t REQ_TTS   = 1;

    const int16_t* m_pcmPtr{nullptr};
    size_t m_pcmBytes{0};
    uint8_t m_reqType{REQ_VOICE};
    char    m_ttsUrl[256]{};
#if defined(ARDUINO)
    TaskHandle_t         m_task{nullptr};
    audio::StreamPump    m_pump;
    ArduinoHttpStream    m_http;
#endif
    audio::StreamBuffer* m_buffer{nullptr};
    volatile bool m_ttsStreaming{false};
    volatile bool m_stopTts{false};
    volatile bool m_ttsFailed{false};
    volatile uint32_t m_requestedSeq{0};
    volatile uint32_t m_doneSeq{0};
    uint32_t m_consumedSeq{0};
    volatile bool m_busy{false};
    VoiceResult m_result{};
};

} // namespace net

#endif // NET_VOICE_TASK_H
