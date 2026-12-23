#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include "OnnxEngine.h"
#include <functional>
#include <vector>

/**
    Whole-track stem separation, reproducing Demucs's own pipeline
    (demucs.api.Separator + demucs.apply.apply_model):

      1. resample to the model's rate (44.1 kHz) if needed
      2. normalise by the mono mix's mean and standard deviation
      3. cut into 7.8 s segments with 25 % overlap; each segment is padded
         with the real neighbouring audio, run through the network, and
         trimmed back
      4. blend overlapping segments with triangular weights
      5. High quality only: repeat 3-4 on copies of the track shifted by a
         fraction of a second, and average them ("shifts"), which smooths
         out the model's grainy artefacts
      6. undo the normalisation and resample back to the track's rate

    Stems come back sample-aligned with the original and exactly as long, so
    they line up when dropped into a DAW next to the original track.
*/
namespace StemSeparator
{
    struct Stems
    {
        juce::StringArray names;                      // drums, bass, other, vocals
        std::vector<juce::AudioBuffer<float>> audio;  // stereo, same length and rate as the input
        double sampleRate = 0.0;
        double processingSeconds = 0.0;
        int    segments = 0;
        juce::String device;
    };

    /** Quick / Standard / High run the standard HTDemucs model. Fine-tuned
        runs HTDemucs-FT: four specialist models, one per stem (each run
        separately, keeping only its own stem), cleaner but ~4x the work.
        Best takes the vocals from the Mel-Band RoFormer vocal model
        (RoformerSeparator) and runs the drums, bass and other specialists on
        what's left (the track minus those vocals). */
    enum class Quality { quick, standard, high, fineTuned, best };

    /** The four HTDemucs-FT specialist model files, in Demucs source order. */
    juce::StringArray fineTunedModelFiles();
    bool fineTunedModelsInstalled();

    struct Options
    {
        double overlap = 0.25;    // Demucs default; 0.1 = Quick
        int    shifts  = 0;       // passes to average; 0 = one pass (Demucs default)
        /** Rest after each segment, as a fraction of the time the segment
            took (gentle GPU mode: lowers the average power draw). */
        double pauseRatio = 0.0;
        /** Only compute this source (index into the model's sources); -1 = all.
            Used for specialist models, which are only trusted for one stem.
            The result then holds just that stem. */
        int onlySource = -1;
        /** Threads for the spectrogram work around the model (0 = all cores,
            max 8). It's separate from the model's own threads, and runs
            between model runs, never at the same time. */
        int helperThreads = 0;
        /** After each segment: (segments done, total, seconds it took).
            Called on the separating thread. */
        std::function<void (int, int, double)> onSegment;

        static Options forQuality (Quality);
    };

    /** Checks engines against a reference on one segment from the middle of
        the track: prepare() once, reference() with the trusted engine (CPU),
        then check() any number of candidates (GPU settings). */
    class Probe
    {
    public:
        juce::Result prepare (const OnnxEngine& modelInfoSource, const juce::AudioBuffer<float>& stereo, double sampleRate);
        juce::Result reference (OnnxEngine& trusted);
        /** Largest difference relative to the reference's peak. NaN/inf -> huge. */
        juce::Result check (OnnxEngine& candidate, double& relativeError);

        /** The prepared model inputs (for diagnosis tools). */
        const std::vector<float>& mixInput() const noexcept   { return segmentMix; }
        const std::vector<float>& magInput() const noexcept   { return mag; }

    private:
        std::vector<float> segmentMix, mag, refSpec, refTime;
        bool prepared = false, haveReference = false;
    };

    /** Runs one segment from the middle of the track through both engines
        (e.g. GPU and CPU) and reports the largest difference relative to
        'a''s peak output. Used to check a GPU's results are trustworthy. */
    juce::Result compareEngines (OnnxEngine& a, OnnxEngine& b, const juce::AudioBuffer<float>& stereo,
                                 double sampleRate, double& relativeError);

    /** progress(0..1) is called from the calling thread after each segment. */
    juce::Result separate (OnnxEngine& engine, const juce::AudioBuffer<float>& stereo, double sampleRate,
                           Stems& result,
                           const std::function<void (float)>& progress = {},
                           const std::function<bool()>& shouldAbort = {},
                           const Options& options = {});

    /** High-quality resampling, aligned (no delay), to exactly 'outputLength' samples. */
    juce::AudioBuffer<float> resample (const juce::AudioBuffer<float>& input, double fromRate, double toRate, int outputLength);
}
