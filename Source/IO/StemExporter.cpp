#include "StemExporter.h"

namespace StemExporter
{
    juce::File defaultRoot()
    {
        const auto overridePath = juce::SystemStats::getEnvironmentVariable ("QSTEM_STEMS_DIR", {});
        if (overridePath.isNotEmpty() && juce::File::isAbsolutePath (overridePath))
            return juce::File (overridePath);

        return juce::File::getSpecialLocation (juce::File::userDesktopDirectory).getChildFile ("Q Stem");
    }

    juce::File folderFor (const juce::File& root, const juce::File& track)
    {
        auto name = juce::File::createLegalFileName (track.getFileNameWithoutExtension()).trim();
        // Windows doesn't allow folder names ending in a dot or space.
        while (name.endsWithChar ('.') || name.endsWithChar (' '))
            name = name.dropLastCharacters (1);
        return root.getChildFile (name.isEmpty() ? juce::String ("Track") : name);
    }

    juce::String displayName (const juce::String& sourceName)
    {
        return sourceName.substring (0, 1).toUpperCase() + sourceName.substring (1);
    }

    static juce::Result writeOne (const juce::AudioBuffer<float>& audio, double sampleRate, int bits,
                                  const juce::File& target)
    {
        const auto temp = target.getSiblingFile ("." + target.getFileNameWithoutExtension() + ".qstem-partial.wav");
        temp.deleteFile();

        {
            std::unique_ptr<juce::OutputStream> stream (new juce::FileOutputStream (temp));
            if (static_cast<juce::FileOutputStream*> (stream.get())->failedToOpen())
                return juce::Result::fail ("Couldn't create " + temp.getFullPathName());

            juce::WavAudioFormat wav;
            const auto options = juce::AudioFormatWriterOptions{}
                                     .withSampleRate (sampleRate)
                                     .withNumChannels (audio.getNumChannels())
                                     .withBitsPerSample (bits)
                                     .withSampleFormat (bits == 32 ? juce::AudioFormatWriterOptions::SampleFormat::floatingPoint
                                                                   : juce::AudioFormatWriterOptions::SampleFormat::integral);
            auto writer = wav.createWriterFor (stream, options);
            if (writer == nullptr)
                return juce::Result::fail ("Couldn't start writing " + target.getFileName());

            if (! writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples()) || ! writer->flush())
            {
                writer.reset();
                temp.deleteFile();
                return juce::Result::fail ("Couldn't write " + target.getFileName() + ". Is the disk full?");
            }
        }

        if (temp.moveFileTo (target))
            return juce::Result::ok();

        temp.deleteFile();
        return juce::Result::fail ("locked");
    }

    juce::Result save (const std::vector<juce::AudioBuffer<float>>& stems, const juce::StringArray& names,
                       double sampleRate, const juce::File& folder, const juce::String& trackName, Result& result)
    {
        result = {};

        if (stems.empty() || (int) stems.size() != names.size())
            return juce::Result::fail ("Nothing to save.");

        if (! folder.isDirectory() && ! folder.createDirectory().wasOk())
            return juce::Result::fail ("Couldn't create the folder " + folder.getFullPathName());

        float peak = 0.0f;
        for (const auto& stem : stems)
            for (int ch = 0; ch < stem.getNumChannels(); ++ch)
                peak = juce::jmax (peak, stem.getMagnitude (ch, 0, stem.getNumSamples()));

        result.usedFloat = peak > 1.0f;
        const auto bits = result.usedFloat ? 32 : 24;

        const auto base = juce::File::createLegalFileName (trackName).trim();

        for (size_t i = 0; i < stems.size(); ++i)
        {
            auto target = folder.getChildFile (base + " - " + displayName (names[(int) i]) + ".wav");
            auto written = writeOne (stems[i], sampleRate, bits, target);

            if (written.failed() && written.getErrorMessage() == "locked")
            {
                // Probably open in a DAW or player: keep that one, save alongside.
                target = target.getNonexistentSibling (true);
                written = writeOne (stems[i], sampleRate, bits, target);
                if (written.failed() && written.getErrorMessage() == "locked")
                    written = juce::Result::fail ("Couldn't save " + target.getFileName() + " (the file may be open in another program).");
            }

            if (written.failed())
                return written;

            result.files.add (target);
        }

        return juce::Result::ok();
    }
}
