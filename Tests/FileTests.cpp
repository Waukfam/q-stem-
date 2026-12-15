#include <juce_audio_formats/juce_audio_formats.h>
#include "IO/AudioFileLoader.h"
#include "IO/TagIO.h"
#include "Engine/BatchCompare.h"

#include <fileref.h>
#include <tag.h>
#include <tpropertymap.h>

#if ! JUCE_WINDOWS
 #include <unistd.h>
#endif

namespace
{
    bool runningAsRoot()
    {
       #if JUCE_WINDOWS
        return false;
       #else
        return geteuid() == 0;
       #endif
    }

    TagLib::FileName tagLibName (const juce::String& path)
    {
       #if JUCE_WINDOWS
        return TagLib::FileName (path.toWideCharPointer());
       #else
        return TagLib::FileName (path.toRawUTF8());
       #endif
    }

    /** Writes 2 s of a stereo 24-bit test tone in the given format. */
    bool writeTone (const juce::File& file, juce::AudioFormat& format, double sampleRate = 44100.0)
    {
        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream (file.createOutputStream().release());
        if (stream == nullptr)
            return false;

        auto options = juce::AudioFormatWriterOptions{}
                           .withSampleRate (sampleRate)
                           .withNumChannels (2)
                           .withBitsPerSample (24);

        auto writer = format.createWriterFor (stream, options);
        if (writer == nullptr)
            return false;

        juce::AudioBuffer<float> buffer (2, (int) (2.0 * sampleRate));
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            buffer.setSample (0, i, 0.5f * std::sin ((float) (juce::MathConstants<double>::twoPi * 440.0 * i / sampleRate)));
            buffer.setSample (1, i, 0.25f * std::sin ((float) (juce::MathConstants<double>::twoPi * 660.0 * i / sampleRate)));
        }

        return writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples());
    }

    bool setTitle (const juce::File& file, const juce::String& title)
    {
        const auto path = file.getFullPathName();
        TagLib::FileRef ref (tagLibName (path));
        if (ref.isNull() || ref.tag() == nullptr)
            return false;
        ref.tag()->setTitle (TagLib::String (title.toRawUTF8(), TagLib::String::UTF8));
        return ref.save();
    }

    bool setComment (const juce::File& file, const juce::String& comment)
    {
        const auto path = file.getFullPathName();
        TagLib::FileRef ref (tagLibName (path));
        if (ref.isNull() || ref.tag() == nullptr)
            return false;
        ref.tag()->setComment (TagLib::String (comment.toRawUTF8(), TagLib::String::UTF8));
        return ref.save();
    }

    juce::String getTitle (const juce::File& file)
    {
        const auto path = file.getFullPathName();
        TagLib::FileRef ref (tagLibName (path));
        if (ref.isNull() || ref.tag() == nullptr)
            return {};
        return juce::String::fromUTF8 (ref.tag()->title().toCString (true));
    }
}

//==============================================================================
class FileTests final : public juce::UnitTest
{
public:
    FileTests() : juce::UnitTest ("Files and tags", "Q Stem") {}

    void initialise() override
    {
        tempDir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                      .getChildFile ("QStemTests-" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt()));
        tempDir.createDirectory();
    }

    void shutdown() override
    {
        tempDir.deleteRecursively();
    }

    void runTest() override
    {
        juce::WavAudioFormat  wav;
        juce::AiffAudioFormat aiff;
        juce::FlacAudioFormat flac;

        // Non-English characters in the name catch Windows path bugs.
        const auto baseName = juce::String::fromUTF8 ("Caf\xc3\xa9 \xe2\x80\x93 Tr\xc3\xa4" "ck \xe2\x99\xab");

        struct Case { juce::AudioFormat* format; const char* extension; };
        for (const auto& c : { Case { &wav, ".wav" }, Case { &aiff, ".aiff" }, Case { &flac, ".flac" } })
        {
            const auto file = tempDir.getChildFile (baseName + c.extension);

            beginTest (juce::String ("Load, tag and re-load ") + c.extension);

            expect (writeTone (file, *c.format), "couldn't create test file");
            expect (AudioFileLoader::isSupportedFile (file));

            AudioFileLoader::LoadedAudio before;
            expect (AudioFileLoader::load (file, before).wasOk());
            expectEquals (before.stereo.getNumChannels(), 2);
            expectEquals (before.stereo.getNumSamples(), 88200);
            expectEquals (before.sampleRate, 44100.0);

            // Untagged file reads as empty.
            const auto empty = TagIO::read (file);
            expect (! empty.bpm.has_value() && ! empty.key.has_value());

            // Existing metadata must survive our writes.
            expect (setTitle (file, "My Title"), "couldn't set a title");

            const MusicalKey aMinor (9, MusicalKey::Mode::minor);
            const auto writeResult = TagIO::write (file, 124.0, aMinor, TagIO::KeyNotation::standard);
            expect (writeResult.wasOk(), writeResult.getErrorMessage());

            auto tags = TagIO::read (file);
            expect (tags.bpm.has_value() && juce::exactlyEqual (*tags.bpm, 124.0), "BPM didn't round-trip");
            expect (tags.key.has_value() && *tags.key == aMinor, "key didn't round-trip");
            expectEquals (tags.rawKeyText, juce::String ("Am"));
            expectEquals (getTitle (file), juce::String ("My Title"));

            // Rewriting replaces (doesn't duplicate) and Camelot notation works.
            const MusicalKey fMajor (5, MusicalKey::Mode::major);
            expect (TagIO::write (file, 123.5, fMajor, TagIO::KeyNotation::camelot).wasOk());
            tags = TagIO::read (file);
            expect (tags.bpm.has_value() && std::abs (*tags.bpm - 123.5) < 0.01);
            expectEquals (tags.rawKeyText, juce::String ("7B"));
            expect (tags.key.has_value() && *tags.key == fMajor);
            expectEquals (getTitle (file), juce::String ("My Title"));

            // Audio is untouched by tagging.
            AudioFileLoader::LoadedAudio after;
            expect (AudioFileLoader::load (file, after).wasOk());
            expectEquals (after.stereo.getNumSamples(), before.stereo.getNumSamples());

            float maxDiff = 0.0f;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < after.stereo.getNumSamples(); ++i)
                    maxDiff = juce::jmax (maxDiff, std::abs (after.stereo.getSample (ch, i) - before.stereo.getSample (ch, i)));
            expectEquals (maxDiff, 0.0f, "audio changed after writing tags");
        }

        beginTest ("MP3: decode and tag");
        {
            const auto fixture = juce::File (QSTEM_TEST_DATA_DIR).getChildFile ("tone-a440-3s.mp3");
            expect (fixture.existsAsFile(), "missing fixture " + fixture.getFullPathName());

            const auto file = tempDir.getChildFile (baseName + ".mp3");
            expect (fixture.copyFileTo (file));

            AudioFileLoader::LoadedAudio audio;
            const auto loadResult = AudioFileLoader::load (file, audio);
            expect (loadResult.wasOk(), loadResult.getErrorMessage());
            expectEquals (audio.sampleRate, 44100.0);
            expectWithinAbsoluteError (audio.lengthSeconds(), 3.0, 0.1);
            expectEquals (audio.stereo.getNumChannels(), 2);
            expectGreaterThan (audio.stereo.getMagnitude (0, 0, audio.stereo.getNumSamples()), 0.2f);

            expect (setTitle (file, "My Title"));
            expect (TagIO::write (file, 128.0, MusicalKey (1, MusicalKey::Mode::major), TagIO::KeyNotation::standard).wasOk());

            const auto tags = TagIO::read (file);
            expect (tags.bpm.has_value() && juce::exactlyEqual (*tags.bpm, 128.0));
            expectEquals (tags.rawKeyText, juce::String ("Db"));
            expectEquals (getTitle (file), juce::String ("My Title"));

            AudioFileLoader::LoadedAudio reloaded;
            expect (AudioFileLoader::load (file, reloaded).wasOk(), "MP3 unreadable after tagging");
            expectEquals (reloaded.stereo.getNumSamples(), audio.stereo.getNumSamples());
        }

        beginTest ("Damaged MP3s still load (truncated download, corrupted frames)");
        {
            const auto fixture = juce::File (QSTEM_TEST_DATA_DIR).getChildFile ("tone-a440-3s.mp3");
            juce::MemoryBlock bytes;
            expect (fixture.loadFileAsData (bytes));

            // Truncated: the header promises 3 s but the file ends at ~60 %.
            const auto truncated = tempDir.getChildFile ("truncated.mp3");
            expect (truncated.replaceWithData (bytes.getData(), bytes.getSize() * 6 / 10));

            AudioFileLoader::LoadedAudio audio;
            auto result = AudioFileLoader::load (truncated, audio);
            logMessage ("  truncated: " + (result.wasOk() ? juce::String ("ok, ") + juce::String (audio.lengthSeconds(), 2) + " s"
                                                          : result.getErrorMessage()));
            expect (result.wasOk(), "truncated MP3 should load what's there: " + result.getErrorMessage());
            expect (audio.lengthSeconds() > 1.0 && audio.lengthSeconds() <= 3.1);

            // Corrupted: garbage written over a stretch of frames in the middle.
            juce::MemoryBlock damaged (bytes);
            auto* data = static_cast<juce::uint8*> (damaged.getData());
            for (size_t i = bytes.getSize() * 4 / 10; i < bytes.getSize() * 5 / 10; ++i)
                data[i] = (juce::uint8) ((i * 7) & 0xff);

            const auto corrupted = tempDir.getChildFile ("corrupted.mp3");
            expect (corrupted.replaceWithData (damaged.getData(), damaged.getSize()));

            result = AudioFileLoader::load (corrupted, audio);
            logMessage ("  corrupted: " + (result.wasOk() ? juce::String ("ok, ") + juce::String (audio.lengthSeconds(), 2) + " s"
                                                          : result.getErrorMessage()));
            expect (result.wasOk(), "corrupted MP3 should load around the damage: " + result.getErrorMessage());
            expectGreaterThan (audio.stereo.getMagnitude (0, 0, audio.stereo.getNumSamples()), 0.2f);
        }

        beginTest ("MP3 length is the real length, not JUCE's file-size estimate");
        {
            const auto fixture = juce::File (QSTEM_TEST_DATA_DIR).getChildFile ("tone-a440-3s.mp3");
            juce::MemoryBlock bytes;
            expect (fixture.loadFileAsData (bytes));

            AudioFileLoader::LoadedAudio reference;
            expect (AudioFileLoader::load (fixture, reference).wasOk());

            // 300 KB of non-audio data at the end (like appended tags or
            // artwork): the size-based estimate says ~40 s; the audio is 3 s.
            juce::MemoryBlock padded (bytes);
            juce::MemoryBlock junk (300 * 1024, true);
            for (size_t i = 0; i < junk.getSize(); ++i)
                static_cast<char*> (junk.getData())[i] = (char) ('A' + (i % 23));
            padded.append (junk.getData(), junk.getSize());

            const auto file = tempDir.getChildFile ("trailing-junk.mp3");
            expect (file.replaceWithData (padded.getData(), padded.getSize()));

            AudioFileLoader::LoadedAudio audio;
            const auto result = AudioFileLoader::load (file, audio);
            logMessage ("  with trailing data: " + juce::String (audio.lengthSeconds(), 3) + " s (reference "
                        + juce::String (reference.lengthSeconds(), 3) + " s), truncated flag "
                        + juce::String (audio.truncated ? "on" : "off"));
            expect (result.wasOk(), result.getErrorMessage());
            expect (! audio.truncated, "an MP3 with trailing data isn't damaged");
            expectEquals (audio.skippedSeconds, 0.0);
            expectWithinAbsoluteError (audio.lengthSeconds(), reference.lengthSeconds(), 0.05);
        }

        beginTest ("Mixed In Key style comment is understood");
        {
            const auto file = tempDir.getChildFile ("comment.wav");
            expect (writeTone (file, wav));
            expect (setComment (file, "8A - Energy 6"));
            const auto tags = TagIO::read (file);
            expect (tags.key.has_value() && *tags.key == MusicalKey (9, MusicalKey::Mode::minor));
        }

        beginTest ("Errors are reported, not crashed on");
        {
            AudioFileLoader::LoadedAudio audio;
            expect (AudioFileLoader::load (tempDir.getChildFile ("missing.wav"), audio).failed());

            const auto text = tempDir.getChildFile ("notes.txt");
            expect (text.replaceWithText ("not audio"));
            expect (AudioFileLoader::load (text, audio).failed());
            expect (TagIO::write (text, 120.0, {}, TagIO::KeyNotation::standard).failed());

            const auto fake = tempDir.getChildFile ("fake.wav");
            expect (fake.replaceWithText ("RIFF but not really"));
            expect (AudioFileLoader::load (fake, audio).failed());
            expect (! TagIO::read (fake).bpm.has_value());

            const auto file = tempDir.getChildFile ("readonly.wav");
            expect (writeTone (file, wav));
            expect (file.setReadOnly (true));

            // Root ignores read-only permissions on Linux/macOS, so this check
            // is only meaningful for a normal user (always the case on Windows).
            if (! runningAsRoot())
                expect (TagIO::write (file, 120.0, {}, TagIO::KeyNotation::standard).failed(), "read-only file was written");

            file.setReadOnly (false);

            expect (TagIO::write (file, 0.0, {}, TagIO::KeyNotation::standard).failed(), "zero BPM must be rejected");
        }
    }

private:
    juce::File tempDir;
};

//==============================================================================
class BatchCompareTests final : public juce::UnitTest
{
public:
    BatchCompareTests() : juce::UnitTest ("Batch compare", "Q Stem") {}

    void runTest() override
    {
        using Agreement = BatchCompare::BpmAgreement;

        beginTest ("BPM agreement");
        expect (BatchCompare::compareBpm (124.0, 124.0) == Agreement::match);
        expect (BatchCompare::compareBpm (124.0, 124.4) == Agreement::match);
        expect (BatchCompare::compareBpm (87.0, 174.0) == Agreement::halfOrDouble);
        expect (BatchCompare::compareBpm (140.0, 70.0) == Agreement::halfOrDouble);
        expect (BatchCompare::compareBpm (124.0, 128.0) == Agreement::different);
        expect (BatchCompare::compareBpm (124.0, std::nullopt) == Agreement::noTag);
        expect (BatchCompare::compareBpm (0.0, 120.0) == Agreement::different);

        beginTest ("Summary counts and weighted score");
        {
            const MusicalKey am (9, MusicalKey::Mode::minor);
            auto makeRow = [] (MusicalKey ours, std::optional<MusicalKey> tag, double bpm, std::optional<double> tagBpm)
            {
                BatchCompare::Row row;
                row.file = juce::File::getCurrentWorkingDirectory().getChildFile ("x.wav");
                row.analysed = true;
                row.keyValid = true;
                row.key = ours;
                row.alternativeKey = ours;
                row.bpm = bpm;
                row.tags.key = tag;
                row.tags.bpm = tagBpm;
                return row;
            };

            std::vector<BatchCompare::Row> rows;
            rows.push_back (makeRow (am, am, 124.0, 124.0));                                       // same, match
            rows.push_back (makeRow (MusicalKey (4, MusicalKey::Mode::minor), am, 87.0, 174.0));   // fifth, half/double
            rows.push_back (makeRow (MusicalKey (0, MusicalKey::Mode::major), am, 124.0, 128.0));  // relative, different
            rows.push_back (makeRow (am, std::nullopt, 124.0, std::nullopt));                       // no tags

            BatchCompare::Row failed;
            failed.error = "broken";
            rows.push_back (failed);

            const auto s = BatchCompare::summarise (rows);
            expectEquals (s.total, 5);
            expectEquals (s.analysed, 4);
            expectEquals (s.failed, 1);
            expectEquals (s.withKeyTag, 3);
            expectEquals (s.same, 1);
            expectEquals (s.fifth, 1);
            expectEquals (s.relative, 1);
            expectEquals (s.withBpmTag, 3);
            expectEquals (s.bpmMatch, 1);
            expectEquals (s.bpmHalfDouble, 1);
            expectWithinAbsoluteError (s.weightedKeyScore(), (1.0 + 0.5 + 0.3) / 3.0, 1.0e-9);

            const auto csv = BatchCompare::toCsv (rows);
            expect (csv.startsWith ("File,Folder,Status"));
            expectEquals (juce::StringArray::fromLines (csv.trim()).size(), 6);
            expect (csv.contains ("\"8A\""), "Camelot column missing");
        }
    }
};

static FileTests fileTests;
static BatchCompareTests batchCompareTests;
