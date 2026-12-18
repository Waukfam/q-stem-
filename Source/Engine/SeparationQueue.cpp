#include "SeparationQueue.h"
#include "IO/AudioFileLoader.h"
#include "IO/StemExporter.h"
#include "IO/TagIO.h"
#include "Separation/SeparationSafety.h"

SeparationQueue::SeparationQueue (TrackSession& s) : session (s)
{
    session.addChangeListener (this);
}

SeparationQueue::~SeparationQueue()
{
    session.removeChangeListener (this);
}

//==============================================================================
bool SeparationQueue::getTagOriginals()          { return SeparationSafety::getSetting ("batchTagOriginals", "1") == "1"; }
void SeparationQueue::setTagOriginals (bool on)  { SeparationSafety::setSetting ("batchTagOriginals", on ? "1" : "0"); }

juce::String SeparationQueue::statusName (Status s)
{
    switch (s)
    {
        case Status::waiting: return "waiting";
        case Status::working: return "working";
        case Status::done:    return "done";
        case Status::skipped: return "skipped (stems already there)";
        case Status::failed:  return "failed";
        case Status::stopped: return "stopped";
    }
    return {};
}

bool SeparationQueue::hasStems (const juce::File& track)
{
    // "<track> - Drums ...", "- Bass", "- Other", "- Vocals" in any format we write.
    const auto folder = TrackSession::stemsFolderFor (track);
    if (! folder.isDirectory())
        return false;

    const auto base = juce::File::createLegalFileName (track.getFileNameWithoutExtension()).trim() + " - ";
    int found = 0;
    for (const auto* stem : { "Drums", "Bass", "Other", "Vocals" })
    {
        for (const auto& f : folder.findChildFiles (juce::File::findFiles, false, "*.wav;*.aiff;*.aif;*.flac;*.mp3"))
        {
            const auto name = f.getFileNameWithoutExtension();
            if (name.startsWith (base + stem) && f.getSize() > 0)
            {
                ++found;
                break;
            }
        }
    }
    return found == 4;
}

//==============================================================================
int SeparationQueue::add (const juce::Array<juce::File>& filesOrFolders)
{
    juce::Array<juce::File> tracks;
    for (const auto& f : filesOrFolders)
    {
        if (f.isDirectory())
        {
            auto inside = f.findChildFiles (juce::File::findFiles, false);   // this folder only
            inside.sort();
            for (const auto& child : inside)
                if (AudioFileLoader::isSupportedFile (child) && ! child.getFileName().startsWithChar ('.'))
                    tracks.add (child);
        }
        else if (AudioFileLoader::isSupportedFile (f))
        {
            tracks.add (f);
        }
    }

    int added = 0;
    for (const auto& t : tracks)
    {
        const auto already = std::any_of (items.begin(), items.end(), [&] (const Item& i)
                                          { return i.file == t && (i.status == Status::waiting || i.status == Status::working); });
        if (already)
            continue;
        Item item;
        item.file = t;
        items.push_back (item);
        ++added;
    }

    if (added > 0 && ! running)
    {
        running = true;
        const auto root = TrackSession::getStemsLocation() == 2 && TrackSession::getCustomStemsFolder().isDirectory()
                              ? TrackSession::getCustomStemsFolder() : StemExporter::defaultRoot();
        root.createDirectory();
        reportFile = root.getChildFile ("Q Stem batch " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H%M") + ".csv")
                         .getNonexistentSibling (false);
        SeparationSafety::log ("Batch started: " + juce::String (added) + " tracks, report " + reportFile.getFullPathName());
        startNext();
    }

    sendChangeMessage();
    return added;
}

void SeparationQueue::stop()
{
    if (! running)
        return;

    running = false;
    if (juce::isPositiveAndBelow (current, (int) items.size()) && items[(size_t) current].status == Status::working)
    {
        items[(size_t) current].status = Status::stopped;
        items[(size_t) current].note = "stopped by you";
    }
    phase = Phase::idle;
    if (session.getSeparation().isRunning())
        session.cancelSeparation();
    writeReport();
    SeparationSafety::log ("Batch stopped.");
    sendChangeMessage();
}

juce::String SeparationQueue::summary() const
{
    int done = 0, skipped = 0, failed = 0, finished = 0;
    for (const auto& i : items)
    {
        done    += i.status == Status::done ? 1 : 0;
        skipped += i.status == Status::skipped ? 1 : 0;
        failed  += i.status == Status::failed ? 1 : 0;
        finished += (i.status != Status::waiting && i.status != Status::working) ? 1 : 0;
    }

    juce::String text;
    if (running && juce::isPositiveAndBelow (current, (int) items.size()))
        text << "Batch " << (current + 1) << " of " << (int) items.size() << ": "
             << items[(size_t) current].file.getFileNameWithoutExtension();
    else
        text << "Batch " << (running ? "running" : "finished") << ": " << finished << " of " << (int) items.size() << " tracks";

    juce::StringArray counts;
    if (done > 0)    counts.add (juce::String (done) + " done");
    if (skipped > 0) counts.add (juce::String (skipped) + " skipped");
    if (failed > 0)  counts.add (juce::String (failed) + " failed");
    if (! counts.isEmpty())
        text << juce::String::fromUTF8 ("  \xc2\xb7  ") << counts.joinIntoString (", ");
    return text;
}

//==============================================================================
void SeparationQueue::startNext()
{
    if (! running)
        return;

    for (size_t i = 0; i < items.size(); ++i)
    {
        auto& item = items[i];
        if (item.status != Status::waiting)
            continue;

        current = (int) i;
        if (! item.file.existsAsFile())
        {
            finishCurrent (Status::failed, "file not found");
            return;
        }
        if (hasStems (item.file))
        {
            item.stemsFolder = TrackSession::stemsFolderFor (item.file);
            // BPM/key for the report from the original's tags (written by an earlier run).
            const auto tags = TagIO::read (item.file);
            if (tags.bpm.has_value())
                item.bpm = TagIO::formatBpm (*tags.bpm);
            if (tags.key.has_value())
            {
                item.key = TagIO::formatKey (*tags.key, TagIO::KeyNotation::standard);
                item.camelot = TagIO::formatKey (*tags.key, TagIO::KeyNotation::camelot);
            }
            finishCurrent (Status::skipped, "stems already in " + item.stemsFolder.getFullPathName());
            return;
        }

        item.status = Status::working;
        phase = Phase::loading;
        SeparationSafety::log ("Batch " + juce::String (current + 1) + "/" + juce::String ((int) items.size()) + ": "
                               + item.file.getFullPathName());
        session.loadFile (item.file);
        sendChangeMessage();
        return;
    }

    // Nothing left.
    running = false;
    phase = Phase::idle;
    writeReport();
    SeparationSafety::log (summary());
    sendChangeMessage();
}

void SeparationQueue::finishCurrent (Status status, const juce::String& note)
{
    if (! juce::isPositiveAndBelow (current, (int) items.size()))
        return;

    auto& item = items[(size_t) current];
    item.status = status;
    item.note = note;

    // What the session knows about this track.
    const auto& state = session.getState();
    if (state.file == item.file && state.stage == TrackSession::Stage::ready)
    {
        if (session.getDisplayBpm() > 0.0)
            item.bpm = TagIO::formatBpm (session.getDisplayBpm());
        if (state.analysis.key.valid)
        {
            item.key = TagIO::formatKey (state.analysis.key.key, TagIO::KeyNotation::standard);
            item.camelot = TagIO::formatKey (state.analysis.key.key, TagIO::KeyNotation::camelot);
        }
    }

    phase = Phase::idle;
    writeReport();
    sendChangeMessage();

    // Next track on a fresh call stack (we may be inside a session callback).
    juce::WeakReference<SeparationQueue> weakThis (this);
    juce::MessageManager::callAsync ([weakThis]
    {
        if (auto* self = weakThis.get())
            self->startNext();
    });
}

void SeparationQueue::changeListenerCallback (juce::ChangeBroadcaster*)
{
    if (! running || ! juce::isPositiveAndBelow (current, (int) items.size()))
        return;

    auto& item = items[(size_t) current];
    const auto& state = session.getState();
    if (state.file != item.file)
        return;

    if (phase == Phase::loading)
    {
        if (state.stage == TrackSession::Stage::failed)
        {
            finishCurrent (Status::failed, "couldn't load: " + state.error);
            return;
        }
        // Audio in memory (analysis may still be running; it finishes long
        // before the separation does, and the stems get renamed/tagged then).
        if (state.stage == TrackSession::Stage::analysing || state.stage == TrackSession::Stage::ready)
        {
            phase = Phase::separating;
            session.startSeparation();
        }
        return;
    }

    if (phase != Phase::separating)
        return;

    const auto& sep = session.getSeparation();
    using SepStage = TrackSession::Separation::Stage;

    if (sep.stage == SepStage::failed)
    {
        finishCurrent (Status::failed, sep.error);
        return;
    }
    if (sep.stage == SepStage::cancelled)
    {
        // Cancel pressed on the stems panel: stop the whole batch.
        item.status = Status::stopped;
        item.note = "cancelled";
        stop();
        return;
    }
    if (sep.stage != SepStage::done || state.stage == TrackSession::Stage::analysing
        || state.stage == TrackSession::Stage::loading)
        return;   // still working, or waiting for the analysis to finish

    item.seconds = sep.seconds;
    item.device = sep.device;
    item.format = sep.format;
    item.stemsFolder = sep.folder;

    juce::String note;
    if (getTagOriginals())
    {
        const auto tagged = session.writeTagsToFile();
        note = tagged.wasOk() ? "original tagged" : "original not tagged: " + tagged.getErrorMessage();
    }
    finishCurrent (Status::done, note);
}

//==============================================================================
void SeparationQueue::writeReport()
{
    if (reportFile == juce::File())
        return;

    auto quote = [] (juce::String s)
    {
        s = s.replace ("\"", "\"\"");
        return "\"" + s + "\"";
    };

    juce::String csv;
    csv << "Track,Status,BPM,Key,Camelot,Seconds,Processor,Format,Stems folder,Note,File\r\n";
    for (const auto& i : items)
    {
        csv << quote (i.file.getFileNameWithoutExtension()) << ',' << quote (statusName (i.status)) << ','
            << quote (i.bpm) << ',' << quote (i.key) << ',' << quote (i.camelot) << ','
            << (i.seconds > 0.0 ? juce::String (i.seconds, 1) : juce::String()) << ','
            << quote (i.device) << ',' << quote (i.format) << ',' << quote (i.stemsFolder.getFullPathName()) << ','
            << quote (i.note) << ',' << quote (i.file.getFullPathName()) << "\r\n";
    }

    // UTF-8 with BOM so Excel shows accented names correctly.
    juce::TemporaryFile temp (reportFile);
    {
        juce::FileOutputStream out (temp.getFile());
        if (out.failedToOpen())
            return;
        out.writeByte ((char) 0xEF); out.writeByte ((char) 0xBB); out.writeByte ((char) 0xBF);
        out.writeText (csv, false, false, nullptr);
    }
    temp.overwriteTargetFileWithTemporary();
}
