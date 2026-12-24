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

    /** How the network's pieces are run. */
    struct RunOptions
    {
        /** Rest after each piece, as a fraction of the time it took, and at
            least minRestMs (GPU gentle: the card never works long without a break). */
        double restRatio = 0.0;
        double minRestMs = 0.0;
        std::function<bool()> shouldAbort;
        /** After each piece: (piece index, seconds it took). */
        std::function<void (int, double)> onPiece;
    };

    /**
        The vocal network: 14 small ONNX files ("pieces": band split, each
        layer's two transformers, mask estimator) run one after another, each a
        short GPU job. melband_roformer_vocals.onnx is piece 0 and describes the
        model; the others are melband_roformer_vocals.pNN.onnx next to it.
    */
    class Model
    {
    public:
        juce::Result load (const juce::File& runtimeLibrary, const juce::File& firstPiece,
                           const OnnxEngine::Options& options);
        bool isLoaded() const noexcept                  { return ! pieces.empty(); }
        /** True only if every piece runs on the GPU. */
        bool isUsingGpu() const noexcept;
        juce::String getGpuNote() const;
        const OnnxEngine::ModelInfo& getModelInfo() const;
        int numPieces() const noexcept                  { return (int) pieces.size(); }

        /** One chunk's band values [frames, width] -> masks [frames, width]. */
        juce::Result run (const float* bands, int frames, int width, std::vector<float>& masks,
                          const RunOptions& options = {});

    private:
        std::vector<std::unique_ptr<OnnxEngine>> pieces;
        std::vector<float> a, b;
    };

    struct Options
    {
        /** Rest after each piece of the network (see RunOptions). */
        double restRatio = 0.0;
        double minRestMs = 0.0;
        /** After each chunk: (chunks done, total, seconds the network took). */
        std::function<void (int, int, double)> onChunk;
        /** After each piece of the first chunk: (piece, seconds), to log burst lengths. */
        std::function<void (int, double)> onFirstChunkPiece;
    };

    /** The track's vocals, same rate and length as 'stereo'. */
    juce::Result separateVocals (Model& model, const juce::AudioBuffer<float>& stereo, double sampleRate,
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
        juce::Result prepare (const Model& modelInfoSource, const juce::AudioBuffer<float>& stereo, double sampleRate);
        juce::Result reference (Model& trusted, const RunOptions& options = {});
        juce::Result check (Model& candidate, double& relativeError, const RunOptions& options = {});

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
