#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include "Analysis/TrackAnalyzer.h"
#include "IO/AudioFileLoader.h"
#include "IO/TagIO.h"
#include "Engine/BatchCompare.h"
#include "Analysis/Spectrogram.h"
#include "Engine/PreviewSource.h"
#include "Separation/StemSeparator.h"

class OnnxEngine;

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
        std::shared_ptr<const Spectrogram> spectrogram;   // for the spectrogram view
    };

    struct State
    {
        Stage        stage = Stage::empty;
        juce::File   file;     // for a DAW clip: a name-only path (no file on disk)
        bool         isClip = false;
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

    /** Stem separation of the loaded track. */
    struct Separation
    {
        enum class Stage { none, loadingModel, separating, saving, done, failed, cancelled };

        Stage        stage = Stage::none;
        float        progress = 0.0f;            // 0..1 while separating
        double       startedMs = 0.0;            // when separating began (for "time left")
        juce::String device;                     // "GPU (DirectML)" or "CPU"
        juce::String gpuNote;                    // why not on the GPU, if on the CPU
        juce::String error;
        double       seconds = 0.0;              // separation time, excluding saving
        juce::StringArray names;                 // drums, bass, other, vocals
        juce::Array<juce::File> files;           // saved stems, same order as names
        juce::File   folder;
        bool         savedAsFloat = false;
        juce::String format;                     // "24-bit WAV, TPDF dither"
        double loweredDb = 0.0;                  // the files were turned down this much (to avoid clipping)
        bool   mp3 = false;                      // files are MP3 (not sample-exact)
        std::vector<std::shared_ptr<const Overview>> overviews;

        bool isRunning() const noexcept
        {
            return stage == Stage::loadingModel || stage == Stage::separating || stage == Stage::saving;
        }
        bool hasStems() const noexcept           { return (stage == Stage::done || stage == Stage::saving) && ! files.isEmpty(); }
    };

    TrackSession();
    ~TrackSession() override;

    //==========================================================================
    /** Reads a track that isn't a file (a clip in the DAW, via ARA). Runs on a background thread. */
    using ClipReader = std::function<juce::Result (AudioFileLoader::LoadedAudio&, const std::function<bool()>& shouldAbort)>;

    void loadFile (const juce::File&);

    /** Loads audio that isn't a file: a clip on the DAW timeline (ARA). 'name'
        names the stems and their folder; 'reader' fills in the audio on a
        background thread. Clips have no original file to tag. */
    void loadClip (const juce::String& name, ClipReader reader);
    void clear();

    //==========================================================================
    // Stem file settings (shared by every Q Stem window and the plugin).
    static int  getExportFormat();                 // StemExporter::Format as int (MP3 only if available)
    static void setExportFormat (int);
    static int  getStemsLocation();                // 0 Desktop\Q Stem, 1 next to the track, 2 chosen folder
    static void setStemsLocation (int);
    static juce::File getCustomStemsFolder();
    static void setCustomStemsFolder (const juce::File&);
    static bool getBpmKeyInNames();                // "... - Vocals - 124 BPM - 8A.wav"
    static void setBpmKeyInNames (bool);
    /** Where this track's stems go, by the settings above. */
    static juce::File stemsFolderFor (const juce::File& track);
    /** "124 BPM - 8A" when names should carry it and the analysis is ready, else empty. */
    juce::String stemNameSuffix() const;
    /** Renames saved stems to match the BPM/key name setting and re-tags them
        (after the analysis finishes, or the setting or key notation changes). */
    void refreshStemNames()                        { writeTagsToStems(); }
    const State& getState() const noexcept           { return state; }

    /** The BPM shown and written: detected BPM x half/double multiplier. */
    double getDisplayBpm() const noexcept;
    void   setBpmMultiplier (double multiplier);

    TagIO::KeyNotation getKeyNotation() const noexcept   { return keyNotation; }
    void setKeyNotation (TagIO::KeyNotation);

    /** Writes the displayed BPM + detected key into the file's tags. */
    juce::Result writeTagsToFile();

    //==========================================================================
    // Stem separation
    const Separation& getSeparation() const noexcept { return separation; }

    /** Separates the loaded track into stems and saves them as WAV files. */
    void startSeparation();
    void cancelSeparation();

    /** Saves the current stems again with the current export settings
        (bit depth, dither), e.g. after they were changed. */
    void resaveStems();

    /** Preview: mute / solo individual stems (only after separation). */
    void setStemMuted (int index, bool);
    void setStemSoloed (int index, bool);
    /** Shows stems that already exist (a DAW clip's stems restored from the song)
        as if just separated: lanes, waveforms, preview, drag. 'gains' (linear,
        0 = muted) set the stem mutes / volumes. Needs the track loaded. */
    void adoptStems (std::shared_ptr<const PreviewSource::StemAudio>, const juce::StringArray& names,
                     const juce::Array<juce::File>& files, double loweredDb, const std::vector<float>& gains);

    /** The separated stems in memory (null before a separation), in the order of getSeparation().names. */
    std::shared_ptr<const PreviewSource::StemAudio> getStemAudio() const noexcept   { return stemAudio; }

    bool isStemMuted (int index) const noexcept;
    bool isStemSoloed (int index) const noexcept;

    /** Preview: per-stem volume in dB (minStemDb = silent). Preview only: the
        saved stem files are never changed. Back to 0 dB for every new track. */
    static constexpr double minStemDb = -60.0, maxStemDb = 6.0;
    void setStemGainDb (int index, double db);
    double getStemGainDb (int index) const noexcept;
    /** Peak level of stem i since the last call (linear, after its volume). */
    float takeStemPeak (int index) noexcept;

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
    static constexpr double startVolumeDb = -2.0;   // where every newly loaded song starts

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

    void startJob (int generation, juce::File file, ClipReader clipReader = {});
    void applyLoaded (int generation, std::shared_ptr<Loaded>);
    void applyAnalysis (int generation, TrackAnalyzer::Result, TagIO::Tags);
    void applyFailure (int generation, juce::String error);
    void updatePersistedState();

    struct Separated;
    void applySeparationProgress (int generation, Separation::Stage, float progress, juce::String device);
    void applySeparation (int generation, std::shared_ptr<Separated>);
    void applySeparationFailure (int generation, juce::String error, bool cancelled);
    void writeTagsToStems();
    void updatePreviewMix();
    void resetSeparation();

    State state;
    int generation = 0;
    TagIO::KeyNotation keyNotation = TagIO::KeyNotation::standard;
    double previewVolumeDb = startVolumeDb;

    // Audio for playback, kept alive while the transport uses it.
    std::shared_ptr<juce::AudioBuffer<float>> audio;
    std::unique_ptr<PreviewSource> memorySource;
    juce::AudioTransportSource transport;
    bool prepared = false;
    double hostSampleRate = 44100.0;
    int hostBlockSize = 512;

    // Thread-safe copy of what gets saved in the DAW project.
    mutable juce::CriticalSection persistLock;
    juce::ValueTree persisted;

    juce::ThreadPool pool { juce::ThreadPoolOptions{}.withThreadName ("Q Stem analysis").withNumberOfThreads (1) };

    // Separation runs on its own thread so analysis isn't held up by it.
    // The engine (model loaded on the GPU) is created on first use and kept.
    Separation separation;
    std::shared_ptr<const PreviewSource::StemAudio> stemAudio;
    std::array<bool, PreviewSource::maxStems> stemMuted {}, stemSoloed {};
    std::array<double, PreviewSource::maxStems> stemGainDb {};
    std::shared_ptr<OnnxEngine> engine;
    int engineSettingsKey = -1;   // processor + threads 'engine' was created for
    // Set once the GPU engine's results have been checked against the CPU.
    std::shared_ptr<std::atomic<bool>> engineVerified = std::make_shared<std::atomic<bool>> (false);
    /** The fine-tuned specialist models were checked against the CPU on the GPU this session. */
    std::shared_ptr<std::atomic<bool>> specialistsVerified = std::make_shared<std::atomic<bool>> (false);
    std::shared_ptr<std::atomic<bool>> separationAbort;
    int separationCounter = 0, separationGeneration = -1;   // like 'generation', for separation results
    juce::ThreadPool separationPool { juce::ThreadPoolOptions{}.withThreadName ("Q Stem separation")
                                                              .withNumberOfThreads (1)
                                                              .withDesiredThreadPriority (juce::Thread::Priority::low) };
    BatchCompare batch;

    JUCE_DECLARE_WEAK_REFERENCEABLE (TrackSession)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TrackSession)
};
