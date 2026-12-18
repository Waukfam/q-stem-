#include "Spectrogram.h"
#include <juce_dsp/juce_dsp.h>
#include <cmath>

float Spectrogram::frequencyOfRow (float row) const noexcept
{
    if (rows <= 0)
        return minHz;
    const auto t = (row + 0.5f) / (float) rows;
    return minHz * std::pow (maxHz / minHz, t);
}

float Spectrogram::rowOfFrequency (float hz) const noexcept
{
    if (rows <= 0 || hz <= 0.0f)
        return 0.0f;
    return std::log (hz / minHz) / std::log (maxHz / minHz) * (float) rows - 0.5f;
}

std::shared_ptr<const Spectrogram> Spectrogram::compute (const juce::AudioBuffer<float>& audio, double sampleRate,
                                                         int columns, int rows)
{
    auto s = std::make_shared<Spectrogram>();
    const auto numSamples = audio.getNumSamples();
    if (numSamples <= 0 || sampleRate <= 0.0 || audio.getNumChannels() <= 0)
        return s;

    columns = juce::jlimit (1, 8192, columns);
    rows = juce::jlimit (8, 2048, rows);
    s->columns = columns;
    s->rows = rows;
    s->maxHz = (float) juce::jmin (20000.0, sampleRate * 0.5 * 0.98);
    s->db.assign ((size_t) rows * (size_t) columns, floorDb);

    constexpr int fftSize = 1 << fftOrder;
    const int half = fftSize / 2;
    juce::dsp::FFT fft (fftOrder);
    juce::dsp::WindowingFunction<float> window ((size_t) fftSize, juce::dsp::WindowingFunction<float>::hann, false);

    // Which FFT bins feed each row (log-spaced edges). Rows narrower than one
    // bin (bass) interpolate between the two nearest bins instead.
    const auto binHz = (float) (sampleRate / fftSize);
    struct RowBins { int lo, hi; float centre; };
    std::vector<RowBins> rowBins ((size_t) rows);
    for (int r = 0; r < rows; ++r)
    {
        const auto loHz = s->frequencyOfRow ((float) r - 0.5f);
        const auto hiHz = s->frequencyOfRow ((float) r + 0.5f);
        rowBins[(size_t) r] = { juce::jlimit (1, half - 1, (int) std::ceil (loHz / binHz)),
                                juce::jlimit (1, half - 1, (int) std::floor (hiHz / binHz)),
                                s->frequencyOfRow ((float) r) / binHz };
    }

    // About two frames per column (more for short tracks), at least a 256-sample hop.
    const auto hop = juce::jmax (256, numSamples / (columns * 2));
    const auto frames = juce::jmax (1, (numSamples + hop - 1) / hop);

    // Full-scale sine through a Hann window peaks at fftSize / 4.
    const auto reference = (float) fftSize / 4.0f;
    const auto channels = audio.getNumChannels();
    std::vector<float> buffer ((size_t) fftSize * 2);
    std::vector<float> columnMax ((size_t) rows * (size_t) columns, 0.0f);
    std::vector<bool> columnHit ((size_t) columns, false);

    for (int f = 0; f < frames; ++f)
    {
        const auto centre = (juce::int64) f * hop;
        const auto start = centre - fftSize / 2;
        std::fill (buffer.begin(), buffer.end(), 0.0f);
        for (int i = 0; i < fftSize; ++i)
        {
            const auto n = start + i;
            if (n < 0 || n >= numSamples)
                continue;
            float v = 0.0f;
            for (int ch = 0; ch < channels; ++ch)
                v += audio.getSample (ch, (int) n);
            buffer[(size_t) i] = v / (float) channels;
        }
        window.multiplyWithWindowingTable (buffer.data(), (size_t) fftSize);
        fft.performFrequencyOnlyForwardTransform (buffer.data(), true);

        const auto column = (int) juce::jlimit ((juce::int64) 0, (juce::int64) columns - 1, centre * columns / numSamples);
        columnHit[(size_t) column] = true;
        for (int r = 0; r < rows; ++r)
        {
            const auto& rb = rowBins[(size_t) r];
            float mag = 0.0f;
            if (rb.hi >= rb.lo)
            {
                for (int b = rb.lo; b <= rb.hi; ++b)
                    mag = juce::jmax (mag, buffer[(size_t) b]);
            }
            else
            {
                const auto b0 = juce::jlimit (1, half - 2, (int) std::floor (rb.centre));
                const auto frac = juce::jlimit (0.0f, 1.0f, rb.centre - (float) b0);
                mag = buffer[(size_t) b0] * (1.0f - frac) + buffer[(size_t) b0 + 1] * frac;
            }
            auto& cell = columnMax[(size_t) r * (size_t) columns + (size_t) column];
            cell = juce::jmax (cell, mag);
        }
    }

    // Columns no frame landed in (very short tracks): copy the nearest filled one.
    int lastHit = -1;
    for (int c = 0; c < columns; ++c)
    {
        if (columnHit[(size_t) c])
        {
            lastHit = c;
            continue;
        }
        auto source = lastHit;
        if (source < 0)
            for (int k = c + 1; k < columns; ++k)
                if (columnHit[(size_t) k]) { source = k; break; }
        if (source < 0)
            continue;
        for (int r = 0; r < rows; ++r)
            columnMax[(size_t) r * (size_t) columns + (size_t) c] = columnMax[(size_t) r * (size_t) columns + (size_t) source];
    }

    for (size_t i = 0; i < columnMax.size(); ++i)
    {
        const auto value = juce::Decibels::gainToDecibels (columnMax[i] / reference, floorDb);
        s->db[i] = value;
        s->peakDb = juce::jmax (s->peakDb, value);
    }
    return s;
}
