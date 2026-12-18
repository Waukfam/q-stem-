#include "PreviewSource.h"

PreviewSource::PreviewSource (std::shared_ptr<const juce::AudioBuffer<float>> m)
    : mix (std::move (m))
{
    jassert (mix != nullptr);
    for (auto& t : stemTargets)
        t = 0.0f;
    for (auto& t : meterTargets)
        t = 1.0f;
    for (auto& p : stemPeaks)
        p = 0.0f;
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
    std::array<float, maxStems> gains {}, meters {};
    for (size_t i = 0; i < (size_t) maxStems; ++i)
    {
        gains[i] = stemAudible[i] ? 1.0f : 0.0f;
        meters[i] = mixAudible ? 1.0f : gains[i];
    }
    setGains (mixAudible, gains, meters);
}

void PreviewSource::setGains (bool mixAudible, const std::array<float, maxStems>& gains,
                              const std::array<float, maxStems>& meters)
{
    mixTarget = mixAudible;
    for (size_t i = 0; i < (size_t) maxStems; ++i)
    {
        stemTargets[i] = juce::jmax (0.0f, gains[i]);
        meterTargets[i] = juce::jmax (0.0f, meters[i]);
    }
}

float PreviewSource::takeStemPeak (int index) noexcept
{
    if (! juce::isPositiveAndBelow (index, maxStems))
        return 0.0f;
    return stemPeaks[(size_t) index].exchange (0.0f);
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
        {
            const auto& stem = (*currentStems)[(size_t) i];
            addSource (stem, stemGains[(size_t) i], stemTargets[(size_t) i].load());

            // Meter: this block's peak of the stem at its meter gain.
            if (count > 0)
            {
                float peak = 0.0f;
                for (int ch = 0; ch < stem.getNumChannels(); ++ch)
                    peak = juce::jmax (peak, stem.getMagnitude (ch, (int) start, count));
                peak *= meterTargets[(size_t) i].load();
                auto& slot = stemPeaks[(size_t) i];
                auto previous = slot.load();
                while (peak > previous && ! slot.compare_exchange_weak (previous, peak)) {}
            }
        }
    }

    // currentStems is only this block's extra reference: TrackSession keeps
    // its own reference for as long as the stems are attached, and removes
    // the whole source from the transport before dropping them, so memory is
    // never freed on the audio thread.
    position = start + info.numSamples;
}
