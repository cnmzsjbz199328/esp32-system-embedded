#ifndef NET_WEATHER_TASK_H
#define NET_WEATHER_TASK_H

#include <cstdint>
#include <cstring>
#include "net/http_stream.h"
#include "core/weather_data.h"
#include "core/music_track.h"

#if defined(ARDUINO)
#include <Arduino.h>
#include <HTTPClient.h>
#endif

namespace net {

/**
 * @brief Background Weather Fetch Task for ESP32 FreeRTOS (Core 0).
 */
class WeatherTask {
public:
    WeatherTask() = default;

    void request(const char* city = nullptr) {
        if (m_busy) return;
        if (city && city[0] != '\0') {
            core::copyFixed(m_targetCity, sizeof(m_targetCity), city);
        } else {
            m_targetCity[0] = '\0';
        }
        m_requestedSeq++;
    }

    // True only when a fetch actually produced a new reading. A failed refresh
    // still advances the sequence — otherwise the next request would be seen as
    // still in flight — but reports nothing to publish.
    bool consume(core::WeatherData& out) {
        if (m_doneSeq != m_consumedSeq) {
            m_consumedSeq = m_doneSeq;
            if (!m_publish) return false;
            out = m_result;
            return true;
        }
        return false;
    }

    bool isBusy() const { return m_busy; }

#if defined(ARDUINO)
    void start() {
        if (m_task != nullptr) return;
        xTaskCreatePinnedToCore(&WeatherTask::trampoline, "weather_net", 6144, this, 1, &m_task, 0);
    }

private:
    static void trampoline(void* self) { static_cast<WeatherTask*>(self)->runTaskLoop(); }

public:
    void runTaskLoop() {
        while (true) {
            if (m_requestedSeq != m_doneSeq) {
                m_busy = true;
                fetchWeather();
                m_doneSeq = m_requestedSeq;
                m_busy = false;
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
#endif

private:
    void fetchWeather() {
#if defined(ARDUINO)
        HTTPClient http;
        char url[128];
        if (m_targetCity[0] != '\0') {
            snprintf(url, sizeof(url), "%s/api/weather?city=%s", RADIO_BACKEND_BASE, m_targetCity);
        } else {
            snprintf(url, sizeof(url), "%s/api/weather", RADIO_BACKEND_BASE);
        }

        http.begin(url);
        http.setTimeout(8000);
        const int httpCode = http.GET();

        // A failed refresh must not overwrite the last good reading. Publishing
        // synced=false here sent the card back to "SYNCING..." on every transient
        // blip, discarding a reading that was ten minutes old at worst.
        m_publish = false;
        if (httpCode == HTTP_CODE_OK) {
            String payload = http.getString();
            core::WeatherData fresh{};
            if (parseWeatherResponse(payload.c_str(), fresh) && fresh.synced) {
                m_result = fresh;
                m_publish = true;
            } else {
                Serial.println("[weather] response did not parse; keeping the last reading");
            }
        } else {
            Serial.printf("[weather] GET failed (%d); keeping the last reading\n", httpCode);
        }
        http.end();
#endif
    }

#if defined(ARDUINO)
    TaskHandle_t m_task{nullptr};
#endif
    volatile bool     m_publish{false};
    volatile uint32_t m_requestedSeq{0};
    volatile uint32_t m_doneSeq{0};
    uint32_t m_consumedSeq{0};
    volatile bool m_busy{false};
    char m_targetCity[24]{};
    core::WeatherData m_result{};
};

} // namespace net

#endif // NET_WEATHER_TASK_H
