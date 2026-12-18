#include "LevelMeter.h"
#include <juce_audio_basics/juce_audio_basics.h>   // juce::Decibels
#include "Theme.h"

namespace
{
    // Ballistics, tuned for a ~30 fps UI refresh.
    constexpr float releaseDbPerFrame = 0.8f;   // ~24 dB per second fall-off
    constexpr int   holdFramesTotal   = 45;     // ~1.5 s peak hold

    constexpr int labelWidth   = 22;
    constexpr int readoutWidth = 64;
}

LevelMeter::LevelMeter (const juce::String& channelName)
    : name (channelName)
{
    setTitle (channelName + " level meter");
    setHelpText ("Shows the peak level of audio passing through Q Stem. Click to reset the clip light.");
    setOpaque (false);
}

void LevelMeter::setLevel (float linearPeak)
{
    const auto newDb = juce::Decibels::gainToDecibels (linearPeak, minDb);

    if (linearPeak >= 1.0f)
        clipped = true;

    // Instant attack, smooth release.
    displayDb = newDb >= displayDb ? newDb
                                   : juce::jmax (newDb, displayDb - releaseDbPerFrame);

    if (newDb >= holdDb)
    {
        holdDb = newDb;
        holdFrames = holdFramesTotal;
    }
    else if (--holdFrames <= 0)
    {
        holdDb = juce::jmax (minDb, holdDb - releaseDbPerFrame);
    }

    repaint();
}

void LevelMeter::resetClip()
{
    clipped = false;
    holdDb  = minDb;
    repaint();
}

float LevelMeter::dbToProportion (float db) const noexcept
{
    return juce::jlimit (0.0f, 1.0f, (db - minDb) / (maxDb - minDb));
}

void LevelMeter::paint (juce::Graphics& g)
{
    auto area = getLocalBounds();

    if (! compact)
    {
        // Channel label ("L" / "R")
        g.setColour (QStemTheme::textSecondary);
        g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        g.drawText (name, area.removeFromLeft (labelWidth), juce::Justification::centredLeft);

        // Numeric readout
        const auto readoutArea = area.removeFromRight (readoutWidth);
        const auto readoutText = displayDb <= minDb ? juce::String ("-inf dB")
                                                    : juce::String (holdDb, 1) + " dB";
        g.setColour (clipped ? QStemTheme::clip : QStemTheme::textPrimary);
        g.setFont (juce::FontOptions (13.0f));
        g.drawText (readoutText, readoutArea, juce::Justification::centredRight);
    }

    // Bar track
    auto bar = area.reduced (0, 2).toFloat();
    g.setColour (QStemTheme::panelRaised);
    g.fillRoundedRectangle (bar, 3.0f);

    // Scale ticks every 12 dB plus -6 dB
    g.setColour (QStemTheme::border);
    for (auto db : { -48.0f, -36.0f, -24.0f, -12.0f, -6.0f })
    {
        const auto x = bar.getX() + bar.getWidth() * dbToProportion (db);
        g.drawVerticalLine (juce::roundToInt (x), bar.getY(), bar.getBottom());
    }

    // Level fill: green -> yellow -> red across the scale
    const auto fillWidth = bar.getWidth() * dbToProportion (displayDb);
    if (fillWidth > 0.5f)
    {
        juce::ColourGradient gradient (QStemTheme::ok, bar.getX(), 0.0f,
                                       QStemTheme::clip, bar.getRight(), 0.0f, false);
        gradient.addColour (dbToProportion (-12.0f), QStemTheme::ok);
        gradient.addColour (dbToProportion (-3.0f),  QStemTheme::warn);

        g.setGradientFill (gradient);
        g.fillRoundedRectangle (bar.withWidth (fillWidth), 3.0f);
    }

    // Peak-hold marker
    if (holdDb > minDb)
    {
        const auto x = bar.getX() + bar.getWidth() * dbToProportion (holdDb);
        g.setColour (QStemTheme::textPrimary);
        g.fillRect (juce::Rectangle<float> (x - 1.0f, bar.getY(), 2.0f, bar.getHeight()));
    }

    // Clip light at the right end of the bar
    if (clipped)
    {
        g.setColour (QStemTheme::clip);
        g.fillRoundedRectangle (bar.removeFromRight (6.0f), 2.0f);
    }
}
