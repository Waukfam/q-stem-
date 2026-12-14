#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>

/**
    QStemProcessor
    --------------
    Milestone 0: a clean pass-through processor. Audio goes in and comes out
    untouched; the only work done on the audio thread is measuring peak levels
    so the editor can prove that audio is actually flowing through the plugin.

    Later milestones add offline analysis (BPM/key) and stem separation. Those
    run on background threads, never on the audio thread, so playback in the
    DAW stays glitch-free.
*/
class QStemProcessor final : public juce::AudioProcessor
{
public:
    QStemProcessor();
    ~QStemProcessor() override = default;

    //==========================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    //==========================================================================
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override                    { return true; }

    //==========================================================================
    const juce::String getName() const override        { return JucePlugin_Name; }
    bool acceptsMidi() const override                  { return false; }
    bool producesMidi() const override                 { return false; }
    bool isMidiEffect() const override                 { return false; }
    double getTailLengthSeconds() const override       { return 0.0; }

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

    /** Live audio settings, published for display in the UI. */
    double getCurrentSampleRate() const noexcept  { return currentSampleRate.load(); }
    int    getCurrentBlockSize()  const noexcept  { return currentBlockSize.load(); }

    static constexpr int maxMeterChannels = 2;

private:
    std::array<std::atomic<float>, maxMeterChannels> peakLevels {};
    std::atomic<double> currentSampleRate { 0.0 };
    std::atomic<int>    currentBlockSize  { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (QStemProcessor)
};
