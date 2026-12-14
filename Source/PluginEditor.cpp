#include "PluginEditor.h"
#include "UI/Theme.h"

namespace
{
    constexpr int defaultWidth  = 760;
    constexpr int defaultHeight = 470;
    constexpr int padding       = 20;
    constexpr int headerHeight  = 68;
    constexpr int footerHeight  = 32;
    constexpr int meterHeight   = 26;
    constexpr int rowHeight     = 24;

    // Any peak above this (~ -70 dBFS) counts as "audio is flowing".
    constexpr float signalThreshold = 0.0003f;

    juce::String shortBuildId()
    {
        const juce::String id { QSTEM_BUILD_ID };
        return id.length() > 7 ? id.substring (0, 7) : id;
    }

    void drawPanel (juce::Graphics& g, juce::Rectangle<int> area)
    {
        const auto r = area.toFloat();
        g.setColour (QStemTheme::panel);
        g.fillRoundedRectangle (r, QStemTheme::cornerRadius);
        g.setColour (QStemTheme::border);
        g.drawRoundedRectangle (r.reduced (0.5f), QStemTheme::cornerRadius, 1.0f);
    }
}

//==============================================================================
QStemEditor::QStemEditor (QStemProcessor& p)
    : AudioProcessorEditor (&p), processor (p)
{
    setTitle ("Q Stem");

    addAndMakeVisible (leftMeter);
    addAndMakeVisible (rightMeter);

    setResizable (true, true);
    setResizeLimits (640, 420, 1600, 1000);
    setSize (defaultWidth, defaultHeight);

    startTimerHz (30);
}

QStemEditor::~QStemEditor()
{
    stopTimer();
}

//==============================================================================
void QStemEditor::timerCallback()
{
    const auto left  = processor.takePeakLevel (0);
    const auto right = processor.takePeakLevel (1);

    leftMeter.setLevel (left);
    rightMeter.setLevel (right);

    // Only repaint the info panel when something it shows actually changed.
    auto infoChanged = false;

    if (! audioSeen && juce::jmax (left, right) > signalThreshold)
    {
        audioSeen = true;
        infoChanged = true;
    }

    // Sample rate / buffer size can change while the editor is open.
    const auto sampleRate = processor.getCurrentSampleRate();
    const auto blockSize  = processor.getCurrentBlockSize();

    if (! juce::exactlyEqual (sampleRate, shownSampleRate) || blockSize != shownBlockSize)
    {
        shownSampleRate = sampleRate;
        shownBlockSize  = blockSize;
        infoChanged = true;
    }

    if (infoChanged)
        repaint (infoArea);
}

juce::String QStemEditor::describeHost() const
{
    if (processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
        return "Standalone app";

    const juce::PluginHostType host;
    const juce::String description { host.getHostDescription() };

    // Newer hosts (e.g. Fender Studio Pro) may not be in JUCE's list yet,
    // so fall back to the host's executable name.
    if (description.isEmpty() || description == "Unknown")
        return juce::File (juce::PluginHostType::getHostPath()).getFileNameWithoutExtension();

    return description;
}

juce::Array<QStemEditor::InfoRow> QStemEditor::buildInfoRows() const
{
    const auto sampleRate = processor.getCurrentSampleRate();
    const auto blockSize  = processor.getCurrentBlockSize();

    const juce::String notRunning { "Not running yet" };

    juce::Array<InfoRow> rows;
    rows.add ({ "Host",        describeHost() });
    rows.add ({ "Format",      juce::AudioProcessor::getWrapperTypeDescription (processor.wrapperType) });
    rows.add ({ "Sample rate", sampleRate > 0.0 ? juce::String (sampleRate / 1000.0, 1) + " kHz" : notRunning });
    rows.add ({ "Buffer size", blockSize > 0 ? juce::String (blockSize) + " samples" : notRunning });
    rows.add ({ "Version",     juce::String (JucePlugin_VersionString) + "  (build " + shortBuildId() + ")" });
    return rows;
}

//==============================================================================
void QStemEditor::paint (juce::Graphics& g)
{
    g.fillAll (QStemTheme::background);

    // ---- Header: wordmark + tagline ---------------------------------------
    {
        auto area = headerArea.reduced (padding, 0);

        const juce::FontOptions wordmarkFont (30.0f, juce::Font::bold);
        juce::AttributedString wordmark;
        wordmark.append ("Q", wordmarkFont, QStemTheme::accent);
        wordmark.append (" Stem", wordmarkFont, QStemTheme::textPrimary);
        wordmark.setJustification (juce::Justification::centredLeft);
        wordmark.draw (g, area.removeFromLeft (200).toFloat());

        g.setColour (QStemTheme::textSecondary);
        g.setFont (juce::FontOptions (14.0f));
        g.drawText (juce::String::fromUTF8 ("Stem separation  \xc2\xb7  Key & BPM"), area, juce::Justification::centredRight);

        g.setColour (QStemTheme::border);
        g.drawHorizontalLine (headerArea.getBottom() - 1, 0.0f, (float) getWidth());
    }

    // ---- Status + system info panel ----------------------------------------
    drawPanel (g, infoArea);
    {
        auto area = infoArea.reduced (16, 12);

        // Status line with a coloured dot
        auto statusRow = area.removeFromTop (30);

        // In the standalone app, opening the window is the whole M0 test (its
        // audio input starts muted to avoid feedback), so it reads as "ready".
        const auto isStandalone = processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone;
        const auto isReady      = audioSeen || isStandalone;
        const auto statusColour = isReady ? QStemTheme::ok : QStemTheme::warn;
        const auto dot = statusRow.removeFromLeft (14).withSizeKeepingCentre (10, 10).toFloat();
        g.setColour (statusColour);
        g.fillEllipse (dot);

        statusRow.removeFromLeft (8);
        g.setColour (QStemTheme::textPrimary);
        g.setFont (juce::FontOptions (16.0f, juce::Font::bold));
        const auto statusText = audioSeen    ? "Audio is flowing through Q Stem"
                              : isStandalone ? "Standalone app is running"
                                             : "Loaded. Press play to send audio through Q Stem";
        g.drawText (statusText, statusRow, juce::Justification::centredLeft);

        area.removeFromTop (8);

        // Label / value rows
        for (const auto& row : buildInfoRows())
        {
            auto line = area.removeFromTop (rowHeight);

            g.setColour (QStemTheme::textSecondary);
            g.setFont (juce::FontOptions (14.0f));
            g.drawText (row.label, line.removeFromLeft (120), juce::Justification::centredLeft);

            g.setColour (QStemTheme::textPrimary);
            g.drawText (row.value, line, juce::Justification::centredLeft, true);
        }
    }

    // ---- Meter panel ---------------------------------------------------------
    drawPanel (g, meterPanelArea);
    {
        auto title = meterPanelArea.reduced (16, 10).removeFromTop (20);
        g.setColour (QStemTheme::textSecondary);
        g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        g.drawText ("INPUT LEVEL", title, juce::Justification::centredLeft);
    }

    // ---- Footer --------------------------------------------------------------
    {
        g.setColour (QStemTheme::border);
        g.drawHorizontalLine (footerArea.getY(), 0.0f, (float) getWidth());

        auto area = footerArea.reduced (padding, 0);
        g.setColour (QStemTheme::textSecondary);
        g.setFont (juce::FontOptions (13.0f));
        g.drawText (juce::String::fromUTF8 ("Milestone 0  \xc2\xb7  Build pipeline test"), area, juce::Justification::centredLeft);
        g.drawText ("Stem separation and key detection arrive in the next milestones",
                    area, juce::Justification::centredRight, true);
    }
}

void QStemEditor::resized()
{
    auto area = getLocalBounds();

    headerArea = area.removeFromTop (headerHeight);
    footerArea = area.removeFromBottom (footerHeight);

    area.reduce (padding, padding);

    // Meter panel: title + two meters
    const auto meterPanelHeight = 10 + 20 + 8 + meterHeight * 2 + 8 + 12;
    meterPanelArea = area.removeFromBottom (meterPanelHeight);
    area.removeFromBottom (12);
    infoArea = area;

    auto meters = meterPanelArea.reduced (16, 10);
    meters.removeFromTop (20 + 8);
    leftMeter.setBounds (meters.removeFromTop (meterHeight));
    meters.removeFromTop (8);
    rightMeter.setBounds (meters.removeFromTop (meterHeight));
}
