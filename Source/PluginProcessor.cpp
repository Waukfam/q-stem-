#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
    // Lock-free "store the larger value" for an atomic float. The audio thread
    // must never block, so we use compare-exchange instead of a mutex.
    void atomicStoreMax (std::atomic<float>& target, float value) noexcept
    {
        auto current = target.load (std::memory_order_relaxed);
        while (value > current
               && ! target.compare_exchange_weak (current, value, std::memory_order_relaxed))
        {
            // compare_exchange_weak refreshes 'current' on failure; loop again.
        }
    }

    const juce::Identifier stateTreeType { "QStemState" };
    const juce::Identifier stateVersion  { "stateVersion" };
    constexpr int currentStateVersion = 1;
}

//==============================================================================
QStemProcessor::QStemProcessor()
    : AudioProcessor (BusesProperties()
                        .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                        .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
}

void QStemProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate.store (sampleRate);
    currentBlockSize.store (samplesPerBlock);

    for (auto& peak : peakLevels)
        peak.store (0.0f);

    session.prepareToPlay (sampleRate, samplesPerBlock);

   #if JucePlugin_Enable_ARA
    prepareToPlayForARA (sampleRate, samplesPerBlock, getMainBusNumOutputChannels(), getProcessingPrecision());
   #endif
}

void QStemProcessor::releaseResources()
{
    session.releaseResources();
   #if JucePlugin_Enable_ARA
    releaseResourcesForARA();
   #endif
}

double QStemProcessor::getTailLengthSeconds() const
{
   #if JucePlugin_Enable_ARA
    double tail = 0.0;
    if (getTailLengthSecondsForARA (tail))
        return tail;
   #endif
    return 0.0;
}

bool QStemProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    // Mono or stereo, and the output must match the input (pass-through).
    const auto& out = layouts.getMainOutputChannelSet();

    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;

    return out == layouts.getMainInputChannelSet();
}

void QStemProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    callbackCount.fetch_add (1, std::memory_order_relaxed);

    const auto numInputs  = getTotalNumInputChannels();
    const auto numOutputs = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    // Silence any output channels that have no matching input, so we never
    // pass stale memory to the host.
    for (auto ch = numInputs; ch < numOutputs; ++ch)
        buffer.clear (ch, 0, numSamples);

   #if JucePlugin_Enable_ARA
    // On a clip (ARA): the clip's original audio, straight from the DAW's file.
    if (isBoundToARA())
        processBlockForARA (buffer, isRealtime(), getPlayHead());
   #endif

    // While the loaded track is previewing it replaces the incoming audio;
    // otherwise audio passes through untouched.
    session.renderPreview (buffer);

    const auto channelsToMeter = juce::jmin (numInputs, maxMeterChannels);

    for (auto ch = 0; ch < channelsToMeter; ++ch)
        atomicStoreMax (peakLevels[(size_t) ch], buffer.getMagnitude (ch, 0, numSamples));

    // A mono track still lights both meters, which reads more naturally.
    if (channelsToMeter == 1)
        atomicStoreMax (peakLevels[1], peakLevels[0].load (std::memory_order_relaxed));
}

float QStemProcessor::takePeakLevel (int channel) noexcept
{
    if (! juce::isPositiveAndBelow (channel, maxMeterChannels))
        return 0.0f;

    return peakLevels[(size_t) channel].exchange (0.0f, std::memory_order_relaxed);
}

//==============================================================================
juce::AudioProcessorEditor* QStemProcessor::createEditor()
{
    return new QStemEditor (*this);
}

//==============================================================================
void QStemProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    // Versioned, so projects saved with this build open cleanly in later ones.
    juce::ValueTree state { stateTreeType };
    state.setProperty (stateVersion, currentStateVersion, nullptr);
    state.appendChild (session.saveState(), nullptr);

    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void QStemProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    // Validate before trusting anything the host hands us.
    if (data == nullptr || sizeInBytes <= 0)
        return;

    if (auto xml = getXmlFromBinary (data, sizeInBytes))
    {
        const auto state = juce::ValueTree::fromXml (*xml);

        if (! state.hasType (stateTreeType))
            return;

        // Future versions will migrate older state here.
        for (const auto& child : state)
            session.restoreState (child);
    }
}

//==============================================================================
// JUCE uses this to create new instances of the plugin.
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new QStemProcessor();
}
