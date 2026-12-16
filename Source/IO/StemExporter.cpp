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

    void quantise (const float* input, int numSamples, int bits, Dither dither, juce::uint32 seed, int* output)
    {
        const auto scale = (double) (1 << (bits - 1));
        const auto lowest = -(1 << (bits - 1)), highest = (1 << (bits - 1)) - 1;
        juce::Random random ((juce::int64) seed);
        double error = 0.0;   // noise shaping: last rounding error, fed back

        for (int i = 0; i < numSamples; ++i)
        {
            auto v = (double) input[i] * scale;

            if (dither == Dither::shaped)
                v -= error;   // first-order error feedback: noise tilts towards high frequencies

            // TPDF: difference of two uniform randoms, +/-1 LSB, triangular.
            const auto d = dither == Dither::off ? 0.0 : (double) random.nextFloat() - (double) random.nextFloat();
            const auto q = juce::jlimit (lowest, highest, (int) std::floor (v + d + 0.5));

            if (dither == Dither::shaped)
                error = juce::jlimit (-2.0, 2.0, (double) q - v);   // bounded: stays stable even when clipping

            output[i] = q;
        }
    }

    static juce::Result writeOne (const juce::AudioBuffer<float>& audio, double sampleRate, int bits,
                                  Dither dither, juce::uint32 seed, const juce::File& target)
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

            auto ok = true;
            if (bits == 32)
            {
                ok = writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
            }
            else
            {
                // Our own rounding + dither, handed to the writer as exact
                // integers (left-justified 32-bit, as JUCE expects).
                constexpr int block = 65536;
                const auto channels = audio.getNumChannels();
                std::vector<std::vector<int>> ints ((size_t) channels, std::vector<int> ((size_t) block));
                std::vector<const int*> pointers ((size_t) channels + 1, nullptr);

                // One quantiser per channel, run in blocks; dither state is
                // reseeded per block deterministically (seed + block index).
                for (int start = 0; ok && start < audio.getNumSamples(); start += block)
                {
                    const auto n = juce::jmin (block, audio.getNumSamples() - start);
                    for (int ch = 0; ch < channels; ++ch)
                    {
                        auto& buf = ints[(size_t) ch];
                        quantise (audio.getReadPointer (ch, start), n, bits, dither,
                                  seed + (juce::uint32) ch * 7919u + (juce::uint32) (start / block) * 104729u, buf.data());
                        for (int i = 0; i < n; ++i)
                            buf[(size_t) i] = (int) ((juce::uint32) buf[(size_t) i] << (32 - bits));
                        pointers[(size_t) ch] = buf.data();
                    }
                    ok = writer->write (pointers.data(), n);
                }
            }

            if (! ok || ! writer->flush())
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
                       double sampleRate, const juce::File& folder, const juce::String& trackName, Result& result,
                       const Options& options)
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

        const auto wanted = options.bits == 16 || options.bits == 32 ? options.bits : 24;
        result.usedFloat = wanted != 32 && peak > 1.0f;
        const auto bits = result.usedFloat ? 32 : wanted;

        const auto base = juce::File::createLegalFileName (trackName).trim();

        for (size_t i = 0; i < stems.size(); ++i)
        {
            auto target = folder.getChildFile (base + " - " + displayName (names[(int) i]) + ".wav");
            auto written = writeOne (stems[i], sampleRate, bits, options.dither, (juce::uint32) (0x51530000u + i * 131u), target);

            if (written.failed() && written.getErrorMessage() == "locked")
            {
                // Probably open in a DAW or player: keep that one, save alongside.
                target = target.getNonexistentSibling (true);
                written = writeOne (stems[i], sampleRate, bits, options.dither, (juce::uint32) (0x51530000u + i * 131u), target);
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
