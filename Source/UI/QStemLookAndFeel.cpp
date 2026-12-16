#include "QStemLookAndFeel.h"
#include "Theme.h"

using namespace QStemTheme;

QStemLookAndFeel::QStemLookAndFeel()
{
    // Base colour scheme for everything we don't draw ourselves.
    setColourScheme ({ background,          // windowBackground
                       panel,               // widgetBackground
                       panelRaised,         // menuBackground
                       border,              // outline
                       textPrimary,         // defaultText
                       panelRaised,         // defaultFill
                       background,          // highlightedText
                       accent,              // highlightedFill
                       textPrimary });      // menuText

    setColour (juce::TextButton::buttonColourId,   panelRaised);
    setColour (juce::TextButton::buttonOnColourId, panelRaised);
    setColour (juce::TextButton::textColourOffId,  textPrimary);
    setColour (juce::TextButton::textColourOnId,   accent);

    setColour (juce::ComboBox::backgroundColourId, panelRaised);
    setColour (juce::ComboBox::outlineColourId,    border);
    setColour (juce::ComboBox::textColourId,       textPrimary);
    setColour (juce::ComboBox::arrowColourId,      textSecondary);

    setColour (juce::PopupMenu::backgroundColourId,            panelRaised);
    setColour (juce::PopupMenu::textColourId,                  textPrimary);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, accent.withAlpha (0.25f));
    setColour (juce::PopupMenu::highlightedTextColourId,       textPrimary);

    setColour (juce::Slider::backgroundColourId, panelRaised.brighter (0.15f));
    setColour (juce::Slider::trackColourId,      accent);
    setColour (juce::Slider::thumbColourId,      textPrimary);

    setColour (juce::AlertWindow::backgroundColourId, panel);
    setColour (juce::AlertWindow::textColourId,       textPrimary);
    setColour (juce::AlertWindow::outlineColourId,    border);
}

void QStemLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour&,
                                             bool isMouseOverButton, bool isButtonDown)
{
    const auto bounds = button.getLocalBounds().toFloat().reduced (0.5f);
    const auto isPrimary = (bool) button.getProperties().getWithDefault ("primary", false);
    const auto isOn = button.getToggleState();

    // A disabled primary button looks like an ordinary disabled one, so it
    // never reads as clickable.
    const auto showAsPrimary = isPrimary && button.isEnabled();
    juce::Colour fill = showAsPrimary ? accent : panelRaised;

    // Toggle buttons with their own "on" colour (stem mute / solo).
    const auto onFill = button.getProperties()["onFill"];
    if (isOn && ! onFill.isVoid())
        fill = juce::Colour ((juce::uint32) (juce::int64) onFill);

    if (! button.isEnabled())
        fill = fill.withMultipliedAlpha (0.6f);
    else if (isButtonDown)
        fill = showAsPrimary ? fill.darker (0.15f) : fill.brighter (0.12f);
    else if (isMouseOverButton)
        fill = showAsPrimary ? fill.brighter (0.1f) : fill.brighter (0.06f);

    g.setColour (fill);
    g.fillRoundedRectangle (bounds, 5.0f);

    // Outline: accent when selected (toggle on) or keyboard-focused.
    if ((isOn && onFill.isVoid()) || button.hasKeyboardFocus (false))
    {
        g.setColour (accent);
        g.drawRoundedRectangle (bounds.reduced (0.5f), 5.0f, 1.5f);
    }
    else if (! showAsPrimary)
    {
        g.setColour (border);
        g.drawRoundedRectangle (bounds, 5.0f, 1.0f);
    }
}

void QStemLookAndFeel::makePrimary (juce::TextButton& button)
{
    button.getProperties().set ("primary", true);
    // Dark text on the bright accent: high contrast (about 11:1).
    button.setColour (juce::TextButton::textColourOffId, background);
    button.setColour (juce::TextButton::textColourOnId,  background);
}

void QStemLookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& button, bool, bool)
{
    const auto isPrimary = (bool) button.getProperties().getWithDefault ("primary", false);

    juce::Colour colour;
    if (! button.isEnabled())
        colour = textSecondary.withMultipliedAlpha (0.7f);
    else if (isPrimary)
        colour = background;                       // dark on accent
    else
        colour = ! button.getToggleState() ? textPrimary
                 : (button.getProperties().contains ("onFill") ? background   // dark on a coloured fill
                                                               : accent);

    g.setColour (colour);
    g.setFont (getTextButtonFont (button, button.getHeight()));
    g.drawFittedText (button.getButtonText(), button.getLocalBounds().reduced (6, 2),
                      juce::Justification::centred, 1);
}

juce::Font QStemLookAndFeel::getTextButtonFont (juce::TextButton&, int buttonHeight)
{
    return juce::Font (font (juce::jmin (15.0f, (float) buttonHeight * 0.5f), true));
}

void QStemLookAndFeel::drawComboBox (juce::Graphics& g, int width, int height, bool,
                                     int, int, int, int, juce::ComboBox& box)
{
    const auto bounds = juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height).reduced (0.5f);

    g.setColour (panelRaised);
    g.fillRoundedRectangle (bounds, 5.0f);
    g.setColour (box.hasKeyboardFocus (true) ? accent : border);
    g.drawRoundedRectangle (bounds, 5.0f, 1.0f);

    // Down arrow
    const auto arrowZone = juce::Rectangle<float> ((float) width - 24.0f, 0.0f, 16.0f, (float) height);
    juce::Path arrow;
    arrow.startNewSubPath (arrowZone.getCentreX() - 4.0f, arrowZone.getCentreY() - 2.0f);
    arrow.lineTo (arrowZone.getCentreX(), arrowZone.getCentreY() + 2.5f);
    arrow.lineTo (arrowZone.getCentreX() + 4.0f, arrowZone.getCentreY() - 2.0f);

    g.setColour (textSecondary);
    g.strokePath (arrow, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

juce::Font QStemLookAndFeel::getComboBoxFont (juce::ComboBox&)
{
    return juce::Font (font (14.0f));
}

juce::Font QStemLookAndFeel::getPopupMenuFont()
{
    return juce::Font (font (14.0f));
}
