#pragma once

#include <juce_events/juce_events.h>
#include "Analysis/MusicalKey.h"
#include "IO/TagIO.h"
#include <array>
#include <vector>

/**
    BatchCompare
    ------------
    Analyses every track in a folder and compares Q Stem's BPM and key with
    the tags already in the files (for example, written by Mixed In Key or
    rekordbox). Produces a CSV report on the Desktop plus a summary.

    This is how we measure accuracy on a real library instead of guessing.
    It never modifies the files it reads.
*/
class BatchCompare final : public juce::ChangeBroadcaster
{
public:
    struct Row
    {
        juce::File   file;
        bool         analysed = false;
        juce::String error;
        juce::String warning;             // e.g. damaged file loaded partially

        double       bpm = 0.0;           // 0 = not detected
        bool         keyValid = false;
        MusicalKey   key;
        MusicalKey   alternativeKey;      // previous method (Krumhansl), for comparison
        float        keyConfidence = 0.0f;
        TagIO::Tags  tags;

        // Raw analysis data, so detectors can be tuned offline from a report.
        std::array<float, 12> chroma {};
        double       tuningCents = 0.0;
        juce::String tempoCandidates;     // e.g. "124.0 (0.81); 62.0 (0.52)"
    };

    enum class BpmAgreement { match, halfOrDouble, different, noTag };
    static BpmAgreement compareBpm (double ours, std::optional<double> tag);

    struct Summary
    {
        int total = 0, analysed = 0, failed = 0;

        // Key, counted over tracks that have a readable key tag.
        int withKeyTag = 0;
        int same = 0, fifth = 0, relative = 0, parallel = 0, other = 0;
        int alternativeSame = 0;   // how often the previous method would have matched

        // BPM, counted over tracks that have a BPM tag.
        int withBpmTag = 0, bpmMatch = 0, bpmHalfDouble = 0;

        /** MIREX weighted key score: same 1, fifth 0.5, relative 0.3, parallel 0.2. */
        double weightedKeyScore() const noexcept;
    };

    struct Progress
    {
        bool         running = false;
        bool         cancelled = false;
        int          done = 0, total = 0;
        juce::String currentFileName;
        juce::String error;        // folder-level problem (none found, can't write CSV)
        juce::File   reportFile;   // set when the CSV has been written
        Summary      summary;
    };

    BatchCompare() = default;
    ~BatchCompare() override;

    /** Starts analysing a folder (and its subfolders if recursive). */
    void start (const juce::File& folder, bool recursive);
    void cancel();
    const Progress& getProgress() const noexcept   { return progress; }

    static Summary summarise (const std::vector<Row>&);
    static juce::String toCsv (const std::vector<Row>&);

    /** Where reports go: Desktop if possible, otherwise Documents. */
    static juce::File reportFolder();

    static constexpr int maxFiles = 5000;

private:
    void applyProgress (int generation, int done, int total, juce::String currentFile);
    void applyFinished (int generation, std::shared_ptr<std::vector<Row>> rows, bool cancelled,
                        juce::String error, juce::File report);

    Progress progress;
    int generation = 0;
    juce::String folderName;

    juce::ThreadPool pool { juce::ThreadPoolOptions{}.withThreadName ("Q Stem batch").withNumberOfThreads (1) };

    JUCE_DECLARE_WEAK_REFERENCEABLE (BatchCompare)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BatchCompare)
};
