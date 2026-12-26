#ifndef NET_DIAG_TASK_H
#define NET_DIAG_TASK_H

// Device-side network diagnostics, on its own FreeRTOS task.
//
// Same reasoning as net/radio_task.h: a TLS handshake plus a DNS lookup runs for
// seconds, and the render loop has 16ms. Running these probes inline froze the
// whole UI for as long as the Worker took to answer.

#if defined(ARDUINO)

#include <Arduino.h>
#include <WiFi.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "net/net_esp32.h"

namespace net {

// One sweep's worth of answers. Deliberately plain bool + text rather than the
// app's DiagStatus: net/ does not depend on apps/, so the caller does the
// mapping when it pushes results in.
struct DiagReport {
    static constexpr uint8_t ITEMS = 4;
    bool ok[ITEMS]{};
    char detail[ITEMS][64]{};
};

class DiagTask {
public:
    // Ask for a sweep. Returns immediately; poll consume().
    void request() { m_requestSeq++; }

    void start() {
        if (m_task != nullptr) return;
        // Core 0, like RadioTask: loop() and rendering own core 1. 6KB of stack
        // is what a TLS session needs on top of the probe itself.
        xTaskCreatePinnedToCore(&DiagTask::trampoline, "net_diag", 6144, this, 2, &m_task, 0);
    }

    // True once a sweep has finished; `out` then holds every row.
    bool consume(DiagReport& out) {
        if (m_doneSeq == m_consumedSeq) return false;
        m_consumedSeq = m_doneSeq;
        out = m_report;
        return true;
    }

private:
    static void trampoline(void* self) { static_cast<DiagTask*>(self)->run(); }

    void run() {
        for (;;) {
            if (m_requestSeq == m_startedSeq) {
                vTaskDelay(pdMS_TO_TICKS(50));
                continue;
            }
            const uint32_t seq = m_requestSeq;
            m_startedSeq = seq;

            sweep();

            m_doneSeq = seq;
        }
    }

    void setRow(uint8_t i, bool ok, const char* fmt, ...) {
        m_report.ok[i] = ok;
        va_list args;
        va_start(args, fmt);
        vsnprintf(m_report.detail[i], sizeof(m_report.detail[i]), fmt, args);
        va_end(args);
    }

    void sweep() {
        const bool linked = (WiFi.status() == WL_CONNECTED);

        // 1. WiFi link
        if (linked) {
            setRow(0, true, "IP: %s", WiFi.localIP().toString().c_str());
        } else {
            setRow(0, false, "Status code: %d", (int)WiFi.status());
        }

        // 2. Gateway
        if (linked) {
            setRow(1, true, "GW: %s", WiFi.gatewayIP().toString().c_str());
        } else {
            setRow(1, false, "No IP connection");
        }

        // 3. Radio Worker. Reuses the same HTTP path the radio itself resolves
        // through, so a PASS here means the radio's exact route works — a probe
        // with its own HTTPClient could pass while the real one fails.
        if (linked) {
            char url[MAX_URL_LEN];
            const int n = snprintf(url, sizeof(url),
                                   "%s/api/radio/resolve?id=%s", RADIO_BACKEND_BASE, PROBE_PRESET_ID);
            if (n <= 0 || (size_t)n >= sizeof(url)) {
                setRow(2, false, "Probe URL too long");
            } else {
                static char body[512];
                const HttpResult r = m_http.fetchInto(url, body, sizeof(body));
                if (r == HttpResult::OK) {
                    setRow(2, true, "HTTP 200 (%u bytes)", (unsigned)strlen(body));
                } else {
                    setRow(2, false, "%s", httpResultName(r));
                }
            }
        } else {
            setRow(2, false, "WiFi disconnected");
        }

        // 4. Voice WebSocket. Not probed yet — reported as untested rather than
        // as a pass, so the screen does not vouch for a hop nobody has checked.
        setRow(3, false, "Not probed yet");
    }

    static const char* httpResultName(HttpResult r) {
        switch (r) {
            case HttpResult::OK:             return "OK";
            case HttpResult::NO_NETWORK:     return "No network";
            case HttpResult::BAD_URL:        return "Bad URL";
            case HttpResult::CONNECT_FAILED: return "Connect failed";
            case HttpResult::HTTP_ERROR:     return "Non-2xx status";
            case HttpResult::READ_FAILED:    return "Read failed";
            case HttpResult::ENDED:          return "Stream ended";
        }
        return "Unknown";
    }

    static constexpr const char* PROBE_PRESET_ID = "bbc_world_live";

    ArduinoHttpStream m_http;
    TaskHandle_t      m_task{nullptr};
    DiagReport        m_report;

    // Single-writer-each-side sequence counters; no mutex needed for the handoff.
    volatile uint32_t m_requestSeq{0};
    volatile uint32_t m_startedSeq{0};
    volatile uint32_t m_doneSeq{0};
    uint32_t          m_consumedSeq{0};
};

} // namespace net

#endif // ARDUINO
#endif // NET_DIAG_TASK_H
