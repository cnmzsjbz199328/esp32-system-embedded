#ifndef NET_NET_FAKE_H
#define NET_NET_FAKE_H

#include <cstdint>
#include <cstddef>
#include <cstring>
#include "net/http_stream.h"

namespace net {

// Scriptable HttpStream for host tests and the native build.
//
// Exists so the consumer side — the fetch/decode pump — can be exercised against
// stalls, mid-stream disconnects and short reads, none of which are reproducible
// against a real radio station on demand.
class FakeHttpStream : public HttpStream {
public:
    // Body handed out on the next successful open(). Not copied: must outlive use.
    void setBody(const uint8_t* body, size_t len) {
        m_body = body;
        m_bodyLen = len;
        m_pos = 0;
    }

    // Force open() to fail with this result.
    void failOpenWith(HttpResult r) { m_openResult = r; }

    // Cap on bytes returned per read(), to simulate a trickling socket.
    void setMaxChunk(size_t n) { m_maxChunk = n; }

    // Return 0 bytes for the next `n` reads without closing, like a live stream
    // that has nothing buffered yet.
    void stallFor(uint32_t n) { m_stallReads = n; }

    // Drop the connection after this many bytes have been handed out.
    void disconnectAfter(size_t bytes) { m_disconnectAfter = bytes; }

    const char* lastUrl() const { return m_lastUrl; }
    uint32_t openCount() const { return m_openCount; }

    HttpResult open(const char* url) override {
        m_openCount++;
        m_lastUrl[0] = '\0';
        if (url != nullptr) {
            std::strncpy(m_lastUrl, url, sizeof(m_lastUrl) - 1);
            m_lastUrl[sizeof(m_lastUrl) - 1] = '\0';
        }

        if (m_openResult != HttpResult::OK) {
            m_open = false;
            m_last = m_openResult;
            return m_openResult;
        }
        if (url == nullptr || url[0] == '\0') {
            m_open = false;
            m_last = HttpResult::BAD_URL;
            return m_last;
        }

        m_pos = 0;
        m_open = true;
        m_last = HttpResult::OK;
        return HttpResult::OK;
    }

    size_t read(uint8_t* dst, size_t len) override {
        if (!m_open || dst == nullptr || len == 0) return 0;

        if (m_stallReads > 0) {
            m_stallReads--;
            m_last = HttpResult::OK; // still connected, just nothing to give
            return 0;
        }

        if (m_disconnectAfter > 0 && m_pos >= m_disconnectAfter) {
            m_open = false;
            m_last = HttpResult::ENDED;
            return 0;
        }

        const size_t remaining = (m_pos < m_bodyLen) ? (m_bodyLen - m_pos) : 0;
        if (remaining == 0) {
            m_open = false;
            m_last = HttpResult::ENDED;
            return 0;
        }

        size_t want = (len < remaining) ? len : remaining;
        if (m_maxChunk > 0 && want > m_maxChunk) want = m_maxChunk;
        if (m_disconnectAfter > 0 && m_pos + want > m_disconnectAfter) {
            want = m_disconnectAfter - m_pos;
        }

        std::memcpy(dst, m_body + m_pos, want);
        m_pos += want;
        m_last = HttpResult::OK;
        return want;
    }

    void close() override { m_open = false; }
    bool isOpen() const override { return m_open; }
    HttpResult lastResult() const override { return m_last; }
    uint32_t contentLength() const override { return (uint32_t)m_bodyLen; }

private:
    const uint8_t* m_body{nullptr};
    size_t         m_bodyLen{0};
    size_t         m_pos{0};
    size_t         m_maxChunk{0};
    size_t         m_disconnectAfter{0};
    uint32_t       m_stallReads{0};
    uint32_t       m_openCount{0};
    bool           m_open{false};
    HttpResult     m_openResult{HttpResult::OK};
    HttpResult     m_last{HttpResult::OK};
    char           m_lastUrl[MAX_URL_LEN]{};
};

} // namespace net

#endif // NET_NET_FAKE_H
