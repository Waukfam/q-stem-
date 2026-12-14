#include "AudioFileLoader.h"
#include <optional>

namespace
{
    const juce::StringArray supportedExtensions { ".wav", ".wave", ".aif", ".aiff", ".flac", ".mp3" };

    struct SharedFormatManager
    {
        SharedFormatManager()   { manager.registerBasicFormats(); }
        juce::AudioFormatManager manager;
    };
}

juce::String AudioFileLoader::supportedWildcard()
{
    juce::StringArray patterns;
    for (const auto& ext : supportedExtensions)
        patterns.add ("*" + ext);
    return patterns.joinIntoString (";");
}

bool AudioFileLoader::isSupportedFile (const juce::File& file)
{
    return file.existsAsFile() && supportedExtensions.contains (file.getFileExtension(), true);
}

juce::AudioFormatManager& AudioFileLoader::formatManager()
{
    // Function-local static: created once, thread-safe since C++11. Format
    // readers are created per call, so sharing the manager is safe.
    static SharedFormatManager shared;
    return shared.manager;
}

namespace
{
    /** Formats able to open this file, best first. JUCE's own decoders come
        first: they're sample-accurate and give the same length every time,
        which stems must have to line up with the original in the DAW.
        Windows' decoder ("Windows Media") is only a fallback for MP3s JUCE
        can't read cleanly (its reported length shifts, e.g. after tagging). */
    std::vector<juce::AudioFormat*> candidateFormats (const juce::File& file)
    {
        auto& manager = AudioFileLoader::formatManager();
        std::vector<juce::AudioFormat*> formats;

        for (int i = 0; i < manager.getNumKnownFormats(); ++i)
            if (auto* format = manager.getKnownFormat (i); format->canHandleFile (file))
                formats.push_back (format);

        std::stable_partition (formats.begin(), formats.end(),
                               [] (juce::AudioFormat* f) { return f->getFormatName() != "Windows Media"; });
        return formats;
    }

    /** Decodes everything a reader can give, working around damage. */
    juce::Result decode (juce::AudioFormatReader& reader, const juce::File& file,
                         AudioFileLoader::LoadedAudio& result, const std::function<bool()>& shouldAbort)
    {
        const auto sampleRate   = reader.sampleRate;
        const auto numChannels  = (int) reader.numChannels;
        const auto totalSamples = reader.lengthInSamples;

        if (sampleRate < 8000.0 || sampleRate > 384000.0 || numChannels < 1)
            return juce::Result::fail ("\"" + file.getFileName() + "\" has an unsupported audio format.");

        if (totalSamples <= 0)
            return juce::Result::fail ("\"" + file.getFileName() + "\" contains no audio.");

        if ((double) totalSamples / sampleRate > AudioFileLoader::maxSeconds)
            return juce::Result::fail ("\"" + file.getFileName() + "\" is longer than "
                                       + juce::String ((int) (AudioFileLoader::maxSeconds / 60.0))
                                       + " minutes. Q Stem works on tracks up to that length.");

        auto length = (int) totalSamples;

        juce::AudioBuffer<float> stereo;
        stereo.setSize (2, length, false, false, false);
        stereo.clear();

        // Decode in ~1 second chunks so cancellation is responsive.
        const auto chunk = juce::jmax (4096, (int) sampleRate);
        const auto numChunks = (length + chunk - 1) / chunk;
        juce::AudioBuffer<float> temp (numChannels, chunk);

        // Up to 3 s, or 2 % of the track, may be unreadable before we give up.
        const auto maxBadChunks = juce::jmax (3, numChunks / 50);
        auto badChunks = 0;
        auto consecutiveBad = 0;
        auto lastGoodEnd = 0;
        auto runStartEnd = 0;
        auto truncated = false;

        for (int pos = 0; pos < length; pos += chunk)
        {
            if (shouldAbort && shouldAbort())
                return juce::Result::fail ("Cancelled");

            const auto count = juce::jmin (chunk, length - pos);
            temp.clear();

            // On failure the reader still delivers whatever it decoded before
            // the problem (the rest of the chunk is zeroed), so keep it.
            const auto ok = reader.read (&temp, 0, count, (juce::int64) pos, true, true);

            if (ok)
            {
                consecutiveBad = 0;
                lastGoodEnd = pos + count;
            }
            else
            {
                if (consecutiveBad == 0)
                    runStartEnd = pos + count;   // end of the first chunk of this bad run

                ++badChunks;
                ++consecutiveBad;

                if (badChunks > maxBadChunks)
                {
                    // Unreadable all the way from here on means the file was cut
                    // short (e.g. an interrupted download): keep what came before.
                    const auto allBadAtEnd = consecutiveBad == badChunks || lastGoodEnd > length / 2;

                    if (allBadAtEnd && lastGoodEnd > (int) (2.0 * sampleRate))
                        break;

                    return juce::Result::fail ("\"" + file.getFileName()
                                               + "\" stopped reading part-way through. It may be damaged.");
                }
            }

            if (numChannels == 1)
            {
                stereo.copyFrom (0, pos, temp, 0, 0, count);
                stereo.copyFrom (1, pos, temp, 0, 0, count);
            }
            else
            {
                stereo.copyFrom (0, pos, temp, 0, 0, count);
                stereo.copyFrom (1, pos, temp, 1, 0, count);

                // Fold any surround channels in equally, so nothing is lost.
                if (numChannels > 2)
                {
                    const auto extraGain = 1.0f / (float) (numChannels - 1);
                    for (int ch = 2; ch < numChannels; ++ch)
                    {
                        stereo.addFrom (0, pos, temp, ch, 0, count, extraGain);
                        stereo.addFrom (1, pos, temp, ch, 0, count, extraGain);
                    }
                }
            }
        }

        // A trailing unreadable run is the file ending early: cut it off,
        // keeping the partial chunk where decoding stopped.
        if (consecutiveBad > 0)
        {
            truncated = true;
            badChunks -= consecutiveBad;
            length = juce::jmin (length, runStartEnd);
        }

        if (length <= 0)
            return juce::Result::fail ("\"" + file.getFileName() + "\" couldn't be read. It may be damaged.");

        stereo.setSize (2, length, true, false, true);

        result.stereo = std::move (stereo);
        result.sampleRate = sampleRate;
        result.sourceChannels = numChannels;
        result.bitsPerSample = reader.usesFloatingPointData ? 32 : (int) reader.bitsPerSample;
        result.formatName = reader.getFormatName();
        result.skippedSeconds = badChunks * (double) chunk / sampleRate;
        result.truncated = truncated;

        // Compressed formats don't have a meaningful bit depth.
        if (file.hasFileExtension (".mp3"))
            result.bitsPerSample = 0;

        return juce::Result::ok();
    }
}

juce::Result AudioFileLoader::load (const juce::File& file, LoadedAudio& result,
                                    const std::function<bool()>& shouldAbort)
{
    if (! file.existsAsFile())
        return juce::Result::fail ("The file couldn't be found: " + file.getFullPathName());

    if (! supportedExtensions.contains (file.getFileExtension(), true))
        return juce::Result::fail ("Q Stem can open WAV, AIFF, FLAC and MP3 files. \""
                                   + file.getFileName() + "\" isn't one of those.");

    auto error = juce::Result::fail ("\"" + file.getFileName() + "\" couldn't be read. It may be damaged or use an unsupported encoding.");

    // Try each decoder that claims the file. A clean decode wins at once;
    // otherwise keep the attempt that lost the least audio.
    std::optional<LoadedAudio> best;

    for (auto* format : candidateFormats (file))
    {
        auto stream = file.createInputStream();
        if (stream == nullptr)
            return juce::Result::fail ("\"" + file.getFileName() + "\" couldn't be opened. Is it open in another program?");

        std::unique_ptr<juce::AudioFormatReader> reader (format->createReaderFor (stream.release(), true));
        if (reader == nullptr)
            continue;

        LoadedAudio attempt;
        const auto decoded = decode (*reader, file, attempt, shouldAbort);

        if (shouldAbort && shouldAbort())
            return juce::Result::fail ("Cancelled");

        if (decoded.failed())
        {
            error = decoded;   // remember the most specific failure, try the next decoder
            continue;
        }

        if (attempt.skippedSeconds <= 0.0)
        {
            result = std::move (attempt);
            return juce::Result::ok();
        }

        if (! best.has_value() || attempt.skippedSeconds < best->skippedSeconds)
            best = std::move (attempt);
    }

    if (best.has_value())
    {
        result = std::move (*best);
        return juce::Result::ok();
    }

    return error;
}
