#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include "OnnxEngine.h"
#include <functional>
#include <vector>

/**
    Vocals with the Mel-Band RoFormer model (Kimberley Jensen's vocal model),
    used by "Best" quality. Reproduces the model's own pipeline
    (MelBandRoformer.forward + demix_track in Kim's repository):

      1. resample to 44.1 kHz if needed (no normalisation: the model takes the raw mix)
      2. pad the track with half a chunk of reflected audio at each end
      3. 8 s chunks, half overlapping; each chunk:
           STFT (2048, hop 441, Hann, centred) -> the values of the 60 overlapping
           mel bands -> network -> a complex mask per value -> masks averaged where
           bands overlap -> applied to the STFT -> inverse STFT
      4. chunks blended with 0.8 s linear fades (none at the track's very start and end)
      5. back to the track's rate and length

    tools/export_roformer_onnx.py mirrors this in NumPy and checks it against
    PyTorch; Tests/SeparationTests.cpp checks this C++ against that reference.
*/
namespace RoformerSeparator
{
    /** The model file in Q Stem's Models folder. */
    juce::String modelFileName();
    bool modelInstalled();

    struct Options
    {
        /** Rest after each chunk, as a fraction of the time it took (gentle GPU). */
        double pauseRatio = 0.0;
        /** After each chunk: (chunks done, total, seconds the network took). */
        std::function<void (int, int, double)> onChunk;
    };

    /** The track's vocals, same rate and length as 'stereo'. */
    juce::Result separateVocals (OnnxEngine& engine, const juce::AudioBuffer<float>& stereo, double sampleRate,
                                 juce::AudioBuffer<float>& vocals,
                                 const std::function<void (float)>& progress = {},
                                 const std::function<bool()>& shouldAbort = {},
                                 const Options& options = {});

    /** Checks a candidate engine (GPU) against a trusted one (CPU) on one chunk
        from the middle of the track: the largest mask difference relative to
        the reference's peak. NaN/inf -> huge. */
    class Probe
    {
    public:
        juce::Result prepare (const OnnxEngine& modelInfoSource, const juce::AudioBuffer<float>& stereo, double sampleRate);
        juce::Result reference (OnnxEngine& trusted);
        juce::Result check (OnnxEngine& candidate, double& relativeError);

    private:
        std::vector<float> bands, refMasks;
        int frames = 0, width = 0;
        bool prepared = false, haveReference = false;
    };

    /** The STFT and inverse STFT exactly as torch.stft / torch.istft with
        center=True, reflect padding, a periodic Hann window and no normalisation. */
    class Stft
    {
    public:
        Stft (int fftSize, int hop);

        int numFrames (int length) const noexcept   { return 1 + length / hop; }
        int numBins() const noexcept                { return fftSize / 2 + 1; }

        /** One channel -> complex values, laid out [frame][bin] (re, im interleaved). */
        void forward (const float* signal, int length, std::vector<float>& spectrum);

        /** [frame][bin] complex values -> hop * (frames - 1) samples (torch.istft, length=None). */
        void inverse (const std::vector<float>& spectrum, int frames, std::vector<float>& output);

    private:
        int fftSize, hop;
        juce::dsp::FFT fft;
        std::vector<float> window, padded, buffer;
        std::vector<double> overlap, envelope;
    };
}
