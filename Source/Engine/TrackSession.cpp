#include "TrackSession.h"
#include "IO/StemExporter.h"
#include "Separation/OnnxEngine.h"
#include "Separation/RoformerSeparator.h"
#include "Separation/SeparationSafety.h"
#include "Separation/GpuPowerCap.h"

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

    std::shared_ptr<const TrackSession::Overview> makeOverview (const juce::AudioBuffer<float>& audio, double sampleRate)
    {
        auto overview = std::make_shared<TrackSession::Overview>();
        overview->spectrogram = Spectrogram::compute (audio, sampleRate);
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

namespace
{
    StemExporter::Options currentExportOptions()
    {
        StemExporter::Options o;
        o.format = (StemExporter::Format) TrackSession::getExportFormat();
        o.bits = SeparationSafety::getExportBits();
        const auto d = SeparationSafety::getDither();
        o.dither = d == 0 ? StemExporter::Dither::off : (d == 2 ? StemExporter::Dither::shaped : StemExporter::Dither::tpdf);
        o.whenClipping = SeparationSafety::getSetting ("whenClipping", "1") == "1" ? StemExporter::WhenClipping::lowerAll
                                                                                  : StemExporter::WhenClipping::floatWav;
        return o;
    }

    /** "24-bit WAV, TPDF dither", "MP3 320 kbps", "32-bit float WAV (stems would clip)" etc. */
    juce::String describeExport (const StemExporter::Result& r, const StemExporter::Options& o)
    {
        juce::String text;
        if (r.format == StemExporter::Format::mp3)
            text = "MP3 320 kbps";
        else if (r.bits == 32)
            text = "32-bit float WAV";
        else
            text = juce::String (r.bits) + "-bit " + StemExporter::formatName (r.format) + ", "
                   + (o.dither == StemExporter::Dither::off ? juce::String ("no dither")
                      : o.dither == StemExporter::Dither::shaped ? juce::String ("shaped dither")
                                                                 : juce::String ("TPDF"));
        if (r.usedFloat)
            text << " (stems would clip)";
        if (r.loweredDb > 0.0)
            text << ", lowered " << juce::String (r.loweredDb, 1) << " dB to avoid clipping";
        return text;
    }
}

//==============================================================================
int TrackSession::getExportFormat()
{
    auto f = juce::jlimit (0, 3, SeparationSafety::getSetting ("exportFormat", "0").getIntValue());
    if (f == (int) StemExporter::Format::mp3 && ! StemExporter::hasMp3())
        f = 0;
    return f;
}

void TrackSession::setExportFormat (int f)              { SeparationSafety::setSetting ("exportFormat", juce::String (juce::jlimit (0, 3, f))); }
int TrackSession::getStemsLocation()                    { return juce::jlimit (0, 2, SeparationSafety::getSetting ("stemsLocation", "0").getIntValue()); }
void TrackSession::setStemsLocation (int where)         { SeparationSafety::setSetting ("stemsLocation", juce::String (juce::jlimit (0, 2, where))); }
juce::File TrackSession::getCustomStemsFolder()         { return juce::File (SeparationSafety::getSetting ("stemsFolder")); }
void TrackSession::setCustomStemsFolder (const juce::File& f) { SeparationSafety::setSetting ("stemsFolder", f.getFullPathName()); }
bool TrackSession::getBpmKeyInNames()                   { return SeparationSafety::getSetting ("bpmKeyInNames", "1") == "1"; }
void TrackSession::setBpmKeyInNames (bool on)           { SeparationSafety::setSetting ("bpmKeyInNames", on ? "1" : "0"); }

juce::File TrackSession::stemsFolderFor (const juce::File& track)
{
    switch (getStemsLocation())
    {
        case 1:   // next to the track: "<folder>/<track> - Stems/"
            if (track.getParentDirectory().isDirectory())
                return StemExporter::folderFor (track.getParentDirectory(), track, " - Stems");
            break;
        case 2:   // a folder of the user's choice
            if (const auto root = getCustomStemsFolder(); root.isDirectory())
                return StemExporter::folderFor (root, track);
            break;
        default:
            break;
    }
    return StemExporter::folderFor (StemExporter::defaultRoot(), track);
}

juce::String TrackSession::stemNameSuffix() const
{
    if (! getBpmKeyInNames() || state.stage != Stage::ready || ! state.analysis.key.valid || getDisplayBpm() <= 0.0)
        return {};
    return TagIO::formatBpm (getDisplayBpm()) + " BPM - " + TagIO::formatKey (state.analysis.key.key, keyNotation);
}

struct TrackSession::Separated
{
    std::shared_ptr<const PreviewSource::StemAudio> audio;
    std::vector<float> adoptedGains;   // adoptStems(): mutes / volumes to apply
    juce::StringArray names;
    StemExporter::Result saved;
    juce::File folder;
    StemExporter::Options exportOptions;
    double seconds = 0.0;
    juce::String device;
    std::vector<std::shared_ptr<const Overview>> overviews;
};

//==============================================================================
TrackSession::TrackSession()
{
    // If a GPU run restarted the PC last time, switch to CPU before anything
    // else, and put the graphics card's own settings back if GPU (gentle)
    // had turned it down.
    SeparationSafety::checkForGpuCrash();
    if (GpuPowerCap::detail::hasRecovery())
    {
        auto backend = GpuPowerCap::createSystemBackend();
        GpuPowerCap::recoverIfNeeded (*backend, [] (const juce::String& line) { SeparationSafety::log (line); });
    }
    updatePersistedState();
}

TrackSession::~TrackSession()
{
    if (separationAbort != nullptr)
        *separationAbort = true;
    separationPool.removeAllJobs (true, 30000);
    pool.removeAllJobs (true, 10000);
    transport.setSource (nullptr);
}

//==============================================================================
void TrackSession::loadFile (const juce::File& file)
{
    JUCE_ASSERT_MESSAGE_THREAD

    setPlaying (false);
    const auto thisGeneration = ++generation;

    // Every new song starts a little below unity, so a loud master doesn't
    // blast out of the speakers (Darel's choice: -2 dB).
    setPreviewVolumeDb (startVolumeDb);

    transport.setSource (nullptr);
    memorySource.reset();
    audio.reset();
    resetSeparation();

    state = {};
    state.stage = Stage::loading;
    state.file = file;
    updatePersistedState();
    sendChangeMessage();

    startJob (thisGeneration, file);
}

void TrackSession::loadClip (const juce::String& name, ClipReader reader)
{
    JUCE_ASSERT_MESSAGE_THREAD

    setPlaying (false);
    const auto thisGeneration = ++generation;
    setPreviewVolumeDb (startVolumeDb);

    transport.setSource (nullptr);
    memorySource.reset();
    audio.reset();
    resetSeparation();

    state = {};
    state.stage = Stage::loading;
    state.isClip = true;
    // A path that only carries the name: stems are named "<clip> - Vocals ..."
    // and go to "<stems root>/<clip>/". Nothing is ever written at this path.
    auto legal = juce::File::createLegalFileName (name).trim();
    if (legal.isEmpty())
        legal = "Clip";
    state.file = StemExporter::defaultRoot().getChildFile (legal + ".wav");
    updatePersistedState();
    sendChangeMessage();

    startJob (thisGeneration, state.file, std::move (reader));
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
    resetSeparation();

    state = {};
    updatePersistedState();
    sendChangeMessage();
}

void TrackSession::startJob (int thisGeneration, juce::File file, ClipReader clipReader)
{
    // Stop any previous load; it would be discarded anyway.
    pool.removeAllJobs (true, 5000);

    juce::WeakReference<TrackSession> weakThis (this);

    pool.addJob (new Job ([weakThis, thisGeneration, file, clipReader] (const std::function<bool()>& shouldAbort)
    {
        auto post = [weakThis] (auto fn)
        {
            juce::MessageManager::callAsync ([weakThis, fn] { if (auto* self = weakThis.get()) fn (*self); });
        };

        // ---- Decode ---------------------------------------------------------
        AudioFileLoader::LoadedAudio decoded;
        const auto result = clipReader ? clipReader (decoded, shouldAbort)
                                       : AudioFileLoader::load (file, decoded, shouldAbort);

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
        loaded->overview       = makeOverview (*loaded->audio, decoded.sampleRate);

        // Hand the audio over now so the waveform and playback are available
        // while analysis is still running.
        post ([thisGeneration, loaded] (TrackSession& self) { self.applyLoaded (thisGeneration, loaded); });

        // ---- Analyse --------------------------------------------------------
        const auto mono = TrackAnalyzer::mixToMono (*loaded->audio);
        auto analysis = TrackAnalyzer::analyse (mono, loaded->sampleRate, shouldAbort);
        auto tags = clipReader ? TagIO::Tags{} : TagIO::read (file);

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
    auto newSource = std::make_unique<PreviewSource> (loaded->audio);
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
    writeTagsToStems();   // if separation finished first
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
void TrackSession::startSeparation()
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (audio == nullptr || separation.isRunning())
        return;

    if (separationAbort != nullptr)
        *separationAbort = true;   // a cancelled job may still be finishing a segment

    const auto thisGeneration = ++separationCounter;
    separationGeneration = thisGeneration;

    auto abortFlag = std::make_shared<std::atomic<bool>> (false);
    separationAbort = abortFlag;

    // Safety first: a GPU run that never finished means CPU from now on.
    SeparationSafety::checkForGpuCrash();
    const auto processor = SeparationSafety::getProcessor();
    const auto wantGpu = SeparationSafety::usesGpu (processor);
    const auto gentle = processor == SeparationSafety::Processor::gpuGentle;
    const auto cpuThreads = SeparationSafety::cpuThreads (processor);
    const auto fullCpuThreads = SeparationSafety::cpuThreads (SeparationSafety::Processor::cpuFull);
    const auto gentleLevel = juce::jlimit (0, 2, SeparationSafety::getSetting ("gentleLevel", "0").getIntValue());

    auto quality = (StemSeparator::Quality) SeparationSafety::getQuality();
    if (quality == StemSeparator::Quality::best && ! RoformerSeparator::modelInstalled())
        quality = StemSeparator::Quality::fineTuned;  // e.g. a build without the vocal model
    if ((quality == StemSeparator::Quality::fineTuned || quality == StemSeparator::Quality::best)
        && ! StemSeparator::fineTunedModelsInstalled())
        quality = StemSeparator::Quality::standard;   // e.g. a build without the specialist models
    const auto fineTuned = quality == StemSeparator::Quality::fineTuned;
    const auto best = quality == StemSeparator::Quality::best;
    auto separatorOptions = StemSeparator::Options::forQuality (quality);
    separatorOptions.helperThreads = SeparationSafety::helperThreads (processor);
    // Gentle: a short rest after each segment. The power limit is what keeps
    // the card's peak draw down (~75-80 W measured at -50%); the rest only
    // trims the average and heat. v0.2.6 measured 55 C max at 1.0, so 0.25
    // keeps it cool while cutting most of the waiting.
    separatorOptions.pauseRatio = gentle ? 0.25 : 0.0;
    auto exportOptions = currentExportOptions();
    exportOptions.nameSuffix = stemNameSuffix();   // BPM/key, if the analysis is ready
    const auto stemsFolder = stemsFolderFor (state.file);

    // A new engine whenever the processor setting changed (the old one is
    // released once no job uses it). Both GPU modes share one.
    const auto settingsKey = (wantGpu ? 1000 : 0) + cpuThreads;
    if (engine == nullptr || engineSettingsKey != settingsKey)
    {
        engine = std::make_shared<OnnxEngine>();
        engineSettingsKey = settingsKey;
        engineVerified = std::make_shared<std::atomic<bool>> (false);
        specialistsVerified = std::make_shared<std::atomic<bool>> (false);
    }
    const auto verified = engineVerified;
    const auto specialistsChecked = specialistsVerified;

    // Clear any previous stems from the preview before starting again.
    if (memorySource != nullptr)
        memorySource->setStems (nullptr);
    stemAudio.reset();

    separation = {};
    separation.stage = Separation::Stage::loadingModel;
    separation.device = engine->isLoaded() ? engine->getDeviceName() : juce::String();
    updatePreviewMix();
    sendChangeMessage();

    juce::WeakReference<TrackSession> weakThis (this);
    auto mix = audio;
    const auto sampleRate = state.sampleRate;
    const auto track = state.file;
    const auto eng = engine;

    separationPool.addJob (new Job ([=] (const std::function<bool()>& poolAbort) mutable
    {
        using namespace SeparationSafety;

        // Tiny "denormal" numbers in quiet passages can slow the CPU right
        // down; treat them as zero (inaudible: they're below -700 dB).
        juce::ScopedNoDenormals noDenormals;

        const juce::String modeName = processor == Processor::gpu ? "GPU (fast)"
                                    : gentle ? "GPU (gentle, level " + juce::String (gentleLevel) + ")"
                                    : processor == Processor::cpuLight ? "CPU (light)" : "CPU (full)";
        const juce::String qualityName = best ? "Best (RoFormer vocals + 3 fine-tuned models)"
                                       : fineTuned ? "Fine-tuned (4 specialist models)"
                                       : separatorOptions.shifts > 0 ? "High" : (separatorOptions.overlap < 0.2 ? "Quick" : "Standard");

        beginLog (track.getFileName() + " on " + modeName + ", " + qualityName + " quality, Q Stem " + juce::String (JucePlugin_VersionString));
        log ("Track: " + juce::String (mix->getNumSamples() / sampleRate, 1) + " s at " + juce::String (sampleRate, 0)
             + " Hz; model threads " + juce::String (cpuThreads) + ", helper threads " + juce::String (separatorOptions.helperThreads)
             + "; overlap " + juce::String (separatorOptions.overlap, 2) + ", passes " + juce::String (juce::jmax (1, separatorOptions.shifts)));

        auto post = [weakThis] (auto fn)
        {
            juce::MessageManager::callAsync ([weakThis, fn] { if (auto* self = weakThis.get()) fn (*self); });
        };
        auto shouldAbort = [&] { return abortFlag->load() || poolAbort(); };
        auto fail = [&] (const juce::String& message)
        {
            const auto cancelled = shouldAbort();
            log (cancelled ? juce::String ("Cancelled.") : "FAILED: " + message);
            post ([thisGeneration, message, cancelled] (TrackSession& self)
                  { self.applySeparationFailure (thisGeneration, message, cancelled); });
        };

        // The GPU marker is removed on every way out of this job (done,
        // failed, cancelled). Only a crash or restart leaves it behind.
        struct GpuGuard
        {
            bool active;
            GpuGuard (bool gpu, const juce::String& step) : active (gpu) { if (active) markGpuWorkStarted (step); }
            ~GpuGuard() { if (active) markGpuWorkFinished(); }
        } gpuGuard (wantGpu, gentle ? "limiting the graphics card's power (GPU gentle)" : "loading the model onto the GPU");

        // ---- GPU (gentle): turn the card down BEFORE it does any work.
        // Declared in this order so the cap is undone before the backend goes.
        auto useGpu = wantGpu;
        auto runEngine = eng;
        auto runThreads = cpuThreads;
        juce::String gpuNoteOverride;
        std::unique_ptr<GpuPowerCap::Backend> gpuBackend;
        std::unique_ptr<GpuPowerCap::ScopedCap> cap;

        if (gentle)
        {
            gpuBackend = GpuPowerCap::createSystemBackend();
            cap = std::make_unique<GpuPowerCap::ScopedCap> (*gpuBackend, [] (const juce::String& line) { log (line); });
            if (const auto capped = cap->begin (gentleLevel); capped.failed())
            {
                // Never run the card uncapped in gentle mode: use the CPU instead.
                log ("Couldn't limit the graphics card (" + capped.getErrorMessage() + "), so not using it: separating on the CPU");
                gpuNoteOverride = "power limit unavailable: " + capped.getErrorMessage();
                cap.reset();
                gpuGuard.active = false;
                markGpuWorkFinished();
                useGpu = false;
                runThreads = fullCpuThreads;
                runEngine = std::make_shared<OnnxEngine>();
            }
        }

        // What the status line shows: "GPU (DirectML)", "GPU (gentle)" or "CPU (4 cores)".
        auto deviceLabel = [&]
        {
            if (runEngine->isUsingGpu())
                return gentle ? juce::String ("GPU (gentle)") : runEngine->getDeviceName();
            return "CPU (" + juce::String (runThreads) + (runThreads == 1 ? " core)" : " cores)");
        };
        auto gpuNote = [&] { return gpuNoteOverride.isNotEmpty() ? gpuNoteOverride : runEngine->getGpuNote(); };

        // ---- GPU: find a DirectML setting whose results match the CPU.
        // Some drivers run DirectML without errors and still compute garbage
        // (Darel's RX 5600 XT, driver 32.0.21030: ~40,000x off with the
        // defaults). So the first GPU run each session checks one segment
        // against the CPU, trying a short list of settings until one agrees.
        // The one that works is remembered for this card + driver + Q Stem
        // version, and tried first next time.
        auto fallBackToCpu = [&] (std::shared_ptr<OnnxEngine> cpuEngine, const juce::String& note)
        {
            gpuNoteOverride = note;
            cap.reset();   // card back to normal
            useGpu = false;
            if (gpuGuard.active)
            {
                gpuGuard.active = false;
                markGpuWorkFinished();
            }
            runThreads = fullCpuThreads;
            runEngine = cpuEngine != nullptr ? cpuEngine : std::make_shared<OnnxEngine>();
        };

        if (useGpu && ! (runEngine->isLoaded() && runEngine->isUsingGpu() && verified->load()))
        {
            // DirectML's "graph fusion" (the whole model compiled into one GPU
            // program) computes HTDemucs wrongly on every GPU, even Microsoft's
            // software GPU, so it is always off. Verified in CI: fusion off
            // matches the CPU (0.03%), fusion on is garbage. See
            // docs/GPU-DIAGNOSIS.md.
            struct Setting { const char* id; bool noDriverKernels; int optimisation; const char* label; };
            static const Setting settings[] = {
                { "A", false, 3, "driver kernels on, full optimisation (fastest)" },
                { "B", true,  3, "driver kernels off, full optimisation" },
                { "C", true,  1, "driver kernels off, basic optimisation" },
            };

            const auto fingerprint = primaryGpu() + " | Q Stem " + juce::String (JucePlugin_VersionString);
            const auto known = getSetting ("gpuSettingFor") == fingerprint ? getSetting ("gpuSetting") : juce::String();

            if (known == "none")
            {
                log ("This graphics card + driver gave wrong results with every DirectML setting (tested earlier): using the CPU."
                     " Updating the AMD driver (or Q Stem) tests it again.");
                fallBackToCpu (nullptr, "the GPU gives wrong results with this driver");
            }
            else
            {
                markGpuWorkStarted ("checking the GPU against the CPU");
                log ("Checking the GPU against the CPU on one segment" + juce::String (known.isNotEmpty() ? " (last good setting: " + known + ")" : juce::String()) + "...");

                // The CPU reference, computed once.
                auto cpuEngine = std::make_shared<OnnxEngine>();
                OnnxEngine::Options cpuOptions;
                cpuOptions.cpuThreads = fullCpuThreads;
                cpuOptions.log = [] (const juce::String& line) { log (line); };
                StemSeparator::Probe probe;
                auto ready = cpuEngine->load (OnnxEngine::findRuntimeLibrary(), OnnxEngine::findModel ("htdemucs.onnx"), cpuOptions);
                if (ready.wasOk())  ready = probe.prepare (*cpuEngine, *mix, sampleRate);
                if (ready.wasOk())  ready = probe.reference (*cpuEngine);
                if (ready.failed())
                    return fail ("Couldn't prepare the GPU check: " + ready.getErrorMessage());

                // Last good setting first, then the rest in order.
                std::vector<const Setting*> order;
                for (const auto& st : settings)
                    if (known == st.id)
                        order.push_back (&st);
                for (const auto& st : settings)
                    if (known != st.id)
                        order.push_back (&st);

                constexpr double allowed = 0.02;   // float rounding differs a little; garbage is far bigger
                std::shared_ptr<OnnxEngine> chosen;
                juce::String chosenId;
                auto anyRan = false;

                for (const auto* st : order)
                {
                    if (shouldAbort())
                        return fail ("Cancelled.");

                    log ("  Setting " + juce::String (st->id) + ": " + st->label);
                    auto candidate = std::make_shared<OnnxEngine>();
                    OnnxEngine::Options gpuOptions;
                    gpuOptions.preferGpu = true;
                    gpuOptions.fallBackToCpu = false;
                    gpuOptions.cpuThreads = runThreads;
                    gpuOptions.disableMetacommands = st->noDriverKernels;
                    gpuOptions.disableGraphFusion = true;
                    gpuOptions.graphOptimization = st->optimisation;
                    gpuOptions.log = [] (const juce::String& line) { log ("    " + line); };

                    double difference = 1.0e9;
                    auto result = candidate->load (OnnxEngine::findRuntimeLibrary(), OnnxEngine::findModel ("htdemucs.onnx"), gpuOptions);
                    if (result.wasOk() && candidate->isUsingGpu())
                        result = probe.check (*candidate, difference);
                    else if (result.wasOk())
                        result = juce::Result::fail ("fell back to the CPU");

                    if (result.failed())
                    {
                        log ("    couldn't run: " + result.getErrorMessage());
                        continue;
                    }

                    anyRan = true;
                    const auto good = difference <= allowed && candidate->isUsingGpu();
                    log ("    difference from the CPU: " + juce::String (difference * 100.0, 5) + "% of full scale -> "
                         + (good ? "correct" : "WRONG"));
                    if (good)
                    {
                        chosen = candidate;
                        chosenId = st->id;
                        break;
                    }
                }

                if (chosen != nullptr)
                {
                    setSetting ("gpuSettingFor", fingerprint);
                    setSetting ("gpuSetting", chosenId);
                    log ("  Using setting " + chosenId + " for this card and driver.");
                    runEngine = chosen;
                    verified->store (true);
                    // Keep it for the rest of the session.
                    post ([chosen, settingsKey] (TrackSession& self)
                          {
                              if (self.engineSettingsKey == settingsKey)
                                  self.engine = chosen;
                          });
                }
                else if (anyRan)
                {
                    // Remembered: no point re-testing until the driver or Q Stem changes.
                    setSetting ("gpuSettingFor", fingerprint);
                    setSetting ("gpuSetting", "none");
                    log ("  No DirectML setting gives correct results on this card/driver: separating on the CPU.");
                    fallBackToCpu (cpuEngine, "the GPU gives wrong results with this driver");
                }
                else
                {
                    // Not remembered: might be temporary (e.g. the card was busy).
                    log ("  The GPU couldn't be used at all this time: separating on the CPU.");
                    fallBackToCpu (cpuEngine, "the GPU couldn't be used");
                }
            }
        }

        // ---- Model (CPU, or a GPU engine already checked this session)
        if (! runEngine->isLoaded())
        {
            OnnxEngine::Options options;
            options.preferGpu = false;
            options.cpuThreads = runThreads;
            options.log = [] (const juce::String& line) { log (line); };
            const auto loaded = runEngine->load (OnnxEngine::findRuntimeLibrary(), OnnxEngine::findModel ("htdemucs.onnx"), options);
            if (loaded.failed())
                return fail (loaded.getErrorMessage());
        }
        else
        {
            log ("Model already loaded on " + runEngine->getDeviceName());
        }

        if (useGpu)
            markGpuWorkStarted (! runEngine->isUsingGpu() ? "separating (GPU fell back to CPU)"
                                : gentle ? "separating on the GPU (gentle, level " + juce::String (gentleLevel) + ")"
                                         : "separating on the GPU");
        log ("Separating on " + deviceLabel() + (gpuNote().isNotEmpty() ? " (GPU unavailable: " + gpuNote() + ")" : juce::String()));
        if (cap != nullptr)
            log ("  before: " + cap->readings());

        if (shouldAbort())
            return fail ("Cancelled.");

        post ([thisGeneration, device = deviceLabel(), note = gpuNote()] (TrackSession& self)
              {
                  if (thisGeneration == self.separationGeneration)
                      self.separation.gpuNote = note;
                  self.applySeparationProgress (thisGeneration, Separation::Stage::separating, 0.0f, device);
              });

        // ---- Separate
        StemSeparator::Stems stems;
        const auto separationStarted = juce::Time::getMillisecondCounterHiRes();
        int lastLoggedPercent = -1;

        auto opts = separatorOptions;
        if (! runEngine->isUsingGpu())
            opts.pauseRatio = 0.0;   // resting only helps the GPU
        if (cap != nullptr)
        {
            // Gentle: log every segment with the card's power draw, so we can
            // see the actual watts and raise the limits safely later.
            opts.onSegment = [&] (int done, int total, double seconds)
            {
                log ("segment " + juce::String (done) + "/" + juce::String (total) + ": "
                     + juce::String (seconds, 2) + " s, " + cap->readings());
            };
        }

        auto reportProgress = [&] (float progress)
        {
            // Every 10%: enough to see how far a run got, without hammering the disk.
            const auto percent = juce::roundToInt (progress * 100.0f);
            if (percent / 10 != lastLoggedPercent / 10 || percent == 100)
            {
                lastLoggedPercent = percent;
                log (juce::String (percent) + "% after "
                     + juce::String ((juce::Time::getMillisecondCounterHiRes() - separationStarted) / 1000.0, 1) + " s");
            }

            post ([thisGeneration, progress, device = deviceLabel()] (TrackSession& self)
                  { self.applySeparationProgress (thisGeneration, Separation::Stage::separating, progress, device); });
        };

        auto separated = juce::Result::ok();

        // HTDemucs-FT specialists, one per stem, run one after the other on the
        // same processor (and GPU settings) as the checked engine, on 'input'.
        // Only one is in memory at a time. progress goes from 'from' to 'to'.
        auto specialistOptions = runEngine->getLoadOptions();
        specialistOptions.log = [] (const juce::String& line) { log ("    " + line); };

        auto runSpecialists = [&] (const juce::StringArray& files, const juce::AudioBuffer<float>& input,
                                   float from, float to) -> juce::Result
        {
            for (int m = 0; m < files.size(); ++m)
            {
                if (shouldAbort())
                    return juce::Result::fail ("Cancelled.");

                log ("Model " + juce::String (m + 1) + "/" + juce::String (files.size()) + ": " + files[m]);
                auto specialist = std::make_shared<OnnxEngine>();
                auto loaded = specialist->load (OnnxEngine::findRuntimeLibrary(), OnnxEngine::findModel (files[m]), specialistOptions);
                if (loaded.wasOk() && specialistOptions.preferGpu && ! specialist->isUsingGpu())
                    loaded = juce::Result::fail ("fell back to the CPU: " + specialist->getGpuNote());

                // First GPU use this session: check one specialist against the CPU too.
                if (loaded.wasOk() && specialist->isUsingGpu() && ! specialistsChecked->load())
                {
                    auto cpuCheck = std::make_shared<OnnxEngine>();
                    OnnxEngine::Options cpuOptions;
                    cpuOptions.cpuThreads = fullCpuThreads;
                    StemSeparator::Probe probe;
                    double difference = 1.0e9;
                    auto checked = cpuCheck->load (OnnxEngine::findRuntimeLibrary(), OnnxEngine::findModel (files[m]), cpuOptions);
                    if (checked.wasOk()) checked = probe.prepare (*cpuCheck, input, sampleRate);
                    if (checked.wasOk()) checked = probe.reference (*cpuCheck);
                    if (checked.wasOk()) checked = probe.check (*specialist, difference);
                    if (checked.wasOk())
                        log ("    GPU vs CPU difference: " + juce::String (difference * 100.0, 5) + "% of full scale -> "
                             + (difference <= 0.02 ? "correct" : "WRONG"));
                    if (checked.failed() || difference > 0.02)
                        loaded = juce::Result::fail (checked.failed() ? checked.getErrorMessage() : juce::String ("wrong results on the GPU"));
                    else
                        specialistsChecked->store (true);
                }

                if (loaded.failed())
                {
                    if (! specialistOptions.preferGpu)
                        return loaded;

                    // GPU trouble with the specialists: finish on the CPU (safe, slower).
                    log ("    Fine-tuned models can't use the GPU (" + loaded.getErrorMessage() + "): using the CPU for them.");
                    fallBackToCpu (nullptr, "fine-tuned models: " + loaded.getErrorMessage());
                    opts.pauseRatio = 0.0;
                    specialistOptions = {};
                    specialistOptions.cpuThreads = runThreads;
                    specialistOptions.log = [] (const juce::String& line) { log ("    " + line); };
                    specialist = std::make_shared<OnnxEngine>();
                    if (auto r = specialist->load (OnnxEngine::findRuntimeLibrary(), OnnxEngine::findModel (files[m]), specialistOptions); r.failed())
                        return r;
                }

                const auto& info = specialist->getModelInfo();
                const auto index = info.sources.indexOf (info.onlySource);
                if (info.onlySource.isEmpty() || index < 0)
                    return juce::Result::fail (files[m] + " isn't a fine-tuned specialist model (reinstall Q Stem).");

                auto modelOptions = opts;
                modelOptions.onlySource = index;
                if (cap != nullptr)
                    modelOptions.onSegment = [&, m] (int done, int total, double seconds)
                    {
                        log ("model " + juce::String (m + 1) + " segment " + juce::String (done) + "/" + juce::String (total) + ": "
                             + juce::String (seconds, 2) + " s, " + cap->readings());
                    };

                StemSeparator::Stems one;
                const auto count = (float) files.size();
                const auto ran = StemSeparator::separate (*specialist, input, sampleRate, one,
                                                          [&, m, count] (float p) { reportProgress (from + (to - from) * ((float) m + p) / count); },
                                                          shouldAbort, modelOptions);
                if (ran.failed())
                    return ran;

                stems.names.add (one.names[0]);
                stems.audio.push_back (std::move (one.audio[0]));
                stems.segments += one.segments;
            }
            return juce::Result::ok();
        };

        if (! fineTuned && ! best)
        {
            separated = StemSeparator::separate (*runEngine, *mix, sampleRate, stems, reportProgress, shouldAbort, opts);
        }
        else if (fineTuned)
        {
            stems.sampleRate = sampleRate;
            separated = runSpecialists (StemSeparator::fineTunedModelFiles(), *mix, 0.0f, 1.0f);
            stems.processingSeconds = (juce::Time::getMillisecondCounterHiRes() - separationStarted) / 1000.0;
        }
        else
        {
            // ---- Best: vocals from the Mel-Band RoFormer model, then the
            // drums / bass / other specialists on the track minus those vocals
            // (cleaner instrument stems: no vocal left in them to confuse the models).
            stems.sampleRate = sampleRate;
            // Share of the progress bar (roughly of the time): on the CPU the vocal model is most of it.
            const float vocalShare = gentle || ! runEngine->getLoadOptions().preferGpu ? 0.9f : 0.55f;

            // The vocal network runs as 14 short pieces. In GPU (gentle) each is followed
            // by a rest of half its time (at least 40 ms): one 8 s chunk in a single GPU
            // job cut the power on Darel's PC even with the power limit lowered.
            RoformerSeparator::RunOptions gpuRun;
            gpuRun.shouldAbort = shouldAbort;
            if (cap != nullptr)
            {
                gpuRun.restRatio = 0.5;
                gpuRun.minRestMs = 40.0;
            }

            log ("Vocals: " + RoformerSeparator::modelFileName());
            auto roformerOptions = runEngine->getLoadOptions();
            roformerOptions.log = [] (const juce::String& line) { log ("    " + line); };
            if (gentle)
            {
                // GPU (gentle) means the PC's power supply can't take long GPU work. The
                // vocal model's GPU jobs last seconds even in pieces, and cut the power
                // on Darel's PC twice (v0.5.0, v0.5.1) at the lowest power limit, while
                // the card was no faster than the CPU for it. So in gentle mode it runs on
                // the CPU (safe, slow); the instrument models keep the GPU (gentle).
                log ("    GPU (gentle): the vocal model runs on the CPU (its GPU work is too heavy for a gentle power supply).");
                roformerOptions = {};
                roformerOptions.cpuThreads = fullCpuThreads;
                roformerOptions.log = [] (const juce::String& line) { log ("    " + line); };
            }
            auto roformer = std::make_shared<RoformerSeparator::Model>();
            auto loaded = roformer->load (OnnxEngine::findRuntimeLibrary(), OnnxEngine::findModel (RoformerSeparator::modelFileName()), roformerOptions);
            if (loaded.wasOk())
                log ("    " + juce::String (roformer->numPieces()) + " pieces loaded" + (roformer->isUsingGpu() ? " on the GPU" : " on the CPU"));

            // GPU: check the vocal model against the CPU once per card + driver + Q Stem
            // version + GPU setting (one 8 s chunk on the CPU: about a minute on an older PC),
            // and remember the answer. Every step goes to the log first.
            if (loaded.wasOk() && roformer->isUsingGpu())
            {
                const auto checkKey = primaryGpu() + " | Q Stem " + juce::String (JucePlugin_VersionString)
                                    + " | " + getSetting ("gpuSetting");
                const auto known = getSetting ("roformerGpuFor") == checkKey ? getSetting ("roformerGpu") : juce::String();
                if (known == "wrong")
                {
                    loaded = juce::Result::fail ("it gave wrong results on this card and driver earlier");
                }
                else if (known != "ok")
                {
                    log ("    One-time check of the vocal model on the GPU against the CPU (about a minute)...");
                    auto cpuCheck = std::make_shared<RoformerSeparator::Model>();
                    OnnxEngine::Options cpuOptions;
                    cpuOptions.cpuThreads = fullCpuThreads;
                    RoformerSeparator::Probe probe;
                    double difference = 1.0e9;
                    log ("    check: loading the vocal model on the CPU");
                    auto checked = cpuCheck->load (OnnxEngine::findRuntimeLibrary(), OnnxEngine::findModel (RoformerSeparator::modelFileName()), cpuOptions);
                    if (checked.wasOk()) checked = probe.prepare (*cpuCheck, *mix, sampleRate);
                    if (checked.wasOk())
                    {
                        log ("    check: one chunk on the CPU");
                        const auto started = juce::Time::getMillisecondCounterHiRes();
                        RoformerSeparator::RunOptions cpuRun;
                        cpuRun.shouldAbort = shouldAbort;
                        checked = probe.reference (*cpuCheck, cpuRun);
                        log ("    check: CPU chunk done in " + juce::String ((juce::Time::getMillisecondCounterHiRes() - started) / 1000.0, 1) + " s");
                    }
                    cpuCheck.reset();   // free its memory before the GPU run
                    if (checked.wasOk())
                    {
                        log ("    check: the same chunk on the GPU, piece by piece");
                        auto checkRun = gpuRun;
                        checkRun.onPiece = [&] (int piece, double seconds)
                        {
                            log ("    check: GPU piece " + juce::String (piece + 1) + "/" + juce::String (roformer->numPieces()) + ": "
                                 + juce::String (seconds, 3) + " s" + (cap != nullptr ? ", " + cap->readings() : juce::String()));
                        };
                        checked = probe.check (*roformer, difference, checkRun);
                    }
                    if (checked.wasOk())
                    {
                        const auto good = difference <= 0.02;
                        log ("    GPU vs CPU difference: " + juce::String (difference * 100.0, 5) + "% of full scale -> "
                             + (good ? "correct" : "WRONG"));
                        setSetting ("roformerGpuFor", checkKey);
                        setSetting ("roformerGpu", good ? "ok" : "wrong");
                        if (! good)
                            loaded = juce::Result::fail ("wrong results on the GPU");
                    }
                    else
                    {
                        loaded = checked;
                    }
                }
            }

            if (loaded.failed() && roformerOptions.preferGpu && ! shouldAbort())
            {
                // Vocal model only: the CPU (slow), while the instrument models keep the GPU.
                log ("    The vocal model can't use the GPU (" + loaded.getErrorMessage() + "): running it on the CPU (slow).");
                roformerOptions = {};
                roformerOptions.cpuThreads = fullCpuThreads;
                roformerOptions.log = [] (const juce::String& line) { log ("    " + line); };
                roformer = std::make_shared<RoformerSeparator::Model>();
                loaded = roformer->load (OnnxEngine::findRuntimeLibrary(), OnnxEngine::findModel (RoformerSeparator::modelFileName()), roformerOptions);
            }

            juce::AudioBuffer<float> vocals;
            separated = shouldAbort() ? juce::Result::fail ("Cancelled.") : loaded;
            if (separated.wasOk())
            {
                const auto onGpu = roformer->isUsingGpu();
                if (! onGpu)
                    log ("    Vocal model on the CPU: expect several minutes per minute of audio.");

                RoformerSeparator::Options vocalOptions;
                vocalOptions.restRatio = onGpu ? gpuRun.restRatio : 0.0;
                vocalOptions.minRestMs = onGpu ? gpuRun.minRestMs : 0.0;
                vocalOptions.onFirstChunkPiece = [&] (int piece, double seconds)
                {
                    log ("    chunk 1, piece " + juce::String (piece + 1) + ": " + juce::String (seconds, 3) + " s"
                         + (cap != nullptr && onGpu ? ", " + cap->readings() : juce::String()));
                };
                vocalOptions.onChunk = [&] (int done, int total, double seconds)
                {
                    log ("vocals chunk " + juce::String (done) + "/" + juce::String (total) + ": " + juce::String (seconds, 2) + " s"
                         + (cap != nullptr && onGpu ? ", " + cap->readings() : juce::String()));
                };
                separated = RoformerSeparator::separateVocals (*roformer, *mix, sampleRate, vocals,
                                                               [&] (float p) { reportProgress (vocalShare * p); },
                                                               shouldAbort, vocalOptions);
                roformer.reset();   // free the vocal model before the next ones load
            }

            if (separated.wasOk())
            {
                juce::AudioBuffer<float> instrumental (*mix);
                for (int ch = 0; ch < 2; ++ch)
                    instrumental.addFrom (ch, 0, vocals, ch, 0, instrumental.getNumSamples(), -1.0f);

                juce::StringArray instrumentFiles;   // drums, bass, other (not the vocal specialist)
                for (const auto& file : StemSeparator::fineTunedModelFiles())
                    if (! file.containsIgnoreCase ("vocals"))
                        instrumentFiles.add (file);

                separated = runSpecialists (instrumentFiles, instrumental, vocalShare, 1.0f);
                if (separated.wasOk())
                {
                    stems.names.add ("vocals");
                    stems.audio.push_back (std::move (vocals));
                }
            }

            stems.processingSeconds = (juce::Time::getMillisecondCounterHiRes() - separationStarted) / 1000.0;
        }

        // GPU work is over (finished, failed or cancelled): put the card back.
        cap.reset();

        if (separated.failed() || shouldAbort())
            return fail (separated.failed() ? separated.getErrorMessage() : juce::String ("Cancelled."));

        stems.device = deviceLabel();
        log ("Separated in " + juce::String (stems.processingSeconds, 1) + " s on " + stems.device
             + " (" + juce::String (stems.segments) + " segments)");

        // Peaks: a stem much louder than the track itself is a red flag.
        {
            float mixPeak = 0.0f;
            for (int ch = 0; ch < mix->getNumChannels(); ++ch)
                mixPeak = juce::jmax (mixPeak, mix->getMagnitude (ch, 0, mix->getNumSamples()));
            juce::StringArray peaks;
            for (size_t i = 0; i < stems.audio.size(); ++i)
            {
                float p = 0.0f;
                for (int ch = 0; ch < stems.audio[i].getNumChannels(); ++ch)
                    p = juce::jmax (p, stems.audio[i].getMagnitude (ch, 0, stems.audio[i].getNumSamples()));
                peaks.add (stems.names[(int) i] + " " + juce::String (juce::Decibels::gainToDecibels (p, -120.0f), 1));
            }
            log ("Peaks (dBFS): track " + juce::String (juce::Decibels::gainToDecibels (mixPeak, -120.0f), 1)
                 + "; " + peaks.joinIntoString (", "));
        }
        if (gpuGuard.active)
        {
            gpuGuard.active = false;   // saving is disk only
            markGpuWorkFinished();
        }

        post ([thisGeneration, device = stems.device] (TrackSession& self)
              { self.applySeparationProgress (thisGeneration, Separation::Stage::saving, 1.0f, device); });

        // ---- Save (one folder per track)
        auto result = std::make_shared<Separated>();
        result->names   = stems.names;
        result->seconds = stems.processingSeconds;
        result->device  = stems.device;
        result->folder  = stemsFolder;
        result->exportOptions = exportOptions;

        const auto saved = StemExporter::save (stems.audio, stems.names, sampleRate, result->folder,
                                               track.getFileNameWithoutExtension(), result->saved, exportOptions);
        if (saved.failed())
            return fail (saved.getErrorMessage());

        for (const auto& stem : stems.audio)
            result->overviews.push_back (makeOverview (stem, sampleRate));

        result->audio = std::make_shared<PreviewSource::StemAudio> (std::move (stems.audio));

        if (shouldAbort())
            return fail ("Cancelled.");

        log ("Saved " + juce::String (result->saved.files.size()) + " stems (" + describeExport (result->saved, exportOptions)
             + ") in " + result->folder.getFullPathName());
        post ([thisGeneration, result] (TrackSession& self) { self.applySeparation (thisGeneration, result); });
    }), true);
}

void TrackSession::resaveStems()
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (! separation.hasStems() || stemAudio == nullptr)
        return;

    auto options = currentExportOptions();
    options.nameSuffix = stemNameSuffix();
    const auto thisGeneration = separationGeneration;
    separation.stage = Separation::Stage::saving;
    sendChangeMessage();

    juce::WeakReference<TrackSession> weakThis (this);
    separationPool.addJob ([weakThis, thisGeneration, options, stems = stemAudio, names = separation.names,
                            folder = separation.folder, rate = state.sampleRate,
                            trackName = state.file.getFileNameWithoutExtension()]
    {
        StemExporter::Result saved;
        const auto result = StemExporter::save (*stems, names, rate, folder, trackName, saved, options);
        SeparationSafety::log ("Re-saved stems (" + describeExport (saved, options) + "): "
                               + (result.wasOk() ? juce::String ("ok") : result.getErrorMessage()));

        juce::MessageManager::callAsync ([weakThis, thisGeneration, saved, options, error = result.getErrorMessage(), ok = result.wasOk()]
        {
            auto* self = weakThis.get();
            if (self == nullptr || thisGeneration != self->separationGeneration)
                return;

            self->separation.stage = TrackSession::Separation::Stage::done;
            if (ok)
            {
                // A different format or name leaves the old stems behind: remove
                // them (only Q Stem's own files in the stems folder).
                for (const auto& old : self->separation.files)
                    if (! saved.files.contains (old) && old.getParentDirectory() == self->separation.folder)
                        old.deleteFile();
                self->separation.files = saved.files;
                self->separation.loweredDb = saved.loweredDb;
                self->separation.mp3 = saved.format == StemExporter::Format::mp3;
                self->separation.savedAsFloat = saved.usedFloat;
                self->separation.format = describeExport (saved, options);
                self->writeTagsToStems();
            }
            else
            {
                self->separation.format = "not re-saved: " + error;
            }
            self->sendChangeMessage();
        });
    });
}

void TrackSession::cancelSeparation()
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (! separation.isRunning())
        return;

    if (separationAbort != nullptr)
        *separationAbort = true;

    // Results still on their way from the job are ignored from now on.
    separationGeneration = -1;
    separation.stage = Separation::Stage::cancelled;
    sendChangeMessage();
}

void TrackSession::resetSeparation()
{
    if (separationAbort != nullptr)
        *separationAbort = true;

    separationGeneration = -1;
    separation = {};
    stemAudio.reset();
    stemMuted.fill (false);
    stemSoloed.fill (false);
    stemGainDb.fill (0.0);
}

void TrackSession::applySeparationProgress (int thisGeneration, Separation::Stage stage, float progress, juce::String device)
{
    if (thisGeneration != separationGeneration || ! separation.isRunning())
        return;

    if (stage == Separation::Stage::separating && separation.stage != Separation::Stage::separating)
        separation.startedMs = juce::Time::getMillisecondCounterHiRes();

    separation.stage = stage;
    separation.progress = progress;
    separation.device = std::move (device);
    sendChangeMessage();
}

void TrackSession::applySeparation (int thisGeneration, std::shared_ptr<Separated> result)
{
    if (thisGeneration != separationGeneration || result == nullptr)
        return;

    separation.stage        = Separation::Stage::done;
    separation.progress     = 1.0f;
    separation.device       = result->device;
    separation.gpuNote      = engine != nullptr ? engine->getGpuNote() : juce::String();
    separation.seconds      = result->seconds;
    separation.names        = result->names;
    separation.files        = result->saved.files;
    separation.loweredDb    = result->saved.loweredDb;
    separation.mp3          = result->saved.format == StemExporter::Format::mp3;
    separation.savedAsFloat = result->saved.usedFloat;
    separation.format       = describeExport (result->saved, result->exportOptions);
    separation.folder       = result->folder;
    separation.overviews    = result->overviews;

    stemAudio = result->audio;
    stemMuted.fill (false);
    stemSoloed.fill (false);
    stemGainDb.fill (0.0);
    for (size_t i = 0; i < result->adoptedGains.size() && i < (size_t) PreviewSource::maxStems; ++i)
    {
        const auto g = result->adoptedGains[i];
        stemMuted[i] = g <= 0.0f;
        stemGainDb[i] = g > 0.0f ? juce::jlimit (minStemDb, maxStemDb, (double) juce::Decibels::gainToDecibels (g)) : 0.0;
    }
    if (memorySource != nullptr)
        memorySource->setStems (stemAudio);
    updatePreviewMix();

    writeTagsToStems();   // if analysis finished first
    if (result->adoptedGains.empty())   // a real separation (not stems restored from a song)
    {
        SeparationSafety::clearCrashNotice();   // a clean run since the warning
        if (result->device.startsWith ("GPU"))
            SeparationSafety::noteGpuRunCompleted();
    }
    sendChangeMessage();
}

void TrackSession::adoptStems (std::shared_ptr<const PreviewSource::StemAudio> stems, const juce::StringArray& names,
                               const juce::Array<juce::File>& files, double loweredDb, const std::vector<float>& gains)
{
    JUCE_ASSERT_MESSAGE_THREAD
    if (audio == nullptr || stems == nullptr || stems->empty() || separation.isRunning())
        return;

    const auto thisGeneration = ++separationCounter;
    separationGeneration = thisGeneration;
    separation = {};
    separation.stage = Separation::Stage::saving;   // "busy" until the waveforms are drawn
    sendChangeMessage();

    const auto sampleRate = state.sampleRate;
    juce::WeakReference<TrackSession> weakThis (this);
    separationPool.addJob ([weakThis, thisGeneration, stems, names, files, loweredDb, gains, sampleRate]
    {
        auto result = std::make_shared<Separated>();
        result->audio = stems;
        result->names = names;
        result->saved.files = files;
        result->saved.loweredDb = loweredDb;
        result->saved.bits = 32;
        result->saved.format = files.isEmpty() || ! files[0].hasFileExtension (".mp3") ? StemExporter::Format::wav
                                                                                       : StemExporter::Format::mp3;
        result->folder = files.isEmpty() ? juce::File() : files[0].getParentDirectory();
        result->device = "restored from the song";
        result->adoptedGains = gains;
        for (const auto& stem : *stems)
            result->overviews.push_back (makeOverview (stem, sampleRate));

        juce::MessageManager::callAsync ([weakThis, thisGeneration, result]
        {
            if (auto* self = weakThis.get())
            {
                self->applySeparation (thisGeneration, result);
                if (thisGeneration == self->separationGeneration)
                    self->separation.format = "stems already saved";
            }
        });
    });
}

void TrackSession::applySeparationFailure (int thisGeneration, juce::String error, bool cancelled)
{
    if (thisGeneration != separationGeneration)
        return;

    separation.stage = cancelled ? Separation::Stage::cancelled : Separation::Stage::failed;
    separation.error = std::move (error);
    sendChangeMessage();
}

void TrackSession::writeTagsToStems()
{
    if (! separation.hasStems() || separation.stage == Separation::Stage::saving)
        return;

    // 1. File names follow the BPM/key setting: "<track> - Vocals - 124 BPM - 8A.wav"
    //    (or without it). Stems saved before the analysis finished, or before a
    //    key-notation change, get renamed here. A stem that can't be renamed
    //    (open in a DAW) keeps its name.
    const auto suffix = stemNameSuffix();
    const auto base = juce::File::createLegalFileName (state.file.getFileNameWithoutExtension()).trim();
    auto renamed = false;
    for (int i = 0; i < separation.files.size() && i < separation.names.size(); ++i)
    {
        const auto file = separation.files[i];
        const auto wanted = file.getSiblingFile (StemExporter::fileNameFor (base, separation.names[i], suffix, file.getFileExtension()));
        if (wanted != file && file.existsAsFile() && ! wanted.exists() && file.moveFileTo (wanted))
        {
            separation.files.set (i, wanted);
            renamed = true;
        }
    }

    // 2. Tags: stems carry the track's BPM and key, so rekordbox/Serato and DAWs
    //    that read tags show them. Best effort: a stem that can't be tagged is still fine.
    if (state.stage == Stage::ready && state.analysis.key.valid && getDisplayBpm() > 0.0)
        for (const auto& file : separation.files)
            TagIO::write (file, getDisplayBpm(), state.analysis.key.key, keyNotation);

    if (renamed)
        sendChangeMessage();
}

void TrackSession::setStemMuted (int index, bool shouldMute)
{
    if (! juce::isPositiveAndBelow (index, PreviewSource::maxStems))
        return;
    stemMuted[(size_t) index] = shouldMute;
    updatePreviewMix();
    sendChangeMessage();
}

void TrackSession::setStemSoloed (int index, bool shouldSolo)
{
    if (! juce::isPositiveAndBelow (index, PreviewSource::maxStems))
        return;
    stemSoloed[(size_t) index] = shouldSolo;
    updatePreviewMix();
    sendChangeMessage();
}

void TrackSession::setStemGainDb (int index, double db)
{
    if (! juce::isPositiveAndBelow (index, PreviewSource::maxStems))
        return;
    stemGainDb[(size_t) index] = juce::jlimit (minStemDb, maxStemDb, db);
    updatePreviewMix();
}

double TrackSession::getStemGainDb (int index) const noexcept
{
    return juce::isPositiveAndBelow (index, PreviewSource::maxStems) ? stemGainDb[(size_t) index] : 0.0;
}

float TrackSession::takeStemPeak (int index) noexcept
{
    return memorySource != nullptr ? memorySource->takeStemPeak (index) : 0.0f;
}

bool TrackSession::isStemMuted (int index) const noexcept
{
    return juce::isPositiveAndBelow (index, PreviewSource::maxStems) && stemMuted[(size_t) index];
}

bool TrackSession::isStemSoloed (int index) const noexcept
{
    return juce::isPositiveAndBelow (index, PreviewSource::maxStems) && stemSoloed[(size_t) index];
}

void TrackSession::updatePreviewMix()
{
    if (memorySource == nullptr)
        return;

    const auto numStems = stemAudio != nullptr ? juce::jmin ((int) stemAudio->size(), PreviewSource::maxStems) : 0;
    bool anySolo = false, anyMute = false, anyVolume = false;
    for (int i = 0; i < numStems; ++i)
    {
        anySolo = anySolo || stemSoloed[(size_t) i];
        anyMute = anyMute || stemMuted[(size_t) i];
        anyVolume = anyVolume || std::abs (stemGainDb[(size_t) i]) > 0.001;
    }

    // Untouched stems: play the original file itself, not the stems' sum.
    const auto useStems = numStems > 0 && (anySolo || anyMute || anyVolume);

    std::array<float, PreviewSource::maxStems> gains {}, meters {};
    for (int i = 0; i < numStems; ++i)
    {
        const auto db = stemGainDb[(size_t) i];
        const auto volume = db <= minStemDb ? 0.0f : juce::Decibels::decibelsToGain ((float) db);
        const auto audible = anySolo ? stemSoloed[(size_t) i] : ! stemMuted[(size_t) i];
        meters[(size_t) i] = audible ? volume : 0.0f;
        gains[(size_t) i] = useStems ? meters[(size_t) i] : 0.0f;
    }

    memorySource->setGains (! useStems, gains, meters);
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
    const auto changed = keyNotation != notation;
    keyNotation = notation;
    updatePersistedState();
    if (changed)
        writeTagsToStems();   // stem names and tags follow the notation
    sendChangeMessage();
}

juce::Result TrackSession::writeTagsToFile()
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (state.stage != Stage::ready)
        return juce::Result::fail ("Wait for the analysis to finish first.");

    if (! state.analysis.key.valid || getDisplayBpm() <= 0.0)
        return juce::Result::fail ("Q Stem couldn't detect both a BPM and a key for this track, so there's nothing reliable to write.");

    if (state.isClip)
        return juce::Result::fail ("This is a clip in your DAW, not a file: there's no original to tag (the stems are tagged).");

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
    tree.setProperty (propFile, state.isClip ? juce::String() : state.file.getFullPathName(), nullptr);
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

        // After loadFile (which starts new songs at -2 dB): a saved project
        // keeps the volume it was saved with.
        self->setPreviewVolumeDb ((double) tree.getProperty (propVolume, startVolumeDb));

        self->sendChangeMessage();
    };

    if (juce::MessageManager::getInstance()->isThisTheMessageThread())
        apply();
    else
        juce::MessageManager::callAsync (std::move (apply));
}
