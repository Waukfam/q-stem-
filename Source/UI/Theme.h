#pragma once

#include <juce_graphics/juce_graphics.h>

/**
    Q Stem visual theme.

    Dark, precise and uncluttered (RX-inspired). Text colours were chosen to
    meet WCAG AA contrast (4.5:1 or better) against the panel colour.
    Keep every colour in this one file so the whole UI can be re-skinned later.
*/
namespace QStemTheme
{
    // Surfaces
    inline const juce::Colour background  { 0xff0d1015 };
    inline const juce::Colour panel       { 0xff151a21 };
    inline const juce::Colour panelRaised { 0xff1b222b };
    inline const juce::Colour border      { 0xff2a323d };

    // Text
    inline const juce::Colour textPrimary   { 0xffe8edf2 };  // ~15:1 on panel
    inline const juce::Colour textSecondary { 0xffa3adb8 };  // ~7.6:1 on panel

    // Brand + state
    inline const juce::Colour accent      { 0xff3dd6c6 };    // Q Stem teal
    inline const juce::Colour ok          { 0xff4ade80 };
    inline const juce::Colour warn        { 0xfffacc15 };
    inline const juce::Colour clip        { 0xfff87171 };

    // Stem colours, reserved for the stem lanes in later milestones.
    inline const juce::Colour stemVocals  { 0xfff472b6 };
    inline const juce::Colour stemDrums   { 0xfffbbf24 };
    inline const juce::Colour stemBass    { 0xff60a5fa };
    inline const juce::Colour stemOther   { 0xffa78bfa };

    constexpr float cornerRadius = 6.0f;
}
