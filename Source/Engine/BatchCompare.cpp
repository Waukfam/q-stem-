#include "BatchCompare.h"
#include "Analysis/TrackAnalyzer.h"
#include "IO/AudioFileLoader.h"

namespace
{
    /** Runs a function on the pool thread with access to shouldExit(). */
    class Job final : public juce::ThreadPoolJob
    {
    public:
        using Work = std::function<void (const std::function<bool()>& shouldAbort)>;

        explicit Job (Work w) : juce::ThreadPoolJob ("Q Stem batch job"), work (std::move (w)) {}

        JobStatus runJob() override
        {
            work ([this] { return shouldExit(); });
            return jobHasFinished;
        }

    private:
        Work work;
    };

    juce::String csvField (const juce::String& value)
    {
        // Quote everything; double any quotes inside.
        return "\"" + value.replace ("\"", "\"\"") + "\"";
    }

    juce::String bpmText (double bpm)
    {
        return bpm > 0.0 ? TagIO::formatBpm (bpm) : juce::String();
    }

    juce::String agreementText (BatchCompare::BpmAgreement a)
    {
        switch (a)
        {
            case BatchCompare::BpmAgreement::match:        return "match";
            case BatchCompare::BpmAgreement::halfOrDouble: return "half/double";
            case BatchCompare::BpmAgreement::different:    return "different";
            case BatchCompare::BpmAgreement::noTag:        return "";
        }
        return {};
    }
}

//==============================================================================
BatchCompare::~BatchCompare()
{
    pool.removeAllJobs (true, 10000);
}

BatchCompare::BpmAgreement BatchCompare::compareBpm (double ours, std::optional<double> tag)
{
    if (! tag.has_value() || *tag <= 0.0)
        return BpmAgreement::noTag;

    if (ours <= 0.0)
        return BpmAgreement::different;

    if (std::abs (ours - *tag) <= 0.5)
        return BpmAgreement::match;

    if (std::abs (ours * 2.0 - *tag) <= 1.0 || std::abs (ours - *tag * 2.0) <= 1.0)
        return BpmAgreement::halfOrDouble;

    return BpmAgreement::different;
}

double BatchCompare::Summary::weightedKeyScore() const noexcept
{
    if (withKeyTag == 0)
        return 0.0;

    return (same + 0.5 * fifth + 0.3 * relative + 0.2 * parallel) / (double) withKeyTag;
}

BatchCompare::Summary BatchCompare::summarise (const std::vector<Row>& rows)
{
    Summary s;
    s.total = (int) rows.size();

    for (const auto& row : rows)
    {
        if (! row.analysed)
        {
            ++s.failed;
            continue;
        }

        ++s.analysed;

        if (row.tags.key.has_value())
        {
            ++s.withKeyTag;

            if (! row.keyValid)
            {
                ++s.other;
            }
            else
            {
                switch (compareKeys (row.key, *row.tags.key))
                {
                    case KeyRelation::same:     ++s.same;     break;
                    case KeyRelation::fifth:    ++s.fifth;    break;
                    case KeyRelation::relative: ++s.relative; break;
                    case KeyRelation::parallel: ++s.parallel; break;
                    case KeyRelation::other:    ++s.other;    break;
                }

                if (row.alternativeKey == *row.tags.key)
                    ++s.alternativeSame;
            }
        }

        const auto bpmAgreement = compareBpm (row.bpm, row.tags.bpm);
        if (bpmAgreement != BpmAgreement::noTag)
        {
            ++s.withBpmTag;
            if (bpmAgreement == BpmAgreement::match)        ++s.bpmMatch;
            if (bpmAgreement == BpmAgreement::halfOrDouble) ++s.bpmHalfDouble;
        }
    }

    return s;
}

juce::String BatchCompare::toCsv (const std::vector<Row>& rows)
{
    juce::StringArray lines;
    // The first 14 columns are for reading; the rest is raw analysis data
    // (tempo candidates, tuning, 12-note chroma) used to tune the detectors.
    lines.add ("File,Folder,Status,Q Stem BPM,Tag BPM,BPM agreement,Q Stem key,Q Stem Camelot,"
               "Key confidence,Tag key (as written),Tag key,Key relation,Previous method key,Previous method relation,"
               "Tempo candidates,Tuning (cents),"
               "Chroma C,Chroma Db,Chroma D,Chroma Eb,Chroma E,Chroma F,Chroma F#,Chroma G,Chroma Ab,Chroma A,Chroma Bb,Chroma B");

    for (const auto& row : rows)
    {
        juce::StringArray f;
        f.add (csvField (row.file.getFileName()));
        f.add (csvField (row.file.getParentDirectory().getFullPathName()));
        juce::String status = "ok";
        if (! row.analysed)                           status = "error: " + row.error;
        else if (row.bpm <= 0.0 && ! row.keyValid)    status = "no BPM or key detected (too short or no music?)";
        else if (row.bpm <= 0.0)                      status = "no BPM detected";
        else if (! row.keyValid)                      status = "no key detected";
        if (row.analysed && row.warning.isNotEmpty())
            status << " (" << row.warning << ")";
        f.add (csvField (status));
        f.add (csvField (bpmText (row.bpm)));
        f.add (csvField (row.tags.bpm ? bpmText (*row.tags.bpm) : juce::String()));
        f.add (csvField (agreementText (compareBpm (row.bpm, row.tags.bpm))));
        f.add (csvField (row.keyValid ? row.key.standardName() : juce::String()));
        f.add (csvField (row.keyValid ? row.key.camelot() : juce::String()));
        f.add (csvField (row.keyValid ? juce::String (row.keyConfidence, 2) : juce::String()));
        f.add (csvField (row.tags.rawKeyText));
        f.add (csvField (row.tags.key ? row.tags.key->standardName() : juce::String()));
        f.add (csvField (row.keyValid && row.tags.key ? toString (compareKeys (row.key, *row.tags.key)) : juce::String()));
        f.add (csvField (row.keyValid ? row.alternativeKey.standardName() : juce::String()));
        f.add (csvField (row.keyValid && row.tags.key ? toString (compareKeys (row.alternativeKey, *row.tags.key)) : juce::String()));
        f.add (csvField (row.tempoCandidates));
        f.add (csvField (row.analysed ? juce::String (row.tuningCents, 1) : juce::String()));
        for (auto c : row.chroma)
            f.add (row.analysed ? juce::String (c, 4) : juce::String());
        lines.add (f.joinIntoString (","));
    }

    return lines.joinIntoString ("\r\n") + "\r\n";
}

juce::File BatchCompare::reportFolder()
{
    for (auto location : { juce::File::userDesktopDirectory, juce::File::userDocumentsDirectory })
    {
        const auto dir = juce::File::getSpecialLocation (location);
        if (dir.isDirectory() && dir.hasWriteAccess())
            return dir;
    }

    return juce::File::getSpecialLocation (juce::File::tempDirectory);
}

//==============================================================================
void BatchCompare::start (const juce::File& folder, bool recursive)
{
    cancel();

    const auto thisGeneration = ++generation;   // results from an older run are ignored
    progress = {};
    progress.running = true;
    folderName = folder.getFileName();
    sendChangeMessage();

    juce::WeakReference<BatchCompare> weakThis (this);

    pool.addJob (new Job ([weakThis, thisGeneration, folder, recursive, name = folderName] (const std::function<bool()>& shouldAbort)
    {
        auto post = [weakThis] (auto fn) { juce::MessageManager::callAsync ([weakThis, fn] { if (auto* self = weakThis.get()) fn (*self); }); };

        if (! folder.isDirectory())
        {
            post ([thisGeneration] (BatchCompare& self) { self.applyFinished (thisGeneration, nullptr, false, "That folder couldn't be opened.", {}); });
            return;
        }

        auto files = folder.findChildFiles (juce::File::findFiles, recursive, AudioFileLoader::supportedWildcard());
        files.sort();

        if (files.isEmpty())
        {
            post ([thisGeneration] (BatchCompare& self) { self.applyFinished (thisGeneration, nullptr, false, "No WAV, AIFF, FLAC or MP3 files were found in that folder.", {}); });
            return;
        }

        if (files.size() > maxFiles)
            files.removeRange (maxFiles, files.size() - maxFiles);

        auto rows = std::make_shared<std::vector<Row>>();
        rows->reserve ((size_t) files.size());
        auto cancelled = false;

        for (int i = 0; i < files.size(); ++i)
        {
            if (shouldAbort())
            {
                cancelled = true;
                break;
            }

            const auto file = files.getReference (i);
            post ([thisGeneration, i, total = files.size(), fileName = file.getFileName()] (BatchCompare& self)
                  { self.applyProgress (thisGeneration, i, total, fileName); });

            Row row;
            row.file = file;
            row.tags = TagIO::read (file);

            AudioFileLoader::LoadedAudio audio;
            const auto loaded = AudioFileLoader::load (file, audio, shouldAbort);

            if (loaded.failed())
            {
                if (shouldAbort())
                {
                    cancelled = true;
                    break;
                }
                row.error = loaded.getErrorMessage();
            }
            else
            {
                const auto mono = TrackAnalyzer::mixToMono (audio.stereo);
                const auto result = TrackAnalyzer::analyse (mono, audio.sampleRate, shouldAbort);

                if (shouldAbort())
                {
                    cancelled = true;
                    break;
                }

                row.analysed = true;

                if (audio.truncated)
                    row.warning = "file ends early";
                else if (audio.skippedSeconds > 0.0)
                    row.warning = juce::String (juce::roundToInt (audio.skippedSeconds)) + " s unreadable";
                row.bpm = result.tempo.valid ? result.tempo.bpm : 0.0;
                row.keyValid = result.key.valid;
                row.key = result.key.key;
                row.alternativeKey = result.key.alternativeKey;
                row.keyConfidence = result.key.confidence;
                row.chroma = result.key.chroma;
                row.tuningCents = result.key.tuningCents;

                juce::StringArray candidates;
                for (const auto& c : result.tempo.candidates)
                    candidates.add (juce::String (c.bpm, 1) + " (" + juce::String (c.score, 3) + ")");
                row.tempoCandidates = candidates.joinIntoString ("; ");
            }

            rows->push_back (std::move (row));
        }

        // Write the report (even a partial one if cancelled).
        juce::String error;
        juce::File report;

        if (! rows->empty())
        {
            const auto stamp = juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H%M");
            report = BatchCompare::reportFolder()
                         .getNonexistentChildFile ("Q Stem compare - " + juce::File::createLegalFileName (name) + " - " + stamp, ".csv");

            if (! report.replaceWithText (BatchCompare::toCsv (*rows), false, false, "\r\n"))
            {
                error = "The report couldn't be saved to " + report.getParentDirectory().getFullPathName() + ".";
                report = juce::File();
            }
        }

        post ([thisGeneration, rows, cancelled, error, report] (BatchCompare& self)
              { self.applyFinished (thisGeneration, rows, cancelled, error, report); });
    }), true);
}

void BatchCompare::cancel()
{
    if (! progress.running)
        return;

    // Waits for the job to stop. It still posts its partial results, so the
    // report for the tracks done so far isn't lost.
    pool.removeAllJobs (true, 10000);
    progress.running = false;
    progress.cancelled = true;
    sendChangeMessage();
}

void BatchCompare::applyProgress (int gen, int done, int total, juce::String currentFile)
{
    if (gen != generation)
        return;

    progress.done = done;
    progress.total = total;
    progress.currentFileName = std::move (currentFile);
    sendChangeMessage();
}

void BatchCompare::applyFinished (int gen, std::shared_ptr<std::vector<Row>> rows, bool cancelled,
                                  juce::String error, juce::File report)
{
    if (gen != generation)
        return;

    progress.running = false;
    progress.reportFile = report;
    progress.cancelled = cancelled;
    progress.error = std::move (error);
    progress.currentFileName = {};

    if (rows != nullptr)
    {
        progress.summary = summarise (*rows);
        progress.done = progress.total = (int) rows->size();
    }

    sendChangeMessage();
}
