#include "TrackAnalyzer.h"

juce::AudioBuffer<float> TrackAnalyzer::mixToMono (const juce::AudioBuffer<float>& source)
{
    const auto numChannels = source.getNumChannels();
    const auto numSamples  = source.getNumSamples();

    juce::AudioBuffer<float> mono (1, numSamples);
    mono.clear();

    if (numChannels == 0)
        return mono;

    const auto gain = 1.0f / (float) numChannels;
    for (int ch = 0; ch < numChannels; ++ch)
        mono.addFrom (0, 0, source, ch, 0, numSamples, gain);

    return mono;
}

TrackAnalyzer::Result TrackAnalyzer::analyse (const juce::AudioBuffer<float>& mono, double sampleRate,
                                              const std::function<bool()>& shouldAbort)
{
    Result result;

    if (mono.getNumChannels() < 1 || mono.getNumSamples() == 0)
        return result;

    const auto* samples = mono.getReadPointer (0);
    const auto numSamples = mono.getNumSamples();

    result.tempo = TempoDetector::analyse (samples, numSamples, sampleRate, shouldAbort);

    if (shouldAbort && shouldAbort())
        return {};

    result.key = KeyDetector::analyse (samples, numSamples, sampleRate,
                                       KeyDetector::Profile::krumhansl, shouldAbort);
    return result;
}
