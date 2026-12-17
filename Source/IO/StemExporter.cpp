#include "StemExporter.h"

#if QSTEM_HAS_MP3
 #include <lame/lame.h>
#endif

namespace StemExporter
{
    juce::File defaultRoot()
    {
        const auto overridePath = juce::SystemStats::getEnvironmentVariable ("QSTEM_STEMS_DIR", {});
        if (overridePath.isNotEmpty() && juce::File::isAbsolutePath (overridePath))
            return juce::File (overridePath);

        return juce::File::getSpecialLocation (juce::File::userDesktopDirectory).getChildFile ("Q Stem");
    }

    juce::File folderFor (const juce::File& root, const juce::File& track, const juce::String& suffix)
    {
        auto name = juce::File::createLegalFileName (track.getFileNameWithoutExtension() + suffix).trim();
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

    bool hasMp3()
    {
       #if QSTEM_HAS_MP3
        return true;
       #else
        return false;
       #endif
    }

    juce::String extensionFor (Format f)
    {
        switch (f)
        {
            case Format::aiff: return ".aiff";
            case Format::flac: return ".flac";
            case Format::mp3:  return ".mp3";
            case Format::wav:  break;
        }
        return ".wav";
    }

    juce::String formatName (Format f)
    {
        return extensionFor (f).substring (1).toUpperCase();
    }

    juce::String fileNameFor (const juce::String& trackName, const juce::String& sourceName,
                              const juce::String& suffix, const juce::String& extension)
    {
        auto name = trackName + " - " + displayName (sourceName);
        if (suffix.isNotEmpty())
            name << " - " << suffix;
        // Only what Windows forbids: keeps '#' (F#m is not Fm!) and '@', '&' etc.
        name = name.removeCharacters ("<>:\"/\\|?*").trim();
        while (name.endsWithChar ('.') || name.endsWithChar (' '))
            name = name.dropLastCharacters (1);
        return name + extension;
    }

    //==========================================================================
   #if QSTEM_HAS_MP3
    /** 320 kbps CBR, LAME's highest quality setting. The LAME/Info header at
        the start records the encoder delay and padding, so players and DAWs
        that read it put the audio back exactly where it belongs. */
    static juce::Result writeMp3 (const juce::AudioBuffer<float>& audio, double sampleRate, juce::FileOutputStream& out)
    {
        std::unique_ptr<lame_global_flags, decltype (&lame_close)> lame (lame_init(), &lame_close);
        if (lame == nullptr)
            return juce::Result::fail ("The MP3 encoder couldn't start.");

        const auto channels = juce::jmin (2, audio.getNumChannels());
        lame_set_in_samplerate (lame.get(), juce::roundToInt (sampleRate));
        lame_set_num_channels (lame.get(), channels);
        lame_set_mode (lame.get(), channels == 2 ? STEREO : MONO);   // true stereo: no joint-stereo tricks on stems
        lame_set_brate (lame.get(), 320);
        lame_set_VBR (lame.get(), vbr_off);
        lame_set_quality (lame.get(), 0);                            // best (slowest) algorithm
        lame_set_bWriteVbrTag (lame.get(), 1);                       // Info header with delay/padding
        if (lame_init_params (lame.get()) < 0)
            return juce::Result::fail ("The MP3 encoder doesn't support " + juce::String (sampleRate, 0) + " Hz.");

        constexpr int block = 8192;
        std::vector<unsigned char> mp3 ((size_t) (1.25 * block + 7200));
        const auto* left  = audio.getReadPointer (0);
        const auto* right = audio.getReadPointer (channels > 1 ? 1 : 0);

        for (int start = 0; start < audio.getNumSamples(); start += block)
        {
            const auto n = juce::jmin (block, audio.getNumSamples() - start);
            const auto bytes = lame_encode_buffer_ieee_float (lame.get(), left + start, right + start, n,
                                                              mp3.data(), (int) mp3.size());
            if (bytes < 0 || ! out.write (mp3.data(), (size_t) bytes))
                return juce::Result::fail ("MP3 encoding failed.");
        }

        const auto last = lame_encode_flush (lame.get(), mp3.data(), (int) mp3.size());
        if (last < 0 || ! out.write (mp3.data(), (size_t) last))
            return juce::Result::fail ("MP3 encoding failed.");

        // Fill in the Info header (first frame) now that the totals are known.
        std::vector<unsigned char> tag (8192);
        const auto tagBytes = lame_get_lametag_frame (lame.get(), tag.data(), tag.size());
        if (tagBytes > 0 && tagBytes <= tag.size())
        {
            out.flush();
            if (! out.setPosition (0) || ! out.write (tag.data(), tagBytes))
                return juce::Result::fail ("Couldn't finish the MP3 header.");
        }
        out.flush();
        return out.getStatus();
    }
   #endif

    /** Writes one stem to 'target' (via a temporary file). 'gain' is applied
        first (1 = as is). */
    static juce::Result writeOne (const juce::AudioBuffer<float>& source, double sampleRate, Format format, int bits,
                                  Dither dither, juce::uint32 seed, float gain, const juce::File& target)
    {
        const auto temp = target.getSiblingFile ("." + target.getFileNameWithoutExtension() + ".qstem-partial" + extensionFor (format));
        temp.deleteFile();

        juce::AudioBuffer<float> scaled;
        const auto* audioPtr = &source;
        if (gain != 1.0f)
        {
            scaled.makeCopyOf (source);
            scaled.applyGain (gain);
            audioPtr = &scaled;
        }
        const auto& audio = *audioPtr;

        if (format == Format::mp3)
        {
           #if QSTEM_HAS_MP3
            juce::Result written = juce::Result::ok();
            {
                juce::FileOutputStream out (temp);
                if (out.failedToOpen())
                    return juce::Result::fail ("Couldn't create " + temp.getFullPathName());
                written = writeMp3 (audio, sampleRate, out);
            }
            if (written.failed())
            {
                temp.deleteFile();
                return written;
            }
           #else
            juce::ignoreUnused (audio, sampleRate);
            return juce::Result::fail ("This build of Q Stem can't write MP3.");
           #endif
        }
        else
        {
            std::unique_ptr<juce::OutputStream> stream (new juce::FileOutputStream (temp));
            if (static_cast<juce::FileOutputStream*> (stream.get())->failedToOpen())
                return juce::Result::fail ("Couldn't create " + temp.getFullPathName());

            juce::WavAudioFormat wav;
            juce::AiffAudioFormat aiff;
            juce::FlacAudioFormat flac;
            juce::AudioFormat* audioFormat = format == Format::aiff ? static_cast<juce::AudioFormat*> (&aiff)
                                           : format == Format::flac ? static_cast<juce::AudioFormat*> (&flac)
                                                                    : static_cast<juce::AudioFormat*> (&wav);
            const auto isFloat = format == Format::wav && bits == 32;
            const auto options = juce::AudioFormatWriterOptions{}
                                     .withSampleRate (sampleRate)
                                     .withNumChannels (audio.getNumChannels())
                                     .withBitsPerSample (bits)
                                     .withQualityOptionIndex (format == Format::flac ? 5 : 0)
                                     .withSampleFormat (isFloat ? juce::AudioFormatWriterOptions::SampleFormat::floatingPoint
                                                                : juce::AudioFormatWriterOptions::SampleFormat::integral);
            auto writer = audioFormat->createWriterFor (stream, options);
            if (writer == nullptr)
                return juce::Result::fail ("Couldn't start writing " + target.getFileName());

            auto ok = true;
            if (isFloat)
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

            // WAV can flush; AIFF/FLAC finish their headers when the writer closes.
            if (ok && format == Format::wav)
                ok = writer->flush();
            writer.reset();
            if (! ok || temp.getSize() == 0)
            {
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

        if (options.format == Format::mp3 && ! hasMp3())
            return juce::Result::fail ("This build of Q Stem can't write MP3: choose WAV, AIFF or FLAC.");

        if (! folder.isDirectory() && ! folder.createDirectory().wasOk())
            return juce::Result::fail ("Couldn't create the folder " + folder.getFullPathName());

        float peak = 0.0f;
        for (const auto& stem : stems)
            for (int ch = 0; ch < stem.getNumChannels(); ++ch)
                peak = juce::jmax (peak, stem.getMagnitude (ch, 0, stem.getNumSamples()));

        // What the chosen format can hold.
        auto format = options.format;
        auto bits = options.bits == 16 ? 16 : options.bits == 32 ? 32 : 24;
        if (format == Format::aiff || format == Format::flac)
            bits = juce::jmin (bits, 24);         // float is WAV only
        if (format == Format::mp3)
            bits = 0;
        const auto holdsOvers = format == Format::wav && bits == 32;

        auto gain = 1.0f;
        if (peak > 1.0f && ! holdsOvers)
        {
            if (options.whenClipping == WhenClipping::lowerAll)
            {
                gain = 0.98f / peak;   // loudest peak at about -0.2 dBFS (headroom for dither / MP3)
                result.loweredDb = -juce::Decibels::gainToDecibels (gain);
            }
            else
            {
                result.usedFloat = true;
                format = Format::wav;
                bits = 32;
            }
        }
        result.format = format;
        result.bits = bits;

        const auto base = juce::File::createLegalFileName (trackName).trim();
        const auto extension = extensionFor (format);

        for (size_t i = 0; i < stems.size(); ++i)
        {
            const auto seed = (juce::uint32) (0x51530000u + i * 131u);
            auto target = folder.getChildFile (fileNameFor (base, names[(int) i], options.nameSuffix, extension));
            auto written = writeOne (stems[i], sampleRate, format, bits, options.dither, seed, gain, target);

            if (written.failed() && written.getErrorMessage() == "locked")
            {
                // Probably open in a DAW or player: keep that one, save alongside.
                target = target.getNonexistentSibling (true);
                written = writeOne (stems[i], sampleRate, format, bits, options.dither, seed, gain, target);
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
