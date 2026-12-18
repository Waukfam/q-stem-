#include "QStemARA.h"
#include "Separation/SeparationSafety.h"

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

    PlaybackRenderer::PlaybackRenderer (ARA::PlugIn::DocumentController* dc, juce::ReadWriteLock& lock,
                                        std::shared_ptr<ClipStemsStore> store)
        : juce::ARAPlaybackRenderer (dc), editLock (lock), clipStems (std::move (store))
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

            auto* modification = region->getAudioModification();
            auto* source = modification->getAudioSource();
            const auto count = (int) render.getLength();
            const auto at = (int) (render.getStart() - block.getStart());

            // "Send to clip": the chosen stems instead of the original, where Q Stem has them.
            const auto stems = clipStems != nullptr ? clipStems->find (modification->getPersistentID()) : nullptr;
            auto stemsPart = juce::Range<juce::int64>();
            if (stems != nullptr && juce::approximatelyEqual (stems->sampleRate, sampleRate))
            {
                stemsPart = stems->render (render.getStart() + offset, count, buffer, at);
                if (stemsPart.getLength() == count)
                    continue;   // all of this block came from the stems
            }

            const auto it = readers.find (source);
            if (it == readers.end() || ! juce::approximatelyEqual (source->getSampleRate(), sampleRate))
            {
                ok = false;   // not prepared, or a different sample rate (shown in the editor)
                continue;
            }

            auto* reader = it->second.get();
            if (auto* buffering = dynamic_cast<juce::BufferingAudioReader*> (reader))
                buffering->setReadTimeout (realtime == juce::AudioProcessor::Realtime::no ? 100 : 0);

            const auto sourceChannels = juce::jlimit (1, 2, (int) source->getChannelCount());

            scratch.clear (0, at, count);
            if (scratch.getNumChannels() > 1)
                scratch.clear (1, at, count);
            if (! reader->read (&scratch, at, count, render.getStart() + offset, true, sourceChannels > 1))
            {
                ok = false;
                continue;
            }

            // Where the stems played (block partly outside them), don't add the original too.
            if (! stemsPart.isEmpty())
            {
                const auto skipAt = at + (int) (stemsPart.getStart() - (render.getStart() + offset));
                for (int ch = 0; ch < scratch.getNumChannels(); ++ch)
                    scratch.clear (ch, skipAt, (int) stemsPart.getLength());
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
        return new PlaybackRenderer (getDocumentController(), editLock, clipStems);
    }

    void DocumentController::setClipStems (juce::ARAAudioModification* modification, std::shared_ptr<const ClipStems> stems)
    {
        if (modification == nullptr)
            return;
        const auto id = juce::String::fromUTF8 (modification->getPersistentID().c_str());
        if (stems != nullptr)
        {
            juce::StringArray gains;
            for (auto g : stems->gains)
                gains.add (juce::String (g, 3));
            SeparationSafety::clipLog ("Send to clip " + id + ": " + stems->label + ", gains " + gains.joinIntoString (" ")
                                       + ", start " + juce::String (stems->start) + ", files: " + stems->files.joinIntoString (" | "));
            clipStems->set (modification->getPersistentID(), std::move (stems));
        }
        else
        {
            SeparationSafety::clipLog ("Send to clip " + id + ": original audio");
            clipStems->remove (modification->getPersistentID());
        }

        // The clip's sound changed: the DAW should re-render / refresh anything it caches.
        modification->notifyContentChanged (juce::ARAContentUpdateScopes::samplesAreAffected(), true);
    }

    bool DocumentController::doStoreObjectsToStream (juce::ARAOutputStream& output, const juce::ARAStoreObjectsFilter* filter) noexcept
    {
        std::vector<std::string> ids;
        if (filter != nullptr)
            for (const auto* modification : filter->getAudioModificationsToStore<juce::ARAAudioModification>())
                ids.push_back (modification->getPersistentID());

        juce::MemoryOutputStream archive;
        clipStems->write (archive, filter != nullptr ? &ids : nullptr);
        SeparationSafety::clipLog ("Song saved (" + juce::String (filter != nullptr ? (int) ids.size() : -1) + " clips asked for"
                                   + (filter == nullptr ? ", all" : "") + "). Q Stem clips now: "
                                   + (clipStems->describe().isEmpty() ? juce::String ("none") : clipStems->describe().joinIntoString ("; "))
                                   + ". Archive " + juce::String ((int) archive.getDataSize()) + " bytes.");
        return output.write (archive.getData(), archive.getDataSize());
    }

    bool DocumentController::doRestoreObjectsFromStream (juce::ARAInputStream& input, const juce::ARARestoreObjectsFilter* filter) noexcept
    {
        std::vector<ClipStemsStore::Archived> entries;
        if (! ClipStemsStore::read (input, entries))
        {
            SeparationSafety::clipLog ("Song opened: Q Stem's saved data couldn't be read");
            return false;
        }
        SeparationSafety::clipLog ("Song opened: " + juce::String ((int) entries.size()) + " Q Stem clip(s) in the song");

        for (auto& entry : entries)
        {
            // The archived clip may come back under a new ID (e.g. imported into another song).
            juce::ARAAudioModification* modification = nullptr;
            if (filter != nullptr)
                modification = filter->getAudioModificationToRestoreStateWithID<juce::ARAAudioModification> (entry.modificationID.c_str());
            else
                for (auto* source : getDocument()->getAudioSources())
                    for (auto* m : source->getAudioModifications())
                        if (m->getPersistentID() == entry.modificationID)
                            modification = m;
            if (modification == nullptr)
            {
                SeparationSafety::clipLog ("  " + juce::String::fromUTF8 (entry.modificationID.c_str()) + " (" + entry.label + "): clip not in the song any more");
                continue;
            }

            // The stems themselves come back from their files, in the background.
            const auto id = modification->getPersistentID();
            entry.modificationID = id;
            std::weak_ptr<ClipStemsStore> weakStore = clipStems;
            juce::Thread::launch ([entry, weakStore]
            {
                auto restored = std::make_shared<ClipStems>();
                const auto result = ClipStemsStore::load (entry, *restored);
                juce::MessageManager::callAsync ([entry, weakStore, restored, result]
                {
                    const auto id = juce::String::fromUTF8 (entry.modificationID.c_str());
                    if (auto store = weakStore.lock())
                    {
                        if (result.wasOk())
                        {
                            store->set (entry.modificationID, restored);
                            SeparationSafety::clipLog ("  " + id + ": restored \"" + entry.label + "\" from " + juce::String (entry.files.size()) + " stem files");
                        }
                        else
                        {
                            store->noteRestoreFailure (entry.modificationID, entry.label, result.getErrorMessage());
                            SeparationSafety::clipLog ("  " + id + ": NOT restored (" + result.getErrorMessage() + "): the clip plays its original");
                        }
                    }
                });
            });
        }
        return ! input.failed();
    }
}

const ARA::ARAFactory* JUCE_CALLTYPE createARAFactory()
{
    return juce::ARADocumentControllerSpecialisation::createARAFactory<QStemARA::DocumentController>();
}

#endif
