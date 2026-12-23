#pragma once

/*
    Q Stem as an ARA2 plugin (Studio One / Fender Studio Pro "event effect").

    The clip on the timeline plays its ORIGINAL audio by default; Q Stem reads
    the whole clip directly (no export, no real-time capture), analyses and
    separates it in its own window, and stems can be dragged out onto tracks.

    "Send to clip" (Darel, v0.4.1): after separating, the clip itself can play
    chosen stems instead (e.g. vocals only, or no vocals). That choice lives in
    the document controller's ClipStemsStore, keyed by the clip's ARA audio
    modification, is saved in the song (stem file paths + gains) and rebuilt
    from the stem files when the song is reopened.

    Only compiled when the ARA SDK is available (JucePlugin_Enable_ARA).
*/

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "ClipStems.h"

#if JucePlugin_Enable_ARA

namespace QStemARA
{
    /** Plays each playback region's original audio, sample-accurately. */
    class PlaybackRenderer final : public juce::ARAPlaybackRenderer
    {
    public:
        PlaybackRenderer (ARA::PlugIn::DocumentController*, juce::ReadWriteLock& editLock,
                          std::shared_ptr<ClipStemsStore>);

        void prepareToPlay (double sampleRate, int maximumSamplesPerBlock, int numChannels,
                            juce::AudioProcessor::ProcessingPrecision, AlwaysNonRealtime) override;
        void releaseResources() override;
        bool processBlock (juce::AudioBuffer<float>&, juce::AudioProcessor::Realtime,
                           const juce::AudioPlayHead::PositionInfo&) noexcept override;
        using juce::ARAPlaybackRenderer::processBlock;

        /** Regions whose clip sample rate differs from the song's (not played; the editor says so). */
        std::atomic<int> sampleRateMismatches { 0 };

    private:
        juce::ReadWriteLock& editLock;
        std::shared_ptr<ClipStemsStore> clipStems;
        std::map<juce::ARAAudioSource*, std::unique_ptr<juce::AudioFormatReader>> readers;
        double sampleRate = 48000.0;
        int maxBlock = 512, channels = 2;
        juce::AudioBuffer<float> scratch;
    };

    class DocumentController final : public juce::ARADocumentControllerSpecialisation
    {
    public:
        using juce::ARADocumentControllerSpecialisation::ARADocumentControllerSpecialisation;

        /** What each clip plays when it's not its original audio. */
        ClipStemsStore& getClipStems() noexcept     { return *clipStems; }
        std::shared_ptr<ClipStemsStore> getClipStemsShared() const noexcept   { return clipStems; }

        /** Set (or with null: clear) what a clip plays; tells the DAW to redraw / re-render. */
        void setClipStems (juce::ARAAudioModification*, std::shared_ptr<const ClipStems>);

        static DocumentController* of (ARA::PlugIn::DocumentController* dc)
        {
            return dc != nullptr ? juce::ARADocumentControllerSpecialisation::getSpecialisedDocumentController<DocumentController> (dc)
                                 : nullptr;
        }

    protected:
        void willBeginEditing (juce::ARADocument*) override  { editLock.enterWrite(); }
        void didEndEditing (juce::ARADocument*) override     { editLock.exitWrite(); }

        juce::ARAPlaybackRenderer* doCreatePlaybackRenderer() noexcept override;

        // The song keeps which clips play stems (file paths + gains, not audio).
        bool doRestoreObjectsFromStream (juce::ARAInputStream&, const juce::ARARestoreObjectsFilter*) noexcept override;
        bool doStoreObjectsToStream (juce::ARAOutputStream&, const juce::ARAStoreObjectsFilter*) noexcept override;

    private:
        juce::ReadWriteLock editLock;
        std::shared_ptr<ClipStemsStore> clipStems = std::make_shared<ClipStemsStore>();
    };
}

#endif
