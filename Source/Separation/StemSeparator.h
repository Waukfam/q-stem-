#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include "OnnxEngine.h"
#include <functional>
#include <vector>

/**
    Whole-track stem separation, reproducing Demucs's own pipeline
    (demucs.api.Separator + demucs.apply.apply_model, shifts = 0):

      1. resample to the model's rate (44.1 kHz) if needed
      2. normalise by the mono mix's mean and standard deviation
      3. cut into 7.8 s segments with 25 % overlap; each segment is padded
         with the real neighbouring audio, run through the network, and
         trimmed back
      4. blend overlapping segments with triangular weights
      5. undo the normalisation and resample back to the track's rate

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

    /** progress(0..1) is called from the calling thread after each segment. */
    juce::Result separate (OnnxEngine& engine, const juce::AudioBuffer<float>& stereo, double sampleRate,
                           Stems& result,
                           const std::function<void (float)>& progress = {},
                           const std::function<bool()>& shouldAbort = {});

    /** High-quality resampling, aligned (no delay), to exactly 'outputLength' samples. */
    juce::AudioBuffer<float> resample (const juce::AudioBuffer<float>& input, double fromRate, double toRate, int outputLength);
}
