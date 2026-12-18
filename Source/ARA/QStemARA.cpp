#include "QStemARA.h"

#if JucePlugin_Enable_ARA

namespace QStemARA
{
    namespace
    {
        /** One shared, high-priority thread that reads clip audio ahead of playback. */
        struct ReadThread final : public juce::TimeSliceThread
        {
            ReadThread() : juce::TimeSliceThread ("Q Stem ARA clip reader") { startThread (Priority::high); }
        };
    }

    PlaybackRenderer::PlaybackRenderer (ARA::PlugIn::DocumentController* dc, juce::ReadWriteLock& lock)
        : juce::ARAPlaybackRenderer (dc), editLock (lock)
    {
    }

    void PlaybackRenderer::prepareToPlay (double newSampleRate, int maximumSamplesPerBlock, int numChannels,
                                          juce::AudioProcessor::ProcessingPrecision, AlwaysNonRealtime alwaysNonRealtime)
    {
        sampleRate = newSampleRate;
        maxBlock = maximumSamplesPerBlock;
        channels = numChannels;
        scratch.setSize (2, maximumSamplesPerBlock);
        readers.clear();
        sampleRateMismatches = 0;

        static juce::SharedResourcePointer<ReadThread> thread;
        const auto buffered = alwaysNonRealtime == AlwaysNonRealtime::no;

        for (auto* region : getPlaybackRegions())
        {
            auto* source = region->getAudioModification()->getAudioSource();
            if (readers.count (source) != 0)
                continue;

            if (! juce::approximatelyEqual (source->getSampleRate(), sampleRate))
                ++sampleRateMismatches;

            auto reader = std::make_unique<juce::ARAAudioSourceReader> (source);
            if (buffered)
            {
                const auto readAhead = juce::jmax (4 * maxBlock, juce::roundToInt (2.0 * sampleRate));
                readers.emplace (source, std::make_unique<juce::BufferingAudioReader> (reader.release(), *thread, readAhead));
            }
            else
            {
                readers.emplace (source, std::move (reader));
            }
        }
    }

    void PlaybackRenderer::releaseResources()
    {
        readers.clear();
    }

    bool PlaybackRenderer::processBlock (juce::AudioBuffer<float>& buffer, juce::AudioProcessor::Realtime realtime,
                                         const juce::AudioPlayHead::PositionInfo& position) noexcept
    {
        const juce::ScopedTryReadLock lock (editLock);
        const auto numSamples = buffer.getNumSamples();
        buffer.clear();

        // The host is editing the document: output silence this block.
        if (! lock.isLocked() || ! position.getIsPlaying() || numSamples > maxBlock)
            return true;

        const auto now = position.getTimeInSamples().orFallback (0);
        const auto block = juce::Range<juce::int64>::withStartAndLength (now, numSamples);
        auto ok = true;

        for (auto* region : getPlaybackRegions())
        {
            const auto songRange = region->getSampleRange (sampleRate, juce::ARAPlaybackRegion::IncludeHeadAndTail::no);
            auto render = block.getIntersectionWith (songRange);
            if (render.isEmpty())
                continue;

            // No time-stretching: modification samples map 1:1 onto song samples.
            const juce::Range<juce::int64> modRange { region->getStartInAudioModificationSamples(),
                                                     region->getEndInAudioModificationSamples() };
            const auto offset = modRange.getStart() - songRange.getStart();
            render = render.getIntersectionWith (modRange.movedToStartAt (songRange.getStart()));
            if (render.isEmpty())
                continue;

            auto* source = region->getAudioModification()->getAudioSource();
            const auto it = readers.find (source);
            if (it == readers.end() || ! juce::approximatelyEqual (source->getSampleRate(), sampleRate))
            {
                ok = false;   // not prepared, or a different sample rate (shown in the editor)
                continue;
            }

            auto* reader = it->second.get();
            if (auto* buffering = dynamic_cast<juce::BufferingAudioReader*> (reader))
                buffering->setReadTimeout (realtime == juce::AudioProcessor::Realtime::no ? 100 : 0);

            const auto count = (int) render.getLength();
            const auto at = (int) (render.getStart() - block.getStart());
            const auto sourceChannels = juce::jlimit (1, 2, (int) source->getChannelCount());

            scratch.clear (0, at, count);
            if (scratch.getNumChannels() > 1)
                scratch.clear (1, at, count);
            if (! reader->read (&scratch, at, count, render.getStart() + offset, true, sourceChannels > 1))
            {
                ok = false;
                continue;
            }

            // Mono clip on a stereo track: both sides. Stereo clip on a mono track: the sum.
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            {
                if (buffer.getNumChannels() == 1 && sourceChannels == 2)
                {
                    buffer.addFrom (0, at, scratch, 0, at, count, 0.5f);
                    buffer.addFrom (0, at, scratch, 1, at, count, 0.5f);
                }
                else
                {
                    buffer.addFrom (ch, at, scratch, sourceChannels == 1 ? 0 : juce::jmin (ch, 1), at, count);
                }
            }
        }

        return ok;
    }

    juce::ARAPlaybackRenderer* DocumentController::doCreatePlaybackRenderer() noexcept
    {
        return new PlaybackRenderer (getDocumentController(), editLock);
    }
}

const ARA::ARAFactory* JUCE_CALLTYPE createARAFactory()
{
    return juce::ARADocumentControllerSpecialisation::createARAFactory<QStemARA::DocumentController>();
}

#endif
