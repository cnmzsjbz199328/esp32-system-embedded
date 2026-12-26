#ifndef AUDIO_SPECTRUM_ANALYZER_H
#define AUDIO_SPECTRUM_ANALYZER_H

#include <cstdint>
#include <cstddef>
#include <cmath>
#include "core/radio_preset.h"

namespace audio {

// Turns decoded PCM into the 8 bar heights the radio UI already reads.
//
// Uses one Goertzel evaluation per band rather than a full FFT: the UI only needs
// 8 numbers, and Goertzel costs O(bands * samples) with no twiddle table, no
// scratch array and no allocation — which keeps it inside the 60 FPS loop budget.
// A full FFT would be the right call if we ever wanted a real spectrogram.
//
// Band centres are log-spaced, because pitch perception is logarithmic and
// linear spacing puts six of eight bars in the treble where music has little energy.
class SpectrumAnalyzer {
public:
    static constexpr uint8_t BANDS = core::SPECTRUM_BANDS;

    // Chosen to span musical content without wasting bars: below ~60 Hz the onboard
    // speaker reproduces nothing, above ~10 kHz there is little to show.
    static constexpr float MIN_HZ = 60.0f;
    static constexpr float MAX_HZ = 10000.0f;

    void init(uint32_t sampleRate) {
        m_sampleRate = (sampleRate == 0) ? 44100 : sampleRate;

        // Log-spaced centres: f(i) = MIN * (MAX/MIN)^(i/(BANDS-1))
        const float ratio = MAX_HZ / MIN_HZ;
        for (uint8_t i = 0; i < BANDS; ++i) {
            const float t = (BANDS == 1) ? 0.0f : (float)i / (float)(BANDS - 1);
            m_centreHz[i] = MIN_HZ * powf(ratio, t);
            m_coeff[i] = 2.0f * cosf(2.0f * 3.14159265358979f * m_centreHz[i] / (float)m_sampleRate);
        }
        for (uint8_t i = 0; i < BANDS; ++i) m_bands[i] = 0.0f;
        m_ready = true;
    }

    bool ready() const { return m_ready; }
    float centreHz(uint8_t band) const { return (band < BANDS) ? m_centreHz[band] : 0.0f; }

    // Normalised 0..1 magnitude for one band, after smoothing.
    float band(uint8_t i) const { return (i < BANDS) ? m_bands[i] : 0.0f; }

    // Feed one block of mono 16-bit PCM. Call once per decoded frame; `deltaTime`
    // drives the same visual smoothing the synthetic version used, so the bars keep
    // their liquid feel instead of flickering at frame rate.
    //
    // Writes nothing outside m_bands, allocates nothing.
    void process(const int16_t* samples, size_t count, float deltaTime) {
        if (!m_ready || samples == nullptr || count == 0) return;

        for (uint8_t b = 0; b < BANDS; ++b) {
            // Goertzel: two-term recurrence, magnitude from the final two states.
            float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
            const float c = m_coeff[b];
            for (size_t n = 0; n < count; ++n) {
                const float x = (float)samples[n] * (1.0f / 32768.0f);
                s0 = x + c * s1 - s2;
                s2 = s1;
                s1 = s0;
            }
            float power = s1 * s1 + s2 * s2 - c * s1 * s2;
            if (power < 0.0f) power = 0.0f;

            // Normalise by block length so the result does not scale with how many
            // samples the decoder happened to hand us.
            const float magnitude = sqrtf(power) / (float)count;

            // Audio is logarithmic; a linear bar is nearly always either flat or pinned.
            // Map to dB over a 48 dB window, then clamp to 0..1.
            float norm = 0.0f;
            if (magnitude > 1e-6f) {
                const float db = 20.0f * log10f(magnitude);
                norm = (db + 48.0f) / 48.0f;
            }
            if (norm < 0.0f) norm = 0.0f;
            if (norm > 1.0f) norm = 1.0f;

            // Same low-pass smoothing constant the synthetic spectrum used, so the
            // switch to real audio does not change how the UI feels.
            float k = 10.0f * deltaTime;
            if (k > 1.0f) k = 1.0f;
            if (k < 0.0f) k = 0.0f;
            m_bands[b] += (norm - m_bands[b]) * k;
        }
    }

    // Called when playback stops, so the bars fall instead of freezing mid-air.
    void decay(float deltaTime) {
        float k = 6.0f * deltaTime;
        if (k > 1.0f) k = 1.0f;
        for (uint8_t b = 0; b < BANDS; ++b) {
            m_bands[b] -= m_bands[b] * k;
            if (m_bands[b] < 0.01f) m_bands[b] = 0.0f;
        }
    }

private:
    uint32_t m_sampleRate{44100};
    bool     m_ready{false};
    float    m_centreHz[BANDS]{};
    float    m_coeff[BANDS]{};
    float    m_bands[BANDS]{};
};

} // namespace audio

#endif // AUDIO_SPECTRUM_ANALYZER_H
