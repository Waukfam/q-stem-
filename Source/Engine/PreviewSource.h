#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <array>
#include <atomic>
#include <memory>
#include <vector>

/**
    What the Play button plays: the original track, or a mix of its stems.

    While no stem is muted or soloed you hear the original file, untouched.
    As soon as one is, playback switches to the sum of the audible stems.
    Every gain change (mute, solo, switching between original and stems) is
    ramped over one audio block, so clicking buttons during playback never
    clicks in the speakers.

    Threading: setStems() and setAudible() are for the message thread;
    everything else is called by the AudioTransportSource on the audio
    thread. The audio thread never waits on a lock for long: the only lock
    guards a pointer swap.
*/
class PreviewSource final : public juce::PositionableAudioSource
{
public:
    static constexpr int maxStems = 8;
    using StemAudio = std::vector<juce::AudioBuffer<float>>;

    explicit PreviewSource (std::shared_ptr<const juce::AudioBuffer<float>> mix);

    /** Stems must be the same length as the mix. nullptr removes them. */
    void setStems (std::shared_ptr<const StemAudio> stems);

    /** mixAudible: play the original. stemAudible[i]: include stem i (at unity). */
    void setAudible (bool mixAudible, const std::array<bool, maxStems>& stemAudible);

    /** mixAudible: play the original. stemGains[i]: linear gain of stem i in
        the stem mix (0 = silent). meterGains[i]: the gain the stem's meter
        shows it at, so the meters read the stems even while the untouched
        original plays. */
    void setGains (bool mixAudible, const std::array<float, maxStems>& stemGains,
                   const std::array<float, maxStems>& meterGains);

    /** Peak of stem i since the last call (linear, after its meter gain). Any thread. */
    float takeStemPeak (int index) noexcept;

    //==========================================================================
    void prepareToPlay (int, double) override {}
    void releaseResources() override {}
    void getNextAudioBlock (const juce::AudioSourceChannelInfo&) override;

    void setNextReadPosition (juce::int64 newPosition) override   { position = newPosition; }
    juce::int64 getNextReadPosition() const override              { return position; }
    juce::int64 getTotalLength() const override                   { return mix->getNumSamples(); }
    bool isLooping() const override                               { return false; }
    void setLooping (bool) override                               {}

private:
    std::shared_ptr<const juce::AudioBuffer<float>> mix;

    juce::SpinLock stemsLock;
    std::shared_ptr<const StemAudio> stems;

    std::atomic<bool> mixTarget { true };
    std::array<std::atomic<float>, maxStems> stemTargets {};
    std::array<std::atomic<float>, maxStems> meterTargets {};
    std::array<std::atomic<float>, maxStems> stemPeaks {};

    // Audio thread only: the gains reached at the end of the previous block.
    float mixGain = 1.0f;
    std::array<float, maxStems> stemGains {};

    std::atomic<juce::int64> position { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PreviewSource)
};
