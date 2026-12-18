#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "Engine/TrackSession.h"

/**
    The three result cards under the waveform: BPM, Key and File tags.
    Each card is a plain view: the editor pushes the session state in with
    update(), and user actions come back out through the on... callbacks.
*/

/** Shared frame: rounded panel with a small caps title. */
class Card : public juce::Component
{
public:
    explicit Card (juce::String titleText);
    void paint (juce::Graphics&) override;

protected:
    juce::Rectangle<int> getContentArea() const;
    juce::String title;
};

//==============================================================================
class BpmCard final : public Card
{
public:
    BpmCard();

    void update (const TrackSession::State&, double displayBpm);
    std::function<void (double multiplier)> onMultiplierChanged;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    juce::TextButton halfButton, normalButton, doubleButton;
    TrackSession::Stage stage = TrackSession::Stage::empty;
    double bpm = 0.0;
    float confidence = 0.0f;
    bool valid = false;
};

//==============================================================================
class KeyCard final : public Card
{
public:
    KeyCard();

    void update (const TrackSession::State&);
    void paint (juce::Graphics&) override;

private:
    TrackSession::Stage stage = TrackSession::Stage::empty;
    KeyDetector::Result key;
};

//==============================================================================
class TagsCard final : public Card
{
public:
    TagsCard();

    void update (const TrackSession::State&, double displayBpm, TagIO::KeyNotation);

    std::function<void()> onWrite;
    std::function<void (TagIO::KeyNotation)> onNotationChanged;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    juce::ComboBox notationBox;
    juce::TextButton writeButton { "Write to file" };

    TrackSession::Stage stage = TrackSession::Stage::empty;
    TagIO::Tags tags;
    double displayBpm = 0.0;
    bool keyValid = false;
    MusicalKey key;
    TagIO::KeyNotation notation = TagIO::KeyNotation::standard;
    bool isClip = false;
};
