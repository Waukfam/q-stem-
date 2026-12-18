#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "Engine/TrackSession.h"
#include "Engine/SeparationQueue.h"
#include <array>
#include <atomic>

/**
    QStemProcessor
    --------------
    Audio passes through untouched unless the loaded track's preview is
    playing, in which case the preview replaces it. Peak levels are measured
    for the meters.

    All heavy work (decoding, BPM/key analysis, later stem separation) runs on
    background threads inside TrackSession, never on the audio thread, so
    playback in the DAW stays glitch-free.
*/
class QStemProcessor final : public juce::AudioProcessor
                           #if JucePlugin_Enable_ARA
                            , public juce::AudioProcessorARAExtension
                           #endif
{
public:
    QStemProcessor();
    ~QStemProcessor() override = default;

    //==========================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    //==========================================================================
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override                    { return true; }

   #if JucePlugin_Enable_ARA
    juce::AudioProcessorARAExtension* getARAClientExtensions() override { return this; }
   #endif

    /** True when this instance sits on a clip in the DAW (ARA), not on a track insert. */
    bool isOnClip() const noexcept
    {
       #if JucePlugin_Enable_ARA
        return isBoundToARA();
       #else
        return false;
       #endif
    }

    //==========================================================================
    const juce::String getName() const override        { return JucePlugin_Name; }
    bool acceptsMidi() const override                  { return false; }
    bool producesMidi() const override                 { return false; }
    bool isMidiEffect() const override                 { return false; }
    double getTailLengthSeconds() const override;

    int getNumPrograms() override                      { return 1; }
    int getCurrentProgram() override                   { return 0; }
    void setCurrentProgram (int) override              {}
    const juce::String getProgramName (int) override   { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    //==========================================================================
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    //==========================================================================
    /** Peak level (linear gain, 0..1+) seen on a channel since the last call.
        Called from the UI thread; reading resets the peak so each UI frame
        shows the loudest sample of the blocks it missed. */
    float takePeakLevel (int channel) noexcept;

    /** Audio callbacks so far: if it stops counting while playing, the audio
        device (or host) isn't running. */
    juce::uint32 getCallbackCount() const noexcept { return callbackCount.load (std::memory_order_relaxed); }

    /** Live audio settings, published for display in the UI. */
    double getCurrentSampleRate() const noexcept  { return currentSampleRate.load(); }
    int    getCurrentBlockSize()  const noexcept  { return currentBlockSize.load(); }

    static constexpr int maxMeterChannels = 2;

    /** The loaded track, its analysis and preview playback. */
    TrackSession& getSession() noexcept     { return session; }
    /** Batch separation of many tracks (used by the standalone app). */
    SeparationQueue& getQueue() noexcept    { return queue; }

private:
    TrackSession session;
    SeparationQueue queue { session };

    std::array<std::atomic<float>, maxMeterChannels> peakLevels {};
    std::atomic<juce::uint32> callbackCount { 0 };
    std::atomic<double> currentSampleRate { 0.0 };
    std::atomic<int>    currentBlockSize  { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (QStemProcessor)
};
