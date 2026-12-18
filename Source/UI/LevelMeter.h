#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

/**
    A horizontal peak meter with a dB scale, peak-hold marker and clip light.

    The owner feeds it a linear peak value once per UI frame via setLevel().
    The meter handles its own ballistics (instant attack, smooth release),
    so the audio thread never has to care about how things look.
*/
class LevelMeter final : public juce::Component
{
public:
    explicit LevelMeter (const juce::String& channelName);

    /** Feed the latest linear peak (0..1, may exceed 1 when clipping). */
    void setLevel (float linearPeak);

    /** Clear the clip indicator. Also happens when the meter is clicked. */
    void resetClip();

    /** Compact: just the bar (no channel label, no dB readout), for stem lanes. */
    void setCompact (bool shouldBeCompact)          { compact = shouldBeCompact; repaint(); }

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override   { resetClip(); }

    static constexpr float minDb = -60.0f;
    static constexpr float maxDb = 0.0f;

private:
    float dbToProportion (float db) const noexcept;

    juce::String name;
    float displayDb  = minDb;   // smoothed level shown on screen
    float holdDb     = minDb;   // peak-hold marker
    int   holdFrames = 0;       // frames left before the hold marker falls
    bool  clipped    = false;
    bool  compact    = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LevelMeter)
};
