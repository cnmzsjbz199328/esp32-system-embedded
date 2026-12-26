#ifndef NET_RADIO_TASK_H
#define NET_RADIO_TASK_H

// Device-side radio networking, on its own FreeRTOS task.
//
// HTTPClient blocks for as long as a DNS lookup and a TCP handshake take, which
// is far past the 16ms render budget. So all network work happens here, pinned to
// the core the render loop does not use, and the result is handed back through a
// couple of flags the main loop polls.

#if defined(ARDUINO)

#include <Arduino.h>
#include "core/radio_preset.h"
#include "core/network_state.h"
#include "audio/stream_buffer.h"
#include "audio/stream_pump.h"
#include "net/net_esp32.h"

namespace net {

class RadioTask {
public:
    // Ask for `presetId` to be resolved. Returns immediately; poll consume().
    void request(const char* presetId) {
        if (presetId == nullptr) return;
        strncpy(m_wantId, presetId, sizeof(m_wantId) - 1);
        m_wantId[sizeof(m_wantId) - 1] = '\0';
        m_requestSeq++;
    }

    // Give the task somewhere to put stream bytes. Without this it resolves and
    // stops there, which is all it did before a decoder existed. The storage
    // should be PSRAM: CLAUDE.md reserves PSRAM for exactly this.
    void attachBuffer(audio::StreamBuffer* buffer) { m_buffer = buffer; }

    void start() {
        if (m_task != nullptr) return;
        // Core 0: the Arduino loop() (and therefore rendering) runs on core 1.
        xTaskCreatePinnedToCore(&RadioTask::trampoline, "radio_net", 6144, this, 2, &m_task, 0);
    }

    // True once a request has finished. `err` is NONE only if a URL was resolved.
    bool consume(core::RadioError& err, const char*& url) {
        if (m_doneSeq == m_consumedSeq) return false;
        m_consumedSeq = m_doneSeq;
        err = m_result;
        url = m_resolvedUrl;
        return true;
    }

    // --- Streaming ---------------------------------------------------------

    // True while bytes are still arriving. The decoder reads this to tell "the
    // ring buffer is momentarily empty" from "the stream is over".
    bool streaming() const { return m_streaming; }

    // True once enough runway has accumulated to start decoding. Starting on an
    // almost-empty buffer is what makes a stream stutter for its first seconds.
    bool prebuffered() const { return m_pump.prebuffered(); }

    // Terminal error from the pump, or NONE while healthy. Latched until the
    // next request so the main loop cannot miss it between polls.
    core::RadioError streamError() const { return m_streamError; }

    // Stop pulling and close the socket. Safe to call when nothing is playing.
    void stopStream() { m_stopStream = true; }

private:
    static void trampoline(void* self) { static_cast<RadioTask*>(self)->run(); }

    void run() {
        for (;;) {
            if (m_requestSeq == m_startedSeq) {
                vTaskDelay(pdMS_TO_TICKS(50));
                continue;
            }
            const uint32_t seq = m_requestSeq;
            m_startedSeq = seq;

            m_resolvedUrl[0] = '\0';
            m_result = resolveOnce(m_wantId);

            // Claim the stream before publishing the result, not after. consume()
            // fires the moment m_doneSeq moves, and the main loop starts the
            // decoder on it — but opening the socket takes another second or so.
            // Publishing first left a window where the decoder saw "not streaming,
            // buffer empty" and concluded the stream was already over.
            const bool willStream = (m_result == core::RadioError::NONE && m_buffer != nullptr);
            if (willStream) m_streaming = true;

            m_doneSeq = seq;

            // Feed the ring buffer until the stream dies, the user switches
            // preset, or someone asks us to stop.
            if (willStream) streamUntilDone(seq);
        }
    }

    void streamUntilDone(uint32_t seq) {
        m_stopStream = false;
        m_streamError = core::RadioError::NONE;
        m_buffer->reset();
        m_pump.begin(&m_http, m_buffer);

        const core::RadioError opened = m_pump.open(m_resolvedUrl);
        if (opened != core::RadioError::NONE) {
            Serial.printf("[radio] stream open failed (%d)\n", (int)opened);
            m_streamError = opened;
            m_streaming = false;
            return;
        }

        Serial.printf("[radio] streaming %s\n", m_resolvedUrl);

        // Scratch is the most we lift out of the socket per pass; the ring
        // buffer's free space caps it further, which is what lets TCP push back
        // instead of us dropping frames.
        static uint8_t scratch[1024];
        const float dt = PUMP_INTERVAL_MS / 1000.0f;

        while (!m_stopStream && m_requestSeq == seq) {
            const core::RadioError err = m_pump.pump(scratch, sizeof(scratch), dt);
            if (err != core::RadioError::NONE) {
                Serial.printf("[radio] stream ended (%d) after %u bytes\n",
                              (int)err, (unsigned)m_pump.totalBytes());
                m_streamError = err;
                break;
            }
            // Yield even when the buffer is full: this task must not starve the
            // decoder, and both are pinned to core 0.
            vTaskDelay(pdMS_TO_TICKS(PUMP_INTERVAL_MS));
        }

        m_streaming = false;
        m_pump.reset();
    }

    core::RadioError resolveOnce(const char* presetId) {
        if (WiFi.status() != WL_CONNECTED) {
            Serial.printf("[radio] resolve %s aborted: WiFi not connected (status=%d)\n", presetId, WiFi.status());
            return core::RadioError::CONNECT_FAILED;
        }

        Serial.printf("[radio] Resolving preset '%s', IP: %s\n", presetId, WiFi.localIP().toString().c_str());

        char requestUrl[MAX_URL_LEN];
        const int n = snprintf(requestUrl, sizeof(requestUrl),
                               "%s/api/radio/resolve?id=%s", RADIO_BACKEND_BASE, presetId);
        if (n <= 0 || (size_t)n >= sizeof(requestUrl)) {
            Serial.printf("[radio] Request URL formatting error for %s\n", presetId);
            return core::RadioError::RESOLVE_FAILED;
        }

        // The resolve response is a small flat object; 1 KB is ample.
        static char body[1024];
        HttpResult fetchRes = m_http.fetchInto(requestUrl, body, sizeof(body));
        if (fetchRes != HttpResult::OK) {
            Serial.printf("[radio] fetchInto failed with error enum: %d\n", (int)fetchRes);
            return core::RadioError::CONNECT_FAILED;
        }

#ifdef RADIO_DEBUG_VERBOSE
        Serial.printf("[radio] Raw response body (%u bytes):\n%s\n", (unsigned)strlen(body), body);
#endif

        ResolveResult parsed;
        if (!parseResolveResponse(body, RADIO_BACKEND_BASE, parsed)) {
            Serial.printf("[radio] parseResolveResponse failed: %s\n", parsed.error);
            return core::RadioError::RESOLVE_FAILED;
        }

        strncpy(m_resolvedUrl, parsed.url, sizeof(m_resolvedUrl) - 1);
        m_resolvedUrl[sizeof(m_resolvedUrl) - 1] = '\0';
        Serial.printf("[radio] resolved %s -> %s%s\n", presetId, m_resolvedUrl,
                      parsed.proxied ? " (proxied)" : "");

        // The decoder has landed, so a good URL is now genuinely good news. Note
        // this still is not PLAYING: run() goes on to open the stream, and only
        // the decode task getting real samples out earns that state.
        return core::RadioError::NONE;
    }

    // 20ms per pass: at 56kbps that is ~140 bytes a tick, so the socket never
    // backs up, and the decode task pinned to the same core still gets scheduled.
    static constexpr uint32_t PUMP_INTERVAL_MS = 20;

    ArduinoHttpStream   m_http;
    TaskHandle_t        m_task{nullptr};
    audio::StreamPump   m_pump;
    audio::StreamBuffer* m_buffer{nullptr};

    char m_wantId[32]{};
    char m_resolvedUrl[MAX_URL_LEN]{};

    // Single-writer-each-side sequence counters; no mutex needed for the handoff.
    volatile uint32_t m_requestSeq{0};
    volatile uint32_t m_startedSeq{0};
    volatile uint32_t m_doneSeq{0};
    uint32_t          m_consumedSeq{0};
    core::RadioError  m_result{core::RadioError::NONE};

    volatile bool     m_streaming{false};
    volatile bool     m_stopStream{false};
    volatile core::RadioError m_streamError{core::RadioError::NONE};
};

} // namespace net

#endif // ARDUINO
#endif // NET_RADIO_TASK_H
