#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

/**
    Q Stem's look for standard JUCE widgets: dark, flat, rounded, with the
    teal accent reserved for primary actions and selected states.

    Mark a button as the primary action with QStemLookAndFeel::makePrimary().
*/
class QStemLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    QStemLookAndFeel();

    static void makePrimary (juce::TextButton&);

    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour& backgroundColour,
                               bool isMouseOverButton, bool isButtonDown) override;

    void drawButtonText (juce::Graphics&, juce::TextButton&, bool isMouseOverButton, bool isButtonDown) override;
    juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override;

    void drawComboBox (juce::Graphics&, int width, int height, bool isButtonDown,
                       int buttonX, int buttonY, int buttonW, int buttonH, juce::ComboBox&) override;

    juce::Font getComboBoxFont (juce::ComboBox&) override;
    juce::Font getPopupMenuFont() override;
};
