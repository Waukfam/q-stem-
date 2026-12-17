#pragma once

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include "Engine/TrackSession.h"

/*
    SeparationQueue: separates a list of tracks one after another (standalone app).

    It drives the normal TrackSession, so every queued track gets exactly what
    a hand-loaded one gets: analysis, the GPU check, the chosen quality and
    processor, stems in the chosen format/folder with BPM + key in their names
    and tags. Per track it also:
      - skips the track if its stems folder already holds its stems,
      - writes BPM + key into the original track (if that setting is on),
      - adds a row to a CSV report, rewritten after every track so a stopped or
        crashed batch still leaves a report.

    Message thread only. Tracks dropped while it runs are added to the end.
*/
class SeparationQueue final : public juce::ChangeBroadcaster,
                              private juce::ChangeListener
{
public:
    enum class Status { waiting, working, done, skipped, failed, stopped };

    struct Item
    {
        juce::File file;
        Status status = Status::waiting;
        juce::String bpm, key, camelot, device, format, note;
        double seconds = 0.0;
        juce::File stemsFolder;
    };

    explicit SeparationQueue (TrackSession&);
    ~SeparationQueue() override;

    /** Adds tracks (folders: the audio files directly inside, by name) and
        starts if idle. Returns how many tracks were added. */
    int add (const juce::Array<juce::File>& filesOrFolders);

    /** Stops now: cancels the current track's separation; the rest stay waiting. */
    void stop();

    bool isRunning() const noexcept                 { return running; }
    const std::vector<Item>& getItems() const       { return items; }
    int getCurrentIndex() const noexcept            { return current; }
    juce::File getReportFile() const                { return reportFile; }
    juce::String summary() const;                   // "Batch 3 of 12 · 2 done, 1 skipped"

    /** Tag the original tracks with BPM + key (default on). */
    static bool getTagOriginals();
    static void setTagOriginals (bool);

    /** True if 'track' already has its stems in the folder the settings point to. */
    static bool hasStems (const juce::File& track);

    static juce::String statusName (Status);

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void startNext();
    void finishCurrent (Status, const juce::String& note);
    void writeReport();

    enum class Phase { idle, loading, separating };

    TrackSession& session;
    std::vector<Item> items;
    int current = -1;
    bool running = false;
    Phase phase = Phase::idle;
    juce::File reportFile;

    JUCE_DECLARE_WEAK_REFERENCEABLE (SeparationQueue)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SeparationQueue)
};
