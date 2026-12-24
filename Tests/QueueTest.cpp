/*
    End-to-end test of the batch queue with the real TrackSession:
      - a folder of 3 tracks is separated one after another (CPU, tiny model),
      - stems land in the chosen folder, the CSV report has a row per track,
      - the originals get BPM/key tags when detected,
      - adding the same folder again skips every track (stems already there),
      - Stop cancels the running track and leaves the rest waiting.

    Needs QSTEM_ORT_LIBRARY (ONNX Runtime). Uses the tiny random test model
    and a temporary settings folder, so the user's own Q Stem settings are
    untouched.
*/

#include <juce_events/juce_events.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "Engine/TrackSession.h"
#include "Engine/SeparationQueue.h"
#include "Separation/SeparationSafety.h"
#include "IO/TagIO.h"
#include <cstdlib>
#include <cmath>

static void setEnv (const char* name, const juce::String& value)
{
   #if defined (_WIN32)
    _putenv_s (name, value.toRawUTF8());
   #else
    setenv (name, value.toRawUTF8(), 1);
   #endif
}

namespace
{
    int failures = 0;

    void check (bool ok, const juce::String& what)
    {
        std::cout << (ok ? "  ok    " : "  FAIL  ") << what << std::endl;
        failures += ok ? 0 : 1;
    }

    /** 12 s of 124 BPM kick + an A-minor chord, as a 44.1 kHz 24-bit WAV. */
    void writeTrack (const juce::File& file, float pitchScale)
    {
        const double sr = 44100.0;
        const int n = (int) (12.0 * sr);
        juce::AudioBuffer<float> b (2, n);
        b.clear();
        const double beat = 60.0 / 124.0;
        for (int i = 0; i < n; ++i)
        {
            const double t = i / sr;
            const double sinceBeat = std::fmod (t, beat);
            const double kick = std::exp (-sinceBeat * 18.0) * std::sin (juce::MathConstants<double>::twoPi * 55.0 * sinceBeat);
            double chord = 0.0;
            for (double f : { 220.0, 261.63, 329.63 })
                chord += std::sin (juce::MathConstants<double>::twoPi * f * pitchScale * t);
            const auto v = (float) (0.5 * kick + 0.08 * chord);
            b.setSample (0, i, v);
            b.setSample (1, i, v);
        }
        file.deleteFile();
        std::unique_ptr<juce::OutputStream> out (new juce::FileOutputStream (file));
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor (out, juce::AudioFormatWriterOptions{}.withSampleRate (sr).withNumChannels (2).withBitsPerSample (24));
        writer->writeFromAudioSampleBuffer (b, 0, n);
    }

    bool runUntil (std::function<bool()> done, int seconds)
    {
        const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) seconds * 1000u;
        while (! done() && juce::Time::getMillisecondCounter() < end)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        return done();
    }

    int countLines (const juce::File& f)
    {
        return juce::StringArray::fromLines (f.loadFileAsString().trim()).size();
    }
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;

    if (juce::SystemStats::getEnvironmentVariable ("QSTEM_ORT_LIBRARY", {}).isEmpty())
    {
        std::cout << "SKIPPED: set QSTEM_ORT_LIBRARY" << std::endl;
        return 0;
    }

    juce::TemporaryFile tempRoot;
    const auto root = tempRoot.getFile();
    const auto tracks = root.getChildFile ("tracks");
    const auto stems = root.getChildFile ("stems");
    const auto models = root.getChildFile ("models");
    const auto settings = root.getChildFile ("settings");
    for (const auto& d : { tracks, stems, models, settings })
        d.createDirectory();
    juce::File (QSTEM_TEST_DATA_DIR).getChildFile ("htdemucs_tiny_random.onnx").copyFileTo (models.getChildFile ("htdemucs.onnx"));
    setEnv ("QSTEM_MODEL_DIR", models.getFullPathName());
    setEnv ("QSTEM_SETTINGS_DIR", settings.getFullPathName());

    SeparationSafety::setSetting ("processor", "cpu-light");
    SeparationSafety::setQuality (1);   // standard (tiny model)
    TrackSession::setStemsLocation (2);
    TrackSession::setCustomStemsFolder (stems);
    TrackSession::setExportFormat (2);  // FLAC
    TrackSession::setBpmKeyInNames (true);
    SeparationQueue::setTagOriginals (true);

    writeTrack (tracks.getChildFile ("Alpha.wav"), 1.0f);
    writeTrack (tracks.getChildFile ("Bravo.wav"), 1.12246f);   // two semitones up
    writeTrack (tracks.getChildFile ("Charlie.wav"), 0.8909f);  // two semitones down
    tracks.getChildFile ("notes.txt").replaceWithText ("not audio");

    TrackSession session;
    SeparationQueue queue (session);

    std::cout << "Batch of a folder:" << std::endl;
    check (queue.add ({ tracks }) == 3, "3 tracks queued from the folder (text file ignored)");
    check (runUntil ([&] { return ! queue.isRunning(); }, 600), "batch finished");

    int done = 0;
    for (const auto& item : queue.getItems())
    {
        done += item.status == SeparationQueue::Status::done ? 1 : 0;
        std::cout << "    " << item.file.getFileName() << ": " << SeparationQueue::statusName (item.status)
                  << " bpm=" << item.bpm << " key=" << item.camelot << " " << item.note << std::endl;
    }
    check (done == 3, "all 3 separated");

    for (const auto& name : { "Alpha", "Bravo", "Charlie" })
    {
        const auto folder = stems.getChildFile (name);
        const auto files = folder.findChildFiles (juce::File::findFiles, false, "*.flac");
        check (files.size() == 4, juce::String (name) + ": 4 FLAC stems in the chosen folder");
        for (const auto& f : files)
            check (f.getFileName().startsWith (juce::String (name) + " - "), "  named after the track: " + f.getFileName());
        check (SeparationQueue::hasStems (tracks.getChildFile (juce::String (name) + ".wav")), juce::String (name) + ": recognised as done");
    }

    const auto report = queue.getReportFile();
    check (report.existsAsFile(), "CSV report written: " + report.getFileName());
    check (countLines (report) == 4, "report: header + 3 rows");
    std::cout << report.loadFileAsString() << std::endl;

    const auto& first = queue.getItems()[0];
    if (first.bpm.isNotEmpty() && first.key.isNotEmpty())
    {
        const auto tags = TagIO::read (first.file);
        check (tags.bpm.has_value(), "original tagged with BPM (" + first.bpm + ")");
        check (tags.key.has_value(), "original tagged with key (" + first.key + ")");
        const auto stemFiles = stems.getChildFile ("Alpha").findChildFiles (juce::File::findFiles, false, "*.flac");
        check (! stemFiles.isEmpty() && stemFiles[0].getFileName().contains ("BPM"), "stem names carry BPM/key: " + stemFiles[0].getFileName());
    }

    std::cout << "Same folder again:" << std::endl;
    check (queue.add ({ tracks }) == 3, "3 tracks queued again");
    check (runUntil ([&] { return ! queue.isRunning(); }, 120), "second batch finished");
    int skipped = 0;
    for (const auto& item : queue.getItems())
        skipped += item.status == SeparationQueue::Status::skipped ? 1 : 0;
    check (skipped == 3, "all 3 skipped (stems already there)");
    for (const auto& item : queue.getItems())
        if (item.status == SeparationQueue::Status::skipped && item.file.getFileName() == "Alpha.wav")
            check (item.bpm.isNotEmpty() && item.camelot.isNotEmpty(), "skipped row has BPM/key from the original's tags: "
                                                                        + item.bpm + " " + item.camelot);

    std::cout << "Stop:" << std::endl;
    stems.deleteRecursively();
    stems.createDirectory();
    queue.add ({ tracks.getChildFile ("Alpha.wav"), tracks.getChildFile ("Bravo.wav") });
    runUntil ([&] { return session.getSeparation().isRunning(); }, 60);
    queue.stop();
    check (! queue.isRunning(), "stopped");
    runUntil ([&] { return ! session.getSeparation().isRunning(); }, 60);
    int waiting = 0, stopped = 0;
    for (const auto& item : queue.getItems())
    {
        waiting += item.status == SeparationQueue::Status::waiting ? 1 : 0;
        stopped += item.status == SeparationQueue::Status::stopped ? 1 : 0;
    }
    check (stopped == 1 && waiting == 1, "one stopped, one still waiting");

    // ---- Best quality end to end: RoFormer vocals, then the drums/bass/other
    // specialists on the track minus the vocals (tiny random models standing in).
    std::cout << "Best quality:" << std::endl;
    {
        const auto data = juce::File (QSTEM_TEST_DATA_DIR);
        data.getChildFile ("roformer_tiny_random.onnx").copyFileTo (models.getChildFile ("melband_roformer_vocals.onnx"));
        for (int k = 1; k <= 3; ++k)
            data.getChildFile ("roformer_tiny_random.p0" + juce::String (k) + ".onnx")
                .copyFileTo (models.getChildFile ("melband_roformer_vocals.p0" + juce::String (k) + ".onnx"));
        for (const auto* src : { "drums", "bass", "other" })
            data.getChildFile ("htdemucs_tiny_ft_" + juce::String (src) + ".onnx")
                .copyFileTo (models.getChildFile ("htdemucs_ft_" + juce::String (src) + ".onnx"));
        // The vocal specialist isn't used by Best, but Fine-tuned (and so Best) needs all four installed.
        data.getChildFile ("htdemucs_tiny_ft_other.onnx").copyFileTo (models.getChildFile ("htdemucs_ft_vocals.onnx"));

        SeparationSafety::setQuality (4);
        check (SeparationSafety::getQuality() == 4, "Best quality can be chosen");
        stems.deleteRecursively();
        stems.createDirectory();
        check (queue.add ({ tracks.getChildFile ("Alpha.wav") }) == 1, "queued");
        check (runUntil ([&] { return ! queue.isRunning(); }, 900), "Best run finished");

        const auto files = stems.getChildFile ("Alpha").findChildFiles (juce::File::findFiles, false, "*.flac");
        check (files.size() == 4, "4 stems");
        juce::StringArray names;
        for (const auto& f : files)
            names.add (f.getFileName());
        names.sort (true);
        std::cout << "    " << names.joinIntoString (", ") << std::endl;
        check (names.joinIntoString ("|").contains ("Vocals"), "a vocals stem");

        const auto logText = SeparationSafety::logFile().loadFileAsString();
        check (logText.contains ("Best (RoFormer vocals"), "log names Best quality");
        check (logText.contains ("Vocals: melband_roformer_vocals.onnx"), "vocals came from the RoFormer model");
        check (logText.contains ("Model 3/3: htdemucs_ft_other.onnx") && ! logText.contains ("htdemucs_ft_vocals.onnx"),
               "drums, bass and other from the specialists; the vocal specialist not used");
        check (! logText.contains ("FAILED"), "no failure in the log");

        // Vocals + the instrument stems were made from (track - vocals): with the
        // real models they add back up to roughly the track; here just check the
        // vocal stem isn't silent or broken.
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        for (const auto& f : files)
            if (f.getFileName().contains ("Vocals"))
                if (std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (f)); reader != nullptr)
                {
                    juce::AudioBuffer<float> v (2, (int) reader->lengthInSamples);
                    reader->read (&v, 0, v.getNumSamples(), 0, true, true);
                    const auto peak = v.getMagnitude (0, v.getNumSamples());
                    check (peak > 1.0e-4f && std::isfinite (peak), "vocal stem has sound (peak " + juce::String (peak, 4) + ")");
                }
        SeparationSafety::setQuality (1);
    }

    root.deleteRecursively();
    std::cout << (failures == 0 ? "ALL QUEUE TESTS PASSED" : "QUEUE TESTS FAILED: " + juce::String (failures)) << std::endl;
    return failures == 0 ? 0 : 1;
}
