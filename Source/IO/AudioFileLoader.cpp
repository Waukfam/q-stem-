#include "AudioFileLoader.h"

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

juce::Result AudioFileLoader::load (const juce::File& file, LoadedAudio& result,
                                    const std::function<bool()>& shouldAbort)
{
    if (! file.existsAsFile())
        return juce::Result::fail ("The file couldn't be found: " + file.getFullPathName());

    if (! supportedExtensions.contains (file.getFileExtension(), true))
        return juce::Result::fail ("Q Stem can open WAV, AIFF, FLAC and MP3 files. \""
                                   + file.getFileName() + "\" isn't one of those.");

    std::unique_ptr<juce::AudioFormatReader> reader (formatManager().createReaderFor (file));

    if (reader == nullptr)
        return juce::Result::fail ("\"" + file.getFileName() + "\" couldn't be read. It may be damaged or use an unsupported encoding.");

    const auto sampleRate = reader->sampleRate;
    const auto numChannels = (int) reader->numChannels;
    const auto totalSamples = reader->lengthInSamples;

    if (sampleRate < 8000.0 || sampleRate > 384000.0 || numChannels < 1)
        return juce::Result::fail ("\"" + file.getFileName() + "\" has an unsupported audio format.");

    if (totalSamples <= 0)
        return juce::Result::fail ("\"" + file.getFileName() + "\" contains no audio.");

    if ((double) totalSamples / sampleRate > maxSeconds)
        return juce::Result::fail ("\"" + file.getFileName() + "\" is longer than "
                                   + juce::String ((int) (maxSeconds / 60.0)) + " minutes. Q Stem works on tracks up to that length.");

    const auto length = (int) totalSamples;

    juce::AudioBuffer<float> stereo;
    stereo.setSize (2, length, false, false, false);
    stereo.clear();

    // Decode in ~1 second chunks so cancellation is responsive.
    const auto chunk = juce::jmax (4096, (int) sampleRate);
    juce::AudioBuffer<float> temp (numChannels, chunk);

    for (int pos = 0; pos < length; pos += chunk)
    {
        if (shouldAbort && shouldAbort())
            return juce::Result::fail ("Cancelled");

        const auto count = juce::jmin (chunk, length - pos);
        temp.clear();

        if (! reader->read (&temp, 0, count, (juce::int64) pos, true, true))
            return juce::Result::fail ("\"" + file.getFileName() + "\" stopped reading part-way through. It may be damaged.");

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

    result.stereo = std::move (stereo);
    result.sampleRate = sampleRate;
    result.sourceChannels = numChannels;
    result.bitsPerSample = reader->usesFloatingPointData ? 32 : (int) reader->bitsPerSample;
    result.formatName = reader->getFormatName();

    // Compressed formats don't have a meaningful bit depth.
    if (file.hasFileExtension (".mp3"))
        result.bitsPerSample = 0;

    return juce::Result::ok();
}
