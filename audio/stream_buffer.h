#ifndef AUDIO_STREAM_BUFFER_H
#define AUDIO_STREAM_BUFFER_H

#include <cstdint>
#include <cstddef>
#include <cstring>

namespace audio {

// Single-producer / single-consumer byte ring buffer sitting between the network
// task (producer) and the MP3 decode task (consumer).
//
// The storage is supplied by the caller rather than allocated here, so the buffer
// itself contains no `new`/`malloc` and the platform layer can place the bytes in
// PSRAM — which is what `CLAUDE.md` reserves PSRAM for.
//
// Lock-free for exactly one reader and one writer: each side only ever advances
// its own index, and each reads the other's index once per call. It is NOT safe
// with multiple producers or multiple consumers.
class StreamBuffer {
public:
    StreamBuffer() = default;

    // `storage` must outlive this object and be at least `capacity` bytes.
    void init(uint8_t* storage, size_t capacity) {
        m_data = storage;
        m_capacity = capacity;
        reset();
    }

    void reset() {
        m_writeIdx = 0;
        m_readIdx = 0;
        m_overruns = 0;
        m_underruns = 0;
    }

    bool valid() const { return m_data != nullptr && m_capacity > 1; }
    size_t capacity() const { return m_capacity; }

    // One slot is always left empty so that full and empty are distinguishable
    // without a separate flag (which a lock-free SPSC pair could not update atomically).
    size_t used() const {
        const size_t w = m_writeIdx;
        const size_t r = m_readIdx;
        return (w >= r) ? (w - r) : (m_capacity - r + w);
    }

    size_t freeSpace() const {
        return (m_capacity == 0) ? 0 : (m_capacity - used() - 1);
    }

    bool empty() const { return m_writeIdx == m_readIdx; }

    // Fraction full, 0.0 to 1.0. The decode task uses this to decide whether it
    // has enough runway to start playing, and the UI can show it as buffer health.
    float fillRatio() const {
        if (m_capacity <= 1) return 0.0f;
        return (float)used() / (float)(m_capacity - 1);
    }

    uint32_t overruns() const { return m_overruns; }
    uint32_t underruns() const { return m_underruns; }

    // Producer side. Writes as much as fits and returns how many bytes were taken.
    // A short write means the consumer is behind; the caller should not spin on it,
    // it should stop reading from the socket and let TCP backpressure do the work.
    size_t write(const uint8_t* src, size_t len) {
        if (!valid() || src == nullptr || len == 0) return 0;

        const size_t space = freeSpace();
        if (len > space) {
            m_overruns++;
            len = space;
        }
        if (len == 0) return 0;

        const size_t w = m_writeIdx;
        const size_t firstChunk = (m_capacity - w < len) ? (m_capacity - w) : len;
        std::memcpy(m_data + w, src, firstChunk);
        if (firstChunk < len) {
            std::memcpy(m_data, src + firstChunk, len - firstChunk);
        }
        m_writeIdx = advance(w, len);
        return len;
    }

    // Consumer side. Returns how many bytes were actually copied out; a short read
    // is an underrun, which is what audible stuttering sounds like.
    size_t read(uint8_t* dst, size_t len) {
        if (!valid() || dst == nullptr || len == 0) return 0;

        const size_t avail = used();
        if (len > avail) {
            m_underruns++;
            len = avail;
        }
        if (len == 0) return 0;

        const size_t r = m_readIdx;
        const size_t firstChunk = (m_capacity - r < len) ? (m_capacity - r) : len;
        std::memcpy(dst, m_data + r, firstChunk);
        if (firstChunk < len) {
            std::memcpy(dst + firstChunk, m_data, len - firstChunk);
        }
        m_readIdx = advance(r, len);
        return len;
    }

    // Copies without consuming. The MP3 decoder needs to look ahead for a frame
    // header before committing to how many bytes that frame occupies.
    size_t peek(uint8_t* dst, size_t len) const {
        if (!valid() || dst == nullptr || len == 0) return 0;

        const size_t avail = used();
        if (len > avail) len = avail;
        if (len == 0) return 0;

        const size_t r = m_readIdx;
        const size_t firstChunk = (m_capacity - r < len) ? (m_capacity - r) : len;
        std::memcpy(dst, m_data + r, firstChunk);
        if (firstChunk < len) {
            std::memcpy(dst + firstChunk, m_data, len - firstChunk);
        }
        return len;
    }

    // Drops up to `len` bytes without copying them, for skipping a bad frame.
    size_t discard(size_t len) {
        if (!valid()) return 0;
        const size_t avail = used();
        if (len > avail) len = avail;
        m_readIdx = advance(m_readIdx, len);
        return len;
    }

private:
    size_t advance(size_t idx, size_t by) const {
        idx += by;
        while (idx >= m_capacity) idx -= m_capacity;
        return idx;
    }

    uint8_t* m_data{nullptr};
    size_t   m_capacity{0};

    // Only the producer writes m_writeIdx; only the consumer writes m_readIdx.
    volatile size_t m_writeIdx{0};
    volatile size_t m_readIdx{0};

    uint32_t m_overruns{0};
    uint32_t m_underruns{0};
};

} // namespace audio

#endif // AUDIO_STREAM_BUFFER_H
