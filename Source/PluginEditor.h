#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include "ARA/QStemARA.h"
#include "UI/AnalysisCards.h"
#include "UI/LevelMeter.h"
#include "UI/QStemLookAndFeel.h"
#include "UI/StemsPanel.h"
#include "UI/WaveformView.h"

/**
    QStemEditor
    -----------
    Workspace (RX-inspired):

      header   Q Stem wordmark · Open track · Compare folder
      track    file name and format, waveform with playhead, play button, meters
      stems    Separate · progress · per-stem mute/solo/waveform/drag-to-DAW
      cards    BPM · Key · File tags
      footer   status (loading, errors, folder comparison progress) · version

    The editor holds no track data of its own. It mirrors the processor's
    TrackSession, so closing and reopening the window loses nothing.
*/
class QStemEditor final : public juce::AudioProcessorEditor,
                         #if JucePlugin_Enable_ARA
                          public juce::AudioProcessorEditorARAExtension,
                          private juce::ARAEditorView::Listener,
                          private ClipStemsStore::Listener,
                         #endif
                          public juce::FileDragAndDropTarget,
                          private juce::ChangeListener,
                          private juce::Timer
{
public:
    explicit QStemEditor (QStemProcessor&);
    ~QStemEditor() override;

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;

    // Drag and drop of audio files from Explorer
    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray&, int, int) override;
    void fileDragExit (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray& files, int, int) override;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;

    void refreshFromSession();
    void chooseTrack();
    void chooseFolderToCompare();
    void confirmAndWriteTags();
    void togglePlayback();
    void showTransientStatus (const juce::String& message);

    juce::String describeTrackFormat() const;
    juce::String statusText() const;
    bool isStandalone() const;

    QStemProcessor& processor;
    TrackSession& session;
    QStemLookAndFeel lookAndFeel;
    juce::TooltipWindow tooltips { this, 600 };

    juce::TextButton openButton    { "Open track..." };
    juce::TextButton compareButton { "Compare folder..." };
    juce::TextButton playButton    { "Play" };
    // View: waveform or RX-style spectrogram (main track + stem lanes)
    juce::TextButton waveformViewButton    { "Waveform" };
    juce::TextButton spectrogramViewButton { "Spectrogram" };
    void setViewMode (WaveformView::Mode, bool save);

    // ---- On a clip in the DAW (ARA) -------------------------------------------
    /** Loads the clip selected in the DAW (or the one this instance plays). */
    void loadClipFromDaw();
    bool onClip() const;
   #if JucePlugin_Enable_ARA
    void onNewSelection (const juce::ARAViewSelection&) override;
    juce::ARAPlaybackRegion* clipToLoad() const;
    juce::String loadedClipKey;                 // which region/source is loaded
    // The loaded clip, for "send to clip" (its ARA audio modification and where the stems start in it)
    std::string loadedModificationID;
    juce::int64 loadedClipStart = 0;
    double loadedClipSampleRate = 0.0;
    juce::ARAAudioModification* findLoadedModification() const;
    QStemARA::DocumentController* documentController() const;
    void sendToClip (StemsPanel::ClipChoice);
    void refreshClipLabel();
    void adoptClipStemsIfAny();      // after loading a clip that the song says plays stems
    void clipStemsChanged (const std::string& modificationID) override;
    std::shared_ptr<ClipStemsStore> watchedStore;   // kept alive while we listen
    bool adoptAfterLoad = false;
    int clipCheckTicks = 0;
    juce::int64 loadedClipLength = 0;
    /** MP3 stems can't rebuild a clip when the song reopens: write lossless copies for it. */
    void writeLosslessCopiesForSong();
    std::shared_ptr<int> aliveToken = std::make_shared<int> (0);
   #endif
    juce::TextButton cancelBatchButton { "Cancel" };
    juce::TextButton openReportButton  { "Open report" };
    // Batch separation (standalone)
    juce::TextButton queueListButton   { "Queue" };
    juce::TextButton stopQueueButton   { "Stop batch" };
    void showQueueList();
    SeparationQueue& queue;
    bool queueWasRunning = false;
    bool compact = false;   // short window (e.g. a DAW's editor panel): cards folded away

    juce::Slider volumeSlider { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };

    WaveformView waveform;
    LevelMeter leftMeter  { "L" };
    LevelMeter rightMeter { "R" };

    BpmCard bpmCard;
    KeyCard keyCard;
    TagsCard tagsCard;
    StemsPanel stemsPanel { session };

    std::unique_ptr<juce::FileChooser> chooser;

    // Layout areas, computed in resized() and drawn in paint().
    juce::Rectangle<int> headerArea, trackArea, trackInfoArea, transportArea, footerArea, timeArea, volumeLabelArea;

    bool dragHighlight = false;
    // No-sound detection: Play pressed but the audio device delivers no callbacks.
    juce::String audioProblem;
    juce::uint32 lastCallbackCount = 0;
    double lastCallbackAt = 0.0, playStartedAt = 0.0;
    bool wasPlaying = false, restartTried = false;
    juce::String describeAudioProblem();
    juce::String outputDescription() const;

    juce::String transientStatus;
    juce::uint32 transientStatusUntil = 0;
    juce::String lastTimeText;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (QStemEditor)
};
