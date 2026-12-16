#pragma once

#include <juce_dsp/juce_dsp.h>
#include <vector>

/**
    The STFT and inverse STFT exactly as Demucs (HTDemucs._spec / _ispec) does
    them, so the exported model sees what it was trained on.

      - n_fft 4096, hop 1024, periodic Hann window, "normalized" (1/sqrt(N))
      - Demucs's own reflect padding (1.5 hops each side, plus up to a whole
        hop at the end), then torch.stft's centring reflect padding (N/2)
      - the Nyquist bin is dropped, so there are 2048 bins
      - frames are trimmed so a T-sample input gives ceil(T / 1024) frames

    Mirrored line for line by tools/export_htdemucs_onnx.py (demucs_stft /
    demucs_istft), which checks it against PyTorch.
*/
class DemucsSpectrogram
{
public:
    static constexpr int fftOrder = 12;
    static constexpr int fftSize  = 1 << fftOrder;   // 4096
    static constexpr int hop      = fftSize / 4;     // 1024
    static constexpr int numBins  = fftSize / 2;     // 2048 (Nyquist dropped)

    DemucsSpectrogram();

    static int numFrames (int length) noexcept   { return (length + hop - 1) / hop; }

    /** STFT of one channel. Writes numBins x numFrames(length) values into
        'real' and 'imag', laid out [bin][frame] (the model's layout). */
    void forward (const float* signal, int length, float* real, float* imag);

    /** Inverse STFT of one channel ([bin][frame] layout, numFrames(length)
        frames), ADDED into 'output' (length samples). */
    void inverseAdd (const float* real, const float* imag, int length, float* output);

private:
    juce::dsp::FFT fft { fftOrder };
    std::vector<float> window;
    std::vector<float> padded, fftBuffer;
    std::vector<double> overlap, envelope;
};
