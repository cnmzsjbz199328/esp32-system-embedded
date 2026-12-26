#ifndef AUDIO_STREAM_PUMP_H
#define AUDIO_STREAM_PUMP_H

#include <cstdint>
#include <cstddef>
#include "audio/stream_buffer.h"
#include "core/radio_preset.h"
#include "net/http_stream.h"

namespace audio {

// Moves bytes from an HttpStream into a StreamBuffer and reports what that means
// in RadioManager terms.
//
// This is the producer half of the audio path, kept free of both Arduino and the
// decoder so the awkward parts — prebuffering, stalls, a stream that ends
// mid-episode, backpressure when the decoder falls behind — can be tested on the
// host against net::FakeHttpStream.
class StreamPump {
public:
    // How full the buffer must get before we claim to be playing. Starting the
    // decoder on an empty buffer is what makes a stream stutter for its first
    // few seconds.
    static constexpr float PREBUFFER_RATIO = 0.35f;

    // A live stream that hands us nothing for this long has stalled, even though
    // the socket is still notionally open.
    static constexpr float STALL_TIMEOUT_S = 10.0f;

    void begin(net::HttpStream* stream, StreamBuffer* buffer) {
        m_stream = stream;
        m_buffer = buffer;
        m_prebuffered = false;
        m_sinceData = 0.0f;
        m_totalBytes = 0;
    }

    void reset() {
        if (m_stream != nullptr) m_stream->close();
        if (m_buffer != nullptr) m_buffer->reset();
        m_prebuffered = false;
        m_sinceData = 0.0f;
        m_totalBytes = 0;
    }

    bool prebuffered() const { return m_prebuffered; }
    uint32_t totalBytes() const { return m_totalBytes; }

    // Opens the stream. Returns the error to hand RadioManager, or NONE on success.
    core::RadioError open(const char* url) {
        if (m_stream == nullptr || m_buffer == nullptr) return core::RadioError::CONNECT_FAILED;

        reset();
        switch (m_stream->open(url)) {
            case net::HttpResult::OK:
                return core::RadioError::NONE;
            case net::HttpResult::NO_NETWORK:
            case net::HttpResult::CONNECT_FAILED:
            case net::HttpResult::HTTP_ERROR:
                return core::RadioError::CONNECT_FAILED;
            case net::HttpResult::BAD_URL:
                return core::RadioError::RESOLVE_FAILED;
            default:
                return core::RadioError::CONNECT_FAILED;
        }
    }

    // Pulls one batch of bytes. Call from the network task, not the render loop.
    //
    // `scratch` is caller-owned so the pump allocates nothing; its size sets the
    // most we will read in one go.
    //
    // Returns NONE while healthy. A non-NONE result is terminal for this stream.
    core::RadioError pump(uint8_t* scratch, size_t scratchLen, float deltaTime) {
        if (m_stream == nullptr || m_buffer == nullptr) return core::RadioError::CONNECT_FAILED;
        if (!m_stream->isOpen()) {
            return (m_stream->lastResult() == net::HttpResult::ENDED)
                       ? core::RadioError::STREAM_ENDED
                       : core::RadioError::CONNECT_FAILED;
        }

        // Only take what the decoder has left room for. Reading more and dropping
        // it would corrupt the MP3 frame stream; leaving it in the socket lets TCP
        // apply the backpressure instead.
        size_t room = m_buffer->freeSpace();
        if (room == 0) {
            m_sinceData = 0.0f; // full is healthy, not a stall
            return core::RadioError::NONE;
        }
        if (room > scratchLen) room = scratchLen;

        const size_t got = m_stream->read(scratch, room);
        if (got == 0) {
            if (!m_stream->isOpen()) {
                return (m_stream->lastResult() == net::HttpResult::ENDED)
                           ? core::RadioError::STREAM_ENDED
                           : core::RadioError::CONNECT_FAILED;
            }
            if (m_stream->lastResult() == net::HttpResult::READ_FAILED) {
                return core::RadioError::CONNECT_FAILED;
            }
            m_sinceData += deltaTime;
            return (m_sinceData >= STALL_TIMEOUT_S) ? core::RadioError::CONNECT_FAILED
                                                    : core::RadioError::NONE;
        }

        m_sinceData = 0.0f;
        m_totalBytes += (uint32_t)got;

        // A short write here means the decoder is behind; the bytes we could not
        // place are lost, which StreamBuffer counts as an overrun.
        m_buffer->write(scratch, got);

        if (!m_prebuffered && m_buffer->fillRatio() >= PREBUFFER_RATIO) {
            m_prebuffered = true;
        }
        return core::RadioError::NONE;
    }

private:
    net::HttpStream* m_stream{nullptr};
    StreamBuffer*    m_buffer{nullptr};
    bool             m_prebuffered{false};
    float            m_sinceData{0.0f};
    uint32_t         m_totalBytes{0};
};

} // namespace audio

#endif // AUDIO_STREAM_PUMP_H
