#include "DemucsSpectrogram.h"
#include <cmath>

namespace
{
    constexpr int demucsPad = DemucsSpectrogram::hop / 2 * 3;   // 1536
    constexpr int centrePad = DemucsSpectrogram::fftSize / 2;   // 2048 (torch.stft center=True)

    /** numpy/torch "reflect" padding (the edge sample is not repeated). */
    void reflectPad (const float* src, int length, int left, int right, std::vector<float>& out)
    {
        out.resize ((size_t) (length + left + right));
        const auto period = 2 * (length - 1);

        for (int i = 0; i < (int) out.size(); ++i)
        {
            auto j = i - left;
            if (period > 0)
            {
                j %= period;
                if (j < 0) j += period;
                if (j >= length) j = period - j;
            }
            else
            {
                j = 0;
            }
            out[(size_t) i] = src[j];
        }
    }
}

DemucsSpectrogram::DemucsSpectrogram()
{
    // Periodic Hann window, as torch.hann_window(4096).
    window.resize ((size_t) fftSize);
    for (int n = 0; n < fftSize; ++n)
        window[(size_t) n] = (float) (0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * n / fftSize));

    fftBuffer.resize ((size_t) fftSize * 2);
}

void DemucsSpectrogram::forward (const float* signal, int length, float* real, float* imag)
{
    const auto frames = numFrames (length);

    // Demucs's padding, then torch.stft's centring padding (applied in that order).
    std::vector<float> first;
    reflectPad (signal, length, demucsPad, demucsPad + frames * hop - length, first);
    reflectPad (first.data(), (int) first.size(), centrePad, centrePad, padded);

    const auto scale = 1.0f / std::sqrt ((float) fftSize);   // normalized=True

    // Demucs keeps frames 2 .. 2 + frames of the full STFT.
    for (int k = 0; k < frames; ++k)
    {
        const auto start = (size_t) (k + 2) * hop;

        for (int n = 0; n < fftSize; ++n)
            fftBuffer[(size_t) n] = padded[start + (size_t) n] * window[(size_t) n];
        std::fill (fftBuffer.begin() + fftSize, fftBuffer.end(), 0.0f);

        fft.performRealOnlyForwardTransform (fftBuffer.data(), true);

        for (int bin = 0; bin < numBins; ++bin)
        {
            real[(size_t) bin * (size_t) frames + (size_t) k] = fftBuffer[(size_t) bin * 2]     * scale;
            imag[(size_t) bin * (size_t) frames + (size_t) k] = fftBuffer[(size_t) bin * 2 + 1] * scale;
        }
    }
}

void DemucsSpectrogram::inverseAdd (const float* real, const float* imag, int length, float* output)
{
    const auto frames = numFrames (length);
    const auto totalFrames = frames + 4;                       // 2 empty frames each side
    const auto total = (size_t) (fftSize + hop * (totalFrames - 1));

    overlap.assign (total, 0.0);
    envelope.assign (total, 0.0);

    // JUCE's inverse real FFT is scaled by 1/N (like numpy.fft.irfft);
    // normalized=True then multiplies by sqrt(N).
    const auto scale = std::sqrt ((float) fftSize);

    for (int f = 0; f < totalFrames; ++f)
    {
        const auto start = (size_t) f * hop;

        // The window envelope counts every frame, including the empty ones.
        for (int n = 0; n < fftSize; ++n)
            envelope[start + (size_t) n] += (double) window[(size_t) n] * window[(size_t) n];

        const auto k = f - 2;
        if (k < 0 || k >= frames)
            continue;   // empty padding frame: contributes nothing

        std::fill (fftBuffer.begin(), fftBuffer.end(), 0.0f);
        for (int bin = 0; bin < numBins; ++bin)
        {
            fftBuffer[(size_t) bin * 2]     = real[(size_t) bin * (size_t) frames + (size_t) k];
            fftBuffer[(size_t) bin * 2 + 1] = imag[(size_t) bin * (size_t) frames + (size_t) k];
        }
        // Nyquist bin (index numBins) stays zero, as Demucs re-adds it.

        fft.performRealOnlyInverseTransform (fftBuffer.data());

        for (int n = 0; n < fftSize; ++n)
            overlap[start + (size_t) n] += (double) (fftBuffer[(size_t) n] * scale * window[(size_t) n]);
    }

    // centre=True drops N/2 at the start; Demucs then drops its own padding.
    const auto offset = (size_t) (centrePad + demucsPad);
    for (int j = 0; j < length; ++j)
    {
        const auto env = envelope[offset + (size_t) j];
        output[j] += (float) (env > 1.0e-11 ? overlap[offset + (size_t) j] / env : 0.0);
    }
}
