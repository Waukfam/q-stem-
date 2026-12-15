#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include "Analysis/TrackAnalyzer.h"
#include "IO/AudioFileLoader.h"
#include "IO/TagIO.h"
#include "Engine/BatchCompare.h"

/**
    TrackSession
    ------------
    Everything about "the track currently loaded in Q Stem": decoding,
    analysis, tag reading/writing and preview playback. It lives inside the
    processor (not the editor), so closing and reopening the plugin window,
    or reopening a Studio Pro project, keeps the loaded track.

    Threading
      - Public methods are for the message (UI) thread, except
        renderPreview() and prepare/release, which the audio thread calls.
      - Decoding and analysis run on a background thread; results are handed
        back to the message thread and announced with sendChangeMessage().
      - A generation counter discards results from a load that was replaced
        by a newer one (e.g. the user dropped a second file quickly).
*/
class TrackSession final : public juce::ChangeBroadcaster
{
public:
    enum class Stage { empty, loading, analysing, ready, failed };

    /** A downsampled min/max picture of the waveform, for drawing. */
    struct Overview
    {
        std::vector<float> minValues, maxValues;   // per bucket, -1..1
    };

    struct State
    {
        Stage        stage = Stage::empty;
        juce::File   file;
        juce::String error;

        // Decoded audio facts
        double       sampleRate = 0.0;
        double       lengthSeconds = 0.0;
        int          sourceChannels = 0;
        int          bitsPerSample = 0;
        juce::String formatName;
        double       skippedSeconds = 0.0;   // damaged audio replaced by silence
        bool         truncated = false;      // file ended earlier than its header said
        std::shared_ptr<const Overview> overview;

        // Analysis
        TrackAnalyzer::Result analysis;
        TagIO::Tags           fileTags;
        double                bpmMultiplier = 1.0;   // 0.5, 1 or 2 (half/double-time)
    };

    TrackSession();
    ~TrackSession() override;

    //==========================================================================
    void loadFile (const juce::File&);
    void clear();
    const State& getState() const noexcept           { return state; }

    /** The BPM shown and written: detected BPM x half/double multiplier. */
    double getDisplayBpm() const noexcept;
    void   setBpmMultiplier (double multiplier);

    TagIO::KeyNotation getKeyNotation() const noexcept   { return keyNotation; }
    void setKeyNotation (TagIO::KeyNotation);

    /** Writes the displayed BPM + detected key into the file's tags. */
    juce::Result writeTagsToFile();

    //==========================================================================
    // Preview playback
    void prepareToPlay (double sampleRate, int blockSize);
    void releaseResources();

    /** Audio thread. If the preview is playing, replaces the buffer's
        contents with the track and returns true. */
    bool renderPreview (juce::AudioBuffer<float>& buffer);

    /** Preview volume in dB (minVolumeDb means silent). Saved in the project. */
    void   setPreviewVolumeDb (double db);
    double getPreviewVolumeDb() const noexcept       { return previewVolumeDb; }
    static constexpr double minVolumeDb = -60.0;
    static constexpr double maxVolumeDb = 6.0;

    void   setPlaying (bool shouldPlay);
    bool   isPlaying() const                         { return transport.isPlaying(); }
    double getPositionSeconds() const                { return transport.getCurrentPosition(); }
    void   setPositionSeconds (double seconds);

    //==========================================================================
    BatchCompare& getBatchCompare() noexcept         { return batch; }

    //==========================================================================
    // Persistence (saved inside the DAW project). saveState() is safe to call
    // from any thread: some hosts save projects from a background thread.
    juce::ValueTree saveState() const;
    void restoreState (const juce::ValueTree&);

private:
    struct Loaded;   // payload handed from the background thread

    void startJob (int generation, juce::File file);
    void applyLoaded (int generation, std::shared_ptr<Loaded>);
    void applyAnalysis (int generation, TrackAnalyzer::Result, TagIO::Tags);
    void applyFailure (int generation, juce::String error);
    void updatePersistedState();

    State state;
    int generation = 0;
    TagIO::KeyNotation keyNotation = TagIO::KeyNotation::standard;
    double previewVolumeDb = 0.0;

    // Audio for playback, kept alive while the transport uses it.
    std::shared_ptr<juce::AudioBuffer<float>> audio;
    std::unique_ptr<juce::MemoryAudioSource> memorySource;
    juce::AudioTransportSource transport;
    bool prepared = false;
    double hostSampleRate = 44100.0;
    int hostBlockSize = 512;

    // Thread-safe copy of what gets saved in the DAW project.
    mutable juce::CriticalSection persistLock;
    juce::ValueTree persisted;

    juce::ThreadPool pool { juce::ThreadPoolOptions{}.withThreadName ("Q Stem analysis").withNumberOfThreads (1) };
    BatchCompare batch;

    JUCE_DECLARE_WEAK_REFERENCEABLE (TrackSession)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TrackSession)
};
