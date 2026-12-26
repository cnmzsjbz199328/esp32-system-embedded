#ifndef NET_MUSIC_TASK_H
#define NET_MUSIC_TASK_H

#if defined(ARDUINO)

#include <Arduino.h>
#include "core/music_track.h"
#include "audio/stream_buffer.h"
#include "audio/stream_pump.h"
#include "net/http_stream.h"
#include "net/net_esp32.h"
#include "net/json_scan.h"
#include <WiFiClientSecure.h>

namespace net {

class MusicTask {
public:
    void requestSearch(const char* query) {
        if (!query) return;
        strncpy(m_wantQuery, query, sizeof(m_wantQuery) - 1);
        m_wantQuery[sizeof(m_wantQuery) - 1] = '\0';
        m_reqType = 1;
        m_requestSeq++;
    }

    void requestStream(const char* relativeStreamUrl) {
        if (!relativeStreamUrl) return;
        strncpy(m_wantStreamUrl, relativeStreamUrl, sizeof(m_wantStreamUrl) - 1);
        m_wantStreamUrl[sizeof(m_wantStreamUrl) - 1] = '\0';
        m_reqType = 2;
        m_requestSeq++;
    }

    void attachBuffer(audio::StreamBuffer* buffer) { m_buffer = buffer; }

    void start() {
        if (m_task != nullptr) return;
        xTaskCreatePinnedToCore(&MusicTask::trampoline, "music_net", 6144, this, 2, &m_task, 0);
    }

    bool consumeSearchResults(core::MusicTrackItem* items, size_t& count, core::MusicError& err) {
        if (m_doneSearchSeq == m_consumedSearchSeq) return false;
        m_consumedSearchSeq = m_doneSearchSeq;
        err = m_searchError;
        count = m_resultCount;
        for (size_t i = 0; i < count && i < core::MUSIC_MAX_RESULTS; ++i) {
            items[i] = m_results[i];
        }
        return true;
    }

    bool consumeStreamResult(core::MusicError& err) {
        if (m_doneStreamSeq == m_consumedStreamSeq) return false;
        m_consumedStreamSeq = m_doneStreamSeq;
        err = m_streamInitError;
        return true;
    }

    bool streaming() const { return m_streaming; }
    bool prebuffered() const { return m_pump.prebuffered(); }
    core::MusicError streamError() const { return m_streamError; }
    void stopStream() { m_stopStream = true; }

private:
    static void trampoline(void* self) { static_cast<MusicTask*>(self)->run(); }

    void run() {
        for (;;) {
            if (m_requestSeq == m_startedSeq) {
                vTaskDelay(pdMS_TO_TICKS(50));
                continue;
            }
            const uint32_t seq = m_requestSeq;
            m_startedSeq = seq;

            if (m_reqType == 1) {
                doSearch(m_wantQuery);
                m_doneSearchSeq = seq;
            } else if (m_reqType == 2) {
                const bool willStream = (m_buffer != nullptr);
                if (willStream) m_streaming = true;
                m_streamInitError = core::MusicError::NONE;
                m_doneStreamSeq = seq;
                if (willStream) streamUntilDone(seq);
            }
        }
    }

    void doSearch(const char* query) {
        if (WiFi.status() != WL_CONNECTED) {
            m_searchError = core::MusicError::SEARCH_FAILED;
            m_resultCount = 0;
            return;
        }

        char requestUrl[256];
        snprintf(requestUrl, sizeof(requestUrl), "%s/api/music/search?q=%s", RADIO_BACKEND_BASE, query);

        static char body[4096];
        HttpResult fetchRes = m_http.fetchInto(requestUrl, body, sizeof(body));
        if (fetchRes != HttpResult::OK) {
            m_searchError = core::MusicError::SEARCH_FAILED;
            m_resultCount = 0;
            return;
        }

        bool ok = false;
        detail::extractJsonBool(body, "success", ok);
        if (!ok) {
            m_searchError = core::MusicError::NO_RESULTS;
            m_resultCount = 0;
            return;
        }

        m_resultCount = 0;
        m_searchError = core::MusicError::NONE;

        // Every field is read within the element's own brace bounds. Scanning
        // forward from the element start instead would let a track that is
        // missing "artist" pick up the *next* track's artist, which reads as a
        // plausible result and is therefore invisible in testing.
        for (size_t i = 0; i < core::MUSIC_MAX_RESULTS; ++i) {
            const char* itemBegin = nullptr;
            const char* itemEnd = nullptr;
            if (!detail::jsonArrayElement(body, "tracks", i, itemBegin, itemEnd)) break;

            core::MusicTrackItem item{};
            detail::extractJsonStringIn(itemBegin, itemEnd, "name", item.title, sizeof(item.title));
            detail::extractJsonStringIn(itemBegin, itemEnd, "artist", item.artist, sizeof(item.artist));
            detail::extractJsonStringIn(itemBegin, itemEnd, "streamUrl", item.streamUrl, sizeof(item.streamUrl));
            int32_t dur = 0;
            if (detail::extractJsonIntIn(itemBegin, itemEnd, "durationSec", dur)) {
                item.durationSec = (uint16_t)dur;
            }

            // No stream URL means nothing playable, so the row would be a dead
            // entry on screen.
            if (item.streamUrl[0] != '\0') m_results[m_resultCount++] = item;
        }

        if (m_resultCount == 0) {
            m_searchError = core::MusicError::NO_RESULTS;
        }
    }

    void streamUntilDone(uint32_t seq) {
        m_stopStream = false;
        m_streamError = core::MusicError::NONE;
        m_buffer->reset();
        m_pump.begin(&m_http, m_buffer);

        char fullUrl[MAX_URL_LEN];
        if (!joinBackendUrl(RADIO_BACKEND_BASE, m_wantStreamUrl, fullUrl, sizeof(fullUrl))) {
            Serial.printf("[music] stream URL too long to join: %s\n", m_wantStreamUrl);
            m_streamError = core::MusicError::STREAM_FAILED;
            m_streaming = false;
            m_pump.reset();
            return;
        }

        const core::RadioError opened = m_pump.open(fullUrl);
        if (opened != core::RadioError::NONE) {
            m_streamError = core::MusicError::STREAM_FAILED;
            m_streaming = false;
            return;
        }

        static uint8_t scratch[1024];
        const float dt = 0.020f;

        while (!m_stopStream && m_requestSeq == seq) {
            const core::RadioError err = m_pump.pump(scratch, sizeof(scratch), dt);
            if (err != core::RadioError::NONE) {
                m_streamError = core::MusicError::STREAM_FAILED;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }

        m_streaming = false;
        m_pump.reset();
    }

    ArduinoHttpStream    m_http;
    TaskHandle_t         m_task{nullptr};
    audio::StreamPump    m_pump;
    audio::StreamBuffer* m_buffer{nullptr};

    char m_wantQuery[64]{};
    char m_wantStreamUrl[256]{};
    uint8_t m_reqType{0}; // 1=Search, 2=Stream

    volatile uint32_t m_requestSeq{0};
    volatile uint32_t m_startedSeq{0};

    uint32_t m_doneSearchSeq{0};
    uint32_t m_consumedSearchSeq{0};
    core::MusicTrackItem m_results[core::MUSIC_MAX_RESULTS]{};
    size_t m_resultCount{0};
    core::MusicError m_searchError{core::MusicError::NONE};

    uint32_t m_doneStreamSeq{0};
    uint32_t m_consumedStreamSeq{0};
    core::MusicError m_streamInitError{core::MusicError::NONE};

    volatile bool m_streaming{false};
    volatile bool m_stopStream{false};
    volatile core::MusicError m_streamError{core::MusicError::NONE};
};

} // namespace net

#endif // ARDUINO
#endif // NET_MUSIC_TASK_H
