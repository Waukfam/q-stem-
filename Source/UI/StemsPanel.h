#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "Engine/TrackSession.h"
#include "WaveformView.h"
#include "LevelMeter.h"

/**
    The Stems panel (Milestone 2):

      header   Stems · status / progress · Drag all · Open folder · Separate
      lanes    Vocals / Drums / Bass / Other, each with
               mute (M), solo (S), its waveform, and a drag handle

    Dragging a handle drops that stem's WAV file into whatever is under the
    mouse: a Studio Pro track, the arrange view (new track), Explorer, ...
    "Drag all" drops all four at once.
*/
class StemsPanel final : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit StemsPanel (TrackSession&);
    ~StemsPanel() override;

    /** Mirror the session (call on every session change). */
    void refresh();
    /** Feeds the stem meters (call ~30 times a second). */
    void updateMeters();
    /** Waveform or spectrogram in every lane. */
    void setViewMode (WaveformView::Mode);
    void setPlayheadSeconds (double seconds);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    /** Drag source for one or more stem files. */
    class DragHandle final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        DragHandle (juce::String label, juce::String tooltipText);

        juce::Array<juce::File> files;
        void paint (juce::Graphics&) override;
        void mouseEnter (const juce::MouseEvent&) override   { repaint(); }
        void mouseExit (const juce::MouseEvent&) override    { repaint(); }
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override      { dragging = false; }

    private:
        juce::String label;
        bool dragging = false;
    };

    struct Lane
    {
        juce::String name;          // model's source name, e.g. "vocals"
        juce::String title;         // shown: "Vocals"
        juce::Colour colour;
        juce::TextButton mute { "M" }, solo { "S" };
        WaveformView wave;
        juce::Slider volume { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
        LevelMeter meter { {} };
        juce::Rectangle<int> volumeTextArea;
        std::unique_ptr<DragHandle> handle;
        juce::Rectangle<int> labelArea;
    };

    int sessionIndexOf (const Lane&) const;   // -1 before separation
    juce::String statusText() const;
    void showOptionsMenu();
    void chooseStemsFolder();
    std::unique_ptr<juce::FileChooser> folderChooser;

    TrackSession& session;

    juce::TextButton separateButton { "Separate stems" };
    juce::TextButton cancelButton   { "Cancel" };
    juce::TextButton folderButton   { "Folder" };
    juce::TextButton logButton      { "Log" };
    juce::TextButton optionsButton  { "Options" };
    juce::TextButton clipButton     { "Clip plays: Original" };   // on a DAW clip (ARA) only

public:
    /** What the clip on the DAW timeline can play (see QStemEditor::sendToClip). */
    enum class ClipChoice { original, vocals, drums, bass, other, instrumental, currentMix };
    /** Set by the editor when Q Stem is on a clip; shows the "Clip plays" button. */
    std::function<void (ClipChoice)> onClipChoice;
    void setClipLabel (const juce::String& whatTheClipPlays);

private:
    void showClipMenu();
    juce::ComboBox processorBox;
    juce::String crashNotice;   // shown after a GPU run restarted the PC
    DragHandle dragAll { "Drag all", "Drag all four stems into Studio Pro (one track each) or into a folder" };

    std::array<Lane, 4> lanes;
    juce::Rectangle<int> headerArea, statusArea, progressArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StemsPanel)
};
