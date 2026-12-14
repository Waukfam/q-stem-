#include "TrackSession.h"

namespace
{
    constexpr int overviewBuckets = 4096;

    const juce::Identifier sessionType   { "TrackSession" };
    const juce::Identifier propFile      { "file" };
    const juce::Identifier propMultiplier{ "bpmMultiplier" };
    const juce::Identifier propNotation  { "keyNotation" };
    const juce::Identifier propVolume    { "previewVolumeDb" };

    /** Runs a function on the pool thread with access to shouldExit(). */
    class Job final : public juce::ThreadPoolJob
    {
    public:
        using Work = std::function<void (const std::function<bool()>& shouldAbort)>;

        explicit Job (Work w) : juce::ThreadPoolJob ("Q Stem track job"), work (std::move (w)) {}

        JobStatus runJob() override
        {
            work ([this] { return shouldExit(); });
            return jobHasFinished;
        }

    private:
        Work work;
    };

    std::shared_ptr<const TrackSession::Overview> makeOverview (const juce::AudioBuffer<float>& audio)
    {
        auto overview = std::make_shared<TrackSession::Overview>();
        const auto numSamples = audio.getNumSamples();
        const auto buckets = juce::jmax (1, juce::jmin (overviewBuckets, numSamples));

        overview->minValues.resize ((size_t) buckets);
        overview->maxValues.resize ((size_t) buckets);

        for (int b = 0; b < buckets; ++b)
        {
            const auto start = (int) ((juce::int64) b * numSamples / buckets);
            const auto end   = (int) ((juce::int64) (b + 1) * numSamples / buckets);
            const auto count = juce::jmax (1, end - start);

            auto lo = 0.0f, hi = 0.0f;
            for (int ch = 0; ch < audio.getNumChannels(); ++ch)
            {
                const auto range = juce::FloatVectorOperations::findMinAndMax (audio.getReadPointer (ch, start), count);
                lo = juce::jmin (lo, range.getStart());
                hi = juce::jmax (hi, range.getEnd());
            }

            overview->minValues[(size_t) b] = juce::jlimit (-1.0f, 1.0f, lo);
            overview->maxValues[(size_t) b] = juce::jlimit (-1.0f, 1.0f, hi);
        }

        return overview;
    }
}

struct TrackSession::Loaded
{
    std::shared_ptr<juce::AudioBuffer<float>> audio;
    double       sampleRate = 0.0;
    int          sourceChannels = 0;
    int          bitsPerSample = 0;
    juce::String formatName;
    double       skippedSeconds = 0.0;
    bool         truncated = false;
    std::shared_ptr<const Overview> overview;
};

//==============================================================================
TrackSession::TrackSession()
{
    updatePersistedState();
}

TrackSession::~TrackSession()
{
    pool.removeAllJobs (true, 10000);
    transport.setSource (nullptr);
}

//==============================================================================
void TrackSession::loadFile (const juce::File& file)
{
    JUCE_ASSERT_MESSAGE_THREAD

    setPlaying (false);
    const auto thisGeneration = ++generation;

    transport.setSource (nullptr);
    memorySource.reset();
    audio.reset();

    state = {};
    state.stage = Stage::loading;
    state.file = file;
    updatePersistedState();
    sendChangeMessage();

    startJob (thisGeneration, file);
}

void TrackSession::clear()
{
    JUCE_ASSERT_MESSAGE_THREAD

    setPlaying (false);
    ++generation;
    pool.removeAllJobs (true, 5000);

    transport.setSource (nullptr);
    memorySource.reset();
    audio.reset();

    state = {};
    updatePersistedState();
    sendChangeMessage();
}

void TrackSession::startJob (int thisGeneration, juce::File file)
{
    // Stop any previous load; it would be discarded anyway.
    pool.removeAllJobs (true, 5000);

    juce::WeakReference<TrackSession> weakThis (this);

    pool.addJob (new Job ([weakThis, thisGeneration, file] (const std::function<bool()>& shouldAbort)
    {
        auto post = [weakThis] (auto fn)
        {
            juce::MessageManager::callAsync ([weakThis, fn] { if (auto* self = weakThis.get()) fn (*self); });
        };

        // ---- Decode ---------------------------------------------------------
        AudioFileLoader::LoadedAudio decoded;
        const auto result = AudioFileLoader::load (file, decoded, shouldAbort);

        if (shouldAbort())
            return;

        if (result.failed())
        {
            post ([thisGeneration, message = result.getErrorMessage()] (TrackSession& self)
                  { self.applyFailure (thisGeneration, message); });
            return;
        }

        auto loaded = std::make_shared<Loaded>();
        loaded->sampleRate     = decoded.sampleRate;
        loaded->sourceChannels = decoded.sourceChannels;
        loaded->bitsPerSample  = decoded.bitsPerSample;
        loaded->formatName     = decoded.formatName;
        loaded->skippedSeconds = decoded.skippedSeconds;
        loaded->truncated      = decoded.truncated;
        loaded->audio          = std::make_shared<juce::AudioBuffer<float>> (std::move (decoded.stereo));
        loaded->overview       = makeOverview (*loaded->audio);

        // Hand the audio over now so the waveform and playback are available
        // while analysis is still running.
        post ([thisGeneration, loaded] (TrackSession& self) { self.applyLoaded (thisGeneration, loaded); });

        // ---- Analyse --------------------------------------------------------
        const auto mono = TrackAnalyzer::mixToMono (*loaded->audio);
        auto analysis = TrackAnalyzer::analyse (mono, loaded->sampleRate, shouldAbort);
        auto tags = TagIO::read (file);

        if (shouldAbort())
            return;

        post ([thisGeneration, analysis, tags] (TrackSession& self)
              { self.applyAnalysis (thisGeneration, analysis, tags); });
    }), true);
}

void TrackSession::applyLoaded (int thisGeneration, std::shared_ptr<Loaded> loaded)
{
    if (thisGeneration != generation || loaded == nullptr)
        return;

    // Swap in the new source before releasing the old audio it may point to.
    auto newSource = std::make_unique<juce::MemoryAudioSource> (*loaded->audio, false, false);
    transport.setSource (newSource.get(), 0, nullptr, loaded->sampleRate, 2);
    memorySource = std::move (newSource);
    audio = loaded->audio;

    state.stage          = Stage::analysing;
    state.sampleRate     = loaded->sampleRate;
    state.lengthSeconds  = audio->getNumSamples() / loaded->sampleRate;
    state.sourceChannels = loaded->sourceChannels;
    state.bitsPerSample  = loaded->bitsPerSample;
    state.formatName     = loaded->formatName;
    state.skippedSeconds = loaded->skippedSeconds;
    state.truncated      = loaded->truncated;
    state.overview       = loaded->overview;
    sendChangeMessage();
}

void TrackSession::applyAnalysis (int thisGeneration, TrackAnalyzer::Result analysis, TagIO::Tags tags)
{
    if (thisGeneration != generation)
        return;

    state.analysis = std::move (analysis);
    state.fileTags = std::move (tags);
    state.stage = Stage::ready;
    sendChangeMessage();
}

void TrackSession::applyFailure (int thisGeneration, juce::String error)
{
    if (thisGeneration != generation)
        return;

    state.stage = Stage::failed;
    state.error = std::move (error);
    sendChangeMessage();
}

//==============================================================================
double TrackSession::getDisplayBpm() const noexcept
{
    const auto& tempo = state.analysis.tempo;
    return tempo.valid ? tempo.bpm * state.bpmMultiplier : 0.0;
}

void TrackSession::setBpmMultiplier (double multiplier)
{
    // Only half, normal and double time make musical sense.
    state.bpmMultiplier = multiplier < 0.75 ? 0.5 : (multiplier > 1.5 ? 2.0 : 1.0);
    updatePersistedState();
    sendChangeMessage();
}

void TrackSession::setKeyNotation (TagIO::KeyNotation notation)
{
    keyNotation = notation;
    updatePersistedState();
    sendChangeMessage();
}

juce::Result TrackSession::writeTagsToFile()
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (state.stage != Stage::ready)
        return juce::Result::fail ("Wait for the analysis to finish first.");

    if (! state.analysis.key.valid || getDisplayBpm() <= 0.0)
        return juce::Result::fail ("Q Stem couldn't detect both a BPM and a key for this track, so there's nothing reliable to write.");

    const auto result = TagIO::write (state.file, getDisplayBpm(), state.analysis.key.key, keyNotation);

    if (result.wasOk())
    {
        state.fileTags = TagIO::read (state.file);
        sendChangeMessage();
    }

    return result;
}

//==============================================================================
void TrackSession::prepareToPlay (double sampleRate, int blockSize)
{
    hostSampleRate = sampleRate;
    hostBlockSize = blockSize;
    transport.prepareToPlay (blockSize, sampleRate);
    prepared = true;
}

void TrackSession::releaseResources()
{
    transport.releaseResources();
    prepared = false;
}

bool TrackSession::renderPreview (juce::AudioBuffer<float>& buffer)
{
    if (! prepared || ! transport.isPlaying())
        return false;

    juce::AudioSourceChannelInfo info (&buffer, 0, buffer.getNumSamples());
    transport.getNextAudioBlock (info);
    return true;
}

void TrackSession::setPlaying (bool shouldPlay)
{
    if (! shouldPlay)
    {
        transport.stop();
        return;
    }

    if (memorySource == nullptr)
        return;

    // Pressing play at the very end starts again from the top.
    if (transport.getCurrentPosition() >= transport.getLengthInSeconds() - 0.05)
        transport.setPosition (0.0);

    transport.start();
}

void TrackSession::setPreviewVolumeDb (double db)
{
    previewVolumeDb = juce::jlimit (minVolumeDb, maxVolumeDb, db);

    // At the bottom of the range the preview is fully silent. The transport
    // ramps gain changes internally, so moving the slider never clicks.
    const auto gain = previewVolumeDb <= minVolumeDb ? 0.0f
                                                     : juce::Decibels::decibelsToGain ((float) previewVolumeDb);
    transport.setGain (gain);
    updatePersistedState();
}

void TrackSession::setPositionSeconds (double seconds)
{
    transport.setPosition (juce::jlimit (0.0, juce::jmax (0.0, state.lengthSeconds), seconds));
}

//==============================================================================
void TrackSession::updatePersistedState()
{
    juce::ValueTree tree { sessionType };
    tree.setProperty (propFile, state.file.getFullPathName(), nullptr);
    tree.setProperty (propMultiplier, state.bpmMultiplier, nullptr);
    tree.setProperty (propNotation, keyNotation == TagIO::KeyNotation::camelot ? "camelot" : "standard", nullptr);
    tree.setProperty (propVolume, previewVolumeDb, nullptr);

    const juce::ScopedLock lock (persistLock);
    persisted = tree;
}

juce::ValueTree TrackSession::saveState() const
{
    const juce::ScopedLock lock (persistLock);
    return persisted.createCopy();
}

void TrackSession::restoreState (const juce::ValueTree& tree)
{
    if (! tree.hasType (sessionType))
        return;

    // Hosts may restore state off the message thread; hop over if needed.
    juce::WeakReference<TrackSession> weakThis (this);
    auto apply = [weakThis, tree]
    {
        auto* self = weakThis.get();
        if (self == nullptr)
            return;

        self->setKeyNotation (tree.getProperty (propNotation).toString() == "camelot" ? TagIO::KeyNotation::camelot
                                                                                      : TagIO::KeyNotation::standard);
        self->setPreviewVolumeDb ((double) tree.getProperty (propVolume, 0.0));

        const auto path = tree.getProperty (propFile).toString();
        if (path.isNotEmpty() && juce::File::isAbsolutePath (path))
        {
            const juce::File file (path);
            if (file.existsAsFile())
            {
                self->loadFile (file);
                self->setBpmMultiplier ((double) tree.getProperty (propMultiplier, 1.0));
            }
        }

        self->sendChangeMessage();
    };

    if (juce::MessageManager::getInstance()->isThisTheMessageThread())
        apply();
    else
        juce::MessageManager::callAsync (std::move (apply));
}
