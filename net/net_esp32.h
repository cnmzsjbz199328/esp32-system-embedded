#ifndef NET_NET_ESP32_H
#define NET_NET_ESP32_H

// Arduino WiFi + HTTP implementation, shared by both ESP32-S3 targets.
// Compiled only on device; the host build uses net/net_null.h instead.

#ifndef RADIO_BACKEND_BASE
#define RADIO_BACKEND_BASE "https://esp32-cyber-backend.tj15982183241.workers.dev"
#endif

#if defined(ARDUINO)

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>

#include "core/network_state.h"
#include "net/http_stream.h"

// Credentials come from the build, never from source control. Set them in
// platformio.ini (or a git-ignored include) as:
//   -D WIFI_SSID='"my-network"' -D WIFI_PASSWORD='"secret"'
#ifndef WIFI_SSID
#define WIFI_SSID ""
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD ""
#endif

namespace net {

// Drives core::NetworkManager from the Arduino WiFi stack. Non-blocking: begin()
// kicks off the join and update() is polled from the main loop, so the 60 FPS
// render never stalls waiting for an AP.
class WiFiLink {
public:
    void begin(core::NetworkManager& mgr) {
        if (!hasCredentials()) {
            // Nothing to try. Report it once rather than looping on a join that
            // cannot possibly succeed.
            Serial.println("[net] No WiFi credentials compiled in; radio disabled.");
            mgr.onFailed();
            return;
        }
        WiFi.mode(WIFI_STA);
        WiFi.setSleep(false); // sleep adds latency that shows up as audio underruns
        WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
        mgr.beginConnect();
    }

    static bool hasCredentials() {
        return WIFI_SSID[0] != '\0';
    }

    // Poll once per frame. Owns only the transitions; the policy lives in core.
    void update(core::NetworkManager& mgr, float deltaTime) {
        mgr.update(deltaTime);

        const bool up = (WiFi.status() == WL_CONNECTED);
        if (up) {
            mgr.setRssi((int8_t)WiFi.RSSI());
            if (!mgr.isConnected()) mgr.onConnected();
        } else if (mgr.isConnected()) {
            mgr.onDisconnected();
        }

        if (mgr.shouldRetry() && hasCredentials()) {
            WiFi.disconnect();
            WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
            mgr.beginConnect();
        }
    }
};

// HTTP GET whose body is drained incrementally into the audio ring buffer.
class ArduinoHttpStream : public HttpStream {
public:
    ~ArduinoHttpStream() override { close(); }

    HttpResult open(const char* url) override {
        close();

        if (url == nullptr || url[0] == '\0') return fail(HttpResult::BAD_URL);
        if (WiFi.status() != WL_CONNECTED)    return fail(HttpResult::NO_NETWORK);

        m_http.setReuse(true);
        m_http.setConnectTimeout(CONNECT_TIMEOUT_MS);
        m_http.setTimeout(READ_TIMEOUT_MS);
        m_http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

        // We read the body through getStreamPtr(), which hands back the raw
        // socket — HTTPClient only unchunks inside getString()/writeToStream().
        // So we have to know whether the response is chunked and do it ourselves.
        static const char* kWanted[] = { "Transfer-Encoding" };
        m_http.collectHeaders(kWanted, 1);

        Serial.printf("[http] Opening URL: %s\n", url);

        if (strncmp(url, "https://", 8) == 0) {
            m_secureClient.setInsecure(); // Skip cert check to save memory
            if (!m_http.begin(m_secureClient, url)) {
                Serial.println("[http] m_http.begin(secure) failed");
                return fail(HttpResult::BAD_URL);
            }
        } else if (strncmp(url, "http://", 7) == 0) {
            if (!m_http.begin(m_client, url)) {
                Serial.println("[http] m_http.begin(plain) failed");
                return fail(HttpResult::BAD_URL);
            }
        } else {
            Serial.printf("[http] Invalid scheme in URL: %s\n", url);
            return fail(HttpResult::BAD_URL);
        }

        const int status = m_http.GET();
        if (status < 0) {
            Serial.printf("[http] GET failed, status code: %d (%s)\n", status, m_http.errorToString(status).c_str());
            m_http.end();
            return fail(HttpResult::CONNECT_FAILED);
        }
        if (status < 200 || status > 299) {
            Serial.printf("[http] GET returned HTTP status: %d\n", status);
            m_http.end();
            return fail(HttpResult::HTTP_ERROR);
        }

        m_chunked = m_http.header("Transfer-Encoding").equalsIgnoreCase("chunked");
        m_chunkRemaining = 0;

        Serial.printf("[http] GET success (200 OK), content length: %d%s\n",
                      m_http.getSize(), m_chunked ? ", chunked" : "");

        m_contentLength = (m_http.getSize() > 0) ? (uint32_t)m_http.getSize() : 0;
        m_open = true;
        m_last = HttpResult::OK;
        return HttpResult::OK;
    }

    size_t read(uint8_t* dst, size_t len) override {
        if (!m_open || dst == nullptr || len == 0) return 0;

        WiFiClient* body = m_http.getStreamPtr();
        if (body == nullptr) { m_last = HttpResult::READ_FAILED; return 0; }

        if (m_chunked) return readChunked(*body, dst, len);

        const size_t available = (size_t)body->available();
        if (available == 0) {
            // A live stream that has gone quiet is still connected; only a closed
            // socket means the stream actually ended.
            if (!body->connected()) {
                m_last = HttpResult::ENDED;
                m_open = false;
            }
            return 0;
        }

        const size_t want = (available < len) ? available : len;
        const int got = body->readBytes(dst, want);
        if (got <= 0) { m_last = HttpResult::READ_FAILED; return 0; }

        m_last = HttpResult::OK;
        return (size_t)got;
    }

    void close() override {
        if (m_open) {
            m_http.end();
            m_open = false;
        }
        m_contentLength = 0;
    }

    bool isOpen() const override { return m_open; }
    HttpResult lastResult() const override { return m_last; }
    uint32_t contentLength() const override { return m_contentLength; }

    // Convenience for the small JSON body from /api/radio/resolve. Bounded, and
    // separate from the streaming path because this one does want the whole body.
    HttpResult fetchInto(const char* url, char* dst, size_t dstSize) {
        if (dst == nullptr || dstSize == 0) return HttpResult::BAD_URL;
        dst[0] = '\0';

        const HttpResult opened = open(url);
        if (opened != HttpResult::OK) return opened;

        // Content-Length is the primary stop condition, and it has to be: this
        // client sets setReuse(true) and the Worker answers with keep-alive, so
        // the socket stays open long after the body is complete. Waiting for a
        // close that never comes is an infinite loop, and it read as a 15s
        // connect timeout every single time.
        const uint32_t expected = m_contentLength;
        const unsigned long deadline = millis() + READ_TIMEOUT_MS;

        size_t total = 0;
        while (total + 1 < dstSize && m_open) {
            if (expected > 0 && total >= expected) break;

            // Backstop for a chunked response, which has no Content-Length: bound
            // the wait rather than inheriting the same hang in a different shape.
            if ((long)(millis() - deadline) >= 0) {
                Serial.println("[http] fetchInto timed out waiting for the body");
                close();
                return HttpResult::READ_FAILED;
            }

            const size_t got = read((uint8_t*)dst + total, dstSize - total - 1);
            if (got == 0) {
                if (m_last == HttpResult::ENDED) break;
                if (m_last == HttpResult::READ_FAILED) { close(); return HttpResult::READ_FAILED; }
                delay(5); // nothing buffered yet
                continue;
            }
            total += got;
        }
        dst[total] = '\0';
        close();
        return HttpResult::OK;
    }

private:
    static constexpr uint16_t CONNECT_TIMEOUT_MS = 8000;
    static constexpr uint16_t READ_TIMEOUT_MS    = 8000;

    // Unwraps HTTP chunked transfer encoding, which the caller must never see.
    //
    // Icecast and friends stream chunked, and feeding those size lines
    // ("1000\r\n") to an MP3 decoder as if they were audio is exactly as bad as
    // it sounds: one corrupt frame per chunk boundary, which at 56kbps and ~1KB
    // chunks was a steady seven bad frames a second and a harsh buzz over the
    // programme. Reads stay non-blocking — a partial size line just means zero
    // bytes this pass, and the next call picks it up.
    size_t readChunked(WiFiClient& body, uint8_t* dst, size_t len) {
        if (m_chunkRemaining == 0) {
            // Between chunks: pull the "<hex size>\r\n" line. Needs a few bytes
            // buffered before it is worth starting.
            if (body.available() < 3) {
                if (!body.connected()) { m_last = HttpResult::ENDED; m_open = false; }
                return 0;
            }

            char line[24];
            size_t n = 0;
            while (n + 1 < sizeof(line) && body.available() > 0) {
                const int c = body.read();
                if (c < 0) break;
                if (c == '\n') break;
                if (c != '\r') line[n++] = (char)c;
            }
            line[n] = '\0';
            if (n == 0) return 0; // stray CRLF from the previous chunk's tail

            const long size = strtol(line, nullptr, 16);
            if (size <= 0) {
                // A zero-size chunk is the end of the body, not a stall.
                m_last = HttpResult::ENDED;
                m_open = false;
                return 0;
            }
            m_chunkRemaining = size;
        }

        const size_t available = (size_t)body.available();
        if (available == 0) {
            if (!body.connected()) { m_last = HttpResult::ENDED; m_open = false; }
            return 0;
        }

        size_t want = (len < (size_t)m_chunkRemaining) ? len : (size_t)m_chunkRemaining;
        if (want > available) want = available;

        const int got = body.readBytes(dst, want);
        if (got <= 0) { m_last = HttpResult::READ_FAILED; return 0; }

        m_chunkRemaining -= got;
        m_last = HttpResult::OK;
        return (size_t)got;
    }

    HttpResult fail(HttpResult r) { m_last = r; m_open = false; return r; }

    WiFiClient        m_client;
    // Plain HTTP was originally the only path by design: the Worker terminates TLS
    // so the decode buffers never share RAM with a TLS session. That constraint is
    // now traded away, not solved — an active mbedtls session costs ~30-40KB of
    // SRAM, and the MP3 decoder that has yet to land wants a similar amount of its
    // own. Nothing has proven the two fit together, because there is no decoder to
    // test against yet. Re-measure free heap during playback when it arrives; if it
    // does not fit, moving resolve back to plain http:// is the lever.
    WiFiClientSecure  m_secureClient;
    HTTPClient        m_http;
    bool        m_open{false};
    uint32_t    m_contentLength{0};
    HttpResult  m_last{HttpResult::OK};
    bool        m_chunked{false};
    long        m_chunkRemaining{0};
};

} // namespace net

#endif // ARDUINO
#endif // NET_NET_ESP32_H
