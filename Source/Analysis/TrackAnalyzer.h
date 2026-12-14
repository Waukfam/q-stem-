#pragma once

#include "KeyDetector.h"
#include "TempoDetector.h"
#include <juce_audio_basics/juce_audio_basics.h>

/**
    Runs every whole-track analysis on decoded audio. Pure functions with no
    UI or threading, so they're easy to test and reuse from the plugin, the
    standalone app and the batch comparison tool.
*/
namespace TrackAnalyzer
{
    struct Result
    {
        TempoDetector::Result tempo;
        KeyDetector::Result   key;
    };

    /** Average all channels into one. */
    juce::AudioBuffer<float> mixToMono (const juce::AudioBuffer<float>& source);

    Result analyse (const juce::AudioBuffer<float>& mono, double sampleRate,
                    const std::function<bool()>& shouldAbort = {});
}
