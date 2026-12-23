#include "PluginEditor.h"
#include "Separation/SeparationSafety.h"

#if JucePlugin_Build_Standalone
 // For the standalone app's audio device (StandalonePluginHolder).
 #include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>
#endif
#include "UI/Theme.h"

using namespace QStemTheme;
using Stage = TrackSession::Stage;

namespace
{
    constexpr int defaultWidth  = 1040;
    constexpr int defaultHeight = 900;
    constexpr int stemsHeight   = 250;
    constexpr int minEditorWidth = 900, minEditorHeight = 420;
    constexpr int compactStemsMin = 176;   // 4 lanes stay usable
    constexpr int trackMinHeight = 150;    // name line, a strip of waveform, transport
    constexpr int padding       = 20;
    constexpr int headerHeight  = 64;
    constexpr int footerHeight  = 36;
    constexpr int cardsHeight   = 206;
    constexpr int gap           = 12;

    juce::String formatTime (double seconds)
    {
        const auto total = juce::jmax (0, (int) seconds);
        return juce::String (total / 60) + ":" + juce::String (total % 60).paddedLeft ('0', 2);
    }

    juce::String percent (int part, int whole)
    {
        return whole > 0 ? juce::String (juce::roundToInt (100.0 * part / whole)) + "%" : juce::String ("-");
    }

    juce::String shortBuildId()
    {
        const juce::String id { QSTEM_BUILD_ID };
        return id.length() > 7 ? id.substring (0, 7) : id;
    }

    void drawPanel (juce::Graphics& g, juce::Rectangle<int> area)
    {
        const auto r = area.toFloat();
        g.setColour (panel);
        g.fillRoundedRectangle (r, cornerRadius);
        g.setColour (border);
        g.drawRoundedRectangle (r.reduced (0.5f), cornerRadius, 1.0f);
    }
}

//==============================================================================
QStemEditor::QStemEditor (QStemProcessor& p)
    : AudioProcessorEditor (&p),
     #if JucePlugin_Enable_ARA
      AudioProcessorEditorARAExtension (&p),
     #endif
      processor (p), session (p.getSession()), queue (p.getQueue())
{
    setLookAndFeel (&lookAndFeel);
    setTitle ("Q Stem");

    QStemLookAndFeel::makePrimary (openButton);
    openButton.setTooltip ("Open a WAV, AIFF, FLAC or MP3 file (or drag one onto this window)");
    openButton.onClick = [this] { if (onClip()) loadClipFromDaw(); else chooseTrack(); };
    if (onClip())
    {
        // On a clip in Studio One / Studio Pro: Q Stem works on that clip.
        openButton.setButtonText ("Load clip");
        openButton.setTooltip ("Load the clip selected in your DAW (Q Stem reads it directly: no export needed)");
       #if JucePlugin_Enable_ARA
        if (auto* view = getARAEditorView())
            view->addListener (this);
        stemsPanel.onClipChoice = [this] (StemsPanel::ClipChoice choice) { sendToClip (choice); };
        // A reopened song rebuilds its clips' stems in the background: hear about it.
        if (auto* dc = documentController())
        {
            watchedStore = dc->getClipStemsShared();
            watchedStore->addListener (this);
        }
       #endif
        if (session.getState().stage == TrackSession::Stage::empty)
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<QStemEditor> (this)]
                                             { if (safe != nullptr) safe->loadClipFromDaw(); });
    }
    addAndMakeVisible (openButton);

    compareButton.setTooltip ("Analyse a whole folder and compare with the BPM/key tags already in the files. "
                              "Saves a report to your Desktop. Files are not changed.");
    compareButton.onClick = [this] { chooseFolderToCompare(); };
    addAndMakeVisible (compareButton);
    compareButton.setVisible (! onClip());   // folder tools belong to the app, not a clip

    playButton.setTooltip (isStandalone() ? "Play / pause the track (Space)" : "Play / pause the track through this plugin's output");
    playButton.onClick = [this] { togglePlayback(); };
    addAndMakeVisible (playButton);

    // Preview volume: -60 dB (silent) to +6 dB, double-click resets to 0 dB.
    volumeSlider.setRange (TrackSession::minVolumeDb, TrackSession::maxVolumeDb, 0.5);
    volumeSlider.setSkewFactorFromMidPoint (-12.0);   // finer control around normal levels
    volumeSlider.setDoubleClickReturnValue (true, TrackSession::startVolumeDb);
    volumeSlider.setValue (session.getPreviewVolumeDb(), juce::dontSendNotification);
    volumeSlider.setTitle ("Preview volume");
    volumeSlider.setTooltip ("Preview volume (double-click to reset to 0 dB)");
    volumeSlider.textFromValueFunction = [] (double db)
    {
        return db <= TrackSession::minVolumeDb ? juce::String ("Muted") : juce::String (db, 1) + " dB";
    };
    volumeSlider.onValueChange = [this]
    {
        session.setPreviewVolumeDb (volumeSlider.getValue());
        repaint (volumeLabelArea);
    };
    addAndMakeVisible (volumeSlider);

    cancelBatchButton.onClick = [this] { session.getBatchCompare().cancel(); };

    stopQueueButton.setTooltip ("Stop the batch now (cancels the track being separated; the rest stay in the list)");
    stopQueueButton.onClick = [this] { queue.stop(); };
    addChildComponent (stopQueueButton);
    queueListButton.setTooltip ("The batch: every track and how it went, plus the report");
    queueListButton.onClick = [this] { showQueueList(); };
    addChildComponent (queueListButton);
    queue.addChangeListener (this);
    addChildComponent (cancelBatchButton);

    openReportButton.setTooltip ("Open the comparison report (CSV, opens in Excel or Sheets)");
    openReportButton.onClick = [this]
    {
        const auto report = session.getBatchCompare().getProgress().reportFile;
        if (report.existsAsFile() && ! report.startAsProcess())
            report.revealToUser();
    };
    addChildComponent (openReportButton);

    waveform.onSeek = [this] (double seconds) { session.setPositionSeconds (seconds); };

    for (auto* b : { &waveformViewButton, &spectrogramViewButton })
    {
        b->setClickingTogglesState (true);
        b->setRadioGroupId (4201);
        b->setConnectedEdges (b == &waveformViewButton ? juce::Button::ConnectedOnRight : juce::Button::ConnectedOnLeft);
        addChildComponent (*b);
    }
    waveformViewButton.setTooltip ("Show the track and stems as waveforms");
    spectrogramViewButton.setTooltip ("Show the track and stems as spectrograms (frequency up, time across, level as colour), like RX");
    waveformViewButton.onClick    = [this] { if (waveformViewButton.getToggleState())    setViewMode (WaveformView::Mode::waveform, true); };
    spectrogramViewButton.onClick = [this] { if (spectrogramViewButton.getToggleState()) setViewMode (WaveformView::Mode::spectrogram, true); };
    setViewMode (WaveformView::getSavedMode(), false);
    addChildComponent (waveform);
    addAndMakeVisible (leftMeter);
    addAndMakeVisible (rightMeter);

    bpmCard.onMultiplierChanged = [this] (double m) { session.setBpmMultiplier (m); };
    tagsCard.onWrite = [this] { confirmAndWriteTags(); };
    tagsCard.onNotationChanged = [this] (TagIO::KeyNotation n) { session.setKeyNotation (n); };
    addAndMakeVisible (bpmCard);
    addAndMakeVisible (keyCard);
    addAndMakeVisible (tagsCard);
    addAndMakeVisible (stemsPanel);

    session.addChangeListener (this);
    session.getBatchCompare().addChangeListener (this);

    // Space bar play/pause only in the standalone app: inside a DAW the
    // space bar belongs to the DAW's own transport.
    setWantsKeyboardFocus (isStandalone());

    setResizable (true, true);
    // Shrinks down to a DAW's editor panel (e.g. Studio One's, when Q Stem is on
    // a clip): below the full layout the analysis cards fold into one line and
    // the panels share what's left (see resized()). Up to an 8K screen.
    setResizeLimits (minEditorWidth, minEditorHeight, 7680, 4320);
    setSize (defaultWidth, defaultHeight);

    refreshFromSession();
    startTimerHz (30);
}

QStemEditor::~QStemEditor()
{
    stopTimer();
    session.removeChangeListener (this);
    session.getBatchCompare().removeChangeListener (this);
   #if JucePlugin_Enable_ARA
    if (auto* view = getARAEditorView())
        view->removeListener (this);
    if (watchedStore != nullptr)
        watchedStore->removeListener (this);
   #endif
    queue.removeChangeListener (this);
    setLookAndFeel (nullptr);
}

void QStemEditor::setViewMode (WaveformView::Mode mode, bool save)
{
    if (save)
        WaveformView::saveMode (mode);
    waveformViewButton.setToggleState (mode == WaveformView::Mode::waveform, juce::dontSendNotification);
    spectrogramViewButton.setToggleState (mode == WaveformView::Mode::spectrogram, juce::dontSendNotification);
    waveform.setMode (mode);
    stemsPanel.setViewMode (mode);
}

bool QStemEditor::onClip() const
{
   #if JucePlugin_Enable_ARA
    return isARAEditorView() || processor.isOnClip();
   #else
    return false;
   #endif
}

#if JucePlugin_Enable_ARA
juce::ARAPlaybackRegion* QStemEditor::clipToLoad() const
{
    // 1. What's selected in the DAW
    if (auto* view = getARAEditorView())
    {
        const auto& selected = view->getViewSelection().getPlaybackRegions<juce::ARAPlaybackRegion>();
        if (! selected.empty())
            return selected.front();
    }
    // 2. The clip(s) this instance plays
    if (auto* renderer = processor.getPlaybackRenderer())
    {
        const auto& regions = renderer->getPlaybackRegions();
        if (! regions.empty())
            return regions.front();
    }
    return nullptr;
}

void QStemEditor::onNewSelection (const juce::ARAViewSelection& selection)
{
    // Don't switch clips under a running separation; just show what Load clip would do.
    const auto& regions = selection.getPlaybackRegions<juce::ARAPlaybackRegion>();
    if (regions.empty())
        return;
    const auto* region = regions.front();
    const auto name = juce::String (juce::CharPointer_UTF8 (region->getAudioModification()->getAudioSource()->getName() != nullptr
                                                                ? region->getAudioModification()->getAudioSource()->getName() : ""));
    if (juce::String::toHexString ((juce::pointer_sized_int) region) != loadedClipKey)
        showTransientStatus ("Selected in the DAW: " + (name.isNotEmpty() ? name : juce::String ("a clip")) + ". Click Load clip to open it.");
}
#endif

QStemARA::DocumentController* QStemEditor::documentController() const
{
    if (auto* view = getARAEditorView())
        return QStemARA::DocumentController::of (view->getDocumentController());
    if (auto* renderer = processor.getPlaybackRenderer())
        return QStemARA::DocumentController::of (renderer->getDocumentController());
    return nullptr;
}

juce::ARAAudioModification* QStemEditor::findLoadedModification() const
{
    auto* dc = documentController();
    if (dc == nullptr || loadedModificationID.empty())
        return nullptr;
    for (auto* source : dc->getDocument()->getAudioSources())
        for (auto* modification : source->getAudioModifications())
            if (modification->getPersistentID() == loadedModificationID)
                return modification;
    return nullptr;
}

void QStemEditor::adoptClipStemsIfAny()
{
    if (! adoptAfterLoad)
        return;
    const auto& state = session.getState();
    const auto& sep = session.getSeparation();
    if (! state.isClip || (state.stage != TrackSession::Stage::analysing && state.stage != TrackSession::Stage::ready))
        return;   // not loaded yet
    if (sep.hasStems() || sep.isRunning())
    {
        adoptAfterLoad = false;   // separated (or separating) by hand: nothing to adopt
        return;
    }

    auto* dc = documentController();
    if (dc == nullptr || loadedModificationID.empty())
        return;

    // The song says this clip plays stems: show them (no need to separate again).
    if (auto saved = dc->getClipStems().get (loadedModificationID))
    {
        if (saved->stems != nullptr && saved->start == loadedClipStart && saved->length() == loadedClipLength
            && juce::approximatelyEqual (saved->sampleRate, loadedClipSampleRate))
        {
            juce::Array<juce::File> files;
            for (const auto& f : saved->files)
                files.add (juce::File (f));
            const juce::StringArray names { "drums", "bass", "other", "vocals" };
            adoptAfterLoad = false;
            session.adoptStems (saved->stems, names, files, saved->loweredDb, saved->gains);
            SeparationSafety::clipLog ("Editor: showing the clip's saved stems (" + saved->label + ")");
            showTransientStatus ("This clip plays: " + saved->label + " (from the song). Its stems are loaded.");
        }
        return;
    }

    // Not there (yet): a reopened song may still be loading its stem files; we
    // stay ready and adopt when clipStemsChanged() says they've arrived.
    if (const auto failure = dc->getClipStems().restoreFailure (loadedModificationID); failure.isNotEmpty())
    {
        adoptAfterLoad = false;
        showTransientStatus ("When the song was saved, this clip played stems, but " + failure.fromFirstOccurrenceOf ("\" ", false, false)
                             + ". It plays its original audio: separate it again and send it to the clip.");
    }
}

void QStemEditor::clipStemsChanged (const std::string& modificationID)
{
    if (modificationID != loadedModificationID)
        return;
    adoptClipStemsIfAny();
    refreshClipLabel();
}

void QStemEditor::refreshClipLabel()
{
    auto* dc = documentController();
    juce::String label ("Original");
    if (dc != nullptr && ! loadedModificationID.empty())
    {
        if (auto current = dc->getClipStems().get (loadedModificationID))
        {
            label = current->label;

            // Stems re-saved (new format / names): the song must point at the new files.
            const auto& sep = session.getSeparation();
            juce::StringArray files;
            for (const auto& f : sep.files)
                files.add (f.getFullPathName());
            if (session.getState().isClip && sep.hasStems() && session.getStemAudio() == current->stems && files != current->files)
            {
                if (! sep.mp3)
                {
                    auto updated = std::make_shared<ClipStems> (*current);
                    updated->files = files;
                    updated->loweredDb = sep.loweredDb;
                    dc->getClipStems().set (loadedModificationID, updated);
                }
                else if (! current->files.isEmpty()
                         && juce::File (current->files[0]).getParentDirectory().getFileName() != "For the song (lossless)")
                {
                    writeLosslessCopiesForSong();   // re-saved as MP3: the song needs lossless copies
                }
            }
        }
    }
    stemsPanel.setClipLabel (label);
}

void QStemEditor::writeLosslessCopiesForSong()
{
    auto* dc = documentController();
    const auto& sep = session.getSeparation();
    auto stems = session.getStemAudio();
    if (dc == nullptr)
        return;
    // MP3 stems aren't sample-exact, so the song can't rebuild the clip from
    // them: keep lossless copies (32-bit float WAV) next to them for that.
    if (! sep.files.isEmpty() && stems != nullptr)
    {
        const auto folder = sep.files[0].getParentDirectory().getChildFile ("For the song (lossless)");
        const auto mp3Files = sep.files;
        const auto rate = loadedClipSampleRate;
        const auto id = loadedModificationID;
        const auto lowered = sep.loweredDb;
        std::weak_ptr<void> alive = aliveToken;
        auto* dcPtr = dc;
        juce::Thread::launch ([stems, folder, mp3Files, rate, id, lowered, alive, dcPtr]
        {
            juce::StringArray written;
            folder.createDirectory();
            juce::WavAudioFormat wav;
            for (size_t i = 0; i < stems->size() && (int) i < mp3Files.size(); ++i)
            {
                const auto target = folder.getChildFile (mp3Files[(int) i].getFileNameWithoutExtension() + ".wav");
                auto copy = (*stems)[i];
                if (lowered > 0.0)
                    copy.applyGain (juce::Decibels::decibelsToGain ((float) -lowered));   // same level as the saved files
                target.deleteFile();
                std::unique_ptr<juce::OutputStream> out (new juce::FileOutputStream (target));
                bool ok = false;
                if (auto w = wav.createWriterFor (out, juce::AudioFormatWriterOptions{}.withSampleRate (rate)
                                                         .withNumChannels (copy.getNumChannels()).withBitsPerSample (32)
                                                         .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint)))
                    ok = w->writeFromAudioSampleBuffer (copy, 0, copy.getNumSamples()) && w->flush();
                if (ok)
                    written.add (target.getFullPathName());
            }
            juce::MessageManager::callAsync ([written, id, alive, dcPtr, stems]
            {
                if (alive.expired() || written.size() != (int) stems->size())
                    return;
                if (auto current = dcPtr->getClipStems().get (id); current != nullptr && current->stems == stems)
                {
                    auto updated = std::make_shared<ClipStems> (*current);
                    updated->files = written;
                    dcPtr->getClipStems().set (id, updated);
                    SeparationSafety::clipLog ("MP3 stems: lossless copies for the song in " + juce::File (written[0]).getParentDirectory().getFullPathName());
                }
            });
        });
    }
}

void QStemEditor::sendToClip (StemsPanel::ClipChoice choice)
{
    auto* dc = documentController();
    auto* modification = findLoadedModification();
    const auto& sep = session.getSeparation();
    auto stems = session.getStemAudio();
    if (dc == nullptr || modification == nullptr || ! session.getState().isClip)
    {
        showTransientStatus ("That clip isn't in the song any more: load a clip again.");
        return;
    }

    using Choice = StemsPanel::ClipChoice;
    if (choice == Choice::original)
    {
        dc->setClipStems (modification, nullptr);
        refreshClipLabel();
        showTransientStatus ("The clip plays its original audio again.");
        return;
    }
    if (stems == nullptr || stems->empty() || ! sep.hasStems())
    {
        showTransientStatus ("Separate the clip first.");
        return;
    }

    // One gain per stem, by name (drums, bass, other, vocals).
    auto clip = std::make_shared<ClipStems>();
    clip->stems = stems;
    clip->start = loadedClipStart;
    clip->sampleRate = loadedClipSampleRate;
    clip->loweredDb = sep.loweredDb;
    for (const auto& f : sep.files)
        clip->files.add (f.getFullPathName());

    for (int i = 0; i < sep.names.size(); ++i)
    {
        const auto name = sep.names[i].toLowerCase();
        float gain = 0.0f;
        switch (choice)
        {
            case Choice::vocals:       gain = name == "vocals" ? 1.0f : 0.0f; break;
            case Choice::drums:        gain = name == "drums"  ? 1.0f : 0.0f; break;
            case Choice::bass:         gain = name == "bass"   ? 1.0f : 0.0f; break;
            case Choice::other:        gain = name == "other"  ? 1.0f : 0.0f; break;
            case Choice::instrumental: gain = name == "vocals" ? 0.0f : 1.0f; break;
            case Choice::currentMix:
            {
                bool anySolo = false;
                for (int k = 0; k < sep.names.size(); ++k)
                    anySolo = anySolo || session.isStemSoloed (k);
                const auto audible = anySolo ? session.isStemSoloed (i) : ! session.isStemMuted (i);
                const auto db = session.getStemGainDb (i);
                gain = audible && db > TrackSession::minStemDb ? juce::Decibels::decibelsToGain ((float) db) : 0.0f;
                break;
            }
            case Choice::original: break;
        }
        clip->gains.push_back (gain);
    }

    clip->label = choice == Choice::vocals ? "Vocals" : choice == Choice::drums ? "Drums" : choice == Choice::bass ? "Bass"
                : choice == Choice::other ? "Other" : choice == Choice::instrumental ? "No vocals" : "Your mix";

    dc->setClipStems (modification, clip);
    refreshClipLabel();
    showTransientStatus ("The clip now plays: " + clip->label + " (saved with the song). Choose Original to undo.");

    if (sep.mp3)
        writeLosslessCopiesForSong();
}

void QStemEditor::loadClipFromDaw()
{
   #if JucePlugin_Enable_ARA
    if (session.getSeparation().isRunning())
    {
        showTransientStatus ("Wait for the separation to finish (or cancel it) before loading another clip.");
        return;
    }

    auto* region = clipToLoad();
    if (region == nullptr)
    {
        showTransientStatus ("Select a clip in your DAW, then click Load clip.");
        return;
    }

    auto* source = region->getAudioModification()->getAudioSource();
    const auto sourceName = juce::String (juce::CharPointer_UTF8 (source->getName() != nullptr ? source->getName() : ""));
    const auto regionName = juce::String (juce::CharPointer_UTF8 (region->getName() != nullptr ? region->getName() : ""));
    auto name = (regionName.isNotEmpty() ? regionName : sourceName).trim();
    for (const auto* ext : { ".wav", ".aif", ".aiff", ".flac", ".mp3", ".ogg", ".m4a" })
        if (name.endsWithIgnoreCase (ext))
            name = name.dropLastCharacters ((int) std::strlen (ext));
    if (name.isEmpty())
        name = "Clip";

    // The part of the source the clip shows on the timeline, so stems dropped
    // at the clip's start line up with it.
    const auto start = juce::jmax ((juce::int64) 0, (juce::int64) region->getStartInAudioModificationSamples());
    const auto end = juce::jmin ((juce::int64) source->getSampleCount(), (juce::int64) region->getEndInAudioModificationSamples());
    const auto sampleRate = source->getSampleRate();
    const auto channels = (int) source->getChannelCount();
    if (end <= start || sampleRate <= 0.0)
    {
        showTransientStatus ("That clip has no audio Q Stem can read.");
        return;
    }
    if (end - start > (juce::int64) (sampleRate * 15.0 * 60.0))
    {
        showTransientStatus ("That clip is longer than 15 minutes, Q Stem's limit.");
        return;
    }

    // The reader is made here (message thread) and only read on the loading thread.
    // Deleted on the message thread too (it listens to the ARA source there).
    std::shared_ptr<juce::ARAAudioSourceReader> reader (new juce::ARAAudioSourceReader (source), [] (juce::ARAAudioSourceReader* r)
    {
        if (juce::MessageManager::getInstanceWithoutCreating() != nullptr && ! juce::MessageManager::existsAndIsCurrentThread())
            juce::MessageManager::callAsync ([r] { delete r; });
        else
            delete r;
    });
    loadedClipKey = juce::String::toHexString ((juce::pointer_sized_int) region);
    loadedModificationID = region->getAudioModification()->getPersistentID();
    loadedClipStart = start;
    loadedClipLength = end - start;
    loadedClipSampleRate = sampleRate;
    adoptAfterLoad = true;

    session.loadClip (name, [reader, start, end, sampleRate, channels] (AudioFileLoader::LoadedAudio& out,
                                                                        const std::function<bool()>& shouldAbort)
    {
        const auto length = (int) (end - start);
        out.sampleRate = sampleRate;
        out.sourceChannels = channels;
        out.bitsPerSample = 32;
        out.formatName = "Clip from your DAW (ARA)";
        out.stereo.setSize (2, length);
        out.stereo.clear();

        constexpr int block = 1 << 16;
        juce::AudioBuffer<float> chunk (juce::jlimit (1, 2, channels), block);
        for (int done = 0; done < length; done += block)
        {
            if (shouldAbort())
                return juce::Result::fail ("Cancelled.");
            if (! reader->isValid())
                return juce::Result::fail ("The DAW changed or removed the clip while Q Stem was reading it. Try again.");
            const auto n = juce::jmin (block, length - done);
            if (! reader->read (&chunk, 0, n, start + done, true, channels > 1))
                return juce::Result::fail ("Couldn't read the clip's audio from the DAW. Try again.");
            out.stereo.copyFrom (0, done, chunk, 0, 0, n);
            out.stereo.copyFrom (1, done, chunk, channels > 1 ? 1 : 0, 0, n);
        }
        return juce::Result::ok();
    });
   #endif
}

bool QStemEditor::isStandalone() const
{
    return processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone;
}

//==============================================================================
void QStemEditor::changeListenerCallback (juce::ChangeBroadcaster*)
{
    refreshFromSession();
   #if JucePlugin_Enable_ARA
    if (onClip())
    {
        adoptClipStemsIfAny();
        refreshClipLabel();
    }
   #endif
}

void QStemEditor::refreshFromSession()
{
    const auto& state = session.getState();
    const auto hasAudio = state.overview != nullptr;

    waveform.setVisible (hasAudio);
    waveformViewButton.setVisible (hasAudio);
    spectrogramViewButton.setVisible (hasAudio);
    waveform.setOverview (state.overview, state.lengthSeconds);
    playButton.setEnabled (hasAudio);

    volumeSlider.setValue (session.getPreviewVolumeDb(), juce::dontSendNotification);

    bpmCard.update (state, session.getDisplayBpm());
    keyCard.update (state);
    tagsCard.update (state, session.getDisplayBpm(), session.getKeyNotation());
    stemsPanel.refresh();

    const auto& batch = session.getBatchCompare().getProgress();
    cancelBatchButton.setVisible (batch.running);
    openReportButton.setVisible (! batch.running && batch.reportFile.existsAsFile());

    const auto queueRunning = queue.isRunning();
    if (queueWasRunning && ! queueRunning)
        showTransientStatus (queue.summary() + juce::String::fromUTF8 ("  \xc2\xb7  report: ") + queue.getReportFile().getFileName());
    queueWasRunning = queueRunning;
    stopQueueButton.setVisible (queueRunning);
    queueListButton.setVisible (! queue.getItems().empty());
    compareButton.setEnabled (! batch.running && ! queueRunning);
    openButton.setEnabled (! queueRunning);

    resized();   // footer buttons may have appeared or gone
    repaint();
}

void QStemEditor::timerCallback()
{
    leftMeter.setLevel (processor.takePeakLevel (0));
    rightMeter.setLevel (processor.takePeakLevel (1));
    stemsPanel.updateMeters();

   #if JucePlugin_Enable_ARA
    // When a song opens with Q Stem's window already open, the window can be
    // up before ARA is fully connected or the song's stems have loaded. Check
    // about once a second until it's all in place.
    if (onClip() && ++clipCheckTicks >= 30)
    {
        clipCheckTicks = 0;
        if (watchedStore == nullptr)
            if (auto* dc = documentController())
            {
                watchedStore = dc->getClipStemsShared();
                watchedStore->addListener (this);
            }
        adoptClipStemsIfAny();
        refreshClipLabel();
    }
   #endif

    const auto playing = session.isPlaying();
    playButton.setButtonText (playing ? "Pause" : "Play");

    // ---- No sound? Play is on but the audio device isn't calling us.
    const auto now = juce::Time::getMillisecondCounterHiRes();
    if (playing && ! wasPlaying)
    {
        playStartedAt = now;
        restartTried = false;
    }
    wasPlaying = playing;

    const auto callbacks = processor.getCallbackCount();
    if (callbacks != lastCallbackCount)
    {
        lastCallbackCount = callbacks;
        lastCallbackAt = now;
        if (audioProblem.isNotEmpty())
        {
            audioProblem.clear();
            repaint (footerArea);
        }
    }
    else if (playing && now - juce::jmax (lastCallbackAt, playStartedAt) > 800.0
             && (audioProblem.isEmpty() || audioProblem.endsWith ("restarting it...")))
    {
        audioProblem = describeAudioProblem();
        repaint (footerArea);
    }

    const auto position = session.getPositionSeconds();
    waveform.setPlayheadSeconds (position);
    stemsPanel.setPlayheadSeconds (position);

    const auto& state = session.getState();
    const auto timeText = state.lengthSeconds > 0.0 ? formatTime (position) + " / " + formatTime (state.lengthSeconds)
                                                    : juce::String();
    if (timeText != lastTimeText)
    {
        lastTimeText = timeText;
        repaint (timeArea);
    }

    if (transientStatus.isNotEmpty() && juce::Time::getMillisecondCounter() > transientStatusUntil)
    {
        transientStatus.clear();
        repaint (footerArea);
    }
}

//==============================================================================
void QStemEditor::chooseTrack()
{
    const auto start = session.getState().file.existsAsFile()
                           ? session.getState().file.getParentDirectory()
                           : juce::File::getSpecialLocation (juce::File::userMusicDirectory);

    chooser = std::make_unique<juce::FileChooser> ("Open a track", start, AudioFileLoader::supportedWildcard());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safeThis = juce::Component::SafePointer<QStemEditor> (this)] (const juce::FileChooser& fc)
    {
        if (safeThis == nullptr)
            return;

        const auto file = fc.getResult();
        if (file.existsAsFile())
            safeThis->session.loadFile (file);
    });
}

void QStemEditor::chooseFolderToCompare()
{
    chooser = std::make_unique<juce::FileChooser> ("Choose a folder of tracks to compare",
                                                   juce::File::getSpecialLocation (juce::File::userMusicDirectory));
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [safeThis = juce::Component::SafePointer<QStemEditor> (this)] (const juce::FileChooser& fc)
    {
        if (safeThis == nullptr)
            return;

        const auto folder = fc.getResult();
        if (folder.isDirectory())
            safeThis->session.getBatchCompare().start (folder, true);
    });
}

void QStemEditor::confirmAndWriteTags()
{
    const auto& state = session.getState();
    if (state.stage != Stage::ready)
        return;

    const auto bpmText = TagIO::formatBpm (session.getDisplayBpm());
    const auto keyText = TagIO::formatKey (state.analysis.key.key, session.getKeyNotation());

    const auto options = juce::MessageBoxOptions()
                             .withIconType (juce::MessageBoxIconType::NoIcon)
                             .withTitle ("Write tags?")
                             .withMessage ("Write BPM " + bpmText + " and key " + keyText + " into \""
                                           + state.file.getFileName() + "\"?\n\n"
                                           "Only the BPM and key tags change. The audio and all other "
                                           "tags (artwork, cue points, comments) are left as they are.")
                             .withButton ("Write tags", 1)
                             .withButton ("Cancel", 0)
                             .withAssociatedComponent (this);

    juce::AlertWindow::showAsync (options, [safeThis = juce::Component::SafePointer<QStemEditor> (this)] (int result)
    {
        if (safeThis == nullptr || result != 1)
            return;

        const auto written = safeThis->session.writeTagsToFile();

        if (written.wasOk())
        {
            safeThis->showTransientStatus ("Tags written to " + safeThis->session.getState().file.getFileName());
        }
        else
        {
            juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                              .withIconType (juce::MessageBoxIconType::NoIcon)
                                              .withTitle ("Couldn't write tags")
                                              .withMessage (written.getErrorMessage())
                                              .withButton ("OK", 0)
                                              .withAssociatedComponent (safeThis.getComponent()),
                                          nullptr);
        }
    });
}

void QStemEditor::togglePlayback()
{
    session.setPlaying (! session.isPlaying());
}

void QStemEditor::showTransientStatus (const juce::String& message)
{
    transientStatus = message;
    transientStatusUntil = juce::Time::getMillisecondCounter() + 5000;
    repaint (footerArea);
}

bool QStemEditor::keyPressed (const juce::KeyPress& key)
{
    if (isStandalone() && key == juce::KeyPress::spaceKey && session.getState().overview != nullptr)
    {
        togglePlayback();
        return true;
    }

    return false;
}

//==============================================================================
bool QStemEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& path : files)
        if (AudioFileLoader::isSupportedFile (juce::File (path)))
            return true;

    return false;
}

void QStemEditor::fileDragEnter (const juce::StringArray&, int, int)
{
    dragHighlight = true;
    repaint();
}

void QStemEditor::fileDragExit (const juce::StringArray&)
{
    dragHighlight = false;
    repaint();
}

void QStemEditor::filesDropped (const juce::StringArray& files, int, int)
{
    dragHighlight = false;

    juce::Array<juce::File> dropped;
    int tracks = 0;
    for (const auto& path : files)
    {
        const juce::File file (path);
        if (file.isDirectory())
            tracks += 2;   // a folder always means a batch
        else if (AudioFileLoader::isSupportedFile (file))
            ++tracks;
        dropped.add (file);
    }

    // Standalone: several tracks, a folder, or anything while a batch runs
    // goes into the batch queue. Otherwise (and always in the plugin) the
    // first track is opened, as before.
    if (isStandalone() && (tracks > 1 || queue.isRunning()))
    {
        const auto added = queue.add (dropped);
        showTransientStatus (added > 0 ? "Added " + juce::String (added) + (added == 1 ? " track" : " tracks") + " to the batch"
                                       : juce::String ("No new audio files to add (already in the batch?)"));
    }
    else if (! queue.isRunning())
    {
        for (const auto& file : dropped)
        {
            if (AudioFileLoader::isSupportedFile (file))
            {
                session.loadFile (file);
                break;   // one track at a time
            }
        }
    }

    repaint();
}

void QStemEditor::showQueueList()
{
    juce::PopupMenu menu;
    menu.addSectionHeader (queue.summary());
    const auto& items = queue.getItems();
    for (size_t i = 0; i < items.size(); ++i)
    {
        const auto& item = items[i];
        auto status = SeparationQueue::statusName (item.status);
        if (item.status == SeparationQueue::Status::done && item.seconds > 0.0)
            status << ", " << juce::String (item.seconds, 0) << " s";
        if (item.status == SeparationQueue::Status::failed && item.note.isNotEmpty())
            status << ": " << item.note.substring (0, 80);
        juce::String label;
        label << (int) (i + 1) << ". " << item.file.getFileNameWithoutExtension() << "  -  " << status;
        menu.addItem ((int) i + 1, label, item.stemsFolder.isDirectory(), (int) i == queue.getCurrentIndex() && queue.isRunning());
    }
    menu.addSeparator();
    menu.addItem (10000, "Open the batch report (CSV)", queue.getReportFile().existsAsFile());
    menu.addItem (10001, "Tag the original tracks with BPM + key", true, SeparationQueue::getTagOriginals());

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&queueListButton),
                        [safe = juce::Component::SafePointer<QStemEditor> (this)] (int id)
    {
        if (safe == nullptr || id == 0)
            return;
        auto& q = safe->queue;
        if (id == 10000)
        {
            const auto report = q.getReportFile();
            if (report.existsAsFile() && ! report.startAsProcess())
                report.revealToUser();
        }
        else if (id == 10001)
        {
            SeparationQueue::setTagOriginals (! SeparationQueue::getTagOriginals());
        }
        else if (juce::isPositiveAndBelow (id - 1, (int) q.getItems().size()))
        {
            q.getItems()[(size_t) id - 1].stemsFolder.startAsProcess();   // open that track's stems folder
        }
    });
}

//==============================================================================
juce::String QStemEditor::describeTrackFormat() const
{
    const auto& s = session.getState();
    if (s.sampleRate <= 0.0)
        return {};

    juce::StringArray parts;
    parts.add (s.file.getFileExtension().substring (1).toUpperCase());
    auto khz = juce::String (s.sampleRate / 1000.0, 1);   // "44.1", "48.0"
    if (khz.endsWith (".0"))
        khz = khz.dropLastCharacters (2);
    parts.add (khz + " kHz");
    if (s.bitsPerSample > 0)
        parts.add (juce::String (s.bitsPerSample) + "-bit");
    parts.add (s.sourceChannels == 1 ? "Mono" : (s.sourceChannels == 2 ? "Stereo" : juce::String (s.sourceChannels) + " channels"));
    parts.add (formatTime (s.lengthSeconds));

    // Damaged files load anyway; say so, so odd results can be explained.
    if (s.truncated)
        parts.add ("file ends early (damaged?)");
    if (s.skippedSeconds > 0.0)
        parts.add (juce::String (juce::roundToInt (s.skippedSeconds)) + " s unreadable, played as silence");

    return parts.joinIntoString (juce::String::fromUTF8 ("  \xc2\xb7  "));
}

juce::String QStemEditor::outputDescription() const
{
   #if JucePlugin_Build_Standalone
    if (isStandalone())
        if (auto* holder = juce::StandalonePluginHolder::getInstance())
        {
            if (auto* device = holder->deviceManager.getCurrentAudioDevice())
                return device->getName() + ", " + juce::String (device->getCurrentSampleRate() / 1000.0, 1) + " kHz ("
                       + device->getTypeName() + ")";
            return "none selected";
        }
   #endif
    return {};
}

juce::String QStemEditor::describeAudioProblem()
{
   #if JucePlugin_Build_Standalone
    if (isStandalone())
    {
        if (auto* holder = juce::StandalonePluginHolder::getInstance())
        {
            auto& devices = holder->deviceManager;
            auto* device = devices.getCurrentAudioDevice();

            if (device == nullptr)
                return "No sound: no audio output is selected. Click Options (top left) > Audio/MIDI Settings and pick your interface.";

            const auto name = device->getName();

            // One automatic retry: reopen the same device.
            if (! restartTried)
            {
                restartTried = true;
                devices.closeAudioDevice();
                devices.restartLastAudioDevice();
                lastCallbackAt = juce::Time::getMillisecondCounterHiRes();
                return "No sound from " + name + ": restarting it...";
            }

            return "No sound: " + name + " isn't running for Q Stem. It may be in use by another program "
                   "(e.g. Studio Pro on the same ASIO driver): close that, or pick the output again in "
                   "Options (top left) > Audio/MIDI Settings.";
        }
    }
   #endif

    return "No sound: the host isn't processing audio for Q Stem. Make sure the audio engine is running "
           "and the track Q Stem is on is playing out.";
}

juce::String QStemEditor::statusText() const
{
    if (audioProblem.isNotEmpty())
        return audioProblem;

    if (transientStatus.isNotEmpty())
        return transientStatus;

    if (queue.isRunning())
        return queue.summary();

    const auto& batch = session.getBatchCompare().getProgress();

    if (batch.running)
        return batch.total > 0 ? "Comparing " + juce::String (batch.done + 1) + " of " + juce::String (batch.total)
                                     + ": " + batch.currentFileName
                               : juce::String ("Finding tracks...");

    if (batch.error.isNotEmpty())
        return batch.error;

    if (batch.reportFile.existsAsFile() || batch.cancelled)
    {
        const auto& s = batch.summary;
        juce::String text = (batch.cancelled ? "Stopped after " : "Compared ") + juce::String (s.analysed) + " tracks";

        if (s.withKeyTag > 0)
            text << ". Key matches tags: " << percent (s.same, s.withKeyTag)
                 << " (close: " << percent (s.fifth + s.relative + s.parallel, s.withKeyTag) << ")";
        else
            text << ". No key tags to compare with";

        if (s.withBpmTag > 0)
            text << ". BPM matches: " << percent (s.bpmMatch, s.withBpmTag);

        if (s.failed > 0)
            text << ". " << s.failed << " couldn't be read";

        return text + ".";
    }

    const auto& state = session.getState();
    switch (state.stage)
    {
        case Stage::loading:   return "Loading " + state.file.getFileName() + "...";
        case Stage::analysing: return "Analysing BPM and key...";
        case Stage::failed:    return "Couldn't open the track.";
        case Stage::ready:
            return "Ready." + juce::String (isStandalone() ? " Space bar plays and pauses.  Output: " + outputDescription() : juce::String());
        case Stage::empty:     break;
    }

    return "Drop a track onto the window, or click Open track.";
}

//==============================================================================
void QStemEditor::paint (juce::Graphics& g)
{
    g.fillAll (background);
    const auto& state = session.getState();

    // ---- Header ------------------------------------------------------------
    {
        auto area = headerArea.reduced (padding, 0);
        const auto wordmarkFont = font (28.0f, true);
        juce::AttributedString wordmark;
        wordmark.append ("Q", wordmarkFont, accent);
        wordmark.append (" Stem", wordmarkFont, textPrimary);
        wordmark.setJustification (juce::Justification::centredLeft);
        wordmark.draw (g, area.removeFromLeft (140).toFloat());

        g.setColour (textSecondary);
        g.setFont (font (13.5f));
        g.drawText ("Stem separation and key analysis", area.removeFromLeft (260), juce::Justification::centredLeft);

        g.setColour (border);
        g.drawHorizontalLine (headerArea.getBottom() - 1, 0.0f, (float) getWidth());
    }

    // ---- Track panel -------------------------------------------------------
    drawPanel (g, trackArea);

    if (state.stage == Stage::empty)
    {
        // Drop zone (above the transport row, which stays usable)
        const auto zone = trackArea.reduced (16, 12).withTrimmedBottom (transportArea.getHeight() + 10).toFloat();
        juce::Path outline;
        outline.addRoundedRectangle (zone, 10.0f);
        const float dashes[] = { 6.0f, 5.0f };
        juce::Path dashed;
        juce::PathStrokeType (1.5f).createDashedStroke (dashed, outline, dashes, 2);
        g.setColour (dragHighlight ? accent : border.brighter (0.3f));
        g.fillPath (dashed);

        auto text = zone.toNearestInt();
        g.setColour (textPrimary);
        g.setFont (font (20.0f, true));
        g.drawText ("Drop a track here", text.withTrimmedBottom (28), juce::Justification::centred);
        g.setColour (textSecondary);
        g.setFont (font (14.0f));
        g.drawText ("or click Open track.  WAV, AIFF, FLAC and MP3.", text.withTrimmedTop (28), juce::Justification::centred);
    }
    else
    {
        // File name + format line
        auto info = trackInfoArea.withTrimmedRight (waveformViewButton.isVisible() ? 220 : 0);
        g.setColour (textPrimary);
        g.setFont (font (17.0f, true));
        g.drawText (state.file.getFileNameWithoutExtension(), info.removeFromTop (24), juce::Justification::centredLeft, true);
        g.setColour (textSecondary);
        g.setFont (font (13.0f));
        auto formatLine = describeTrackFormat();

        // Compact layout: the BPM/key cards are hidden, so the result goes here.
        if (compact && state.stage == Stage::ready)
        {
            juce::StringArray result;
            if (session.getDisplayBpm() > 0.0)
                result.add (TagIO::formatBpm (session.getDisplayBpm()) + " BPM");
            if (state.analysis.key.valid)
                result.add (TagIO::formatKey (state.analysis.key.key, TagIO::KeyNotation::standard) + " ("
                            + TagIO::formatKey (state.analysis.key.key, TagIO::KeyNotation::camelot) + ")");
            if (! result.isEmpty())
            {
                const auto dot = juce::String::fromUTF8 ("  \xc2\xb7  ");
                g.setColour (accent);
                g.setFont (font (14.0f, true));
                const auto text = result.joinIntoString (dot);
                const auto width = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), text) + 16;
                g.drawText (text, info.removeFromRight (width), juce::Justification::centredRight, false);
                g.setColour (textSecondary);
                g.setFont (font (13.0f));
            }
        }
        g.drawText (formatLine, info, juce::Justification::centredLeft, true);

        if (state.stage == Stage::failed)
        {
            auto msg = trackArea.reduced (24).withTrimmedTop (60);
            g.setColour (clip);
            g.setFont (font (15.0f, true));
            g.drawText ("Couldn't open this track", msg.removeFromTop (24), juce::Justification::centredLeft);
            drawWrappedText (g, state.error, msg.removeFromTop (60), font (14.0f), textPrimary);
        }
        else if (state.stage == Stage::loading)
        {
            g.setColour (textSecondary);
            g.setFont (font (15.0f));
            g.drawText ("Loading...", trackArea.withTrimmedTop (60), juce::Justification::centred);
        }

        // Time readout next to the play button
        g.setColour (textPrimary);
        g.setFont (font (14.0f));
        g.drawText (lastTimeText, timeArea, juce::Justification::centredLeft);
    }

    // Volume label + value (shown even before a track is loaded)
    {
        auto label = volumeLabelArea;
        g.setFont (font (13.0f));
        g.setColour (textSecondary);
        g.drawText ("Volume", label.removeFromLeft (54), juce::Justification::centredLeft);
        g.setColour (textPrimary);
        g.drawText (volumeSlider.getTextFromValue (volumeSlider.getValue()), label.removeFromRight (62),
                    juce::Justification::centredRight);
    }

    // ---- Footer ------------------------------------------------------------
    {
        g.setColour (border);
        g.drawHorizontalLine (footerArea.getY(), 0.0f, (float) getWidth());

        auto area = footerArea.reduced (padding, 0);
        g.setFont (font (12.5f));
        g.setColour (textSecondary);
        const auto versionText = "v" + juce::String (JucePlugin_VersionString) + "  (" + shortBuildId() + ")";
        g.drawText (versionText, area.removeFromRight (140), juce::Justification::centredRight);

        if (cancelBatchButton.isVisible())  area.removeFromRight (cancelBatchButton.getWidth() + 10);
        if (openReportButton.isVisible())   area.removeFromRight (openReportButton.getWidth() + 10);
        if (stopQueueButton.isVisible())    area.removeFromRight (stopQueueButton.getWidth() + 10);
        if (queueListButton.isVisible())    area.removeFromRight (queueListButton.getWidth() + 10);

        g.setFont (font (13.5f));
        g.setColour (audioProblem.isNotEmpty() || session.getState().stage == Stage::failed
                         || session.getBatchCompare().getProgress().error.isNotEmpty()
                         ? clip : textPrimary);
        g.drawText (statusText(), area, juce::Justification::centredLeft, true);
    }
}

void QStemEditor::paintOverChildren (juce::Graphics& g)
{
    if (dragHighlight)
    {
        g.setColour (accent);
        g.drawRect (getLocalBounds(), 3);
    }
}

void QStemEditor::resized()
{
    auto area = getLocalBounds();

    // Full layout needs about 800 px of height; below that, "compact": smaller
    // header and margins, the BPM/key/tags cards fold into the track line, and
    // the stems panel and waveform share the rest (stems keep priority).
    const auto fullHeight = headerHeight + footerHeight + 2 * padding + cardsHeight + gap + stemsHeight + gap + 180;
    compact = getHeight() < fullHeight;
    const auto pad = compact ? 10 : padding;
    const auto space = compact ? 8 : gap;

    headerArea = area.removeFromTop (compact ? 48 : headerHeight);
    footerArea = area.removeFromBottom (footerHeight);

    // Header buttons, right-aligned
    {
        auto buttons = headerArea.reduced (pad, compact ? 8 : 14);
        openButton.setBounds (buttons.removeFromRight (140));
        buttons.removeFromRight (10);
        compareButton.setBounds (buttons.removeFromRight (160));
    }

    // Footer buttons, left of the version text
    {
        auto buttons = footerArea.reduced (padding, 5);
        buttons.removeFromRight (140 + 10);
        cancelBatchButton.setBounds (buttons.removeFromRight (80));
        if (cancelBatchButton.isVisible())
            buttons.removeFromRight (10);
        openReportButton.setBounds (buttons.removeFromRight (110));
        if (openReportButton.isVisible())
            buttons.removeFromRight (10);
        stopQueueButton.setBounds (buttons.removeFromRight (100));
        if (stopQueueButton.isVisible())
            buttons.removeFromRight (10);
        queueListButton.setBounds (buttons.removeFromRight (80));
    }

    area.reduce (pad, pad);

    // Cards row (full layout only)
    bpmCard.setVisible (! compact);
    keyCard.setVisible (! compact);
    tagsCard.setVisible (! compact);
    if (! compact)
    {
        auto cards = area.removeFromBottom (cardsHeight);
        area.removeFromBottom (gap);
        const auto cardWidth = (cards.getWidth() - 2 * gap) / 3;
        bpmCard.setBounds (cards.removeFromLeft (cardWidth));
        cards.removeFromLeft (gap);
        keyCard.setBounds (cards.removeFromLeft (cardWidth));
        cards.removeFromLeft (gap);
        tagsCard.setBounds (cards);
    }

    // Stems panel, between the track and the cards
    const auto stemsSpace = compact ? juce::jlimit (compactStemsMin, stemsHeight, area.getHeight() - trackMinHeight - space)
                                    : stemsHeight;
    stemsPanel.setBounds (area.removeFromBottom (stemsSpace));
    area.removeFromBottom (space);

    // Track panel
    trackArea = area;
    auto inner = trackArea.reduced (16, compact ? 8 : 12);
    trackInfoArea = inner.removeFromTop (compact ? 38 : 44);
    {
        auto viewButtons = trackInfoArea.withTrimmedTop (8).withTrimmedBottom (8);
        spectrogramViewButton.setBounds (viewButtons.removeFromRight (110));
        waveformViewButton.setBounds (viewButtons.removeFromRight (90));
    }
    inner.removeFromTop (6);

    transportArea = inner.removeFromBottom (compact ? 30 : 36);
    inner.removeFromBottom (compact ? 4 : 8);
    waveform.setBounds (inner);

    auto transport = transportArea;
    playButton.setBounds (transport.removeFromLeft (90));
    transport.removeFromLeft (14);
    timeArea = transport.removeFromLeft (120);

    auto meters = transport.removeFromRight (juce::jmin (260, transport.getWidth() / 3));
    leftMeter.setBounds (meters.removeFromTop (meters.getHeight() / 2).reduced (0, 1));
    rightMeter.setBounds (meters.reduced (0, 1));

    // Volume: "Volume" label, slider, value readout
    transport.removeFromRight (24);
    auto volume = transport.removeFromRight (juce::jmin (300, transport.getWidth()));
    volumeLabelArea = volume;
    volumeSlider.setBounds (volume.withTrimmedLeft (58).withTrimmedRight (66));
}
