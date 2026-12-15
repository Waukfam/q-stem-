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

    /** Index one past the last non-zero sample in the first 'count' samples. */
    int endOfSignal (const juce::AudioBuffer<float>& buffer, int count)
    {
        for (int i = count; --i >= 0;)
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                if (! juce::exactlyEqual (buffer.getSample (ch, i), 0.0f))
                    return i + 1;
        return 0;
    }

    /** Decodes everything a reader can give, working around damage.

        JUCE's MP3 reader only estimates the length (from the file size, which
        artwork and other tags inflate, and from the first frame, which VBR
        files make unreliable). For those we ignore the estimate and decode
        until the stream really ends, so the end of a track is never cut off
        and nothing is reported as damaged when it isn't. */
    juce::Result decode (juce::AudioFormatReader& reader, const juce::File& file,
                         AudioFileLoader::LoadedAudio& result, const std::function<bool()>& shouldAbort)
    {
        const auto sampleRate   = reader.sampleRate;
        const auto numChannels  = (int) reader.numChannels;
        const auto declared     = reader.lengthInSamples;
        const auto lengthIsEstimate = reader.getFormatName() == "MP3 file";

        if (sampleRate < 8000.0 || sampleRate > 384000.0 || numChannels < 1)
            return juce::Result::fail ("\"" + file.getFileName() + "\" has an unsupported audio format.");

        if (declared <= 0)
            return juce::Result::fail ("\"" + file.getFileName() + "\" contains no audio.");

        const auto maxSamples = (juce::int64) (AudioFileLoader::maxSeconds * sampleRate);
        const auto tooLong = juce::Result::fail ("\"" + file.getFileName() + "\" is longer than "
                                                 + juce::String ((int) (AudioFileLoader::maxSeconds / 60.0))
                                                 + " minutes. Q Stem works on tracks up to that length.");

        if (! lengthIsEstimate && declared > maxSamples)
            return tooLong;

        // How far we're prepared to read. For an estimate, allow it to be well short.
        auto limit = lengthIsEstimate ? juce::jmin (maxSamples + 1, declared + declared / 2 + (juce::int64) (60.0 * sampleRate))
                                      : declared;
        if (lengthIsEstimate)
            reader.lengthInSamples = limit;   // lets read() go past the estimate

        // Decode in ~1 second chunks so cancellation is responsive. The output
        // grows as needed, starting at the declared length.
        const auto chunk = juce::jmax (4096, (int) sampleRate);
        juce::AudioBuffer<float> stereo (2, (int) juce::jmin (limit, declared + (juce::int64) chunk));
        stereo.clear();
        juce::AudioBuffer<float> temp (numChannels, chunk);

        // Up to 3 s, or 2 % of the track, may be unreadable before we give up.
        const auto numChunks = (int) ((declared + chunk - 1) / chunk);
        const auto maxBadChunks = juce::jmax (3, numChunks / 50);
        auto badChunks = 0, consecutiveBad = 0, lastGoodEnd = 0, runStartEnd = 0;

        for (juce::int64 pos64 = 0; pos64 < limit; pos64 += chunk)
        {
            if (shouldAbort && shouldAbort())
                return juce::Result::fail ("Cancelled");

            const auto pos = (int) pos64;
            const auto count = (int) juce::jmin ((juce::int64) chunk, limit - pos64);
            temp.clear();

            // On failure the reader still delivers whatever it decoded before
            // the problem (the rest of the chunk is zeroed), so keep it.
            const auto ok = reader.read (&temp, 0, count, pos64, true, true);

            if (ok)
            {
                consecutiveBad = 0;
                lastGoodEnd = pos + count;
            }
            else
            {
                if (consecutiveBad == 0)
                    runStartEnd = pos + endOfSignal (temp, count);   // where the audio actually stopped

                ++badChunks;
                ++consecutiveBad;

                // Estimated length: a few unreadable seconds in a row is simply
                // the end of the stream.
                if (lengthIsEstimate && consecutiveBad >= 3)
                    break;

                if (! lengthIsEstimate && badChunks > maxBadChunks)
                {
                    // Unreadable all the way from here on means the file was cut
                    // short (e.g. an interrupted download): keep what came before.
                    const auto allBadAtEnd = consecutiveBad == badChunks || lastGoodEnd > (int) (declared / 2);

                    if (allBadAtEnd && lastGoodEnd > (int) (2.0 * sampleRate))
                        break;

                    return juce::Result::fail ("\"" + file.getFileName()
                                               + "\" stopped reading part-way through. It may be damaged.");
                }
            }

            if (pos + count > stereo.getNumSamples())
                stereo.setSize (2, (int) juce::jmin (limit, (juce::int64) (pos + count) + (juce::int64) (30.0 * sampleRate)),
                                true, true, false);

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

        auto length = (int) juce::jmin ((juce::int64) stereo.getNumSamples(), limit);
        auto truncated = false;

        // A trailing unreadable run is where the audio ends. For a file whose
        // header gave an exact length, that means it was cut short.
        if (consecutiveBad > 0)
        {
            badChunks -= consecutiveBad;
            length = juce::jmin (length, runStartEnd);
            truncated = ! lengthIsEstimate;
        }
        else if (lengthIsEstimate)
        {
            length = lastGoodEnd;
        }

        if (lengthIsEstimate && length > maxSamples)
            return tooLong;

        if (length <= 0)
            return juce::Result::fail ("\"" + file.getFileName() + "\" couldn't be read. It may be damaged.");

        stereo.setSize (2, length, true, false, false);   // trim, releasing the spare memory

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
