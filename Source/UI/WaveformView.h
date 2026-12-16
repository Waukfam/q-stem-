#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "Engine/TrackSession.h"

/**
    Whole-track waveform with a playhead. Click or drag to move the playhead.
    The part already played is drawn brighter, like RX and most DJ software.
*/
class WaveformView final : public juce::Component
{
public:
    WaveformView();

    void setOverview (std::shared_ptr<const TrackSession::Overview>, double lengthSeconds);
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
    void seekTo (float x);
    float secondsToX (double seconds) const;

    std::shared_ptr<const TrackSession::Overview> overview;
    double lengthSeconds = 0.0;
    double playheadSeconds = 0.0;
    juce::Colour waveColour;
    bool showsRuler = true, dimmed = false;
    int rulerSpace() const noexcept                 { return showsRuler ? 16 : 0; }

    juce::Path cachedPath;   // rebuilt only when size or audio changes

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WaveformView)
};
