#include "AnalysisCards.h"
#include "QStemLookAndFeel.h"
#include "Theme.h"
#include "Engine/BatchCompare.h"

using namespace QStemTheme;
using Stage = TrackSession::Stage;

namespace
{
    constexpr int titleHeight = 30;

    juce::String confidenceWord (float c, float high, float medium)
    {
        return c >= high ? "High" : (c >= medium ? "Medium" : "Low");
    }

    juce::Colour confidenceColour (float c, float high, float medium)
    {
        return c >= high ? ok : (c >= medium ? warn : clip);
    }

    /** Placeholder text for cards before results exist. */
    juce::String waitingText (Stage stage)
    {
        switch (stage)
        {
            case Stage::loading:
            case Stage::analysing: return "Analysing...";
            case Stage::failed:    return "-";
            case Stage::empty:
            case Stage::ready:     break;
        }
        return "-";
    }

    void drawLine (juce::Graphics& g, juce::Rectangle<int>& area, const juce::String& label,
                   const juce::String& value, juce::Colour valueColour = textPrimary)
    {
        auto row = area.removeFromTop (22);
        g.setFont (font (13.5f));
        g.setColour (textSecondary);
        g.drawText (label, row.removeFromLeft (90), juce::Justification::centredLeft);
        g.setColour (valueColour);
        g.drawText (value, row, juce::Justification::centredLeft, true);
    }

    // Tempo confidence: >= 0.5 high, >= 0.25 medium.
    // Key: calibrated on Darel's full library (v0.1.4): "High" matched the
    // tags 83% of the time, "Medium" about 60%, "Low" about 37%.
    constexpr float tempoHigh = 0.5f, tempoMedium = 0.25f;
    constexpr float keyHigh   = 0.75f, keyMedium  = 0.25f;
}

//==============================================================================
Card::Card (juce::String titleText) : title (std::move (titleText))
{
    setTitle (title);
}

void Card::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    g.setColour (panel);
    g.fillRoundedRectangle (r, cornerRadius);
    g.setColour (border);
    g.drawRoundedRectangle (r.reduced (0.5f), cornerRadius, 1.0f);

    g.setColour (textSecondary);
    g.setFont (font (12.5f, true));
    g.drawText (title.toUpperCase(), getLocalBounds().reduced (16, 0).removeFromTop (titleHeight).withTrimmedTop (6),
                juce::Justification::centredLeft);
}

juce::Rectangle<int> Card::getContentArea() const
{
    return getLocalBounds().reduced (16, 0).withTrimmedTop (titleHeight + 2).withTrimmedBottom (12);
}

//==============================================================================
BpmCard::BpmCard() : Card ("BPM")
{
    halfButton.setButtonText (juce::String::fromUTF8 ("\xc2\xbd\xc3\x97"));   // "1/2x"
    normalButton.setButtonText (juce::String::fromUTF8 ("1\xc3\x97"));
    doubleButton.setButtonText (juce::String::fromUTF8 ("2\xc3\x97"));

    halfButton.setTitle ("Half time");
    normalButton.setTitle ("Detected tempo");
    doubleButton.setTitle ("Double time");

    halfButton.setTooltip ("Half time: use if the BPM reads twice as fast as it feels");
    doubleButton.setTooltip ("Double time: use if the BPM reads half as fast as it feels");

    const double multipliers[] = { 0.5, 1.0, 2.0 };
    juce::TextButton* buttons[] = { &halfButton, &normalButton, &doubleButton };

    for (int i = 0; i < 3; ++i)
    {
        auto* b = buttons[i];
        b->setClickingTogglesState (true);
        b->setRadioGroupId (1001);
        const auto m = multipliers[i];
        b->onClick = [this, b, m] { if (b->getToggleState() && onMultiplierChanged) onMultiplierChanged (m); };
        addAndMakeVisible (b);
    }

    normalButton.setToggleState (true, juce::dontSendNotification);
}

void BpmCard::update (const TrackSession::State& state, double displayBpm)
{
    stage = state.stage;
    valid = state.stage == Stage::ready && state.analysis.tempo.valid;
    bpm = displayBpm;
    confidence = state.analysis.tempo.confidence;

    const auto m = state.bpmMultiplier;
    halfButton.setToggleState   (m < 0.75,             juce::dontSendNotification);
    normalButton.setToggleState (m >= 0.75 && m <= 1.5, juce::dontSendNotification);
    doubleButton.setToggleState (m > 1.5,              juce::dontSendNotification);

    for (auto* b : { &halfButton, &normalButton, &doubleButton })
        b->setEnabled (valid);

    setDescription (valid ? TagIO::formatBpm (bpm) + " BPM" : juce::String ("No BPM yet"));
    repaint();
}

void BpmCard::paint (juce::Graphics& g)
{
    Card::paint (g);
    auto area = getContentArea();

    auto big = area.removeFromTop (56);
    g.setColour (valid ? textPrimary : textSecondary);
    g.setFont (font (valid ? 46.0f : 20.0f, valid));

    juce::String text;
    if (valid)                      text = TagIO::formatBpm (bpm);
    else if (stage == Stage::ready) text = "Not detected";
    else                            text = waitingText (stage);

    g.drawText (text, big, juce::Justification::centredLeft);

    if (valid)
    {
        area.removeFromTop (4);
        drawLine (g, area, "Confidence", confidenceWord (confidence, tempoHigh, tempoMedium),
                  confidenceColour (confidence, tempoHigh, tempoMedium));
    }
    else if (stage == Stage::ready)
    {
        drawWrappedText (g, "The track may be too short or have no steady beat.", area.removeFromTop (40),
                         font (13.0f), textSecondary);
    }
}

void BpmCard::resized()
{
    auto row = getContentArea().removeFromBottom (32);
    const auto w = 54;
    halfButton.setBounds (row.removeFromLeft (w));
    row.removeFromLeft (6);
    normalButton.setBounds (row.removeFromLeft (w));
    row.removeFromLeft (6);
    doubleButton.setBounds (row.removeFromLeft (w));
}

//==============================================================================
KeyCard::KeyCard() : Card ("Key") {}

void KeyCard::update (const TrackSession::State& state)
{
    stage = state.stage;
    key = state.analysis.key;

    setDescription (stage == Stage::ready && key.valid
                        ? key.key.standardName() + ", Camelot " + key.key.camelot()
                        : juce::String ("No key yet"));
    repaint();
}

void KeyCard::paint (juce::Graphics& g)
{
    Card::paint (g);
    auto area = getContentArea();
    const auto valid = stage == Stage::ready && key.valid;

    auto big = area.removeFromTop (56);

    if (! valid)
    {
        g.setColour (textSecondary);
        g.setFont (font (20.0f));
        g.drawText (stage == Stage::ready ? "Not detected" : waitingText (stage), big, juce::Justification::centredLeft);

        if (stage == Stage::ready)
            drawWrappedText (g, "No clear tonal content was found (for example, drums only).",
                             area.removeFromTop (40), font (13.0f), textSecondary);
        return;
    }

    // Camelot badge on the right, coloured by wheel position.
    const auto badgeText = key.key.camelot();
    const auto badge = big.removeFromRight (64).withSizeKeepingCentre (60, 36).toFloat();
    g.setColour (camelotColour (key.key.camelotNumber(), key.key.isMinor()));
    g.fillRoundedRectangle (badge, 8.0f);
    g.setColour (background);
    g.setFont (font (20.0f, true));
    g.drawText (badgeText, badge, juce::Justification::centred);

    g.setColour (textPrimary);
    g.setFont (font (32.0f, true));
    g.drawFittedText (key.key.standardName(), big, juce::Justification::centredLeft, 1, 0.8f);

    area.removeFromTop (4);
    drawLine (g, area, "Confidence", confidenceWord (key.confidence, keyHigh, keyMedium),
              confidenceColour (key.confidence, keyHigh, keyMedium));

    const auto rel = key.key.relative();
    drawLine (g, area, "Relative", rel.standardName() + "  (" + rel.camelot() + ")");

    if (std::abs (key.tuningCents) >= 10.0)
    {
        const auto cents = juce::roundToInt (std::abs (key.tuningCents));
        drawLine (g, area, "Tuning", juce::String (cents) + " cents " + (key.tuningCents < 0.0 ? "flat" : "sharp"));
    }
}

//==============================================================================
TagsCard::TagsCard() : Card ("File tags")
{
    notationBox.addItem ("Standard (Am)", 1);
    notationBox.addItem ("Camelot (8A)", 2);
    notationBox.setSelectedId (1, juce::dontSendNotification);
    notationBox.setTitle ("Key notation to write");
    notationBox.setTooltip ("How the key is written into the file's tags");
    notationBox.onChange = [this]
    {
        if (onNotationChanged)
            onNotationChanged (notationBox.getSelectedId() == 2 ? TagIO::KeyNotation::camelot
                                                                : TagIO::KeyNotation::standard);
    };
    addAndMakeVisible (notationBox);

    QStemLookAndFeel::makePrimary (writeButton);
    writeButton.setTooltip ("Write Q Stem's BPM and key into this file's tags (nothing else is changed)");
    writeButton.onClick = [this] { if (onWrite) onWrite(); };
    addAndMakeVisible (writeButton);
}

void TagsCard::update (const TrackSession::State& state, double bpm, TagIO::KeyNotation newNotation)
{
    stage = state.stage;
    tags = state.fileTags;
    displayBpm = bpm;
    keyValid = state.analysis.key.valid;
    key = state.analysis.key.key;
    notation = newNotation;

    notationBox.setSelectedId (notation == TagIO::KeyNotation::camelot ? 2 : 1, juce::dontSendNotification);

    isClip = state.isClip;
    const auto canWrite = ! isClip && stage == Stage::ready && keyValid && displayBpm > 0.0;
    writeButton.setEnabled (canWrite);
    notationBox.setEnabled (stage != Stage::empty);
    repaint();
}

void TagsCard::paint (juce::Graphics& g)
{
    Card::paint (g);
    auto area = getContentArea().withTrimmedBottom (40);

    if (stage == Stage::empty || stage == Stage::failed)
    {
        drawWrappedText (g, "Shows the BPM and key already in the file, and writes Q Stem's results into it.",
                         area.removeFromTop (60), font (13.5f), textSecondary);
        return;
    }

    if (stage != Stage::ready)
    {
        g.setColour (textSecondary);
        g.setFont (font (20.0f));
        g.drawText (waitingText (stage), area.removeFromTop (56), juce::Justification::centredLeft);
        return;
    }

    if (isClip)
    {
        drawWrappedText (g, "This is a clip in your DAW, so there's no file to tag. The stems carry the BPM and key "
                            "in their names and tags.", area.removeFromTop (80), font (13.5f), textSecondary);
        return;
    }

    // What's in the file now
    const auto hasBpm = tags.bpm.has_value();
    const auto hasKey = tags.key.has_value() || tags.rawKeyText.isNotEmpty();

    drawLine (g, area, "BPM in file", hasBpm ? TagIO::formatBpm (*tags.bpm) : juce::String ("none"),
              hasBpm ? textPrimary : textSecondary);
    drawLine (g, area, "Key in file", hasKey ? tags.rawKeyText : juce::String ("none"),
              hasKey ? textPrimary : textSecondary);

    // Comparison with Q Stem's result
    juce::StringArray differences;
    auto anyTag = false;

    if (hasBpm && displayBpm > 0.0)
    {
        anyTag = true;
        const auto agreement = BatchCompare::compareBpm (displayBpm, tags.bpm);
        if (agreement == BatchCompare::BpmAgreement::halfOrDouble) differences.add ("BPM is half/double");
        if (agreement == BatchCompare::BpmAgreement::different)    differences.add ("BPM differs");
    }

    if (tags.key.has_value() && keyValid)
    {
        anyTag = true;
        const auto relation = compareKeys (key, *tags.key);
        if (relation != KeyRelation::same)
            differences.add ("key differs (" + toString (relation) + ")");
    }

    auto row = area.removeFromTop (24);
    if (anyTag)
    {
        const auto matches = differences.isEmpty();
        const auto dot = row.removeFromLeft (14).withSizeKeepingCentre (8, 8).toFloat();
        g.setColour (matches ? ok : warn);
        g.fillEllipse (dot);
        row.removeFromLeft (6);
        g.setFont (font (13.5f));
        g.setColour (textPrimary);
        g.drawText (matches ? "Matches Q Stem" : differences.joinIntoString (", "), row, juce::Justification::centredLeft, true);
    }
    else
    {
        g.setFont (font (13.5f));
        g.setColour (textSecondary);
        g.drawText ("No BPM/key tags yet", row, juce::Justification::centredLeft, true);
    }
}

void TagsCard::resized()
{
    auto row = getContentArea().removeFromBottom (32);
    writeButton.setBounds (row.removeFromRight (juce::jmin (130, row.getWidth() / 2)));
    row.removeFromRight (8);
    notationBox.setBounds (row);
}
