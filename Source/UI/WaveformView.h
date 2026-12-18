#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "Engine/TrackSession.h"

/**
    Whole-track waveform with a playhead. Click or drag to move the playhead.
    The part already played is drawn brighter, like RX and most DJ software.

    Spectrogram mode shows the same audio as an RX-style spectrogram (log
    frequency up, time across, level as colour), with frequency labels when
    the ruler is shown.
*/
class WaveformView final : public juce::Component
{
public:
    WaveformView();

    enum class Mode { waveform, spectrogram };

    void setOverview (std::shared_ptr<const TrackSession::Overview>, double lengthSeconds);
    void setMode (Mode);
    Mode getMode() const noexcept                   { return mode; }

    /** The shared setting for every view (main track + stem lanes). */
    static Mode getSavedMode();
    static void saveMode (Mode);

    /** Colour for a level 0..1 (black -> purple -> red -> orange -> yellow -> white). */
    static juce::Colour spectrogramColour (float level) noexcept;
    void setPlayheadSeconds (double seconds);

    /** Stem lanes use their own colour, no time ruler, and dim when muted. */
    void setWaveColour (juce::Colour);
    void setShowsRuler (bool);
    void setDimmed (bool);

    /** Called with the clicked position, in seconds. */
    std::function<void (double)> onSeek;

    void paint (juce::Graphics&) override;
    void resized() override                         { cachedPath.clear(); }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;

private:
    void rebuildPath();
    void rebuildSpectrogramImage();
    void paintSpectrogram (juce::Graphics&, juce::Rectangle<int> area, float playX);
    void seekTo (float x);
    float secondsToX (double seconds) const;

    std::shared_ptr<const TrackSession::Overview> overview;
    double lengthSeconds = 0.0;
    double playheadSeconds = 0.0;
    juce::Colour waveColour;
    bool showsRuler = true, dimmed = false;
    int rulerSpace() const noexcept                 { return showsRuler ? 16 : 0; }

    juce::Path cachedPath;   // rebuilt only when size or audio changes
    Mode mode = Mode::waveform;
    juce::Image spectrogramImage;   // one pixel per spectrogram cell
    juce::Image scaledSpectrogram;  // the same at the view's size (playhead repaints just blit it)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WaveformView)
};
