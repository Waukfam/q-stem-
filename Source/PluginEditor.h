#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include "UI/LevelMeter.h"

/**
    QStemEditor
    -----------
    Milestone 0 screen. Its job is to prove the whole pipeline works end to
    end: the installer put the plugin in the right place, Studio Pro found and
    loaded it, and audio is flowing through it (the meters move).

    It also shows the host, format, sample rate, buffer size and build ID,
    which is exactly the information needed for any bug report.
*/
class QStemEditor final : public juce::AudioProcessorEditor,
                          private juce::Timer
{
public:
    explicit QStemEditor (QStemProcessor&);
    ~QStemEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;

    /** One "label: value" line in the system-info panel. */
    struct InfoRow
    {
        juce::String label;
        juce::String value;
    };

    juce::Array<InfoRow> buildInfoRows() const;
    juce::String describeHost() const;

    QStemProcessor& processor;

    LevelMeter leftMeter  { "L" };
    LevelMeter rightMeter { "R" };

    // Layout areas, computed in resized() and drawn in paint().
    juce::Rectangle<int> headerArea, infoArea, meterPanelArea, footerArea;

    bool   audioSeen       = false;  // becomes true the first time signal arrives
    double shownSampleRate = -1.0;   // last values drawn, to avoid needless repaints
    int    shownBlockSize  = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (QStemEditor)
};
