#pragma once

/*
    Q Stem as an ARA2 plugin (Studio One / Fender Studio Pro "event effect").

    Darel's choice for M4: the clip on the timeline keeps playing its ORIGINAL
    audio; Q Stem reads the whole clip directly (no export, no real-time
    capture), analyses and separates it in its own window, and the stems are
    dragged out onto new tracks.

    So the playback renderer is a clean pass-through of the clip's audio
    (mono <-> stereo handled), and all the real work happens in the editor via
    TrackSession::loadClip().

    Only compiled when the ARA SDK is available (JucePlugin_Enable_ARA).
*/

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>

#if JucePlugin_Enable_ARA

namespace QStemARA
{
    /** Plays each playback region's original audio, sample-accurately. */
    class PlaybackRenderer final : public juce::ARAPlaybackRenderer
    {
    public:
        PlaybackRenderer (ARA::PlugIn::DocumentController*, juce::ReadWriteLock& editLock);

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
        std::map<juce::ARAAudioSource*, std::unique_ptr<juce::AudioFormatReader>> readers;
        double sampleRate = 48000.0;
        int maxBlock = 512, channels = 2;
        juce::AudioBuffer<float> scratch;
    };

    class DocumentController final : public juce::ARADocumentControllerSpecialisation
    {
    public:
        using juce::ARADocumentControllerSpecialisation::ARADocumentControllerSpecialisation;

    protected:
        void willBeginEditing (juce::ARADocument*) override  { editLock.enterWrite(); }
        void didEndEditing (juce::ARADocument*) override     { editLock.exitWrite(); }

        juce::ARAPlaybackRenderer* doCreatePlaybackRenderer() noexcept override;

        // Q Stem keeps no per-clip state in the song (stems are files on disk).
        bool doRestoreObjectsFromStream (juce::ARAInputStream&, const juce::ARARestoreObjectsFilter*) noexcept override  { return true; }
        bool doStoreObjectsToStream (juce::ARAOutputStream&, const juce::ARAStoreObjectsFilter*) noexcept override       { return true; }

    private:
        juce::ReadWriteLock editLock;
    };
}

#endif
