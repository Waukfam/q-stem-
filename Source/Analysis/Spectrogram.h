#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <memory>
#include <vector>

/**
    A whole-track spectrogram for display (RX-style view): time across, a
    logarithmic frequency axis (20 Hz up to 20 kHz or Nyquist) up, level in dB.

    Built once in the background (track load, after separation) at a fixed
    size; the view scales it to whatever size it's drawn at. Each column keeps
    the loudest of the 4096-point FFT frames that fall into it, so short
    sounds (hats, clicks) stay visible even when a column spans a long time.
*/
struct Spectrogram
{
    int columns = 0, rows = 0;
    std::vector<float> db;          // rows x columns, row 0 = lowest frequency; dBFS
    float minHz = 20.0f, maxHz = 20000.0f;
    float peakDb = -120.0f;         // loudest cell (for display scaling)

    float at (int row, int column) const noexcept   { return db[(size_t) row * (size_t) columns + (size_t) column]; }

    /** Frequency at the centre of a (fractional) row, and back. */
    float frequencyOfRow (float row) const noexcept;
    float rowOfFrequency (float hz) const noexcept;

    static constexpr int fftOrder = 12;              // 4096 points
    static constexpr float floorDb = -120.0f;

    /** Sums the channels to mono and analyses the whole buffer. */
    static std::shared_ptr<const Spectrogram> compute (const juce::AudioBuffer<float>& audio, double sampleRate,
                                                       int columns = 2048, int rows = 256);
};
