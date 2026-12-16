#include "PreviewSource.h"

PreviewSource::PreviewSource (std::shared_ptr<const juce::AudioBuffer<float>> m)
    : mix (std::move (m))
{
    jassert (mix != nullptr);
    for (auto& t : stemTargets)
        t = false;
    stemGains.fill (0.0f);
}

void PreviewSource::setStems (std::shared_ptr<const StemAudio> newStems)
{
    jassert (newStems == nullptr || newStems->empty()
             || (*newStems)[0].getNumSamples() == mix->getNumSamples());

    // The old stems are released here, on the message thread, never on the
    // audio thread (the swap hands the old pointer back to this function).
    {
        const juce::SpinLock::ScopedLockType lock (stemsLock);
        std::swap (stems, newStems);
    }
}

void PreviewSource::setAudible (bool mixAudible, const std::array<bool, maxStems>& stemAudible)
{
    mixTarget = mixAudible;
    for (size_t i = 0; i < (size_t) maxStems; ++i)
        stemTargets[i] = stemAudible[i];
}

void PreviewSource::getNextAudioBlock (const juce::AudioSourceChannelInfo& info)
{
    info.clearActiveBufferRegion();

    // Take a reference to the stems without holding the lock while mixing.
    // If the message thread is swapping them right now, skip the stems for
    // this one block rather than wait.
    std::shared_ptr<const StemAudio> currentStems;
    {
        const juce::SpinLock::ScopedTryLockType lock (stemsLock);
        if (lock.isLocked())
            currentStems = stems;
    }

    const auto start  = position.load();
    const auto total  = (juce::int64) mix->getNumSamples();
    const auto count  = (int) juce::jlimit ((juce::int64) 0, (juce::int64) info.numSamples, total - start);
    const auto outChannels = info.buffer->getNumChannels();

    auto addSource = [&] (const juce::AudioBuffer<float>& source, float& gain, float target)
    {
        if (count > 0 && (gain > 0.0f || target > 0.0f))
        {
            for (int ch = 0; ch < outChannels; ++ch)
            {
                const auto srcCh = juce::jmin (ch, source.getNumChannels() - 1);
                info.buffer->addFromWithRamp (ch, info.startSample, source.getReadPointer (srcCh, (int) start),
                                              count, gain, target);
            }
        }
        gain = target;
    };

    addSource (*mix, mixGain, mixTarget.load() ? 1.0f : 0.0f);

    if (currentStems != nullptr)
    {
        const auto numStems = juce::jmin ((int) currentStems->size(), maxStems);
        for (int i = 0; i < numStems; ++i)
            addSource ((*currentStems)[(size_t) i], stemGains[(size_t) i], stemTargets[(size_t) i].load() ? 1.0f : 0.0f);
    }

    // currentStems is only this block's extra reference: TrackSession keeps
    // its own reference for as long as the stems are attached, and removes
    // the whole source from the transport before dropping them, so memory is
    // never freed on the audio thread.
    position = start + info.numSamples;
}
